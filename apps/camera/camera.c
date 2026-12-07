// SPDX-License-Identifier: GPL-2.0-only
/* camera: the VideoCore draws the viewfinder itself, a display element over the app's rectangle */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "app.h"
#include "haptics.h"
#include "merge.h"
#include "photo.h"
#include "vccam.h"

#define STRIP 96
#define LAYER 20		/* above the shell's EGL windows (10), the shade too */
#define TOP_PX ((int)lroundf(30*config_scale())) /* the shell puts app windows under its status bar */
#define ZOOM_MAX 8.f
#define TORCH "/sys/class/leds/e6:white:torch/brightness"
#define QUALITY 97
#define NIGHT_SHOTS 4
enum{S_OFF,S_STARTING,S_ON,S_FAILED};
enum{B_SWITCH,B_NIGHT,B_SHUTTER,B_FLASH,B_TORCH,B_VIDEO,B_MORE,B_COUNT};
static const uint32_t glyphs[B_COUNT]={0xe41e,0xef44,0xe412,0xe3e7,0xe25f,0xe04b,0xe5d3};
static const char *const names[B_COUNT]={[B_NIGHT]="Night",[B_FLASH]="Flash",[B_TORCH]="Torch"};
static const int full[]={B_SWITCH,B_NIGHT,B_SHUTTER,B_FLASH,B_TORCH,B_VIDEO},compact[]={B_SWITCH,B_SHUTTER,B_VIDEO,B_MORE},extra[]={B_NIGHT,B_FLASH,B_TORCH};
#define NFULL (int)(sizeof(full)/sizeof(*full))
#define NCOMPACT (int)(sizeof(compact)/sizeof(*compact))
#define NEXTRA (int)(sizeof(extra)/sizeof(*extra))
#define EXTRA_ROW 56

static int fd=-1,camera=VCCAM_REAR,pressed=-1;
static _Atomic int state=S_OFF;
static char failure[128];
static pthread_t thread;
static bool running_thread,torch,dragging,night,flash,more;
static pthread_t shot_thread,stop_thread;
static bool shot_joinable,stop_joinable,video;
static _Atomic bool recording;
static uint32_t record_at;
static _Atomic bool busy;
static char status[160];
static uint32_t status_at,view_at;
static struct vccam_view shown;
static float zoom=1,zoom_sent=1,drag_zoom,spin;
static double drag_y;
static uint32_t zoom_next;static unsigned zoom_failed;
static void say(const char *format,const char *what);
static struct spring press[B_COUNT];

static void *start(void *arg){
	(void)arg;struct vccam_start s={.camera=(uint32_t)camera|(video ? VCCAM_VIDEO : 0)};
	if(!ioctl(fd,VCCAM_IOC_START,&s)){state=S_ON;return NULL;}
	snprintf(failure,sizeof(failure),"%s",errno==EBUSY ? "The camera is busy. If it stays so, restart the phone." :
		errno==ETIMEDOUT ? "The camera did not answer." : strerror(errno));
	state=S_FAILED;return NULL;
}

static void begin(void){
	if(running_thread){pthread_join(thread,NULL);running_thread=false;}
	zoom=zoom_sent=1;night=flash=false;state=S_STARTING;
	if(pthread_create(&thread,NULL,start,NULL)){snprintf(failure,sizeof(failure),"No thread for the camera.");state=S_FAILED;return;}
	running_thread=true;
}

static void set_torch(bool on){
	FILE *f=fopen(TORCH,"w");if(!f){return;}
	bool ok=fputs(on ? "1" : "0",f)>=0;
	if(fclose(f)==0 && ok){torch=on;}
}
/* a crash leaves no torch on (TERM/INT end app_run, which turns it off; a KILL is caught at the next start) */
static void torch_crash(int sig){
	int f=open(TORCH,O_WRONLY|O_CLOEXEC);if(f>=0){if(write(f,"0",1)){}close(f);}
	signal(sig,SIG_DFL);raise(sig);
}

