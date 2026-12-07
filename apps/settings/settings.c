// SPDX-License-Identifier: GPL-2.0-only
/* yamashell-settings: a list of sections, each opens a page that slides in from the right.
 * display and sounds carry the brightness / volume sliders (level.c, the same as the shade's),
 * style has the wallpapers and color accent tabs, language has the keyboard and system language tabs,
 * wallpapers picks the home screen picture (the shell reloads it when config.c's file changes),
 * apps lists the menu's apps with a page for each, about phone shows sysinfo.c's view of the hardware,
 * the other sections are placeholders for later */
#define _GNU_SOURCE
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <signal.h>
#include <unistd.h>
#include <libgen.h>
#include <math.h>
#include <linux/input.h>
#include "app.h"
#include "level.h"
#include "config.h"
#include "haptics.h"
#include "image.h"
#include "apps.h"
#include "sysinfo.h"
#include "field.h"
#include "devmenu.h"

#define TOP 76 /* the large title above the list, the header on a page */
#define ROW 70
#define SLIDER_H 80
/* Material Icons code points */
#define I_BACK 0xe5c4
#define I_CHECK 0xe5ca
#define GAP 12
#define APP_ICON 44
#define BIG_ICON 72
#define DEVICE 150
#define INFOS 24

enum{K_NONE,K_STYLE,K_APPS,K_ABOUT,K_LANGUAGE,K_DISPLAY,K_LOCK,K_SOUND};
struct section{const char *title,*sub;uint32_t icon;int level,kind;struct{const char *title;uint32_t icon;}rows[4];};
static const struct section sections[]={
	{"Connections","Wi-Fi, Bluetooth, SIM",0xe63e,-1,K_NONE,{{"Wi-Fi",0xe63e},{"Bluetooth",0xe1a7},{"SIM",0xe32b}}},
	{"Sounds and vibration","Volumes, vibration",0xe050,LEVEL_VOLUME,K_SOUND,{{0}}},
	{"Notifications","App notifications",0xe7f4,-1,K_NONE,{{0}}},
	{"Display","Brightness, screen timeout, size",0xe1ac,LEVEL_BRIGHTNESS,K_DISPLAY,{{0}}},
	{"Style","Wallpapers, color accent",0xe40a,-1,K_STYLE,{{0}}},
	{"Language","Keyboard, system language",0xe894,-1,K_LANGUAGE,{{0}}},
	{"Lock screen","Screen lock, always-on display",0xe897,-1,K_LOCK,{{0}}},
	{"Security","Passwords, encryption",0xe32a,-1,K_NONE,{{0}}},
	{"Apps","Installed apps",0xe5c3,-1,K_APPS,{{0}}},
	{"About phone","Model, Linux version",0xe88e,-1,K_ABOUT,{{0}}},
};
#define NSECTIONS (int)(sizeof(sections)/sizeof(*sections))
static const struct{const char *title,*sub;uint32_t icon;}style_rows[]={
	{"Wallpapers","Home screen picture",0xe1bc},{"Color accent","Shell and app colors",0xe40a},
};
static const struct{const char *title,*sub;uint32_t icon;}language_rows[]={
	{"Keyboard","Layouts and one-touch keys",0xe312},{"Language","System language",0xe894},
};
enum{CAT_NONE,CAT_STYLE_WALLPAPERS,CAT_STYLE_ACCENT,CAT_LANG_KEYBOARD,CAT_LANG_LANGUAGE};

static const struct{const char *conf,*title,*sub;bool two;}kbds[]={
	{"ru","Russian","Cyrillic and Latin",true},{"en","English","International",false},{"fi","Finnish / Swedish","Latin with Ö Ä Å",false},
};
static const struct{const char *conf,*title;}switches[]={{"sym","Sym"},{"shift_sym","Shift + Sym"}};
static const struct{const char *conf,*title,*sub;}langs[]={
	{"en","English","English (United States)"},
};
#define NKBDS (int)(sizeof(kbds)/sizeof(*kbds))
#define NSWITCHES (int)(sizeof(switches)/sizeof(*switches))
#define NLANGS (int)(sizeof(langs)/sizeof(*langs))
static int kbd_pick,switch_pick,lang_pick,accent_pick,category=CAT_NONE,is_e6=-1;
static bool sticky=true,aod,vibra,touch_vibra,sim_page,dev_page,apn_editing;
static char apn[101];
static struct field apn_field;

/* what a touch or OK hits on the screen in front, rebuilt with every frame */
enum{H_OPEN,H_BACK,H_SLIDER,H_WALL,H_APP,H_LAUNCH,H_CHOICE,H_KEY,H_PICK,H_ACCENT,H_LANG,H_CAT};
enum{P_CONTACTS,P_MESSAGES,P_DIM,P_SLEEP,P_SIZE};
static const struct{const char *title,*conf,*none;int def,times[7];}pickers[]={
	{"Contacts key","key_contacts","Nothing",0,{0}},{"Messages key","key_messages","App menu",0,{0}},
	{"Dim the screen after","dim_seconds",NULL,30,{15,30,60,120,0,-1}},
	{"Turn the screen off after","sleep_seconds",NULL,60,{30,60,120,300,600,0,-1}},
	{"Display size","scale",NULL,100,{85,100,115,130,-1}},
};
static bool reopen;
static int picking=-1;
struct hit{int act,arg;float x,y,w,h;};
enum{G_NONE,G_TAP,G_SCROLL,G_SLIDER,G_PRESS};

static struct hit *hits;
static int nhits,cap_hits,page=-1,focus=-1,pressed=-1,gesture;
static bool keys;

/* sub: an app's page over the apps list, the same way a page goes over the list */
static struct spring slide,sub,press,knob,pick,shown[LEVEL_COUNT];
static int knob_level=-1;
static struct scroll list,pagel,subl;
/* level.c reads files, once per page and change, not per frame */
static int levels[LEVEL_COUNT];

struct wall{char path[600];unsigned char *thumb;bool tried,want;float fade;};
static struct wall *walls;
static int nwalls,cap_walls,thumb_w,thumb_h,picked=-1;
static struct app *apps;
static int napps,detail=-1;
static unsigned char *detail_icon;
static char detail_size[64],detail_pkg[128];
static struct info infos[INFOS];
static int ninfos;
static unsigned char *device;
static char model[128],release[128];
static double down_x,down_y,last_y,vel;
static float scroll_from;
static uint32_t move_time;

static void hit(int act,int arg,float x,float y,float w,float h){
	if(nhits==cap_hits){
		struct hit *n=realloc(hits,sizeof(*hits)*(size_t)(cap_hits ? cap_hits*2 : 64));
		if(!n){return;}
		hits=n;cap_hits=cap_hits ? cap_hits*2 : 64;
	}
	if(keys && nhits==focus && act!=H_BACK){fill(x+4,y+2,w-8,h-4,10,C_SELECT,C_SELECT2,.35f);}
	hits[nhits++]=(struct hit){act,arg,x,y,w,h};
}

static void tile(float x,float y,float size,uint32_t cp,float a){
	fill(x,y,size,size,size*.27f,C_TILE,C_TILE2,a);
	icon(x+size/2,y+size/2,cp,(int)(size*.58f),C_WHITE,a);
}

static void row(float x,float y,uint32_t cp,const char *title,const char *sub,float a){
	tile(x+16,y+13,44,cp,a);
	text(F_TEXT,x+76,y+31,title,19,C_WHITE,a,0);
	text(F_TEXT,x+76,y+54,sub,15,C_WHITE,.65f*a,0);
}

static void separator(float x,float y,float right){fill(x,y,right-x-16,1,0,C_WHITE,C_WHITE,.12f);}

