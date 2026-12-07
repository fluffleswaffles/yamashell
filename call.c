// SPDX-License-Identifier: GPL-2.0-only
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <linux/input.h>
#include <math.h>
#include <xkbcommon/xkbcommon.h>
#include "ui.h"
#include "config.h"
#include "haptics.h"
#include "apps/common/messages.h"
#include "apps/common/contacts.h"

static bool ringing(struct ui *u){return u->call_incoming && u->call_state==5;}

static void notice(const char *app,const char *title,const char *body,bool critical){
	if(fork()==0){
		setpriority(PRIO_PROCESS,0,0);
		sigset_t mask;sigemptyset(&mask);sigprocmask(SIG_SETMASK,&mask,NULL);
		if(critical){execlp("notify-send","notify-send","-u","critical","-t","0","-a",app,title,body,(char *)NULL);}
		else{execlp("notify-send","notify-send","-a",app,title,body,(char *)NULL);}_exit(127);
	}
}

static void action(struct server *s,bool answer){
	struct ui *u=s->ui;
	sound_stop(u->ring_pid);u->ring_pid=0;haptics_ring(false);
	haptics_play(answer ? HAPTIC_CONFIRM : HAPTIC_CLICK);
	if(u->call_pid>1){if(!answer){kill(-u->call_pid,SIGTERM);}return;}
	pid_t pid=fork();
	if(pid==0){
		setpriority(PRIO_PROCESS,0,0);
		setsid();sigset_t mask;sigemptyset(&mask);sigprocmask(SIG_SETMASK,&mask,NULL);
		const char *directory="/usr/bin",*name=answer ? "modem-answer" : ringing(u) ? "modem-reject" : "modem-hangup";
#ifdef YAMASHELL_HOST
		const char *mock=getenv("YAMASHELL_MODEM_HELPERS");if(mock && *mock){directory=mock;}
#endif
		char path[512];snprintf(path,sizeof(path),"%s/%s",directory,name);
		execl(path,name,(char *)NULL);_exit(127);
	}
	if(pid>0){u->call_pid=pid;}
	schedule_repaint(s,true);
}

