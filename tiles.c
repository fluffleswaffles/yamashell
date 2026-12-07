// SPDX-License-Identifier: GPL-2.0-only
/* the shade's shortcut tiles: which ones in what order (shade_tiles in settings.conf) */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/input.h>
#include "ui.h"
#include "haptics.h"

#define EDIT_W 64
#define EDIT_H 56
#define EDIT_ROW 88
#define DONE_W 88
#define F_DONE NTOGGLES

struct toggle toggles[NTOGGLES]={
	{"WLAN",0xe648,false,true},{"Bluetooth",0xe1a9,false,true},{"Silent",0xe04f,false,false},{"Torch",0xe3e7,false,false},
	{"Mobile data",0xe1b9,false,false},{"Vibration",0xe62d,false,false},{"Always-on",0xe8b5,false,false},
	{"Lock",0xe897,false,false},{"Camera",0xe412,false,false},{"Settings",0xe8b8,false,false},
};
static const int defaults[]={0,1,T_SILENT,T_TORCH,T_DATA,T_LOCK};

struct tiles{
	int on[NTOGGLES],n,focus,press,drag,hover;
	float x[NTOGGLES],y[NTOGGLES],gx,gy,x0,y0;uint32_t press_at;bool moved,placed;
	struct spring lift;
};

int tiles_per_page(void){int n=(ui_w-24)/100;return n<4 ? 4 : n;}
int tiles_pages(struct ui *u){int per=tiles_per_page();return (u->tiles->n+per-1)/per;}

static void save(struct ui *u){
	struct tiles *t=u->tiles;char buf[64]="";
	for(int i=0;i<t->n;i++){char one[8];snprintf(one,sizeof(one),i ? ",%d" : "%d",t->on[i]);strcat(buf,one);}
	config_set("shade_tiles",buf);
}

void tiles_init(struct ui *u){
	struct tiles *t=u->tiles=calloc(1,sizeof(*t));
	if(!t){abort();}
	t->press=t->drag=t->hover=-1;t->focus=-1;
	char buf[64];bool seen[NTOGGLES]={0};
	if(config_get("shade_tiles",buf,sizeof(buf))){
		for(char *p=buf;*p && t->n<NTOGGLES;){
			char *end;long k=strtol(p,&end,10);
			if(end==p){break;}
			if(k>=0 && k<NTOGGLES && !seen[k]){seen[k]=true;t->on[t->n++]=(int)k;}
			p=*end==',' ? end+1 : end;
		}
	}
	if(!t->n){for(size_t i=0;i<sizeof(defaults)/sizeof(*defaults);i++){t->on[t->n++]=defaults[i];}}
}

void tiles_finish(struct ui *u){free(u->tiles);u->tiles=NULL;}

static bool setting_on(const char *key,bool def){char v[8];return config_get(key,v,sizeof(v)) ? atoi(v)!=0 : def;}

static void sync(void){
	toggles[T_DATA].on=setting_on("mobile_data",false);
	toggles[T_VIBRA].on=setting_on("vibra",true);
	toggles[T_AOD].on=config_aod();
}

static void tile(struct ui *u,struct layer *l,int id,float x,float y,float w,float h,int size,int label,float a){
	struct toggle *g=&toggles[id];float k=g->na ? .42f*a : a;
	if(g->on){rect(l,x,y,w,h,10,rgb(theme_accent,k),rgb(theme_accent2,k));}
	else{rect(l,x,y,w,h,10,rgb(0x484848,k),rgb(0x1f1f1f,k));}
	icon(u,l,x+w/2,y+h/2,g->icon,size,white(k));
	if(label){char name[48];fit_text(u,F_TEXT,g->name,label,w+24,name,sizeof(name));text(u,l,F_TEXT,x+w/2,y+h+label+8,name,label,white(.75f*k),1);}
}