static void frame_rect(float *x,float *y,float *w,float *h){
	bool wide=app_w>=app_h;float aw=wide ? app_w-STRIP : app_w,ah=wide ? app_h : app_h-STRIP;
	*w=fminf(aw,ah*4/3.f);*h=*w*3/4.f;*x=(aw-*w)/2;*y=(ah-*h)/2;
}

/* too short for all six: night, flash and torch go behind the more button */
static bool crowded(void){return (app_w>=app_h ? app_h : app_w)/NFULL<60;}
static const int *strip(int *n){*n=crowded() ? NCOMPACT : NFULL;return crowded() ? compact : full;}

static void extra_panel(float *x,float *y,float *w,float *h){
	float fx,fy,fw,fh;frame_rect(&fx,&fy,&fw,&fh);
	*w=fminf(fw-24,240);*h=NEXTRA*EXTRA_ROW+16;*x=fx+(fw-*w)/2;*y=fy+(fh-*h)/2;
}

static bool button(int b,float *cx,float *cy,float *r){
	int n;const int *ids=strip(&n);
	for(int k=0;k<NEXTRA && more && crowded();k++){
		if(extra[k]!=b){continue;}
		float x,y,w,h;extra_panel(&x,&y,&w,&h);
		*cx=x+34;*cy=y+8+(k+.5f)*EXTRA_ROW;*r=22;return true;
	}
	for(int i=0;i<n;i++){
		if(ids[i]!=b){continue;}
		bool wide=app_w>=app_h;float along=(i+.5f)*(wide ? app_h : app_w)/n,across=(wide ? app_w : app_h)-STRIP/2.f;
		*cx=wide ? across : along;*cy=wide ? along : across;*r=b==B_SHUTTER ? 30 : 22;return true;
	}
	return false;
}

static void update_view(void){
	struct vccam_view v={0};
	if(state==S_ON && app_focused() && app_activated() && !modal_shown() && !(more && crowded())){
		float x,y,w,h;frame_rect(&x,&y,&w,&h);
		v=(struct vccam_view){(int)lroundf(x*app_scale),TOP_PX+(int)lroundf(y*app_scale),(uint32_t)lroundf(w*app_scale),(uint32_t)lroundf(h*app_scale),LAYER,1};
	}
	/* a shot holds the driver: no ioctls until it is done */
	if(busy || !memcmp(&v,&shown,sizeof(v)) || !(state==S_ON || shown.on) || app_ms()-view_at<1000){return;}
	if(!ioctl(fd,VCCAM_IOC_VIEW,&v)){shown=v;}else{view_at=app_ms();}
}

static void set_zoom(float z){zoom=clampf(z,1,ZOOM_MAX);app_redraw();}

static void send_zoom(void){
	if(state!=S_ON || busy || fabsf(zoom-zoom_sent)<.01f || (int32_t)(app_ms()-zoom_next)<0){return;}
	struct vccam_prop p={VCCAM_PROP_ZOOM,(uint32_t)lroundf(zoom*65536)};
	if(!ioctl(fd,VCCAM_IOC_PROP,&p)){zoom_sent=zoom;zoom_next=app_ms()+40;zoom_failed=0;return;}
	zoom_next=app_ms()+1000;
	if(++zoom_failed>=3){zoom_failed=0;zoom=zoom_sent;say("The camera refused the zoom","");app_redraw();}
}

static void switch_camera(void){
	if(state==S_STARTING || busy){return;}
	if(state==S_ON){
		struct vccam_view off={0};
		if(ioctl(fd,VCCAM_IOC_VIEW,&off) || ioctl(fd,VCCAM_IOC_STOP)){
			snprintf(failure,sizeof(failure),"The camera did not stop (%s). Restart the phone if it stays so.",strerror(errno));
			state=S_FAILED;return;
		}
		shown=off;
	}
	camera=camera==VCCAM_REAR ? VCCAM_FRONT : VCCAM_REAR;video=false;begin();
}

