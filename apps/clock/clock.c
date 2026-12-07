// SPDX-License-Identifier: GPL-2.0-only
/* alarms, a countdown timer and a stopwatch. the shell rings alarms and the timer (alarms.conf),
 * so they go off with the app closed */
#define _GNU_SOURCE
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "app.h"
#include "alarms.h"
#include "config.h"
#include "field.h"
#include "haptics.h"

#define TOP 56
#define ROW 64
#define HEAD 64
#define LAPS 99
#define LAP_ROW 34
#define WHEEL_ROW 34
enum{TAB_ALARMS,TAB_TIMER,TAB_WATCH,NTABS};
enum{G_NONE,G_TAP,G_SCROLL,G_WHEEL,G_SWIPE};
enum{H_TAB,H_ROW,H_SWITCH,H_ADD,H_BACK,H_UP,H_DOWN,H_DAY,H_LABEL,H_DELETE,H_SAVE,H_PRESET,H_START,H_CANCEL,H_PAUSE,H_PLUS,H_WATCH,H_LAP,H_WHEEL};

enum{E_HOUR,E_MINUTE,E_DAY,E_LABEL=E_DAY+7,E_DELETE,E_SAVE,E_COUNT};
enum{W_HOUR,W_MINUTE,W_TH,W_TM,W_TS,NWHEELS};
static const int presets[]={1,5,10,15,30};

struct wheel{struct spring s;float fling;int n,shown;bool flinging;};

static struct alarms al;
static struct hit{int act,arg;float x,y,w,h;}hits[96],held;
static int nhits,tab,sel,gesture,efocus,edit_index,typed,nlaps,fresh=-1,wheel_held=-1;
static bool keys,running,pressing;
static struct spring tabx,sheet,press,run,wrun,lapin,ring,sw[ALARM_LIMIT],grow[ALARM_LIMIT];
static struct scroll list,page,lapl;
static struct wheel wheels[NWHEELS];
static struct alarm draft;
static char label[48];
static struct field label_field;
static double down_x,down_y,last_x,last_y,velocity;
static float scroll_from,wheel_from,efy[E_COUNT],efh[E_COUNT];
static uint32_t moved,started,banked,laps[LAPS],ticked;
static struct timespec loaded;
/* the timer entry typed like a keypad: hhmmss */
static long entry;
/* what an idle screen shows: a step redraws only when it changed */
static long shown;
/* the countdown's digits roll as they change */
static struct{char now[16],old[16];uint32_t at[16];}roll;

/* the list and an open page are drawn in strips, like Settings: no overdraw while it slides */
static float pane0,pane1=1e9;
static void cut(float x0,float y0,float x1,float y1){clip(fmaxf(x0,pane0),y0,fminf(x1,pane1),y1);}
static void pane(float x0,float x1){pane0=x0;pane1=x1;cut(0,0,app_w,app_h);}

static float ease(float t){t=clampf(t,0,1);return 1-(1-t)*(1-t)*(1-t);}
static bool editing(void){return sheet.to>.5f;}
static bool timer_running(void){return al.timer>time(NULL);}

/* the wheels: values grow downwards, ▲ and Up add one */
static float wheel_goal(const struct wheel *w){return w->flinging ? roundf(w->s.x) : w->s.to;}
static int wheel_mod(const struct wheel *w,float p){int v=(int)lroundf(p)%w->n;return v<0 ? v+w->n : v;}
static int wheel_value(const struct wheel *w){return wheel_mod(w,wheel_goal(w));}
static void wheel_jump(struct wheel *w,int v){w->s=(struct spring){(float)v,0,(float)v};w->flinging=false;w->fling=0;w->shown=v;}
static void wheel_to(struct wheel *w,int v){
	int d=v-wheel_value(w);
	if(d>w->n/2){d-=w->n;}else if(d<-w->n/2){d+=w->n;}
	w->flinging=false;w->s.to=roundf(wheel_goal(w))+d;
}
static void wheel_nudge(struct wheel *w,int d){w->flinging=false;w->s.to=roundf(wheel_goal(w))+d;}
static bool wheel_step(struct wheel *w,float dt,bool held){
	bool moving=held;
	if(!held && w->flinging){
		w->s.x+=w->fling*dt;w->fling*=expf(-dt*2.6f);
		if(fabsf(w->fling)<3){w->flinging=false;w->s.v=w->fling;w->s.to=roundf(w->s.x+w->fling*.1f);}
		moving=true;
	}
	if(!held && !w->flinging){moving|=spring_step(&w->s,dt,320);}
	int v=wheel_mod(w,w->s.x);
	if(v!=w->shown){w->shown=v;if(app_ms()-ticked>45){ticked=app_ms();haptics_play(HAPTIC_TICK);}}
	return moving;
}

static void reload(void){
	char path[600];struct stat st;
	if(!config_dir(path,sizeof(path))){return;}
	strncat(path,"/alarms.conf",sizeof(path)-strlen(path)-1);
	if(stat(path,&st)){st.st_mtim=(struct timespec){0};}
	if(st.st_mtim.tv_sec==loaded.tv_sec && st.st_mtim.tv_nsec==loaded.tv_nsec && loaded.tv_sec){return;}
	int was=al.count;
	loaded=st.st_mtim;if(!loaded.tv_sec){loaded.tv_nsec=1;}
	alarms_load(&al);
	/* a switch slides when its alarm toggles; a list that changed length starts settled, a new alarm grows in */
	for(int i=0;i<al.count;i++){
		spring_to(&sw[i],al.list[i].on ? 1 : 0);
		if(al.count!=was && i!=fresh){sw[i].x=sw[i].to;sw[i].v=0;grow[i]=(struct spring){1,0,1};}
	}
	if(sel>al.count){sel=al.count;}
	spring_to(&run,al.timer || al.paused ? 1 : 0);
}

static void error(const char *body){const char *buttons[]={"OK"};modal("Clock",body,buttons,1,NULL);}

