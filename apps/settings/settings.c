// SPDX-License-Identifier: GPL-2.0-only
/* yamashell-settings: a list of sections, each opens a page that slides in from the right (ryui pages).
 * display and sounds carry the brightness / volume sliders (level.c, the same as the shade's),
 * style has the wallpapers and color accent pages, language has the keyboard and system language pages,
 * wallpapers picks the home screen picture (the shell reloads it when config.c's file changes),
 * apps lists the menu's apps with a page for each, about phone shows sysinfo.c's view of the hardware,
 * the other sections are placeholders for later */
#define _GNU_SOURCE
#include <ctype.h>
#include <stdint.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <signal.h>
#include <unistd.h>
#include <libgen.h>
#include <math.h>
#include "level.h"
#include "config.h"
#include "font.h"
#include "image.h"
#include "apps.h"
#include "sysinfo.h"
#include "devmenu.h"
#include "wlan.h"
#include "bt.h"
#include "libryui.h"

#define INFOS 24
#define ARG(i) ((void *)(intptr_t)(i))
#define INT(p) ((int)(intptr_t)(p))

enum{K_NONE,K_STYLE,K_APPS,K_ABOUT,K_LANGUAGE,K_DISPLAY,K_LOCK,K_SOUND,K_BATTERY};
struct section{const char *title,*sub;uint32_t icon;int level,kind;struct{const char *title;uint32_t icon;}rows[4];};
static const struct section sections[]={
	{N_("Connections"),N_("Wi-Fi, Bluetooth, SIM"),RYUI_I_WIFI,-1,K_NONE,{{N_("Wi-Fi"),RYUI_I_WIFI},{N_("Bluetooth"),RYUI_I_BLUETOOTH},{N_("SIM"),RYUI_I_SIM}}},
	{N_("Sounds and vibration"),N_("Volumes, vibration"),RYUI_I_VOLUME,LEVEL_VOLUME,K_SOUND,{{0}}},
	{N_("Notifications"),N_("App notifications"),RYUI_I_NOTIFICATIONS,-1,K_NONE,{{0}}},
	{N_("Display"),N_("Brightness, screen timeout, size"),RYUI_I_BRIGHTNESS,LEVEL_BRIGHTNESS,K_DISPLAY,{{0}}},
	{N_("Battery"),N_("Level, charger, current"),RYUI_I_BATTERY,-1,K_BATTERY,{{0}}},
	{N_("Style"),N_("Wallpapers, color accent, font"),RYUI_I_PALETTE,-1,K_STYLE,{{0}}},
	{N_("Language"),N_("Keyboard, system language"),RYUI_I_LANGUAGE,-1,K_LANGUAGE,{{0}}},
	{N_("Lock screen"),N_("Screen lock, always-on display"),RYUI_I_LOCK,-1,K_LOCK,{{0}}},
	{N_("Security"),N_("Passwords, encryption"),RYUI_I_SECURITY,-1,K_NONE,{{0}}},
	{N_("Apps"),N_("Installed apps"),RYUI_I_APPS,-1,K_APPS,{{0}}},
	{N_("About phone"),N_("Model, Linux version"),RYUI_I_INFO,-1,K_ABOUT,{{0}}},
};
#define NSECTIONS (int)(sizeof(sections)/sizeof(*sections))

static const struct{const char *conf,*title,*sub;bool two;}kbds[]={
	{"ru",N_("Russian"),N_("Cyrillic and Latin"),true},{"en",N_("English"),N_("International"),false},{"fi",N_("Finnish / Swedish"),N_("Latin with Ö Ä Å"),false},
};
static const struct{const char *conf,*title;}switches[]={{"sym",N_("Sym")},{"shift_sym",N_("Shift + Sym")}};
static const struct{const char *conf,*title,*sub;}langs[]={
	{"en","English","English (United States)"},
	{"ru","Русский","Русский (Россия)"},
};
#define NKBDS (int)(sizeof(kbds)/sizeof(*kbds))
#define NSWITCHES (int)(sizeof(switches)/sizeof(*switches))
#define NLANGS (int)(sizeof(langs)/sizeof(*langs))
static bool is_e6,reopen;
static char apn[101];

enum{P_CONTACTS,P_MESSAGES,P_DIM,P_SLEEP,P_SIZE,P_LIGHT,P_DELAY,P_RATE};
static const struct{const char *title,*conf,*none;int def,times[7];}pickers[]={
	{N_("Contacts key"),"key_contacts",N_("Nothing"),0,{0}},{N_("Messages key"),"key_messages",N_("App menu"),0,{0}},
	{N_("Dim the screen after"),"dim_seconds",NULL,30,{15,30,60,120,0,-1}},
	{N_("Turn the screen off after"),"sleep_seconds",NULL,60,{30,60,120,300,600,0,-1}},
	{N_("Display size"),"scale",NULL,100,{85,100,115,130,-1}},
	{N_("Turn the light off after"),"keylight_seconds",NULL,5,{3,5,10,30,60,-1}},
	{N_("Delay before repeating"),"repeat_delay",NULL,500,{250,350,500,750,1000,-1}},
	{N_("Repeat speed"),"repeat_rate",NULL,20,{10,15,20,30,40,-1}},
};
static const struct{int level;uint32_t icon;}sound_levels[]={{LEVEL_RING,RYUI_I_RINGTONE},{LEVEL_NOTIFY,RYUI_I_NOTIFICATIONS},{LEVEL_ALARM,RYUI_I_ALARM},{LEVEL_VIBRA,RYUI_I_VIBRATION}};
#define NSOUND_LEVELS (int)(sizeof(sound_levels)/sizeof(*sound_levels))
static const char *const level_titles[LEVEL_COUNT]={N_("Brightness"),N_("Media"),N_("Vibration strength"),N_("Ringtone"),N_("Notifications"),N_("Alarms")};

