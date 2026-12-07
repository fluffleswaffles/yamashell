// SPDX-License-Identifier: GPL-2.0-only
/* lock screen, and the PIN pane under it while a screen lock is set */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/input.h>
#include <xkbcommon/xkbcommon.h>
#include "ui.h"
#include "haptics.h"

#define BAR_W 220
#define K_BACK 9
#define K_OK 11
#define TRIES 5
#define WAIT_MS 30000
#define PAD_W 84
#define PAD_H 56
#define PAD_GAP 10

struct pin{
	char entry[64];int kind,fails,press,focus,length;uint32_t wait_until,edited;
	struct spring shake;double x0,y0;bool keys,keypad,numeric;
	struct wl_event_source *tick,*accept,*blink;
};

static bool secure(struct ui *u){return u->pin && u->pin->kind!=LOCK_NONE;}
/* the lock screen slid away and the pane takes input */
static bool pane(struct ui *u){return u->locked && secure(u) && u->gesture!=G_LOCK && !is_open(&u->lock);}
static uint32_t wait_left(struct pin *p){uint32_t now=milliseconds();return p->wait_until && (int32_t)(p->wait_until-now)>0 ? p->wait_until-now : 0;}

static int blink(void *data);

void ui_lock(struct server *s){
	struct ui *u=s->ui;
	if(!u){return;}
	u->locked=true;u->dirty=true;
	desk_cancel(u);
	u->lock=(struct spring){1,0,1};
	u->charge.x=0;
	struct pin *p=u->pin;
	if(!p){schedule_repaint(s,true);return;}
	char v[8];
	p->kind=config_lock_kind();p->entry[0]=0;p->press=-1;p->focus=-1;
	p->keypad=p->kind==LOCK_PIN && (!config_get("lock_keypad",v,sizeof(v)) || atoi(v));
	p->length=p->kind==LOCK_PIN && config_get("lock_auto",v,sizeof(v)) && atoi(v) && config_get("lock_length",v,sizeof(v)) ? atoi(v) : 0;
	u->auth=(struct spring){p->kind!=LOCK_NONE ? 1 : 0,0,p->kind!=LOCK_NONE ? 1 : 0};
	blink(s);
	schedule_repaint(s,true);
}

static void unlock_now(struct server *s){
	struct ui *u=s->ui;
	u->locked=false;spring_to(&u->lock,0);spring_to(&u->auth,0);
	u->pin->entry[0]=0;u->pin->fails=0;u->pin->wait_until=0;u->dirty=true;
	blink(s);
	schedule_repaint(s,true);
}

/* with a screen lock this only opens the PIN pane */
void ui_unlock(struct server *s){
	struct ui *u=s->ui;
	if(!u || !u->locked){return;}
	if(secure(u)){spring_to(&u->lock,0);u->pin->press=-1;u->pin->edited=milliseconds();u->dirty=true;blink(s);schedule_repaint(s,true);return;}
	unlock_now(s);
}

bool ui_locked(struct server *s){return s->ui && s->ui->locked;}

void ui_aod(struct server *s,bool on){
	struct ui *u=s->ui;
	if(!u){return;}
	u->aod=on;u->dirty=true;
	schedule_repaint(s,true);
}

static int tick(void *data){
	struct server *s=data;struct pin *p=s->ui->pin;
	uint32_t left=wait_left(p);
	if(left){wl_event_source_timer_update(p->tick,(int)(left%1000 ? left%1000 : 1000));}
	else{p->wait_until=0;}
	schedule_repaint(s,true);
	return 0;
}

static int accept(void *data);

/* the caret: a repaint every half second while the pane shows. the keyboard is in 123 mode meanwhile */
static int blink(void *data){
	struct server *s=data;struct ui *u=s->ui;struct pin *p=u->pin;
	bool shown=pane(u) && !u->aod;
	if(shown!=p->numeric){p->numeric=shown;input_numeric(s,shown && p->kind==LOCK_PIN);}
	if(shown){schedule_repaint(s,true);wl_event_source_timer_update(p->blink,500-(int)((milliseconds()-p->edited)%500));}
	return 0;
}

