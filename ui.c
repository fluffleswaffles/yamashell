// SPDX-License-Identifier: GPL-2.0-only
/* This is a symbian+android style-shell. daily reminder: emmgee can suck a fart.
  * home screen, app menu, notification shade and edge gestures. Every layer is
  * one VBO rebuilt only when its content changes. Animation only mobed a layer
  * with a uniform so nothing crosses the bus per frame (except commands). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <signal.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <sys/inotify.h>
#include <linux/input.h>
#include "ui.h"
#include "config.h"
#include "haptics.h"

float ui_scale=1;
int ui_w=640,ui_h=480;

static bool running(struct app *a){return a->pid>0 && kill(a->pid,0)==0;}
/* the app's own icon, or its first letter on a tile when it has none */
void app_icon(struct ui *u,struct layer *l,float x,float y,int i){
	struct app *a=&u->apps[i];
	int page,cell;
	if(a->icon && icon_cell(u,a,&page,&cell)){quad_icon(l,page,cell,0,phys(ICON),x,y,1);}
	else{
		/* a color from the name, the same every time */
		uint32_t h=2166136261u;
		for(const char *p=a->name;*p;p++){h=(h^(unsigned char)*p)*16777619u;}
		ry_target(u,l);
		ry_fill(x+4,y+4,ICON-8,ICON-8,14,0x404040|(h&0x3f3f3f)<<1,0x202020|(h&0x3f3f3f),1);
		char first[8]={0};const char *p=a->name;utf8(&p);memcpy(first,a->name,(size_t)(p-a->name));
		ry_text(F_TEXT,x+ICON/2.f,y+ICON/2.f+11,first,30,C_WHITE,1,1);
	}
	if(running(a)){ry_target(u,l);ry_fill(x+ICON/2.f-3,y+ICON+4,6,6,3,C_WHITE,C_WHITE,.9f);}
}

void app_cell(struct ui *u,struct layer *l,int layer,int i,float x,float y,float w){
	ry_target(u,l);ry_label_tint(RY_T_SUB,x+w/2,y+8+ICON+28,w-10,u->apps[i].name,1,C_WHITE,1);
	item(u,layer,A_LAUNCH,i,x+2,y,w-4,ICON+40);
}

/* layer contents */
static uint64_t layer_hash(const struct layer *l){
	const unsigned char *p=(const unsigned char *)l->v;
	size_t bytes=sizeof(*l->v)*(size_t)l->n;
	uint64_t h=1469598103934665603ULL;
	for(size_t i=0;i<bytes;i++){h=(h^p[i])*1099511628211ULL;}
	return h;
}
static void upload_layer(struct layer *l){
	layer_boxes(l);
	uint64_t h=layer_hash(l);
	if(l->valid && l->vbo && l->drawn==l->n && l->hash==h){return;}
	if(!l->vbo){glGenBuffers(1,&l->vbo);}
	glBindBuffer(GL_ARRAY_BUFFER,l->vbo);
	glBufferData(GL_ARRAY_BUFFER,(GLsizeiptr)(sizeof(*l->v)*l->n),l->v,GL_STATIC_DRAW);
	l->drawn=l->n;l->hash=h;l->valid=true;
}
static void build_status_only(struct ui *u){
	time_t now=time(NULL);struct tm tm;localtime_r(&now,&tm);
	char hm[8];strftime(hm,sizeof(hm),"%H:%M",&tm);
	u->layers[L_STATUS].n=0;
	status_bar(u,hm);
	upload_layer(&u->layers[L_STATUS]);
	glBindBuffer(GL_ARRAY_BUFFER,0);
	ui_atlas_upload(u);
	u->status_dirty=false;
}

static int match(const char *name,const char *q){
	size_t n=strlen(q);
	if(!n || !strncasecmp(name,q,n)){return 3;}
	for(const char *p=name+1;*p;p++){if((p[-1]==' ' || p[-1]=='-') && !strncasecmp(p,q,n)){return 2;}}
	return strcasestr(name,q) ? 1 : 0;
}

static void build(struct ui *u){
	struct layer *home=&u->layers[L_HOME],*dock=&u->layers[L_DOCK],*menu=&u->layers[L_MENU];
	for(int i=0;i<L_COUNT;i++){u->layers[i].n=0;}
	u->nitems=0;
	time_t now=time(NULL);struct tm tm;localtime_r(&now,&tm);
	char buf[96],hm[8];
	strftime(hm,sizeof(hm),"%H:%M",&tm);

	status_bar(u,hm);

	/* TRANSLATORS: the lock screen's date: weekday, day of the month, month ("Thursday, 10 December") */
	snprintf(buf,sizeof(buf),_("%1$s, %2$d %3$s"),i18n_weekday(tm.tm_wday,false),tm.tm_mday,i18n_month(tm.tm_mon));
	desk_build(u,home,dock,hm);
	item(u,L_DOCK,A_MENU,0,ui_w/2.f-80,ui_h-BOTTOM,160,BOTTOM);

	/* app menu: every installed app. the sheet reaches past the screen so the spring overshoot never shows a gap */
	float sw=fminf(ui_w-32,520),sx=(ui_w-sw)/2,sy=STATUS+14;
	ry_target(u,menu);
	ry_shape(sx,sy,sw,SEARCH_H,RY_RADIUS,B_GLASS,false,1);
	ry_icon(sx+24,sy+SEARCH_H/2.f,I_SEARCH,22,C_WHITE,.7f);
	if(u->query[0]){
		float w=ry_label_tint(RY_T_LEAD,sx+46,sy+SEARCH_H/2.f+6,sw-100,u->query,0,C_WHITE,1);
		ry_caret(sx+48+w,sy+10,SEARCH_H-20,1);
		ry_icon(sx+sw-22,sy+SEARCH_H/2.f,I_CLEAR,20,C_WHITE,.7f);
		item(u,L_MENU,A_CLEAR,0,sx+sw-48,sy,48,SEARCH_H);
	}
	else{ry_label_fit(RY_T_LEAD,sx+46,sy+SEARCH_H/2.f+6,sw-60,_("Type to search apps"),0,.75f);}
	int cols=(int)(ui_w/(ui_w>ui_h ? 105.f : 90.f));if(cols<3){cols=3;}
	int order[256],n=0;
	for(int best=3;best>0;best--){for(int i=0;i<u->napps && n<256;i++){if(match(u->apps[i].name,u->query)==best){order[n++]=i;}}}
	float mc=(float)ui_w/cols,row=ICON+52;
	for(int k=0;k<n;k++){app_icon(u,&u->layers[L_APPS],mc*(k%cols)+(mc-ICON)/2,MENU_TOP+(k/cols)*row+8,order[k]);}
	for(int k=0;k<n;k++){app_cell(u,&u->layers[L_APPS],L_APPS,order[k],mc*(k%cols),MENU_TOP+(k/cols)*row,mc);}
	u->apps_scroll.max=fmaxf(0,MENU_TOP+(n+cols-1)/cols*row+16-ui_h);

	ry_target(u,menu);
	if(!u->napps){ry_label_fit(RY_T_LEAD,ui_w/2.f,ui_h/2.f,ui_w-32,_("No apps installed"),1,1);}
	/* TRANSLATORS: %s is what was typed in the app menu's search field */
	else if(!n){snprintf(buf,sizeof(buf),_("No apps match \xe2\x80\x9c%.40s\xe2\x80\x9d"),u->query);ry_label_fit(RY_T_LEAD,ui_w/2.f,MENU_TOP+40,ui_w-32,buf,1,1);}

	shade_build(u);
	if(u->locked){lock_build(u,hm,buf,tm.tm_min);}

	for(int i=0;i<L_COUNT;i++){upload_layer(&u->layers[i]);}

	glBindBuffer(GL_ARRAY_BUFFER,0);
	ui_atlas_upload(u);

	u->last_minute=tm.tm_hour*60+tm.tm_min;
	u->dirty=false;u->status_dirty=false;
}

static void go_home(struct server *s){
	struct ui *u=s->ui;
	u->home=true;spring_to(&u->menu,0);spring_to(&u->shade,0);spring_to(&u->tasks,0);u->focus=-1;
	/* the window shrinks into the home handle */
	u->zoom_x=ui_w/2.f;u->zoom_y=(float)ui_h;spring_to(&u->app,0);
	input_focus(s,NULL);
	u->home_at=milliseconds();wl_event_source_timer_update(u->park,PARK_MS+1);
	schedule_repaint(s,true);
}