struct wall{char path[600];unsigned char *thumb;bool tried;ryui_node *node;};
static struct wall *walls;
static int nwalls,cap_walls,thumb_pw,thumb_ph;
static struct app *apps;
static int napps,detail=-1;
static unsigned char *detail_icon;
static char detail_size[64],detail_pkg[128];
static struct info infos[INFOS];
static int ninfos;
static unsigned char *device;
static char model[128],release[128];

static bool setting_on(const char *key,bool def){char v[8];return config_get(key,v,sizeof(v)) ? atoi(v)!=0 : def;}
static bool setting_is(const char *key,const char *def,const char *value){char v[32];if(!config_get(key,v,sizeof(v))){snprintf(v,sizeof(v),"%s",def);}return !strcmp(v,value);}
/* felt either way: off before the switch takes it away, on after it allows it */
static bool flip(const char *key,bool v){if(v){ryui_feel(RYUI_FEEL_OFF);}config_set(key,v ? "0" : "1");ryui_settings_changed();if(!v){ryui_feel(RYUI_FEEL_ON);}return !v;}

static void push(const char *title,ryui_fn build,void *data){ryui_node *p=ryui_page(title,false);ryui_page_build(p,build,data);ryui_push(p);}

/* levels */
static void set_level(ryui_node *n,void *data){
	int k=INT(data),was=level_get(k);level_set(k,ryui_value(n));int now=level_get(k);
	ryui_level_set(n,now);
	if(k==LEVEL_VIBRA){if(now/10!=was/10 || (now!=was && (now==0 || now==100))){ryui_settings_changed();ryui_feel(RYUI_FEEL_CLICK);}return;}
	if(now!=was && (now<=0 || now>=100)){ryui_feel(RYUI_FEEL_CLICK);}
	else if(now/10!=was/10){ryui_feel(RYUI_FEEL_TICK);}
}
static void level(ryui_node *p,int k,uint32_t cp){ryui_on(ryui_level(p,cp,_(level_titles[k]),level_get(k)),set_level,ARG(k));}

/* pickers: a time, a size or an app */
static int onekey_app(int k){
	char exec[512];
	if(!config_get(pickers[k].conf,exec,sizeof(exec)) || !exec[0]){return -1;}
	for(int i=0;i<napps;i++){if(!strcmp(apps[i].exec,exec)){return i;}}
	return -1;
}

static int picker_time(int k){char v[16];return config_get(pickers[k].conf,v,sizeof(v)) ? atoi(v) : pickers[k].def;}

static void time_text(int sec,char *buf,size_t n){
	if(!sec){snprintf(buf,n,_("Never"));}
	else if(sec<60){snprintf(buf,n,P_("%d second","%d seconds",(unsigned long)sec),sec);}
	else{snprintf(buf,n,P_("%d minute","%d minutes",(unsigned long)sec/60),sec/60);}
}

static void value_text(int k,int v,char *buf,size_t n){
	static const char *sizes[NSCALES]={N_("Small"),N_("Default"),N_("Large"),N_("Larger")};
	if(k==P_DELAY){snprintf(buf,n,_("%d ms"),v);return;}
	if(k==P_RATE){snprintf(buf,n,P_("%d time a second","%d times a second",(unsigned long)v),v);return;}
	if(k!=P_SIZE){time_text(v,buf,n);return;}
	snprintf(buf,n,"%d %%",v);
	for(int i=0;i<NSCALES;i++){if(scales[i]==v){snprintf(buf,n,_("%1$s, %2$d %%"),_(sizes[i]),v);}}
}

static void load_apps(void){for(int k=0;k<napps;k++){ryui_forget(apps[k].icon);}apps_free(apps,napps);napps=apps_load(&apps,ryui_picture_px(RYUI_MEDIUM));}

static ryui_node *app_row(ryui_node *p,int i){ryui_node *n=ryui_row(p,apps[i].name,NULL);ryui_icon(n,RYUI_I_APPS);ryui_bitmap(n,apps[i].icon);return n;}

static int picking;
static void pick_time(ryui_node *n,void *data){
	(void)n;int v=pickers[picking].times[INT(data)];char s[16];snprintf(s,sizeof(s),"%d",v);
	if(picking==P_SIZE && picker_time(P_SIZE)!=v){reopen=true;ryui_quit();}
	config_set(pickers[picking].conf,s);ryui_back();
}
static void pick_app(ryui_node *n,void *data){(void)n;int i=INT(data);config_set(pickers[picking].conf,i>=0 ? apps[i].exec : "");ryui_back();}