void lock_init(struct server *s){
	struct ui *u=s->ui;
	u->pin=calloc(1,sizeof(*u->pin));
	if(!u->pin){abort();}
	u->pin->press=u->pin->focus=-1;u->pin->kind=config_lock_kind();
	u->pin->tick=wl_event_loop_add_timer(s->loop,tick,s);
	u->pin->accept=wl_event_loop_add_timer(s->loop,accept,s);
	u->pin->blink=wl_event_loop_add_timer(s->loop,blink,s);
}

void lock_finish(struct ui *u){
	if(!u->pin){return;}
	wl_event_source_remove(u->pin->tick);wl_event_source_remove(u->pin->accept);wl_event_source_remove(u->pin->blink);
	memset(u->pin->entry,0,sizeof(u->pin->entry));
	free(u->pin);u->pin=NULL;
}

static void submit(struct server *s){
	struct ui *u=s->ui;struct pin *p=u->pin;
	if(wait_left(p) || !p->entry[0]){haptics_play(HAPTIC_REJECT);return;}
	if(config_lock_check(p->entry)){haptics_play(HAPTIC_UNLOCK);unlock_now(s);return;}
	memset(p->entry,0,sizeof(p->entry));
	p->fails++;p->shake=(struct spring){0,16,0};
	haptics_play(HAPTIC_REJECT);
	if(p->fails>=TRIES){
		int n=p->fails-TRIES;
		p->wait_until=milliseconds()+(uint32_t)WAIT_MS*(1u<<(n<4 ? n : 4));
		wl_event_source_timer_update(p->tick,1000);
	}
	u->dirty=true;schedule_repaint(s,true);
}

static int accept(void *data){
	struct server *s=data;struct ui *u=s->ui;
	if(u->locked && secure(u) && u->pin->length && (int)strlen(u->pin->entry)==u->pin->length){submit(s);}
	return 0;
}

static void add(struct server *s,const char *c){
	struct pin *p=s->ui->pin;size_t n=strlen(p->entry),len=strlen(c);
	if(p->kind==LOCK_PIN && (len!=1 || c[0]<'0' || c[0]>'9')){return;}
	if(wait_left(p) || n+len>=sizeof(p->entry)-1 || (p->kind==LOCK_PIN && n>=PIN_MAX)){haptics_play(HAPTIC_REJECT);return;}
	memcpy(p->entry+n,c,len+1);p->edited=milliseconds();
	haptics_play(HAPTIC_TICK);
	/* the last digit is drawn before the check holds the frame */
	if(p->length && (int)(n+len)==p->length){wl_event_source_timer_update(p->accept,80);}
}

static void erase(struct server *s){
	struct pin *p=s->ui->pin;size_t n=strlen(p->entry);
	if(!n){return;}
	do{n--;}while(n && ((unsigned char)p->entry[n]&0xc0)==0x80);
	p->entry[n]=0;p->edited=milliseconds();haptics_play(HAPTIC_TICK);
}

static void back_to_lock(struct server *s){
	struct ui *u=s->ui;
	memset(u->pin->entry,0,sizeof(u->pin->entry));u->pin->press=-1;
	spring_to(&u->lock,1);u->dirty=true;blink(s);schedule_repaint(s,true);
}

static bool wide(struct ui *u){return ui_w>ui_h*1.2f && u->pin->keypad;}
static float field_y(struct ui *u){return wide(u) ? ui_h*.42f : u->pin->keypad ? STATUS+120 : ui_h*.4f;}
static float field_x(struct ui *u){return wide(u) ? ui_w*.27f : ui_w/2.f;}
static bool key_box(struct ui *u,int k,float *x,float *y,float *w,float *h){
	if(!u->pin->keypad){
		if(k!=K_BACK && k!=K_OK){return false;}
		*w=PAD_W;*h=PAD_H;*x=field_x(u)+(k==K_BACK ? -PAD_W-PAD_GAP/2.f : PAD_GAP/2.f);*y=field_y(u)+70;
		return true;
	}
	/* a fixed size block, centered in the space it gets */
	float l,t,r,b;
	if(wide(u)){l=ui_w*.52f;r=ui_w-16;t=STATUS+16;b=ui_h-16;}
	else{l=16;r=ui_w-16;t=field_y(u)+60;b=ui_h-30;}
	float kh=fminf(PAD_H,((b-t)-3*PAD_GAP)/4),bw=3*PAD_W+2*PAD_GAP,bh=4*kh+3*PAD_GAP;
	*w=PAD_W;*h=kh;*x=l+((r-l)-bw)/2+(k%3)*(PAD_W+PAD_GAP);*y=t+((b-t)-bh)/2+(k/3)*(kh+PAD_GAP);
	return true;
}