static int park_fire(void *data){schedule_repaint(data,true);return 0;}

static void show_app(struct server *s,struct surface *v){
	struct ui *u=s->ui;
	/* from home the window grows out of what was tapped, or the middle */
	if(u->app.x<.5f && !u->zoom_from){u->zoom_x=ui_w/2.f;u->zoom_y=ui_h/2.f;}
	u->zoom_from=false;
	u->home=false;spring_to(&u->menu,0);spring_to(&u->shade,0);spring_to(&u->tasks,0);spring_to(&u->app,1);
	if(v){surface_suspend(v,false);surface_focus(v);}
	schedule_repaint(s,true);
}

void ui_window_mapped(struct server *s,struct surface *v){
	if(s->ui){show_app(s,v);}
}

static void launch(struct server *s,int i){
	struct ui *u=s->ui;struct surface *v;
	if(running(&u->apps[i])){
		wl_list_for_each(v,&s->surfaces,link){
			if(v->parent || !v->xdg || !surface_visible(v)){continue;}
			if(window_pid(v)==u->apps[i].pid){show_app(s,v);return;}
		}
	}
	pid_t pid=fork();
	if(pid==0){
		/* the event loop blocks SIGCHLD/SIGTERM/SIGINT for signalfd; apps must not inherit that or compositor nice */
		setpriority(PRIO_PROCESS,0,0);
		sigset_t none;sigemptyset(&none);sigprocmask(SIG_SETMASK,&none,NULL);
		setsid();execl("/bin/sh","sh","-c",u->apps[i].exec,(char *)NULL);_exit(127);
	}
	if(pid>0){u->apps[i].pid=pid;u->dirty=true;}
	spring_to(&u->menu,0);schedule_repaint(s,true);
}

void ui_launch(struct server *s,int app,const char *arg){
	struct ui *u=s->ui;
	if(!arg){launch(s,app);return;}

	if(running(&u->apps[app])){kill(u->apps[app].pid,SIGTERM);}
	char *exec=u->apps[app].exec,cmd[300];snprintf(cmd,sizeof(cmd),"%s %s",exec,arg);
	u->apps[app].exec=cmd;u->apps[app].pid=0;launch(s,app);u->apps[app].exec=exec;
}

static int one_touch(struct ui *u,const char *conf){
	char exec[512];
	if(!config_get(conf,exec,sizeof(exec)) || !exec[0]){return -1;}
	for(int i=0;i<u->napps;i++){if(u->apps[i].exec && !strcmp(u->apps[i].exec,exec)){return i;}}
	return -1;
}

static int reap(int sig,void *data){
	struct server *s=data;struct ui *u=s->ui;
	(void)sig;
	pid_t pid;
	while((pid=waitpid(-1,NULL,WNOHANG))>0){
		if(u->ring_pid==pid){u->ring_pid=0;}
		if(u->call_pid==pid){u->call_pid=0;u->call_answered=false;u->dirty=true;}
		for(int i=0;i<u->napps;i++){if(u->apps[i].pid==pid){u->apps[i].pid=0;u->dirty=true;}}
	}
	if(u->dirty){schedule_repaint(s,true);}
	return 0;
}

static void load_apps(struct ui *u){
	u->napps=apps_load(&u->apps,phys(ICON));u->terminal=-1;
	for(int i=0;i<u->napps;i++){u->apps[i].slot=0;if(u->apps[i].terminal && u->terminal<0){u->terminal=i;}}
	fprintf(stderr,"yamashell: %d apps\n",u->napps);
}

static void set_scale(struct server *s){
	struct ui *u=s->ui;
	ui_scale=config_scale();ui_w=(int)ceilf(screen_w/ui_scale);ui_h=(int)ceilf(screen_h/ui_scale);
	glUseProgram(u->program);
	glUniform2f(u->px,2*ui_scale/screen_w,2*ui_scale/screen_h);glUniform1f(u->sc,ui_scale);
	glUseProgram(s->program);
	surface_inset(s,phys(STATUS));
}

static void rescale(struct server *s){
	struct ui *u=s->ui;
	set_scale(s);
	ui_glyphs_reset(u);pages_drop(u);
	for(int i=0;i<u->napps;i++){struct app *a=&u->apps[i];free(a->icon);a->icon=a->icon_name ? icon_load(a->icon_name,phys(ICON)) : NULL;}
	page_ready(u,0);
	u->dirty=true;
	schedule_repaint(s,true);
}

/* settings saved by another process */
static int conf_changed(int fd,uint32_t mask,void *data){
	struct server *s=data;struct ui *u=s->ui;char buf[4096],w[300]="";
	(void)mask;
	while(read(fd,buf,sizeof(buf))>0){}
	if(u->gesture!=G_SLIDER){for(int k=0;k<=LEVEL_VOLUME;k++){u->shade_levels[k]=level_get(k);}}
	schedule_repaint(s,true);
	alarm_reload(s);
	uint64_t h=config_hash(level_keys,LEVEL_VOLUME+1);
	if(h==u->conf_hash){return 0;}
	u->conf_hash=h;
	config_get("wallpaper",w,sizeof(w));
	if(strcmp(w,u->wall_conf)){snprintf(u->wall_conf,sizeof(u->wall_conf),"%s",w);wallpaper(u);schedule_repaint(s,true);}
	char lang[16];snprintf(lang,sizeof(lang),"%s",i18n_language());
	theme_load();i18n_load();u->dirty=true;
	if(fonts_load(&u->fonts)){ui_glyphs_reset(u);}
	if(strcmp(lang,i18n_language())){apps_rename(u->apps,u->napps);}u->status_dirty=true;
	if(config_scale()!=ui_scale){rescale(s);}
	input_keymap(s);
	power_settings(s);
	haptics_reload();
	return 0;
}

static int clock_tick(void *data){
	struct server *s=data;struct ui *u=s->ui;
	time_t now=time(NULL);struct tm tm;localtime_r(&now,&tm);
	if(tm.tm_hour*60+tm.tm_min!=u->last_minute){u->dirty=true;schedule_repaint(s,true);}
	struct timespec ts;clock_gettime(CLOCK_REALTIME,&ts);
	wl_event_source_timer_update(u->clock,(int)(60000-(tm.tm_sec*1000+ts.tv_nsec/1000000))+20);
	return 0;
}

static int active_layer(struct ui *u){
	if(u->locked){return -1;}
	if(is_open(&u->shade)){return L_SHADE;}
	if(is_open(&u->menu)){return L_MENU;}
	return u->home ? L_HOME : -1;
}

static void layer_offset(struct ui *u,int l,float *x,float *y){
	*x=0;*y=0;
	if(l==L_HOME){*x=-u->page.x*ui_w;}
	if(l==L_TILES){*x=-u->tile_page.x*ui_w;}
	if(owner(l)==L_SHADE){*y=-(1-u->shade.x)*ui_h;}
	if(owner(l)==L_MENU){*y=(1-u->menu.x)*ui_h;}
	if(l==L_APPS){*y-=u->apps_scroll.x;}
	if(l==L_NOTES){*y-=u->notes_scroll.x;}
}

static bool item_shown(struct ui *u,struct item *it,float x,float y){
	if(it->layer==L_HOME || it->layer==L_TILES){return x+it->w>1 && x<ui_w-1;}
	if(it->layer==L_APPS){return y+it->h>MENU_TOP-6;}
	if(it->layer==L_NOTES){return y+it->h>u->list_top && y<u->list_bottom;}
	return true;
}

static void reveal(struct ui *u){
	struct item *it=&u->items[u->focus];
	struct scroll *sc=it->layer==L_APPS ? &u->apps_scroll : it->layer==L_NOTES ? &u->notes_scroll : NULL;
	if(!sc){return;}
	float top=it->layer==L_APPS ? MENU_TOP : u->list_top,bottom=it->layer==L_APPS ? ui_h-16 : u->list_bottom;
	if(it->y-sc->x<top){sc->x=it->y-top;}
	else if(it->y+it->h-sc->x>bottom){sc->x=it->y+it->h-bottom;}
	sc->x=clampf(sc->x,0,sc->max);sc->v=0;
}

static void back(struct server *s){
	struct ui *u=s->ui;
	if(is_open(&u->shade)){spring_to(&u->shade,0);}
	else if(is_open(&u->tasks)){spring_to(&u->tasks,0);}
	else if(is_open(&u->menu)){spring_to(&u->menu,0);}
	/* inside an app back is Esc, the usual linux cancel */
	else if(!u->home){input_key_tap(s,KEY_ESC);}
	schedule_repaint(s,true);
}