static void draw_list(float ox,bool front){
	float y=TOP-list.x;
	list.max=fmaxf(0,TOP+NSECTIONS*ROW+12-app_h);
	text(F_LIGHT,ox+20,y-20,"Settings",34,C_WHITE,1,0);
	for(int i=0;i<NSECTIONS;i++){
		const struct section *s=&sections[i];
		if(front && i==pressed){fill(ox+6,y+2,app_w-12,ROW-4,10,C_SELECT,C_SELECT2,.35f*press.x);}
		if(front){hit(H_OPEN,i,ox,y,app_w,ROW);}
		row(ox,y,s->icon,s->title,s->sub,1);
		if(i<NSECTIONS-1){separator(ox+76,y+ROW-1,ox+app_w);}
		y+=ROW;
	}
}

static void slider(float ox,float y,int k,uint32_t cp,bool front){
	int v=levels[k];float a=v<0 ? .42f : 1,tx=ox+76,tw=app_w-100,cy=y+56;
	char buf[16];

	if(front && v>=0){hit(H_SLIDER,k,tx-12,y,tw+24,SLIDER_H);}
	tile(ox+16,y+12,44,cp,a);
	static const char *const titles[LEVEL_COUNT]={"Brightness","Media","Vibration strength","Ringtone","Notifications","Alarms"};
	text(F_TEXT,tx,y+31,titles[k],19,C_WHITE,a,0);
	if(v>=0){snprintf(buf,sizeof(buf),"%d%%",v);}
	text(F_TEXT,ox+app_w-24,y+31,v>=0 ? buf : "Not available",15,C_WHITE,.65f*a,2);
	fill(tx,cy-3,tw,6,3,C_TRACK,C_TRACK,a);
	if(v<0){return;}
	float f=tw*clampf(shown[k].x,0,100)/100,r=10+3*(k==knob_level ? knob.x : 0);
	fill(tx,cy-3,f,6,3,C_ACCENT,C_ACCENT2,1);
	fill(tx+f-r,cy-r,2*r,2*r,r,C_WHITE,C_WHITE,1);
}

static int wall_cols(void){return app_w>app_h ? 4 : 3;}

static int cmp(const void *a,const void *b){return strcmp(a,b);}

static bool add_wall(const char *dir,const char *name){
	if(nwalls==cap_walls){
		struct wall *n=realloc(walls,sizeof(*walls)*(size_t)(cap_walls ? cap_walls*2 : 32));
		if(!n){return false;}
		walls=n;cap_walls=cap_walls ? cap_walls*2 : 32;
	}
	struct wall *w=&walls[nwalls++];
	*w=(struct wall){0};
	snprintf(w->path,sizeof(w->path),dir ? "%s/%s" : "%s",dir ? dir : name,name);
	return true;
}

static void load_walls(void){
	char dir[300],cur[600]="";DIR *d;struct dirent *e;
	for(int i=0;i<nwalls;i++){app_forget(walls[i].thumb);free(walls[i].thumb);}
	nwalls=0;picked=-1;
	if(!add_wall(NULL,wallpaper_default())){return;}
	snprintf(cur,sizeof(cur),"%s",wallpaper_default());
	snprintf(dir,sizeof(dir),"%s/wallpapers",dirname(cur));
	cur[0]=0;
	if((d=opendir(dir))){
		while((e=readdir(d))){
			const char *x=strrchr(e->d_name,'.');
			if(e->d_name[0]!='.' && x && (!strcasecmp(x,".jpg") || !strcasecmp(x,".jpeg") || !strcasecmp(x,".png")) && !add_wall(dir,e->d_name)){break;}
		}
		closedir(d);
		qsort(walls+1,(size_t)nwalls-1,sizeof(*walls),cmp);
	}
	thumb_w=(app_w-32-(wall_cols()-1)*GAP)/wall_cols();thumb_h=thumb_w*app_h/app_w;
	if(!config_get("wallpaper",cur,sizeof(cur))){snprintf(cur,sizeof(cur),"%s",walls[0].path);}
	for(int i=0;i<nwalls;i++){if(!strcmp(walls[i].path,cur)){picked=i;}}

	if(picked<0){picked=0;}
	pick=(struct spring){1,0,1};
}

static float draw_walls(float ox,float y,bool front){
	for(int i=0;i<nwalls;i++){
		float x=ox+16+(i%wall_cols())*(thumb_w+GAP),ty=y+(i/wall_cols())*(thumb_h+GAP);
		if(front){hit(H_WALL,i,x-4,ty-4,thumb_w+8,thumb_h+8);}

		if(front && keys && nhits-1==focus){fill(x-7,ty-7,thumb_w+14,thumb_h+14,19,C_WHITE,C_WHITE,.85f);fill(x-5,ty-5,thumb_w+10,thumb_h+10,17,0x1c1c1c,0x1c1c1c,1);}

		if(i==picked){float r=4*pick.x;fill(x-r,ty-r,thumb_w+2*r,thumb_h+2*r,12+r,C_ACCENT,C_ACCENT2,clampf(pick.x,0,1));}
		struct wall *w=&walls[i];
		w->want=ty+thumb_h>0 && ty<app_h;

		if(!w->thumb || w->fade<1){fill(x,ty,thumb_w,thumb_h,12,C_TILE,C_TILE2,1);icon(x+thumb_w/2.f,ty+thumb_h/2.f,0xe3f4,32,C_WHITE,w->tried && !w->thumb ? .5f : .2f);}
		if(w->thumb){picture(x,ty,PX(thumb_w),PX(thumb_h),w->thumb,12,clampf(w->fade,0,1));}
		if(i==pressed){fill(x,ty,thumb_w,thumb_h,12,0,0,.35f*press.x);}
		if(i==picked){
			float r=13*clampf(pick.x,0,1.2f);
			fill(x+thumb_w-30-r+13,ty+thumb_h-30-r+13,2*r,2*r,r,C_ACCENT,C_ACCENT2,1);
			icon(x+thumb_w-17,ty+thumb_h-17,I_CHECK,(int)(18*clampf(pick.x,0,1.2f))+1,C_WHITE,clampf(pick.x,0,1));
		}
	}
	return y+(nwalls+wall_cols()-1)/wall_cols()*(thumb_h+GAP)+4;
}

static void choice(float ox,float y,float h,int arg,const char *title,const char *sub,bool on,float a,bool front){
	if(front && a>=1){
		if(arg==pressed){fill(ox+6,y+2,app_w-12,h-4,10,C_SELECT,C_SELECT2,.35f*press.x);}
		hit(H_CHOICE,arg,ox,y,app_w,h);
	}
	text(F_TEXT,ox+20,sub ? y+31 : y+h/2+7,title,19,C_WHITE,a,0);
	if(sub){text(F_TEXT,ox+20,y+54,sub,15,C_WHITE,.65f*a,0);}
	float cx=ox+app_w-34,cy=y+h/2;
	if(on){fill(cx-13,cy-13,26,26,13,C_ACCENT,C_ACCENT2,a);icon(cx,cy,I_CHECK,18,C_WHITE,a);}
	else{fill(cx-12,cy-12,24,24,12,C_WHITE,C_WHITE,.5f*a);fill(cx-10,cy-10,20,20,10,C_TILE2,C_TILE2,a);}
}

static int onekey_app(int k){
	char exec[512];
	if(!config_get(pickers[k].conf,exec,sizeof(exec)) || !exec[0]){return -1;}
	for(int i=0;i<napps;i++){if(!strcmp(apps[i].exec,exec)){return i;}}
	return -1;
}

static int picker_time(int k){
	char v[16];
	return config_get(pickers[k].conf,v,sizeof(v)) ? atoi(v) : pickers[k].def;
}

