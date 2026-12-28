// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <glob.h>
#include <errno.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <linux/input.h>
#include "yamashell.h"
#include "haptics.h"
#include "config.h"

struct device{
	struct server *server;
	struct wl_list link;
	struct wl_event_source *source;
	int fd,slot;
	struct input_absinfo abs_x,abs_y;
	struct{int id,x,y;bool down,changed,was_down;} slots[16];
};

static void destroy(struct wl_client *c,struct wl_resource *r){(void)c;wl_resource_destroy(r);}
static void resource_destroy(struct wl_resource *r){struct input_resource *i=wl_resource_get_user_data(r);wl_list_remove(&i->link);free(i);}
static struct wl_resource *new_resource(struct wl_client *c,const struct wl_interface *interface,int version,uint32_t id,struct wl_list *list,const void *impl,struct server *s){
	struct input_resource *i=calloc(1,sizeof(*i));
	if(!i){wl_client_post_no_memory(c);return NULL;}
	i->server=s;
	i->resource=wl_resource_create(c,interface,version,id);
	if(!i->resource){free(i);wl_client_post_no_memory(c);return NULL;}
	wl_list_insert(list,&i->link);wl_resource_set_implementation(i->resource,impl,i,resource_destroy);return i->resource;
}

static bool same_client(struct wl_resource *r,struct surface *v){return v && wl_resource_get_client(r)==wl_resource_get_client(v->resource);}
static void modifiers(struct server *s,struct wl_resource *r,uint32_t serial){
	wl_keyboard_send_modifiers(r,serial,xkb_state_serialize_mods(s->keys,XKB_STATE_MODS_DEPRESSED),xkb_state_serialize_mods(s->keys,XKB_STATE_MODS_LATCHED),xkb_state_serialize_mods(s->keys,XKB_STATE_MODS_LOCKED),xkb_state_serialize_layout(s->keys,XKB_STATE_LAYOUT_EFFECTIVE));
}

static void keyboard_enter(struct server *s,struct wl_resource *r,uint32_t serial){
	struct wl_array keys={s->npressed*sizeof(uint32_t),sizeof(s->pressed),s->pressed};
	wl_keyboard_send_enter(r,serial,s->focus->resource,&keys);modifiers(s,r,serial);
}

void input_focus(struct server *s,struct surface *v){
	struct input_resource *i;
	if(v==s->focus){return;}
	uint32_t serial=wl_display_next_serial(s->display);
	suggest_focus(s,v);

	wl_list_for_each(i,&s->keyboards,link){if(same_client(i->resource,s->focus)){wl_keyboard_send_leave(i->resource,serial,s->focus->resource);}}
	s->focus=v;

	wl_list_for_each(i,&s->keyboards,link){if(same_client(i->resource,v)){keyboard_enter(s,i->resource,serial);}}
	data_focus(s);
}

static void send_modifiers(struct server *s){
	uint32_t serial=wl_display_next_serial(s->display);struct input_resource *i;
	wl_list_for_each(i,&s->keyboards,link){if(same_client(i->resource,s->focus)){modifiers(s,i->resource,serial);}}
}

/* sticky keys */
static void sticky_apply(struct server *s){
	xkb_mod_mask_t shift=1u<<xkb_keymap_mod_get_index(s->keymap,XKB_MOD_NAME_SHIFT),caps=1u<<xkb_keymap_mod_get_index(s->keymap,XKB_MOD_NAME_CAPS);
	xkb_mod_index_t lv3=xkb_keymap_mod_get_index(s->keymap,"Mod5");
	xkb_mod_mask_t fn=lv3==XKB_MOD_INVALID ? 0 : 1u<<lv3;
	xkb_mod_mask_t latched=(s->sticky_shift==1 ? shift : 0)|(s->sticky_fn==1 ? fn : 0)|(s->sticky_ctrl ? 1u<<xkb_keymap_mod_get_index(s->keymap,XKB_MOD_NAME_CTRL) : 0);
	xkb_mod_mask_t locked=(xkb_state_serialize_mods(s->keys,XKB_STATE_MODS_LOCKED)&~(caps|fn))|(s->sticky_shift==2 ? caps : 0)|(s->sticky_fn==2 ? fn : 0);
	xkb_state_update_mask(s->keys,xkb_state_serialize_mods(s->keys,XKB_STATE_MODS_DEPRESSED),latched,locked,0,0,
		xkb_state_serialize_layout(s->keys,XKB_STATE_LAYOUT_EFFECTIVE));
	send_modifiers(s);
	ui_language(s);
}