void tiles_build(struct ui *u,struct layer *l,struct layer *top){
	struct tiles *t=u->tiles;int per=tiles_per_page();
	float gw=(ui_w-24)/(float)per,tw=gw-12<88 ? gw-12 : 88,y=STATUS+14;
	sync();
	for(int k=0;k<t->n;k++){
		float x=(k/per)*ui_w+12+gw*(k%per)+(gw-tw)/2;
		tile(u,l,t->on[k],x,y,tw,60,32,14,1);
		item(u,L_TILES,A_TOGGLE,t->on[k],x-4,y-4,tw+8,96);
	}
	icon(u,top,ui_w-26,STATUS+108,0xe3c9,20,white(.75f));
	item(u,L_SHADE,A_EDIT,0,ui_w-50,STATUS+92,48,32);
}

static void launch_id(struct server *s,const char *id,const char *arg){
	struct ui *u=s->ui;
	for(int i=0;i<u->napps;i++){if(u->apps[i].id && !strcmp(u->apps[i].id,id)){ui_launch(s,i,arg);return;}}
	haptics_play(HAPTIC_REJECT);
}

bool tiles_activate(struct server *s,int id){
	struct ui *u=s->ui;
	if(id==T_DATA){config_set("mobile_data",toggles[T_DATA].on ? "0" : "1");}
	else if(id==T_VIBRA){config_set("vibra",toggles[T_VIBRA].on ? "0" : "1");}
	else if(id==T_AOD && !toggles[T_AOD].on){spring_to(&u->shade,0);launch_id(s,"yamashell-settings","aod");return true;}
	else if(id==T_AOD){config_set("aod","0");}
	else if(id==T_LOCK){spring_to(&u->shade,0);ui_lock(s);}
	else if(id==T_CAMERA){spring_to(&u->shade,0);launch_id(s,"yamashell-camera",NULL);}
	else if(id==T_SETTINGS){spring_to(&u->shade,0);launch_id(s,"yamashell-settings",NULL);}
	else{return false;}
	if(id<=T_AOD){toggles[id].on=!toggles[id].on;haptics_play(toggles[id].on ? HAPTIC_ON : HAPTIC_OFF);}
	else{haptics_play(HAPTIC_CLICK);}
	u->dirty=true;schedule_repaint(s,true);
	return true;
}

void tiles_turn(struct ui *u,int dir){
	int p=(int)lroundf(u->tile_page.to)+dir;
	if(p<0 || p>tiles_pages(u)-1){return;}
	spring_to(&u->tile_page,(float)p);haptics_play(HAPTIC_TICK);
}

void tiles_dots(struct ui *u,struct layer *l){
	int n=tiles_pages(u);
	if(n<2 || u->shade.x<=0 || u->tile_edit.x>.001f){return;}
	float y=-(1-u->shade.x)*ui_h+STATUS+108,total=0,ws[NTOGGLES];
	if(y-3<u->lock.x*ui_h){return;}
	for(int p=0;p<n;p++){ws[p]=5+9*clampf(1-fabsf(p-u->tile_page.x),0,1);total+=ws[p]+5;}
	float x=ui_w/2.f-(total-5)/2;
	for(int p=0;p<n;p++){float a=.4f+.5f*clampf(1-fabsf(p-u->tile_page.x),0,1);rect(l,x,y-2.5f,ws[p],5,2.5f,white(a),white(a));x+=ws[p]+5;}
}

static float sheet_top(struct ui *u){return (1-u->tile_edit.x)*ui_h;}
static float cell_w(void){return (ui_w-24)/(float)tiles_per_page();}
static float avail_top(struct ui *u){return STATUS+104+((u->tiles->n+tiles_per_page()-1)/tiles_per_page())*EDIT_ROW+30;}