static void time_text(int sec,char *buf,size_t n){
	if(!sec){snprintf(buf,n,"Never");}
	else if(sec<60){snprintf(buf,n,"%d seconds",sec);}
	else{snprintf(buf,n,sec==60 ? "%d minute" : "%d minutes",sec/60);}
}

static void value_text(int k,int v,char *buf,size_t n){
	static const char *sizes[NSCALES]={"Small","Default","Large","Larger"};
	if(k!=P_SIZE){time_text(v,buf,n);return;}
	snprintf(buf,n,"%d %%",v);
	for(int i=0;i<NSCALES;i++){if(scales[i]==v){snprintf(buf,n,"%s, %d %%",sizes[i],v);}}
}

static void picker_row(float ox,float y,int k,bool front){
	char buf[32];const char *v;
	if(k<P_DIM){int a=onekey_app(k);v=a>=0 ? apps[a].name : pickers[k].none;}
	else{value_text(k,picker_time(k),buf,sizeof(buf));v=buf;}
	if(front && 16+k==pressed){fill(ox+6,y+2,app_w-12,ROW-4,10,C_SELECT,C_SELECT2,.35f*press.x);}
	if(front){hit(H_KEY,k,ox,y,app_w,ROW);}
	text(F_TEXT,ox+20,y+31,pickers[k].title,19,C_WHITE,1,0);
	text(F_TEXT,ox+20,y+54,v,15,C_WHITE,.65f,0);
}

static float draw_keyboard(float ox,float y,bool front){
	text(F_TEXT,ox+20,y+6,"Keyboard version",15,C_WHITE,.65f,0);
	y+=18;
	for(int i=0;i<NKBDS;i++,y+=ROW){
		choice(ox,y,ROW,i,kbds[i].title,kbds[i].sub,i==kbd_pick,1,front);
		if(i<NKBDS-1){separator(ox+20,y+ROW-1,ox+app_w);}
	}
	float a=kbds[kbd_pick].two ? 1 : .42f;
	y+=20;
	text(F_TEXT,ox+20,y+6,"Switch language with",15,C_WHITE,.65f,0);
	y+=18;
	for(int i=0;i<NSWITCHES;i++,y+=ROW-16){
		choice(ox,y,ROW-16,8+i,switches[i].title,NULL,i==switch_pick,a,front);
		if(i<NSWITCHES-1){separator(ox+20,y+ROW-17,ox+app_w);}
	}
	if(a<1){text(F_TEXT,ox+20,y+22,"This keyboard has one language",15,C_WHITE,.65f,0);y+=30;}
	y+=20;
	text(F_TEXT,ox+20,y+6,"Shift and Fn",15,C_WHITE,.65f,0);
	y+=18;
	choice(ox,y,ROW,12,"Sticky Shift and Fn","Tap once for one key, twice to lock",sticky,1,front);
	y+=ROW+20;
	text(F_TEXT,ox+20,y+6,"One-touch keys",15,C_WHITE,.65f,0);
	y+=18;
	picker_row(ox,y,P_CONTACTS,front);separator(ox+20,y+ROW-1,ox+app_w);y+=ROW;
	picker_row(ox,y,P_MESSAGES,front);y+=ROW;
	text(F_TEXT,ox+20,y+22,"Holding a key keeps its own action",15,C_WHITE,.65f,0);
	return y+30;
}

static float draw_language(float ox,float y,bool front){
	text(F_TEXT,ox+20,y+6,"System language",15,C_WHITE,.65f,0);
	y+=18;
	for(int i=0;i<NLANGS;i++,y+=ROW){
		if(front && pressed==200+i){fill(ox+6,y+2,app_w-12,ROW-4,10,C_SELECT,C_SELECT2,.35f*press.x);}
		if(front){hit(H_LANG,200+i,ox,y,app_w,ROW);}
		text(F_TEXT,ox+20,y+31,langs[i].title,19,C_WHITE,1,0);
		text(F_TEXT,ox+20,y+54,langs[i].sub,15,C_WHITE,.65f,0);
		float cx=ox+app_w-34,cy=y+ROW/2.f;
		if(i==lang_pick){fill(cx-13,cy-13,26,26,13,C_ACCENT,C_ACCENT2,1);icon(cx,cy,I_CHECK,18,C_WHITE,1);}
		if(i<NLANGS-1){separator(ox+20,y+ROW-1,ox+app_w);}
	}
	text(F_TEXT,ox+20,y+22,"Only English is available for now",15,C_WHITE,.5f,0);
	return y+30;
}

#define C_AOD 13
#define C_SCREENLOCK 21
/* setting the screen lock in a modal: the current one first, then the new one twice */
#define C_KEYPAD 22
#define C_AUTO 23
enum{LK_CURRENT,LK_NEW,LK_CONFIRM};
static int lk_step,lk_kind;
static char lk_first[64];
static const char *const lk_buttons[]={"Cancel","Next"};

static bool lk_done(int b,const char *entry);

static void lk_ask(int step){
	bool pin=(step==LK_CURRENT ? config_lock_kind() : lk_kind)==LOCK_PIN;
	lk_step=step;
	if(step==LK_CURRENT){modal_entry(pin ? "Current PIN" : "Current password","Enter it to change the screen lock.",lk_buttons,2,pin,pin ? PIN_MAX : 63,lk_done);}
	else if(step==LK_NEW){modal_entry(pin ? "New PIN" : "New password",pin ? "4 or 5 digits." : "At least 4 characters.",lk_buttons,2,pin,pin ? PIN_MAX : 63,lk_done);}
	else{modal_entry(pin ? "Repeat the PIN" : "Repeat the password","Once more, to be sure.",lk_buttons,2,pin,pin ? PIN_MAX : 63,lk_done);}
}

static void lk_chosen(int b){
	if(b<0){return;}
	if(b==LOCK_NONE){config_lock_set(LOCK_NONE,NULL);haptics_play(HAPTIC_OFF);return;}
	lk_kind=b;lk_ask(LK_NEW);
}

static void lk_choose(void){
	static const char *const buttons[]={"None","PIN","Password"};
	modal("Screen lock","How the phone unlocks after the lock screen",buttons,3,lk_chosen);
}

static bool lk_done(int b,const char *entry){
	if(b!=1){memset(lk_first,0,sizeof(lk_first));return false;}
	bool pin=(lk_step==LK_CURRENT ? config_lock_kind() : lk_kind)==LOCK_PIN;
	size_t n=strlen(entry);
	if(lk_step==LK_CURRENT){
		if(!config_lock_check(entry)){modal_error(pin ? "Wrong PIN" : "Wrong password");return true;}
		lk_choose();
		return true;
	}
	if(lk_step==LK_NEW){
		if(pin && (n<PIN_MIN || n>PIN_MAX)){modal_error("Use 4 or 5 digits");return true;}
		if(!pin && n<4){modal_error("Use at least 4 characters");return true;}
		snprintf(lk_first,sizeof(lk_first),"%s",entry);lk_ask(LK_CONFIRM);
		return true;
	}
	if(strcmp(entry,lk_first)){memset(lk_first,0,sizeof(lk_first));lk_ask(LK_NEW);modal_error("They don't match, start again");return true;}
	memset(lk_first,0,sizeof(lk_first));
	if(!config_lock_set(lk_kind,entry)){modal_error("Could not save it");return true;}
	haptics_play(HAPTIC_CONFIRM);
	return false;
}

static void lk_start(void){
	if(config_lock_kind()!=LOCK_NONE){lk_ask(LK_CURRENT);}
	else{lk_choose();}
}

static bool setting_on(const char *key,bool def){char v[8];return config_get(key,v,sizeof(v)) ? atoi(v)!=0 : def;}

