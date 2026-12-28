// SPDX-License-Identifier: GPL-2.0-only
/* modal: the app dims, a card springs up with a title, text and up to three buttons.
 * while it is open it takes every key and touch: left / right pick a button, OK presses it,
 * end or a tap beside the card cancels. modal_entry adds a field (PINs, passwords, a name)
 * and can keep the card up across steps */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <linux/input.h>
#include "app.h"
#include "haptics.h"
#include "i18n.h"
#include "widgets.h"

#define PAD 20
#define BTN_H 44
#define GAP 10
#define FIELD_H 44

static struct{
	char title[96],body[640],buttons[MODAL_BUTTONS][32];
	int n,focus,pressed;
	void (*done)(int);
	bool (*entry_done)(int,const char *);
	struct spring show,press,swap,shake;
	bool open,keys,outside,entry,numeric,dial,plain;
	char value[256],error[96];int max;
	double tx,ty,dx,dy;
}m;

static float card_w(void){return fminf(app_w-48,440);}
static float body_h(void){return ry_paragraph_height(RY_T_BODY,card_w()-2*PAD,m.body);}
/* buttons whose labels do not fit side by side go one under the other */
static bool stacked(void){
	float w=(card_w()-2*PAD-(m.n-1)*GAP)/m.n;
	for(int i=0;i<m.n;i++){if(ry_label_width(RY_T_BUTTON,m.buttons[i])+24>w){return true;}}
	return false;
}
static float buttons_h(void){return stacked() ? m.n*BTN_H+(m.n-1)*GAP : BTN_H;}
static float full_h(void){return PAD+26+12+body_h()+18+(m.entry ? FIELD_H+34 : 0)+buttons_h()+PAD;}
static int cut(void){return !m.entry || full_h()<=app_h-keyboard_height() ? 0 : 38+FIELD_H+12+buttons_h()+20<=app_h-keyboard_height() ? 1 : 2;}
static float pad(void){return cut() ? 10 : PAD;}
static float field_top(void){int k=cut();return k==2 ? 10 : k ? 48 : PAD+26+12+body_h()+14;}
static float card_h(void){return cut() ? field_top()+FIELD_H+12+buttons_h()+10 : full_h();}
static float card_x(void){return (app_w-card_w())/2;}

static float card_y(void){return (app_h-(m.entry ? keyboard_height() : 0)-card_h())/2+(1-m.show.x)*40;}

static void button_box(int i,float *x,float *y,float *w){
	float bottom=card_y()+card_h()-pad();
	if(stacked()){*w=card_w()-2*PAD;*x=card_x()+PAD;*y=bottom-buttons_h()+i*(BTN_H+GAP);return;}
	*w=(card_w()-2*PAD-(m.n-1)*GAP)/m.n;
	*x=card_x()+PAD+i*(*w+GAP);
	*y=bottom-BTN_H;
}

static void open(const char *title,const char *body,const char *const *buttons,int n){
	if(n<1){n=1;}
	if(n>MODAL_BUTTONS){n=MODAL_BUTTONS;}
	/* still up from the last step: the content changes, the card stays */
	if(m.show.x>.3f){m.swap=(struct spring){0,0,1};}
	else{m.swap=(struct spring){1,0,1};}
	snprintf(m.title,sizeof(m.title),"%s",title);
	for(int i=0;i<n;i++){snprintf(m.buttons[i],sizeof(m.buttons[i]),"%s",buttons[i]);}
	m.n=n;m.focus=0;m.pressed=-1;m.open=true;m.outside=false;
	memset(m.value,0,sizeof(m.value));m.error[0]=0;
	snprintf(m.body,sizeof(m.body),"%s",body);
	spring_to(&m.show,1);
	app_redraw();
}

void modal(const char *title,const char *body,const char *const *buttons,int n,void (*done)(int)){
	m.entry=false;m.entry_done=NULL;m.done=done;
	open(title,body,buttons,n);
}