static void open_menu(struct server *s,bool on){
	struct ui *u=s->ui;
	if(on && !u->home){u->home=true;input_focus(s,NULL);}
	spring_to(&u->menu,on ? 1 : 0);spring_to(&u->shade,0);spring_to(&u->tasks,0);u->focus=-1;
	schedule_repaint(s,true);
}

static void activate(struct server *s,struct item *it){
	struct ui *u=s->ui;
	if(it->act==A_TOGGLE && (it->arg>=T_DATA || (it->arg<=T_BT && !toggles[it->arg].na))){tiles_activate(s,it->arg);return;}
	if(it->act==A_EDIT){haptics_play(HAPTIC_CLICK);tiles_edit(s,true);return;}
	if(it->act==A_LAUNCH){
		float ox,oy;layer_offset(u,it->layer,&ox,&oy);
		u->zoom_x=it->x+ox+it->w/2;u->zoom_y=it->y+oy+ICON/2.f+8;u->zoom_from=true;
		launch(s,it->arg);
	}
	else if(it->act==A_MENU){open_menu(s,true);}
	else if(it->act==A_CLEAR){u->query[0]=0;u->focus=-1;u->dirty=true;haptics_play(HAPTIC_TICK);}
	else if(it->act==A_CLOSE){spring_to(&u->shade,0);}
	else if(it->act==A_NOTE){const struct note *n;if(it->arg<notify_list(&n)){haptics_play(HAPTIC_CLICK);swipe_start(u,n[it->arg].id);swipe_away(u,1);}}
	else if(it->act==A_SLIDER){}
	else if(it->act==A_TOGGLE && !toggles[it->arg].na){haptics_play(toggles[it->arg].on ? HAPTIC_OFF : HAPTIC_ON);}
	if(it->act==A_TOGGLE && it->arg==T_TORCH && !toggles[T_TORCH].na){shade_torch(s,!toggles[T_TORCH].on);}
	else if(it->act==A_TOGGLE && it->arg==T_SILENT){shade_sound_mode(s,(sound_mode()+1)%3);}
	else if(it->act==A_TOGGLE && !toggles[it->arg].na){toggles[it->arg].on=!toggles[it->arg].on;u->dirty=true;}
	schedule_repaint(s,true);
}

static struct item *item_at(struct ui *u,double x,double y){
	int l=active_layer(u);
	for(int i=0;i<u->nitems;i++){
		struct item *it=&u->items[i];float ox,oy;layer_offset(u,it->layer,&ox,&oy);
		if(owner(it->layer)==l && item_shown(u,it,it->x+ox,it->y+oy) && x>=it->x+ox && y>=it->y+oy && x<it->x+ox+it->w && y<it->y+oy+it->h){return it;}
	}
	return NULL;
}

/* keys. home, messages, end, d-pad (only when the sheell has focus) */
/* long presses: home (running apps), messages (shade), end (close app) */
static int hold_fire(void *data){
	struct server *s=data;struct ui *u=s->ui;int key=u->held_key;
	u->held_key=0;
	if(key==KEY_HOMEPAGE){open_tasks(s,!is_open(&u->tasks));}
	else if(key==KEY_MESSENGER){open_shade(s,!is_open(&u->shade));}
	else if(key==KEY_HANGUP_PHONE && is_open(&u->tasks)){task_dismiss(s,u->task_focus);}
	else if(key==KEY_OK || key==KEY_ENTER){desk_key_hold(s);}
	else if(key==KEY_HANGUP_PHONE && !u->home){struct surface *v=top_window(s);if(v){close_windows(s,window_pid(v));}}
	return 0;
}

static void move_focus(struct ui *u,int dx,int dy,struct server *s){
	int l=active_layer(u),best=-1;float bd=1e9f;
	if(l<0){return;}
	if(u->focus<0 || owner(u->items[u->focus].layer)!=l){
		if(l==L_HOME && dy<0){open_shade(s,true);}
		else{for(int i=0;i<u->nitems;i++){if(owner(u->items[i].layer)==l){u->focus=i;reveal(u);break;}}}
		schedule_repaint(s,true);
		return;
	}

	struct item *a=&u->items[u->focus];float ox,oy,by;layer_offset(u,a->layer,&ox,&oy);
	float ax=a->x+ox+a->w/2,ay=a->y+oy+a->h/2;
	for(int i=0;i<u->nitems;i++){
		struct item *b=&u->items[i];
		float bx;
		if(i==u->focus || owner(b->layer)!=l || (a->layer==L_TILES && dx && b->layer!=L_TILES)){continue;}
		layer_offset(u,b->layer,&bx,&by);
		if(!item_shown(u,b,b->x+bx,b->y+by)){continue;}
		float vx=b->x+bx+b->w/2-ax,vy=b->y+by+b->h/2-ay,along=dx ? vx*dx : vy*dy;
		if(along<=4){continue;}
		float d=along+(dx ? fabsf(vy) : fabsf(vx))*2.2f;
		if(d<bd){bd=d;best=i;}
	}

	if(best>=0){u->focus=best;reveal(u);}
	else if(a->layer==L_TILES && dx){
		int p=(int)lroundf(u->tile_page.to)+dx;
		if(p>=0 && p<tiles_pages(u)){
			tiles_turn(u,dx);
			for(int i=0;i<u->nitems;i++){
				struct item *b=&u->items[i];
				if(b->layer!=L_TILES || (int)floorf((b->x+b->w/2)/ui_w)!=p){continue;}
				if(best<0 || (dx>0 ? b->x<u->items[best].x : b->x>u->items[best].x)){best=i;}
			}
			if(best>=0){u->focus=best;}
		}
	}
	else if(l==L_HOME && dx){desk_turn(u,dx);u->focus=-1;}
	else if(l==L_HOME && dy<0){open_shade(s,true);}
	else if(l==L_SHADE && dy>0){open_shade(s,false);}
	schedule_repaint(s,true);
}

void ui_language(struct server *s){
	struct ui *u=s->ui;
	if(!u){return;}
	input_language(s,u->lang,sizeof(u->lang));suggest_language(s);
	u->status_dirty=true;schedule_repaint(s,true);
}

static bool search_key(struct server *s,uint32_t key){
	struct ui *u=s->ui;
	if(!u->home || u->locked || is_open(&u->shade) || is_open(&u->tasks)){return false;}
	bool menu=is_open(&u->menu);size_t n=strlen(u->query);
	if(menu && n && key==KEY_BACKSPACE){do{n--;}while(n && ((unsigned char)u->query[n]&0xc0)==0x80);u->query[n]=0;}
	else if(menu && n && key==KEY_ESC){u->query[0]=0;}
	else{
		char c[8];
		if(key==KEY_OK || key==KEY_ENTER || key==KEY_TAB || key==KEY_BACKSPACE || key==KEY_ESC){return false;}
		int len=xkb_state_key_get_utf8(s->keys,key+8,c,sizeof(c));
		if(len<=0 || (unsigned char)c[0]<0x20 || c[0]==0x7f || (c[0]==' ' && !n) || n+(size_t)len>=sizeof(u->query)){return false;}
		memcpy(u->query+n,c,(size_t)len+1);
		if(!menu){open_menu(s,true);}
	}
	u->focus=-1;u->apps_scroll.x=0;u->apps_scroll.v=0;u->dirty=true;
	schedule_repaint(s,true);
	return true;
}

