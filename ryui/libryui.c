// SPDX-License-Identifier: GPL-2.0-only
#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>
#include <linux/input.h>
#include <sys/eventfd.h>
#include "app.h"
#include "haptics.h"
#include "i18n.h"
#include "ryui.h"

struct post{struct post *next;void (*fn)(void *);void *data;};
static struct{pthread_mutex_t lock;struct post *first,**last;int fd;}q={PTHREAD_MUTEX_INITIALIZER,NULL,&q.first,-1};
static bool (*on_action)(int);
static bool (*on_text)(const char *);
static bool (*on_step)(float);
static bool swallow;
static int seen_w,seen_h;

/* pictures may be loaded before ryui_run */
__attribute__((constructor)) static void scale(void){app_scale=1.25f*config_scale();}

int ryui_api_version(void){return RYUI_API_VERSION;}
void ryui_quit(void){app_quit();}
void ryui_wake(uint32_t ms){app_wake(ms);}
uint32_t ryui_ms(void){return app_ms();}
void ryui_forget(const void *pixels){app_forget(pixels);}
void ryui_on_action(bool (*fn)(int action)){on_action=fn;}
void ryui_on_text(bool (*fn)(const char *utf8)){on_text=fn;}
void ryui_on_step(bool (*fn)(float dt)){on_step=fn;}
int ryui_presence(void){return !app_focused() ? RYUI_AWAY : app_activated() ? RYUI_FRONT : RYUI_BEHIND;}
void ryui_settings_changed(void){theme_load();app_fonts();i18n_load();haptics_reload();ryui_refresh();}

static void ring(void){uint64_t one=1;if(q.fd>=0 && write(q.fd,&one,sizeof(one))<0){/* already ringing */}}

void ryui_post(void (*fn)(void *data),void *data){
	struct post *p=malloc(sizeof(*p));
	if(!p){abort();}
	*p=(struct post){NULL,fn,data};
	pthread_mutex_lock(&q.lock);
	*q.last=p;q.last=&p->next;ring();
	pthread_mutex_unlock(&q.lock);
}

static void drain(void){
	uint64_t n;
	pthread_mutex_lock(&q.lock);
	if(q.fd>=0 && read(q.fd,&n,sizeof(n))<0){/* nothing rang */}
	struct post *p=q.first;q.first=NULL;q.last=&q.first;
	pthread_mutex_unlock(&q.lock);
	while(p){struct post *next=p->next;p->fn(p->data);free(p);p=next;}
}

int ryui_run(const char *title,const char *app_id,ryui_node *first){
	if(!ryui_translated()){ryui_translations(app_id,NULL);}
	if(first){ryui_push(first);}
	if(!ryui_top()){return 1;}
	pthread_mutex_lock(&q.lock);
	q.fd=eventfd(0,EFD_CLOEXEC|EFD_NONBLOCK);
	if(q.first){ring();}
	pthread_mutex_unlock(&q.lock);
	if(q.fd<0){return 1;}
	app_watch(q.fd,drain);
	return app_run(title,app_id);
}

static int action(uint32_t key){
	switch(key){
	case KEY_UP:return RYUI_ACT_UP;
	case KEY_DOWN:return RYUI_ACT_DOWN;
	case KEY_LEFT:return RYUI_ACT_LEFT;
	case KEY_RIGHT:return RYUI_ACT_RIGHT;
	case KEY_OK:case KEY_ENTER:case KEY_KPENTER:return RYUI_ACT_ACTIVATE;
	case KEY_ESC:return RYUI_ACT_BACK;
	case KEY_TAB:return RYUI_ACT_NEXT;
	case KEY_PAGEUP:return RYUI_ACT_PAGE_UP;
	case KEY_PAGEDOWN:return RYUI_ACT_PAGE_DOWN;
	case KEY_BACKSPACE:return RYUI_ACT_ERASE;
	case KEY_SPACE:return RYUI_ACT_SPACE;
	case KEY_MENU:return RYUI_ACT_MENU;
	case KEY_PHONE:case KEY_PICKUP_PHONE:return RYUI_ACT_CALL;
	case KEY_HANGUP_PHONE:return RYUI_ACT_HANGUP;
	case KEY_CAMERA:return RYUI_ACT_CAMERA;
	case KEY_ZOOMIN:case KEY_VOLUMEUP:return RYUI_ACT_ZOOM_IN;
	case KEY_ZOOMOUT:case KEY_VOLUMEDOWN:return RYUI_ACT_ZOOM_OUT;
	}
	return RYUI_ACT_NONE;
}