/* load, change, save: the shell turns a one-off alarm off once it rang */
static bool store(void){
	if(!alarms_save(&al)){error("Could not save the alarms.");return false;}
	loaded=(struct timespec){0};reload();
	return true;
}

static void hit(int act,int arg,float x,float y,float w,float h){if(nhits<96){hits[nhits++]=(struct hit){act,arg,x,y,w,h};}}
static struct hit *find(double x,double y){
	for(int i=nhits-1;i>=0;i--){struct hit *h=&hits[i];if(x>=h->x && x<h->x+h->w && y>=h->y && y<h->y+h->h){return h;}}
	return NULL;
}
static bool hot(int act,int arg){return pressing && held.act==act && held.arg==arg;}

/* style 0 a tile, 1 the accent */
static void button(float x,float y,float w,float h,uint32_t cp,const char *name,int style,bool down,bool focused,float a){
	if(focused){fill(x-3,y-3,w+6,h+6,13,C_WHITE,C_WHITE,.85f*a);}
	if(style==1){fill(x,y,w,h,10,down ? C_ACCENT2 : C_ACCENT,C_ACCENT2,a);}
	else{fill(x,y,w,h,10,down ? 0x5e5e5e : C_TILE,down ? 0x303030 : C_TILE2,a);}
	float tw=name ? text(F_TEXT,0,-100,name,17,C_WHITE,0,0) : 0;
	bool both=cp && name && w>=tw+52;
	if(cp && (both || !name)){icon(both ? x+w/2-tw/2-8 : x+w/2,y+h/2,cp,22,C_WHITE,a);}
	if(name){text(F_TEXT,both ? x+w/2+12 : x+w/2,y+h/2+6,name,17,C_WHITE,a,1);}
}

static void indicator(const struct scroll *s,float top,float bottom,float ox,bool moving){
	if(s->max<=0){return;}
	float track=bottom-top-8,view=bottom-top,thumb=fmaxf(24,track*view/(view+s->max));
	float y=top+4+(track-thumb)*clampf(s->x/s->max,0,1);
	fill(ox+app_w-6,y,3,thumb,1.5f,C_WHITE,C_WHITE,moving ? .6f : .3f);
}

static void toggle(float x,float y,float k,float a){
	fill(x,y,52,30,15,C_TILE,C_TILE2,a);
	if(k>0){fill(x,y,52,30,15,C_ACCENT,C_ACCENT2,a*clampf(k,0,1));}
	fill(x+3+22*k,y+3,24,24,12,C_WHITE,0xdddddd,a);
}

static void duration(char *out,size_t n,long s){
	if(s>=3600){snprintf(out,n,"%ld:%02ld:%02ld",s/3600,s/60%60,s%60);}
	else{snprintf(out,n,"%02ld:%02ld",s/60,s%60);}
}

/* the clock comes from Symbian at the handoff: a 1970 clock means it never got one */
static bool clock_set(time_t now){return now>1700000000;}

static void summary(char *out,size_t n,time_t now){
	time_t next=alarms_next(&al,now);
	if(!clock_set(now)){snprintf(out,n,"The clock is not set: alarms wait for it");return;}
	if(!next){snprintf(out,n,al.count ? "No alarms on" : "No alarms yet");return;}
	long m=(next-now+59)/60;
	if(m<60){snprintf(out,n,"Next alarm in %ld min",m);}
	else if(m<24*60){snprintf(out,n,"Next alarm in %ld h %ld min",m/60,m%60);}
	else{snprintf(out,n,"Next alarm in %ld d %ld h",m/1440,m/60%24);}
}

/* a wheel's rows on a cylinder: they squeeze and fade towards its edges */
static void wheel_draw(struct wheel *w,float cx,float cy,int rows,float rh,int size,const char *unit,float a){
	float step=1.4f/(rows+1),r=rh/sinf(step);int half=rows/2+2;
	cut(cx-60,cy-rh*rows/2.f,cx+60,cy+rh*rows/2.f);
	for(int k=-half;k<=half;k++){
		float idx=floorf(w->s.x)+k,off=idx-w->s.x,th=off*step;
		if(fabsf(th)>=1.45f){continue;}
		float y=cy+sinf(th)*r,c=cosf(th)*clampf((rh*rows/2.f-fabsf(y-cy))/(rh*.7f),0,1);
		char v[4];snprintf(v,sizeof(v),"%02d",wheel_mod(w,idx));
		text(F_LIGHT,cx-(unit ? 8 : 0),y+size*.36f,v,size,C_WHITE,a*(fabsf(off)<.5f ? 1 : .55f)*c*c,1);
	}
	cut(0,0,app_w,app_h);
	if(unit){text(F_TEXT,cx+20,cy+6,unit,14,C_WHITE,.6f*a,0);}
}

static void draw_tabs(float ox,bool front){
	static const char *const names[]={"Alarms","Timer","Stopwatch"};
	static const uint32_t icons[]={0xe855,0xe425,0xe01b};
	float w=fminf(app_w-24,480),x0=ox+(app_w-w)/2,tw=w/NTABS;
	fill(x0,8,w,40,10,C_TILE,C_TILE2,1);
	fill(x0+clampf(tabx.x,0,NTABS-1)*tw,8,tw,40,10,C_ACCENT,C_ACCENT2,1);
	for(int i=0;i<NTABS;i++){
		float x=x0+i*tw;
		if(hot(H_TAB,i) && i!=tab){fill(x+2,10,tw-4,36,9,0x5e5e5e,0x303030,1);}
		float lw=text(F_TEXT,0,-100,names[i],16,C_WHITE,0,0);
		bool room=tw>lw+46;
		if(room){icon(x+tw/2-lw/2-8,28,icons[i],19,C_WHITE,1);}
		text(F_TEXT,room ? x+tw/2+11 : x+tw/2,34,names[i],16,C_WHITE,1,1);
		if(front){hit(H_TAB,i,x,4,tw,48);}
	}
}