static const char *lk_value(void){int k=config_lock_kind();return k==LOCK_PIN ? "PIN" : k==LOCK_PASSWORD ? "Password" : "None, swipe to unlock";}

static void draw_lock(float ox,float y,bool front){
	separator(ox+16,y-1,ox+app_w);
	choice(ox,y,ROW,C_AOD,"Always-on display","The clock on a dark screen when it is off",aod,1,front);
	y+=ROW;
	if(is_e6){text(F_TEXT,ox+20,y+22,"The E6's LCD keeps its backlight on for it",15,C_WHITE,.65f,0);y+=30;}
	separator(ox+16,y-1,ox+app_w);
	if(front){
		if(pressed==C_SCREENLOCK){fill(ox+6,y+2,app_w-12,ROW-4,10,C_SELECT,C_SELECT2,.35f*press.x);}
		hit(H_CHOICE,C_SCREENLOCK,ox,y,app_w,ROW);
	}
	text(F_TEXT,ox+20,y+31,"Screen lock",19,C_WHITE,1,0);
	text(F_TEXT,ox+20,y+54,lk_value(),15,C_WHITE,.65f,0);
	y+=ROW;
	if(config_lock_kind()==LOCK_PIN){
		separator(ox+20,y-1,ox+app_w);
		choice(ox,y,ROW,C_KEYPAD,"Touch keypad","Digits on the screen under the lock screen",setting_on("lock_keypad",true),1,front);separator(ox+20,y+ROW-1,ox+app_w);y+=ROW;
		choice(ox,y,ROW,C_AUTO,"Unlock without OK","As soon as the last digit is in",setting_on("lock_auto",false),1,front);y+=ROW;
	}
	pagel.max=fmaxf(0,y+pagel.x+12-app_h);
}

static void aod_answer(int b){if(b==1){aod=true;config_set("aod","1");haptics_play(HAPTIC_ON);}}

static void aod_toggle(void){
	static const char *const buttons[]={"Cancel","Turn on"};
	if(aod){aod=false;config_set("aod","0");haptics_play(HAPTIC_OFF);}
	else if(is_e6){modal("Always-on display","The E6 has an LCD: its backlight stays on to show the clock, so the battery runs down much faster while the screen is off.",buttons,2,aod_answer);}
	else{aod_answer(1);}
}

#define C_VIBRA 19
#define C_TOUCH 20
static const struct{int level;uint32_t icon;}sound_levels[]={{LEVEL_RING,0xe0d1},{LEVEL_NOTIFY,0xe7f4},{LEVEL_ALARM,0xe855},{LEVEL_VIBRA,0xe62d}};
#define NSOUND_LEVELS (int)(sizeof(sound_levels)/sizeof(*sound_levels))
static void draw_sound(float ox,float y,bool front){
	for(int i=0;i<NSOUND_LEVELS;i++){slider(ox,y,sound_levels[i].level,sound_levels[i].icon,front);y+=SLIDER_H;}
	separator(ox+16,y-1,ox+app_w);
	choice(ox,y,ROW,C_VIBRA,"Vibration","Calls and notifications",vibra,1,front);separator(ox+20,y+ROW-1,ox+app_w);y+=ROW;
	choice(ox,y,ROW,C_TOUCH,"Touch vibration","Clicks and textures as you touch and drag",touch_vibra,vibra ? 1 : .42f,front);y+=ROW;
	pagel.max=fmaxf(0,y+pagel.x+12-app_h);
}

/* felt either way: off before the switch takes it away, on after it allows it */
static bool flip(const char *key,bool v){if(v){haptics_play(HAPTIC_OFF);}config_set(key,v ? "0" : "1");haptics_reload();if(!v){haptics_play(HAPTIC_ON);}return !v;}

static void accent_row(float ox,float y,int i,bool front){
	const struct accent *a=&accents[i];char hex[12];
	if(front && pressed==100+i){fill(ox+6,y+2,app_w-12,ROW-4,10,C_SELECT,C_SELECT2,.35f*press.x);}
	if(front){hit(H_ACCENT,100+i,ox,y,app_w,ROW);}
	fill(ox+16,y+13,44,44,14,a->top,a->bottom,1);
	text(F_TEXT,ox+76,y+31,a->name,19,C_WHITE,1,0);
	snprintf(hex,sizeof(hex),"#%06X",a->top);
	text(F_TEXT,ox+76,y+54,hex,15,C_WHITE,.65f,0);
	float cx=ox+app_w-34,cy=y+ROW/2.f;
	if(i==accent_pick){fill(cx-13,cy-13,26,26,13,C_ACCENT,C_ACCENT2,1);icon(cx,cy,I_CHECK,18,C_WHITE,1);}
	if(i<NACCENTS-1){separator(ox+76,y+ROW-1,ox+app_w);}
}

static float draw_accent(float ox,float y,bool front){
	text(F_TEXT,ox+20,y+6,"Used across the shell and apps",15,C_WHITE,.65f,0);
	y+=18;
	for(int i=0;i<NACCENTS;i++,y+=ROW){accent_row(ox,y,i,front);}
	return y;
}

static void draw_display(float ox,float y,bool front){
	separator(ox+16,y-1,ox+app_w);
	picker_row(ox,y,P_DIM,front);separator(ox+20,y+ROW-1,ox+app_w);y+=ROW;
	picker_row(ox,y,P_SLEEP,front);separator(ox+20,y+ROW-1,ox+app_w);y+=ROW;
	picker_row(ox,y,P_SIZE,front);y+=ROW;
	pagel.max=fmaxf(0,y+pagel.x+12-app_h);
}

static void header(float ox,float top,const char *title,bool front){
	fill(ox+14,16+top,40,40,20,C_BUBBLE,C_BUBBLE,.82f);
	icon(ox+34,36+top,I_BACK,24,C_WHITE,1);
	text(F_LIGHT,ox+68,46+top,title,28,C_WHITE,1,0);
	if(front){hit(H_BACK,0,ox,top,64,TOP);}
}

static void draw_category_page(float ox,bool front){
	float top=-subl.x,y=TOP+top;
	const char *title=category==CAT_STYLE_WALLPAPERS ? "Wallpapers" : category==CAT_STYLE_ACCENT ? "Color accent" :
		category==CAT_LANG_KEYBOARD ? "Keyboard" : "Language";
	header(ox,top,title,front);
	if(category==CAT_STYLE_WALLPAPERS){y=draw_walls(ox,y,front);}
	else if(category==CAT_STYLE_ACCENT){y=draw_accent(ox,y,front);}
	else if(category==CAT_LANG_KEYBOARD){y=draw_keyboard(ox,y,front);}
	else{y=draw_language(ox,y,front);}
	subl.max=fmaxf(0,y+subl.x+12-app_h);
}

#define C_DEV 18
static void draw_about(float ox,float y,bool front){
	float h=DEVICE+24;
	if(device){bitmap(ox+8,y,PX(DEVICE),PX(DEVICE),device,1);}
	text(F_LIGHT,ox+DEVICE+20,y+DEVICE/2.f-8,model,24,C_WHITE,1,0);
	text(F_TEXT,ox+DEVICE+20,y+DEVICE/2.f+20,"rapuyama-linux",17,C_WHITE,1,0);
	text(F_TEXT,ox+DEVICE+20,y+DEVICE/2.f+42,release,15,C_WHITE,.65f,0);
	y+=h;
	for(int i=0;i<ninfos;i++,y+=ROW){
		struct info *r=&infos[i];
		row(ox,y,r->icon,r->label,r->value,1);
		if(r->bar>=0){
			float w=app_w-100;
			fill(ox+76,y+ROW-9,w,4,2,C_TRACK,C_TRACK,1);
			fill(ox+76,y+ROW-9,w*clampf(r->bar,0,1),4,2,C_ACCENT,C_ACCENT2,1);
		}
		separator(ox+76,y+ROW-1,ox+app_w);
	}
	if(front){
		if(pressed==C_DEV){fill(ox+6,y+2,app_w-12,ROW-4,10,C_SELECT,C_SELECT2,.35f*press.x);}
		hit(H_CHOICE,C_DEV,ox,y,app_w,ROW);
	}
	row(ox,y,0xe868,"Developer menu","Live sensor readings",1);
	icon(ox+app_w-30,y+ROW/2.f,0xe5cc,24,C_WHITE,.5f);
	y+=ROW;
	pagel.max=fmaxf(0,y+pagel.x+12-app_h);
}