static void target(struct ui *u,int id,float *x,float *y){
	struct tiles *t=u->tiles;int per=tiles_per_page(),k=-1,n=0;
	for(int i=0;i<t->n;i++){
		if(t->on[i]==t->drag){continue;}
		if(n==t->hover && t->drag>=0){n++;}
		if(t->on[i]==id){k=n;}
		n++;
	}
	float cw=cell_w();
	if(k>=0){*x=12+(k%per)*cw+(cw-EDIT_W)/2;*y=STATUS+104+(k/per)*EDIT_ROW;return;}
	n=0;
	for(int i=0;i<NTOGGLES;i++){
		bool used=false;
		for(int j=0;j<t->n;j++){used|=t->on[j]==i;}
		if(used && i!=t->drag){continue;}
		if(i==id){break;}
		if(!used){n++;}
	}
	*x=12+(n%per)*cw+(cw-EDIT_W)/2;*y=avail_top(u)+(n/per)*EDIT_ROW;
}

static int index_of(struct tiles *t,int id){for(int i=0;i<t->n;i++){if(t->on[i]==id){return i;}}return -1;}

static void edit_add(struct ui *u,int id){struct tiles *t=u->tiles;if(index_of(t,id)<0 && t->n<NTOGGLES){t->on[t->n++]=id;save(u);}}
static void edit_remove(struct ui *u,int id){
	struct tiles *t=u->tiles;int k=index_of(t,id);
	if(k<0 || t->n<2){haptics_play(HAPTIC_REJECT);return;}
	memmove(t->on+k,t->on+k+1,(size_t)(t->n-k-1)*sizeof(int));t->n--;save(u);
}

void tiles_edit(struct server *s,bool on){
	struct ui *u=s->ui;struct tiles *t=u->tiles;
	spring_to(&u->tile_edit,on ? 1 : 0);t->press=t->drag=t->hover=-1;t->focus=u->keys ? t->on[0] : -1;
	if(on){t->placed=false;}
	if(!on){u->dirty=true;u->focus=-1;}
	schedule_repaint(s,true);
}

static int edit_hit(struct ui *u,float x,float y){
	struct tiles *t=u->tiles;float oy=sheet_top(u);
	for(int id=0;id<NTOGGLES;id++){if(x>=t->x[id]-8 && x<t->x[id]+EDIT_W+8 && y>=t->y[id]+oy-4 && y<t->y[id]+oy+EDIT_ROW-8){return id;}}
	return -1;
}

/* just fuck me already i hate making ui*/
static int nearest(struct ui *u,int dx,int dy){
	struct tiles *t=u->tiles;
	if(t->focus==F_DONE){int k=t->n<tiles_per_page() ? t->n-1 : tiles_per_page()-1;return dy>0 || dx<0 ? t->on[k] : F_DONE;}
	float fx,fy;target(u,t->focus,&fx,&fy);
	int best=-1;float bd=1e9f;
	for(int id=0;id<NTOGGLES;id++){
		float x,y;target(u,id,&x,&y);
		float vx=x-fx,vy=y-fy,along=dx ? vx*dx : vy*dy;
		if(id==t->focus || along<=4){continue;}
		float d=along+(dx ? fabsf(vy)*4 : fabsf(vx))*1.5f;
		if(d<bd){bd=d;best=id;}
	}
	if(best<0 && dy<0){return F_DONE;}
	return best<0 ? t->focus : best;
}

static void edit_tap(struct ui *u,int id){
	if(index_of(u->tiles,id)>=0){edit_remove(u,id);}else{edit_add(u,id);}
	haptics_play(HAPTIC_CLICK);
}