/* PIN entry */
void input_numeric(struct server *s,bool on){
	static int saved=-1;
	if(!s->keymap){return;}
	if(on && saved<0){saved=s->sticky_fn;s->sticky_fn=2;sticky_apply(s);}
	else if(!on && saved>=0){s->sticky_fn=saved;saved=-1;sticky_apply(s);}
}

/* what the fuck */
int input_fn_utf8(struct server *s,uint32_t key,char *out,size_t n){
	xkb_mod_index_t lv3=xkb_keymap_mod_get_index(s->keymap,"Mod5");
	if(!s->keymap || lv3==XKB_MOD_INVALID){return 0;}
	struct xkb_state *st=xkb_state_new(s->keymap);
	if(!st){return 0;}
	xkb_state_update_mask(st,0,0,1u<<lv3,0,0,xkb_state_serialize_layout(s->keys,XKB_STATE_LAYOUT_EFFECTIVE));
	int len=xkb_state_key_get_utf8(st,key+8,out,n);
	xkb_state_unref(st);
	return len;
}

static bool modifier(uint32_t key){
	return key==KEY_LEFTSHIFT || key==KEY_RIGHTSHIFT || key==KEY_LEFTCTRL || key==KEY_RIGHTCTRL || key==KEY_LEFTALT || key==KEY_RIGHTALT || key==KEY_LEFTMETA || key==KEY_RIGHTMETA;
}

static void sticky_used(struct server *s){
	bool changed=false;
	if(s->sticky_shift==1){s->sticky_shift=0;changed=true;}
	if(s->sticky_fn==1){s->sticky_fn=0;changed=true;}
	if(s->sticky_ctrl){s->sticky_ctrl=false;changed=true;}
	if(changed){sticky_apply(s);}
}

int input_mods(struct server *s){
	static const char *const names[]={XKB_MOD_NAME_SHIFT,"Mod5",XKB_MOD_NAME_CTRL};int mods=0;
	for(int i=0;i<3;i++){if(xkb_state_mod_name_is_active(s->keys,names[i],XKB_STATE_MODS_EFFECTIVE)>0){mods|=1<<i;}}
	return mods|(s->sticky_shift ? MOD_SHIFT : 0);
}

static void next_layout(struct server *s){
	xkb_layout_index_t next=(xkb_state_serialize_layout(s->keys,XKB_STATE_LAYOUT_EFFECTIVE)+1)%xkb_keymap_num_layouts(s->keymap);
	xkb_state_update_mask(s->keys,xkb_state_serialize_mods(s->keys,XKB_STATE_MODS_DEPRESSED),xkb_state_serialize_mods(s->keys,XKB_STATE_MODS_LATCHED),
		xkb_state_serialize_mods(s->keys,XKB_STATE_MODS_LOCKED),0,0,next);
	send_modifiers(s);
	ui_language(s);
}

static int sym_hold(void *data){
	struct server *s=data;
	if(s->sym_grabbed){s->sym_held=true;ui_symbols(s);}
	return 0;
}