static const char *key_label(int k){static const char *const d[]={"1","2","3","4","5","6","7","8","9","","0",""};return d[k];}

static int key_at(struct ui *u,double x,double y){
	for(int k=0;k<12;k++){float kx,ky,kw,kh;if(key_box(u,k,&kx,&ky,&kw,&kh) && x>=kx-4 && x<kx+kw+4 && y>=ky-4 && y<ky+kh+4){return k;}}
	return -1;
}

static void press(struct server *s,int k){
	if(k==K_BACK){erase(s);}
	else if(k==K_OK){submit(s);}
	else if(k>=0){add(s,key_label(k));}
	s->ui->dirty=true;schedule_repaint(s,true);
}

bool lock_touch(struct server *s,double x,double y,int state){
	struct ui *u=s->ui;struct pin *p=u->pin;
	if(!pane(u)){return false;}
	if(state==1){p->x0=x;p->y0=y;p->press=key_at(u,x,y);p->keys=false;}
	else if(state==2){if(hypot(x-p->x0,y-p->y0)>14){p->press=-1;}}
	else{
		if(y-p->y0>80 && p->press<0){back_to_lock(s);}
		else if(p->press>=0 && key_at(u,x,y)==p->press){press(s,p->press);}
		p->press=-1;
	}
	u->dirty=true;schedule_repaint(s,true);
	return true;
}

static int focus_move(struct ui *u,int f,int dx,int dy){
	if(!u->pin->keypad){return dx<0 ? K_BACK : dx>0 ? K_OK : f;}
	if(f<0){return 4;}
	int c=f%3+dx,r=f/3+dy;
	if(c<0 || c>2 || r<0 || r>3){return f;}
	return r*3+c;
}

bool lock_key(struct server *s,uint32_t key,uint32_t state){
	struct ui *u=s->ui;struct pin *p=u->pin;
	if(!u->locked || !secure(u) || u->aod){return false;}
	bool open=pane(u);
	if(!state){return open;}
	if(key==KEY_ESC || key==KEY_HANGUP_PHONE || key==KEY_HOMEPAGE){if(open){back_to_lock(s);return true;}return false;}
	if(key==KEY_BACKSPACE || key==KEY_DELETE){if(open){erase(s);u->dirty=true;schedule_repaint(s,true);}return open;}
	if(key==KEY_ENTER || key==KEY_KPENTER || key==KEY_OK){
		if(!open){ui_unlock(s);return true;}
		if(p->keys && p->focus>=0 && key==KEY_OK){press(s,p->focus);}else{submit(s);}
		return true;
	}
	if(key==KEY_LEFT || key==KEY_RIGHT || key==KEY_UP || key==KEY_DOWN){
		if(!open){return false;}
		p->keys=true;p->focus=focus_move(u,p->focus,key==KEY_LEFT ? -1 : key==KEY_RIGHT ? 1 : 0,key==KEY_UP ? -1 : key==KEY_DOWN ? 1 : 0);
		schedule_repaint(s,true);
		return true;
	}
	char c[8];int len=xkb_state_key_get_utf8(s->keys,key+8,c,sizeof(c));
	/* the first key can come before the pane locked Fn */
	if(p->kind==LOCK_PIN && len==1 && (c[0]<'0' || c[0]>'9')){char d[8];if(input_fn_utf8(s,key,d,sizeof(d))==1 && d[0]>='0' && d[0]<='9'){memcpy(c,d,2);}}
	if(len<=0 || (unsigned char)c[0]<0x20 || c[0]==0x7f){return false;}
	if(!open){ui_unlock(s);}
	add(s,c);u->dirty=true;schedule_repaint(s,true);
	return true;
}

