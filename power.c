// SPDX-License-Identifier: GPL-2.0-only
/* screen-off idle keeps input, USB and the watchdogs alive.
 * with aod on, off is the lock screen kept dark on the lowest light instead, redrawn once a minute.
 * in a call the proximity sensor (proximity.c) darkens the screen at the ear without locking it,
 * and the cheek's touches and keys are dropped until it comes away */
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <linux/input.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "yamashell.h"
#include "haptics.h"
#include "config.h"

#define POWER_HOLD_MS 2000
#define LOCK_OFF_MS 10000
#define DOUBLE_TAP_MS 400
#define RELEASE_MS 20000
#define PARK_WAIT_MS 700
#define CARD_WAKE_US 1500000

struct power{
	struct server *server;
	struct wl_event_source *timer, *hold, *release;
	int parked;
	const char *screen, *keyboard;
	bool key_light;
	uint32_t activity, key_activity, dim_ms, off_ms, key_ms, tapped;
	unsigned char swallowed[KEY_MAX+1];
	unsigned touch_mask;
	int brightness, key_brightness, screen_value, key_value;
	bool asleep, dimmed, aod_on, aod, power_held, near;
	int inhibitors;
};

static int read_value(const char *path){
	char buf[32];
	int fd=open(path, O_RDONLY|O_CLOEXEC);
	if(fd<0){return -1;}
	ssize_t n=read(fd, buf, sizeof(buf)-1);
	close(fd);
	if(n<=0){return -1;}
	buf[n]=0;
	return atoi(buf);
}

static bool write_value(const char *path, int value, int *last){
	char buf[32];
	if(!path || *last==value){return true;}
	int n=snprintf(buf, sizeof(buf), "%d\n", value);
	int fd=open(path, O_WRONLY|O_TRUNC|O_CLOEXEC);
	if(fd<0){return false;}
	bool ok=write(fd, buf, n)==n;
	close(fd);
	if(ok){*last=value;}
	else{fprintf(stderr, "yamashell: backlight write failed: %s\n", path);}
	return ok;
}

static void slider_poll(int ms){
	glob_t g;
	int last=-1;
	if(!glob("/sys/devices/platform/lock-switch/input/input*/poll", 0, NULL, &g)){write_value(g.gl_pathv[0], ms, &last);}
	globfree(&g);
}

static pthread_mutex_t card_lock=PTHREAD_MUTEX_INITIALIZER;
static atomic_bool card_may_sleep;
static void *card_write(void *unused){
	glob_t g;
	(void)unused;
	if(!atomic_load(&card_may_sleep)){usleep(CARD_WAKE_US);}
	pthread_mutex_lock(&card_lock);
	if(!glob("/sys/devices/platform/soc/20032800.mmc/mmc_host/mmc*/mmc*:*/power/control", 0, NULL, &g)){
		for(size_t i=0;i<g.gl_pathc;i++){
			int fd=open(g.gl_pathv[i], O_WRONLY|O_CLOEXEC);
			const char *v=atomic_load(&card_may_sleep) ? "auto" : "on";
			if(fd>=0){if(write(fd, v, strlen(v))<0){perror("yamashell: card power");}close(fd);}
		}
	}
	globfree(&g);
	pthread_mutex_unlock(&card_lock);
	return NULL;
}
static void card_sleep(bool on){
	pthread_t t;
	atomic_store(&card_may_sleep, on);
	if(!pthread_create(&t, NULL, card_write, NULL)){pthread_detach(t);}
}

static uint32_t timeout_ms(const char *name, unsigned seconds){
	const char *env=getenv(name);
	char *end;
	unsigned long n=env ? strtoul(env, &end, 10) : seconds;
	if(env && (!*env || *end || n>86400)){n=seconds;}
	return n*1000;
}

