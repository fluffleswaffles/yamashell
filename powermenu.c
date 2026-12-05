// SPDX-License-Identifier: GPL-2.0-only
/* power menu */
#include <linux/input.h>
#include <signal.h>
#include <stdio.h>
#include "ui.h"
#include "haptics.h"

/* biiiig menu :D */
#define PM_W 608
#define PM_PAD 14
#define PM_TRACK 100
#define PM_KNOB 88
#define PM_CANCEL 84
#define PM_GAP 14
#define PM_FONT 26
#define PM_RETURN 150
#define PM_PULL .12f /* rubber band */
#define PM_DONE .9f
#define PM_KEY_STEP .34f
#define PM_GO_MS 150

static const struct{const char *label,*busy;uint32_t icon,colour;int sig;}entries[PM_ENTRIES]={
	{"Slide to power off","Powering off",0xe8ac,0xe53935,SIGUSR2},
	{"Slide to restart","Restarting",0xe5d5,0,SIGTERM},
};
#define PM_CANCEL_ROW PM_ENTRIES

static void panel(struct ui *u,float *x,float *y,float *w,float *h){
	*w=fminf(screen_w-32,PM_W);*h=2*PM_PAD+PM_ENTRIES*(PM_TRACK+PM_GAP)+PM_CANCEL;
	*x=(screen_w-*w)/2;*y=(screen_h-*h)/2+(1-u->pmenu.x)*40;
}

static void row(struct ui *u,int i,float *x,float *y,float *w,float *h){
	float px,py,pw,ph;
	panel(u,&px,&py,&pw,&ph);
	*x=px+PM_PAD;*w=pw-2*PM_PAD;*y=py+PM_PAD+i*(PM_TRACK+PM_GAP);
	*h=i==PM_CANCEL_ROW ? PM_CANCEL : PM_TRACK;
}

static uint32_t entry_colour(int i){return entries[i].colour ? entries[i].colour : theme_accent2;}

static float pull(float raw){return raw<=0 ? 0 : clampf(raw*(1-PM_PULL*raw),0,1);}
static float unpull(float t){return t<=0 ? 0 : (1-sqrtf(1-4*PM_PULL*fminf(t,1)))/(2*PM_PULL);}

static float knob_x(float tx,float tw,float t){return tx+(PM_TRACK-PM_KNOB)/2.f+clampf(t,0,1)*(tw-PM_TRACK);}

void ui_power_menu(struct server *s,bool on){
	struct ui *u=s->ui;
	if(!u || u->pmenu_busy>=0){return;}
	spring_to(&u->pmenu,on ? 1 : 0);
	if(on){
		u->pmenu_focus=PM_CANCEL_ROW;u->pmenu_drag=-1;
		for(int i=0;i<PM_ENTRIES;i++){u->pmenu_knob[i]=(struct spring){0,0,0};}
	}
	schedule_repaint(s,true);
}

bool ui_power_menu_open(struct server *s){return s->ui && is_open(&s->ui->pmenu);}

static int go(void *data){
	struct server *s=data;struct ui *u=s->ui;int i=u->pmenu_busy;
#ifdef YAMASHELL_HOST
	fprintf(stderr,"yamashell: %s (host build, not signalling init)\n",entries[i].busy);
	u->pmenu_busy=-1;ui_power_menu(s,false);
#else
	fprintf(stderr,"yamashell: %s\n",entries[i].busy);
	if(kill(1,entries[i].sig)){perror("yamashell: kill init");u->pmenu_busy=-1;ui_power_menu(s,false);}
#endif
	return 0;
}

static void pick(struct server *s,int i){
	struct ui *u=s->ui;
	u->pmenu_busy=i;spring_to(&u->pmenu_knob[i],1);schedule_repaint(s,true);
	haptics_play(HAPTIC_HEAVY);
	wl_event_source_timer_update(u->pmenu_go,PM_GO_MS);
}

bool pmenu_key(struct server *s,uint32_t key,uint32_t state){
	struct ui *u=s->ui;int f=u->pmenu_focus;
	if(!is_open(&u->pmenu)){return false;}
	if(!state || u->pmenu_busy>=0){return true;}
	if(key==KEY_UP || key==KEY_DOWN){
		if(f<PM_ENTRIES){spring_to(&u->pmenu_knob[f],0);}
		u->pmenu_focus=key==KEY_UP ? (f>0 ? f-1 : 0) : (f<PM_CANCEL_ROW ? f+1 : f);
	}
	else if((key==KEY_RIGHT || key==KEY_LEFT) && f<PM_ENTRIES){
		struct spring *k=&u->pmenu_knob[f];
		spring_to(k,clampf(k->to+(key==KEY_RIGHT ? PM_KEY_STEP : -PM_KEY_STEP),0,1));
		if(k->to>=1){pick(s,f);}
	}
	else if((key==KEY_OK || key==KEY_ENTER) && f<PM_ENTRIES){u->pmenu_knob[f].v=-2;}
	else{ui_power_menu(s,false);}
	schedule_repaint(s,true);
	return true;
}