static void switch_video(void){
	if(state==S_STARTING || busy){return;}
	if(state==S_ON){
		struct vccam_view off={0};
		if(ioctl(fd,VCCAM_IOC_VIEW,&off) || ioctl(fd,VCCAM_IOC_STOP)){
			snprintf(failure,sizeof(failure),"The camera did not stop (%s). Restart the phone if it stays so.",strerror(errno));
			state=S_FAILED;return;
		}
		shown=off;
	}
	video=!video;camera=VCCAM_REAR;begin();
}

__attribute__((noinline)) static void say(const char *fmt,const char *arg){snprintf(status,sizeof(status),fmt,arg);status_at=app_ms();}

static bool set_prop(uint32_t key,uint32_t value){struct vccam_prop p={key,value};return !ioctl(fd,VCCAM_IOC_PROP,&p);}

static const char *base(const char *path){const char *b=strrchr(path,'/');return b ? b+1 : path;}

static void shot_failed(int e){
	if(e==EBADMSG){say("No JPEG in what the camera sent","");}
	else{say("The photo failed: %s",strerror(e));}
}

/* in its own thread: the ioctl waits until the VC has sent the whole JPEG */
static void *shoot(void *arg){
	(void)arg;char path[600];
	set_prop(VCCAM_PROP_QUALITY,QUALITY);
	if(!photo_path(path,sizeof(path),night ? "_night" : "")){say("No place to save photos (%s)",strerror(errno));busy=false;return NULL;}
	if(!night){
		say("Taking a photo","");int e=photo_take(fd,path);
		if(e){shot_failed(e);}else{say("Saved %s",base(path));}
		busy=false;return NULL;
	}
	char frames[NIGHT_SHOTS][620];const char *in[NIGHT_SHOTS];int n=0;
	for(int k=0;k<NIGHT_SHOTS;k++){
		char what[48];snprintf(what,sizeof(what),"%d of %d",k+1,NIGHT_SHOTS);say("Night shot %s, hold still",what);
		snprintf(frames[k],sizeof(frames[k]),"%s.%d",path,k);
		int e=photo_take(fd,frames[k]);
		if(e){shot_failed(e);break;}
		in[n++]=frames[k];
	}
	if(n>1){
		say("Merging the night shots","");struct merge_report r;
		if(merge_burst(in,n,path,95,&r)){char what[48];snprintf(what,sizeof(what),"%d",r.used);say("Saved, %s shots merged",what);}
		else{rename(frames[0],path);say("Merging failed; saved the first shot","");}
	}else if(n==1){rename(frames[0],path);say("Saved %s",base(path));}
	for(int k=0;k<n;k++){unlink(frames[k]);}
	busy=false;return NULL;
}

static bool video_path(char *out,size_t n){
	const char *home=getenv("HOME");char dir[512];
	snprintf(dir,sizeof(dir),"%s/Videos",home ? home : "/tmp");mkdir(dir,0755);
	snprintf(dir,sizeof(dir),"%s/Videos/Camera",home ? home : "/tmp");
	if(mkdir(dir,0755) && errno!=EEXIST){return false;}
	time_t t=time(NULL);struct tm tm;localtime_r(&t,&tm);
	char stamp[32];strftime(stamp,sizeof(stamp),"%Y%m%d_%H%M%S",&tm);
	snprintf(out,n,"%s/VID_%s.h264",dir,stamp);
	for(int k=2;!access(out,F_OK);k++){
		if(k>=100){errno=EEXIST;return false;}
		snprintf(out,n,"%s/VID_%s_%d.h264",dir,stamp,k);
	}
	return true;
}