static uint32_t setting_ms(const char *env,const char *key,unsigned def){
	char v[16];
	if(!getenv(env) && config_get(key,v,sizeof(v))){int n=atoi(v);if(n>=0 && n<=86400){def=(unsigned)n;}}
	return timeout_ms(env,def);
}

/* woken onto the lock screen (a key in a pocket), it goes dark again soon */
static uint32_t off_ms(struct power *p){
	return ui_lock_shown(p->server) && (!p->off_ms || p->off_ms>LOCK_OFF_MS) ? LOCK_OFF_MS : p->off_ms;
}

static void arm(struct power *p){
	uint32_t now=milliseconds(), delay=0, elapsed=now-p->activity, off=off_ms(p);
	if(!p->asleep && !p->aod){
		if(!p->dimmed && p->dim_ms && elapsed<p->dim_ms){delay=p->dim_ms-elapsed;}
		if(off){
			uint32_t next=elapsed<off ? off-elapsed : 1000;
			if(!delay || next<delay){delay=next;}
		}
	}
	if(p->key_value>0 && p->key_ms){
		uint32_t elapsed_key=now-p->key_activity;
		uint32_t next=elapsed_key<p->key_ms ? p->key_ms-elapsed_key : 1000;
		if(!delay || next<delay){delay=next;}
	}
	wl_event_source_timer_update(p->timer, delay);
}

bool power_asleep(struct server *s){return s->power && s->power->asleep;}
void power_locked(struct server *s){if(s->power){arm(s->power);}}

/* the shade and settings sliders write the backlight too, pick their value up before dimming */
static void sync_brightness(struct power *p){
	if(p->asleep || p->dimmed || p->aod){return;}
	int v=read_value(p->screen);
	if(v>0){p->brightness=p->screen_value=v;}
}

static void release_arm(struct power *p){
	const char *env=getenv("YAMASHELL_RELEASE_MS");
	int ms=env ? atoi(env) : read_value("/sys/module/videocore/parameters/off_ms")>0 ? RELEASE_MS : 0;
	p->parked=0;
	if(p->release && ms>0){wl_event_source_timer_update(p->release, ms);}
}

static int release_fire(void *data){
	struct power *p=data;
	if(!p->asleep || p->server->gl_lost){return 0;}
	if(!p->parked && !ui_park(p->server)){return 0;}
	/* the clients need a moment to let their buffers go */
	if(p->parked && renderer_release(p->server)){fprintf(stderr, "yamashell: renderer released\n");return 0;}
	if(p->parked++<5){wl_event_source_timer_update(p->release, PARK_WAIT_MS);}
	return 0;
}

void power_rendering(struct server *s){if(power_asleep(s)){release_arm(s->power);}}

static void wake(struct power *p){
	bool was_asleep=p->asleep;
	p->activity=milliseconds();
	if(p->near && !p->asleep && !p->aod){arm(p);return;}
	p->dimmed=false;
	if(was_asleep){
		p->asleep=false;slider_poll(50);card_sleep(false);
		if(p->release){wl_event_source_timer_update(p->release, 0);}
		if(p->server->gl_lost){
			for(int i=0;i<2 && renderer_frame(p->server);i++){}
			glFinish();
		}
	}
	write_value(p->screen, p->brightness, &p->screen_value);
	if(p->aod){p->aod=false;ui_aod(p->server,false);}
	if(was_asleep){fprintf(stderr, "yamashell: screen awake\n");schedule_repaint(p->server, true);}
	arm(p);
}

static int dim_value(struct power *p){return p->brightness/8>1 ? p->brightness/8 : 1;}