static int poll_call(void *data){
	struct server *s=data;struct ui *u=s->ui;unsigned long long stamp;unsigned id=0,state=0,incoming=0;struct timespec now;
	clock_gettime(CLOCK_MONOTONIC,&now);
	const char *directory="/run/rapuyama-modem";
#ifdef YAMASHELL_HOST
	const char *mock=getenv("YAMASHELL_MODEM_STATE");if(mock && *mock){directory=mock;}
#endif
	char path[640];snprintf(path,sizeof(path),"%s/calls",directory);
	FILE *f=fopen(path,"r");
	if(f){
		char number[24];
		if(fscanf(f,"%llu %x %u %u %23s",&stamp,&id,&state,&incoming,number)!=5 || stamp>(unsigned long long)now.tv_sec || (unsigned long long)now.tv_sec-stamp>8 || !(id&7) || state==0 || state>12 || incoming>1){id=0;}
		else{snprintf(u->caller,sizeof(u->caller),"%s",strcmp(number,"-") ? number : "");}
		fclose(f);
	}
	if(u->call_pid>1 && kill(u->call_pid,0)){u->call_pid=0;}
	if(!id && u->call_pid>1){kill(-u->call_pid,SIGTERM);}
	if(id!=u->call_id){
		u->call_started=0;u->call_focus=0;u->call_pad=false;u->call_digits[0]=0;u->call_pressed=-1;
		if(u->call_speaker){u->call_speaker=false;config_set("call_speaker","0");}
	}
	if(id && state==8 && !u->call_started){u->call_started=now.tv_sec;}
	bool changed=id!=u->call_id || state!=u->call_state || incoming!=u->call_incoming;
	u->call_id=id;u->call_state=id ? state : 0;u->call_incoming=id && incoming;u->call_answered=id && (state==7 || state==8);
	bool shown=id!=0;
	if(shown){power_pointer(s);}
	proximity_enable(s,shown && !ringing(u));
	if(shown!=u->call_shown){
		u->call_shown=shown;schedule_repaint(s,true);
		spring_to(&u->call_show,shown ? 1 : 0);
	}
	if(changed || (shown && u->call_started)){schedule_repaint(s,true);}
	if(u->ring_pid>1 && kill(u->ring_pid,0)){u->ring_pid=0;}
	/* the ringtone's DSP stream opened during the call setup asserts the modem (hal_mdi.c 1119): it waits */
	static uint32_t ring_since;
	if(!ringing(u)){ring_since=0;}
	else if(!ring_since){ring_since=milliseconds();}
	char delay[16]="2000";config_get("ring_delay_ms",delay,sizeof(delay));
	if(ringing(u) && u->call_pid<=1){if(u->ring_pid<=1 && milliseconds()-ring_since>=(uint32_t)atoi(delay)){u->ring_pid=sound_play(SOUND_RING);}}
	else{sound_stop(u->ring_pid);u->ring_pid=0;}
	haptics_ring(ringing(u) && u->call_pid<=1 && !sound_dnd());
	float ring=ringing(u) ? (u->call_ring.to>.5f ? 0 : 1) : 0;
	if(ring!=u->call_ring.to){spring_to(&u->call_ring,ring);schedule_repaint(s,true);}
	snprintf(path,sizeof(path),"%s/failed",directory);
	char reason[24]="";unsigned failed=0;FILE *failure=fopen(path,"r");
	if(failure){
		fscanf(failure,"%23s",reason);fclose(failure);
		failed=!strcmp(reason,"observer") ? 1 : !strcmp(reason,"runtime") ? 3 : 2;
	}
	if(failed && failed!=u->modem_failed){
		notice("Phone","Modem unavailable",failed==1 ? "Call status is temporarily unavailable. The modem has not been restarted." : failed==3 ? "The modem runtime stopped. A fresh Linux boot is required." : "The modem could not be activated.",failed==3);
	}
	u->modem_failed=failed;
	/* by id, not the newest time: a late SMS carries its older network time */
	static unsigned checked,full_checked;static bool loaded;static uint64_t seen[MESSAGE_LIMIT];static int nseen;
	static struct{ino_t ino;struct timespec mtim;}dir_stamp[4];
	if(milliseconds()-checked>2000){
		checked=milliseconds();
		const char *base=getenv("XDG_DATA_HOME"),*home=getenv("HOME");
		char root[512],paths[4][560];
		if(base && *base){snprintf(root,sizeof(root),"%s/yamashell/messages",base);}
		else{snprintf(root,sizeof(root),"%s/.local/share/yamashell/messages",home ? home : "/root");}
		snprintf(paths[0],sizeof(paths[0]),"%s",root);
		snprintf(paths[1],sizeof(paths[1]),"%s-incoming",root);
		snprintf(paths[2],sizeof(paths[2]),"%s-parts",root);
		snprintf(paths[3],sizeof(paths[3]),"/tmp/modem-sms-inbox");
		bool dirs_changed=!loaded || (milliseconds()-full_checked>30000);
		for(int i=0;i<4;i++){
			struct stat st={0};
			if(stat(paths[i],&st)!=0){st.st_ino=0;st.st_mtim=(struct timespec){0};}
			if(st.st_ino!=dir_stamp[i].ino || st.st_mtim.tv_sec!=dir_stamp[i].mtim.tv_sec || st.st_mtim.tv_nsec!=dir_stamp[i].mtim.tv_nsec){
				dir_stamp[i].ino=st.st_ino;dir_stamp[i].mtim=st.st_mtim;dirs_changed=true;
			}
		}
		if(dirs_changed){
			full_checked=checked;
			struct message *messages=calloc(MESSAGE_LIMIT,sizeof(*messages));
			if(messages){
				int n=messages_load(messages,MESSAGE_LIMIT),fresh=-1,count=0;static uint64_t now[MESSAGE_LIMIT];
				for(int i=0;i<n;i++){
					if(messages[i].outgoing){continue;}
					uint64_t h=1469598103934665603ULL;for(const char *p=messages[i].id;*p;p++){h=(h^(unsigned char)*p)*1099511628211ULL;}
					bool known=false;for(int k=0;k<nseen;k++){if(seen[k]==h){known=true;break;}}
					if(!known){fresh=i;}now[count++]=h;
				}
				if(loaded && fresh>=0){notice("Messages","New message",messages[fresh].number,false);}
				memcpy(seen,now,count*sizeof(*now));nseen=count;loaded=true;free(messages);
			}
		}
	}
	wl_event_source_timer_update(u->call_poll,500);return 0;
}

enum{B_END,B_MUTE,B_SPEAKER,B_PAD,B_HIDE,B_KEY};
static const char pad_keys[]="123456789*0#";

static bool in_call(struct ui *u){return u->call_shown && !ringing(u) && u->call_state<9;}