bool ui_key(struct server *s,uint32_t key,uint32_t state){
	struct ui *u=s->ui;
	if(!u){return false;}
	if(pmenu_key(s,key,state)){return true;}
	if(call_key(s,key,state)){return true;}
	if(alarm_key(s,key,state)){return true;}
	if(tiles_key(s,key,state)){return true;}
	if(desk_key(s,key,state)){return true;}
	if(key==KEY_VOLUMEUP || key==KEY_VOLUMEDOWN){
		if(state){level_set(LEVEL_VOLUME,level_get(LEVEL_VOLUME)+(key==KEY_VOLUMEUP ? 5 : -5));osd_show(s);if(u->shade.x>.001f){u->dirty=true;}}
		return true;
	}

	if(key==KEY_SCREENLOCK || key==KEY_POWER){
		if(state){if(u->locked && key==KEY_SCREENLOCK){ui_unlock(s);}else{ui_lock(s);}}
		return true;
	}

	if(lock_key(s,key,state)){return true;}
	if(u->locked){if(state){u->lock.v=-2.5f;schedule_repaint(s,true);}return true;}
	if(symbols_key(s,key,state)){return true;}
	if(suggest_key(s,key,state)){return true;}
	if(state && search_key(s,key)){return true;}
	int app=key==KEY_ADDRESSBOOK ? one_touch(u,"key_contacts") : -1;
	if(app>=0){if(state){launch(s,app);}return true;}
	if(key==KEY_HOMEPAGE || key==KEY_MESSENGER || key==KEY_HANGUP_PHONE){
		if(state){if(!u->held_key){u->held_key=key;wl_event_source_timer_update(u->hold,HOLD);}return true;}
		if(u->held_key!=(int)key){return true;} /* the long press already fired */
		u->held_key=0;wl_event_source_timer_update(u->hold,0);
		if(key==KEY_HOMEPAGE){
			if(!u->home || is_open(&u->shade) || is_open(&u->tasks)){go_home(s);}
			else{open_menu(s,!is_open(&u->menu));}
		}

		else if(key==KEY_MESSENGER){int a=one_touch(u,"key_messages");if(a>=0){launch(s,a);}else{open_menu(s,!is_open(&u->menu));}}

		else{back(s);}
		return true;
	}
	if(is_open(&u->tasks)){
		struct surface *list[MAX_TASKS];
		int n=task_list(s,list);
		if(!state){return true;}
		u->keys=true;
		if(key==KEY_LEFT && u->task_focus>0){u->task_focus--;}
		else if(key==KEY_RIGHT && u->task_focus<n-1){u->task_focus++;}
		else if((key==KEY_OK || key==KEY_ENTER) && u->task_focus<n){zoom_from_card(u,u->task_focus);show_app(s,list[u->task_focus]);}

		else if(key==KEY_UP || key==KEY_DELETE){task_dismiss(s,u->task_focus);}
		else if(key==KEY_BACKSPACE || key==KEY_ESC){back(s);}
		spring_to(&u->task_pos,(float)u->task_focus);
		schedule_repaint(s,true);
		return true;
	}

	if(active_layer(u)<0){return false;}
	if((key==KEY_OK || key==KEY_ENTER) && (active_layer(u)==L_HOME || active_layer(u)==L_MENU)){
		u->keys=true;
		if(state){if(!u->held_key){u->held_key=key;wl_event_source_timer_update(u->hold,HOLD);}return true;}
		if(u->held_key!=(int)key){return true;}
		u->held_key=0;wl_event_source_timer_update(u->hold,0);
		struct item *first=NULL;
		for(int i=0;i<u->nitems && !first;i++){if(u->items[i].layer==L_APPS){first=&u->items[i];}}
		if(u->focus>=0 && owner(u->items[u->focus].layer)==active_layer(u)){activate(s,&u->items[u->focus]);}
		else if(active_layer(u)==L_MENU && u->query[0] && first){activate(s,first);}
		else{move_focus(u,0,0,s);}
		return true;
	}
	if(!state){return key==KEY_UP || key==KEY_DOWN || key==KEY_LEFT || key==KEY_RIGHT || key==KEY_OK || key==KEY_ENTER;}
	u->keys=true;
	if(key==KEY_UP){move_focus(u,0,-1,s);return true;}
	if(key==KEY_DOWN){move_focus(u,0,1,s);return true;}
	/* left / right move a focused slider instead of the focus */
	struct item *f=u->focus>=0 && owner(u->items[u->focus].layer)==active_layer(u) ? &u->items[u->focus] : NULL;
	if(f && f->act==A_SLIDER && (key==KEY_LEFT || key==KEY_RIGHT)){slider_step(s,f,key==KEY_LEFT ? -10 : 10);return true;}
	if(key==KEY_LEFT){move_focus(u,-1,0,s);return true;}
	if(key==KEY_RIGHT){move_focus(u,1,0,s);return true;}
	if(key==KEY_OK || key==KEY_ENTER){
		struct item *first=NULL;
		for(int i=0;i<u->nitems && !first;i++){if(u->items[i].layer==L_APPS){first=&u->items[i];}}
		if(u->focus>=0 && owner(u->items[u->focus].layer)==active_layer(u)){activate(s,&u->items[u->focus]);}
		else if(active_layer(u)==L_MENU && u->query[0] && first){activate(s,first);}
		else{move_focus(u,0,0,s);}
		return true;
	}

	if(key==KEY_BACKSPACE || key==KEY_ESC){back(s);return true;}
	return u->home;
}

static void press_end(struct ui *u){if(u->press_at){u->press_at=0;haptics_texture(-1);}}

static int press_fire(void *data){
	struct server *s=data;struct ui *u=s->ui;
	press_end(u);
	if(u->gesture!=G_TAP && u->gesture!=G_MENU && u->gesture!=G_MENU_OPEN){return 0;}
	if(desk_hold(s,item_at(u,u->x0,u->y0),u->x0,u->y0)){schedule_repaint(s,true);}
	return 0;
}

static void track(struct ui *u,double pos){
	uint32_t now=milliseconds();
	float dt=(now-u->move_time)/1000.f;
	if(dt>.0005f){u->vel=u->vel*.4+((pos-u->x)/dt)*.6;}
	u->move_time=now;u->x=pos;
}