static void sym_key(struct server *s,uint32_t state){
	bool two=xkb_keymap_num_layouts(s->keymap)>1;
	if(state && ui_symbols_press(s)){s->sym_grabbed=s->sym_held=true;return;}
	if(state){
		bool shifted=xkb_state_mod_name_is_active(s->keys,XKB_MOD_NAME_SHIFT,XKB_STATE_MODS_EFFECTIVE);
		s->sym_grabbed=true;s->sym_held=false;
		if(two && s->sym_shift && shifted){next_layout(s);s->sym_held=true;sticky_used(s);}
		else if(two && !s->sym_shift){wl_event_source_timer_update(s->sym_hold,500);}
		else{s->sym_held=true;ui_symbols(s);}
		return;
	}
	wl_event_source_timer_update(s->sym_hold,0);
	if(s->sym_grabbed && !s->sym_held){next_layout(s);}
	else if(s->sym_grabbed){ui_symbols_release(s);}
	s->sym_grabbed=false;
}

void input_type(struct server *s,uint32_t cp){
	char name[64],text[512];
	xkb_keysym_t sym=xkb_utf32_to_keysym(cp);
	if(sym==XKB_KEY_NoSymbol || xkb_keysym_get_name(sym,name,sizeof(name))<0 || !s->focus){return;}
	int len=snprintf(text,sizeof(text),"xkb_keymap {\n xkb_keycodes \"y\" { minimum = 8; maximum = 255; <K1> = 9; };\n"
		" xkb_types \"y\" { include \"complete\" };\n xkb_compat \"y\" { include \"complete\" };\n"
		" xkb_symbols \"y\" { key <K1> { [ %s ] }; };\n};\n",name);
	int fd=memfd_create("yamashell-type",MFD_CLOEXEC);
	if(fd<0 || len<0 || len>=(int)sizeof(text) || write(fd,text,(size_t)len+1)!=len+1){if(fd>=0){close(fd);}return;}
	uint32_t time=milliseconds();struct input_resource *i;bool ctrl=input_mods(s)&MOD_CTRL;
	wl_list_for_each(i,&s->keyboards,link){
		if(!same_client(i->resource,s->focus)){continue;}
		wl_keyboard_send_keymap(i->resource,WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1,fd,(uint32_t)len+1);
		wl_keyboard_send_modifiers(i->resource,wl_display_next_serial(s->display),ctrl ? 4 : 0,0,0,0);
		wl_keyboard_send_key(i->resource,wl_display_next_serial(s->display),time,1,WL_KEYBOARD_KEY_STATE_PRESSED);
		wl_keyboard_send_key(i->resource,wl_display_next_serial(s->display),time,1,WL_KEYBOARD_KEY_STATE_RELEASED);
		wl_keyboard_send_keymap(i->resource,WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1,s->keymap_fd,s->keymap_size);
		modifiers(s,i->resource,wl_display_next_serial(s->display));
	}
	close(fd);
	sticky_used(s);
}

void input_key(struct server *s,uint32_t time,uint32_t key,uint32_t state){
	if(key>KEY_MAX || state>1){return;}
	if(power_key(s,key,state)){return;}
	if(key==KEY_PICKUP_PHONE && (state ? s->answer_tab && !ui_call_shown(s) : s->answer_held)){key=KEY_TAB;s->answer_held=state;}
	if(state && s->key_vibra){haptics_key();}
	uint32_t n=0;
	while(n<s->npressed && s->pressed[n]!=key){n++;}
	if(state && n==s->npressed && n<256){s->pressed[s->npressed++]=key;}
	if(!state && n<s->npressed){s->pressed[n]=s->pressed[--s->npressed];}

	xkb_state_update_key(s->keys,key+8,state ? XKB_KEY_DOWN : XKB_KEY_UP);

	bool sticky=s->sticky && (key==KEY_LEFTSHIFT || key==KEY_RIGHTSHIFT || key==KEY_RIGHTALT),tapped=false;
	if(state){s->mod_tap=sticky ? key : 0;}
	else if(sticky && s->mod_tap==key){
		int *st=key==KEY_RIGHTALT ? &s->sticky_fn : &s->sticky_shift;
		*st=(*st+1)%3;s->mod_tap=0;tapped=true;
	}
	if(key==KEY_COMPOSE && ((state && !ui_locked(s)) || s->sym_grabbed)){sym_key(s,state);return;}
	bool held=s->sent[key/8]&1<<key%8;
	if(!state){s->sent[key/8]&=(unsigned char)~(1<<key%8);}
	if(ui_key(s,key,state) && (state || !held)){if(tapped){sticky_apply(s);}return;}
	if(key==KEY_TAB && !state && s->tab_grabbed){s->tab_grabbed=false;return;}
	if(state && key==KEY_TAB && xkb_state_mod_name_is_active(s->keys,XKB_MOD_NAME_ALT,XKB_STATE_MODS_EFFECTIVE)){
		s->tab_grabbed=true;
		struct surface *v;
		wl_list_for_each(v,&s->surfaces,link){if(v->mapped && !v->parent && v!=s->focus){surface_focus(v);break;}}
		return;
	}

	if(state){s->sent[key/8]|=(unsigned char)(1<<key%8);}
	uint32_t serial=wl_display_next_serial(s->display);
	struct input_resource *i;
	wl_list_for_each(i,&s->keyboards,link){if(same_client(i->resource,s->focus)){
		wl_keyboard_send_key(i->resource,serial,time,key,state);modifiers(s,i->resource,serial);
	}}
	if(tapped){sticky_apply(s);}
	else if(state && !modifier(key)){sticky_used(s);}
}