static void app_row(float ox,float y,int i,bool front){
	if(front && i==pressed){fill(ox+6,y+2,app_w-12,ROW-4,10,C_SELECT,C_SELECT2,.35f*press.x);}
	if(front){hit(H_APP,i,ox,y,app_w,ROW);}
	if(apps[i].icon){bitmap(ox+16,y+13,PX(APP_ICON),PX(APP_ICON),apps[i].icon,1);}
	else{tile(ox+16,y+13,APP_ICON,0xe5c3,1);}
	text(F_TEXT,ox+76,y+42,apps[i].name,19,C_WHITE,1,0);
	if(i<napps-1){separator(ox+76,y+ROW-1,ox+app_w);}
}

static void draw_apps(float ox,float y,bool front){
	char buf[32];
	snprintf(buf,sizeof(buf),napps==1 ? "%d app" : "%d apps",napps);
	text(F_TEXT,ox+20,y+6,buf,15,C_WHITE,.65f,0);
	y+=18;
	for(int i=0;i<napps;i++,y+=ROW){
		/* only what's on screen costs a draw */
		if(y+ROW>0 && y<app_h){app_row(ox,y,i,front);}
		else if(front){hit(H_APP,i,ox,y,app_w,ROW);}
	}
	pagel.max=fmaxf(0,y+pagel.x+12-app_h);
}

static void button(float x,float y,float w,uint32_t cp,const char *label,bool on,bool focused){
	float a=on ? 1 : .42f;
	if(focused){fill(x-3,y-3,w+6,50,25,C_WHITE,C_WHITE,.85f);}
	fill(x,y,w,44,22,on ? C_ACCENT : C_TILE,on ? C_ACCENT2 : C_TILE2,a);
	float tw=text(F_TEXT,0,-100,label,17,C_WHITE,0,0);
	icon(x+w/2-tw/2-6,y+22,cp,22,C_WHITE,a);
	text(F_TEXT,x+w/2+12,y+28,label,17,C_WHITE,a,1);
}

static void draw_detail(float ox,bool front){
	const struct app *a=&apps[detail];float top=-subl.x,y=TOP+top,bw=(app_w-48)/2.f;
	header(ox,top,"App info",front);
	if(detail_icon){bitmap(ox+20,y,PX(BIG_ICON),PX(BIG_ICON),detail_icon,1);}
	else{tile(ox+20,y,BIG_ICON,0xe5c3,1);}
	text(F_LIGHT,ox+108,y+34,a->name,26,C_WHITE,1,0);
	text(F_TEXT,ox+108,y+60,detail_pkg[0] ? detail_pkg : "Program file",15,C_WHITE,.65f,0);
	y+=BIG_ICON+24;
	/* open, then the uninstall stub, which takes no focus or taps yet */
	if(front){hit(H_LAUNCH,0,ox+16,y,bw,44);}
	button(ox+16,y,bw,0xe89e,"Open",true,front && keys && focus==nhits-1);
	button(ox+32+bw,y,bw,0xe872,"Uninstall",false,false);
	y+=68;
	row(ox,y,0xe1db,"Storage",detail_size,1);
	separator(ox+76,y+ROW-1,ox+app_w);
	y+=ROW;
	row(ox,y,0xe86f,"Command",a->exec,1);
	subl.max=fmaxf(0,y+ROW+subl.x+12-app_h);
}

static float draw_categories(float ox,float y,bool front){
	bool style=sections[page].kind==K_STYLE;
	int base=style ? CAT_STYLE_WALLPAPERS : CAT_LANG_KEYBOARD;
	for(int i=0;i<2;i++,y+=ROW){
		int arg=base+i;
		const char *title=style ? style_rows[i].title : language_rows[i].title;
		const char *sub=style ? style_rows[i].sub : language_rows[i].sub;
		uint32_t icon=style ? style_rows[i].icon : language_rows[i].icon;
		if(front && pressed==arg){fill(ox+6,y+2,app_w-12,ROW-4,10,C_SELECT,C_SELECT2,.35f*press.x);}
		if(front){hit(H_CAT,arg,ox,y,app_w,ROW);}
		row(ox,y,icon,title,sub,1);
		if(i<1){separator(ox+76,y+ROW-1,ox+app_w);}
	}
	return y;
}

static void draw_page(float ox,bool front){
	const struct section *s=&sections[page];float top=-pagel.x,y=TOP+top;

	header(ox,top,s->title,front);
	if(s->kind==K_STYLE || s->kind==K_LANGUAGE){
		y=draw_categories(ox,y,front);
		pagel.max=fmaxf(0,y+pagel.x+12-app_h);
		return;
	}
	if(s->kind==K_APPS){draw_apps(ox,y,front);return;}
	if(s->kind==K_ABOUT){draw_about(ox,y,front);return;}
	if(s->kind==K_LOCK){draw_lock(ox,y+20,front);return;}
	if(s->level>=0){
		slider(ox,y,s->level,s->icon,front);
		y+=SLIDER_H;
		if(s->kind==K_DISPLAY){draw_display(ox,y,front);return;}
		if(s->kind==K_SOUND){draw_sound(ox,y,front);return;}
		if(s->rows[0].title){separator(ox+16,y-1,ox+app_w);}
	}
	for(int i=0;i<4 && s->rows[i].title;i++,y+=ROW){
		if(page==0 && i==2){
			if(front){hit(H_CHOICE,15,ox,y,app_w,ROW);}
			row(ox,y,s->rows[i].icon,"SIM","Modem and startup",1);continue;
		}
		row(ox,y,s->rows[i].icon,s->rows[i].title,"Not available yet",.42f);
		if(i<3 && s->rows[i+1].title){separator(ox+76,y+ROW-1,ox+app_w);}
	}
	if(s->level<0 && !s->rows[0].title){
		float cy=TOP+(app_h-TOP)/2.f-20;
		fill(ox+app_w/2.f-44,cy-44,88,88,24,C_TILE,C_TILE2,.6f);
		icon(ox+app_w/2.f,cy,s->icon,48,C_WHITE,.5f);
		text(F_TEXT,ox+app_w/2.f,cy+80,"Nothing here yet",17,C_WHITE,.65f,1);
	}
}

static void first_line(const char *path,char *buf,size_t n){
	FILE *f=fopen(path,"r");buf[0]=0;
	if(f){if(!fgets(buf,n,f)){buf[0]=0;}fclose(f);buf[strcspn(buf,"\n")]=0;}
}

static const char *data_text(char *buf,size_t n){
	char v[64];first_line("/run/rapuyama-modem/data",v,sizeof(v));
	if(!strncmp(v,"connected ",10)){snprintf(buf,n,"Connected, %s",v+10);}
	else if(!strcmp(v,"connecting")){snprintf(buf,n,"Connecting...");}
	else if(!strcmp(v,"waiting")){snprintf(buf,n,"Waiting for the network...");}
	else if(!strncmp(v,"retry ",6)){snprintf(buf,n,"No connection, retrying in %s s",v+6);}
	else if(!strcmp(v,"failed")){snprintf(buf,n,"Stopped after an error");}
	else{snprintf(buf,n,"Internet over the cellular network");}
	return buf;
}