static void draw_alarms(float ox,bool front){
	time_t now=time(NULL);char line[96];
	summary(line,sizeof(line),now);
	text(F_TEXT,ox+18,TOP+14,line,15,C_WHITE,.6f,0);
	float top=TOP+24;
	cut(ox,top,ox+app_w,app_h);
	float y=top-list.x;
	for(int i=0;i<al.count;i++){
		const struct alarm *x=&al.list[i];float g=clampf(grow[i].x,0,1),h=ROW*g,k=clampf(sw[i].x,0,1),a=(.45f+.55f*k)*g;
		if(y+h>=top && y<app_h && g>0){
			bool picked=front && keys && sel==i;
			if(front && (hot(H_ROW,i) || picked)){fill(ox+6,y+2,app_w-12,h-4,10,C_SELECT,C_SELECT2,.35f*(picked ? 1 : press.x));}
			char hm[8],days[48],sub[112];
			snprintf(hm,sizeof(hm),"%02d:%02d",x->hour,x->minute);
			alarm_days(x->days,days,sizeof(days));
			snprintf(sub,sizeof(sub),*x->label ? "%s · %s" : "%s",days,x->label);
			float dy=(1-g)*-12;
			text(F_LIGHT,ox+18,y+38+dy,hm,32,C_WHITE,a,0);
			cut(ox,top,ox+app_w-82,app_h);text(F_TEXT,ox+18,y+57+dy,sub,15,C_WHITE,.65f*a,0);cut(ox,top,ox+app_w,app_h);
			toggle(ox+app_w-68,y+17+dy,k,g);
			fill(ox+14,y+h-1,app_w-28,1,0,C_WHITE,C_WHITE,.12f*g);
			if(front){hit(H_ROW,i,ox,fmaxf(y,top),app_w-86,h);hit(H_SWITCH,i,ox+app_w-86,fmaxf(y,top),86,h);}
		}
		y+=h;
	}
	float w=170;y+=14;
	if(al.count<ALARM_LIMIT){
		button(ox+(app_w-w)/2,y,w,44,0xe145,"Add alarm",1,hot(H_ADD,0),front && keys && sel==al.count,1);
		if(front){hit(H_ADD,0,ox+(app_w-w)/2,y,w,44);}
	}
	list.max=fmaxf(0,y+list.x+44+14-app_h);
	cut(0,0,app_w,app_h);
	indicator(&list,top,app_h,ox,scroll_moving(&list) || gesture==G_SCROLL);
}

static long timer_entry(void){return wheel_value(&wheels[W_TH])*3600L+wheel_value(&wheels[W_TM])*60L+wheel_value(&wheels[W_TS]);}
static void timer_set(long s){
	if(s>23*3600+59*60+59){s=23*3600+59*60+59;}
	wheel_to(&wheels[W_TH],(int)(s/3600));wheel_to(&wheels[W_TM],(int)(s/60%60));wheel_to(&wheels[W_TS],(int)(s%60));
}

/* the countdown's digits: each one that changes rolls in from above */
static void roll_draw(float cx,float base,const char *s,int size,float a){
	uint32_t now=app_ms();size_t n=strlen(s);
	float cell=text(F_LIGHT,0,-200,"0",size,C_WHITE,0,0),colon=text(F_LIGHT,0,-200,":",size,C_WHITE,0,0),total=0;
	for(size_t i=0;i<n;i++){total+=s[i]==':' ? colon : cell;}
	float x=cx-total/2;
	for(size_t i=0;i<n && i<sizeof(roll.now)-1;i++){
		if(roll.now[i]!=s[i]){roll.old[i]=roll.now[i];roll.now[i]=s[i];roll.at[i]=now;}
		float w=s[i]==':' ? colon : cell,t=roll.old[i] ? ease((now-roll.at[i])/260.f) : 1;
		char c[2]={s[i],0},o[2]={roll.old[i],0};
		cut(x,base-size*.95f,x+w,base+size*.2f);
		if(t<1){text(F_LIGHT,x+w/2,base+size*.8f*t,o,size,C_WHITE,a*(1-t),1);}
		text(F_LIGHT,x+w/2,base-size*.8f*(1-t),c,size,C_WHITE,a*t,1);
		if(t>=1){roll.old[i]=0;}
		x+=w;
	}
	roll.now[n<sizeof(roll.now) ? n : sizeof(roll.now)-1]=0;
	cut(0,0,app_w,app_h);
}
static bool rolling(void){for(int i=0;roll.now[i];i++){if(roll.old[i]){return true;}}return false;}