void power_sleep(struct server *s){
	struct power *p=s->power;
	if(!p || p->asleep || p->aod){return;}
	sync_brightness(p);

	ui_power_menu(s,false);
	ui_lock(s);ui_aod(s,p->aod_on);
	if(s->ui){renderer_frame(s);}
	if(p->aod_on && write_value(p->screen, dim_value(p), &p->screen_value)){
		write_value(p->keyboard, 0, &p->key_value);
		p->aod=true;p->dimmed=false;
		fprintf(stderr, "yamashell: always on display\n");
		arm(p);
		return;
	}
	if(p->aod_on){ui_aod(s,false);}
	/* keep drawing if the hardware could not actually turn the light off */
	if(!write_value(p->screen, 0, &p->screen_value)){return;}
	write_value(p->keyboard, 0, &p->key_value);
	p->asleep=true;
	if(s->repaint_pending){wl_event_source_timer_update(s->repaint, 0);s->repaint_pending=false;}
	fprintf(stderr, "yamashell: screen asleep\n");
	arm(p);release_arm(p);slider_poll(100);card_sleep(true);
}

static int tick(void *data){
	struct power *p=data;
	struct server *s=p->server;
	uint32_t now=milliseconds(), elapsed=now-p->activity;
	if(s->npressed || s->ntouches || p->touch_mask || (p->inhibitors && !p->asleep && !p->aod)){p->activity=now;elapsed=0;}
	sync_brightness(p);
	bool idle=!p->asleep && !p->aod && !p->near;
	uint32_t off=off_ms(p);
	if(idle && off && elapsed>=off){power_sleep(s);}
	else if(idle && !p->dimmed && p->dim_ms && elapsed>=p->dim_ms){p->dimmed=write_value(p->screen, dim_value(p), &p->screen_value);}
	if(p->key_ms && now-p->key_activity>=p->key_ms){write_value(p->keyboard, 0, &p->key_value);}
	arm(p);
	return 0;
}

static int hold_fire(void *data){
	struct power *p=data;
	p->power_held=false;
	haptics_play(HAPTIC_HEAVY);
	ui_power_menu(p->server, true);
	return 0;
}

void power_inhibit(struct server *s, bool on){
	struct power *p=s->power;
	if(!p){return;}
	p->inhibitors+=on ? 1 : -1;
	if(p->asleep || p->aod){return;}
	if(p->dimmed){wake(p);}else{p->activity=milliseconds();arm(p);}
}

void power_proximity(struct server *s, bool near){
	struct power *p=s->power;
	if(!p || near==p->near){return;}
	p->near=near;
	fprintf(stderr, "yamashell: proximity %s\n", near ? "near" : "far");
	if(p->asleep || p->aod){return;} /* put to sleep by hand: stays asleep */
	if(near){
		sync_brightness(p);
		write_value(p->screen, 0, &p->screen_value);
		write_value(p->keyboard, 0, &p->key_value);
	}
	else{wake(p);}
}

bool power_key(struct server *s, uint32_t key, uint32_t state){
	struct power *p=s->power;
	if(!p || key>KEY_MAX){return false;}
	if(p->near && !p->asleep && key!=KEY_POWER && key!=KEY_VOLUMEUP && key!=KEY_VOLUMEDOWN){
		if(state){p->swallowed[key]=1;}else{p->swallowed[key]=0;}
		return true;
	}

	if(key==KEY_POWER && !state && p->power_held){
		p->power_held=false;p->swallowed[key]=0;
		wl_event_source_timer_update(p->hold, 0);
		if(ui_power_menu_open(s)){ui_power_menu(s, false);}else{power_sleep(s);}
		return true;
	}
	if(!state && p->swallowed[key]){p->swallowed[key]=0;return true;}

	if(key==KEY_SCREENLOCK && state && ui_locked(s)){p->swallowed[key]=1;wake(p);ui_unlock(s);return true;}
	if(key==KEY_POWER || key==KEY_SLEEP || key==KEY_SCREENLOCK){
		if(state){
			bool was_off=p->asleep || p->aod;
			p->swallowed[key]=1;
			wake(p);
			if(!was_off && key==KEY_POWER){p->power_held=true;wl_event_source_timer_update(p->hold, POWER_HOLD_MS);}
			else if(!was_off){power_sleep(s);}
		}
		return true;
	}
	if(state){
		bool consume=p->asleep || p->aod;
		wake(p);
		p->key_activity=milliseconds();
		if(p->key_light){write_value(p->keyboard, p->key_brightness, &p->key_value);}
		arm(p);
		if(consume){p->swallowed[key]=1;return true;}
	}
	return false;
}