void input_key_send(struct server *s,uint32_t key,uint32_t state){
	uint32_t time=milliseconds();struct input_resource *i;
	wl_list_for_each(i,&s->keyboards,link){if(same_client(i->resource,s->focus)){
		if(state){modifiers(s,i->resource,wl_display_next_serial(s->display));}
		wl_keyboard_send_key(i->resource,wl_display_next_serial(s->display),time,key,state);
	}}
	if(!state){sticky_used(s);}
}

void input_key_tap(struct server *s,uint32_t key){
	uint32_t time=milliseconds();struct input_resource *i;
	for(int state=1;state>=0;state--){
		uint32_t serial=wl_display_next_serial(s->display);
		wl_list_for_each(i,&s->keyboards,link){if(same_client(i->resource,s->focus)){wl_keyboard_send_key(i->resource,serial,time,key,state);}}
	}
}

static struct surface *hit(struct server *s,double x,double y){
	struct surface *v;
	wl_list_for_each_reverse(v,&s->surfaces,link){
		int64_t vx,vy;surface_position(v,&vx,&vy);
		if(!v->cursor && surface_visible(v) && x>=vx+v->content_x && y>=vy+v->content_y && x<vx+v->content_x+v->width/v->scale && y<vy+v->content_y+v->height/v->scale){return v;}
	}
	return NULL;
}

void input_pointer(struct server *s,uint32_t time,double x,double y){
	if(power_pointer(s)){return;}
	if(x<0){x=0;}if(y<0){y=0;}if(x>=screen_w){x=screen_w-1;}if(y>=screen_h){y=screen_h-1;}
	s->pointer_x=x;s->pointer_y=y;
	if(s->cursor){s->cursor->x=(int)x-s->hotspot_x;s->cursor->y=(int)y-s->hotspot_y;schedule_repaint(s,true);}

	struct surface *v=hit(s,x,y);
	struct input_resource *i;int64_t vx=0,vy=0;
	if(v){surface_position(v,&vx,&vy);}
	uint32_t serial=wl_display_next_serial(s->display);
	
	wl_list_for_each(i,&s->pointers,link){
		struct wl_resource *r=i->resource;
		if(s->pointer_focus!=v){
			if(same_client(r,s->pointer_focus)){wl_pointer_send_leave(r,serial,s->pointer_focus->resource);}
			if(same_client(r,v)){wl_pointer_send_enter(r,serial,v->resource,wl_fixed_from_double(x-vx),wl_fixed_from_double(y-vy));}
		}
		if(same_client(r,v)){wl_pointer_send_motion(r,time,wl_fixed_from_double(x-vx),wl_fixed_from_double(y-vy));}
		if(wl_resource_get_version(r)>=5){wl_pointer_send_frame(r);}
	}
	s->pointer_focus=v;
}