static void build_picker(ryui_node *p,void *data){
	int k=INT(data);
	if(k>=P_DIM){
		int cur=picker_time(k);char buf[96];
		for(int i=0;pickers[k].times[i]>=0;i++){
			value_text(k,pickers[k].times[i],buf,sizeof(buf));
			ryui_node *r=ryui_row(p,buf,NULL);ryui_check(r,pickers[k].times[i]==cur);ryui_on(r,pick_time,ARG(i));
		}
		return;
	}
	int cur=onekey_app(k);
	ryui_node *r=ryui_row(p,_(pickers[k].none),NULL);ryui_check(r,cur<0);ryui_on(r,pick_app,ARG(-1));
	for(int i=0;i<napps;i++){r=app_row(p,i);ryui_check(r,i==cur);ryui_on(r,pick_app,ARG(i));}
}
static void open_picker(ryui_node *n,void *data){(void)n;picking=INT(data);push(_(pickers[picking].title),build_picker,data);}

static void picker_row(ryui_node *p,int k){
	char buf[96];const char *v;
	if(k<P_DIM){int a=onekey_app(k);v=a>=0 ? apps[a].name : _(pickers[k].none);}
	else{value_text(k,picker_time(k),buf,sizeof(buf));v=buf;}
	ryui_on(ryui_row(p,_(pickers[k].title),v),open_picker,ARG(k));
}

/* style: wallpapers and the accent */
static struct ryui_caps caps(void){struct ryui_caps c={.size=sizeof(c)};ryui_caps(&c);return c;}
static int wall_cols(void){return caps().portrait ? 3 : 4;}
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

static void free_walls(void){for(int i=0;i<nwalls;i++){ryui_forget(walls[i].thumb);free(walls[i].thumb);}nwalls=0;}

static void load_walls(void){
	char dir[300],cur[600]="";DIR *d;struct dirent *e;
	free_walls();
	if(!add_wall(NULL,wallpaper_default())){return;}
	snprintf(cur,sizeof(cur),"%s",wallpaper_default());
	snprintf(dir,sizeof(dir),"%s/wallpapers",dirname(cur));
	if((d=opendir(dir))){
		while((e=readdir(d))){
			const char *x=strrchr(e->d_name,'.');
			if(e->d_name[0]!='.' && x && (!strcasecmp(x,".jpg") || !strcasecmp(x,".jpeg") || !strcasecmp(x,".png")) && !add_wall(dir,e->d_name)){break;}
		}
		closedir(d);
		qsort(walls+1,(size_t)nwalls-1,sizeof(*walls),cmp);
	}
}

static bool wall_picked(int i){char cur[600];if(!config_get("wallpaper",cur,sizeof(cur))){return i==0;}return !strcmp(walls[i].path,cur);}
static void pick_wall(ryui_node *n,void *data){(void)n;config_set("wallpaper",walls[INT(data)].path);}

static void build_walls(ryui_node *p,void *data){
	(void)data;
	ryui_node *g=ryui_grid(p,wall_cols());
	ryui_thumb_size(g,&thumb_pw,&thumb_ph);
	for(int i=0;i<nwalls;i++){
		struct wall *w=&walls[i];
		w->node=ryui_thumb(g,w->thumb,thumb_pw,thumb_ph,w->tried && !w->thumb,wall_picked(i));
		ryui_on(w->node,pick_wall,ARG(i));
	}
}

/* one picture a frame, the ones on screen first */
static bool walls_step(float dt){
	(void)dt;
	for(int i=0;i<nwalls;i++){
		struct wall *w=&walls[i];
		if(w->tried || !ryui_visible(w->node)){continue;}
		w->thumb=image_load(w->path,thumb_pw,thumb_ph);w->tried=true;
		ryui_refresh();
		return true;
	}
	return false;
}

static void walls_closed(ryui_node *p,void *data){(void)p;(void)data;free_walls();}

static void open_walls(ryui_node *n,void *data){
	(void)n;(void)data;load_walls();
	ryui_node *p=ryui_page(_("Wallpapers"),false);
	ryui_page_build(p,build_walls,NULL);ryui_page_step(p,walls_step);ryui_page_closed(p,walls_closed,NULL);
	ryui_push(p);
}

static void pick_accent(ryui_node *n,void *data){(void)n;config_set("accent",accents[INT(data)].key);ryui_settings_changed();ryui_feel(RYUI_FEEL_CLICK);}

static void build_accent(ryui_node *p,void *data){
	(void)data;int cur=theme_accent_index();
	ryui_section(p,_("Used across the shell and apps"));
	for(int i=0;i<NACCENTS;i++){
		char hex[12];snprintf(hex,sizeof(hex),"#%06X",accents[i].top);
		ryui_node *r=ryui_row(p,_(accents[i].name),hex);ryui_swatch(r,accents[i].top,accents[i].bottom);ryui_mark(r,i==cur);ryui_on(r,pick_accent,ARG(i));
	}
}
static void open_accent(ryui_node *n,void *data){(void)n;(void)data;push(_("Color accent"),build_accent,NULL);}

/* FONTSSSSSSSS */
static struct font_entry *fonts;
static int nfonts;