bool power_touch(struct server *s, int id, int state){
	struct power *p=s->power;
	if(!p || id<0 || id>=16){return false;}
	if(p->near && !p->asleep){return true;} /* the cheek on the touchscreen */
	unsigned bit=1u<<id;bool off=p->asleep || p->aod;
	if(state==1 && (off || p->touch_mask)){p->touch_mask|=bit;}
	bool consume=p->touch_mask&bit;
	/* a dark screen wakes on a double tap, a touch in a pocket leaves it dark */
	if(state==1 && off){
		uint32_t now=milliseconds();
		if(p->tapped && now-p->tapped<DOUBLE_TAP_MS){p->tapped=0;wake(p);}
		else{p->tapped=now;}
	}
	else if(state && !off){wake(p);}
	if(!state){p->touch_mask&=~bit;}
	return consume;
}

bool power_pointer(struct server *s){
	if(!s->power){return false;}
	bool consume=s->power->asleep || s->power->aod;
	wake(s->power);
	return consume;
}

void power_init(struct server *s){
	const char *screen=getenv("YAMASHELL_BACKLIGHT");
	const char *keyboard=getenv("YAMASHELL_KEYLIGHT");
	/* host previews never touch the host's backlights */
	if(s->headless && !screen){return;}
	if(!screen){screen="/sys/class/backlight/rapuyama-vc/brightness";}
	if(!keyboard){keyboard="/sys/class/leds/e6:white:kbd_backlight/brightness";}
	int brightness=read_value(screen);
	if(brightness<0){return;}
	struct power *p=calloc(1, sizeof(*p));
	if(!p){return;}
	p->server=s;p->screen=screen;p->keyboard=keyboard;
	p->screen_value=brightness;
	p->brightness=brightness ? brightness : 63;
	p->asleep=brightness==0;
	p->key_brightness=p->key_value=read_value(keyboard);
	if(p->key_brightness<1){p->key_brightness=229;}
	if(p->key_value<0){p->keyboard=NULL;}
	p->activity=p->key_activity=milliseconds();
	p->timer=wl_event_loop_add_timer(s->loop, tick, p);
	p->hold=wl_event_loop_add_timer(s->loop, hold_fire, p);
	p->release=wl_event_loop_add_timer(s->loop, release_fire, p);
	if(!p->timer || !p->hold){
		if(p->timer){wl_event_source_remove(p->timer);}
		if(p->release){wl_event_source_remove(p->release);}
		free(p);return;
	}
	s->power=p;
	write_value(p->keyboard, 0, &p->key_value);
	power_settings(s);
}

void power_settings(struct server *s){
	struct power *p=s->power;
	if(!p){return;}
	p->dim_ms=setting_ms("YAMASHELL_DIM_SECONDS","dim_seconds",30);
	p->off_ms=setting_ms("YAMASHELL_SLEEP_SECONDS","sleep_seconds",60);
	p->aod_on=config_aod();
	char v[8];
	p->key_ms=setting_ms("YAMASHELL_KEYLIGHT_SECONDS","keylight_seconds",5);
	p->key_light=!config_get("keylight",v,sizeof(v)) || atoi(v);
	if(!p->key_light){write_value(p->keyboard, 0, &p->key_value);}
	arm(p);
}

void power_finish(struct server *s){
	struct power *p=s->power;
	if(!p){return;}
	wl_event_source_remove(p->timer);wl_event_source_remove(p->hold);
	if(p->release){wl_event_source_remove(p->release);}
	write_value(p->screen, p->brightness, &p->screen_value);
	write_value(p->keyboard, 0, &p->key_value);
	s->power=NULL;
	free(p);
}