#define TONE_MIN_MS 120
static pid_t tone_last;static uint32_t tone_at;static bool tone_on;

static void tone_run(const char *command,unsigned delay_ms){
	char script[256];
	snprintf(script,sizeof(script),"while [ %d -gt 0 ] && kill -0 %d 2>/dev/null; do usleep 20000; done; [ %u -gt 0 ] && usleep %u; exec /usr/bin/modem-callctl %s",
		(int)tone_last,(int)tone_last,delay_ms,delay_ms*1000,command);
	pid_t pid=fork();
	if(pid==0){
		setpriority(PRIO_PROCESS,0,0);
		setsid();sigset_t mask;sigemptyset(&mask);sigprocmask(SIG_SETMASK,&mask,NULL);
		execl("/bin/sh","sh","-c",script,(char *)NULL);_exit(127);
	}
	if(pid>0){tone_last=pid;}
}

static void tone_stop(void){
	if(!tone_on){return;}
	uint32_t held=milliseconds()-tone_at;
	tone_run("dtmf-stop",held<TONE_MIN_MS ? TONE_MIN_MS-held : 0);
	tone_on=false;
}

static void send_dtmf(struct server *s,char c){
	struct ui *u=s->ui;size_t n=strlen(u->call_digits);
	tone_stop();
	if(n>=sizeof(u->call_digits)-1){memmove(u->call_digits,u->call_digits+1,n);n--;}
	u->call_digits[n]=c;u->call_digits[n+1]=0;
	haptics_play(HAPTIC_TICK);
	char command[16];snprintf(command,sizeof(command),"dtmf %c",c);
	tone_run(command,0);tone_on=true;tone_at=milliseconds();
	schedule_repaint(s,true);
}

static void speaker(struct server *s,bool on){
	s->ui->call_speaker=on;config_set("call_speaker",on ? "1" : "0");
	haptics_play(on ? HAPTIC_ON : HAPTIC_OFF);schedule_repaint(s,true);
}

static void button_box(int b,float *cx,float *cy,float *r){
	float gap=fminf(ui_w/4.f,140);
	*r=30;*cx=ui_w/2.f+(b-B_SPEAKER)*gap;*cy=ui_h-168;
}

static void pad_box(int k,float *x,float *y,float *w,float *h){
	float top=100,bottom=ui_h-104,kh=fminf(56,((bottom-top)-30)/4),bw=3*84+20,bh=4*kh+30;
	*w=84;*h=kh;*x=(ui_w-bw)/2+(k%3)*94;*y=top+((bottom-top)-bh)/2+(k/3)*(kh+10);
}

static void end_box(struct ui *u,float *x,float *w){*x=u->call_pad ? 104 : 24;*w=ui_w-24-*x;}

static int hit_button(struct ui *u,double x,double y){
	float ex,ew;end_box(u,&ex,&ew);
	if(y>ui_h-90 && y<ui_h-26 && x>=ex && x<ex+ew){return B_END;}
	if(u->call_pad){
		if(y>ui_h-90 && y<ui_h-26 && x>=24 && x<88){return B_HIDE;}
		for(int k=0;k<12;k++){float px,py,pw,ph;pad_box(k,&px,&py,&pw,&ph);if(x>=px && x<px+pw && y>=py && y<py+ph){return B_KEY+k;}}
		return -1;
	}
	for(int b=B_MUTE;b<=B_PAD;b++){float cx,cy,r;button_box(b,&cx,&cy,&r);if(hypot(x-cx,y-cy)<r+14){return b;}}
	return -1;
}

static void press_button(struct server *s,int b){
	struct ui *u=s->ui;
	if(b==B_END){action(s,false);}
	else if(b==B_MUTE){haptics_play(HAPTIC_REJECT);}
	else if(b==B_SPEAKER){speaker(s,!u->call_speaker);}
	else if(b==B_PAD || b==B_HIDE){u->call_pad=!u->call_pad;u->call_focus=B_END;haptics_play(HAPTIC_CLICK);}
	else if(b>=B_KEY){send_dtmf(s,pad_keys[b-B_KEY]);}
	schedule_repaint(s,true);
}