/* status ready/failed, and why in failed */
static const char *modem_text(char *buf,size_t n){
	char status[32],why[32];
	first_line("/run/rapuyama-modem/status",status,sizeof(status));
	first_line("/run/rapuyama-modem/failed",why,sizeof(why));
	if(!strcmp(status,"failed") && !strcmp(why,"dsp")){snprintf(buf,n,"Not started: DSP not ready, restart the phone");}
	else if(!strcmp(status,"failed")){snprintf(buf,n,"Stopped after an error");}
	else{snprintf(buf,n,"Enable the modem when the phone starts");}
	return buf;
}

static void apn_done(bool save){
	if(save){config_set("apn",apn);}
	apn_editing=false;
}

static void draw_sim(float ox,bool front){
	float top=-subl.x,y=TOP+top;
	header(ox,top,"SIM",front);
	char v[8]="1",modem[64];config_get("modem_autostart",v,sizeof(v));
	choice(ox,y,ROW,14,"Modem on startup",modem_text(modem,sizeof(modem)),strcmp(v,"0")!=0,1,front);
	separator(ox+20,y+ROW-1,ox+app_w);
	y+=ROW;
	char d[8]="0",state[96];config_get("mobile_data",d,sizeof(d));
	choice(ox,y,ROW,16,"Mobile data",data_text(state,sizeof(state)),!strcmp(d,"1"),1,front);
	separator(ox+20,y+ROW-1,ox+app_w);
	y+=ROW;
	if(apn_editing){
		text(F_TEXT,ox+20,y+31,"Access point",19,C_WHITE,1,0);
		field_draw(&apn_field,ox+16,y+44,app_w-32,40,17,"Automatic",true,false);
		y+=ROW+24;
	}
	else{
		char a[101]="";config_get("apn",a,sizeof(a));
		if(front){
			if(pressed==17){fill(ox+6,y+2,app_w-12,ROW-4,10,C_SELECT,C_SELECT2,.35f*press.x);}
			hit(H_CHOICE,17,ox,y,app_w,ROW);
		}
		text(F_TEXT,ox+20,y+31,"Access point",19,C_WHITE,1,0);
		text(F_TEXT,ox+20,y+54,*a ? a : "Automatic, from the operator list",15,C_WHITE,.65f,0);
		y+=ROW;
	}
	subl.max=fmaxf(0,y+subl.x+12-app_h+keyboard_height());
	if(apn_editing){keyboard_draw(false);}
}

static void draw_picker(float ox,bool front){
	float top=-subl.x,y=TOP+top;
	header(ox,top,pickers[picking].title,front);
	if(picking>=P_DIM){
		int cur=picker_time(picking);char buf[32];
		for(int i=0;pickers[picking].times[i]>=0;i++,y+=ROW-16){
			value_text(picking,pickers[picking].times[i],buf,sizeof(buf));
			choice(ox,y,ROW-16,i,buf,NULL,pickers[picking].times[i]==cur,1,front);
			if(pickers[picking].times[i+1]>=0){separator(ox+20,y+ROW-17,ox+app_w);}
		}
		subl.max=fmaxf(0,y+subl.x+12-app_h);
		return;
	}
	int cur=onekey_app(picking);
	choice(ox,y,ROW-16,0,pickers[picking].none,NULL,cur<0,1,front);
	separator(ox+20,y+ROW-17,ox+app_w);
	y+=ROW-16;
	for(int i=0;i<napps;i++,y+=ROW){
		if(y+ROW<=0 || y>=app_h){if(front){hit(H_PICK,i+1,ox,y,app_w,ROW);}continue;}
		if(front && i+1==pressed){fill(ox+6,y+2,app_w-12,ROW-4,10,C_SELECT,C_SELECT2,.35f*press.x);}
		if(front){hit(H_PICK,i+1,ox,y,app_w,ROW);}
		if(apps[i].icon){bitmap(ox+16,y+13,PX(APP_ICON),PX(APP_ICON),apps[i].icon,1);}
		else{tile(ox+16,y+13,APP_ICON,0xe5c3,1);}
		text(F_TEXT,ox+76,y+42,apps[i].name,19,C_WHITE,1,0);
		float cx=ox+app_w-34,cy=y+ROW/2.f;
		if(i==cur){fill(cx-13,cy-13,26,26,13,C_ACCENT,C_ACCENT2,1);icon(cx,cy,I_CHECK,18,C_WHITE,1);}
		else{fill(cx-12,cy-12,24,24,12,C_WHITE,C_WHITE,.5f);fill(cx-10,cy-10,20,20,10,C_TILE2,C_TILE2,1);}
		if(i<napps-1){separator(ox+76,y+ROW-1,ox+app_w);}
	}
	subl.max=fmaxf(0,y+subl.x+12-app_h);
}

void app_draw(void){
	float px=app_w*(1-slide.x),dx=app_w*(1-sub.x);
	bool on_page=is_open(&slide) && !is_open(&sub);
	nhits=0;
	if(px>0){
		clip(0,0,px,app_h);background();
		draw_list(-app_w*.3f*slide.x,!on_page);
		fill(0,0,px,app_h,0,0,0,.5f*clampf(slide.x,0,1));
	}
	if(page>=0 && px<app_w && dx>px){
		clip(px,0,dx,app_h);background();
		draw_page(px-app_w*.3f*sub.x,on_page);
		fill(px,0,dx-px,app_h,0,0,0,.5f*clampf(sub.x,0,1));
	}
	if((detail>=0 || picking>=0 || sim_page || dev_page || category!=CAT_NONE) && dx<app_w){
		clip(dx,0,app_w,app_h);background();
		if(dev_page){header(dx,0,"Developer menu",is_open(&sub));dev_draw(dx,TOP);}
		else if(sim_page){draw_sim(dx,is_open(&sub));}
		else if(detail>=0){draw_detail(dx,is_open(&sub));}
		else if(category!=CAT_NONE){draw_category_page(dx,is_open(&sub));}
		else{draw_picker(dx,is_open(&sub));}
	}
}

bool app_step(float dt){
	bool m=spring_step(&slide,dt,260);
	m|=spring_step(&sub,dt,260);
	m|=spring_step(&press,dt,900);
	m|=spring_step(&knob,dt,700);
	m|=spring_step(&pick,dt,500);
	if(category==CAT_STYLE_WALLPAPERS){
		bool loaded=false;
		for(int i=0;i<nwalls;i++){
			struct wall *w=&walls[i];
			if(w->want && !w->tried && !loaded){w->thumb=image_load(w->path,PX(thumb_w),PX(thumb_h));w->tried=loaded=true;}
			else if(w->want && !w->tried){m=true;} /* more next frame */
			if(w->thumb && w->fade<1){w->fade=fminf(1,w->fade+dt*5);m=true;}
		}
		m|=loaded;
	}

	if(page>=0 && sections[page].level>=0){int k=sections[page].level,v=levels[k];shown[k].to=v<0 ? 0 : (float)v;}
	if(page>=0 && sections[page].kind==K_SOUND){for(int i=0;i<NSOUND_LEVELS;i++){int k=sound_levels[i].level;shown[k].to=(float)levels[k];}}
	for(int k=0;k<LEVEL_COUNT;k++){

		if(gesture==G_SLIDER){shown[k].x=shown[k].to;shown[k].v=0;}
		m|=spring_step(&shown[k],dt,400);
	}
	if(gesture!=G_SCROLL){scroll_step(&list,dt);scroll_step(&pagel,dt);scroll_step(&subl,dt);m|=scroll_moving(&list) || scroll_moving(&pagel) || scroll_moving(&subl);}

	if(dev_page){m|=dev_step(dt);}
	if(!is_open(&sub) && !spring_moving(&sub)){
		picking=-1;sim_page=false;apn_editing=false;category=CAT_NONE;
		if(dev_page){dev_close();dev_page=false;}
	}
	if(!is_open(&sub) && !spring_moving(&sub) && detail>=0){detail=-1;subl=(struct scroll){0};app_forget(detail_icon);free(detail_icon);detail_icon=NULL;}
	if(!is_open(&slide) && !spring_moving(&slide)){page=-1;}
	if(press.x==0 && !spring_moving(&press)){pressed=-1;}
	if(page<0){pagel=(struct scroll){0};}
	return m || spring_moving(&slide) || spring_moving(&sub);
}