void input_button(struct server *s,uint32_t time,uint32_t button,uint32_t state){
	if(power_key(s,button,state)){return;}
	struct surface *v=s->pointer_focus;
	if(state && v){struct surface *root=v;while(root->parent){root=root->parent;}surface_focus(root);}

	struct input_resource *i;
	uint32_t serial=wl_display_next_serial(s->display);
	wl_list_for_each(i,&s->pointers,link){if(same_client(i->resource,v)){
		wl_pointer_send_button(i->resource,serial,time,button,state);
		if(wl_resource_get_version(i->resource)>=5){wl_pointer_send_frame(i->resource);}
	}}
}
void input_touch(struct server *s,uint32_t time,int id,double x,double y,int state){
	if(power_touch(s,id,state)){return;}
	if(ui_touch(s,id,x,y,state)){return;}
	if(state==1 && (!s->ntouches || !s->touch_focus)){
		s->ntouches=0;
		struct surface *v=hit(s,x,y);if(!v){return;}
		s->touch_focus=v;struct surface *root=v;while(root->parent){root=root->parent;}surface_focus(root);
	}

	if(state==1){s->ntouches++;}
	if(state==0 && s->ntouches>0){s->ntouches--;}
	struct surface *v=s->touch_focus;
	if(!v){return;}
	int64_t vx,vy;surface_position(v,&vx,&vy);
	uint32_t serial=wl_display_next_serial(s->display);
	struct input_resource *i;

	wl_list_for_each(i,&s->touches,link){if(same_client(i->resource,v)){
		if(state==1){wl_touch_send_down(i->resource,serial,time,v->resource,id,wl_fixed_from_double(x-vx),wl_fixed_from_double(y-vy));}
		else if(state==0){wl_touch_send_up(i->resource,serial,time,id);}
		else{wl_touch_send_motion(i->resource,time,id,wl_fixed_from_double(x-vx),wl_fixed_from_double(y-vy));}
		wl_touch_send_frame(i->resource);
	}}
	if(!s->ntouches){s->touch_focus=NULL;}
}

static void cursor(struct wl_client *c,struct wl_resource *r,uint32_t serial,struct wl_resource *surface,int32_t x,int32_t y){
	(void)c;(void)serial;
	struct server *s=((struct input_resource *)wl_resource_get_user_data(r))->server;
	if(!same_client(r,s->pointer_focus)){return;}

	struct surface *v=surface ? wl_resource_get_user_data(surface) : NULL;
	if(v && (v->xdg || v->subsurface)){wl_resource_post_error(r,WL_POINTER_ERROR_ROLE,"surface already has a role");return;}
	if(s->cursor && s->cursor!=v){s->cursor->mapped=false;}
	s->cursor=v;s->hotspot_x=x;s->hotspot_y=y;

	if(v){v->cursor=true;v->x=(int)s->pointer_x-x;v->y=(int)s->pointer_y-y;}
	schedule_repaint(s,true);
}

static const struct wl_pointer_interface pointer_impl={.set_cursor=cursor,.release=destroy};
static const struct wl_keyboard_interface keyboard_impl={.release=destroy};
static const struct wl_touch_interface touch_impl={.release=destroy};
static void get_pointer(struct wl_client *c,struct wl_resource *r,uint32_t id){
	struct server *s=wl_resource_get_user_data(r);new_resource(c,&wl_pointer_interface,wl_resource_get_version(r),id,&s->pointers,&pointer_impl,s);
}

static void get_keyboard(struct wl_client *c,struct wl_resource *r,uint32_t id){
	struct server *s=wl_resource_get_user_data(r);
	struct wl_resource *k=new_resource(c,&wl_keyboard_interface,wl_resource_get_version(r),id,&s->keyboards,&keyboard_impl,s);
	if(!k){return;}
	wl_keyboard_send_keymap(k,WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1,s->keymap_fd,s->keymap_size);
	if(wl_resource_get_version(k)>=4){wl_keyboard_send_repeat_info(k,s->repeat_rate,s->repeat_delay);}
	if(same_client(k,s->focus)){keyboard_enter(s,k,wl_display_next_serial(s->display));}
}