static void draw_timer(float ox,bool front){
	static const char *const units[]={"h","m","s"};
	time_t now=time(NULL);float cx=ox+app_w/2.f,k=clampf(run.x,0,1);
	if(k<1){
		/* the entry: wheels, presets, start */
		float a=1-k,room=app_h-TOP-44-56-14;
		int rows=room>=170 ? 5 : 3;float rh=fminf(40,room/rows),ph=rows*rh,y=TOP+6-16*k,cy=y+ph/2,ww=78,gap=12;
		fill(cx-(3*ww+2*gap)/2-6,cy-rh/2,3*ww+2*gap+12,rh,10,C_TILE,C_TILE2,a);
		for(int i=0;i<3;i++){
			float x=cx+(i-1)*(ww+gap);
			if(front && keys && sel==i){fill(x-ww/2-3,cy-rh/2-3,ww+6,rh+6,13,C_WHITE,C_WHITE,.5f*a);}
			wheel_draw(&wheels[W_TH+i],x,cy,rows,rh,(int)fminf(rh*.8f,30),units[i],a);
			if(front && k<.5f){hit(H_WHEEL,W_TH+i,x-ww/2,y,ww,ph);}
		}
		y+=ph+8;
		float pw=fminf(72,(app_w-24-4*6)/5.f),x0=cx-(5*pw+4*6)/2;
		for(int i=0;i<5;i++){
			char p[12];snprintf(p,sizeof(p),pw>=66 ? "%d min" : "%d",presets[i]);float x=x0+i*(pw+6);
			button(x,y,pw,36,0,p,0,hot(H_PRESET,i),front && keys && sel==3+i,a);if(front && k<.5f){hit(H_PRESET,i,x,y,pw,36);}
		}
		y+=36+12;
		bool can=timer_entry()>0;
		button(cx-75,y,150,44,0xe037,"Start",1,hot(H_START,0),front && keys && sel==8,a*(can ? 1 : .42f));
		if(front && k<.5f && can){hit(H_START,0,cx-75,y,150,44);}
	}
	if(k>0){
		/* running or paused: a ring of 60 dots, the rolling countdown, cancel, pause, a minute more */
		long left=al.timer ? (long)(al.timer>now ? al.timer-now : 0) : al.paused;
		float d=fminf(app_h-TOP-44-28,app_w-60),cy=TOP+8+d/2+(1-k)*24,r=d/2-5,f=clampf(ring.x,0,1);
		for(int i=0;i<60;i++){
			float th=i*(float)M_PI/30,x=cx+sinf(th)*r,y=cy-cosf(th)*r,lit=clampf(f*60-i,0,1);
			fill(x-2.5f,y-2.5f,5,5,2.5f,C_TILE,C_TILE2,k);
			if(lit>0){fill(x-2.5f,y-2.5f,5,5,2.5f,C_ACCENT,C_ACCENT2,k*lit);}
		}
		char t[24];duration(t,sizeof(t),left);
		int size=(int)clampf(d*.24f,28,60);
		roll_draw(cx,cy+size*.3f,t,size,k);
		char end[32]="Paused";
		if(al.timer){struct tm tm;localtime_r(&al.timer,&tm);strftime(end,sizeof(end),"Ends at %H:%M",&tm);}
		text(F_TEXT,cx,cy+size*.3f+24,end,14,C_WHITE,.6f*k,1);
		float bw=fminf(118,(app_w-24-16)/3.f),y=TOP+8+d+12+(1-k)*24;
		button(cx-bw*1.5f-8,y,bw,44,0xe5cd,"Cancel",0,hot(H_CANCEL,0),front && keys && sel==0,k);
		button(cx-bw/2,y,bw,44,al.paused ? 0xe037 : 0xe034,al.paused ? "Resume" : "Pause",1,hot(H_PAUSE,0),front && keys && sel==1,k);
		button(cx+bw/2+8,y,bw,44,0xe145,"1 min",0,hot(H_PLUS,0),front && keys && sel==2,k);
		if(front && k>.5f){hit(H_CANCEL,0,cx-bw*1.5f-8,y,bw,44);hit(H_PAUSE,0,cx-bw/2,y,bw,44);hit(H_PLUS,0,cx+bw/2+8,y,bw,44);}
		if(al.timer && front){struct timespec ts;clock_gettime(CLOCK_REALTIME,&ts);app_wake(1000-ts.tv_nsec/1000000+5);}
	}
}

static uint32_t watch_ms(void){return banked+(running ? app_ms()-started : 0);}
static void stopwatch(char *out,size_t n,uint32_t ms){
	if(ms>=3600000){snprintf(out,n,"%u:%02u:%02u",ms/3600000,ms/60000%60,ms/1000%60);}
	else{snprintf(out,n,"%02u:%02u.%02u",ms/60000,ms/1000%60,ms/10%100);}
}

static void draw_watch(float ox,bool front){
	float cx=ox+app_w/2.f,size=clampf((app_h-TOP)*.2f,40,64),y=TOP+8+size,bw=fminf(140,(app_w-40)/2.f),k=clampf(wrun.x,0,1);
	char t[24];uint32_t ms=watch_ms();
	stopwatch(t,sizeof(t),ms);
	text(F_LIGHT,cx,y,t,(int)size,C_WHITE,1,1);
	y+=16;
	bool lap=running || !ms;
	button(cx-bw-8,y,bw,44,lap ? 0xe55f : 0xe042,lap ? "Lap" : "Reset",0,hot(H_LAP,0),front && keys && sel==0,running || ms ? 1 : .42f);
	/* start (accent) turns into stop (red) */
	button(cx+8,y,bw,44,0,NULL,1,hot(H_WATCH,0),front && keys && sel==1,1);
	if(k>0){fill(cx+8,y,bw,44,10,hot(H_WATCH,0) ? 0x782525 : 0xb84141,0x782525,k);}
	const char *go=running ? "Stop" : "Start";float tw=text(F_TEXT,0,-100,go,17,C_WHITE,0,0);
	icon(cx+8+bw/2-tw/2-8,y+22,running ? 0xe034 : 0xe037,22,C_WHITE,1);text(F_TEXT,cx+8+bw/2+12,y+28,go,17,C_WHITE,1,1);
	if(front){hit(H_LAP,0,cx-bw-8,y,bw,44);hit(H_WATCH,0,cx+8,y,bw,44);}
	float top=y+44+10;
	if(!nlaps){lapl.max=0;return;}
	cut(ox,top,ox+app_w,app_h);
	uint32_t best=UINT32_MAX,worst=0;
	for(int i=0;i<nlaps;i++){uint32_t d=laps[i]-(i ? laps[i-1] : 0);if(d<best){best=d;}if(d>worst){worst=d;}}
	/* the newest lap slides in on top */
	float ry=top-lapl.x-(1-clampf(lapin.x,0,1))*LAP_ROW;
	for(int i=nlaps-1;i>=0;i--,ry+=LAP_ROW){
		if(ry+LAP_ROW<top || ry>app_h){continue;}
		char n[16],lt[24],total[24];uint32_t d=laps[i]-(i ? laps[i-1] : 0);
		float a=i==nlaps-1 ? clampf(lapin.x,0,1) : 1;
		uint32_t c=nlaps>=3 && d==best ? 0x5fd38a : nlaps>=3 && d==worst ? 0xff7070 : C_WHITE;
		snprintf(n,sizeof(n),"Lap %d",i+1);stopwatch(lt,sizeof(lt),d);stopwatch(total,sizeof(total),laps[i]);
		text(F_TEXT,ox+20,ry+23,n,16,C_WHITE,.65f*a,0);
		text(F_TEXT,cx,ry+23,lt,16,c,a,1);
		text(F_TEXT,ox+app_w-20,ry+23,total,16,C_WHITE,.65f*a,2);
		fill(ox+14,ry+LAP_ROW-1,app_w-28,1,0,C_WHITE,C_WHITE,.12f*a);
	}
	lapl.max=fmaxf(0,nlaps*LAP_ROW-(app_h-top));
	cut(0,0,app_w,app_h);
	indicator(&lapl,top,app_h,ox,scroll_moving(&lapl) || gesture==G_SCROLL);
}