static void open_page(int i){
	page=i;spring_to(&slide,1);focus=-1;pressed=-1;
	if(sections[i].kind==K_STYLE){accent_pick=theme_accent_index();}
	/* read again on every visit: apps get installed, the battery drains */
	if(sections[i].kind==K_APPS || sections[i].kind==K_LANGUAGE){
		for(int k=0;k<napps;k++){app_forget(apps[k].icon);}
		apps_free(apps,napps);napps=apps_load(&apps,PX(APP_ICON));
	}
	if(sections[i].kind==K_ABOUT){
		ninfos=sysinfo_read(infos,INFOS);
		sysinfo_model(model,sizeof(model));sysinfo_release(release,sizeof(release));
		if(!device){char name[64];snprintf(name,sizeof(name),"yamashell-device-%s",config_device());device=icon_load(name,PX(DEVICE));}
	}

	if(sections[i].kind==K_LOCK){aod=config_aod();}
	if(sections[i].kind==K_SOUND){for(int j=0;j<NSOUND_LEVELS;j++){int k=sound_levels[j].level,l=levels[k]=level_get(k);shown[k]=(struct spring){l,0,l};}}
	if(sections[i].kind==K_SOUND){char v[8];vibra=!config_get("vibra",v,sizeof(v)) || atoi(v);touch_vibra=!config_get("touch_vibra",v,sizeof(v)) || atoi(v);}
	if(sections[i].level>=0){int k=sections[i].level,v=levels[k]=level_get(k);shown[k]=(struct spring){v,0,v};}
	if(sections[i].kind==K_LANGUAGE){
		char v[16]="";
		kbd_pick=switch_pick=lang_pick=0;
		config_get("keyboard",v,sizeof(v));
		for(int k=0;k<NKBDS;k++){if(!strcmp(v,kbds[k].conf)){kbd_pick=k;}}
		v[0]=0;config_get("layout_switch",v,sizeof(v));
		for(int k=0;k<NSWITCHES;k++){if(!strcmp(v,switches[k].conf)){switch_pick=k;}}
		v[0]=0;config_get("sticky_keys",v,sizeof(v));
		sticky=strcmp(v,"off")!=0;
		v[0]=0;config_get("language",v,sizeof(v));
		for(int k=0;k<NLANGS;k++){if(!strcmp(v,langs[k].conf)){lang_pick=k;}}
	}
}

static void open_detail(int i){
	long long size;
	detail=i;spring_to(&sub,1);focus=-1;
	app_forget(detail_icon);free(detail_icon);detail_icon=icon_load(apps[i].icon_name,PX(BIG_ICON));
	if((size=sysinfo_app_size(apps[i].exec,detail_pkg,sizeof(detail_pkg)))<0){snprintf(detail_size,sizeof(detail_size),"Unknown");}
	else{sysinfo_size(size,detail_size,sizeof(detail_size));}
}

/* detached, the shell maps its window like any other */
static void launch(const char *exec){
	if(fork()==0){setsid();execl("/bin/sh","sh","-c",exec,(char *)NULL);_exit(127);}
}

static void back(void){
	if(apn_editing){apn_done(false);return;}
	if(category!=CAT_NONE && is_open(&sub)){int i=category==CAT_STYLE_ACCENT || category==CAT_LANG_LANGUAGE;spring_to(&sub,0);focus=keys ? i : -1;return;}
	if(sim_page && is_open(&sub)){spring_to(&sub,0);focus=keys ? 1 : -1;return;}
	if(dev_page && is_open(&sub)){spring_to(&sub,0);focus=-1;return;}
	if(is_open(&sub)){spring_to(&sub,0);focus=keys ? detail+1 : -1;return;}
	if(!is_open(&slide)){app_quit();return;}
	spring_to(&slide,0);
	focus=keys ? page : -1;
}

static void set_level(int k,int v){
	int was=level_get(k);level_set(k,v);levels[k]=level_get(k);
	if(k==LEVEL_VIBRA){if(levels[k]/10!=was/10 || (levels[k]!=was && (levels[k]==0 || levels[k]==100))){haptics_reload();haptics_play(HAPTIC_CLICK);}return;}
	if(levels[k]!=was){haptics_play(levels[k]<=0 || levels[k]>=100 ? HAPTIC_CLICK : was/10!=levels[k]/10 ? HAPTIC_TICK : -1);}
}
static void set_slider(struct hit *h,double x){set_level(h->arg,(int)lround((x-h->x-12)*100/(h->w-24)));}

static struct hit *hit_at(double x,double y){
	for(int i=0;i<nhits;i++){struct hit *h=&hits[i];if(x>=h->x && y>=h->y && x<h->x+h->w && y<h->y+h->h){return h;}}
	return NULL;
}

static struct scroll *scroller(void){return is_open(&sub) ? &subl : is_open(&slide) ? &pagel : &list;}

static void activate(struct hit *h){
	if(h->act==H_CAT){
		category=h->arg;
		if(category==CAT_STYLE_WALLPAPERS){load_walls();}
		if(category==CAT_STYLE_ACCENT){accent_pick=theme_accent_index();}
		spring_to(&sub,1);focus=-1;subl=(struct scroll){0};app_redraw();
	}
	else if(h->act==H_ACCENT){
		accent_pick=h->arg-100;config_set("accent",accents[accent_pick].key);
		theme_load();haptics_play(HAPTIC_CLICK);app_redraw();
	}
	else if(h->act==H_LANG){lang_pick=h->arg-200;config_set("language",langs[lang_pick].conf);haptics_play(HAPTIC_CLICK);app_redraw();}
	else if(h->act==H_OPEN){open_page(h->arg);}
	else if(h->act==H_WALL && h->arg!=picked){picked=h->arg;config_set("wallpaper",walls[picked].path);pick=(struct spring){0,0,1};}
	else if(h->act==H_APP){open_detail(h->arg);}
	else if(h->act==H_LAUNCH){launch(apps[detail].exec);}
	else if(h->act==H_KEY){picking=h->arg;spring_to(&sub,1);focus=-1;subl=(struct scroll){0};}
	else if(h->act==H_CHOICE && picking>=P_DIM){
		char v[16];snprintf(v,sizeof(v),"%d",pickers[picking].times[h->arg]);
		if(picking==P_SIZE && picker_time(P_SIZE)!=pickers[P_SIZE].times[h->arg]){reopen=true;app_quit();}
		config_set(pickers[picking].conf,v);back();
	}
	else if(h->act==H_PICK || (h->act==H_CHOICE && picking>=0)){config_set(pickers[picking].conf,h->arg ? apps[h->arg-1].exec : "");back();}
	else if(h->act==H_CHOICE && h->arg==14){char v[8]="1";config_get("modem_autostart",v,sizeof(v));flip("modem_autostart",strcmp(v,"0"));}
	else if(h->act==H_CHOICE && h->arg==16){char v[8]="0";config_get("mobile_data",v,sizeof(v));flip("mobile_data",!strcmp(v,"1"));}
	else if(h->act==H_CHOICE && h->arg==17){apn[0]=0;config_get("apn",apn,sizeof(apn));field_init(&apn_field,apn,sizeof(apn),false);apn_editing=true;}
	else if(h->act==H_CHOICE && h->arg==15){sim_page=true;spring_to(&sub,1);focus=-1;subl=(struct scroll){0};}
	else if(h->act==H_CHOICE && h->arg==C_AOD){aod_toggle();}
	else if(h->act==H_CHOICE && h->arg==C_SCREENLOCK){lk_start();}
	else if(h->act==H_CHOICE && h->arg==C_KEYPAD){flip("lock_keypad",setting_on("lock_keypad",true));}
	else if(h->act==H_CHOICE && h->arg==C_AUTO){flip("lock_auto",setting_on("lock_auto",false));}
	else if(h->act==H_CHOICE && h->arg==C_VIBRA){vibra=flip("vibra",vibra);}
	else if(h->act==H_CHOICE && h->arg==C_TOUCH){if(vibra){touch_vibra=flip("touch_vibra",touch_vibra);}}
	else if(h->act==H_CHOICE && h->arg==C_DEV){dev_page=true;spring_to(&sub,1);focus=-1;subl=(struct scroll){0};dev_open();}
	else if(h->act==H_CHOICE && h->arg==12){sticky=!sticky;config_set("sticky_keys",sticky ? "on" : "off");haptics_play(sticky ? HAPTIC_ON : HAPTIC_OFF);}
	else if(h->act==H_CHOICE && h->arg<8){kbd_pick=h->arg;config_set("keyboard",kbds[kbd_pick].conf);}
	else if(h->act==H_CHOICE){switch_pick=h->arg-8;config_set("layout_switch",switches[switch_pick].conf);}
	else if(h->act==H_BACK){back();}
}

