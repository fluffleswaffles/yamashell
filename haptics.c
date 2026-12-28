// SPDX-License-Identifier: GPL-2.0-only
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <linux/phonet.h>
#include "config.h"
#include "haptics.h"

static const char *const names[HAPTIC_COUNT]={"tick","click","heavy","on","off","confirm","reject","unlock","note","ring"};
static const char *const defaults[HAPTIC_COUNT]={
	"@0 16 8000 sharp",
	"@0 24 10000 sharp",
	"@0 45 10000 sharp",
	"@0 22 10000 sharp",
	"@0 16 8000 sharp",
	"@0 18 10000 sharp; @90 28 10000 sharp",
	"@0 45 10000 strong; @140 45 10000 strong",
	"@0 14 10000 sharp; @50 40 10000 sharp",
	"@0 110 10000 smooth 30 0 50 0; @230 160 10000 smooth 30 0 80 0",
	"@0 450 10000 smooth 200 1500 150 3000; @720 40 10000 sharp; @880 40 10000 sharp; @2000",
};
#define STEPS 8
struct step{int at,ms,mag,style,attack_ms,attack,fade_ms,fade;};
struct effect{int n,length;struct step s[STEPS];};

static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake;
static pthread_once_t once=PTHREAD_ONCE_INIT;
static struct effect fx[HAPTIC_COUNT];
static int want=-1,on=-1,touch,strength=100,level=100;
static float tex=-1;
static int64_t tex_until;
static bool ring,running;
static int fd=-1;
static uint32_t device;
static uint8_t tid;
static int64_t retry;

static int64_t now_ms(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (int64_t)t.tv_sec*1000+t.tv_nsec/1000000;}
static void put32(uint8_t *p,uint32_t v){p[0]=v;p[1]=v>>8;p[2]=v>>16;p[3]=v>>24;}

static bool parse(const char *text,struct effect *e){
	char buf[400];snprintf(buf,sizeof(buf),"%s",text);
	memset(e,0,sizeof(*e));
	for(char *save,*p=strtok_r(buf,";",&save);p;p=strtok_r(NULL,";",&save)){
		struct step s={0};char style[8]="";
		int k=sscanf(p," @%d %d %d %7s %d %d %d %d",&s.at,&s.ms,&s.mag,style,&s.attack_ms,&s.attack,&s.fade_ms,&s.fade);
		if(k<1 || (k>1 && k<4) || (k>4 && k<8) || s.at<0 || s.ms<0 || s.ms>5000 || s.mag<0 || s.mag>10000){return false;}
		s.style=!strcmp(style,"strong") ? 1 : !strcmp(style,"sharp") ? 2 : 0;
		if(k>1 && !s.style && strcmp(style,"smooth")){return false;}
		if(s.at+s.ms>e->length){e->length=s.at+s.ms;}
		if(k>1){if(e->n==STEPS){return false;}e->s[e->n++]=s;}
	}
	return e->n>0;
}

static void load(void){
	char path[512],line[512];
	for(int i=0;i<HAPTIC_COUNT;i++){parse(defaults[i],&fx[i]);}
	strength=100;
	if(!config_dir(path,sizeof(path))){return;}
	strncat(path,"/haptics.conf",sizeof(path)-strlen(path)-1);
	FILE *f=fopen(path,"r");if(!f){return;}
	while(fgets(line,sizeof(line),f)){
		char *eq=strchr(line,'=');if(line[0]=='#' || !eq){continue;}
		*eq=0;char name[16];if(sscanf(line,"%15s",name)!=1){continue;}
		if(!strcmp(name,"strength")){int v=atoi(eq+1);strength=v<0 ? 0 : v>200 ? 200 : v;continue;}
		struct effect e;int i=haptics_find(name);
		if(i>=0 && parse(eq+1,&e)){fx[i]=e;}
		else{fprintf(stderr,"haptics.conf: bad line for %s\n",name);}
	}
	fclose(f);
}

static int vibe(const uint8_t *pkt,size_t n,uint8_t *res){
	union{struct sockaddr a;struct sockaddr_pn pn;}to={.pn={.spn_family=AF_PHONET,.spn_resource=0x1c}};
	uint8_t m[64]={++tid,0x9e,0,1,100},r[128];unsigned total=((n+0x16+3)&~3u)-0x0c;
	m[6]=total>>8;m[7]=total;m[12]=n>>8;m[13]=n;memcpy(m+14,pkt,n);
	if(sendto(fd,m,n+14,0,&to.a,sizeof(to.pn))<0){return -1;}
	for(int64_t end=now_ms()+300;;){
		struct pollfd w={fd,POLLIN,0};int left=(int)(end-now_ms());
		if(left<=0 || poll(&w,1,left)<=0){return -1;}
		ssize_t got=recv(fd,r,sizeof(r),0);
		if(got<18 || r[0]!=tid || r[1]!=0x9f){continue;}
		if(r[2] || r[3]!=1 || r[14]!=pkt[0] || r[16] || (res && got<21)){return -1;}
		if(res){memcpy(res,r+17,4);}
		return 0;
	}
}

static bool engine(void){
	union{struct sockaddr a;struct sockaddr_pn pn;}local={.pn={.spn_family=AF_PHONET,.spn_dev=0x6c}};
	uint8_t open[6]={0x12},h[4];
	if(device){return true;}
	if(now_ms()<retry){return false;}
	retry=now_ms()+10000;
	if(fd<0){
		fd=socket(AF_PHONET,SOCK_DGRAM|SOCK_CLOEXEC,0);
		if(fd>=0 && bind(fd,&local.a,sizeof(local.pn))){close(fd);fd=-1;}
		if(fd<0){return false;}
	}
	if(vibe(open,sizeof(open),h)){return false;}
	device=h[0]|h[1]<<8|h[2]<<16|(uint32_t)h[3]<<24;
	return true;
}