static void draw_editor(float ox,bool front){
	background();
	/* the header of a Settings page, save on the right */
	fill(ox+14,16,40,40,20,C_BUBBLE,C_BUBBLE,.82f);
	icon(ox+34,36,0xe5c4,24,C_WHITE,1);
	text(F_LIGHT,ox+68,46,edit_index<0 ? "New alarm" : "Edit alarm",28,C_WHITE,1,0);
	button(ox+app_w-108,16,96,40,0xe5ca,"Save",1,hot(H_SAVE,0),front && keys && efocus==E_SAVE,1);
	if(front){hit(H_BACK,0,ox,0,64,HEAD);hit(H_SAVE,0,ox+app_w-112,12,104,48);}
	cut(ox,HEAD,ox+app_w,app_h);
	float cx=ox+app_w/2.f,base=HEAD+6,y=base-page.x;
	int rows=app_h-HEAD>=250 ? 5 : 3;float rh=WHEEL_ROW,ph=rows*rh,cy=y+ph/2;
	/* [▲▼] hours : minutes [▲▼] */
	float ww=86,x0=cx-142;
	fill(x0+42,cy-rh/2,2*ww+28,rh,10,C_TILE,C_TILE2,1);
	for(int c=0;c<2;c++){
		float wx=c ? x0+46+ww+20+ww/2 : x0+46+ww/2,ax=c ? x0+46+2*ww+20+10 : x0;
		if(front && keys && efocus==c){fill(wx-ww/2-3,cy-rh/2-3,ww+6,rh+6,13,C_WHITE,C_WHITE,.5f);}
		wheel_draw(&wheels[c],wx,cy,rows,rh,30,NULL,1);
		button(ax,cy-40,36,36,0xe5ce,NULL,0,hot(H_UP,c),false,1);
		button(ax,cy+4,36,36,0xe5cf,NULL,0,hot(H_DOWN,c),false,1);
		if(front){hit(H_WHEEL,c,wx-ww/2,fmaxf(y,HEAD),ww,ph);hit(H_UP,c,ax-4,cy-44,44,44);hit(H_DOWN,c,ax-4,cy,44,44);}
		efy[c]=base;efh[c]=ph;
	}
	text(F_LIGHT,cx,cy+10,":",30,C_WHITE,.7f,1);
	y+=ph+16;
	text(F_TEXT,ox+18,y+4,"Repeat",15,C_WHITE,.6f,0);
	char days[48];alarm_days(draft.days,days,sizeof(days));text(F_TEXT,ox+app_w-18,y+4,days,15,C_WHITE,.6f,2);
	float chip=fminf(38,(app_w-24-6*6)/7.f),d0=cx-(7*chip+6*6)/2;
	for(int i=0;i<7;i++){
		float x=d0+i*(chip+6);bool on=draft.days&1<<i;char d[2]={"MTWTFSS"[i],0};
		button(x,y+14,chip,chip,0,d,on ? 1 : 0,hot(H_DAY,i),front && keys && efocus==E_DAY+i,1);
		if(front){hit(H_DAY,i,x-3,y+10,chip+6,chip+8);}
		efy[E_DAY+i]=y+14+page.x;efh[E_DAY+i]=chip;
	}
	y+=14+chip+18;
	text(F_TEXT,ox+18,y+4,"Label",15,C_WHITE,.6f,0);
	field_draw(&label_field,ox+12,y+12,app_w-24,44,19,"Alarm",efocus==E_LABEL,false);
	if(front){hit(H_LABEL,0,ox+12,y+12,app_w-24,44);}
	efy[E_LABEL]=y+12+page.x;efh[E_LABEL]=44;
	y+=12+44+16;
	if(edit_index>=0){
		button(cx-70,y,140,44,0xe872,"Delete",0,hot(H_DELETE,0),front && keys && efocus==E_DELETE,1);
		if(front){hit(H_DELETE,0,cx-70,y,140,44);}
		efy[E_DELETE]=y+page.x;efh[E_DELETE]=44;
		y+=44+16;
	}
	float kb=efocus==E_LABEL ? keyboard_height() : 0;
	page.max=fmaxf(0,y+page.x-app_h+kb);
	cut(0,0,app_w,app_h);
	indicator(&page,HEAD,app_h-kb,ox,scroll_moving(&page) || gesture==G_SCROLL);
	if(front && efocus==E_LABEL){keyboard_draw(false);}
}

static long showing(void){
	time_t now=time(NULL);
	if(editing()){return -1;}
	if(tab==TAB_TIMER){return al.timer>now ? (long)(al.timer-now) : -2-al.paused;}
	return tab==TAB_ALARMS ? (long)(now/60) : -3;
}