static void move_focus(int dir){
	int i=focus;
	do{i+=dir;}while(i>=0 && i<nhits && hits[i].act==H_BACK);
	if(focus<0){for(i=0;i<nhits && hits[i].act==H_BACK;i++){}}
	if(i<0 || i>=nhits){return;}
	focus=i;
	struct hit *h=&hits[i];
	if(h->act==H_OPEN || h->act==H_WALL || h->act==H_APP || h->act==H_CHOICE || h->act==H_KEY || h->act==H_PICK || h->act==H_ACCENT || h->act==H_LANG || h->act==H_CAT){
		struct scroll *sc=scroller();
		if(h->y<0){sc->x+=h->y-(i==0 || (h->act==H_WALL && h->arg<wall_cols()) || (h->act==H_APP && h->arg==0) ? TOP+18 : 0);}
		else if(h->y+h->h>app_h){sc->x+=h->y+h->h-app_h;}
		sc->x=clampf(sc->x,0,sc->max);sc->v=0;
	}
}

void app_key(uint32_t code){
	struct hit *f=focus>=0 && focus<nhits ? &hits[focus] : NULL;
	keys=true;
	if(apn_editing){
		if(code==KEY_ENTER || code==KEY_KPENTER || code==KEY_OK){apn_done(true);}
		else if(code==KEY_ESC){apn_done(false);}
		else{field_key(&apn_field,code);}
		return;
	}

	int row_step=f && f->act==H_WALL ? wall_cols() : 1;
	if(code==KEY_UP){move_focus(-row_step);}
	else if(code==KEY_DOWN){move_focus(row_step);}
	else if(code==KEY_LEFT || code==KEY_RIGHT){
		for(int i=0;i<nhits && !(f && f->act==H_SLIDER);i++){if(hits[i].act==H_SLIDER){f=&hits[i];focus=i;}}
		if(f && f->act==H_SLIDER){set_level(f->arg,levels[f->arg]+(code==KEY_LEFT ? -10 : 10));}
		else{move_focus(code==KEY_LEFT ? -1 : 1);}
	}
	else if((code==KEY_OK || code==KEY_ENTER) && f){activate(f);}
	else if(code==KEY_ESC || code==KEY_BACKSPACE){back();}
}

static void track(double y){
	uint32_t now=app_ms();float dt=(now-move_time)/1000.f;
	if(dt>.0005f){vel=vel*.4+((last_y-y)/dt)*.6;}
	move_time=now;last_y=y;
}

void app_text(const char *utf8){
	if(!apn_editing){return;}
	for(const char *p=utf8;*p;p++){if(!isalnum((unsigned char)*p) && *p!='.' && *p!='-' && *p!='_'){return;}}
	field_text(&apn_field,utf8);
}

void app_touch(int state,double x,double y){
	if(apn_editing && keyboard_touch(state,x,y,false)){return;}
	if(apn_editing && state==T_DOWN){apn_done(true);}
	if(state==T_CANCEL){gesture=G_NONE;spring_to(&knob,0);spring_to(&press,0);return;}
	if(state==T_DOWN){
		struct hit *h=hit_at(x,y);
		down_x=x;down_y=y;last_y=y;vel=0;move_time=app_ms();keys=false;
		gesture=h && h->act==H_SLIDER ? G_PRESS : G_TAP;
		if(gesture==G_PRESS){focus=(int)(h-hits);knob_level=h->arg;}
		else if(h && (h->act==H_OPEN || h->act==H_WALL || h->act==H_APP || h->act==H_CHOICE || h->act==H_KEY || h->act==H_PICK || h->act==H_ACCENT || h->act==H_LANG || h->act==H_CAT)){pressed=h->act==H_KEY ? 16+h->arg : h->arg;press=(struct spring){1,0,1};}
		scroller()->v=0;
		return;
	}
	if(state==T_MOVE){
		if(gesture==G_SLIDER){set_slider(&hits[focus],x);return;}
		if(gesture==G_PRESS && fabs(x-down_x)>10 && fabs(x-down_x)>fabs(y-down_y)){gesture=G_SLIDER;set_slider(&hits[focus],x);spring_to(&knob,1);return;}
		if((gesture==G_TAP || gesture==G_PRESS) && (fabs(y-down_y)>10 || fabs(x-down_x)>10)){
			spring_to(&press,0);
			gesture=fabs(y-down_y)>fabs(x-down_x) ? G_SCROLL : G_NONE;
			scroll_from=scroller()->x+(float)(y-down_y);
		}
		if(gesture==G_SCROLL){track(y);scroller()->x=scroll_rubber(scroller(),scroll_from-(float)(y-down_y));}
		return;
	}
	struct hit *h=gesture==G_TAP ? hit_at(down_x,down_y) : NULL;
	if(gesture==G_PRESS){set_slider(&hits[focus],x);}
	if(gesture==G_SCROLL){scroller()->v=(float)vel;}
	spring_to(&knob,0);spring_to(&press,0);
	gesture=G_NONE;
	if(h){activate(h);}
}

int main(int argc,char **argv){
	signal(SIGCHLD,SIG_IGN); /* launched apps are never waited for */
	for(int i=0;argc==2 && !strcmp(argv[1],"display") && i<NSECTIONS;i++){if(sections[i].kind==K_DISPLAY){open_page(i);slide=(struct spring){1,0,1};}}
	for(int i=0;argc==2 && !strcmp(argv[1],"aod") && i<NSECTIONS;i++){if(sections[i].kind==K_LOCK){open_page(i);slide=(struct spring){1,0,1};if(!aod){aod_toggle();}}}
	int ret=app_run("Settings","yamashell-settings");
	dev_close();
	if(reopen){execl("/proc/self/exe","yamashell-settings","display",(char *)NULL);}
	return ret;
}