static int font_face(int from,const char *const *styles,int none){
	for(;*styles;styles++){
		for(int i=from;i<nfonts && !strcmp(fonts[i].family,fonts[from].family);i++){if(!strcasecmp(fonts[i].style,*styles)){return i;}}
	}
	return none;
}
static int font_regular(int from){static const char *const s[]={"Regular","Book","Roman","Normal","Medium",NULL};return font_face(from,s,from);}

static void pick_font(ryui_node *n,void *data){
	static const char *const light[]={"Light","ExtraLight","Extra Light","Thin",NULL};
	(void)n;int i=INT(data),r=i<0 ? -1 : font_regular(i);
	config_set("font",r<0 ? "" : fonts[r].path);config_set("font_light",r<0 ? "" : fonts[font_face(i,light,r)].path);
	ryui_settings_changed();ryui_feel(RYUI_FEEL_CLICK);
}

static void build_fonts(ryui_node *p,void *data){
	(void)data;char cur[FONT_PATH]="";bool found=false;
	if(!config_get("font",cur,sizeof(cur))){cur[0]=0;}
	for(int i=0;i<nfonts;i++){found|=!strcmp(fonts[i].path,cur);}
	ryui_section(p,_("Used across the shell and apps"));
	ryui_node *r=ryui_row(p,"Ubuntu",_("Default"));ryui_mark(r,!found);ryui_on(r,pick_font,ARG(-1));
	for(int i=0,k;i<nfonts;i=k){
		bool on=false;
		for(k=i;k<nfonts && !strcmp(fonts[k].family,fonts[i].family);k++){on|=!strcmp(fonts[k].path,cur);}
		r=ryui_row(p,fonts[i].family,NULL);ryui_mark(r,on);ryui_on(r,pick_font,ARG(i));
	}
	ryui_note(p,_("Fonts in ~/.local/share/fonts show up here"));
}
static void fonts_closed(ryui_node *p,void *data){(void)p;(void)data;fonts_scan_free(fonts,nfonts);fonts=NULL;nfonts=0;}
static void open_fonts(ryui_node *n,void *data){
	(void)n;(void)data;nfonts=fonts_scan(&fonts);
	ryui_node *p=ryui_page(_("Font"),false);
	ryui_page_build(p,build_fonts,NULL);ryui_page_closed(p,fonts_closed,NULL);ryui_push(p);
}

/* language: keyboards, their switch and the system language */
static void pick_kbd(ryui_node *n,void *data){(void)n;config_set("keyboard",kbds[INT(data)].conf);}
static void pick_switch(ryui_node *n,void *data){(void)n;config_set("layout_switch",switches[INT(data)].conf);}
static void pick_lang(ryui_node *n,void *data){(void)n;config_set("language",langs[INT(data)].conf);ryui_settings_changed();ryui_feel(RYUI_FEEL_CLICK);}
static void toggle_sticky(ryui_node *n,void *data){
	(void)n;(void)data;bool on=!setting_is("sticky_keys","on","on");
	config_set("sticky_keys",on ? "on" : "off");ryui_feel(on ? RYUI_FEEL_ON : RYUI_FEEL_OFF);
}

static int conf_pick(const char *key,int n,const char *(*conf)(int)){
	for(int i=0;i<n;i++){if(setting_is(key,"",conf(i))){return i;}}
	return 0;
}
static const char *kbd_conf(int i){return kbds[i].conf;}
static const char *switch_conf(int i){return switches[i].conf;}
static const char *lang_conf(int i){return langs[i].conf;}

static void flip_setting(ryui_node *n,void *data){
	(void)n;const char *key=data;
	if(!strcmp(key,"touch_vibra") && !setting_on("vibra",true)){return;}
	flip(key,setting_on(key,strcmp(key,"lock_auto")!=0 && strcmp(key,"mobile_data")!=0 && strcmp(key,"key_vibra")!=0));
}

static ryui_node *check_row(ryui_node *p,const char *title,const char *sub,const char *key,bool def){
	ryui_node *r=ryui_row(p,title,sub);ryui_check(r,setting_on(key,def));ryui_on(r,flip_setting,(void *)key);
	return r;
}

static void forget_done(int b){
	const char *base=getenv("XDG_DATA_HOME"),*home=getenv("HOME");char path[512];glob_t g;
	if(b!=1){return;}
	if(base && *base){snprintf(path,sizeof(path),"%s/yamashell/words-*",base);}
	else{snprintf(path,sizeof(path),"%s/.local/share/yamashell/words-*",home ? home : "/root");}
	if(!glob(path,0,NULL,&g)){for(size_t i=0;i<g.gl_pathc;i++){unlink(g.gl_pathv[i]);}globfree(&g);}
	ryui_feel(RYUI_FEEL_CONFIRM);
}
static void forget_words(ryui_node *n,void *data){
	(void)n;(void)data;const char *buttons[]={_("Cancel"),_("Forget")};
	ryui_alert(_("Forget learned words?"),_("The phone learned them from your typing and keeps them to itself."),buttons,2,forget_done);
}

