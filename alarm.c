// SPDX-License-Identifier: GPL-2.0-only
/* rings the clock app's alarms, its timer and snoozes */
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <linux/input.h>
#include "ui.h"
#include "haptics.h"
#include "apps/common/alarms.h"

enum{A_SNOOZE,A_STOP};

static void button_box(struct ui *u,int b,float *x,float *y,float *w,float *h){
	*w=140;*h=56;*y=ui_h-96;
	if(u->alarm_is_timer){*x=(ui_w-*w)/2;return;}
	*x=ui_w/2.f+(b==A_SNOOZE ? -*w-8 : 8);
}

static int hit(struct ui *u,double px,double py){
	for(int b=u->alarm_is_timer ? A_STOP : A_SNOOZE;b<=A_STOP;b++){
		float x,y,w,h;button_box(u,b,&x,&y,&w,&h);
		if(px>=x && px<x+w && py>=y && py<y+h){return b;}
	}
	return -1;
}

static void schedule(struct server *s,int ms){wl_event_source_timer_update(s->ui->alarm_timer,ms<1 ? 1 : ms);}

static void ring(struct server *s,const char *label,bool timer){
	struct ui *u=s->ui;
	snprintf(u->alarm_label,sizeof(u->alarm_label),"%s",*label ? label : timer ? "Timer" : "Alarm");
	u->alarm_shown=true;u->alarm_is_timer=timer;u->alarm_since=milliseconds();u->alarm_focus=A_STOP;u->alarm_pressed=-1;
	spring_to(&u->alarm_show,1);
	power_pointer(s);
	schedule_repaint(s,true);
}

static void stop(struct server *s,bool snooze){
	struct ui *u=s->ui;
	sound_stop(u->alarm_pid);u->alarm_pid=0;haptics_ring(false);
	haptics_play(snooze ? HAPTIC_CLICK : HAPTIC_CONFIRM);
	if(snooze && !u->alarm_is_timer){
		struct alarms a;
		if(alarms_load(&a)){
			a.snooze=time(NULL)+ALARM_SNOOZE_MIN*60;
			snprintf(a.snooze_label,sizeof(a.snooze_label),"%s",u->alarm_label);
			alarms_save(&a);
		}
	}
	u->alarm_shown=false;u->alarm_pressed=-1;
	spring_to(&u->alarm_show,0);
	schedule_repaint(s,true);
	schedule(s,1);
}

/* due = between the last check and now */
static int tick(void *data){
	struct server *s=data;struct ui *u=s->ui;
	time_t now=time(NULL),from=u->alarm_checked ? u->alarm_checked : now;
	bool fresh=now>=from && now-from<ALARM_RING_MIN*60,changed=false,timer=false;
	char label[48]="";const char *due=NULL;
	struct alarms a;
	if(!alarms_load(&a)){schedule(s,60000);return 0;}
	for(int i=0;i<a.count;i++){
		struct alarm *x=&a.list[i];
		if(!x->on){continue;}
		time_t t=alarm_next(x,from);
		if(!t || t>now){continue;}
		if(fresh && !due){snprintf(label,sizeof(label),"%s",x->label);due=label;}
		if(!x->days){x->on=false;changed=true;}
	}
	if(a.snooze && a.snooze<=now){
		if(fresh && now-a.snooze<ALARM_RING_MIN*60 && !due){snprintf(label,sizeof(label),"%s",a.snooze_label);due=label;}
		a.snooze=0;changed=true;
	}
	if(a.timer && a.timer<=now){
		if(now-a.timer<ALARM_RING_MIN*60 && !due){label[0]=0;due=label;timer=true;}
		a.timer=0;changed=true;
	}
	if(changed){alarms_save(&a);}
	u->alarm_checked=now;
	if(due && !u->alarm_shown){ring(s,due,timer);}
	if(u->alarm_shown){
		if(milliseconds()-u->alarm_since>=ALARM_RING_MIN*60000u){stop(s,false);return 0;}
		power_pointer(s);
		if(u->alarm_pid>1 && kill(u->alarm_pid,0)){u->alarm_pid=0;}
		if(u->call_shown){sound_stop(u->alarm_pid);u->alarm_pid=0;}
		else if(u->alarm_pid<=1){u->alarm_pid=sound_play(SOUND_ALARM);}
		haptics_ring(!u->call_shown);
		spring_to(&u->alarm_pulse,u->alarm_pulse.to>.5f ? 0 : 1);
		schedule_repaint(s,true);
		schedule(s,1000);
		return 0;
	}
	time_t next=alarms_next(&a,now);
	if(a.timer>now && (!next || a.timer<next)){next=a.timer;}
	/* a minute at most: the clock can be set meanwhile */
	struct timespec ts;clock_gettime(CLOCK_REALTIME,&ts);
	long long ms=next ? (long long)(next-ts.tv_sec)*1000-ts.tv_nsec/1000000+20 : 60000;
	schedule(s,ms>60000 ? 60000 : (int)ms);
	return 0;
}