static void *record(void *arg){
	(void)arg;char path[600];
	if(!video_path(path,sizeof(path))){say("No place to save videos (%s)",strerror(errno));recording=false;busy=false;return NULL;}
	FILE *f=fopen(path,"wb");if(!f){say("No place to save videos (%s)",strerror(errno));recording=false;busy=false;return NULL;}
	struct vccam_record r={.on=1};
	if(ioctl(fd,VCCAM_IOC_RECORD,&r)){say("Recording failed: %s",strerror(errno));fclose(f);unlink(path);recording=false;busy=false;return NULL;}
	static char buf[65536];ssize_t n;size_t total=0;bool ok=true;
	while((n=read(fd,buf,sizeof(buf)))>0){ok&=fwrite(buf,1,(size_t)n,f)==(size_t)n;total+=(size_t)n;}
	if(n<0){ok=false;}
	if(fclose(f)){ok=false;}
	struct vccam_record q={0};
	if(!ioctl(fd,VCCAM_IOC_RECORD,&q) && q.dropped){
		char what[700];snprintf(what,sizeof(what),"%s, %u bytes lost",base(path),q.dropped);
		say("The video is incomplete: %s",what);
	}
	else if(!total){unlink(path);say("Nothing was recorded","");}
	else if(!ok){say("The video is incomplete: %s",base(path));}
	else{say("Saved %s",base(path));}
	recording=false;busy=false;return NULL;
}
static void *stop_record(void *arg){(void)arg;struct vccam_record r={0};ioctl(fd,VCCAM_IOC_RECORD,&r);return NULL;}

static void shutter(void){
	if(video && recording){
		haptics_play(HAPTIC_OFF);say("Stopping","");
		if(stop_joinable){pthread_join(stop_thread,NULL);stop_joinable=false;}
		stop_joinable=!pthread_create(&stop_thread,NULL,stop_record,NULL);
		return;
	}
	if(state!=S_ON || busy){haptics_play(HAPTIC_REJECT);return;}
	haptics_play(HAPTIC_CLICK);
	if(shot_joinable){pthread_join(shot_thread,NULL);shot_joinable=false;}
	busy=true;
	if(video){
		recording=true;record_at=app_ms();say("Recording","");
		if(pthread_create(&shot_thread,NULL,record,NULL)){recording=false;busy=false;say("No thread for the video","");return;}
		shot_joinable=true;return;
	}
	if(pthread_create(&shot_thread,NULL,shoot,NULL)){busy=false;say("No thread for the photo","");return;}
	shot_joinable=true;
}

static void act(int b){
	if(b==B_MORE){more=!more;haptics_play(HAPTIC_CLICK);app_redraw();}
	else if(b==B_SWITCH){haptics_play(HAPTIC_CLICK);switch_camera();}
	else if(b==B_SHUTTER){shutter();}
	else if(b==B_TORCH){set_torch(!torch);haptics_play(torch ? HAPTIC_ON : HAPTIC_OFF);}
	else if(b==B_VIDEO){
		if(busy || state==S_STARTING){haptics_play(HAPTIC_REJECT);}else{haptics_play(HAPTIC_CLICK);switch_video();}
	}
	else if(state!=S_ON || busy || (video && (b==B_NIGHT || b==B_FLASH))){haptics_play(HAPTIC_REJECT);}
	else if(b==B_NIGHT){
		if(set_prop(VCCAM_PROP_NIGHT,!night)){night=!night;say(night ? "Night: four shots, merged" : "Night off","");}
		haptics_play(night ? HAPTIC_ON : HAPTIC_OFF);
	}else if(b==B_FLASH){
		if(set_prop(VCCAM_PROP_FLASH,flash ? 0 : 2)){flash=!flash;}
		haptics_play(flash ? HAPTIC_ON : HAPTIC_OFF);
	}
}

bool app_step(float dt){
	bool moving=modal_step(dt);
	for(int i=0;i<B_COUNT;i++){moving|=spring_step(&press[i],dt,600);}
	if(state==S_STARTING || (busy && !recording)){spin+=dt*4;moving=true;}
	if(recording){
		static uint32_t shown_s=~0u;uint32_t sec=(app_ms()-record_at)/1000;
		if(sec!=shown_s){shown_s=sec;char t[16];snprintf(t,sizeof(t),"%u:%02u",sec/60,sec%60);say("Recording %s",t);}
	}
	if(status[0] && !busy && app_ms()-status_at>4000){status[0]=0;moving=true;}
	else if(status[0]){moving=true;}
	update_view();send_zoom();
	return moving || (state==S_ON && fabsf(zoom-zoom_sent)>=.01f);
}