static void get_touch(struct wl_client *c,struct wl_resource *r,uint32_t id){
	struct server *s=wl_resource_get_user_data(r);new_resource(c,&wl_touch_interface,wl_resource_get_version(r),id,&s->touches,&touch_impl,s);
}

static const struct wl_seat_interface seat_impl={.get_pointer=get_pointer,.get_keyboard=get_keyboard,.get_touch=get_touch,.release=destroy};
static void bind_seat(struct wl_client *c,void *data,uint32_t ver,uint32_t id){
	struct wl_resource *r=wl_resource_create(c,&wl_seat_interface,ver,id);wl_resource_set_implementation(r,&seat_impl,data,NULL);
	wl_seat_send_capabilities(r,WL_SEAT_CAPABILITY_KEYBOARD|WL_SEAT_CAPABILITY_POINTER|WL_SEAT_CAPABILITY_TOUCH);
	if(ver>=2){wl_seat_send_name(r,"e6");}
}

static double absolute(int value,struct input_absinfo *info,int size){
	return info->maximum>info->minimum ? (double)(value-info->minimum)*(size-1)/(info->maximum-info->minimum) : 0;
}

static int device_read(int fd,uint32_t mask,void *data){
	struct device *d=data;struct server *s=d->server;struct input_event events[32];ssize_t n;
	(void)mask;
	while((n=read(fd,events,sizeof(events)))>0){for(size_t j=0;j<(size_t)n/sizeof(*events);j++){
		struct input_event *e=&events[j];uint32_t time=(uint32_t)(e->input_event_sec*1000+e->input_event_usec/1000);
		if(e->type==EV_KEY && (e->code<BTN_MISC || (e->code>=KEY_OK && e->code<BTN_DPAD_UP))){if(e->value!=2){input_key(s,time,e->code,e->value);}}
		else if(e->type==EV_KEY && e->code>=BTN_MOUSE && e->code<=BTN_TASK){input_button(s,time,e->code,e->value);}
		else if(e->type==EV_REL){
			if(e->code==REL_X){input_pointer(s,time,s->pointer_x+e->value,s->pointer_y);}
			if(e->code==REL_Y){input_pointer(s,time,s->pointer_x,s->pointer_y+e->value);}
		}
		else if(e->type==EV_ABS){
			if(e->code==ABS_MT_SLOT){d->slot=e->value>=0 && e->value<16 ? e->value : 0;}
			else if(e->code==ABS_MT_TRACKING_ID){d->slots[d->slot].id=e->value;d->slots[d->slot].down=e->value>=0;d->slots[d->slot].changed=true;}
			else if(e->code==ABS_MT_POSITION_X){d->slots[d->slot].x=e->value;d->slots[d->slot].changed=true;}
			else if(e->code==ABS_MT_POSITION_Y){d->slots[d->slot].y=e->value;d->slots[d->slot].changed=true;}
		}
		else if(e->type==EV_SW && e->code==SW_HEADPHONE_INSERT){
			if(e->value){ui_headphones_connected(s);}
		}
		else if(e->type==EV_SYN && e->code==SYN_REPORT){
			for(int k=0;k<16;k++){if(d->slots[k].changed){
				int state=d->slots[k].down ? (d->slots[k].was_down ? 2 : 1) : 0;
				input_touch(s,time,k,absolute(d->slots[k].x,&d->abs_x,screen_w),absolute(d->slots[k].y,&d->abs_y,screen_h),state);
				d->slots[k].was_down=d->slots[k].down;d->slots[k].changed=false;
			}}
		}
	}}
	if(n==0 || (n<0 && errno!=EAGAIN && errno!=EINTR)){
		wl_event_source_remove(d->source);wl_list_remove(&d->link);close(d->fd);free(d);
	}
	return 0;
}

static const struct{const char *name,*layout,*variant;}keyboards[]={{"ru","e6,e6",",ru"},{"en","e6","en"},{"fi","e6","fi"}};