static void build_keyboard(ryui_node *p,void *data){
	(void)data;int kbd=conf_pick("keyboard",NKBDS,kbd_conf),sw=conf_pick("layout_switch",NSWITCHES,switch_conf);
	ryui_section(p,_("Keyboard version"));
	for(int i=0;i<NKBDS;i++){ryui_node *r=ryui_row(p,_(kbds[i].title),_(kbds[i].sub));ryui_check(r,i==kbd);ryui_on(r,pick_kbd,ARG(i));}
	ryui_section(p,_("Switch language with"));
	for(int i=0;i<NSWITCHES;i++){
		ryui_node *r=ryui_row(p,_(switches[i].title),NULL);ryui_check(r,i==sw);ryui_on(r,pick_switch,ARG(i));
		if(!kbds[kbd].two){ryui_dim(r);}
	}
	if(!kbds[kbd].two){ryui_note(p,_("This keyboard has one language"));}
	ryui_section(p,_("Shift and Fn"));
	ryui_node *r=ryui_row(p,_("Sticky Shift and Fn"),_("Tap once for one key, twice to lock"));ryui_check(r,setting_is("sticky_keys","on","on"));ryui_on(r,toggle_sticky,NULL);
	ryui_section(p,_("Typing"));
	check_row(p,_("Repeat held keys"),_("In text, and up and down in lists"),"key_repeat",true);
	if(setting_on("key_repeat",true)){picker_row(p,P_DELAY);picker_row(p,P_RATE);}
	r=check_row(p,_("Vibrate on key press"),NULL,"key_vibra",false);
	if(!setting_on("vibra",true)){ryui_dim(r);}
	check_row(p,_("Answer key as Tab"),_("It still answers calls"),"answer_tab",true);
	ryui_section(p,_("Suggested words"));
	check_row(p,_("Suggest words"),setting_on("answer_tab",true) ? _("The answer key takes the first, again for the next") : _("Tap the one you mean"),"suggest",true);
	if(setting_on("suggest",true)){ryui_node *w=ryui_row(p,_("Forget learned words"),NULL);ryui_on(w,forget_words,NULL);}
	ryui_section(p,_("Keyboard light"));
	check_row(p,_("Light up while typing"),NULL,"keylight",true);
	if(setting_on("keylight",true)){picker_row(p,P_LIGHT);}
	ryui_section(p,_("One-touch keys"));
	picker_row(p,P_CONTACTS);picker_row(p,P_MESSAGES);
	ryui_note(p,_("Holding a key keeps its own action"));
}
static void open_keyboard(ryui_node *n,void *data){(void)n;(void)data;load_apps();push(_("Keyboard"),build_keyboard,NULL);}

static void build_language(ryui_node *p,void *data){
	(void)data;int cur=conf_pick("language",NLANGS,lang_conf);
	ryui_section(p,_("System language"));
	for(int i=0;i<NLANGS;i++){ryui_node *r=ryui_row(p,langs[i].title,langs[i].sub);ryui_mark(r,i==cur);ryui_on(r,pick_lang,ARG(i));}
}
static void open_language(ryui_node *n,void *data){(void)n;(void)data;push(_("Language"),build_language,NULL);}

static const struct{const char *title,*sub;uint32_t icon;ryui_fn open;}style_rows[]={
	{N_("Wallpapers"),N_("Home screen picture"),RYUI_I_WALLPAPER,open_walls},{N_("Color accent"),N_("Shell and app colors"),RYUI_I_PALETTE,open_accent},
	{N_("Font"),N_("Shell and app text"),RYUI_I_FONT,open_fonts},
},language_rows[2]={
	{N_("Keyboard"),N_("Layouts, typing, light"),RYUI_I_KEYBOARD,open_keyboard},{N_("Language"),N_("System language"),RYUI_I_LANGUAGE,open_language},
};

/* lock screen: setting the screen lock in a modal, the current one first, then the new one twice */
enum{LK_CURRENT,LK_NEW,LK_CONFIRM};
static int lk_step,lk_kind;
static char lk_first[64];
static const char *const lk_buttons[]={N_("Cancel"),N_("Next")};

static bool lk_done(int b,const char *entry);

static void lk_ask(int step){
	bool pin=(step==LK_CURRENT ? config_lock_kind() : lk_kind)==LOCK_PIN;
	const char *buttons[]={_(lk_buttons[0]),_(lk_buttons[1])};
	lk_step=step;
	if(step==LK_CURRENT){ryui_ask(pin ? _("Current PIN") : _("Current password"),_("Enter it to change the screen lock."),buttons,2,pin ? RYUI_PIN : RYUI_PASSWORD,pin ? PIN_MAX : 63,lk_done);}
	else if(step==LK_NEW){ryui_ask(pin ? _("New PIN") : _("New password"),pin ? _("4 or 5 digits.") : _("At least 4 characters."),buttons,2,pin ? RYUI_PIN : RYUI_PASSWORD,pin ? PIN_MAX : 63,lk_done);}
	else{ryui_ask(pin ? _("Repeat the PIN") : _("Repeat the password"),_("Once more, to be sure."),buttons,2,pin ? RYUI_PIN : RYUI_PASSWORD,pin ? PIN_MAX : 63,lk_done);}
}