void app_draw(void){
	nhits=0;shown=showing();
	app_numeric((editing() && efocus<=E_MINUTE) || (!editing() && tab==TAB_TIMER && !timer_running() && !al.paused));
	/* the raw spring, past 0 and 1: the page overshoots and recoils like a Settings page */
	float s=sheet.x,px=app_w*(1-s);
	if(px>0){
		/* the tabs side by side, the editor pushes them a third aside */
		float shift=-app_w*.3f*s;
		pane(0,px);background();
		for(int i=0;i<NTABS;i++){
			float ox=(i-tabx.x)*app_w+shift;
			if(ox<=-app_w || ox>=app_w){continue;}
			bool front=i==tab && !editing();
			if(i==TAB_ALARMS){draw_alarms(ox,front);}
			else if(i==TAB_TIMER){draw_timer(ox,front);}
			else{draw_watch(ox,front);}
		}
		draw_tabs(shift,!editing());
		if(s>0){fill(0,0,px,app_h,0,0,0,.5f*clampf(s,0,1));}
	}
	if(px<app_w){pane(px,app_w);draw_editor(px,editing());}
	pane(0,1e9);
}

static void open_editor(int i){
	edit_index=i;efocus=E_HOUR;typed=0;page=(struct scroll){0};spring_to(&sheet,1);
	if(i>=0){draft=al.list[i];}
	else{
		time_t now=time(NULL);struct tm tm;localtime_r(&now,&tm);
		draft=(struct alarm){clock_set(now) ? (tm.tm_hour+1)%24 : 7,0,0,true,""};
	}
	wheel_jump(&wheels[W_HOUR],draft.hour);wheel_jump(&wheels[W_MINUTE],draft.minute);
	snprintf(label,sizeof(label),"%s",draft.label);field_init(&label_field,label,sizeof(label),false);
}

static void close_editor(void){spring_to(&sheet,0);efocus=E_HOUR;}

static void save_editor(void){
	reload();
	draft.hour=wheel_value(&wheels[W_HOUR]);draft.minute=wheel_value(&wheels[W_MINUTE]);
	snprintf(draft.label,sizeof(draft.label),"%s",label);draft.on=true;
	if(edit_index>=0 && edit_index<al.count){al.list[edit_index]=draft;}
	else if(al.count<ALARM_LIMIT){sel=fresh=al.count;grow[fresh]=(struct spring){0,0,1};sw[fresh]=(struct spring){1,0,1};al.list[al.count++]=draft;}
	if(store()){close_editor();haptics_play(HAPTIC_CONFIRM);}
	fresh=-1;
}

static void delete_answer(int answer){
	if(answer!=1 || edit_index<0 || edit_index>=al.count){return;}
	reload();
	memmove(al.list+edit_index,al.list+edit_index+1,(al.count-edit_index-1)*sizeof(*al.list));
	al.count--;
	if(store()){close_editor();if(sel>al.count){sel=al.count;}}
}

static void toggle_alarm(int i){
	reload();
	if(i<0 || i>=al.count){return;}
	al.list[i].on=!al.list[i].on;
	haptics_play(al.list[i].on ? HAPTIC_ON : HAPTIC_OFF);
	store();
}

static void start_timer(void){
	long s=timer_entry();
	if(!s){return;}
	reload();al.timer=time(NULL)+s;al.total=s;al.paused=0;ring.x=ring.to=1;store();sel=1;typed=0;
	haptics_play(HAPTIC_CONFIRM);
}

/* the controls left and right walk on the current tab */
static int controls(void){
	if(tab==TAB_TIMER){return timer_running() || al.paused ? 3 : 9;}
	return tab==TAB_WATCH ? 2 : 0;
}

static void set_tab(int t){
	if(t<0 || t>=NTABS){spring_to(&tabx,tab);return;}
	tab=t;sel=0;spring_to(&tabx,t);typed=0;
}

static void activate(int act,int arg){
	switch(act){
	case H_TAB:set_tab(arg);break;
	case H_ROW:sel=arg;open_editor(arg);break;
	case H_SWITCH:sel=arg;toggle_alarm(arg);break;
	case H_ADD:open_editor(-1);break;
	case H_BACK:if(editing()){close_editor();}else{app_quit();}break;
	case H_UP:case H_DOWN:efocus=arg;typed=0;wheel_nudge(&wheels[arg],act==H_UP ? 1 : -1);break;
	case H_DAY:efocus=E_DAY+arg;draft.days^=1<<arg;haptics_play(HAPTIC_TICK);break;
	case H_LABEL:efocus=E_LABEL;field_end(&label_field);break;
	case H_DELETE:{const char *buttons[]={"Cancel","Delete"};modal("Delete alarm?","This alarm will not ring again.",buttons,2,delete_answer);break;}
	case H_SAVE:save_editor();break;
	case H_PRESET:timer_set(presets[arg]*60L);typed=0;break;
	case H_START:start_timer();break;
	case H_CANCEL:reload();al.timer=0;al.paused=0;store();sel=1;haptics_play(HAPTIC_CLICK);break;
	case H_PAUSE:
		reload();
		if(al.paused){al.timer=time(NULL)+al.paused;al.paused=0;}
		else if(al.timer){long left=(long)(al.timer-time(NULL));al.paused=left>0 ? left : 1;al.timer=0;}
		store();haptics_play(HAPTIC_CLICK);
		break;
	case H_PLUS:reload();if(al.timer){al.timer+=60;al.total+=60;store();}else if(al.paused){al.paused+=60;al.total+=60;store();}break;
	case H_WATCH:
		if(running){banked=watch_ms();running=false;}
		else{started=app_ms();running=true;}
		spring_to(&wrun,running ? 1 : 0);haptics_play(HAPTIC_CLICK);
		break;
	case H_LAP:
		if(running){if(nlaps<LAPS){laps[nlaps++]=watch_ms();lapin.x=0;lapin.to=1;lapl.x=0;}}
		else{banked=0;nlaps=0;lapl=(struct scroll){0};}
		haptics_play(HAPTIC_TICK);
		break;
	}
	app_redraw();
}