void app_draw(void){
	float x,y,w,h;frame_rect(&x,&y,&w,&h);
	fill(0,0,app_w,app_h,0,0,0,1);
	fill(x,y,w,h,8,0x111111,0x050505,1);
	if(state==S_STARTING){
		for(int i=0;i<8;i++){float a=spin+i*.785f;fill(x+w/2+cosf(a)*22-3,y+h/2+sinf(a)*22-3,6,6,3,C_WHITE,C_WHITE,.15f+.1f*i);}
		text(F_TEXT,x+w/2,y+h/2+52,video ? "Starting the video camera" : camera==VCCAM_REAR ? "Starting the camera" : "Starting the front camera",16,C_WHITE,.7f,1);
	}else if(state==S_FAILED){
		text(F_TEXT,x+w/2,y+h/2-6,"No camera",19,C_WHITE,1,1);
		text(F_TEXT,x+w/2,y+h/2+20,failure,14,C_WHITE,.65f,1);
	}
	if(status[0]){
		bool wide=app_w>=app_h;float ty=wide ? app_h-14 : y+h+20;
		text(F_TEXT,wide ? (app_w-STRIP)/2 : app_w/2,ty,status,14,C_WHITE,.85f,1);
	}
	if(more && crowded()){
		float px,py,pw,ph;extra_panel(&px,&py,&pw,&ph);
		fill(x,y,w,h,8,0,0,.75f);
		fill(px,py,pw,ph,16,0x262626,0x1c1c1c,1);
		for(int k=0;k<NEXTRA;k++){
			float cx,cy,r;button(extra[k],&cx,&cy,&r);
			text(F_TEXT,cx+r+16,cy+6,names[extra[k]],17,C_WHITE,1,0);
		}
	}
	for(int i=0;i<B_COUNT;i++){
		float cx,cy,r;if(!button(i,&cx,&cy,&r)){continue;}float p=press[i].x;
		if(i==B_SHUTTER){
			fill(cx-r,cy-r,2*r,2*r,r,C_WHITE,0xd8d8d8,1);
			if(video){
				fill(cx-r+5+p*2,cy-r+5+p*2,2*r-10-p*4,2*r-10-p*4,r-5-p*2,0xe53935,0xc62828,busy && !recording ? .45f : 1);
				icon(cx,cy,recording ? 0xe047 : 0xe061,26,C_WHITE,1);
				continue;
			}
			fill(cx-r+5+p*2,cy-r+5+p*2,2*r-10-p*4,2*r-10-p*4,r-5-p*2,C_ACCENT,C_ACCENT2,busy ? .45f : 1);
			if(busy){for(int k=0;k<8;k++){float a=spin+k*.785f;fill(cx+cosf(a)*14-2,cy+sinf(a)*14-2,4,4,2,C_WHITE,C_WHITE,.2f+.1f*k);}}
			else{icon(cx,cy,night ? 0xef44 : glyphs[i],26,C_WHITE,1);}
			continue;
		}
		bool lit=(i==B_TORCH && torch) || (i==B_NIGHT && night) || (i==B_FLASH && flash) || (i==B_VIDEO && video) || (i==B_MORE && more);
		bool usable=i==B_TORCH || (state==S_ON && !busy && !(video && (i==B_NIGHT || i==B_FLASH))) || (i==B_VIDEO && state==S_FAILED);
		fill(cx-r,cy-r,2*r,2*r,r,lit ? C_ACCENT : C_TILE,lit ? C_ACCENT2 : C_TILE2,1-.3f*p);
		icon(cx,cy,i==B_FLASH && !flash ? 0xe3e6 : glyphs[i],22,C_WHITE,usable ? 1 : .42f);
	}
	char z[16];snprintf(z,sizeof(z),"%.1f\xc3\x97",zoom);
	float cx,cy,r;button(B_SHUTTER,&cx,&cy,&r);
	if(app_w>=app_h){text(F_TEXT,cx,cy+r+(crowded() ? 13 : 16),z,crowded() ? 12 : 14,C_WHITE,.75f,1);}else if(crowded()){text(F_TEXT,cx,cy-r-8,z,12,C_WHITE,.75f,1);}else{text(F_TEXT,cx+r+28,cy+5,z,14,C_WHITE,.75f,1);}
	modal_draw();
}