static int number(const char *key,int def,int lo,int hi){
	char v[16];int n=config_get(key,v,sizeof(v)) ? atoi(v) : def;
	return n<lo || n>hi ? def : n;
}

static void typing_settings(struct server *s){
	int rate=number("key_repeat",1,0,1) ? number("repeat_rate",20,1,60) : 0,delay=number("repeat_delay",500,100,2000);
	struct input_resource *i;
	s->answer_tab=number("answer_tab",1,0,1);s->key_vibra=number("key_vibra",0,0,1);s->suggest=number("suggest",1,0,1);
	if(rate==s->repeat_rate && delay==s->repeat_delay){return;}
	s->repeat_rate=rate;s->repeat_delay=delay;
	wl_list_for_each(i,&s->keyboards,link){if(wl_resource_get_version(i->resource)>=4){wl_keyboard_send_repeat_info(i->resource,rate,delay);}}
}

void input_keymap(struct server *s){
	char kb[8]="",sw[16]="",st[8]="";
	config_get("keyboard",kb,sizeof(kb));config_get("layout_switch",sw,sizeof(sw));config_get("sticky_keys",st,sizeof(st));
	s->sym_shift=!strcmp(sw,"shift_sym");
	s->sticky=strcmp(st,"off")!=0;
	if(!s->sticky && s->keymap && (s->sticky_shift || s->sticky_fn)){s->sticky_shift=s->sticky_fn=0;sticky_apply(s);}
	typing_settings(s);
	int k=0;
	for(int i=0;i<(int)(sizeof(keyboards)/sizeof(*keyboards));i++){if(!strcmp(kb,keyboards[i].name)){k=i;}}
	if(s->keymap && !strcmp(s->keyboard,keyboards[k].name)){return;}
	struct xkb_rule_names names={.layout=keyboards[k].layout,.variant=keyboards[k].variant,.options="lv3:ralt_switch"};
#ifdef YAMASHELL_HOST
	if(!getenv("XKB_CONFIG_EXTRA_PATH")){names.layout="us";names.variant=NULL;names.options=NULL;}
#endif
	struct xkb_keymap *map=xkb_keymap_new_from_names(s->xkb,&names,XKB_KEYMAP_COMPILE_NO_FLAGS);
	if(!map){names.layout="us";names.variant=NULL;names.options=NULL;map=xkb_keymap_new_from_names(s->xkb,&names,XKB_KEYMAP_COMPILE_NO_FLAGS);}
	if(!map){fprintf(stderr,"yamashell: cannot compile keymap\n");if(!s->keymap){exit(1);}return;}

	char *text=xkb_keymap_get_as_string(map,XKB_KEYMAP_FORMAT_TEXT_V1);
	size_t size=text ? strlen(text)+1 : 0;
	int fd=text ? memfd_create("yamashell-keymap",MFD_CLOEXEC|MFD_ALLOW_SEALING) : -1;
	if(fd<0 || ftruncate(fd,size) || write(fd,text,size)!=(ssize_t)size){
		perror("keymap");free(text);if(fd>=0){close(fd);}xkb_keymap_unref(map);
		if(!s->keymap){exit(1);}
		return;
	}
	fcntl(fd,F_ADD_SEALS,F_SEAL_SHRINK|F_SEAL_GROW|F_SEAL_WRITE|F_SEAL_SEAL);free(text);
	if(s->keymap){close(s->keymap_fd);xkb_state_unref(s->keys);xkb_keymap_unref(s->keymap);}
	s->keymap=map;s->keys=xkb_state_new(map);s->keymap_fd=fd;s->keymap_size=size;s->sticky_shift=s->sticky_fn=0;
	snprintf(s->keyboard,sizeof(s->keyboard),"%s",keyboards[k].name);

	uint32_t serial=wl_display_next_serial(s->display);struct input_resource *i;
	wl_list_for_each(i,&s->keyboards,link){
		wl_keyboard_send_keymap(i->resource,WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1,s->keymap_fd,s->keymap_size);
		if(same_client(i->resource,s->focus)){modifiers(s,i->resource,serial);}
	}
	ui_language(s);
}