bool call_key(struct server *s,uint32_t key,uint32_t state){
	if(!s->ui->call_shown){return false;}
	if(!state){tone_stop();return true;}
	struct ui *u=s->ui;
	if(state==2 && in_call(u)){return true;}
	u->keys=true;
	if(key==KEY_PICKUP_PHONE || key==KEY_PHONE){if(ringing(u)){action(s,true);}return true;}
	if(state && (key==KEY_HANGUP_PHONE)){action(s,false);return true;}
	if(in_call(u)){
		char c[8];int len=xkb_state_key_get_utf8(s->keys,key+8,c,sizeof(c));
		if(len==1 && strchr(pad_keys,c[0])){send_dtmf(s,c[0]);return true;}
		if(key==KEY_ESC || key==KEY_BACKSPACE){if(u->call_pad){u->call_pad=false;schedule_repaint(s,true);}else{action(s,false);}return true;}

		if(!u->call_pad){
			if(key==KEY_UP && u->call_focus==B_END){u->call_focus=B_SPEAKER;}
			else if(key==KEY_DOWN){u->call_focus=B_END;}
			else if(key==KEY_LEFT && u->call_focus>B_MUTE){u->call_focus--;}
			else if(key==KEY_RIGHT && u->call_focus>=B_MUTE && u->call_focus<B_PAD){u->call_focus++;}
		}
		if(key==KEY_ENTER || key==KEY_KPENTER || key==KEY_OK){press_button(s,u->call_focus);}
		schedule_repaint(s,true);
		return true;
	}
	if(key==KEY_ENTER || key==KEY_KPENTER || key==KEY_OK){action(s,ringing(u) && u->call_focus==0);}
	if(key==KEY_LEFT || key==KEY_RIGHT){u->call_focus=!u->call_focus;schedule_repaint(s,true);}
	if(key==KEY_ESC){action(s,false);}
	return true;
}

bool call_touch(struct server *s,double x,double y,int state){
	struct ui *u=s->ui;
	if(!u->call_shown){return false;}
	if(in_call(u)){
		if(state==1){
			u->call_touch_x=x;u->call_touch_y=y;u->call_pressed=hit_button(u,x,y);u->call_focus=B_END;u->keys=false;
			if(u->call_pressed>=B_KEY){send_dtmf(s,pad_keys[u->call_pressed-B_KEY]);}
		}
		else if(state==2){if(fabs(x-u->call_touch_x)>20 || fabs(y-u->call_touch_y)>20){u->call_pressed=-1;}}
		else{
			tone_stop();
			if(u->call_pressed>=0 && u->call_pressed<B_KEY && hit_button(u,x,y)==u->call_pressed){press_button(s,u->call_pressed);}
			u->call_pressed=-1;
		}
		schedule_repaint(s,true);
		return true;
	}
	if(state==1){u->call_touch_x=x;u->call_touch_y=y;spring_to(&u->call_press,y>ui_h-90 ? 1 : 0);}
	if(!state){spring_to(&u->call_press,0);}
	schedule_repaint(s,true);
	if(!state && y>ui_h-90 && y<ui_h-26 && fabs(x-u->call_touch_x)<20 && fabs(y-u->call_touch_y)<20){action(s,ringing(u) && x<ui_w/2);}
	return true;
}