void modal_entry(const char *title,const char *body,const char *const *buttons,int n,unsigned flags,int max,bool (*done)(int,const char *)){
	m.entry=true;m.entry_done=done;m.done=NULL;m.numeric=flags&(MODAL_DIGITS|MODAL_DIAL);m.dial=flags&MODAL_DIAL;m.plain=flags&MODAL_PLAIN;
	m.max=max<1 ? 1 : max>(int)sizeof(m.value)-1 ? (int)sizeof(m.value)-1 : max;
	open(title,body,buttons,n);
	m.focus=n-1;
}

void modal_error(const char *error){
	snprintf(m.error,sizeof(m.error),"%s",error);
	memset(m.value,0,sizeof(m.value));
	m.shake=(struct spring){0,16,0};
	haptics_play(HAPTIC_REJECT);
	app_redraw();
}

bool modal_shown(void){return m.open;}
bool modal_numeric(void){return m.open && m.entry && m.numeric;}

static void finish(int answer){
	if(m.entry_done){
		char value[sizeof(m.value)];memcpy(value,m.value,sizeof(value));memset(m.value,0,sizeof(m.value));
		bool keep=m.entry_done(answer,value);
		memset(value,0,sizeof(value));
		if(keep){m.pressed=-1;app_redraw();return;}
	}
	m.open=false;spring_to(&m.show,0);m.pressed=-1;
	if(m.done){m.done(answer);}
	app_redraw();
}

void modal_text(const char *value){
	if(!m.open || !m.entry){return;}
	size_t n=strlen(m.value),len=strlen(value),count=0;
	for(const char *p=m.value;*p;p++){if(((unsigned char)*p&0xc0)!=0x80){count++;}}
	if(!len || (unsigned char)value[0]<0x20 || count>=(size_t)m.max || n+len>=sizeof(m.value)){return;}
	if(m.numeric && (len!=1 || !strchr(m.dial ? "0123456789+*#" : "0123456789",value[0]))){return;}
	memcpy(m.value+n,value,len+1);m.error[0]=0;
	app_redraw();
}

bool modal_step(float dt){
	bool moving=spring_step(&m.show,dt,300);
	moving|=spring_step(&m.swap,dt,260);
	moving|=spring_step(&m.shake,dt,900);
	return spring_step(&m.press,dt,900) || moving;
}

void modal_draw(void){
	float s=clampf(m.show.x,0,1);
	if(s<=0){return;}
	ry_pane(0,1e9);
	ry_scrim(0,app_w,s);
	float x=card_x(),y=card_y(),w=card_w();
	ry_card(x,y,w,card_h(),s);
	/* a new step slides in from the right */
	float c=s*clampf(m.swap.x,0,1),cx=x+(1-clampf(m.swap.x,0,1))*24;
	int k=cut();
	if(k && m.error[0]){if(k==1){ry_label_tint(RY_T_SUB,x+PAD,y+30,w-2*PAD,m.error,0,C_ERROR,s);}}
	else if(k<2){ry_label_fit(RY_T_CARD,cx+PAD,y+pad()+20,w-2*PAD,m.title,0,c);}
	if(!k){ry_paragraph(RY_T_BODY,cx+PAD,y+PAD+26+12+16,w-2*PAD,m.body,c);}
	if(m.entry){
		float fy=y+field_top(),fw=w-2*PAD,sx=x+PAD+m.shake.x*30;
		ry_field(x+PAD,fy,fw,FIELD_H,true,m.error[0],s);
		int n=0;
		for(const char *p=m.value;*p;p++){if(((unsigned char)*p&0xc0)!=0x80){n++;}}
		if(m.plain){
			float clip[4],tw=ry_text(F_TEXT,0,0,m.value,16,C_WHITE,0,0),tx=sx+14-fmaxf(0,tw-(fw-30));
			ry_clip_save(clip);ry_clip_in(x+PAD+10,fy,x+PAD+fw-10,fy+FIELD_H);
			ry_text(F_TEXT,tx,fy+28,m.value,16,C_WHITE,s,0);
			if(app_modal_caret()){ry_caret(tx+tw+1,fy+FIELD_H/2-12,24,s);}
			ry_clip_restore(clip);
		}
		else{ry_mask(sx+14,fy+FIELD_H/2,n,fw,app_modal_caret(),s);}
		if(!n){ry_text(F_TEXT,x+PAD+22,fy+28,m.numeric ? _("Digits") : _("Type here"),16,C_WHITE,.35f*c,0);}
		if(m.error[0] && !k){ry_label_tint(RY_T_SUB,x+PAD,fy+FIELD_H+22,fw,m.error,0,C_ERROR,s);}
		keyboard_draw(m.numeric);
	}
	for(int i=0;i<m.n;i++){
		float bx,by,bw;button_box(i,&bx,&by,&bw);
		bool main=i==m.n-1 && m.n>1;
		ry_button(bx,by,bw,BTN_H,0,m.buttons[i],main ? B_ACCENT : B_TILE,i==m.pressed && m.press.x>.5f,m.keys && i==m.focus,s);
	}
}