static const char *const codes[][2]={{"English","EN"},{"Russian","RU"},{"Finnish","FI"},{"Swedish","SV"}};

void input_layout(struct server *s,char *out,size_t n){
	const char *name=xkb_keymap_layout_get_name(s->keymap,xkb_state_serialize_layout(s->keys,XKB_STATE_LAYOUT_EFFECTIVE)),*code="EN";
	for(size_t i=0;name && i<sizeof(codes)/sizeof(*codes);i++){if(!strncmp(name,codes[i][0],strlen(codes[i][0]))){code=codes[i][1];}}
	snprintf(out,n,"%c%c",code[0]|32,code[1]|32);
}

void input_language(struct server *s,char *out,size_t n){
	char lang[4]="";
	const char *mode=s->sticky_fn ? "123" : s->sticky_shift==2 ? "ABC" : s->sticky_shift==1 ? "Abc" : "";
	const char *name=xkb_keymap_num_layouts(s->keymap)>1 ? xkb_keymap_layout_get_name(s->keymap,xkb_state_serialize_layout(s->keys,XKB_STATE_LAYOUT_EFFECTIVE)) : NULL;

	for(size_t i=0;name && !lang[0] && i<sizeof(codes)/sizeof(*codes);i++){if(!strncmp(name,codes[i][0],strlen(codes[i][0]))){snprintf(lang,sizeof(lang),"%s",codes[i][1]);}}
	if(name && !lang[0]){snprintf(lang,sizeof(lang),"%.2s",name);}
	snprintf(out,n,"%s%s%s",lang,lang[0] && mode[0] ? " " : "",mode);
}

void input_init(struct server *s){
	s->xkb=xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	input_keymap(s);
	s->sym_hold=wl_event_loop_add_timer(s->loop,sym_hold,s);

	wl_global_create(s->display,&wl_seat_interface,5,s,bind_seat);
	if(s->input_fd>=0){
		struct device *d=calloc(1,sizeof(*d));if(!d){abort();}d->fd=s->input_fd;d->server=s;
		d->abs_x.maximum=screen_w-1;d->abs_y.maximum=screen_h-1;
		fcntl(d->fd,F_SETFL,fcntl(d->fd,F_GETFL)|O_NONBLOCK);
		d->source=wl_event_loop_add_fd(s->loop,d->fd,WL_EVENT_READABLE,device_read,d);wl_list_insert(&s->devices,&d->link);
	}

	if(s->headless){return;}
	glob_t paths={0};glob("/dev/input/event*",0,NULL,&paths);
	for(size_t i=0;i<paths.gl_pathc;i++){
		int fd=open(paths.gl_pathv[i],O_RDONLY|O_NONBLOCK|O_CLOEXEC);if(fd<0){continue;}
		struct device *d=calloc(1,sizeof(*d));if(!d){close(fd);continue;}
		d->fd=fd;d->server=s;int clock=CLOCK_MONOTONIC;ioctl(fd,EVIOCSCLOCKID,&clock);
		ioctl(fd,EVIOCGABS(ABS_MT_POSITION_X),&d->abs_x);ioctl(fd,EVIOCGABS(ABS_MT_POSITION_Y),&d->abs_y);
		d->source=wl_event_loop_add_fd(s->loop,fd,WL_EVENT_READABLE,device_read,d);
		wl_list_insert(&s->devices,&d->link);fprintf(stderr,"yamashell: input %s\n",paths.gl_pathv[i]);
	}
	globfree(&paths);
}

void input_finish(struct server *s){
	struct device *d,*tmp;
	wl_list_for_each_safe(d,tmp,&s->devices,link){wl_event_source_remove(d->source);close(d->fd);wl_list_remove(&d->link);free(d);}
	wl_event_source_remove(s->sym_hold);
	close(s->keymap_fd);xkb_state_unref(s->keys);xkb_keymap_unref(s->keymap);xkb_context_unref(s->xkb);
}