bool pmenu_touch(struct server *s,double x,double y,int state){
	struct ui *u=s->ui;float px,py,pw,ph,rx,ry,rw,rh;
	if(!is_open(&u->pmenu)){return false;}
	if(u->pmenu_busy>=0){return true;}
	int d=u->pmenu_drag;
	if(d>=0){
		struct spring *k=&u->pmenu_knob[d];
		row(u,d,&rx,&ry,&rw,&rh);
		if(state==2){
			float t=pull((float)(x-u->pmenu_grab-rx-(PM_TRACK-PM_KNOB)/2.f)/(rw-PM_TRACK));
			uint32_t now=milliseconds();float dt=(now-u->pmenu_time)/1000.f;
			if(dt>.0005f){u->pmenu_vel=u->pmenu_vel*.4f+(t-k->x)/dt*.6f;}
			if((k->x>=PM_DONE)!=(t>=PM_DONE)){haptics_texture(-1);haptics_play(t>=PM_DONE ? HAPTIC_CLICK : HAPTIC_TICK);}
			else if(t<PM_DONE){haptics_texture(clampf(t,0,1)/PM_DONE);}
			u->pmenu_time=now;k->x=k->to=t;k->v=0;
		}
		else if(state==0){
			u->pmenu_drag=-1;haptics_texture(-1);
			if(k->x>=PM_DONE){pick(s,d);}else{k->v=u->pmenu_vel;spring_to(k,0);}
		}
		schedule_repaint(s,true);
		return true;
	}
	if(state!=1){return true;}
	panel(u,&px,&py,&pw,&ph);
	if(x<EDGE || x>screen_w-EDGE || x<px || x>=px+pw || y<py || y>=py+ph){ui_power_menu(s,false);return true;}
	for(int i=0;i<PM_ENTRIES;i++){
		row(u,i,&rx,&ry,&rw,&rh);
		if(y>=ry && y<ry+rh){
			u->pmenu_drag=i;u->pmenu_focus=i;
			u->pmenu_grab=(float)x-rx-(PM_TRACK-PM_KNOB)/2.f-unpull(u->pmenu_knob[i].x)*(rw-PM_TRACK);u->pmenu_vel=0;u->pmenu_time=milliseconds();
			schedule_repaint(s,true);
			return true;
		}
	}
	row(u,PM_CANCEL_ROW,&rx,&ry,&rw,&rh);
	if(y>=ry && y<ry+rh){ui_power_menu(s,false);}
	return true;
}

void pmenu_step(struct ui *u,float dt){
	spring_step(&u->pmenu,dt,400);
	for(int i=0;i<PM_ENTRIES;i++){
		struct spring *k=&u->pmenu_knob[i];
		if(i!=u->pmenu_drag){spring_step(k,dt,k->to>0 ? 400 : PM_RETURN);}
	}
}

bool pmenu_moving(struct ui *u){
	if(spring_moving(&u->pmenu)){return true;}
	for(int i=0;i<PM_ENTRIES;i++){if(i!=u->pmenu_drag && spring_moving(&u->pmenu_knob[i])){return true;}}
	return false;
}

void pmenu_draw(struct ui *u,struct layer *dyn){
	float px,py,pw,ph,x,y,w,h,a=clampf(u->pmenu.x,0,1);
	if(u->pmenu.x<=.01f){return;}
	rect(dyn,0,0,screen_w,screen_h,0,(struct col){0,0,0,.6f*a},(struct col){0,0,0,.6f*a});
	panel(u,&px,&py,&pw,&ph);
	rect(dyn,px,py,pw,ph,24,rgb(0x333333,.97f*a),rgb(0x1a1a1a,.97f*a));
	for(int i=0;i<PM_ENTRIES;i++){
		float t=clampf(u->pmenu_knob[i].x,0,1);
		row(u,i,&x,&y,&w,&h);
		float lit=i==u->pmenu_focus ? .1f : 0;
		rect(dyn,x,y,w,h,h/2,white((.12f+lit)*a),white((.08f+lit)*a));
		float kx=knob_x(x,w,t),ky=y+(PM_TRACK-PM_KNOB)/2.f;
		if(t>0){rect(dyn,x,y,kx+PM_KNOB+(PM_TRACK-PM_KNOB)/2.f-x,h,h/2,rgb(entry_colour(i),.5f*a),rgb(entry_colour(i),.35f*a));}
		const char *label=u->pmenu_busy==i ? entries[i].busy : entries[i].label;
		float la=u->pmenu_busy==i ? a : a*(1-clampf(t*2,0,1));
		if(la>0){text(u,dyn,F_TEXT,x+PM_TRACK+(w-PM_TRACK)/2,y+h/2+9,label,PM_FONT,white(la*.9f),1);}
		rect(dyn,kx,ky,PM_KNOB,PM_KNOB,PM_KNOB/2.f,rgb(entry_colour(i),a),rgb(entry_colour(i),a));
		icon(u,dyn,kx+PM_KNOB/2.f,ky+PM_KNOB/2.f,entries[i].icon,44,white(a));
	}
	row(u,PM_CANCEL_ROW,&x,&y,&w,&h);
	if(u->pmenu_focus==PM_CANCEL_ROW){rect(dyn,x,y,w,h,h/2,rgb(theme_accent,a),rgb(theme_accent2,a));}
	else{rect(dyn,x,y,w,h,h/2,white(.12f*a),white(.08f*a));}
	icon(u,dyn,x+w/2-62,y+h/2,0xe5cd,34,white(a));
	text(u,dyn,F_TEXT,x+w/2-36,y+h/2+9,"Cancel",PM_FONT+2,white(a),0);
}

void pmenu_init(struct server *s){
	struct ui *u=s->ui;
	u->pmenu_busy=-1;u->pmenu_drag=-1;
	u->pmenu_go=wl_event_loop_add_timer(s->loop,go,s);
}

void pmenu_finish(struct ui *u){wl_event_source_remove(u->pmenu_go);}