static int button_at(double x,double y){
	for(int i=0;i<m.n;i++){
		float bx,by,bw;button_box(i,&bx,&by,&bw);
		if(x>=bx && x<bx+bw && y>=by && y<by+BTN_H){return i;}
	}
	return -1;
}

bool modal_touch(int state,double x,double y){
	if(!m.open){return false;}
	if(state==T_CANCEL){m.pressed=-1;m.outside=false;spring_to(&m.press,0);return true;}
	if(m.entry && keyboard_touch(state,x,y,m.numeric)){return true;}
	if(state==T_DOWN){
		m.keys=false;m.tx=x;m.ty=y;m.dx=x;m.dy=y;
		m.pressed=button_at(x,y);
		if(m.pressed>=0){m.press=(struct spring){1,0,1};}
		m.outside=x<card_x() || x>=card_x()+card_w() || y<card_y() || y>=card_y()+card_h();
		return true;
	}
	/* only a tap beside the card cancels, not a swipe */
	if(state==T_MOVE && (fabs(x-m.dx)>12 || fabs(y-m.dy)>12)){m.outside=false;}
	if(state==T_MOVE){m.tx=x;m.ty=y;if(m.pressed>=0 && button_at(x,y)!=m.pressed){spring_to(&m.press,0);}return true;}
	int b=button_at(m.tx,m.ty);
	spring_to(&m.press,0);
	if(m.pressed>=0 && b==m.pressed){haptics_play(HAPTIC_CLICK);finish(b);}
	else if(m.outside && b<0){finish(-1);}
	m.pressed=-1;
	return true;
}

bool modal_key(uint32_t key){
	if(!m.open){return false;}
	bool first=!m.keys;
	m.keys=true;
	if(m.entry && key==KEY_BACKSPACE){
		size_t n=strlen(m.value);
		while(n && ((unsigned char)m.value[--n]&0xc0)==0x80){}
		if(!strcmp(m.value+n,"\xef\xb8\x8f")){while(n && ((unsigned char)m.value[--n]&0xc0)==0x80){}}
		m.value[n]=0;app_redraw();
		return true;
	}
	if(m.entry && (key==KEY_ENTER || key==KEY_KPENTER || key==KEY_OK) && (first || m.focus==m.n-1)){finish(m.n-1);return true;}
	if(key==KEY_ESC || key==KEY_BACKSPACE){finish(-1);}
	else if(first && key!=KEY_LEFT && key!=KEY_RIGHT && key!=KEY_UP && key!=KEY_DOWN){app_redraw();}
	else if((key==KEY_LEFT || key==KEY_UP) && m.focus>0){m.focus--;}
	else if((key==KEY_RIGHT || key==KEY_DOWN) && m.focus<m.n-1){m.focus++;}
	else if(key==KEY_OK || key==KEY_ENTER){finish(m.focus);}
	return true;
}