bool app_step(float dt){
	reload();
	bool m=spring_step(&tabx,dt,260);
	m|=spring_step(&sheet,dt,260);
	m|=spring_step(&press,dt,900);
	m|=spring_step(&run,dt,200);
	m|=spring_step(&wrun,dt,300);
	m|=spring_step(&lapin,dt,260);
	for(int i=0;i<al.count;i++){m|=spring_step(&sw[i],dt,500);m|=spring_step(&grow[i],dt,200);}
	for(int i=0;i<NWHEELS;i++){m|=wheel_step(&wheels[i],dt,wheel_held==i);}
	if(gesture!=G_SCROLL){
		scroll_step(&list,dt);scroll_step(&page,dt);scroll_step(&lapl,dt);
		m|=scroll_moving(&list) || scroll_moving(&page) || scroll_moving(&lapl);
	}
	/* the ring eases into each second's fraction */
	long total=al.total>0 ? al.total : 1,left=al.timer ? (long)(al.timer-time(NULL)) : al.paused;
	spring_to(&ring,clampf((float)left/total,0,1));
	m|=spring_step(&ring,dt,120);
	m|=rolling();
	if(!editing() && tab==TAB_WATCH && running){return true;}
	if(!editing() && tab==TAB_ALARMS){struct timespec ts;clock_gettime(CLOCK_REALTIME,&ts);app_wake((60-ts.tv_sec%60)*1000-ts.tv_nsec/1000000+20);}
	return m || showing()!=shown;
}

static struct scroll *scrolled(void){return editing() ? &page : tab==TAB_WATCH ? &lapl : &list;}

void app_touch(int state,double x,double y){
	if(editing() && efocus==E_LABEL && keyboard_touch(state,x,y,false)){return;}
	struct scroll *s=scrolled();
	if(state==T_DOWN){
		keys=false;down_x=last_x=x;down_y=last_y=y;velocity=0;moved=app_ms();scroll_from=s->x;s->v=0;
		struct hit *h=find(x,y);pressing=h!=NULL;gesture=G_TAP;held=h ? *h : (struct hit){-1,-1,0,0,0,0};
		if(h && h->act==H_ROW){press.x=0;spring_to(&press,1);}
		if(h && h->act==H_WHEEL){
			struct wheel *w=&wheels[h->arg];
			wheel_held=h->arg;w->flinging=false;w->s.v=0;wheel_from=w->s.x;
			if(editing()){efocus=h->arg;}
			typed=0;
		}
		app_redraw();return;
	}
	if(state==T_MOVE){
		uint32_t now=app_ms();float dt=(now-moved)/1000.f;
		if(gesture==G_TAP && wheel_held>=0 && fabs(y-down_y)>6){gesture=G_WHEEL;pressing=false;}
		else if(gesture==G_TAP && !editing() && fabs(x-down_x)>12 && fabs(x-down_x)>fabs(y-down_y)*1.2){gesture=G_SWIPE;pressing=false;spring_to(&press,0);wheel_held=-1;}
		else if(gesture==G_TAP && wheel_held<0 && fabs(y-down_y)>10 && fabs(y-down_y)>fabs(x-down_x)){gesture=G_SCROLL;pressing=false;spring_to(&press,0);}
		if(gesture==G_WHEEL){
			struct wheel *w=&wheels[wheel_held];
			if(dt>.0005f){velocity=velocity*.4+((last_y-y)/WHEEL_ROW/dt)*.6;}
			w->s.x=wheel_from+(float)(down_y-y)/WHEEL_ROW;w->s.to=w->s.x;
		}
		else if(gesture==G_SWIPE){
			if(dt>.0005f){velocity=velocity*.4+((last_x-x)/app_w/dt)*.6;}
			float t=tab+(float)(down_x-x)/app_w;
			tabx.x=t<0 ? t*.3f : t>NTABS-1 ? NTABS-1+(t-NTABS+1)*.3f : t;tabx.v=0;
		}
		else if(gesture==G_SCROLL){
			if(dt>.0005f){velocity=velocity*.4+((last_y-y)/dt)*.6;}
			s->x=scroll_rubber(s,scroll_from-(float)(y-down_y));
		}
		moved=now;last_x=x;last_y=y;
		app_redraw();return;
	}
	if(state==T_UP && gesture==G_WHEEL && wheel_held>=0){
		struct wheel *w=&wheels[wheel_held];
		if(fabs(velocity)>3){w->flinging=true;w->fling=(float)velocity;}
		else{w->s.to=roundf(w->s.x);w->s.v=(float)velocity;}
	}
	else if(state==T_UP && gesture==G_SWIPE){
		float t=tabx.x+(float)velocity*.15f;
		set_tab((int)clampf(roundf(t),fmaxf(0,tab-1),fminf(NTABS-1,tab+1)));
	}
	else if(state==T_UP && gesture==G_SCROLL){s->v=(float)velocity;}
	else if(state==T_UP && gesture==G_TAP && wheel_held>=0){
		/* a tap on a row above or below the middle turns the wheel there */
		struct hit *h=find(x,y);
		if(h && h->act==H_WHEEL){int off=(int)lroundf((float)(y-(h->y+h->h/2))/WHEEL_ROW);if(off){wheel_nudge(&wheels[wheel_held],off);}}
	}
	else if(state==T_UP && gesture==G_TAP && pressing){struct hit *h=find(x,y);if(h && h->act==held.act && h->arg==held.arg){activate(held.act,held.arg);}}
	if(state==T_CANCEL && gesture==G_SWIPE){spring_to(&tabx,tab);}
	gesture=G_NONE;pressing=false;wheel_held=-1;spring_to(&press,0);app_redraw();
}

static void type_time(const char *s){
	for(;*s;s++){
		if(*s<'0' || *s>'9'){continue;}
		struct wheel *w=&wheels[efocus];int max=efocus==E_HOUR ? 23 : 59;
		int v=typed ? wheel_value(w)*10+(*s-'0') : *s-'0';
		wheel_to(w,v>max ? *s-'0' : v);typed++;
		if(typed==2){typed=0;if(efocus==E_HOUR){efocus=E_MINUTE;}}
	}
}