static void aod_build(struct ui *u,struct layer *l,const char *hm,const char *date,int minute){
	rect(l,0,-ui_h*.25f,ui_w,ui_h*1.25f,0,(struct col){0,0,0,1},(struct col){0,0,0,1});
	float dx=(minute%5-2)*6.f,dy=(minute/5%3-1)*6.f,cx=ui_w/2.f+dx,base=ui_h*.4f+dy;
	text(u,l,F_LIGHT,cx,base,hm,(ui_w<ui_h ? ui_w : ui_h)/6,white(.6f),1);
	text(u,l,F_TEXT,cx,base+30,date,16,white(.45f),1);
	if(u->st.charger && u->st.pct>=0){
		char buf[16];snprintf(buf,sizeof(buf),"%d%%",u->st.pct);
		icon(u,l,cx-16,base+60,I_CHARGING,16,white(.45f));
		text(u,l,F_TEXT,cx-6,base+66,buf,15,white(.45f),0);
	}
	u->charge=(struct spring){0,0,0};
}

static void pane_build(struct ui *u,struct layer *l){
	struct pin *p=u->pin;
	icon(u,l,field_x(u),field_y(u)-104,0xe897,26,white(.8f));
	text(u,l,F_LIGHT,field_x(u),field_y(u)-58,p->kind==LOCK_PIN ? "Enter PIN" : "Enter password",26,white(1),1);
	for(int k=0;k<12;k++){
		float x,y,w,h;
		if(!key_box(u,k,&x,&y,&w,&h)){continue;}
		if(k==K_OK){rect(l,x,y,w,h,10,rgb(theme_accent,1),rgb(theme_accent2,1));}
		else{rect(l,x,y,w,h,10,rgb(0x484848,1),rgb(0x1f1f1f,1));}
		if(k==K_BACK){icon(u,l,x+w/2,y+h/2,0xe14a,24,white(.9f));}
		else if(k==K_OK){icon(u,l,x+w/2,y+h/2,0xe5ca,26,white(1));}
		else{text(u,l,F_TEXT,x+w/2,y+h/2+9,key_label(k),24,white(1),1);}
	}
	if(!p->keypad){text(u,l,F_TEXT,field_x(u),field_y(u)+150,"Type it on the keyboard",15,white(.55f),1);}
	text(u,l,F_TEXT,field_x(u),ui_h-14,"Swipe down to go back",14,white(.45f),1);
}

void lock_build(struct ui *u,const char *hm,const char *date,int minute){
	struct layer *l=&u->layers[L_LOCK];
	if(u->aod){aod_build(u,l,hm,date,minute);return;}
	if(secure(u)){pane_build(u,&u->layers[L_PIN]);}

	rect(l,0,-ui_h*.25f,ui_w,ui_h*1.25f,0,(struct col){0,0,0,.3f},(struct col){0,0,0,.6f});
	int big=(ui_w<ui_h ? ui_w : ui_h)/4;
	float base=ui_h*.42f;
	text(u,l,F_LIGHT,ui_w/2.f+2,base+2,hm,big,(struct col){0,0,0,.3f},1);
	text(u,l,F_LIGHT,ui_w/2.f,base,hm,big,white(1),1);
	text(u,l,F_TEXT,ui_w/2.f,base+40,date,22,white(.95f),1);

	if(u->st.charger){
		char buf[48];
		if(u->st.pct>=0){snprintf(buf,sizeof(buf),u->st.charging ? "Charging, %d%%" : "Charged, %d%%",u->st.pct);}
		else{snprintf(buf,sizeof(buf),"Charging");}
		float y=ui_h-96;
		icon(u,l,ui_w/2.f-BAR_W/2.f+10,y-6,I_CHARGING,20,white(.9f));
		text(u,l,F_TEXT,ui_w/2.f-BAR_W/2.f+26,y,buf,16,white(.9f),0);
		rect(l,(ui_w-BAR_W)/2.f,y+10,BAR_W,6,3,white(.2f),white(.2f));
	}
	icon(u,l,ui_w/2.f,ui_h-46,I_UP,28,white(.7f));
	text(u,l,F_TEXT,ui_w/2.f,ui_h-18,"Swipe up to unlock",15,white(.7f),1);
	spring_to(&u->charge,u->st.charger && u->st.pct>0 ? u->st.pct/100.f : 0);
}