void alarm_reload(struct server *s){if(s->ui->alarm_timer && !s->ui->alarm_shown){schedule(s,1);}}

void alarm_init(struct server *s){s->ui->alarm_timer=wl_event_loop_add_timer(s->loop,tick,s);schedule(s,1);}

bool alarm_moving(struct ui *u){return spring_moving(&u->alarm_show) || (u->alarm_shown && spring_moving(&u->alarm_pulse));}

void alarm_step(struct ui *u,float dt){spring_step(&u->alarm_show,dt,300);spring_step(&u->alarm_pulse,dt,120);}

bool alarm_key(struct server *s,uint32_t key,uint32_t state){
	struct ui *u=s->ui;
	if(!u->alarm_shown){return false;}
	if(!state){return true;}
	u->keys=true;
	if(key==KEY_ENTER || key==KEY_KPENTER || key==KEY_OK){stop(s,u->alarm_focus==A_SNOOZE);return true;}
	if(key==KEY_ESC || key==KEY_BACKSPACE){stop(s,!u->alarm_is_timer);return true;}
	if(!u->alarm_is_timer && (key==KEY_LEFT || key==KEY_RIGHT)){u->alarm_focus=key==KEY_LEFT ? A_SNOOZE : A_STOP;}
	schedule_repaint(s,true);
	return true;
}

bool alarm_touch(struct server *s,double x,double y,int state){
	struct ui *u=s->ui;
	if(!u->alarm_shown){return false;}
	if(state==1){u->alarm_touch_x=x;u->alarm_touch_y=y;u->alarm_pressed=hit(u,x,y);u->keys=false;}
	else if(state==2){if(fabs(x-u->alarm_touch_x)>20 || fabs(y-u->alarm_touch_y)>20){u->alarm_pressed=-1;}}
	else{
		int b=u->alarm_pressed;u->alarm_pressed=-1;
		if(b>=0 && hit(u,x,y)==b){stop(s,b==A_SNOOZE);}
	}
	schedule_repaint(s,true);
	return true;
}

void alarm_draw(struct server *s,struct layer *l){
	struct ui *u=s->ui;float a=clampf(u->alarm_show.x,0,1);
	if(a<=0){return;}
	float dy=(1-u->alarm_show.x)*28,cx=ui_w/2.f,r=34+6*u->alarm_pulse.x;
	rect(l,0,0,ui_w,ui_h,0,rgb(0x1f1f1f,a),rgb(0x080808,a));
	rect(l,cx-r,76+dy-r,2*r,2*r,r,rgb(theme_accent,.1f*a),rgb(theme_accent2,.1f*a));
	icon(u,l,cx,76+dy,u->alarm_is_timer ? 0xe425 : 0xe855,40,white(a));
	time_t now=time(NULL);struct tm tm;localtime_r(&now,&tm);
	char hm[8],shown[96];strftime(hm,sizeof(hm),"%H:%M",&tm);
	text(u,l,F_LIGHT,cx,190+dy,hm,64,white(a),1);
	fit_text(u,F_TEXT,u->alarm_is_timer ? "Time's up" : u->alarm_label,20,ui_w-40,shown,sizeof(shown));
	text(u,l,F_TEXT,cx,228+dy,shown,20,white(.7f*a),1);
	static const char *const names[]={"Snooze","Stop"};
	for(int b=u->alarm_is_timer ? A_STOP : A_SNOOZE;b<=A_STOP;b++){
		float x,y,w,h;button_box(u,b,&x,&y,&w,&h);y+=dy;
		bool hot=u->alarm_pressed==b;
		if(u->keys && u->alarm_focus==b){rect(l,x-3,y-3,w+6,h+6,13,white(.25f*a),white(.25f*a));}
		if(b==A_STOP){rect(l,x,y,w,h,10,rgb(hot ? theme_accent2 : theme_accent,a),rgb(theme_accent2,a));}
		else{rect(l,x,y,w,h,10,rgb(hot ? 0x5e5e5e : 0x484848,a),rgb(hot ? 0x303030 : 0x1f1f1f,a));}
		text(u,l,F_TEXT,x+w/2,y+h/2+7,names[b],20,white(a),1);
	}
}