bool tiles_touch(struct server *s,double x,double y,int state){
	struct ui *u=s->ui;struct tiles *t=u->tiles;
	if(!is_open(&u->tile_edit)){return false;}
	float oy=sheet_top(u);
	if(state==1){
		u->keys=false;t->focus=-1;
		if(x>ui_w-DONE_W-24 && y<oy+STATUS+60){tiles_edit(s,false);haptics_play(HAPTIC_CLICK);t->press=-2;return true;}
		t->press=edit_hit(u,(float)x,(float)y);t->press_at=milliseconds();t->moved=false;t->x0=(float)x;t->y0=(float)y;t->gx=(float)x;t->gy=(float)y;
	}
	else if(state==2){
		t->gx=(float)x;t->gy=(float)y;
		if(hypotf((float)x-t->x0,(float)y-t->y0)>10){t->moved=true;}
		if(t->drag>=0){
			int per=tiles_per_page(),col=(int)clampf(floorf(((float)x-12)/cell_w()),0,per-1),row=(int)fmaxf(0,floorf(((float)y-oy-STATUS-104)/EDIT_ROW));
			t->hover=(int)clampf((float)(row*per+col),0,(float)(t->n-1));
		}
	}
	else{
		if(t->drag>=0){
			int k=index_of(t,t->drag),to=t->hover;
			if(k>=0 && to>=0){int id=t->on[k];memmove(t->on+k,t->on+k+1,(size_t)(t->n-k-1)*sizeof(int));memmove(t->on+to+1,t->on+to,(size_t)(t->n-1-to)*sizeof(int));t->on[to]=id;save(u);}
			t->x[t->drag]=t->gx-EDIT_W/2.f;t->y[t->drag]=t->gy-EDIT_H/2.f-oy;
			haptics_play(HAPTIC_CLICK);t->drag=-1;t->hover=-1;
		}
		else if(t->press>=0 && !t->moved){edit_tap(u,t->press);}
		t->press=-1;
	}
	schedule_repaint(s,true);
	return true;
}

bool tiles_key(struct server *s,uint32_t key,uint32_t state){
	struct ui *u=s->ui;struct tiles *t=u->tiles;
	if(!is_open(&u->tile_edit)){return false;}
	if(!state){return true;}
	u->keys=true;
	if(t->focus<0 && (key==KEY_LEFT || key==KEY_RIGHT || key==KEY_UP || key==KEY_DOWN || key==KEY_OK || key==KEY_ENTER)){t->focus=t->on[0];}
	else if(key==KEY_LEFT){t->focus=nearest(u,-1,0);}
	else if(key==KEY_RIGHT){t->focus=nearest(u,1,0);}
	else if(key==KEY_UP){t->focus=nearest(u,0,-1);}
	else if(key==KEY_DOWN){t->focus=nearest(u,0,1);}
	else if((key==KEY_OK || key==KEY_ENTER) && t->focus==F_DONE){haptics_play(HAPTIC_CLICK);tiles_edit(s,false);}
	else if(key==KEY_OK || key==KEY_ENTER){edit_tap(u,t->focus);}
	else if(key==KEY_BACKSPACE || key==KEY_ESC || key==KEY_HANGUP_PHONE || key==KEY_HOMEPAGE){tiles_edit(s,false);}
	schedule_repaint(s,true);
	return true;
}

void tiles_step(struct server *s,float dt){
	struct ui *u=s->ui;struct tiles *t=u->tiles;
	if(u->gesture!=G_TILES){spring_step(&u->tile_page,dt,400);}
	spring_step(&u->tile_edit,dt,300);spring_step(&t->lift,dt,500);
	if(u->tile_edit.x<=.001f){return;}
	if(t->press>=0 && t->drag<0 && !t->moved && index_of(t,t->press)>=0 && milliseconds()-t->press_at>HOLD){
		t->drag=t->press;t->hover=index_of(t,t->drag);t->lift=(struct spring){0,0,1};haptics_play(HAPTIC_HEAVY);
	}
	float e=t->placed ? fminf(1,dt*14) : 1;
	for(int id=0;id<NTOGGLES;id++){float x,y;target(u,id,&x,&y);t->x[id]+=(x-t->x[id])*e;t->y[id]+=(y-t->y[id])*e;}
	t->placed=true;
}