void lock_step(struct ui *u,float dt){
	if(u->gesture!=G_LOCK){spring_step(&u->lock,dt,260);}
	spring_step(&u->charge,dt,12);
	spring_step(&u->auth,dt,300);
	if(u->pin){spring_step(&u->pin->shake,dt,900);}
}

bool lock_moving(struct ui *u){return spring_moving(&u->auth) || (u->pin && spring_moving(&u->pin->shake));}

int lock_cover(struct ui *u){
	if(u->auth.x<=0 || !u->pin){return 0;}
	int y=(int)lroundf(fminf(u->auth.x,1)*ui_h*ui_scale);
	return y<0 ? 0 : y>screen_h ? screen_h : y;
}

void lock_draw_pane(struct server *s){
	struct ui *u=s->ui;
	if(u->auth.x<=0 || !u->pin || u->aod){return;}
	ui_glass(s,0,lock_cover(u));
	draw_layer(u,L_PIN,0,-(1-u->auth.x)*ui_h);
}

static void pane_dynamic(struct ui *u,struct layer *dyn){
	struct pin *p=u->pin;
	if(u->auth.x<=0 || !p || u->aod){return;}
	float oy=-(1-u->auth.x)*ui_h,edge=u->lock.x*ui_h,fy=field_y(u)+oy;
	if(fy-20>=edge){
		size_t n=0;for(const char *c=p->entry;*c;c++){n+=((unsigned char)*c&0xc0)!=0x80;}
		float dot=14,gap=10,total=n ? n*dot+(n-1)*gap : 0,sx=field_x(u)-total/2+p->shake.x*30;
		if(n>16){total=16*dot+15*gap;sx=field_x(u)-total/2;n=16;}
		rect(dyn,field_x(u)-130,fy-4,260,2,1,white(.25f),white(.25f));
		for(size_t i=0;i<n;i++){rect(dyn,sx+i*(dot+gap),fy-dot-12,dot,dot,dot/2,white(1),white(1));}
		if((milliseconds()-p->edited)%1000<500){float cx=n ? sx+n*(dot+gap)-gap/2-1 : field_x(u)-1;rect(dyn,cx,fy-34,2,30,1,rgb(theme_accent,1),rgb(theme_accent2,1));}
		char msg[64]="";uint32_t left=wait_left(p);
		if(left){snprintf(msg,sizeof(msg),"Too many tries, wait %u s",(left+999)/1000);}
		else if(p->fails){snprintf(msg,sizeof(msg),p->kind==LOCK_PIN ? "Wrong PIN, try again" : "Wrong password, try again");}
		if(msg[0]){text(u,dyn,F_TEXT,field_x(u),fy+28,msg,15,rgb(left ? 0xffb74d : 0xff8a80,1),1);}
	}
	for(int k=0;k<12;k++){
		float x,y,w,h;
		if((k!=p->press && !(p->keys && k==p->focus)) || !key_box(u,k,&x,&y,&w,&h) || y+oy<edge){continue;}
		if(k==p->press){rect(dyn,x,y+oy,w,h,10,rgb(k==K_OK ? 0x6ab8f0 : 0x5e5e5e,1),rgb(k==K_OK ? 0x2a7ac0 : 0x303030,1));}
		else{rect(dyn,x-3,y+oy-3,w+6,h+6,12,rgb(theme_select,.6f),rgb(theme_select2,.6f));}
	}
}

void lock_draw(struct server *s,struct layer *dyn){
	struct ui *u=s->ui;
	pane_dynamic(u,dyn);
	if(u->lock.x<=0){return;}
	float y=fminf(0,-(1-u->lock.x)*ui_h),gy=2*y/ui_h;
	if(!u->aod){
		end(s);
		glBindTexture(GL_TEXTURE_2D,u->wall);
		glUniform1f(s->alpha,1.f);glUniform1f(s->native,1.f);
		renderer_quad(s,-1,1-gy,1,-1-gy,true);
		begin(s);
	}
	draw_layer(u,L_LOCK,0,y);
	if(!u->aod && u->st.charger && u->charge.x>0){
		float w=BAR_W*clampf(u->charge.x,0,1);
		rect(dyn,(ui_w-BAR_W)/2.f,ui_h-86+y,w,6,3,rgb(0x8ad06a,1),rgb(0x5fb048,1));
	}
}