bool ui_touch(struct server *s,int id,double x,double y,int state){
	struct ui *u=s->ui;
	x/=ui_scale;y/=ui_scale;
	if(u && id==0 && pmenu_touch(s,x,y,state)){return true;}
	if(u && id==0 && osd_touch(s,x,y,state)){return true;}
	if(u && call_touch(s,x,y,state)){return true;}
	if(u && alarm_touch(s,x,y,state)){return true;}
	if(!u || (id!=0 && u->gesture==G_NONE && !u->locked)){return false;}
	if(id!=0){return true;}

	if(lock_touch(s,x,y,state)){return true;}
	if(state==1 && u->locked){u->gesture=G_LOCK;u->x0=x;u->y0=y;u->vel=0;u->move_time=milliseconds();u->x=1;u->armed=false;return true;}
	if(u->gesture==G_LOCK){
		double dy=y-u->y0;
		if(state==2){
			track(u,1+dy/ui_h);u->lock.x=u->lock.to=rubber((float)u->x);u->lock.v=0;
			bool arm=u->lock.x<.5f;
			if(arm!=u->armed){u->armed=arm;haptics_texture(-1);haptics_play(arm ? HAPTIC_UNLOCK : HAPTIC_TICK);}
			else if(!arm){haptics_texture(2*(1-u->lock.x));}
		}
		else{
			u->gesture=G_NONE;haptics_texture(-1);
			if(fabs(dy)<10 && fabs(x-u->x0)<10){u->lock.v=-2.5f;}
			else{fling(&u->lock,(float)u->vel);if(!is_open(&u->lock)){if(!u->armed){haptics_play(HAPTIC_UNLOCK);}ui_unlock(s);}}
			u->armed=false;
		}
		schedule_repaint(s,true);
		return true;
	}
	if(u->locked){return true;}
	if(tiles_touch(s,x,y,state)){return true;}
	if(desk_touch(s,x,y,state)){return true;}
	if(symbols_touch(s,x,y,state)){return true;}
	if(state==1){
		u->x0=x;u->y0=y;u->y=y;u->keys=false;u->vel=0;u->move_time=milliseconds();u->armed=false;
		if(toast_shown(u) && y>=STATUS+6 && y<STATUS+6+TOAST_H){u->gesture=G_TOAST;}
		else if(suggest_at(s,y)){u->gesture=G_HOME;suggest_press(s,x,1);}
		else if(x<EDGE){u->gesture=G_BACK_L;}
		else if(x>ui_w-EDGE){u->gesture=G_BACK_R;}
		else if(is_open(&u->shade)){
			struct item *it=item_at(u,x,y);
			u->gesture=it && it->act==A_SLIDER ? G_SLIDER : G_SHADE;
			if(it && it->act==A_SLIDER){u->focus=(int)(it-u->items);slider_set(s,it,x);}
		}
		/* the sliders show what the settings app set meanwhile */
		else if(y<STATUS+6){u->gesture=G_SHADE_OPEN;u->dirty=true;}
		else if(is_open(&u->tasks) && y<=ui_h-BOTTOM){u->gesture=G_TASKS;}
		else if(is_open(&u->menu)){u->gesture=G_MENU;}
		/* the bottom handle is home / running apps everywhere, on home the bar pulls the app menu */
		else if(y>ui_h-BOTTOM){u->gesture=G_HOME;}
		else if(u->home && x>=u->dock[0] && y>=u->dock[1] && x<u->dock[0]+u->dock[2] && y<u->dock[1]+u->dock[3]){u->gesture=G_MENU_OPEN;}
		else if(u->home){u->gesture=G_TAP;}
		else{return false;}
		u->x=u->gesture==G_SHADE_OPEN || u->gesture==G_SHADE ? u->shade.x : u->gesture==G_MENU_OPEN || u->gesture==G_MENU ? u->menu.x : 0;
		u->pull_home=u->gesture==G_HOME;u->task_hint=false;
		if(u->gesture==G_TASKS){
			struct surface *list[MAX_TASKS];int n=task_list(s,list),hit=-1;
			for(int i=0;i<n;i++){float cx,cy,cw,ch;card(u,i,&cx,&cy,&cw,&ch);if(i!=u->fly_i && x>=cx && x<cx+cw && y>=cy && y<cy+ch){hit=i;}}
			if(hit!=u->task_lift){u->task_lift=hit;u->lift=(struct spring){0,0,0};}
			u->task_drag=0;u->y0-=u->lift.x;u->task_detent=u->task_focus;
		}
		if(u->gesture==G_TAP || u->gesture==G_MENU || u->gesture==G_MENU_OPEN){wl_event_source_timer_update(u->press,HOLD);u->press_at=milliseconds();schedule_repaint(s,true);}
		return true;
	}
	if(u->gesture==G_NONE){return false;}
	double dx=x-u->x0,dy=y-u->y0;
	bool moved=fabs(dx)>10 || fabs(dy)>10;
	if(moved || state==0){wl_event_source_timer_update(u->press,0);}
	if(moved || state==0 || fabs(dx)>5 || fabs(dy)>5){press_end(u);}
	if(u->gesture==G_HOME && (moved || state==0)){suggest_press(s,x,moved ? 2 : 0);}
	if(u->gesture==G_HELD){if(state==0){u->gesture=G_NONE;}return true;}
	if(state==2){
		u->y=y;
		bool vertical=moved && fabs(dy)>fabs(dx);
		if(u->gesture==G_MENU && vertical && u->menu.x>=1 && u->apps_scroll.max>0 && !(dy>0 && u->apps_scroll.x<=.5f)){
			u->gesture=G_MENU_SCROLL;u->scroll_from=u->apps_scroll.x+(float)dy;u->x=u->apps_scroll.x;
		}
		if(u->gesture==G_SHADE && vertical && u->shade.x>=1 && u->notes_scroll.max>0 && u->y0>=u->list_top && u->y0<u->list_bottom && !(dy<0 && u->notes_scroll.x>=u->notes_scroll.max-.5f)){
			u->gesture=G_SHADE_SCROLL;u->scroll_from=u->notes_scroll.x+(float)dy;u->x=u->notes_scroll.x;
		}
		if(u->gesture==G_MENU_SCROLL){track(u,u->scroll_from-dy);u->apps_scroll.x=scroll_rubber(&u->apps_scroll,(float)u->x);u->apps_scroll.v=0;}
		if(u->gesture==G_SHADE_SCROLL){track(u,u->scroll_from-dy);u->notes_scroll.x=scroll_rubber(&u->notes_scroll,(float)u->x);u->notes_scroll.v=0;}
		if(u->gesture==G_SHADE_OPEN && moved){track(u,y/ui_h);u->shade.x=u->shade.to=rubber((float)u->x);u->shade.v=0;}
		/* sideways on a note swipes it, up still closes the shade */
		if(u->gesture==G_SHADE && u->shade.x>=1 && moved && fabs(dx)>fabs(dy) && u->y0>=STATUS && u->y0<STATUS+104 && tiles_pages(u)>1){u->gesture=G_TILES;u->page_from=u->tile_page.x;u->x=0;}
		if(u->gesture==G_TILES){track(u,dx/ui_w);u->tile_page.x=u->tile_page.to=u->page_from-(float)u->x;u->tile_page.v=0;}
		if(u->gesture==G_SHADE && u->shade.x>=1 && fabs(dx)>10 && fabs(dx)>fabs(dy)){
			struct item *it=item_at(u,u->x0,u->y0);const struct note *n;
			if(it && it->act==A_NOTE && it->arg<notify_list(&n)){swipe_start(u,n[it->arg].id);u->gesture=G_NOTE;u->x=0;}
		}
		if(u->gesture==G_SLIDER){slider_set(s,&u->items[u->focus],x);}
		if(u->gesture==G_NOTE){
			bool out=fabsf(u->swipe.x)>.33f;
			track(u,dx/ui_w);u->swipe.x=u->swipe.to=(float)u->x;u->swipe.v=0;
			if(out!=(fabsf(u->swipe.x)>.33f)){haptics_play(out ? HAPTIC_TICK : HAPTIC_CLICK);}
		}
		if(u->gesture==G_SHADE && dy<-10){track(u,1+dy/ui_h);u->shade.x=u->shade.to=rubber((float)u->x);u->shade.v=0;}
		if(u->gesture==G_TAP && u->home && moved && dy<0 && fabs(dy)>fabs(dx) && !is_open(&u->menu)){u->gesture=G_MENU_OPEN;u->x=u->menu.x;}
		if((u->gesture==G_TAP || u->gesture==G_MENU_OPEN) && u->home && moved && fabs(dx)>fabs(dy) && u->menu.x<.001f && u->menu.to<.001f){u->gesture=G_PAGE;u->page_from=u->page.x;u->x=0;}
		if(u->gesture==G_PAGE){track(u,dx/ui_w);u->page.x=u->page.to=u->page_from-(float)u->x;u->page.v=0;}
		if(u->gesture==G_MENU_OPEN && moved){track(u,-dy/ui_h);u->menu.x=u->menu.to=rubber((float)u->x);u->menu.v=0;}
		if(u->gesture==G_MENU && dy>10){track(u,1-dy/ui_h);u->menu.x=u->menu.to=rubber((float)u->x);u->menu.v=0;}
		/* back / home: hard to pull out, then it pops once the travel arms it */
		if(u->gesture==G_BACK_L || u->gesture==G_BACK_R || u->gesture==G_HOME){
			float travel=(float)(u->gesture==G_HOME ? -dy : u->gesture==G_BACK_L ? dx : -dx),p=travel/BACK_DIST;
			track(u,travel);
			/* home, then a dead zone, then running apps; a little back off on the way down */
			if(u->gesture==G_HOME){
				if(!u->task_hint && travel>BACK_DIST+TASKS_DEAD && !is_open(&u->tasks)){u->task_hint=true;haptics_play(HAPTIC_CLICK);}
				else if(u->task_hint && travel<BACK_DIST+TASKS_DEAD-30){u->task_hint=false;haptics_play(HAPTIC_TICK);}
				spring_to(&u->hint,u->task_hint ? 1 : 0);
			}
			if(!u->armed && p>=1){u->armed=true;if(!u->task_hint){haptics_play(HAPTIC_CLICK);}}
			else if(u->armed && p<.8f){u->armed=false;haptics_play(HAPTIC_TICK);}
			spring_to(&u->pull,u->armed ? 1 : .6f*clampf(p,0,1));
		}
		if(u->gesture==G_TASKS && (moved || u->task_drag)){
			if(!u->task_drag){u->task_drag=fabs(dx)>fabs(dy) || u->task_lift<0 ? 1 : 2;}
			if(u->task_drag==1){
				float cw,cx,cy,ch;card(u,0,&cx,&cy,&cw,&ch);u->task_pos.x=u->task_pos.to=u->task_focus-(float)dx/(cw+28);u->task_pos.v=0;
				int d=(int)lroundf(u->task_pos.x);if(moved && d!=u->task_detent){haptics_play(HAPTIC_TICK);}u->task_detent=d;
			}
			else{
				bool far=u->lift.x<-80;
				track(u,dy);u->lift.x=u->lift.to=(float)dy;u->lift.v=0;
				if(far!=(u->lift.x<-80)){haptics_play(far ? HAPTIC_TICK : HAPTIC_CLICK);}
			}
		}
		schedule_repaint(s,true);
		return true;
	}

	int g=u->gesture;u->gesture=G_NONE;
	wl_event_source_timer_update(u->press,0);
	if(g==G_MENU_SCROLL){u->apps_scroll.v=(float)u->vel;}
	else if(g==G_SHADE_SCROLL){u->notes_scroll.v=(float)u->vel;}
	/* a third of the screen or a flick throws the note out, less springs it back */
	else if(g==G_NOTE){
		float v=(float)u->vel*ui_w;
		if(fabsf(u->swipe.x)>.33f || (fabsf(v)>FLICK && v*u->swipe.x>0)){swipe_away(u,u->swipe.x);}
		else{spring_to(&u->swipe,0);}
		u->swipe.v=(float)u->vel;
	}
	else if(g==G_TOAST){
		if(dy<-20){spring_to(&u->toast,0);}
		else if(!moved){open_shade(s,true);}
	}
	else if(g==G_TASKS){
		struct surface *list[MAX_TASKS];int n=task_list(s,list);
		float v=(float)u->vel;
		if(!u->task_drag){
			if(u->task_lift>=0){zoom_from_card(u,u->task_lift);show_app(s,list[u->task_lift]);}
			else if(top_window(s) && !u->home){show_app(s,top_window(s));}
			else{open_tasks(s,false);}
		}else if(u->task_drag==1){
			u->task_focus=(int)lroundf(clampf(u->task_pos.x,0,(float)(n>0 ? n-1 : 0)));
			spring_to(&u->task_pos,(float)u->task_focus);
		}
		else if(u->task_lift<n && (dy<-80 || (v<-FLICK && dy<-30))){u->lift.v=v;task_dismiss(s,u->task_lift);}
		else if(u->task_lift<n && (dy>80 || (v>FLICK && dy>30))){zoom_from_card(u,u->task_lift);show_app(s,list[u->task_lift]);}
		else{spring_to(&u->lift,0);u->lift.v=v;}
	}

	else if(g==G_BACK_L || g==G_BACK_R || g==G_HOME){
		bool flick=u->vel>FLICK && (g==G_HOME ? -dy : g==G_BACK_L ? dx : -dx)>30;
		if(g==G_HOME && u->task_hint){open_tasks(s,true);}
		else if(u->armed || flick){if(g==G_HOME){go_home(s);}else{back(s);}}
		/* a tap on the home handle opens the app menu */
		else if(g==G_HOME && !moved && u->home && !is_open(&u->tasks)){struct item *it=item_at(u,x,y);if(it){activate(s,it);}}
		u->armed=false;u->task_hint=false;spring_to(&u->pull,0);spring_to(&u->hint,0);
	}

	else if(g==G_TILES){
		int from=(int)lroundf(u->page_from),dir=u->vel*ui_w<-FLICK ? 1 : u->vel*ui_w>FLICK ? -1 : (int)lroundf(u->tile_page.x)-from;
		u->tile_page.to=(float)from;u->tile_page.v=(float)-u->vel;
		tiles_turn(u,dir>0 ? 1 : dir<0 ? -1 : 0);
	}
	else if(g==G_PAGE){
		if(!is_open(&u->menu)){spring_to(&u->menu,0);}
		int from=(int)lroundf(u->page_from),dir=u->vel*ui_w<-FLICK ? 1 : u->vel*ui_w>FLICK ? -1 : (int)lroundf(u->page.x)-from;
		u->page.to=(float)from;u->page.v=(float)-u->vel;
		desk_turn(u,dir>0 ? 1 : dir<0 ? -1 : 0);
	}
	else if((g==G_SHADE_OPEN || g==G_SHADE) && moved){fling(&u->shade,(float)u->vel);}
	else if(g==G_SHADE_OPEN){open_shade(s,true);}
	else if((g==G_MENU_OPEN || g==G_MENU) && moved){fling(&u->menu,(float)u->vel);}
	else if(!moved){
		struct item *it=item_at(u,x,y);
		if(it && it->act!=A_NOTE){u->focus=(int)(it-u->items);activate(s,it);}
	}
	schedule_repaint(s,true);
	return true;
}