void ryui_act(int act){
	static const uint16_t keys[]={[RYUI_ACT_UP]=KEY_UP,[RYUI_ACT_DOWN]=KEY_DOWN,[RYUI_ACT_LEFT]=KEY_LEFT,[RYUI_ACT_RIGHT]=KEY_RIGHT,[RYUI_ACT_ACTIVATE]=KEY_OK,
		[RYUI_ACT_BACK]=KEY_ESC,[RYUI_ACT_NEXT]=KEY_TAB,[RYUI_ACT_PAGE_UP]=KEY_PAGEUP,[RYUI_ACT_PAGE_DOWN]=KEY_PAGEDOWN,[RYUI_ACT_ERASE]=KEY_BACKSPACE,
		[RYUI_ACT_SPACE]=KEY_SPACE,[RYUI_ACT_MENU]=KEY_MENU};
	if(act>0 && act<(int)(sizeof(keys)/sizeof(*keys))){ryui_key(keys[act]);}
}

void app_draw(void){ryui_draw();}
void app_touch(int state,double x,double y){ryui_touch(state,x,y);}

void app_key(uint32_t key){
	int act=action(key);
	swallow=act && on_action && on_action(act);
	if(!swallow){ryui_key(key);}
}

/* a taken Space comes as text as well */
void app_text(const char *utf8){
	bool taken=swallow && *utf8==' ';
	swallow=false;
	if(!taken && !ryui_text(utf8) && on_text){on_text(utf8);}
}

bool app_step(float dt){
	drain();
	if(app_w!=seen_w || app_h!=seen_h){seen_w=app_w;seen_h=app_h;ryui_refresh();}
	bool more=on_step && on_step(dt);
	return ryui_step(dt) || more;
}

void ryui_feel(int kind){
	static const int effects[]={[RYUI_FEEL_TICK]=HAPTIC_TICK,[RYUI_FEEL_CLICK]=HAPTIC_CLICK,[RYUI_FEEL_ON]=HAPTIC_ON,[RYUI_FEEL_OFF]=HAPTIC_OFF,
		[RYUI_FEEL_CONFIRM]=HAPTIC_CONFIRM,[RYUI_FEEL_REJECT]=HAPTIC_REJECT,[RYUI_FEEL_NOTE]=HAPTIC_NOTE};
	if(kind>=0 && kind<(int)(sizeof(effects)/sizeof(*effects))){haptics_play(effects[kind]);}
}

static int labels(const char *const *buttons,int n,const char *out[RYUI_BUTTONS]){
	if(!buttons || n<1){out[0]=i18n("OK");return 1;}
	n=n<RYUI_BUTTONS ? n : RYUI_BUTTONS;
	for(int i=0;i<n;i++){out[i]=buttons[i];}
	return n;
}

void ryui_alert(const char *title,const char *body,const char *const *buttons,int n,void (*done)(int button)){
	const char *b[RYUI_BUTTONS];n=labels(buttons,n,b);
	modal(title ? title : "",body ? body : "",b,n,done);
}