void call_draw(struct server *s,struct layer *l){
	struct ui *u=s->ui;float a=clampf(u->call_show.x,0,1);if(a<=0){return;}
	float dy=(1-u->call_show.x)*28,cx=ui_w/2.f,cy=80+dy,r=38+6*u->call_ring.x;
	rect(l,0,0,ui_w,ui_h,0,rgb(0x1f1f1f,a),rgb(0x080808,a));
	const char *name=contacts_name(u->caller);char shown[128];
	const char *status=ringing(u) ? "Incoming call" : u->call_state==4 ? "Ringing" : u->call_state==8 ? "Connected" : u->call_state==9 || u->call_state==10 ? "Ending call" : u->call_incoming ? "Connecting" : "Calling";
	char duration[64];if(u->call_started && u->call_state==8){struct timespec now;clock_gettime(CLOCK_MONOTONIC,&now);unsigned t=now.tv_sec-u->call_started;snprintf(duration,sizeof(duration),"%u:%02u",t/60,t%60);status=duration;}
	bool pad=in_call(u) && u->call_pad;
	if(pad){
		fit_text(u,F_TEXT,name,17,ui_w/2.f-40,shown,sizeof(shown));
		text(u,l,F_TEXT,24,STATUS+24+dy,shown,17,white(.8f*a),0);
		text(u,l,F_TEXT,ui_w-24,STATUS+24+dy,status,17,white(.6f*a),2);
		const char *d=u->call_digits;
		while(*d && text_width(u,F_LIGHT,d,28)>ui_w-48){d++;}
		text(u,l,F_LIGHT,cx,84+dy,d,28,white(a),1);
		for(int k=0;k<12;k++){
			float px,py,pw,ph;pad_box(k,&px,&py,&pw,&ph);py+=dy;
			bool hot=u->call_pressed==B_KEY+k;
			rect(l,px,py,pw,ph,10,rgb(hot ? 0x5e5e5e : 0x484848,a),rgb(hot ? 0x303030 : 0x1f1f1f,a));
			char key[2]={pad_keys[k],0};
			text(u,l,F_TEXT,px+pw/2,py+ph/2+9,key,24,white(a),1);
		}
	}
	else{
		rect(l,cx-r,cy-r,2*r,2*r,r,rgb(theme_accent,.08f*a),rgb(theme_accent2,.08f*a));
		icon(u,l,cx,cy,0xe7fd,42,white(a));
		fit_text(u,F_LIGHT,name,30,ui_w-40,shown,sizeof(shown));
		text(u,l,F_LIGHT,cx,150+dy,shown,30,white(a),1);
		if(*u->caller && strcmp(name,u->caller)){text(u,l,F_TEXT,cx,182+dy,u->caller,18,white(.6f*a),1);}
		text(u,l,F_TEXT,cx,218+dy,status,19,white(.65f*a),1);
	}
	if(in_call(u)){
		if(!pad){
			static const char *const names[]={"","Mute","Speaker","Keypad"};
			static const uint32_t icons[]={0,0xe02b,0xe050,0xe0bc};
			for(int b=B_MUTE;b<=B_PAD;b++){
				float bx,by,br;button_box(b,&bx,&by,&br);by+=dy;
				bool on=b==B_SPEAKER && u->call_speaker,hot=u->call_pressed==b,na=b==B_MUTE;float k=na ? .4f : 1;
				if(u->keys && u->call_focus==b){rect(l,bx-br-4,by-br-4,2*br+8,2*br+8,br+4,white(.25f*a),white(.25f*a));}
				if(on){rect(l,bx-br,by-br,2*br,2*br,br,rgb(theme_accent,a),rgb(theme_accent2,a));}
				else{rect(l,bx-br,by-br,2*br,2*br,br,rgb(hot ? 0x5e5e5e : 0x484848,a),rgb(hot ? 0x303030 : 0x1f1f1f,a));}
				icon(u,l,bx,by,icons[b],26,white(a*k));
				text(u,l,F_TEXT,bx,by+br+22,names[b],15,white(.75f*a*k),1);
			}
		}
		else{
			bool hot=u->call_pressed==B_HIDE;
			rect(l,24,ui_h-90+dy,64,64,32,rgb(hot ? 0x5e5e5e : 0x484848,a),rgb(hot ? 0x303030 : 0x1f1f1f,a));
			icon(u,l,56,ui_h-58+dy,0xe31a,26,white(a));
		}
		float ex,ew;end_box(u,&ex,&ew);
		if(u->keys && u->call_focus==B_END){rect(l,ex-3,ui_h-93+dy,ew+6,70,35,white(.25f*a),white(.25f*a));}
		rect(l,ex,ui_h-90+dy,ew,64,32,rgb(0xb84141,a),rgb(0x782525,a));
		icon(u,l,ex+32,ui_h-58+dy,0xe0b1,26,white(a));
		text(u,l,F_TEXT,ex+ew/2+10,ui_h-50+dy,"End call",20,white(a),1);
		return;
	}
	for(int i=0;i<(ringing(u) ? 2 : 1);i++){
		bool answer=ringing(u) && !i;float w=ringing(u) ? (ui_w-60)/2.f : ui_w-48,x=ringing(u) ? 20+i*(w+20) : 24;
		if(u->call_focus==i){rect(l,x-3,ui_h-93+dy,w+6,70,35,white(.25f*a),white(.25f*a));}
		rect(l,x,ui_h-90+dy,w,64,32,rgb(answer ? 0x34864f : 0xb84141,a),rgb(answer ? 0x205732 : 0x782525,a));
		icon(u,l,x+32,ui_h-58+dy,answer ? 0xe0b0 : 0xe0b1,26,white(a));
		text(u,l,F_TEXT,x+w/2+10,ui_h-50+dy,answer ? "Answer" : ringing(u) ? "Decline" : "End call",20,white(a),1);
	}
}

void call_init(struct server *s){s->ui->call_poll=wl_event_loop_add_timer(s->loop,poll_call,s);wl_event_source_timer_update(s->ui->call_poll,500);}