bool ui_animating(struct server *s){
	struct ui *u=s->ui;
	if(!u){return false;}
	if(spring_moving(&u->call_show) || spring_moving(&u->call_ring) || spring_moving(&u->call_press) || pmenu_moving(u) || alarm_moving(u)){return true;}
	bool sheet=u->gesture!=G_SHADE_OPEN && u->gesture!=G_SHADE && u->gesture!=G_MENU_OPEN && u->gesture!=G_MENU;
	/* new glyphs drawn this frame reach the atlas on the next one */
	return u->dirty || u->status_dirty || u->glyphs_full || u->page_retry || u->emo_retry || u->parking || (sheet && (spring_moving(&u->shade) || spring_moving(&u->menu))) || spring_moving(&u->pull) || spring_moving(&u->tasks) || spring_moving(&u->task_pos) || spring_moving(&u->hint) || spring_moving(&u->app) || spring_moving(&u->toast) || (u->gesture!=G_MENU_SCROLL && scroll_moving(&u->apps_scroll)) || (u->gesture!=G_SHADE_SCROLL && scroll_moving(&u->notes_scroll)) || (u->swipe_id && u->gesture!=G_NOTE) || u->fly_i>=0 || spring_moving(&u->lift) || spring_moving(&u->gap) || spring_moving(&u->dim) || spring_moving(&u->osd) || spring_moving(&u->osd_more) || spring_moving(&u->jack_osd) || spring_moving(&u->sym) || (u->gesture!=G_LOCK && spring_moving(&u->lock)) || (u->lock.x>0 && spring_moving(&u->charge)) || symbols_moving(u) || desk_moving(u) || tiles_moving(u) || lock_moving(u);
}

static int shade_cover(struct ui *u){
	if(u->shade.x<=0){return 0;}
	int y=(int)lroundf(u->shade.x*ui_h*ui_scale);
	return y<0 ? 0 : y>screen_h ? screen_h : y;
}

void ui_glass(struct server *s,int top,int bottom){
	struct ui *u=s->ui;
	if(bottom<=top){return;}
	end(s);
	glEnable(GL_SCISSOR_TEST);glScissor(0,screen_h-bottom,screen_w,bottom-top);
	glBindTexture(GL_TEXTURE_2D,u->frost);
	glUniform1f(s->alpha,1.f);glUniform1f(s->native,1.f);
	renderer_quad(s,-1,1,1,-1,true);
	glDisable(GL_SCISSOR_TEST);
	begin(s);
}

static int menu_split(struct ui *u){
	if(u->menu.x<=0){return screen_h;}
	int split=(int)lroundf((1-u->menu.x)*ui_h*ui_scale);
	return split<0 ? 0 : split>screen_h ? screen_h : split;
}

static bool window(struct surface *v){return !v->parent && v->role && v->xdg && v->configured && v->mapped;}

static void park(struct surface *v){
#ifndef YAMASHELL_HOST
	if(v->vc)
#endif
	{renderer_shot(v);}
	surface_suspend(v,true);
#ifdef YAMASHELL_HOST
	renderer_drop(v);
#endif
}

bool ui_park(struct server *s){
	struct surface *v;
	wl_list_for_each(v,&s->surfaces,link){
		if(window(v) && wl_resource_get_version(v->role)<XDG_TOPLEVEL_STATE_SUSPENDED_SINCE_VERSION){return false;}
	}
	wl_list_for_each(v,&s->surfaces,link){if(window(v) && !v->suspended){park(v);}}
	return true;
}

void ui_lifecycle(struct server *s){
	struct ui *u=s->ui;struct surface *v,*front;
	if(!u){return;}
	uint32_t now=milliseconds();
	front=u->home ? NULL : top_window(s);
	if(front && front->suspended){surface_suspend(front,false);}
	bool settled=front && u->app.x>=.999f,home=u->home && u->app.x<=.001f && now-u->home_at>=PARK_MS;
	u->parking=false;
	if(u->tasks.x>.001f){return;}
	wl_list_for_each(v,&s->surfaces,link){
		if(!window(v) || v==front || (front && window_pid(v)==window_pid(front))){continue;}
		if(!v->suspended && (settled || home) && wl_resource_get_version(v->role)>=XDG_TOPLEVEL_STATE_SUSPENDED_SINCE_VERSION){park(v);}
		if(!v->suspended || !v->vc){continue;}
		if((int32_t)(now-v->suspended_at)<500){u->parking=true;}else{renderer_shot_drop(v);}
	}
}