void ryui_ask(const char *title,const char *body,const char *const *buttons,int n,int kind,int max,bool (*done)(int button,const char *text)){
	const char *b[RYUI_BUTTONS];n=labels(buttons,n,b);
	unsigned flags=kind==RYUI_PIN ? MODAL_DIGITS : kind==RYUI_PASSWORD ? 0 : kind==RYUI_NUMBER ? MODAL_DIGITS|MODAL_PLAIN : kind==RYUI_PHONE ? MODAL_DIAL|MODAL_PLAIN : MODAL_PLAIN;
	modal_entry(title ? title : "",body ? body : "",b,n,flags,max,done);
}
void ryui_ask_error(const char *error){modal_error(error);}
void ryui_awake(bool on){app_awake(on);}

void ryui_paint_fill(float x,float y,float w,float h,float radius,uint32_t rgb,float alpha){ry_fill(x,y,w,h,radius,rgb,rgb,alpha);}
void ryui_paint_text(float x,float y,float w,const char *text,int size,int align,uint32_t rgb,float alpha){
	const struct ry_style *t=&ry_styles[size==RYUI_SMALL ? RY_T_CAPTION : size==RYUI_LARGE ? RY_T_BIG : RY_T_BODY];char cut[256];
	ry_text(t->face,x,y,w>0 ? ry_fit(t,text,w,cut,sizeof(cut)) : text,t->size,rgb,alpha,align);
}
float ryui_paint_wrapped(float x,float y,float w,const char *text,int size,int align,uint32_t rgb,float alpha){
	const struct ry_style *t=&ry_styles[size==RYUI_SMALL ? RY_T_CAPTION : size==RYUI_LARGE ? RY_T_CARD : RY_T_BODY];
	return ry_paragraph_tint((int)(t-ry_styles),align==1 ? x-w/2 : align==2 ? x-w : x,y,w,text,rgb ? rgb : 1,align,alpha/t->a);
}
/* serial 0 is app.c's never sent */
void ryui_paint_shade(float x,float y,float w,float h,float top,float bottom){ry_veil(x,y,w,h,0,top,bottom);}
void ryui_paint_image(float x,float y,float w,float h,int pw,int ph,const uint16_t *rgb,uint32_t serial){if(rgb && pw>0 && ph>0){image565(x,y,w,h,pw,ph,rgb,serial+1 ? serial+1 : 1);}}
uint32_t ryui_color(int role){return role==RYUI_PRIMARY ? C_ACCENT : role==RYUI_DANGER ? C_ERROR : role==RYUI_GOOD ? C_GOOD : role==RYUI_PLAIN ? 0x9a9a9a : C_WHITE;}
void ryui_paint_panel(float x,float y,float w,float h,int icon,const char *title,const char *value,uint32_t rgb){ry_panel(x,y,w,h,ryui_glyph(icon),title,value,rgb);}
void ryui_paint_meter(float x,float y,float w,float f,float mark){ry_meter(x,y,w,f,mark,1);}
void ryui_paint_spinner(float cx,float cy,float radius,float alpha){ry_spinner(cx,cy,radius,app_ms()*.004f,alpha);}
/* the shell puts app windows under its status bar */
bool ryui_overlay(float x,float y,float w,float h,int px[4]){
	if(ryui_presence()!=RYUI_FRONT || modal_shown() || ryui_tools_open() || w<=0 || h<=0){return false;}
	px[0]=(int)lroundf(x*app_scale);px[1]=(int)lroundf(30*config_scale())+(int)lroundf(y*app_scale);
	px[2]=(int)lroundf(w*app_scale);px[3]=(int)lroundf(h*app_scale);
	return true;
}
void ryui_paint_icon(float cx,float cy,int icon,int size,uint32_t rgb,float alpha){
	uint32_t cp=ryui_glyph(icon);
	if(cp){ry_icon(cx,cy,cp,size==RYUI_SMALL ? 18 : size==RYUI_LARGE ? 40 : 24,rgb,alpha);}
}
void ryui_paint_picture(float x,float y,int pw,int ph,const unsigned char *rgba,float alpha){ry_picture(x,y,pw,ph,rgba,-1,alpha);}