static void lk_chosen(int b){
	if(b<0){return;}
	if(b==LOCK_NONE){config_lock_set(LOCK_NONE,NULL);ryui_feel(RYUI_FEEL_OFF);return;}
	lk_kind=b;lk_ask(LK_NEW);
}

static void lk_choose(void){
	/* TRANSLATORS: the screen lock choices: no lock, a PIN, a password */
	const char *buttons[]={_("None"),_("PIN"),_("Password")};
	ryui_alert(_("Screen lock"),_("How the phone unlocks after the lock screen"),buttons,3,lk_chosen);
}

static bool lk_done(int b,const char *entry){
	if(b!=1){memset(lk_first,0,sizeof(lk_first));return false;}
	bool pin=(lk_step==LK_CURRENT ? config_lock_kind() : lk_kind)==LOCK_PIN;
	size_t n=strlen(entry);
	if(lk_step==LK_CURRENT){
		if(!config_lock_check(entry)){ryui_ask_error(pin ? _("Wrong PIN") : _("Wrong password"));return true;}
		lk_choose();
		return true;
	}
	if(lk_step==LK_NEW){
		if(pin && (n<PIN_MIN || n>PIN_MAX)){ryui_ask_error(_("Use 4 or 5 digits"));return true;}
		if(!pin && n<4){ryui_ask_error(_("Use at least 4 characters"));return true;}
		snprintf(lk_first,sizeof(lk_first),"%s",entry);lk_ask(LK_CONFIRM);
		return true;
	}
	if(strcmp(entry,lk_first)){memset(lk_first,0,sizeof(lk_first));lk_ask(LK_NEW);ryui_ask_error(_("They don't match, start again"));return true;}
	memset(lk_first,0,sizeof(lk_first));
	if(!config_lock_set(lk_kind,entry)){ryui_ask_error(_("Could not save it"));return true;}
	ryui_feel(RYUI_FEEL_CONFIRM);
	return false;
}

static void lk_start(ryui_node *n,void *data){
	(void)n;(void)data;
	if(config_lock_kind()!=LOCK_NONE){lk_ask(LK_CURRENT);}
	else{lk_choose();}
}

static const char *lk_value(void){int k=config_lock_kind();return k==LOCK_PIN ? _("PIN") : k==LOCK_PASSWORD ? _("Password") : _("None, swipe to unlock");}

static void aod_answer(int b){if(b==1){config_set("aod","1");ryui_feel(RYUI_FEEL_ON);}}

static void aod_toggle(ryui_node *n,void *data){
	(void)n;(void)data;
	const char *buttons[]={_("Cancel"),_("Turn on")};
	if(config_aod()){config_set("aod","0");ryui_feel(RYUI_FEEL_OFF);}
	else if(is_e6){ryui_alert(_("Always-on display"),_("The E6 has an LCD: its backlight stays on to show the clock, so the battery runs down much faster while the screen is off."),buttons,2,aod_answer);}
	else{aod_answer(1);}
}

static void build_lock(ryui_node *p){
	ryui_space(p);
	ryui_node *r=ryui_row(p,_("Always-on display"),_("The clock on a dark screen when it is off"));ryui_check(r,config_aod());ryui_on(r,aod_toggle,NULL);
	if(is_e6){ryui_note(p,_("The E6's LCD keeps its backlight on for it"));}
	ryui_on(ryui_row(p,_("Screen lock"),lk_value()),lk_start,NULL);
	if(config_lock_kind()==LOCK_PIN){
		check_row(p,_("Touch keypad"),_("Digits on the screen under the lock screen"),"lock_keypad",true);
		check_row(p,_("Unlock without OK"),_("As soon as the last digit is in"),"lock_auto",false);
	}
}

/* apps and about */
static void launch(ryui_node *n,void *data){
	(void)n;(void)data;
	if(fork()==0){setsid();execl("/bin/sh","sh","-c",apps[detail].exec,(char *)NULL);_exit(127);}
}

static void build_detail(ryui_node *p,void *data){
	(void)data;const struct app *a=&apps[detail];
	ryui_hero(p,RYUI_SMALL,detail_icon,RYUI_I_APPS,a->name,detail_pkg[0] ? detail_pkg : _("Program file"),NULL);
	ryui_node *bar=ryui_buttons(p);
	ryui_on(ryui_button(bar,RYUI_I_OPEN,_("Open"),RYUI_PRIMARY),launch,NULL);
	ryui_disable(ryui_button(bar,RYUI_I_DELETE,_("Uninstall"),RYUI_NORMAL));
	ryui_icon(ryui_row(p,_("Storage"),detail_size),RYUI_I_STORAGE);
	ryui_node *c=ryui_row(p,_("Command"),a->exec);ryui_icon(c,RYUI_I_CODE);ryui_wrap(c);
}

static void detail_closed(ryui_node *p,void *data){(void)p;(void)data;ryui_forget(detail_icon);free(detail_icon);detail_icon=NULL;detail=-1;}