/* before the windows: wallpaper and home; returns whether app windows are drawn */
bool ui_draw_under(struct server *s){
	struct ui *u=s->ui;
	if(!u){return true;}
	uint32_t now=milliseconds();float dt=u->anim_time ? (now-u->anim_time)/1000.f : 0;
	if(dt>.1f){dt=.1f;}
	u->anim_time=now;
	if(u->gesture!=G_SHADE_OPEN && u->gesture!=G_SHADE){spring_step(&u->shade,dt,260);}
	if(u->gesture!=G_MENU_OPEN && u->gesture!=G_MENU){spring_step(&u->menu,dt,260);}
	spring_step(&u->pull,dt,u->armed ? 700 : 420);
	spring_step(&u->tasks,dt,260);
	spring_step(&u->hint,dt,700);
	if(u->gesture!=G_TASKS){spring_step(&u->task_pos,dt,400);}
	spring_step(&u->app,dt,300);
	spring_step(&u->toast,dt,300);
	spring_step(&u->osd,dt,300);spring_step(&u->osd_more,dt,300);spring_step(&u->jack_osd,dt,300);
	spring_step(&u->sym,dt,400);symbols_step(u,dt);
	pmenu_step(u,dt);
	spring_step(&u->call_show,dt,300);
	spring_step(&u->call_ring,dt,120);
	alarm_step(u,dt);
	spring_step(&u->call_press,dt,900);
	if(u->gesture!=G_MENU_SCROLL){scroll_step(&u->apps_scroll,dt);}
	if(u->gesture!=G_SHADE_SCROLL){scroll_step(&u->notes_scroll,dt);}
	shade_step(u,dt);
	lock_step(u,dt);
	tasks_step(s,dt);
	desk_step(s,dt);
	tiles_step(s,dt);
	if(!u->home && !top_window(s)){u->home=true;spring_to(&u->app,0);u->app.x=0;u->app.v=0;input_focus(s,NULL);}
	/* overlays an app puts above the shell (the camera's viewfinder) step aside for shell UI */
	bool over=u->shade.x>.001f || u->menu.x>.001f || u->tasks.x>.001f || u->pull.x>.001f || u->hint.x>.001f || u->toast.x>.001f ||
		u->osd.x>.001f || u->jack_osd.x>.001f || u->sym.x>.001f || u->pmenu.x>.001f || u->call_show.x>.001f || u->alarm_show.x>.001f || u->lock.x>.001f || u->locked || u->swipe_id;
	bool settled=!u->home && u->app.x>=.999f;
	if(settled && !over){pages_trim(u);}
	if(u->page_retry && (int32_t)(now-u->page_retry)>1000){u->page_retry=0;}
	surface_activate(s,settled && !over && !u->parking);
	bool lang=!u->home && u->lang[0];
	if(lang!=u->lang_shown){u->lang_shown=lang;u->status_dirty=true;}
	if(u->query[0] && !is_open(&u->menu) && u->menu.x<.01f){u->query[0]=0;u->dirty=true;}
	if(u->glyphs_full){ui_glyphs_reset(u);u->dirty=true;}
	if(u->dirty){build(u);}
	else if(u->status_dirty){build_status_only(u);}
	s->zoom=u->app.x>0 ? u->app.x : 0;s->zoom_x=u->zoom_x*ui_scale;s->zoom_y=u->zoom_y*ui_scale;
	if((u->lock.x>=1 && u->gesture!=G_LOCK) || u->call_show.x>=1 || u->alarm_show.x>=1){return false;}

	int top=shade_cover(u),bottom=menu_split(u);
	if(lock_cover(u)>top){top=lock_cover(u);}
	if(tiles_split(u)<bottom){bottom=tiles_split(u);}
	if(bottom<=top){return false;}
	if(top>0 || bottom<screen_h){glEnable(GL_SCISSOR_TEST);glScissor(0,screen_h-bottom,screen_w,bottom-top);}
	/* a settled app covers the screen: no wallpaper or home behind it */
	if(!u->home && !spring_moving(&u->app)){s->zoom=1;return true;}
	glBindTexture(GL_TEXTURE_2D,u->wall);
	glUniform1f(s->alpha,1.f);glUniform1f(s->native,1.f);
	renderer_quad(s,-1,1,1,-1,true);
	begin(s);
	draw_layer(u,L_HOME,-u->page.x*ui_w,0);
	draw_layer(u,L_DOCK,0,0);
	{struct layer *l=&u->taskl;l->n=0;desk_draw_under(u,l);ui_atlas_upload(u);draw_dynamic(u,l);}
	if(u->dim.x>0){struct layer *l=&u->taskl;l->n=0;float a=fminf(u->dim.x,1);ry_target(u,l);ry_veil(0,0,ui_w,ui_h,0,a,a);draw_dynamic(u,l);}
	end(s);
	return u->app.x>.01f;
}

/* android-style back bubble: slides in a little, follows the finger only a bit up and down */
static void draw_pull(struct ui *u,struct layer *dyn){
	float b=u->pull.x;
	if(b<=.01f){return;}
	bool home=u->pull_home;
	float size=(36+20*clampf(b,0,1))*(home ? 1+.3f*u->hint.x : 1),a=clampf(b*2,0,1),x,y;
	if(home){x=ui_w/2.f-size/2;y=ui_h-b*90;}
	else{
		float cy=(float)u->y0+clampf((float)(u->y-u->y0)*.25f,-30,30);
		y=cy-size/2;
		x=u->x0<ui_w/2.f ? -size+b*(size+20) : ui_w-b*(size+20);
	}
	ry_target(u,dyn);
	ry_shape(x,y,size,size,size/2,B_BUBBLE,false,.82f*a);
	float ia=clampf((b-.3f)/.4f,0,1);
	if(ia>0){ry_icon(x+size/2,y+size/2,home ? (u->hint.x>.5f ? I_TASKS : I_HOME) : I_BACK,(int)(size*.6f),C_WHITE,ia);}
}

void ui_draw_over(struct server *s){
	struct ui *u=s->ui;
	if(!u){return;}
	glDisable(GL_SCISSOR_TEST);
	begin(s);
	if(u->menu.x>0){
		float y=(1-u->menu.x)*ui_h;
		ui_glass(s,menu_split(u),screen_h);
		draw_layer(u,L_MENU,0,y);
		/* gl y is up */
		glEnable(GL_SCISSOR_TEST);glScissor(0,0,screen_w,(int)fmaxf(0,ceilf(screen_h-(y+MENU_TOP-6)*ui_scale)));
		draw_layer(u,L_APPS,0,y-u->apps_scroll.x);
		glDisable(GL_SCISSOR_TEST);
	}
	if(u->tasks.x>0){draw_tasks(s);}
	if(u->toast.x>0){draw_layer(u,L_TOAST,0,-(1-u->toast.x)*(STATUS+12+TOAST_H));}
	if(u->shade.x>0){
		float y=-(1-u->shade.x)*ui_h;
		ui_glass(s,0,shade_cover(u));
		int lt=(int)lroundf((u->list_top+y)*ui_scale),lb=(int)lroundf((u->list_bottom+y)*ui_scale);
		if(lb>lt){glEnable(GL_SCISSOR_TEST);glScissor(0,screen_h-lb,screen_w,lb-lt);draw_layer(u,L_NOTES,0,y-u->notes_scroll.x);glDisable(GL_SCISSOR_TEST);}
		draw_layer(u,L_SHADE_TOP,0,y);
		draw_layer(u,L_TILES,-u->tile_page.x*ui_w,y);
	}
	if(u->tile_edit.x>0){
		ui_glass(s,tiles_split(u),screen_h);
		struct layer *l=&u->editl;l->n=0;tiles_draw_edit(u,l);ui_atlas_upload(u);draw_dynamic(u,l);
	}
	lock_draw_pane(s);
	struct layer *dyn=&u->dynamic;dyn->n=0;
	lock_draw(s,dyn);
	tiles_dots(u,dyn);
	shade_draw_sliders(u,dyn);
	if(!u->aod){draw_layer(u,L_STATUS,0,0);}
	int l=active_layer(u);
	if(u->keys && !is_open(&u->tasks) && u->tile_edit.x<=.001f && u->focus>=0 && owner(u->items[u->focus].layer)==l){
		struct item *it=&u->items[u->focus];float ox,oy;layer_offset(u,it->layer,&ox,&oy);
		ry_target(u,dyn);ry_select(it->x+ox,it->y+oy,it->w,it->h,1);
	}
	draw_pull(u,dyn);
	shade_draw_swipe(u,dyn);
	osd_draw(u,dyn);
	jack_osd_draw(u,dyn);
	symbols_draw(s,dyn);
	suggest_draw(s,dyn);
	alarm_draw(s,dyn);
	call_draw(s,dyn);
	pmenu_draw(u,dyn);
	desk_draw_over(u,dyn);
	ui_atlas_upload(u);
	draw_dynamic(u,dyn);
	end(s);
}