static void editor_key(uint32_t key){
	if(key==KEY_ESC){close_editor();return;}
	bool enter=key==KEY_ENTER || key==KEY_KPENTER || key==KEY_OK;
	if(efocus==E_LABEL && !enter && key!=KEY_UP && key!=KEY_DOWN && key!=KEY_TAB){field_key(&label_field,key);return;}
	if(efocus<=E_MINUTE && (key==KEY_UP || key==KEY_DOWN)){wheel_nudge(&wheels[efocus],key==KEY_UP ? 1 : -1);typed=0;return;}
	int was=efocus;
	if(key==KEY_RIGHT || key==KEY_DOWN || key==KEY_TAB){efocus=(efocus+1)%E_COUNT;if(efocus==E_DELETE && edit_index<0){efocus=E_SAVE;}}
	else if(key==KEY_LEFT || key==KEY_UP){efocus=(efocus+E_COUNT-1)%E_COUNT;if(efocus==E_DELETE && edit_index<0){efocus=E_LABEL;}}
	else if(enter){
		if(efocus<E_DAY || efocus==E_LABEL){efocus++;if(efocus==E_DELETE && edit_index<0){efocus=E_SAVE;}}
		else if(efocus<E_LABEL){activate(H_DAY,efocus-E_DAY);}
		else{activate(efocus==E_SAVE ? H_SAVE : H_DELETE,0);}
	}
	else if(key==KEY_SPACE && efocus>=E_DAY && efocus<E_LABEL){activate(H_DAY,efocus-E_DAY);}
	if(efocus!=was){typed=0;}
	/* the focused part comes into view, save sits in the header */
	if(efocus==E_SAVE){return;}
	float top=efy[efocus]-HEAD-12,bottom=efy[efocus]+efh[efocus]+12-app_h+(efocus==E_LABEL ? keyboard_height() : 0);
	if(top<page.x){page.x=fmaxf(0,top);}
	else if(bottom>page.x){page.x=fminf(page.max,bottom);}
	page.v=0;
}

void app_key(uint32_t key){
	keys=true;
	if(editing()){editor_key(key);app_redraw();return;}
	if(key==KEY_ESC){app_quit();return;}
	bool enter=key==KEY_ENTER || key==KEY_KPENTER || key==KEY_OK,set=tab==TAB_TIMER && (timer_running() || al.paused);
	/* left and right walk a tab's controls and spill over into the next tab at either end */
	if(key==KEY_LEFT || key==KEY_RIGHT){
		int d=key==KEY_LEFT ? -1 : 1,was=tab;
		if(sel+d>=0 && sel+d<controls()){sel+=d;}
		else{set_tab(tab+d);if(d<0 && tab!=was && controls()){sel=controls()-1;}}
		app_redraw();return;
	}
	if(tab==TAB_ALARMS){
		if(key==KEY_UP && sel>0){sel--;}
		else if(key==KEY_DOWN && sel<al.count){sel++;}
		else if(enter){if(sel<al.count){open_editor(sel);}else{open_editor(-1);}}
		else if(key==KEY_SPACE && sel<al.count){toggle_alarm(sel);}
		else if((key==KEY_DELETE || key==KEY_BACKSPACE) && sel<al.count){edit_index=sel;activate(H_DELETE,0);}
		float y=sel*ROW,view=app_h-TOP-24;
		if(y<list.x){list.x=y;}else if(y+ROW+58>list.x+view){list.x=y+ROW+58-view;}
		list.x=clampf(list.x,0,list.max);list.v=0;
	}
	else if(tab==TAB_TIMER){
		/* focus: 0-2 the wheels, 3-7 the presets, 8 start */
		if(set){if(enter){activate(sel==0 ? H_CANCEL : sel==1 ? H_PAUSE : H_PLUS,0);}}
		else if(key==KEY_BACKSPACE){entry/=10;typed=entry!=0;timer_set(entry/10000*3600+entry/100%100*60+entry%100);}
		else if((key==KEY_UP || key==KEY_DOWN) && sel<=2){wheel_nudge(&wheels[W_TH+sel],key==KEY_UP ? 1 : -1);typed=0;}
		else if(key==KEY_UP){sel=sel==8 ? 5 : 1;}
		else if(key==KEY_DOWN){sel=8;}
		else if(enter && sel>=3 && sel<=7){activate(H_PRESET,sel-3);sel=8;}
		else if(enter){start_timer();}
	}
	else{
		if(key==KEY_UP || key==KEY_DOWN){lapl.x=clampf(lapl.x+(key==KEY_DOWN ? LAP_ROW : -LAP_ROW),0,lapl.max);lapl.v=0;}
		else if(enter){activate(sel ? H_WATCH : H_LAP,0);}
		else if(key==KEY_SPACE){activate(H_WATCH,0);}
	}
	app_redraw();
}

void app_text(const char *s){
	if(editing()){
		if(efocus==E_LABEL){field_text(&label_field,s);}
		else if(efocus<=E_MINUTE){type_time(s);}
		app_redraw();return;
	}
	if(tab!=TAB_TIMER || timer_running() || al.paused){return;}
	/* digits shift in from the right like a keypad: hhmmss */
	if(!typed){entry=0;}
	for(;*s;s++){if(*s>='0' && *s<='9' && entry<100000){entry=entry*10+(*s-'0');typed=1;}}
	timer_set(entry/10000*3600+entry/100%100*60+entry%100);
	app_redraw();
}

int main(int argc,char **argv){
	wheels[W_HOUR].n=wheels[W_TH].n=24;wheels[W_MINUTE].n=wheels[W_TM].n=wheels[W_TS].n=60;
	wheel_jump(&wheels[W_TM],5);
	reload();
	run.x=run.to;ring.x=ring.to;
	if(argc==2){
		set_tab(!strcmp(argv[1],"timer") ? TAB_TIMER : !strcmp(argv[1],"stopwatch") ? TAB_WATCH : TAB_ALARMS);tabx.x=tab;
		if(!strcmp(argv[1],"new")){open_editor(-1);sheet.x=1;}
	}
	return app_run("Clock","yamashell-clock");
}