bool tiles_moving(struct ui *u){
	struct tiles *t=u->tiles;
	if(spring_moving(&u->tile_edit) || (u->gesture!=G_TILES && spring_moving(&u->tile_page)) || spring_moving(&t->lift) || t->drag>=0){return true;}
	if(t->press>=0 && !t->moved && index_of(t,t->press)>=0){return true;}
	if(u->tile_edit.x<=.001f){return false;}
	for(int id=0;id<NTOGGLES;id++){float x,y;target(u,id,&x,&y);if(fabsf(x-t->x[id])>.3f || fabsf(y-t->y[id])>.3f){return true;}}
	return false;
}

int tiles_split(struct ui *u){
	if(u->tile_edit.x<=0){return screen_h;}
	int y=(int)lroundf(sheet_top(u)*ui_scale);
	return y<0 ? 0 : y>screen_h ? screen_h : y;
}

void tiles_draw_edit(struct ui *u,struct layer *l){
	struct tiles *t=u->tiles;
	if(u->tile_edit.x<=.001f){return;}
	float oy=sheet_top(u);
	text(u,l,F_LIGHT,24,oy+STATUS+44,"Edit shortcuts",28,white(1),0);
	if(u->keys && t->focus==F_DONE){rect(l,ui_w-DONE_W-21,oy+STATUS+11,DONE_W+10,46,23,white(.85f),white(.85f));}
	rect(l,ui_w-DONE_W-16,oy+STATUS+16,DONE_W,36,18,rgb(theme_accent,1),rgb(theme_accent2,1));
	text(u,l,F_TEXT,ui_w-DONE_W/2.f-16,oy+STATUS+40,"Done",17,white(1),1);
	text(u,l,F_TEXT,16,oy+STATUS+84,"In the shade \xc2\xb7 tap to remove, hold to move",15,white(.6f),0);
	int per=tiles_per_page(),rows=(t->n+per-1)/per;
	for(int r=1;r<rows;r++){rect(l,24,oy+STATUS+104+r*EDIT_ROW-5,ui_w-48,1,0,white(.1f),white(.1f));}
	text(u,l,F_TEXT,16,oy+avail_top(u)-12,"More shortcuts \xc2\xb7 tap to add",15,white(.6f),0);
	for(int id=0;id<NTOGGLES;id++){
		if(id==t->drag){continue;}
		float x=t->x[id],y=t->y[id]+oy;bool focus=u->keys && t->focus==id;
		if(focus){rect(l,x-6,y-6,EDIT_W+12,EDIT_ROW-12,14,rgb(theme_select,.6f),rgb(theme_select2,.6f));}
		int from=l->n;
		tile(u,l,id,x,y,EDIT_W,EDIT_H,26,13,1);
		if(id==t->press && t->drag<0){
			for(int i=from;i<l->n;i++){l->v[i].x=x+EDIT_W/2+(l->v[i].x-x-EDIT_W/2)*.94f;l->v[i].y=y+EDIT_H/2+(l->v[i].y-y-EDIT_H/2)*.94f;}
		}
		rect(l,x+EDIT_W-12,y-6,18,18,9,rgb(index_of(t,id)>=0 ? 0x5a1f1f : 0x1f4a2a,1),rgb(index_of(t,id)>=0 ? 0x5a1f1f : 0x1f4a2a,1));
		icon(u,l,x+EDIT_W-3,y+3,index_of(t,id)>=0 ? 0xe15b : 0xe145,14,white(.9f));
	}
	if(t->drag>=0){
		float s=1+.1f*t->lift.x,x=t->gx-EDIT_W*s/2,y=t->gy-EDIT_H*s/2;int from=l->n;
		rect(l,x+3,y+8,EDIT_W*s,EDIT_H*s,12,(struct col){0,0,0,.3f},(struct col){0,0,0,.3f});
		tile(u,l,t->drag,t->gx-EDIT_W/2.f,t->gy-EDIT_H/2.f,EDIT_W,EDIT_H,26,13,1);
		for(int i=from+6;i<l->n;i++){l->v[i].x=t->gx+(l->v[i].x-t->gx)*s;l->v[i].y=t->gy+(l->v[i].y-t->gy)*s;}
	}
}