static void open_detail(ryui_node *n,void *data){
	(void)n;long long size;
	detail=INT(data);
	ryui_forget(detail_icon);free(detail_icon);detail_icon=icon_load(apps[detail].icon_name,ryui_picture_px(RYUI_SMALL));
	if((size=sysinfo_app_size(apps[detail].exec,detail_pkg,sizeof(detail_pkg)))<0){snprintf(detail_size,sizeof(detail_size),_("Unknown"));}
	else{sysinfo_size(size,detail_size,sizeof(detail_size));}
	ryui_node *p=ryui_page(_("App info"),false);
	ryui_page_build(p,build_detail,NULL);ryui_page_closed(p,detail_closed,NULL);
	ryui_push(p);
}

static void build_dev(ryui_node *p,void *data){(void)data;ryui_canvas(p,-dev_height(caps().width),dev_draw);}
static void dev_closed(ryui_node *p,void *data){(void)p;(void)data;dev_close();}
static void open_dev(ryui_node *n,void *data){
	(void)n;(void)data;dev_open();
	ryui_node *p=ryui_page(_("Developer menu"),false);
	ryui_page_build(p,build_dev,NULL);ryui_page_step(p,dev_step);ryui_page_closed(p,dev_closed,NULL);
	ryui_push(p);
}

static void build_battery(ryui_node *p){
	struct info rows[8];int n=sysinfo_battery(rows,8);
	for(int i=0;i<n;i++){
		ryui_node *r=ryui_row(p,rows[i].label,rows[i].value);ryui_icon(r,rows[i].icon);
		if(rows[i].bar>=0){ryui_meter(r,rows[i].bar);}
	}
}

static void build_about(ryui_node *p){
	ryui_hero(p,RYUI_LARGE,device,RYUI_I_INFO,model,"rapuyama-linux",release);
	for(int i=0;i<ninfos;i++){
		ryui_node *r=ryui_row(p,infos[i].label,infos[i].value);ryui_icon(r,infos[i].icon);ryui_wrap(r);
		if(infos[i].bar>=0){ryui_meter(r,infos[i].bar);}
	}
	ryui_node *r=ryui_row(p,_("Developer menu"),_("Live sensor readings"));ryui_icon(r,RYUI_I_DEVELOPER);ryui_chevron(r);ryui_on(r,open_dev,NULL);
}

/* SIM: the modem, mobile data and the access point */
static void first_line(const char *path,char *buf,size_t n){
	FILE *f=fopen(path,"r");buf[0]=0;
	if(f){if(!fgets(buf,n,f)){buf[0]=0;}fclose(f);buf[strcspn(buf,"\n")]=0;}
}

static const char *data_text(char *buf,size_t n){
	char v[64];first_line("/run/rapuyama-modem/data",v,sizeof(v));
	/* TRANSLATORS: %s is the network or connection name the modem reports */
	if(!strncmp(v,"connected ",10)){snprintf(buf,n,_("Connected, %s"),v+10);}
	else if(!strcmp(v,"connecting")){snprintf(buf,n,_("Connecting..."));}
	else if(!strcmp(v,"waiting")){snprintf(buf,n,_("Waiting for the network..."));}
	else if(!strncmp(v,"retry ",6)){snprintf(buf,n,_("No connection, retrying in %s s"),v+6);}
	else if(!strcmp(v,"failed")){snprintf(buf,n,_("Stopped after an error"));}
	else{snprintf(buf,n,_("Internet over the cellular network"));}
	return buf;
}

/* status ready/failed, and why in failed */
static const char *modem_text(char *buf,size_t n){
	char status[32],why[32];
	first_line("/run/rapuyama-modem/status",status,sizeof(status));
	first_line("/run/rapuyama-modem/failed",why,sizeof(why));
	if(!strcmp(status,"failed") && !strcmp(why,"dsp")){snprintf(buf,n,_("Not started: DSP not ready, restart the phone"));}
	else if(!strcmp(status,"failed")){snprintf(buf,n,_("Stopped after an error"));}
	else{snprintf(buf,n,_("Enable the modem when the phone starts"));}
	return buf;
}

static bool apn_char(const char *s){for(;*s;s++){if(!isalnum((unsigned char)*s) && *s!='.' && *s!='-' && *s!='_'){return false;}}return true;}
static void apn_done(ryui_node *n,void *data){(void)n;(void)data;config_set("apn",apn);}

static void build_sim(ryui_node *p,void *data){
	(void)data;char state[192];
	check_row(p,_("Modem on startup"),modem_text(state,sizeof(state)),"modem_autostart",true);
	check_row(p,_("Mobile data"),data_text(state,sizeof(state)),"mobile_data",false);
	ryui_on(ryui_field(p,_("Access point"),apn,sizeof(apn),_("Automatic, from the operator list"),apn_char),apn_done,NULL);
}

static void open_sim(ryui_node *n,void *data){
	(void)n;(void)data;
	if(!config_get("apn",apn,sizeof(apn))){apn[0]=0;}
	ryui_node *p=ryui_page(_("SIM"),false);
	ryui_page_build(p,build_sim,NULL);ryui_page_poll(p,1000);
	ryui_push(p);
}

