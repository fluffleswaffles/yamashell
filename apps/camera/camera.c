// SPDX-License-Identifier: GPL-2.0-only
/* camera: the VideoCore draws the viewfinder itself, a display element over the app's rectangle */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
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
#include "ryui.h"

#define LAYER 20		/* above the shell's EGL windows (10), the shade too */
#define TOP_PX ((int)lroundf(30*config_scale())) /* the shell puts app windows under its status bar */
#define ZOOM_MAX 8.f
#define TORCH "/sys/class/leds/e6:white:torch/brightness"
#define QUALITY 97
#define NIGHT_SHOTS 4
#define AWAY_MS 5000
enum{S_OFF,S_STARTING,S_ON,S_FAILED};
enum{B_SWITCH,B_NIGHT,B_SHUTTER,B_FLASH,B_TORCH,B_VIDEO};
#define ARG(i) ((void *)(intptr_t)(i))
#define INT(p) ((int)(intptr_t)(p))

static int fd=-1,camera=VCCAM_REAR;
static _Atomic int state=S_OFF;
static char failure[128];
static pthread_t thread;
static bool running_thread,torch,night,flash;
static pthread_t shot_thread,stop_thread;
static bool shot_joinable,stop_joinable,video;
static _Atomic bool recording;
static bool finishing;static uint32_t away_at;
static uint32_t record_at;
static _Atomic bool busy;
static char status[160];
static uint32_t status_at,view_at;
static struct vccam_view shown;
static float zoom=1,zoom_sent=1,drag_zoom,spin,fx,fy,fw,fh;
static double drag_y;
static uint32_t zoom_next;static unsigned zoom_failed;
static void say(const char *format,const char *what);

static void *start(void *arg){
	(void)arg;struct vccam_start s={.camera=(uint32_t)camera|(video ? VCCAM_VIDEO : 0)};
	if(!ioctl(fd,VCCAM_IOC_START,&s)){state=S_ON;return NULL;}
	snprintf(failure,sizeof(failure),"%s",errno==EBUSY ? _("The camera is busy. If it stays so, restart the phone.") :
		errno==ETIMEDOUT ? _("The camera did not answer.") : strerror(errno));
	state=S_FAILED;return NULL;
}