/* setup */
static GLuint compile(GLenum type,const char *src){
	GLuint id=glCreateShader(type);GLint ok;
	glShaderSource(id,1,&src,NULL);glCompileShader(id);glGetShaderiv(id,GL_COMPILE_STATUS,&ok);
	if(!ok){fprintf(stderr,"yamashell: ui shader failed\n");glDeleteShader(id);return 0;}
	return id;
}

static bool ui_program(struct server *s,struct ui *u){
	const char *vs="attribute vec2 pos; attribute vec2 uv; attribute vec4 col; attribute vec4 prm; uniform vec2 off; uniform vec2 px;"
		"varying vec2 t; varying vec4 c; varying vec4 p;"
		"void main(){vec2 q=pos+off; gl_Position=vec4(q.x*px.x-1.,1.-q.y*px.y,0.,1.); t=uv; c=col; p=prm;}";
	/* mode p.w: 0 rect (rounded box distance in pixels), 1 text (atlas coverage), 2 icon (atlas colour) */
	const char *fs="precision mediump float; uniform sampler2D tex; uniform float sc; varying vec2 t; varying vec4 c; varying vec4 p;"
		"void main(){vec4 g=texture2D(tex,t); vec2 q=abs(t)-p.xy+p.z; float d=length(max(q,0.))+min(max(q.x,q.y),0.)-p.z;"
		"vec4 a=c*mix(clamp(.5-d*sc,0.,1.),g.a,min(p.w,1.)); gl_FragColor=mix(a,g*c.a,step(1.5,p.w));}";
	GLuint v=compile(GL_VERTEX_SHADER,vs),f=compile(GL_FRAGMENT_SHADER,fs);GLint ok=0;
	if(v && f){
		u->program=glCreateProgram();glAttachShader(u->program,v);glAttachShader(u->program,f);
		glBindAttribLocation(u->program,0,"pos");glBindAttribLocation(u->program,1,"uv");
		glBindAttribLocation(u->program,2,"col");glBindAttribLocation(u->program,3,"prm");
		glLinkProgram(u->program);glGetProgramiv(u->program,GL_LINK_STATUS,&ok);
	}

	if(v){glDeleteShader(v);}if(f){glDeleteShader(f);}
	if(!ok){if(u->program){glDeleteProgram(u->program);u->program=0;}return false;}
	glUseProgram(u->program);
	u->off=glGetUniformLocation(u->program,"off");
	u->px=glGetUniformLocation(u->program,"px");u->sc=glGetUniformLocation(u->program,"sc");
	glUniform1i(glGetUniformLocation(u->program,"tex"),0);
	glUseProgram(s->program);
	return true;
}

void ui_init(struct server *s){
	struct ui *u=calloc(1,sizeof(*u));
	if(!u){return;}
	memset(u->glyph_map,-1,sizeof(u->glyph_map));
	if(!ui_program(s,u)){fprintf(stderr,"yamashell: ui disabled (shader)\n");free(u);return;}
	fonts_load(&u->fonts);
	ry_target(u,&u->dynamic);

	u->pixels=calloc(ATLAS_W,ATLAS_H);
	if(!u->pixels){abort();}
	u->dirty_y0=ATLAS_H;
	ui_atlas_create(u);
	theme_load();
	config_get("wallpaper",u->wall_conf,sizeof(u->wall_conf));
	wallpaper(u);
	level_restore();
	s->ui=u;
	set_scale(s);
	load_apps(u);
	page_ready(u,0);
	desk_init(u);
	tiles_init(u);
	symbols_init(u);
	suggest_init(s);
	lock_init(s);
	u->home=true;u->focus=-1;u->fly_i=-1;
	input_language(s,u->lang,sizeof(u->lang));
	status_init(s);
	/* items exist before the first frame, a tap may come first */
	build(u);
	u->clock=wl_event_loop_add_timer(s->loop,clock_tick,s);clock_tick(s);
	u->hold=wl_event_loop_add_timer(s->loop,hold_fire,s);
	u->press=wl_event_loop_add_timer(s->loop,press_fire,s);
	u->park=wl_event_loop_add_timer(s->loop,park_fire,s);
	u->child=wl_event_loop_add_signal(s->loop,SIGCHLD,reap,s);
	call_init(s);
	alarm_init(s);
	/* the loop hands the callback this fd (it polls a dup): closing it let another fd take the number */
	char dir[300];u->conf_fd=inotify_init1(IN_NONBLOCK|IN_CLOEXEC);
	if(u->conf_fd>=0 && config_dir(dir,sizeof(dir)) && inotify_add_watch(u->conf_fd,dir,IN_CLOSE_WRITE|IN_MOVED_TO)>=0){u->conf=wl_event_loop_add_fd(s->loop,u->conf_fd,WL_EVENT_READABLE,conf_changed,s);}
	else if(u->conf_fd>=0){close(u->conf_fd);u->conf_fd=-1;}
	u->conf_hash=config_hash(level_keys,LEVEL_VOLUME+1);
	shade_init(s);
	pmenu_init(s);
	if(glGetError()!=GL_NO_ERROR){fprintf(stderr,"yamashell: ui setup GL error\n");}
}

static void ui_gl_forget(struct ui *u){
	for(int i=0;i<L_COUNT;i++){u->layers[i].vbo=0;u->layers[i].valid=false;}
	u->editl.vbo=u->dynamic.vbo=u->taskl.vbo=0;
	memset(u->pages,0,sizeof(u->pages));
	u->program=u->atlas=u->wall=u->frost=u->emoji=0;
}

void ui_gl_release(struct server *s){
	struct ui *u=s->ui;
	if(!u){return;}
	for(int i=0;i<L_COUNT;i++){glDeleteBuffers(1,&u->layers[i].vbo);}
	glDeleteBuffers(1,&u->editl.vbo);glDeleteBuffers(1,&u->dynamic.vbo);glDeleteBuffers(1,&u->taskl.vbo);
	pages_drop(u);
	glDeleteTextures(1,&u->atlas);glDeleteTextures(1,&u->wall);glDeleteTextures(1,&u->frost);glDeleteProgram(u->program);
	ui_gl_forget(u);
}

bool ui_gl_restore(struct server *s){
	struct ui *u=s->ui;
	if(!u){return true;}
	ui_gl_forget(u);
	if(!ui_program(s,u)){return false;}
	set_scale(s);
	ui_atlas_create(u);u->dirty_y0=0;u->dirty_y1=ATLAS_H;ui_atlas_upload(u);
	wallpaper_upload(u);
	pages_drop(u);page_ready(u,0);
	build(u);u->dirty=true;
	return true;
}

void ui_finish(struct server *s){
	struct ui *u=s->ui;
	if(!u){return;}
	proximity_enable(s,false); /* the light / proximity chip is not left on */
	wl_event_source_remove(u->clock);wl_event_source_remove(u->hold);wl_event_source_remove(u->press);
	wl_event_source_remove(u->child);wl_event_source_remove(u->park);
	if(u->conf){wl_event_source_remove(u->conf);}
	if(u->conf_fd>=0){close(u->conf_fd);}
	status_finish(u);
	shade_finish(u);
	pmenu_finish(u);
	desk_finish(u);
	tiles_finish(u);
	symbols_finish(u);
	suggest_finish(s);
	lock_finish(u);
	for(int i=0;i<L_COUNT;i++){layer_free(&u->layers[i]);}
	layer_free(&u->editl);layer_free(&u->dynamic);layer_free(&u->taskl);
	pages_drop(u);
	for(int i=0;i<EMO_SLOTS;i++){free(u->emo[i].e.rgba);}
	glDeleteTextures(1,&u->atlas);glDeleteTextures(1,&u->wall);glDeleteTextures(1,&u->frost);glDeleteProgram(u->program);
	fonts_free(&u->fonts);
	apps_free(u->apps,u->napps);
	free(u->wall_px);free(u->frost_px);
	free(u->pixels);free(u);s->ui=NULL;s->inset=0;
}