/* a section's page */
static void build_section(ryui_node *p,void *data){
	const struct section *s=&sections[INT(data)];
	if(s->kind==K_STYLE || s->kind==K_LANGUAGE){
		bool style=s->kind==K_STYLE;
		for(int i=0;i<(style ? 3 : 2);i++){
			ryui_node *r=ryui_row(p,_(style ? style_rows[i].title : language_rows[i].title),_(style ? style_rows[i].sub : language_rows[i].sub));
			ryui_icon(r,style ? style_rows[i].icon : language_rows[i].icon);ryui_on(r,style ? style_rows[i].open : language_rows[i].open,NULL);
		}
		return;
	}
	if(s->kind==K_APPS){
		char buf[64];snprintf(buf,sizeof(buf),P_("%d app","%d apps",(unsigned long)napps),napps);
		ryui_section(p,buf);
		for(int i=0;i<napps;i++){ryui_on(app_row(p,i),open_detail,ARG(i));}
		return;
	}
	if(s->kind==K_ABOUT){build_about(p);return;}
	if(s->kind==K_LOCK){build_lock(p);return;}
	if(s->kind==K_BATTERY){build_battery(p);return;}
	if(s->level>=0){level(p,s->level,s->icon);}
	if(s->kind==K_DISPLAY){picker_row(p,P_DIM);picker_row(p,P_SLEEP);picker_row(p,P_SIZE);return;}
	if(s->kind==K_SOUND){
		for(int i=0;i<NSOUND_LEVELS;i++){level(p,sound_levels[i].level,sound_levels[i].icon);}
		check_row(p,_("Vibration"),_("Calls and notifications"),"vibra",true);
		ryui_node *r=check_row(p,_("Touch vibration"),_("Clicks and textures as you touch and drag"),"touch_vibra",true);
		if(!setting_on("vibra",true)){ryui_dim(r);}
		return;
	}
	for(int i=0;i<4 && s->rows[i].title;i++){
		if(INT(data)==0 && i==0 && wlan_present()){char buf[96];ryui_node *r=ryui_row(p,_("Wi-Fi"),wlan_text(buf,sizeof(buf)));ryui_icon(r,s->rows[i].icon);ryui_on(r,wlan_open,NULL);continue;}
		if(INT(data)==0 && i==1 && bt_present()){char buf[96];ryui_node *r=ryui_row(p,_("Bluetooth"),bt_text(buf,sizeof(buf)));ryui_icon(r,s->rows[i].icon);ryui_on(r,bt_open,NULL);continue;}
		if(INT(data)==0 && i==2){ryui_node *r=ryui_row(p,_("SIM"),_("Modem and startup"));ryui_icon(r,s->rows[i].icon);ryui_on(r,open_sim,NULL);continue;}
		ryui_node *r=ryui_row(p,_(s->rows[i].title),_("Not available yet"));ryui_icon(r,s->rows[i].icon);ryui_dim(r);
	}
	if(s->level<0 && !s->rows[0].title){ryui_empty(p,s->icon,_("Nothing here yet"));}
}

/* read again on every visit: apps get installed, the battery drains */
static void open_section(ryui_node *n,void *data){
	(void)n;int i=INT(data);
	if(sections[i].kind==K_APPS){load_apps();}
	if(sections[i].kind==K_ABOUT){
		ninfos=sysinfo_read(infos,INFOS);
		sysinfo_model(model,sizeof(model));sysinfo_release(release,sizeof(release));
		if(!device){char name[64];snprintf(name,sizeof(name),"yamashell-device-%s",config_device());device=icon_load(name,ryui_picture_px(RYUI_LARGE));}
	}
	ryui_node *p=ryui_page(_(sections[i].title),false);ryui_page_build(p,build_section,data);
	if(sections[i].kind==K_BATTERY || i==0){ryui_page_poll(p,1000);}
	ryui_push(p);
}

static void build_root(ryui_node *p,void *data){
	(void)data;
	for(int i=0;i<NSECTIONS;i++){ryui_node *r=ryui_row(p,_(sections[i].title),_(sections[i].sub));ryui_icon(r,sections[i].icon);ryui_on(r,open_section,ARG(i));}
}

/* the page named on the command line, over the list */
static void open_first(void *data){
	const char *name=data;
	for(int i=0;i<NSECTIONS;i++){
		if(!strcmp(name,"wlan") && i==0){open_section(NULL,ARG(i));wlan_open(NULL,NULL);}
		if(!strcmp(name,"bluetooth") && i==0){open_section(NULL,ARG(i));bt_open(NULL,NULL);}
		if(!strcmp(name,"display") && sections[i].kind==K_DISPLAY){open_section(NULL,ARG(i));}
		if(!strcmp(name,"aod") && sections[i].kind==K_LOCK){open_section(NULL,ARG(i));if(!config_aod()){aod_toggle(NULL,NULL);}}
	}
}

int main(int argc,char **argv){
	signal(SIGCHLD,SIG_IGN); /* launched apps are never waited for */
	ryui_translations("yamashell",NULL);
	is_e6=!strcmp(config_device(),"e6");
	ryui_node *root=ryui_page(_("Settings"),true);
	ryui_page_build(root,build_root,NULL);
	if(argc==2){ryui_post(open_first,argv[1]);}
	int ret=ryui_run(_("Settings"),"yamashell-settings",root);
	dev_close();
	if(reopen){execl("/proc/self/exe","yamashell-settings","display",(char *)NULL);}
	return ret;
}
