// SPDX-License-Identifier: GPL-2.0-only
/* modal: the app dims, a card springs up with a title, text and up to three buttons.
 * while it is open it takes every key and touch: left / right pick a button, OK presses it,
 * end or a tap beside the card cancels. modal_entry adds a masked field (PINs, passwords)
 * and can keep the card up across steps */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <linux/input.h>
#include "app.h"
#include "haptics.h"

#define PAD 20
#define LINES 8
#define LINE_H 22
#define BTN_H 44
#define GAP 10
#define FIELD_H 44

static struct{
	char title[96],lines[LINES][160],buttons[MODAL_BUTTONS][32];
	int n,nlines,focus,pressed;
	void (*done)(int);
	bool (*entry_done)(int,const char *);
	struct spring show,press,swap,shake;
	bool open,keys,outside,entry,numeric;
	char value[64],error[96];int max;
	double tx,ty,dx,dy;
}m;

static float card_w(void){return fminf(app_w-48,440);}
static float card_h(void){return PAD+26+12+m.nlines*LINE_H+18+(m.entry ? FIELD_H+34 : 0)+BTN_H+PAD;}
static float card_x(void){return (app_w-card_w())/2;}

static float card_y(void){return (app_h-(m.entry ? keyboard_height() : 0)-card_h())/2+(1-m.show.x)*40;}

static void button_box(int i,float *x,float *y,float *w){
	*w=(card_w()-2*PAD-(m.n-1)*GAP)/m.n;
	*x=card_x()+PAD+i*(*w+GAP);
	*y=card_y()+card_h()-PAD-BTN_H;
}

static void wrap(const char *body){
	float max=card_w()-2*PAD;
	m.nlines=0;
	while(*body && m.nlines<LINES){
		char *l=m.lines[m.nlines++];size_t n=0,fit=0;
		while(body[n] && body[n]!='\n' && n<sizeof(m.lines[0])-1){
			size_t end=n;
			while(body[end]==' '){end++;}
			while(body[end] && body[end]!=' ' && body[end]!='\n'){end++;}
			if(end>=sizeof(m.lines[0])){break;}
			memcpy(l,body,end);l[end]=0;
			if(fit && text(F_TEXT,0,0,l,16,C_WHITE,0,0)>max){break;}
			n=fit=end;
		}

		if(!fit && *body!='\n'){fit=sizeof(m.lines[0])-1;}
		memcpy(l,body,fit);l[fit]=0;
		body+=fit;
		while(*body==' '){body++;}
		if(*body=='\n'){body++;}
	}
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
	wrap(body);
	spring_to(&m.show,1);
	app_redraw();
}

void modal(const char *title,const char *body,const char *const *buttons,int n,void (*done)(int)){
	m.entry=false;m.entry_done=NULL;m.done=done;
	open(title,body,buttons,n);
}

void modal_entry(const char *title,const char *body,const char *const *buttons,int n,bool numeric,int max,bool (*done)(int,const char *)){
	m.entry=true;m.entry_done=done;m.done=NULL;m.numeric=numeric;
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
	if(m.numeric && (len!=1 || value[0]<'0' || value[0]>'9')){return;}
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
	clip(0,0,app_w,app_h);
	fill(0,0,app_w,app_h,0,0,0,.55f*s);
	float x=card_x(),y=card_y(),w=card_w();
	fill(x,y,w,card_h(),18,0x343434,0x232323,s);
	/* a new step slides in from the right */
	float c=s*clampf(m.swap.x,0,1),cx=x+(1-clampf(m.swap.x,0,1))*24;
	text(F_TEXT,cx+PAD,y+PAD+20,m.title,21,C_WHITE,c,0);
	for(int i=0;i<m.nlines;i++){text(F_TEXT,cx+PAD,y+PAD+26+12+16+i*LINE_H,m.lines[i],16,C_WHITE,.75f*c,0);}
	if(m.entry){
		float fy=y+PAD+26+12+m.nlines*LINE_H+14,fw=w-2*PAD,sx=x+PAD+m.shake.x*30;
		fill(x+PAD,fy,fw,FIELD_H,10,C_BUBBLE,C_BUBBLE,s);
		fill(x+PAD+10,fy+FIELD_H-2,fw-20,2,1,m.error[0] ? 0xff8a80 : C_ACCENT,m.error[0] ? 0xff8a80 : C_ACCENT2,s);
		int n=0;
		for(const char *p=m.value;*p;p++){if(((unsigned char)*p&0xc0)!=0x80){n++;}}
		float dot=12,gap=10,max=(fw-24)/(dot+gap);
		for(int i=0;i<n && i<max;i++){fill(sx+14+i*(dot+gap),fy+(FIELD_H-dot)/2,dot,dot,dot/2,C_WHITE,C_WHITE,s);}
		if(app_modal_caret()){fill(sx+14+fminf(n,max)*(dot+gap)-(n ? 4 : 0),fy+10,2,FIELD_H-20,1,C_ACCENT,C_ACCENT2,s);}
		if(!n){text(F_TEXT,x+PAD+22,fy+28,m.numeric ? "Digits" : "Type here",16,C_WHITE,.35f*c,0);}
		if(m.error[0]){text(F_TEXT,x+PAD,fy+FIELD_H+22,m.error,15,0xff8a80,s,0);}
		keyboard_draw(m.numeric);
	}
	for(int i=0;i<m.n;i++){
		float bx,by,bw;button_box(i,&bx,&by,&bw);
		bool main=i==m.n-1 && m.n>1;
		if(m.keys && i==m.focus){fill(bx-3,by-3,bw+6,BTN_H+6,(BTN_H+6)/2.f,C_WHITE,C_WHITE,.85f*s);}
		fill(bx,by,bw,BTN_H,BTN_H/2.f,main ? C_ACCENT : C_TILE,main ? C_ACCENT2 : C_TILE2,s);
		if(i==m.pressed){fill(bx,by,bw,BTN_H,BTN_H/2.f,0,0,.3f*m.press.x*s);}
		text(F_TEXT,bx+bw/2,by+28,m.buttons[i],17,C_WHITE,s,1);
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