static void stop_all(void){uint8_t p[6]={0x08};if(device){put32(p+2,device);vibe(p,sizeof(p),NULL);}}

/* past full magnitude a short pulse grows longer instead, up to 3x */
static void play(const struct step *s,int scale){
	uint8_t p[35]={0x1c};int mag=s->mag*scale/100,ms=s->ms;
	if(!engine()){return;}
	if(mag>10000 && ms<=60){ms=ms*(mag>30000 ? 30000 : mag)/10000;}
	put32(p+2,device);put32(p+6,ms);put32(p+10,mag>10000 ? 10000 : mag);p[14]=s->style<<4;
	put32(p+19,s->attack_ms);put32(p+23,s->attack);put32(p+27,s->fade_ms);put32(p+31,s->fade);
	/* a restarted runtime forgets the device: open again once */
	if(vibe(p,sizeof(p),NULL)){device=0;retry=0;if(engine()){put32(p+2,device);vibe(p,sizeof(p),NULL);}}
}

static void wait_until(int64_t t){
	struct timespec ts={t/1000,(long)(t%1000)*1000000};
	while(want<0 && running && now_ms()<t && pthread_cond_timedwait(&wake,&lock,&ts)==0){}
}

static bool textured(void){return tex>=0 && now_ms()<tex_until;}

static void texture(void){
	float l=tex>1 ? 1 : tex;struct step s={.ms=6+(int)(10*l),.mag=3000+(int)(7000*l),.style=2};int scale=strength*level/100;
	running=true;
	pthread_mutex_unlock(&lock);play(&s,scale);pthread_mutex_lock(&lock);
	wait_until(now_ms()+80-(int)(50*l));
}

static void *worker(void *arg){
	(void)arg;
	pthread_mutex_lock(&lock);
	for(;;){
		while(want<0 && !ring && !textured()){pthread_cond_wait(&wake,&lock);}
		if(want<0 && !ring){texture();continue;}
		int e=want>=0 ? want : HAPTIC_RING,scale=strength*level/100;want=-1;running=e!=HAPTIC_RING || ring;
		struct effect f=fx[e];int64_t start=now_ms();
		for(int i=0;i<f.n && want<0 && running;i++){
			wait_until(start+f.s[i].at);
			if(want>=0 || !running){break;}
			pthread_mutex_unlock(&lock);play(&f.s[i],scale);pthread_mutex_lock(&lock);
		}
		wait_until(start+f.length);
		if(e==HAPTIC_RING && (want>=0 || !ring)){pthread_mutex_unlock(&lock);stop_all();pthread_mutex_lock(&lock);}
	}
	return NULL;
}

static void close_device(void){uint8_t p[6]={0x13};if(device && fd>=0){put32(p+2,device);vibe(p,sizeof(p),NULL);}}

static void start(void){
	pthread_condattr_t ca;pthread_t t;pthread_attr_t a;
	pthread_condattr_init(&ca);pthread_condattr_setclock(&ca,CLOCK_MONOTONIC);pthread_cond_init(&wake,&ca);
	pthread_attr_init(&a);pthread_attr_setdetachstate(&a,PTHREAD_CREATE_DETACHED);pthread_attr_setstacksize(&a,64*1024);
	if(!pthread_create(&t,&a,worker,NULL)){atexit(close_device);}
	pthread_attr_destroy(&a);
}

static int setting(const char *key){char v[8];return config_get(key,v,sizeof(v)) ? atoi(v)!=0 : 1;}
static int slider_scale(void){
	char v[8];int x=config_get("vibra_strength",v,sizeof(v)) ? atoi(v) : 50;
	x=x<0 ? 0 : x>100 ? 100 : x;
	return (int)(100*exp2((x-50)/25.0)+.5);
}
void haptics_reload(void){
	int v=setting("vibra"),t=setting("touch_vibra"),l=slider_scale();
	pthread_mutex_lock(&lock);on=v;touch=t;level=l;load();pthread_mutex_unlock(&lock);
}

int haptics_find(const char *name){for(int i=0;i<HAPTIC_COUNT;i++){if(!strcmp(name,names[i])){return i;}}return -1;}
int haptics_length(int effect){return effect>=0 && effect<HAPTIC_COUNT ? fx[effect].length : 0;}

static void feel(int effect,bool allowed){
	if(on<0){haptics_reload();}
	if(!on || effect<0 || effect>=HAPTIC_COUNT || (!allowed && effect<HAPTIC_NOTE && !touch)){return;}
	pthread_once(&once,start);
	pthread_mutex_lock(&lock);want=effect;running=false;pthread_cond_signal(&wake);pthread_mutex_unlock(&lock);
}

void haptics_play(int effect){feel(effect,false);}
void haptics_key(void){feel(HAPTIC_TICK,true);}

void haptics_ring(bool r){
	if(on<0){haptics_reload();}
	if(!on){r=false;}
	pthread_once(&once,start);
	pthread_mutex_lock(&lock);
	if(r!=ring){ring=r;running=r;pthread_cond_signal(&wake);}
	pthread_mutex_unlock(&lock);
}

void haptics_texture(float l){
	if(on<0){haptics_reload();}
	if(l>=0 && (!on || !touch)){return;}
	pthread_once(&once,start);
	pthread_mutex_lock(&lock);
	bool idle=!textured();tex=l;tex_until=l<0 ? 0 : now_ms()+120;
	if(l>=0 && idle){pthread_cond_signal(&wake);}
	pthread_mutex_unlock(&lock);
}