static void begin(void){
	if(running_thread){pthread_join(thread,NULL);running_thread=false;}
	zoom=zoom_sent=1;night=flash=false;state=S_STARTING;
	if(pthread_create(&thread,NULL,start,NULL)){snprintf(failure,sizeof(failure),_("No thread for the camera."));state=S_FAILED;return;}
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

static void update_view(void){
	struct vccam_view v={0};
	if(state==S_ON && app_focused() && app_activated() && !modal_shown() && !ryui_tools_open() && fw>0){
		v=(struct vccam_view){(int)lroundf(fx*app_scale),TOP_PX+(int)lroundf(fy*app_scale),(uint32_t)lroundf(fw*app_scale),(uint32_t)lroundf(fh*app_scale),LAYER,1};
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
	if(++zoom_failed>=3){zoom_failed=0;zoom=zoom_sent;say(_("The camera refused the zoom"),"");app_redraw();}
}

static bool halt(void){
	if(state!=S_ON){return true;}
	struct vccam_view off={0};
	if(ioctl(fd,VCCAM_IOC_VIEW,&off) || ioctl(fd,VCCAM_IOC_STOP)){
		snprintf(failure,sizeof(failure),_("The camera did not stop (%s). Restart the phone if it stays so."),strerror(errno));
		state=S_FAILED;return false;
	}
	shown=off;state=S_OFF;return true;
}

static void switch_camera(void){
	if(state==S_STARTING || busy || !halt()){return;}
	camera=camera==VCCAM_REAR ? VCCAM_FRONT : VCCAM_REAR;video=false;begin();
}

static void switch_video(void){
	if(state==S_STARTING || busy || !halt()){return;}
	video=!video;camera=VCCAM_REAR;begin();
}

__attribute__((noinline)) static void say(const char *fmt,const char *arg){snprintf(status,sizeof(status),fmt,arg);status_at=app_ms();}
static void say_lost(const char *fmt,const char *name,unsigned lost){snprintf(status,sizeof(status),fmt,name,lost);status_at=app_ms();}

static bool set_prop(uint32_t key,uint32_t value){struct vccam_prop p={key,value};return !ioctl(fd,VCCAM_IOC_PROP,&p);}

static const char *base(const char *path){const char *b=strrchr(path,'/');return b ? b+1 : path;}

static void shot_failed(int e){
	if(e==EBADMSG){say(_("No JPEG in what the camera sent"),"");}
	else{say(_("The photo failed: %s"),strerror(e));}
}

/* in its own thread: the ioctl waits until the VC has sent the whole JPEG */
static void *shoot(void *arg){
	(void)arg;char path[600];
	set_prop(VCCAM_PROP_QUALITY,QUALITY);
	if(!photo_path(path,sizeof(path),night ? "_night" : "")){say(_("No place to save photos (%s)"),strerror(errno));busy=false;return NULL;}
	if(!night){
		say(_("Taking a photo"),"");int e=photo_take(fd,path);
		if(e){shot_failed(e);}else{say(_("Saved %s"),base(path));}
		busy=false;return NULL;
	}
	char frames[NIGHT_SHOTS][620];const char *in[NIGHT_SHOTS];int n=0;
	for(int k=0;k<NIGHT_SHOTS;k++){
		char what[48];snprintf(what,sizeof(what),"%d of %d",k+1,NIGHT_SHOTS);say(_("Night shot %s, hold still"),what);
		snprintf(frames[k],sizeof(frames[k]),"%s.%d",path,k);
		int e=photo_take(fd,frames[k]);
		if(e){shot_failed(e);break;}
		in[n++]=frames[k];
	}
	if(n>1){
		say(_("Merging the night shots"),"");struct merge_report r;
		if(merge_burst(in,n,path,95,&r)){char what[48];snprintf(what,sizeof(what),"%d",r.used);say(_("Saved, %s shots merged"),what);}
		else{rename(frames[0],path);say(_("Merging failed; saved the first shot"),"");}
	}else if(n==1){rename(frames[0],path);say(_("Saved %s"),base(path));}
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
	if(!video_path(path,sizeof(path))){say(_("No place to save videos (%s)"),strerror(errno));recording=false;busy=false;return NULL;}
	FILE *f=fopen(path,"wb");if(!f){say(_("No place to save videos (%s)"),strerror(errno));recording=false;busy=false;return NULL;}
	struct vccam_record r={.on=1};
	if(ioctl(fd,VCCAM_IOC_RECORD,&r)){say(_("Recording failed: %s"),strerror(errno));fclose(f);unlink(path);recording=false;busy=false;return NULL;}
	static char buf[65536];ssize_t n;size_t total=0;bool ok=true;
	while((n=read(fd,buf,sizeof(buf)))>0){ok&=fwrite(buf,1,(size_t)n,f)==(size_t)n;total+=(size_t)n;}
	if(n<0){ok=false;}
	if(fclose(f)){ok=false;}
	struct vccam_record q={0};
	if(!ioctl(fd,VCCAM_IOC_RECORD,&q) && q.dropped){
		say_lost(P_("The video is incomplete: %1$s, %2$u byte lost","The video is incomplete: %1$s, %2$u bytes lost",q.dropped),base(path),q.dropped);
	}
	else if(!total){unlink(path);say(_("Nothing was recorded"),"");}
	else if(!ok){say(_("The video is incomplete: %s"),base(path));}
	else{say(_("Saved %s"),base(path));}
	recording=false;busy=false;return NULL;
}
static void *stop_record(void *arg){(void)arg;struct vccam_record r={0};ioctl(fd,VCCAM_IOC_RECORD,&r);return NULL;}

static void finish_record(void){
	say(_("Stopping"),"");
	if(stop_joinable){pthread_join(stop_thread,NULL);stop_joinable=false;}
	finishing=stop_joinable=!pthread_create(&stop_thread,NULL,stop_record,NULL);
}

static void presence(void){
	if(fd<0){return;}
	if(app_focused() && app_activated()){
		away_at=0;
		if(state==S_OFF){begin();}
		return;
	}
	if(!away_at){away_at=app_ms()|1;}
	if(recording && !finishing && !app_focused()){finish_record();}
	if(state==S_ON && !busy && (!app_focused() || (int32_t)(app_ms()-away_at)>AWAY_MS)){halt();}
}

static void shutter(void){
	if(video && recording){haptics_play(HAPTIC_OFF);finish_record();return;}
	if(state!=S_ON || busy){haptics_play(HAPTIC_REJECT);return;}
	haptics_play(HAPTIC_CLICK);
	if(shot_joinable){pthread_join(shot_thread,NULL);shot_joinable=false;}
	busy=true;
	if(video){
		recording=true;finishing=false;record_at=app_ms();say(_("Recording"),"");
		if(pthread_create(&shot_thread,NULL,record,NULL)){recording=false;busy=false;say(_("No thread for the video"),"");return;}
		shot_joinable=true;return;
	}
	if(pthread_create(&shot_thread,NULL,shoot,NULL)){busy=false;say(_("No thread for the photo"),"");return;}
	shot_joinable=true;
}

static void act(int b){
	if(b==B_SWITCH){haptics_play(HAPTIC_CLICK);switch_camera();}
	else if(b==B_SHUTTER){shutter();}
	else if(b==B_TORCH){set_torch(!torch);haptics_play(torch ? HAPTIC_ON : HAPTIC_OFF);}
	else if(b==B_VIDEO){
		if(busy || state==S_STARTING){haptics_play(HAPTIC_REJECT);}else{haptics_play(HAPTIC_CLICK);switch_video();}
	}
	else if(state!=S_ON || busy || (video && (b==B_NIGHT || b==B_FLASH))){haptics_play(HAPTIC_REJECT);}
	else if(b==B_NIGHT){
		if(set_prop(VCCAM_PROP_NIGHT,!night)){night=!night;say(night ? _("Night: four shots, merged") : _("Night off"),"");}
		haptics_play(night ? HAPTIC_ON : HAPTIC_OFF);
	}else if(b==B_FLASH){
		if(set_prop(VCCAM_PROP_FLASH,flash ? 0 : 2)){flash=!flash;}
		haptics_play(flash ? HAPTIC_ON : HAPTIC_OFF);
	}
}

static void tool_tap(ryui_node *n,void *data){(void)n;act(INT(data));}

/* the viewfinder's backdrop, 4:3 in the canvas: the preview is a VC layer under it */
static void viewfinder(float x,float y,float w,float h){
	float shape=video ? 16/9.f : 4/3.f;
	fw=fminf(w,h*shape);fh=fw/shape;fx=x+(w-fw)/2;fy=y+(h-fh)/2;
	ry_fill(fx,fy,fw,fh,8,0x111111,0x050505,1);
	if(state==S_STARTING || state==S_OFF){
		ry_spinner(fx+fw/2,fy+fh/2,22,spin,1);
		ry_label_fit(RY_T_BODY,fx+fw/2,fy+fh/2+52,fw-24,video ? _("Starting the video camera") : camera==VCCAM_REAR ? _("Starting the camera") : _("Starting the front camera"),1,1);
	}else if(state==S_FAILED){
		ry_label_fit(RY_T_ROW,fx+fw/2,fy+fh/2-6,fw-24,_("No camera"),1,1);
		ry_paragraph_centred(RY_T_CAPTION,fx+24,fy+fh/2+20,fw-48,failure,1);
	}
	if(status[0]){ry_label_tint(RY_T_CAPTION,x+w/2,fminf(fy+fh+20,y+h-14),fw-24,status,1,C_WHITE,.85f);}
	char z[16];snprintf(z,sizeof(z),"%.1f\xc3\x97",zoom);
	ry_label_tint(RY_T_CAPTION,fx+fw-12,fy+fh-12,0,z,2,C_WHITE,.75f);
}

/* a finger on the picture zooms */
static bool zoom_touch(int s,double x,double y){
	if(s==T_DOWN){
		if(state!=S_ON || x<fx || x>=fx+fw || y<fy || y>=fy+fh){return false;}
		drag_y=y;drag_zoom=zoom;return true;
	}
	if(s==T_MOVE){set_zoom(drag_zoom*powf(2,(float)(drag_y-y)/120));}
	return true;
}

static void shutter_draw(float cx,float cy,float r,float p,float a){
	ry_shutter(cx,cy,r,video,video && recording,p,busy,spin,video ? (recording ? RYUI_I_STOP : RYUI_I_RECORD) : night ? RYUI_I_NIGHT : RYUI_I_CAMERA,a);
}

static void build(ryui_node *p,void *data){
	(void)data;
	bool ready=state==S_ON && !busy,still=ready && !video;
	ryui_canvas_touch(ryui_canvas(p,-1,viewfinder),zoom_touch);
	ryui_node *t=ryui_tools(p),*b;
	/* TRANSLATORS: camera tool labels, about 10 characters fit */
	b=ryui_tool(t,RYUI_I_SWITCH_CAMERA,_("Switch camera"),false);ryui_on(b,tool_tap,ARG(B_SWITCH));if(!ready){ryui_dim(b);}
	/* TRANSLATORS: camera tool labels, about 10 characters fit */
	b=ryui_tool(t,RYUI_I_NIGHT,_("Night"),night);ryui_spare(b);ryui_on(b,tool_tap,ARG(B_NIGHT));if(!still){ryui_dim(b);}
	b=ryui_tool(t,RYUI_I_CAMERA,NULL,false);ryui_tool_draw(b,shutter_draw);ryui_on(b,tool_tap,ARG(B_SHUTTER));
	/* TRANSLATORS: camera tool labels, about 10 characters fit */
	b=ryui_tool(t,flash ? RYUI_I_FLASH : RYUI_I_FLASH_OFF,_("Flash"),flash);ryui_spare(b);ryui_on(b,tool_tap,ARG(B_FLASH));if(!still){ryui_dim(b);}
	/* TRANSLATORS: camera tool labels, about 10 characters fit */
	b=ryui_tool(t,RYUI_I_TORCH,_("Torch"),torch);ryui_spare(b);ryui_on(b,tool_tap,ARG(B_TORCH));
	/* TRANSLATORS: camera tool labels, about 10 characters fit */
	b=ryui_tool(t,RYUI_I_VIDEO,_("Video"),video);ryui_on(b,tool_tap,ARG(B_VIDEO));if(!ready && state!=S_FAILED){ryui_dim(b);}
}

/* what the tools show: a change rebuilds them */
static unsigned seen;

bool app_step(float dt){
	bool moving=false;
	presence();
	if(state==S_STARTING || (busy && !recording)){spin+=dt*4;moving=true;}
	if(recording){
		static uint32_t shown_s=~0u;uint32_t sec=(app_ms()-record_at)/1000;
		if(sec!=shown_s){shown_s=sec;char t[16];snprintf(t,sizeof(t),"%u:%02u",sec/60,sec%60);say(_("Recording %s"),t);}
	}
	static uint32_t said;
	if(status[0] && !busy && app_ms()-status_at>4000){status[0]=0;moving=true;}
	else if(status[0] && status_at!=said){said=status_at;moving=true;}
	if(recording){app_wake(finishing ? 100 : 1000-(app_ms()-record_at)%1000);}
	unsigned now=state|busy<<2|recording<<3|torch<<4|night<<5|flash<<6|video<<7;
	if(now!=seen){seen=now;ryui_refresh();}
	update_view();send_zoom();
	return ryui_step(dt) || moving || (state==S_ON && fabsf(zoom-zoom_sent)>=.01f);
}

void app_key(uint32_t key){
	if(key==KEY_UP || key==KEY_VOLUMEUP){haptics_play(HAPTIC_TICK);set_zoom(zoom*1.25f);}
	else if(key==KEY_DOWN || key==KEY_VOLUMEDOWN){haptics_play(HAPTIC_TICK);set_zoom(zoom*.8f);}
	else if(key==KEY_OK || key==KEY_ENTER || key==KEY_CAMERA){act(B_SHUTTER);}
	else if(key==KEY_LEFT || key==KEY_RIGHT){act(B_SWITCH);}
	else{ryui_key(key);}
}

int main(void){
	set_torch(false);
	static const int crashes[]={SIGSEGV,SIGBUS,SIGABRT,SIGFPE,SIGILL,SIGHUP,SIGQUIT};
	for(size_t i=0;i<sizeof(crashes)/sizeof(*crashes);i++){signal(crashes[i],torch_crash);}
	fd=open("/dev/vc-camera",O_RDWR|O_CLOEXEC);
	if(fd<0){snprintf(failure,sizeof(failure),"%s",errno==EBUSY ? _("Another app has the camera.") : _("The camera driver (vc-camera) is not loaded."));state=S_FAILED;}
	ryui_node *p=ryui_page(NULL,false);
	ryui_page_bare(p);ryui_page_build(p,build,NULL);ryui_push(p);
	int result=app_run(_("Camera"),"yamashell-camera");
	if(fd>=0 && shown.on){struct vccam_view off={0};ioctl(fd,VCCAM_IOC_VIEW,&off);}
	if(running_thread){pthread_join(thread,NULL);}
	if(recording && !finishing){finish_record();}
	if(stop_joinable){pthread_join(stop_thread,NULL);}
	if(shot_joinable){pthread_join(shot_thread,NULL);}
	if(torch){set_torch(false);}
	if(fd>=0){close(fd);}
	return result;
}