static int hit(double x,double y){
	for(int i=0;i<B_COUNT;i++){float cx,cy,r;if(button(i,&cx,&cy,&r) && hypot(x-cx,y-cy)<=r+8){return i;}}
	if(more && crowded()){
		float px,py,pw,ph;extra_panel(&px,&py,&pw,&ph);
		for(int k=0;k<NEXTRA;k++){if(x>=px && x<px+pw && y>=py+8+k*EXTRA_ROW && y<py+8+(k+1)*EXTRA_ROW){return extra[k];}}
	}
	return -1;
}

void app_touch(int s,double x,double y){
	if(modal_touch(s,x,y)){return;}
	if(s==T_DOWN){
		pressed=hit(x,y);
		if(pressed>=0){spring_to(&press[pressed],1);return;}
		if(more && crowded()){more=false;app_redraw();return;}
		float fx,fy,fw,fh;frame_rect(&fx,&fy,&fw,&fh);
		dragging=state==S_ON && x>=fx && x<fx+fw && y>=fy && y<fy+fh;drag_y=y;drag_zoom=zoom;return;
	}
	if(s==T_MOVE){
		if(dragging){set_zoom(drag_zoom*powf(2,(float)(drag_y-y)/120));}
		else if(pressed>=0 && hit(x,y)!=pressed){spring_to(&press[pressed],0);pressed=-1;}
		return;
	}
	if(pressed>=0){spring_to(&press[pressed],0);if(s==T_UP){act(pressed);}}
	pressed=-1;dragging=false;
}

void app_key(uint32_t key){
	if(modal_key(key)){return;}
	if(key==KEY_UP || key==KEY_VOLUMEUP){haptics_play(HAPTIC_TICK);set_zoom(zoom*1.25f);}
	else if(key==KEY_DOWN || key==KEY_VOLUMEDOWN){haptics_play(HAPTIC_TICK);set_zoom(zoom*.8f);}
	else if(key==KEY_OK || key==KEY_ENTER || key==KEY_CAMERA){act(B_SHUTTER);}
	else if(key==KEY_LEFT || key==KEY_RIGHT){act(B_SWITCH);}
}

int main(void){
	set_torch(false);
	static const int crashes[]={SIGSEGV,SIGBUS,SIGABRT,SIGFPE,SIGILL,SIGHUP,SIGQUIT};
	for(size_t i=0;i<sizeof(crashes)/sizeof(*crashes);i++){signal(crashes[i],torch_crash);}
	fd=open("/dev/vc-camera",O_RDWR|O_CLOEXEC);
	if(fd<0){snprintf(failure,sizeof(failure),"%s",errno==EBUSY ? "Another app has the camera." : "The camera driver (vc-camera) is not loaded.");state=S_FAILED;}
	else{begin();}
	int result=app_run("Camera","yamashell-camera");
	if(fd>=0 && shown.on){struct vccam_view off={0};ioctl(fd,VCCAM_IOC_VIEW,&off);}
	if(running_thread){pthread_join(thread,NULL);}
	if(recording && !stop_joinable){stop_joinable=!pthread_create(&stop_thread,NULL,stop_record,NULL);}
	if(stop_joinable){pthread_join(stop_thread,NULL);}
	if(shot_joinable){pthread_join(shot_thread,NULL);}
	if(torch){set_torch(false);}
	if(fd>=0){close(fd);}
	return result;
}
