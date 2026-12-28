// SPDX-License-Identifier: GPL-2.0-only
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <linux/input.h>
#include "app.h"
#include "field.h"
#include "haptics.h"
#include "i18n.h"
#include "ryui.h"

#define STACK 16
#define CHAIN 4096
#define PANES 8
#define BAR 64
#define GAP 12
#define STRIP 96
#define OVER 64
#define TABS_H 48
#define CELL 34
#define LONG_MS 450
enum{N_PAGE,N_PANE,N_ROW,N_SECTION,N_NOTE,N_HINT,N_GAP,N_LEVEL,N_HERO,N_BUTTONS,N_BUTTON,N_GRID,N_THUMB,N_FIELD,N_CANVAS,N_EMPTY,
	N_WHEELS,N_WHEEL,N_DIAL,N_DISPLAY,N_CELLS,N_PAD,N_BUBBLE,N_TOOLS,N_TOOL,N_LABEL};
enum{TAIL_NONE,TAIL_CHECK,TAIL_MARK,TAIL_CHEVRON,TAIL_SWITCH};
enum{G_NONE,G_TAP,G_SCROLL,G_PRESS,G_SLIDER,G_WHEEL,G_SWIPE,G_TAB,G_BACK,G_CANVAS};
/* where a finger went down on a node */
enum{Z_NODE,Z_SWITCH,Z_UP,Z_DOWN,Z_MORE};

struct ryui_node{
	int kind,nkids,cap,tail,v,cols,pw,ph,prev,tstyle,fixed,dock,tab,npanes,typed,fsize,input,sz;
	unsigned flags;
	long entry;
	ryui_node *parent,**kids,*action,*twin,*from,*fnode,*dflt;
	char *title,*sub,*line2,*alt,*alts[16];
	uint32_t icon,swatch,swatch2,tint;
	const unsigned char *px;
	bool on,dim,off,failed,big,seen,metered,stretch,autofocus,compact,spare,follow,bare,laid,scrolls,crowded,wrap,centre,shutter,video,armed,busy,full,over;
	float x,y,w,h,size,meter,cx,cy,bx,by,bw,fh,r0,r1,bar_h,bar_max,bar_gap;
	ryui_fn fn,sfn;void *data,*sdata;
	/* level, switch, dial: the value shown; thumb: pick in anim, fade in shown */
	struct spring shown,anim,grow,fade,tabx;
	struct ry_wheel wheel;struct ry_roll roll;struct ry_pad pad;
	struct field field;bool (*accept)(const char *);char *keep;
	void (*draw)(float x,float y,float w,float h);
	bool (*touch)(int state,double x,double y);
	/* a page */
	ryui_fn build,closed;void *build_data,*closed_data;
	bool (*step)(float dt);
	struct scroll scroll;struct spring slide;
	uint32_t poll,polled;
};

static ryui_node *stack[STACK],*held,*pnode;
static int depth,gesture,zone,tab_down=-1,pad_down=-1;
static bool keys,modal_was,dirty;
static struct spring press,knob;
static struct ry_drag drag;
static double down_x,down_y,last_x,last_y,vel;
static uint32_t down_ms,moved_ms;
static float wheel_from;
static char typed[8];

/* Material Icons codepoints */
static const uint16_t glyphs[]={
	[RYUI_I_ADD]=0xe145,[RYUI_I_ALARM]=0xe855,[RYUI_I_APPS]=0xe5c3,[RYUI_I_BACKSPACE]=0xe14a,[RYUI_I_BATTERY]=0xe1a4,[RYUI_I_BATTERY_CHARGING]=0xe1a3,[RYUI_I_BLUETOOTH]=0xe1a7,[RYUI_I_BRIGHTNESS]=0xe1ac,
	[RYUI_I_CALL]=0xe0b0,[RYUI_I_CALL_END]=0xe0b1,[RYUI_I_CAMERA]=0xe412,[RYUI_I_CHAT]=0xe0b7,[RYUI_I_CHECK]=0xe5ca,[RYUI_I_CLOSE]=0xe5cd,[RYUI_I_CODE]=0xe86f,[RYUI_I_COMPOSE]=0xe150,
	[RYUI_I_CONTACTS]=0xe0ba,[RYUI_I_DELETE]=0xe872,[RYUI_I_DEVELOPER]=0xe868,[RYUI_I_DIALPAD]=0xe0bc,[RYUI_I_DISK]=0xe1c2,[RYUI_I_DONE]=0xe877,[RYUI_I_DOWN]=0xe5cf,[RYUI_I_ERROR]=0xe001,
	[RYUI_I_FILE]=0xe873,[RYUI_I_FLASH]=0xe3e7,[RYUI_I_FLASH_OFF]=0xe3e6,[RYUI_I_FOLDER]=0xe2c7,[RYUI_I_GRAPHICS]=0xe30d,[RYUI_I_HISTORY]=0xe889,[RYUI_I_INFO]=0xe88e,[RYUI_I_KEYBOARD]=0xe312,
	[RYUI_I_LANGUAGE]=0xe894,[RYUI_I_LAP]=0xe55f,[RYUI_I_LOCK]=0xe897,[RYUI_I_MEMORY]=0xe1af,[RYUI_I_MORE]=0xe5d3,[RYUI_I_NIGHT]=0xef44,[RYUI_I_NOTIFICATIONS]=0xe7f4,[RYUI_I_OPEN]=0xe89e,
	[RYUI_I_PALETTE]=0xe40a,[RYUI_I_PARENT]=0xe5d8,[RYUI_I_PAUSE]=0xe034,[RYUI_I_PENDING]=0xe8b5,[RYUI_I_PERSON]=0xe7fd,[RYUI_I_PERSON_ADD]=0xe7fe,[RYUI_I_PLAY]=0xe037,[RYUI_I_PROCESSOR]=0xe322,
	[RYUI_I_RECORD]=0xe061,[RYUI_I_RESET]=0xe042,[RYUI_I_RINGTONE]=0xe0d1,[RYUI_I_SAVE]=0xe161,[RYUI_I_SECURITY]=0xe32a,[RYUI_I_SEND]=0xe163,[RYUI_I_SIM]=0xe32b,[RYUI_I_STOP]=0xe047,
	[RYUI_I_STOPWATCH]=0xe01b,[RYUI_I_STORAGE]=0xe1db,[RYUI_I_SWAP]=0xe8d4,[RYUI_I_SWITCH_CAMERA]=0xe41e,[RYUI_I_SYSTEM]=0xe875,[RYUI_I_TIMER]=0xe425,[RYUI_I_TORCH]=0xe25f,[RYUI_I_UP]=0xe5ce,
	[RYUI_I_VIBRATION]=0xe62d,[RYUI_I_VIDEO]=0xe04b,[RYUI_I_VOLUME]=0xe050,[RYUI_I_WALLPAPER]=0xe1bc,[RYUI_I_WIFI]=0xe63e,[RYUI_I_FONT]=0xe167,
	[RYUI_I_ROTATION]=0xe1c1,[RYUI_I_PROXIMITY]=0xe8f4,[RYUI_I_LIGHT]=0xe430,[RYUI_I_COMPASS]=0xe87a,[RYUI_I_ZOOM]=0xe8ff,
};
uint32_t ryui_glyph(int icon){return icon>0 && icon<(int)(sizeof(glyphs)/sizeof(*glyphs)) ? glyphs[icon] : 0;}

static char *copy(const char *s){return s ? strdup(s) : NULL;}

static ryui_node *add(ryui_node *parent,int kind){
	ryui_node *n=calloc(1,sizeof(*n));
	if(!n){abort();}
	n->kind=kind;n->parent=parent;n->prev=-1;n->dock=-1;n->tstyle=-1;
	n->grow=(struct spring){1,0,1};
	if(parent){
		if(parent->nkids==parent->cap){
			parent->cap=parent->cap ? parent->cap*2 : 16;
			parent->kids=realloc(parent->kids,sizeof(*parent->kids)*(size_t)parent->cap);
			if(!parent->kids){abort();}
		}
		parent->kids[parent->nkids++]=n;
	}
	return n;
}

static void release(ryui_node *n);
static void clear(ryui_node *n){for(int i=0;i<n->nkids;i++){release(n->kids[i]);}n->nkids=0;}
static void release(ryui_node *n){
	clear(n);free(n->kids);free(n->title);free(n->sub);free(n->line2);free(n->alt);free(n->keep);
	for(int i=0;i<16;i++){free(n->alts[i]);}
	if(n->action){release(n->action);}
	free(n);
}

static ryui_node *page_of(ryui_node *n){while(n->parent){n=n->parent;}return n;}
static ryui_node *view(ryui_node *p){return p->npanes ? p->kids[p->tab] : p;}
static ryui_node *view_of(ryui_node *n){while(n->parent && n->kind!=N_PANE){n=n->parent;}return n;}
static int style_of(int role){return role==RYUI_PRIMARY ? B_ACCENT : role==RYUI_DANGER ? B_DANGER : role==RYUI_PLAIN ? B_FLAT : B_TILE;}
static bool is_pad(const ryui_node *n){return n->kind==N_PAD;}
static ryui_node *find(ryui_node *v,bool (*want)(const ryui_node *));
static bool focusable(const ryui_node *n){
	return (n->kind==N_ROW && (n->fn || n->sfn)) || (n->kind==N_BUTTON && n->fn && !n->off) || (n->kind==N_LEVEL && n->v>=0) ||
		(n->kind==N_THUMB && n->fn) || n->kind==N_FIELD || n->kind==N_WHEEL;
}
static bool touchable(const ryui_node *n){return focusable(n) || n->kind==N_PAD || n->kind==N_TOOL || (n->kind==N_CANVAS && n->touch);}
/* left and right walk these, up and down leave them */
static bool row_of(const ryui_node *n){return n->parent && (n->parent->kind==N_BUTTONS || n->parent->kind==N_WHEELS || n->parent->kind==N_GRID);}

/* every node in order, or the focus chain: the page's action first */
static int walk(ryui_node *n,ryui_node **out,int count,bool all){
	for(int i=0;i<n->nkids;i++){
		ryui_node *k=n->kids[i];
		if((all || focusable(k)) && count<CHAIN){out[count++]=k;}
		count=walk(k,out,count,all);
	}
	return count;
}
static int chain(ryui_node *v,ryui_node **out){
	ryui_node *p=page_of(v);int c=0;
	if(p->action && focusable(p->action)){out[c++]=p->action;}
	return walk(v,out,c,false);
}
static int chain_index(ryui_node *v,ryui_node *n){
	ryui_node *c[CHAIN];int m=chain(v,c);
	for(int i=0;i<m;i++){if(c[i]==n){return i;}}
	return -1;
}
static bool editing(ryui_node *v){return v && v->fnode && v->fnode->kind==N_FIELD;}
/* a pad beside the field types for it */
static bool keyboard_up(ryui_node *p){ryui_node *v=view(p);return editing(v) && keyboard_height()>0 && !find(v,is_pad);}
static bool numeric_input(const ryui_node *f){return f->input==RYUI_NUMBER || f->input==RYUI_PHONE || f->input==RYUI_PIN;}

/* pages */
ryui_node *ryui_page(const char *title,bool big){ryui_node *p=add(NULL,N_PAGE);p->title=copy(title);p->big=big;return p;}
void ryui_page_build(ryui_node *p,ryui_fn build,void *data){p->build=build;p->build_data=data;}
void ryui_page_closed(ryui_node *p,ryui_fn closed,void *data){p->closed=closed;p->closed_data=data;}
void ryui_page_poll(ryui_node *p,uint32_t ms){p->poll=ms;p->polled=app_ms();}
void ryui_page_step(ryui_node *p,bool (*step)(float dt)){p->step=step;}
void ryui_page_bare(ryui_node *p){p->bare=true;}
ryui_node *ryui_page_action(ryui_node *p,int icon,const char *label,int role){
	ryui_node *n=add(NULL,N_BUTTON);n->parent=p;n->icon=ryui_glyph(icon);n->title=copy(label);n->v=role;
	if(p->action){release(p->action);}
	p->action=n;
	return n;
}
ryui_node *ryui_top(void){return depth ? stack[depth-1] : NULL;}
ryui_node *ryui_parent(ryui_node *n){return n->parent;}

ryui_node *ryui_tab(ryui_node *p,int icon,const char *name){
	if(p->npanes==PANES){abort();}
	ryui_node *n=add(p,N_PANE);n->icon=ryui_glyph(icon);n->title=copy(name);p->npanes++;
	return n;
}
int ryui_tab_index(ryui_node *p){return p->tab;}
void ryui_tab_show(ryui_node *p,int i){
	if(i<0 || i>=(p->npanes ? p->npanes : PANES)){spring_to(&p->tabx,p->tab);return;}
	p->tab=i;spring_to(&p->tabx,i);app_redraw();
}

void ryui_scroll_here(ryui_node *v){v->fixed=v->nkids;}
void ryui_scroll_to(ryui_node *v,float y){v->scroll.x=y;v->scroll.v=0;app_redraw();}
void ryui_dock(ryui_node *v){v->dock=v->nkids;}
void ryui_follow(ryui_node *v){v->follow=true;}
void ryui_stretch(ryui_node *n){n->stretch=true;}
void ryui_wrap(ryui_node *n){n->wrap=true;}
void ryui_autofocus(ryui_node *n){n->autofocus=true;}
void ryui_default(ryui_node *n){view_of(n)->dflt=n;}

static bool same(const char *a,const char *b){return (!a && !b) || (a && b && !strcmp(a,b));}

/* a rebuild keeps what moves */
static void inherit(ryui_node *a,ryui_node *b){
	a->twin=b;b->from=a;
	b->shown.x=a->shown.x;b->shown.v=a->shown.v;b->anim.x=a->anim.x;b->anim.v=a->anim.v;b->grow=a->grow;b->seen=a->seen;
	if(b->kind==N_BUTTON){
		if(a->v!=b->v){b->prev=a->v;b->fade=(struct spring){0,0,1};}
		else{b->prev=a->prev;b->fade=a->fade;}
	}
	if(b->kind==N_WHEEL){
		int want=b->v;b->wheel=a->wheel;b->v=a->v;
		if(want!=a->v){ry_wheel_to(&b->wheel,want);b->v=want;}
	}
	if(b->kind==N_WHEELS){b->entry=a->entry;b->typed=a->typed;}
	if(b->kind==N_DIAL){b->roll=a->roll;}
	if(b->kind==N_TOOLS){b->on=a->on;}
	if(b->kind==N_FIELD){
		unsigned len=(unsigned)strlen(b->field.value);
		b->field.cursor=a->field.cursor<=len ? a->field.cursor : len;
		free(b->keep);b->keep=a->keep;a->keep=NULL;
	}
	if(b->kind==N_PANE){b->scroll=a->scroll;b->laid=a->laid;}
}

static int collect(ryui_node *root,ryui_node **out){int c=0;if(root->action){out[c++]=root->action;}return walk(root,out,c,true);}

/* by kind and title in order, then the first of the kind under the same parent; the rest is new and fades in */
static void match(ryui_node *o,ryui_node *n,bool appear){
	static ryui_node *was[CHAIN],*now[CHAIN];
	int nw=collect(o,was),nn=collect(n,now),j=0;
	for(int i=0;i<nn;i++){
		ryui_node *b=now[i];
		for(int k=j;k<nw && k<j+32;k++){
			ryui_node *a=was[k];
			if(a->twin || a->kind!=b->kind || !same(a->title,b->title)){continue;}
			inherit(a,b);j=k+1;break;
		}
	}
	for(int i=0;i<nn;i++){
		ryui_node *b=now[i];
		if(b->from){continue;}
		for(int k=0;k<nw;k++){
			ryui_node *a=was[k];
			if(!a->twin && a->kind==b->kind && (a->parent==b->parent || (a->parent && a->parent->twin==b->parent))){inherit(a,b);break;}
		}
	}
	for(int i=0;i<nn;i++){
		ryui_node *b=now[i];
		if(!b->from && appear && (b->parent==n || (b->parent && b->parent->from))){b->grow=(struct spring){0,0,1};}
		if(b->kind==N_PANE && b->from && b->from->fnode){b->fnode=b->from->fnode->twin;}
	}
	for(int k=0;k<nw;k++){
		if(was[k]==held){held=was[k]->twin;if(!held){gesture=G_NONE;drag.on=false;}}
		if(was[k]==pnode){pnode=was[k]->twin;}
	}
	for(int i=0;i<nn;i++){now[i]->from=NULL;}
}

static void layout_page(ryui_node *p);

static void rebuild(ryui_node *p,bool appear){
	if(!p->build){return;}
	ryui_node old={0},*c[CHAIN],*focus=p->fnode;
	int at=p->npanes ? -1 : chain_index(p,focus);
	old.kind=N_PAGE;old.kids=p->kids;old.nkids=p->nkids;old.action=p->action;
	p->kids=NULL;p->nkids=p->cap=p->npanes=p->fixed=0;p->action=p->dflt=NULL;p->dock=-1;p->follow=false;
	p->build(p,p->build_data);
	if(p->tab>=p->npanes){p->tab=p->npanes ? p->npanes-1 : 0;}
	match(&old,p,appear);
	if(!p->npanes){
		p->fnode=focus ? focus->twin : NULL;
		if(focus && !p->fnode && keys && at>=0){int m=chain(p,c);p->fnode=m ? c[at<m ? at : m-1] : NULL;}
	}
	for(int i=0;i<old.nkids;i++){release(old.kids[i]);}
	free(old.kids);
	if(old.action){release(old.action);}
	layout_page(p);
}

/* a change waits for a safe moment: the end of a touch, a key or a step, the start of a frame */
static void settle(void){
	if(!dirty){return;}
	dirty=false;
	for(int i=0;i<depth;i++){rebuild(stack[i],true);}
	app_redraw();
}
void ryui_refresh(void){dirty=true;app_redraw();}

static void prime(ryui_node *f){if(f && f->kind==N_FIELD){free(f->keep);f->keep=strdup(f->field.value);field_end(&f->field);}}
static ryui_node *find(ryui_node *v,bool (*want)(const ryui_node *)){
	ryui_node *c[CHAIN];int m=walk(v,c,0,true);
	for(int i=0;i<m;i++){if(want(c[i])){return c[i];}}
	return NULL;
}
static bool is_autofocus(const ryui_node *n){return n->autofocus;}
static bool is_shift(const ryui_node *n){return n->kind==N_WHEELS && (n->flags&RYUI_SHIFT);}
static bool is_wheels(const ryui_node *n){return n->kind==N_WHEELS && n->nkids>0;}

void ryui_push(ryui_node *p){
	if(depth==STACK){release(p);return;}
	if(p->build){
		clear(p);
		if(p->action){release(p->action);p->action=NULL;}
		p->npanes=p->fixed=0;p->dock=-1;p->follow=false;p->dflt=NULL;
		p->build(p,p->build_data);
	}
	ryui_node *c[CHAIN];int m=collect(p,c);
	for(int i=0;i<m;i++){c[i]->shown.x=c[i]->shown.to;c[i]->anim.x=c[i]->anim.to;}
	for(int i=0;i<(p->npanes ? p->npanes : 1);i++){ryui_node *v=p->npanes ? p->kids[i] : p;v->fnode=find(v,is_autofocus);prime(v->fnode);}
	if(p->tab>=p->npanes){p->tab=0;}
	p->slide=depth ? (struct spring){0,0,1} : (struct spring){1,0,1};
	p->tabx=(struct spring){p->tab,0,p->tab};
	stack[depth++]=p;
	gesture=G_NONE;drag.on=false;held=NULL;
	app_redraw();
}

void ryui_back(void){
	ryui_node *p=ryui_top();
	if(!p){return;}
	if(depth==1){app_quit();return;}
	spring_to(&p->slide,0);pnode=NULL;
	if(!keys){view(stack[depth-2])->fnode=NULL;}
	app_redraw();
}

/* a field gives its text back as the focus leaves it */
static void leave_field(ryui_node *v,bool keep){
	ryui_node *f=v->fnode;
	if(!editing(v)){return;}
	if(!keep && f->keep){snprintf(f->field.value,f->field.capacity,"%s",f->keep);}
	v->fnode=NULL;
	if(keep && f->fn){f->fn(f,f->data);}
	dirty=true;
}

void ryui_focus(ryui_node *n){
	ryui_node *p=ryui_top();
	if(!p){return;}
	ryui_node *v=n ? view_of(n) : view(p);
	for(int i=0;n && i<p->npanes;i++){if(p->kids[i]==v && i!=p->tab){ryui_tab_show(p,i);}}
	if(v->fnode!=n){leave_field(v,true);}
	v->fnode=n;prime(n);
	app_redraw();
}

/* nodes */
ryui_node *ryui_row(ryui_node *v,const char *title,const char *sub){ryui_node *n=add(v,N_ROW);n->title=copy(title);n->sub=copy(sub);return n;}
void ryui_icon(ryui_node *n,int icon){n->icon=ryui_glyph(icon);}
void ryui_bitmap(ryui_node *n,const unsigned char *rgba){n->px=rgba;n->pw=n->ph=ryui_picture_px(RYUI_MEDIUM);}
void ryui_swatch(ryui_node *n,uint32_t top,uint32_t bottom){n->swatch=top;n->swatch2=bottom;}
void ryui_check(ryui_node *n,bool on){n->tail=TAIL_CHECK;n->on=on;}
void ryui_mark(ryui_node *n,bool on){n->tail=TAIL_MARK;n->on=on;}
void ryui_chevron(ryui_node *n){n->tail=TAIL_CHEVRON;}
void ryui_switch(ryui_node *n,bool on,ryui_fn fn,void *data){n->tail=TAIL_SWITCH;n->on=on;n->sfn=fn;n->sdata=data;n->shown=(struct spring){on,0,on};}
void ryui_dim(ryui_node *n){n->dim=true;}
void ryui_time(ryui_node *n){n->tstyle=RY_T_TIME;}
void ryui_tint(ryui_node *n,int role){n->tint=role==RYUI_DANGER ? C_ERROR : role==RYUI_GOOD ? C_GOOD : role==RYUI_PRIMARY ? C_ACCENT : 0;}
void ryui_meter(ryui_node *n,float f){n->metered=true;n->meter=f;}
ryui_node *ryui_section(ryui_node *v,const char *label){ryui_node *n=add(v,N_SECTION);n->title=copy(label);return n;}
void ryui_aside(ryui_node *n,const char *text){free(n->sub);n->sub=copy(text);}
ryui_node *ryui_note(ryui_node *v,const char *text){ryui_node *n=add(v,N_NOTE);n->title=copy(text);return n;}
ryui_node *ryui_hint(ryui_node *v,const char *text){ryui_node *n=add(v,N_HINT);n->title=copy(text);return n;}
ryui_node *ryui_label(ryui_node *v,const char *text){ryui_node *n=add(v,N_LABEL);n->title=copy(text);return n;}
void ryui_center(ryui_node *n){n->centre=true;}
static int label_style(const ryui_node *n){return n->sz==RYUI_SMALL ? RY_T_CAPTION : n->sz==RYUI_LARGE ? RY_T_CARD : RY_T_BODY;}

static char *domain;
void ryui_translations(const char *name,const char *dir){free(domain);domain=copy(name);i18n_bind(name,dir);}
bool ryui_translated(void){return domain;}
const char *ryui_tr(const char *text){return domain ? i18n_domain(domain,text) : i18n(text);}
const char *ryui_tr_n(const char *one,const char *many,unsigned long n){return domain ? i18n_domain_n(domain,one,many,n) : i18n_n(one,many,n);}
const char *ryui_weekday(int wday,bool short_name){return i18n_weekday(wday,short_name);}
const char *ryui_month(int mon){return i18n_month(mon);}
const char *ryui_month_short(int mon){return i18n_month_short(mon);}
ryui_node *ryui_space(ryui_node *v){ryui_node *n=add(v,N_GAP);n->size=20;return n;}

ryui_node *ryui_level(ryui_node *v,int icon,const char *title,int val){
	ryui_node *n=add(v,N_LEVEL);n->icon=ryui_glyph(icon);n->title=copy(title);n->v=val;
	n->shown=(struct spring){val<0 ? 0 : val,0,val<0 ? 0 : val};
	return n;
}
int ryui_value(ryui_node *n){return n->v;}
void ryui_level_set(ryui_node *n,int val){n->v=val;n->shown.to=val<0 ? 0 : val;}

static float hero_size(int size){return size==RYUI_LARGE ? 150 : 72;}
int ryui_picture_px(int size){return PX(size==RYUI_MEDIUM ? RY_TILE : hero_size(size));}
void ryui_caps(struct ryui_caps *c){
	struct ryui_caps now={c->size,app_w,app_h,app_scale,app_h>app_w,app_touchscreen(),app_hardware_keyboard(),true,true};
	memcpy(c,&now,c->size<sizeof(now) ? c->size : sizeof(now));
}

ryui_node *ryui_hero(ryui_node *v,int size,const unsigned char *rgba,int icon,const char *title,const char *line1,const char *line2){
	ryui_node *n=add(v,N_HERO);n->size=hero_size(size);n->px=rgba;n->pw=ryui_picture_px(size);n->icon=ryui_glyph(icon);n->title=copy(title);n->sub=copy(line1);n->line2=copy(line2);
	return n;
}

ryui_node *ryui_buttons(ryui_node *v){ryui_node *n=add(v,N_BUTTONS);n->bar_h=RY_BUTTON;n->bar_gap=16;return n;}
void ryui_bar(ryui_node *bar,int kind){
	static const float sizes[][3]={[RYUI_FILL]={RY_BUTTON,0,16},[RYUI_CENTER]={RY_BUTTON,-120,16},[RYUI_CHIPS]={36,-36,6},[RYUI_MAIN]={46,3*RY_KEY_W+20,10}};
	bar->bar_h=sizes[kind][0];bar->bar_max=sizes[kind][1];bar->bar_gap=sizes[kind][2];
}
ryui_node *ryui_button(ryui_node *parent,int icon,const char *label,int role){ryui_node *n=add(parent,N_BUTTON);n->icon=ryui_glyph(icon);n->title=copy(label);n->v=role;return n;}
void ryui_compact(ryui_node *n){n->compact=true;}
void ryui_alt(ryui_node *n,const char *label){free(n->alt);n->alt=copy(label);}

ryui_node *ryui_grid(ryui_node *v,int cols){ryui_node *n=add(v,N_GRID);n->cols=cols<1 ? 1 : cols;return n;}
ryui_node *ryui_thumb(ryui_node *grid,const unsigned char *rgb,int pw,int ph,bool failed,bool picked){
	ryui_node *n=add(grid,N_THUMB);n->px=rgb;n->pw=pw;n->ph=ph;n->failed=failed;n->on=picked;
	n->anim.to=picked ? 1 : 0;n->shown.to=rgb ? 1 : 0;
	return n;
}
void ryui_grid_full(ryui_node *grid){grid->full=true;}
void ryui_thumb_label(ryui_node *n,int icon,const char *text){n->icon=ryui_glyph(icon);free(n->sub);n->sub=copy(text);}
static float grid_gap(const ryui_node *grid){return grid->full ? 3 : GAP;}
static float thumb_w(const ryui_node *grid){return (app_w-(grid->full ? 0 : 32)-(grid->cols-1)*grid_gap(grid))/(float)grid->cols;}
static float thumb_h(const ryui_node *grid){return grid->full ? thumb_w(grid) : thumb_w(grid)*app_h/app_w;}
void ryui_thumb_size(ryui_node *grid,int *pw,int *ph){*pw=PX(thumb_w(grid));*ph=PX(thumb_h(grid));}
bool ryui_visible(ryui_node *n){return n->seen;}
/* a row up or down, into the next grid at about the same column */
static int thumb_next(ryui_node **c,int m,int i,int d){
	ryui_node *g=c[i]->parent;int a=i,b=i,cols=g->cols;
	while(a>0 && c[a-1]->parent==g){a--;}
	while(b+1<m && c[b+1]->parent==g){b++;}
	int col=(i-a)%cols,row=(i-a)/cols,last=(b-a)/cols;
	if(d>0 && row<last){return i+cols<b ? i+cols : b;}
	if(d<0 && row>0){return i-cols;}
	int j=d>0 ? b+1 : a-1;
	if(j<0 || j>=m || c[j]->kind!=N_THUMB){return j;}
	int lo=j,hi=j;
	while(lo>0 && c[lo-1]->parent==c[j]->parent){lo--;}
	while(hi+1<m && c[hi+1]->parent==c[j]->parent){hi++;}
	if(d<0){lo+=(hi-lo)/c[j]->parent->cols*c[j]->parent->cols;}
	return lo+col<hi ? lo+col : hi;
}

ryui_node *ryui_wheels(ryui_node *v,const char *sep,unsigned flags){ryui_node *n=add(v,N_WHEELS);n->title=copy(sep);n->flags=flags;n->stretch=true;return n;}
ryui_node *ryui_wheel(ryui_node *wheels,int count,int val,const char *unit){
	ryui_node *n=add(wheels,N_WHEEL);n->title=copy(unit);n->wheel.n=count;n->v=val;
	ry_wheel_jump(&n->wheel,val);
	return n;
}
ryui_node *ryui_dial(ryui_node *v,float f,const char *text,const char *caption){
	ryui_node *n=add(v,N_DIAL);n->title=copy(text);n->sub=copy(caption);n->shown=(struct spring){f,0,f};n->stretch=true;
	return n;
}
ryui_node *ryui_display(ryui_node *v,const char *text){ryui_node *n=add(v,N_DISPLAY);n->title=copy(text);return n;}
ryui_node *ryui_cells(ryui_node *v,const char *left,const char *mid,const char *right){
	ryui_node *n=add(v,N_CELLS);n->title=copy(left);n->sub=copy(mid);n->line2=copy(right);
	return n;
}
ryui_node *ryui_pad(ryui_node *v,const char *keys_,const char *const *alts){
	ryui_node *n=add(v,N_PAD);n->title=copy(keys_);n->stretch=true;
	for(size_t i=0;alts && i<strlen(keys_) && i<16;i++){n->alts[i]=copy(alts[i]);}
	return n;
}
const char *ryui_typed(ryui_node *pad){(void)pad;return typed;}
ryui_node *ryui_bubble(ryui_node *v,const char *text,const char *status,int icon,bool outgoing){
	ryui_node *n=add(v,N_BUBBLE);n->title=copy(text);n->sub=copy(status);n->icon=ryui_glyph(icon);n->on=outgoing;
	return n;
}

ryui_node *ryui_field(ryui_node *v,const char *label,char *value,unsigned capacity,const char *placeholder,bool (*accept)(const char *)){
	ryui_node *n=add(v,N_FIELD);n->title=copy(label);n->sub=copy(placeholder);n->accept=accept;n->fh=40;n->fsize=17;
	field_init(&n->field,value,capacity,false);
	return n;
}
/* a field's box and text from its size and input */
static void metrics(ryui_node *n){
	static const float boxes[][2]={[RYUI_MEDIUM]={40,17},[RYUI_SMALL]={36,18},[RYUI_LARGE]={52,26}};
	n->fh=n->input==RYUI_MULTILINE ? 76 : boxes[n->sz][0];n->fsize=(int)boxes[n->sz][1];n->field.numeric=numeric_input(n);
}
void ryui_input(ryui_node *n,int kind){n->input=kind;metrics(n);}
void ryui_size(ryui_node *n,int size){n->sz=size;if(n->kind==N_FIELD){metrics(n);}}
void ryui_submit(ryui_node *f,ryui_fn fn,void *data){f->sfn=fn;f->sdata=data;}
void ryui_erase(ryui_node *f){field_end(&f->field);field_key(&f->field,KEY_BACKSPACE);dirty=true;app_redraw();}

ryui_node *ryui_canvas(ryui_node *v,float h,void (*draw)(float x,float y,float w,float h)){ryui_node *n=add(v,N_CANVAS);n->size=fabsf(h);n->stretch=h<0;n->draw=draw;return n;}
void ryui_canvas_touch(ryui_node *n,bool (*touch)(int state,double x,double y)){n->touch=touch;}
ryui_node *ryui_empty(ryui_node *v,int icon,const char *label){ryui_node *n=add(v,N_EMPTY);n->icon=ryui_glyph(icon);n->title=copy(label);n->stretch=true;return n;}

ryui_node *ryui_tools(ryui_node *p){return add(p,N_TOOLS);}
ryui_node *ryui_tool(ryui_node *t,int icon,const char *label,bool lit){ryui_node *n=add(t,N_TOOL);n->icon=ryui_glyph(icon);n->title=copy(label);n->on=lit;return n;}
void ryui_spare(ryui_node *n){n->spare=true;}
float ryui_tools_over(ryui_node *t){t->over=true;t->shown.to=1;return OVER;}
void ryui_shutter(ryui_node *n,bool video,bool on,bool busy){n->shutter=true;n->video=video;n->armed=on;n->busy=busy;}

void ryui_on(ryui_node *n,ryui_fn fn,void *data){n->fn=fn;n->data=data;}
void ryui_disable(ryui_node *n){n->off=true;}

/* layout: a view top to bottom, sizes from the content; the stretched nodes share what is left */
static ryui_node *tools_of(ryui_node *p){
	for(int i=0;!p->npanes && i<p->nkids;i++){if(p->kids[i]->kind==N_TOOLS){return p->kids[i];}}
	return NULL;
}
bool ryui_tools_open(void){ryui_node *p=ryui_top(),*t=p ? tools_of(p) : NULL;return t && t->crowded && t->on;}

static float tabs_y(const ryui_node *p){return p->title ? (p->big ? 56 : RY_HEADER) : 8;}
static float tabs_w(void){return fminf(app_w-24,480);}
static float content_top(const ryui_node *p){
	if(p->bare){return 0;}
	if(p->npanes){return tabs_y(p)+TABS_H;}
	return p->title ? RY_HEADER : 16;
}
/* a big title scrolls away with the page */
static bool title_scrolls(const ryui_node *p){return p->big && !p->npanes && !p->fixed;}
static int tail_of(const ryui_node *n){
	return n->tail==TAIL_CHECK || (n->tail==TAIL_MARK && n->on) ? RY_TAIL_CHECK : n->tail==TAIL_CHEVRON ? RY_TAIL_CHEVRON : n->tail==TAIL_SWITCH ? RY_TAIL_SWITCH : RY_TAIL_NONE;
}
static float row_h(const ryui_node *n,float w){
	if(n->wrap && n->sub){return ry_list_row_height(&(struct ry_item){.sub=n->sub,.icon=n->icon,.bitmap=n->px,.swatch=n->swatch,.tail=tail_of(n),.wrap=true},w);}
	return n->sub || n->icon || n->px || n->swatch ? RY_ROW : RY_ROW_SHORT;
}
/* as big as the height allows, smaller when the numerals would not fit across */
static int display_size(const ryui_node *n,float w){
	float s=n->size>0 ? n->size : clampf((app_h-56)*.2f,40,64),tw=ry_text(F_LIGHT,0,0,n->title ? n->title : "",(int)s,C_WHITE,0,0);
	return (int)(tw>w-32 ? floorf(s*(w-32)/tw) : s);
}

static float natural(ryui_node *n,float w,bool first){
	float g=clampf(n->grow.x,0,1);
	switch(n->kind){
	case N_ROW:return row_h(n,w)*g;
	case N_SECTION:return (first ? (n->parent && n->parent->kind==N_PANE ? 12 : 0) : 20)+18;
	case N_NOTE:return 9+ry_paragraph_height(RY_T_SUB,w-40,n->title);
	case N_HINT:return 30;
	case N_LABEL:return 10+ry_paragraph_height(label_style(n),w-40,n->title);
	case N_GAP:case N_CANVAS:return n->size>0 ? n->size : 0;
	case N_LEVEL:return RY_LEVEL;
	case N_HERO:return ry_hero_height(w,n->size,n->sub,n->line2)+24;
	case N_FIELD:return (n->title ? 44 : 8)+n->fh+(n->title ? 10 : 8);
	case N_EMPTY:return 140;
	case N_BUTTONS:return n->bar_h+20;
	case N_GRID:return (n->nkids+n->cols-1)/n->cols*(thumb_h(n)+grid_gap(n))+4;
	case N_WHEELS:return (app_h>=314 ? 5 : 3)*34+12;
	case N_DIAL:return 160;
	case N_DISPLAY:return display_size(n,w)+24;
	case N_CELLS:return CELL*g;
	case N_PAD:return 4*40+3*10+8;
	case N_BUBBLE:{float bw,bh;ry_bubble_size(n->title,w-71,&bw,&bh);return (bh+8)*g;}
	}
	return 0;
}
static float most(const ryui_node *n){return n->kind==N_WHEELS ? 5*40+12 : n->kind==N_PAD ? 4*RY_KEY_H+3*10+8 : 1e9f;}

static void place_bar(ryui_node *n){
	int k=n->nkids<BAR ? n->nkids : BAR,flex=0;
	float wid[BAR],bh=n->bar_h,gap=n->bar_gap,avail=n->w-32,fixedw=0,total=0,gaps=gap*(k>1 ? k-1 : 0);
	for(int i=0;i<k;i++){
		ryui_node *b=n->kids[i];
		if(b->compact || n->bar_max<0){wid[i]=b->title ? ry_button_width(b->icon,b->title,bh,n->bar_max<0 ? -n->bar_max : bh) : bh;fixedw+=wid[i];}
		else{wid[i]=-1;flex++;}
	}
	float share=flex ? fmaxf(0,(avail-fixedw-gaps)/flex) : 0;
	if(n->bar_max>0){share=fminf(share,n->bar_max);}
	for(int i=0;i<k;i++){if(wid[i]<0){wid[i]=share;}total+=wid[i];}
	if(total+gaps>avail && total>0){float s=fmaxf(0,avail-gaps)/total;for(int i=0;i<k;i++){wid[i]*=s;}total*=s;}
	float x=n->x+(n->w-total-gaps)/2;
	for(int i=0;i<k;i++){ryui_node *b=n->kids[i];b->x=x;b->y=n->y+2;b->w=wid[i];b->h=bh;b->scrolls=n->scrolls;x+=wid[i]+gap;}
}

static void place_wheels(ryui_node *n){
	int k=n->nkids;
	if(!k){return;}
	float room=n->h-12;int rows=room>=170 ? 5 : 3;float rh=fminf(40,room/rows);
	float arw=n->flags&RYUI_ARROWS ? 46 : 0,gap=n->title ? 20 : 12;
	float ww=fminf(86,(n->w-32-2*arw-(k-1)*gap)/k),x0=n->x+(n->w-(k*ww+(k-1)*gap))/2;
	n->cols=rows;n->size=rh;
	for(int i=0;i<k;i++){
		ryui_node *b=n->kids[i];
		b->cx=x0+i*(ww+gap)+ww/2;b->size=ww;b->cols=rows;b->fh=rh;
		b->x=b->cx-ww/2-(i==0 ? arw : 0);b->w=ww+(i==0 ? arw : 0)+(i==k-1 ? arw : 0);
		b->y=n->y+6;b->h=rows*rh;b->scrolls=n->scrolls;
	}
}

static void place_field(ryui_node *n){
	float bx=n->x+16,by=n->y+(n->title ? 44 : 8),bw=n->w-32;
	for(int i=n->nkids-1;i>=0;i--){
		/* a tall one stacks its icon over the label */
		ryui_node *b=n->kids[i];float w=!b->title ? n->fh : b->icon && n->fh>=64 ? fmaxf(n->fh*.92f,ry_label_width(RY_T_CAPTION,b->title)+16) : ry_button_width(b->icon,b->title,n->fh,60);
		b->x=bx+bw-w;b->y=by;b->w=w;b->h=n->fh;b->scrolls=n->scrolls;bw-=w+8;
	}
	n->bx=bx;n->by=by;n->bw=bw;
}

static void place(ryui_node *n,float x,float y,float w,float h,bool sc){
	n->x=x;n->y=y;n->w=w;n->h=h;n->scrolls=sc;
	switch(n->kind){
	case N_BUTTONS:place_bar(n);break;
	case N_WHEELS:place_wheels(n);break;
	case N_FIELD:place_field(n);break;
	case N_PAD:ry_pad_place(&n->pad,x,y+4,x+w,y+h-4);break;
	case N_GRID:{
		float tw=thumb_w(n),th=thumb_h(n),gap=grid_gap(n),in=n->full ? 0 : 16;
		for(int k=0;k<n->nkids;k++){ryui_node *t=n->kids[k];t->x=x+in+(k%n->cols)*(tw+gap);t->y=y+(k/n->cols)*(th+gap);t->w=tw;t->h=th;t->scrolls=sc;}
		break;
	}
	}
}

static float sized(ryui_node *n,float w,bool first,float extra){
	float h=natural(n,w,first);
	return n->stretch ? fminf(most(n),h+extra) : h;
}

static void layout_view(ryui_node *v,float top,float clip,float bottom,float w){
	int n=v->nkids,f=v->fixed<n ? v->fixed : n,d=v->dock<0 || v->dock>n ? n : v->dock;
	if(d<f){d=f;}
	float y=top;
	for(int i=0;i<f;i++){ryui_node *k=v->kids[i];if(k->kind==N_TOOLS){continue;}float h=natural(k,w,i==0);place(k,0,y,w,h,false);y+=h;}
	float r0=y,dh=0,used=0,total=0;int ns=0;
	for(int i=d;i<n;i++){if(v->kids[i]->kind!=N_TOOLS){dh+=natural(v->kids[i],w,false);}}
	float r1=bottom-dh;
	for(int i=f;i<d;i++){ryui_node *k=v->kids[i];if(k->kind==N_TOOLS){continue;}used+=natural(k,w,i==0);ns+=k->stretch;}
	float extra=ns ? fmaxf(0,r1-r0-used)/ns : 0;
	for(int i=f;i<d;i++){ryui_node *k=v->kids[i];if(k->kind!=N_TOOLS){total+=sized(k,w,i==0,extra);}}
	y=r0+(v->follow && total<r1-r0 ? r1-r0-total : 0);
	for(int i=f;i<d;i++){ryui_node *k=v->kids[i];if(k->kind==N_TOOLS){continue;}float h=sized(k,w,i==0,extra);place(k,0,y,w,h,true);y+=h;}
	bool end=!v->laid || v->scroll.x>=v->scroll.max-4;
	v->scroll.max=fmaxf(0,y+(d==n && !ns ? 12 : 0)-r1);
	if(v->follow && end && !drag.on){v->scroll.x=v->scroll.max;v->scroll.v=0;}
	y=r1;
	for(int i=d;i<n;i++){ryui_node *k=v->kids[i];if(k->kind==N_TOOLS){continue;}float h=natural(k,w,false);place(k,0,y,w,h,false);y+=h;}
	/* under a scrolling title the rows reach up to clip, never over the nodes pinned at the top */
	v->r0=f==0 && clip<r0 ? clip : r0;v->r1=r1;v->laid=true;
}

/* the tools along the short side: a more button for the spare ones when they do not fit, on a card over the view */
static void place_tools(ryui_node *t,float w,float bottom){
	bool wide=app_w>=app_h;int n=t->nkids,shown=0,spare=0;
	if(t->over){
		float each=fminf(84,(float)app_w/(n ? n : 1));
		t->crowded=false;
		for(int i=0;i<n;i++){
			ryui_node *b=t->kids[i];float r=b->shutter ? 30 : 22;
			b->cx=app_w/2.f+(i-(n-1)/2.f)*each;b->cy=app_h-OVER/2.f;b->size=r;b->x=b->cx-r;b->y=b->cy-r;b->w=b->h=2*r;
		}
		return;
	}
	t->crowded=n && (wide ? app_h : app_w)/(float)n<60;
	ryui_node *vis[BAR];
	for(int i=0;i<n && shown<BAR;i++){ryui_node *b=t->kids[i];if(t->crowded && b->spare){spare++;}else{vis[shown++]=b;}}
	int count=shown+(t->crowded ? 1 : 0);
	for(int i=0;i<count;i++){
		float along=(i+.5f)*(wide ? app_h : app_w)/count,across=(wide ? app_w : app_h)-STRIP/2.f,cx=wide ? across : along,cy=wide ? along : across;
		if(i==shown){t->cx=cx;t->cy=cy;continue;}
		ryui_node *b=vis[i];float r=b->shutter ? 30 : 22;
		b->cx=cx;b->cy=cy;b->size=r;b->x=cx-r;b->y=cy-r;b->w=b->h=2*r;
	}
	float pw=fminf(w-24,240),ph=spare*56+16;
	t->x=t->y=0;t->w=w;t->h=bottom;t->bx=(w-pw)/2;t->by=(bottom-ph)/2;t->bw=pw;t->fh=ph;
	for(int i=0,k=0;i<n;i++){
		ryui_node *b=t->kids[i];
		if(!t->crowded || !b->spare){continue;}
		if(t->on){b->cx=t->bx+34;b->cy=t->by+8+(k+.5f)*56;b->size=22;b->x=t->bx;b->y=t->by+8+k*56;b->w=pw;b->h=56;}
		else{b->x=b->y=-1e4f;b->w=b->h=0;}
		k++;
	}
}

static void layout_page(ryui_node *p){
	float w=app_w,bottom=app_h,top=content_top(p);ryui_node *t=tools_of(p);
	if(t && !t->over){if(app_w>=app_h){w=app_w-STRIP;}else{bottom=app_h-STRIP;}}
	if(keyboard_up(p)){bottom=app_h-keyboard_height();}
	for(int i=0;i<(p->npanes ? p->npanes : 1);i++){layout_view(p->npanes ? p->kids[i] : p,top,title_scrolls(p) ? 0 : top,bottom,w);}
	if(t){place_tools(t,w,bottom);}
	if(p->action){
		ryui_node *a=p->action;float h=40,aw=a->title ? ry_button_width(a->icon,a->title,h,96) : h;
		/* a title that would be cut keeps the room: the action goes round, its icon alone */
		float tx=p->big ? 16 : 68,tw=p->title ? ry_label_width(p->big ? RY_T_TITLE : RY_T_HEADER,p->title) : 0;
		a->crowded=a->title && a->icon && tx+tw+16>app_w-aw-12;
		if(a->crowded){aw=h;}
		a->x=app_w-aw-12;a->y=p->big ? (p->npanes ? 14 : 26) : 16;a->w=aw;a->h=h;a->scrolls=title_scrolls(p);
	}
	p->laid=true;
}

/* drawing */
static bool lined(const ryui_node *prev){return prev && (prev->kind==N_ROW || prev->kind==N_LEVEL || prev->kind==N_NOTE || prev->kind==N_GAP || prev->kind==N_FIELD);}

static void draw_button(ryui_node *n,float x,float y,float pressed,bool focus,float a){
	const char *label=n->title;
	if(label && n->alt && ry_label_width(n->h>=80 ? RY_T_BIG : n->h>=52 ? RY_T_ACTION : RY_T_BUTTON,label)+(n->icon ? 26 : 0)>n->w-12){label=n->alt;}
	if(n->off){a*=RY_OFF;}
	if((!label || n->crowded) && n->parent && n->parent->action==n){ry_round(x,y,n->h,n->icon,style_of(n->v),pressed>.5f,focus,a);return;}
	float f=clampf(n->fade.x,0,1);
	if(n->prev<0 || f>=1){ry_button(x,y,n->w,n->h,n->icon,label,style_of(n->v),pressed>.5f,focus,a);return;}
	/* the style it had fades into the new one */
	if(focus){ry_ring(x,y,n->w,n->h,RY_RADIUS,1);}
	ry_shape(x,y,n->w,n->h,RY_RADIUS,style_of(n->prev),pressed>.5f,a);
	ry_shape(x,y,n->w,n->h,RY_RADIUS,style_of(n->v),pressed>.5f,a*f);
	ry_button(x,y,n->w,n->h,n->icon,label,B_FLAT,false,false,a);
}

static void draw_wheels(ryui_node *v,ryui_node *n,float ox,float sy,float a){
	int k=n->nkids;
	if(!k){return;}
	ryui_node *first=n->kids[0],*last=n->kids[k-1];
	float cy=sy+n->y+6+n->cols*n->size/2;
	ry_wheel_band(ox+(first->cx+last->cx)/2,cy,last->cx-first->cx+first->size+12,n->size,a);
	for(int i=0;n->title && i<k-1;i++){ry_display(ox+(n->kids[i]->cx+n->kids[i+1]->cx)/2,cy+10,n->title,30,1,.7f*a);}
	if(!(n->flags&RYUI_ARROWS)){return;}
	for(int e=0;e<2;e++){
		ryui_node *w=e ? last : first;float ax=ox+(e ? w->cx+w->size/2+10 : w->cx-w->size/2-46);
		bool hot=w==pnode && press.x>.5f && v;
		ry_button(ax,cy-40,36,36,ryui_glyph(RYUI_I_UP),NULL,B_TILE,hot && zone==Z_UP,false,a);
		ry_button(ax,cy+4,36,36,ryui_glyph(RYUI_I_DOWN),NULL,B_TILE,hot && zone==Z_DOWN,false,a);
	}
}

static void draw_node(ryui_node *v,ryui_node *n,ryui_node *prev,float ox,float a0,bool front){
	float sy=n->scrolls ? -v->scroll.x : 0,x=ox+n->x,y=sy+n->y,a=a0*clampf(n->grow.x,0,1)*(n->dim ? RY_OFF : 1);
	bool focus=front && keys && n==v->fnode;
	float pressed=front && n==pnode ? press.x : 0;
	n->seen=y+n->h>0 && y<app_h;
	switch(n->kind){
	case N_ROW:{
		float k=clampf(n->shown.x,0,1);
		int tail=tail_of(n);
		if(n->tail==TAIL_SWITCH){a*=.45f+.55f*k;}
		struct ry_list l;ry_list_begin(&l,x,y,n->w,front,lined(prev));
		ry_list_row(&l,&(struct ry_item){.title=n->title,.sub=n->sub,.icon=n->icon,.bitmap=n->px,.bitmap_px=n->pw,.swatch=n->swatch,.swatch2=n->swatch2,
			.sub_tint=n->tint,.title_style=n->tstyle>=0 ? n->tstyle : RY_T_ROW,.tail=tail,.on=n->on,.k=k,.h=n->h,.a=a,.press=pressed,.focused=focus,.wrap=n->wrap});
		if(n->metered){ry_meter(x+76,y+n->h-9,n->w-100,n->meter,-1,1);}
		break;
	}
	case N_SECTION:
		ry_section(x+20,y+n->h-12,n->title);
		if(n->sub){ry_label_fit(RY_T_SUB,x+n->w-18,y+n->h-12,n->w/2,n->sub,2,a);}
		break;
	case N_NOTE:ry_paragraph(RY_T_SUB,x+20,y+22,n->w-40,n->title,a);break;
	case N_HINT:ry_label_fit(RY_T_HINT,x+n->w/2,y+20,n->w-40,n->title,1,a);break;
	case N_LABEL:{int st=label_style(n);ry_paragraph_tint(st,x+20,y+4+ry_styles[st].size,n->w-40,n->title,n->tint,n->centre ? 1 : 0,a);break;}
	case N_LEVEL:{
		char val[16];snprintf(val,sizeof(val),"%d%%",n->v);
		if(lined(prev)){ry_separator(x+16,y-1,x+n->w-16,1);}
		if(focus){ry_select(x+68,y+2,n->w-84,n->h-4,1);}
		ry_level(x,y,n->w,n->icon,n->title,n->v>=0 ? val : _("Not available"),n->v<0 ? -1 : n->shown.x/100,front && n==held && gesture==G_SLIDER ? knob.x : 0,n->v<0 ? RY_OFF : a);
		break;
	}
	case N_HERO:ry_hero(x,y,n->w,n->size,n->px,n->pw,n->icon,n->title,n->sub,n->line2);break;
	case N_BUTTON:draw_button(n,x,y,pressed,focus,a);break;
	case N_THUMB:if(n->parent->full){ry_square(x,y,n->w,n->h,n->px,n->pw,n->ph,n->shown.x,n->failed,n->icon,n->sub,pressed,focus);break;}ry_thumb(x,y,n->w,n->h,n->px,n->pw,n->ph,n->shown.x,n->failed,n->anim.x,pressed,focus);break;
	case N_FIELD:
		if(n->title){
			if(lined(prev)){ry_separator(x+20,y-1,x+n->w-16,1);}
			ry_label_fit(RY_T_ROW,x+20,y+31,n->w-40,n->title,0,a);
		}
		if(n->input!=RYUI_PASSWORD && n->input!=RYUI_PIN){field_draw(&n->field,ox+n->bx,sy+n->by,n->bw,n->fh,n->fsize,n->sub ? n->sub : "",front && n==v->fnode,n->input==RYUI_MULTILINE);break;}
		{
			/* a dot per character, the cursor among them */
			char dots[256];unsigned k=0,at=0;const char *s=n->field.value;
			for(unsigned i=0;s[i] && k+4<sizeof(dots);i++){
				if((s[i]&0xc0)==0x80){continue;}
				if(i==n->field.cursor){at=k;}
				memcpy(dots+k,"\xe2\x80\xa2",3);k+=3;
			}
			dots[k]=0;
			if(n->field.cursor>=strlen(s)){at=k;}
			struct field masked={dots,sizeof(dots),at,false};
			field_draw(&masked,ox+n->bx,sy+n->by,n->bw,n->fh,n->fsize,n->sub ? n->sub : "",front && n==v->fnode,false);
		}
		break;
	case N_CANVAS:if(n->draw){n->draw(x,y,n->w,n->h);}break;
	case N_EMPTY:ry_empty(x+n->w/2,y+n->h/2-10,n->icon,n->title);break;
	case N_WHEELS:draw_wheels(v,n,ox,sy,a);break;
	case N_WHEEL:ry_wheel_draw(&n->wheel,ox+n->cx,y+n->h/2,n->size,n->cols,n->fh,(int)fminf(n->fh*.8f,30),n->title,focus,a);break;
	case N_DIAL:{
		float d=fminf(n->h,n->w-60),cx=x+n->w/2,cy=y+n->h/2,r=d/2-5;int size=(int)clampf(d*.24f,28,60);
		ry_dial(cx,cy,r,60,clampf(n->shown.x,0,1),a);
		ry_roll_draw(&n->roll,cx,cy+size*.3f,n->title,size,a);
		if(n->sub){ry_label_fit(RY_T_CAPTION,cx,cy+size*.3f+24,2*r-20,n->sub,1,a);}
		break;
	}
	case N_DISPLAY:{int s=display_size(n,n->w);ry_display(x+n->w/2,y+8+s,n->title,s,1,a);break;}
	case N_CELLS:ry_cells(x,y,n->w,n->h,n->title,n->sub,n->line2,n->tint,a);break;
	case N_PAD:{
		struct ry_pad pad=n->pad;pad.x+=ox;pad.y+=sy;
		for(int i=0;n->title[i] && i<12;i++){char l[2]={n->title[i],0};ry_pad_key(&pad,i,l,n->alts[i],0,B_TILE,front && n==pnode && i==pad_down,false,a);}
		break;
	}
	case N_BUBBLE:{float bw,bh;ry_bubble_size(n->title,n->w-71,&bw,&bh);ry_bubble(n->on ? x+n->w-16-bw : x+16,y,bw,bh,n->title,n->sub,n->icon,n->on,a);break;}
	}
	if(n->kind==N_TOOLS){return;}
	for(int i=0;i<n->nkids;i++){draw_node(v,n->kids[i],i ? n->kids[i-1] : NULL,ox,a,front);}
}

static void draw_tools(ryui_node *t,float ox,bool front){
	if(t->crowded && t->on){ry_veil(ox+t->x,t->y,t->w,t->h,8,.75f,.75f);ry_card(ox+t->bx,t->by,t->bw,t->fh,1);}
	for(int i=0;i<t->nkids;i++){
		ryui_node *b=t->kids[i];float p=front && b==pnode ? press.x : 0,a=(b->dim ? RY_OFF : 1)*(t->over ? clampf(t->shown.x,0,1) : 1);
		if(b->w<=0){continue;}
		if(b->spare && t->crowded){ry_label_fit(RY_T_BUTTON,ox+b->cx+b->size+16,b->cy+6,t->bx+t->bw-b->cx-b->size-24,b->title,0,1);}
		if(b->shutter){ry_shutter(ox+b->cx,b->cy,b->size,b->video,b->armed,p,b->busy,app_ms()*.004f,b->icon,a);}
		else{ry_round(ox+b->cx-b->size,b->cy-b->size,2*b->size,b->icon,b->on ? B_ACCENT : B_TILE,p>.5f,false,a);}
	}
	if(t->crowded){ry_round(ox+t->cx-22,t->cy-22,44,ryui_glyph(RYUI_I_MORE),t->on ? B_ACCENT : B_TILE,front && t==pnode && press.x>.5f,false,1);}
}

static void draw_view(ryui_node *p,ryui_node *v,float ox,bool front){
	int n=v->nkids,f=v->fixed<n ? v->fixed : n,d=v->dock<0 || v->dock>n ? n : v->dock;
	if(d<f){d=f;}
	float cl[4];
	for(int i=0;i<f;i++){draw_node(v,v->kids[i],i ? v->kids[i-1] : NULL,ox,1,front);}
	ry_clip_save(cl);ry_clip_in(ox,v->r0,ox+app_w,v->r1);
	for(int i=f;i<d;i++){draw_node(v,v->kids[i],i>f ? v->kids[i-1] : NULL,ox,1,front);}
	ry_clip_restore(cl);
	ry_indicator(&v->scroll,v->r0,v->r1,ox+app_w,(front && drag.on) || scroll_moving(&v->scroll));
	for(int i=d;i<n;i++){draw_node(v,v->kids[i],i>d ? v->kids[i-1] : NULL,ox,1,front);}
	ryui_node *t=v==p ? tools_of(p) : NULL;
	if(t){draw_tools(t,ox,front);}
}

static void draw_page(ryui_node *p,float ox,float x0,float x1,bool front){
	if(p->bare){ry_fill(ox,0,app_w,app_h,0,0,0,1);}
	else{background();}
	layout_page(p);
	ryui_node *v=view(p);
	if(!p->bare && p->title){
		if(p->big){ry_title(ox+20,(title_scrolls(p) ? -p->scroll.x : 0)+(p->npanes ? 44 : RY_HEADER-20),p->title);}
		else{ry_header(ox,0,p->title,p->action ? ox+p->action->x : 0,0,false);}
	}
	if(p->action){draw_node(v,p->action,NULL,ox,1,front);}
	if(!p->npanes){draw_view(p,p,ox,front);return;}
	const char *names[PANES];uint32_t icons[PANES];float tw=tabs_w();
	for(int i=0;i<p->npanes;i++){names[i]=p->kids[i]->title ? p->kids[i]->title : "";icons[i]=p->kids[i]->icon;}
	if(keys && !v->fnode && front){ry_ring(ox+(app_w-tw)/2+clampf(p->tabx.x,0,p->npanes-1)*tw/p->npanes,tabs_y(p),tw/p->npanes,40,RY_RADIUS,1);}
	ry_tabs(ox+(app_w-tw)/2,tabs_y(p),tw,names,icons,p->npanes,p->tabx.x,front && gesture==G_TAB && tab_down!=p->tab ? tab_down : -1,0,false);
	for(int i=0;i<p->npanes;i++){
		float px=ox+(i-p->tabx.x)*app_w,a=fmaxf(px,x0),b=fminf(px+app_w,fminf(x1,app_w));
		if(b-a<1){continue;}
		ry_pane(a,b);draw_view(p,p->kids[i],px,front && i==p->tab);
	}
	ry_pane(x0,x1);
}

static bool numeric(ryui_node *p){ryui_node *v=view(p),*f=v->fnode;return (f && f->kind==N_WHEEL) || (!editing(v) && find(v,is_shift));}

void ryui_draw(void){
	settle();
	if(!depth){return;}
	ryui_node *p=stack[depth-1];float px=app_w*(1-p->slide.x);
	ry_hits_clear();
	app_numeric(numeric(p));
	if(depth>1 && px>0){
		ry_pane(0,px);
		draw_page(stack[depth-2],-app_w*.3f*p->slide.x,0,px,false);
		ry_scrim(0,px,p->slide.x);
	}
	if(px<app_w){ry_pane(px,app_w);draw_page(p,px,px,app_w,is_open(&p->slide));}
	ry_pane(0,1e9);
	if(keyboard_up(p)){keyboard_draw(numeric_input(view(p)->fnode));}
}

static bool step_nodes(ryui_node *n,float dt){
	bool m=false;
	for(int i=0;i<n->nkids;i++){
		ryui_node *k=n->kids[i];
		m|=spring_step(&k->grow,dt,300);
		switch(k->kind){
		case N_LEVEL:
			if(gesture==G_SLIDER && k==held){k->shown.x=k->shown.to;k->shown.v=0;}
			m|=spring_step(&k->shown,dt,400);
			break;
		case N_ROW:if(k->tail==TAIL_SWITCH){m|=spring_step(&k->shown,dt,500);}break;
		case N_THUMB:m|=spring_step(&k->anim,dt,500);m|=spring_step(&k->shown,dt,300);break;
		case N_BUTTON:m|=spring_step(&k->fade,dt,300);break;
		case N_TOOLS:m|=spring_step(&k->shown,dt,260);break;
		case N_DIAL:m|=spring_step(&k->shown,dt,120);m|=ry_rolling(&k->roll);break;
		case N_WHEEL:{
			m|=ry_wheel_step(&k->wheel,dt,k==held && gesture==G_WHEEL);
			int val=ry_wheel_value(&k->wheel);
			if(val!=k->v){k->v=val;if(k->fn){k->fn(k,k->data);}dirty=true;}
			break;
		}
		}
		m|=step_nodes(k,dt);
	}
	return m;
}

bool ryui_step(float dt){
	settle();
	if(!depth){return false;}
	bool m=false;
	for(int i=0;i<depth;i++){m|=spring_step(&stack[i]->slide,dt,260);}
	ryui_node *p=stack[depth-1];
	if(depth>1 && p->slide.to==0 && !spring_moving(&p->slide)){
		depth--;
		if(held && page_of(held)==p){held=NULL;gesture=G_NONE;}
		if(pnode && page_of(pnode)==p){pnode=NULL;}
		if(p->closed){p->closed(p,p->closed_data);}
		release(p);
		p=stack[depth-1];m=dirty=true;
	}
	if(gesture!=G_SWIPE){m|=spring_step(&p->tabx,dt,260);}
	m|=spring_step(&press,dt,900);
	m|=spring_step(&knob,dt,700);
	if(press.x==0 && !spring_moving(&press) && gesture==G_NONE){pnode=NULL;}
	for(int i=depth>1 ? depth-2 : 0;i<depth;i++){
		ryui_node *q=stack[i];
		m|=step_nodes(q,dt);
		if(q->action){m|=spring_step(&q->action->fade,dt,300);}
	}
	for(int i=0;i<(p->npanes ? p->npanes : 1);i++){
		ryui_node *v=p->npanes ? p->kids[i] : p;
		if(drag.on && v==view(p)){continue;}
		scroll_step(&v->scroll,dt);m|=scroll_moving(&v->scroll);
	}
	if(modal_was && !modal_shown()){dirty=true;}
	modal_was=modal_shown();
	if(p->poll && app_ms()-p->polled>=p->poll){p->polled=app_ms();dirty=true;}
	if(p->poll){app_wake(p->poll);}
	if(p->step){m|=p->step(dt);}
	if(dirty){settle();m=true;}
	return m;
}

/* touch: what a finger is on, in the front page's coordinates */
static ryui_node *hit_in(ryui_node *v,ryui_node *n,double x,double y){
	for(int i=n->nkids-1;i>=0;i--){
		ryui_node *k=n->kids[i],*h;
		if(k->kind==N_TOOLS){continue;}
		if((h=hit_in(v,k,x,y))){return h;}
		if(!touchable(k) || (k->scrolls && (y<v->r0 || y>=v->r1))){continue;}
		double ky=y+(k->scrolls ? v->scroll.x : 0);float kx=k->x,kw=k->w;
		if(k->kind==N_LEVEL){kx+=64;kw-=76;}
		if(x<kx || x>=kx+kw || ky<k->y || ky>=k->y+k->h){continue;}
		zone=Z_NODE;
		if(k->kind==N_ROW && k->tail==TAIL_SWITCH && x>=k->x+k->w-86){zone=Z_SWITCH;}
		if(k->kind==N_WHEEL && (k->parent->flags&RYUI_ARROWS) && fabs(x-k->cx)>k->size/2){zone=ky<k->y+k->h/2 ? Z_UP : Z_DOWN;}
		return k;
	}
	return NULL;
}

static ryui_node *hit(ryui_node *p,double x,double y){
	ryui_node *t=tools_of(p);
	if(t){
		if(t->crowded && hypot(x-t->cx,y-t->cy)<=30){zone=Z_MORE;return t;}
		for(int i=0;i<t->nkids;i++){
			ryui_node *b=t->kids[i];
			if(b->w<=0){continue;}
			bool in=b->spare && t->crowded ? x>=b->x && x<b->x+b->w && y>=b->y && y<b->y+b->h : hypot(x-b->cx,y-b->cy)<=b->size+8;
			if(in){zone=Z_NODE;return b;}
		}
	}
	if(p->action){
		ryui_node *a=p->action;double ay=y+(a->scrolls ? p->scroll.x : 0);
		if(focusable(a) && x>=a->x-4 && x<a->x+a->w+4 && ay>=a->y-4 && ay<a->y+a->h+4){zone=Z_NODE;return a;}
	}
	ryui_node *v=view(p);
	return hit_in(v,v,x,y);
}

static void slide_level(ryui_node *n,double x){
	int val=(int)lround((x-(n->x+76))*100/(n->w-100));val=val<0 ? 0 : val>100 ? 100 : val;
	if(val==n->v){return;}
	n->v=val;n->shown.to=val;
	if(n->fn){n->fn(n,n->data);}
	app_redraw();
}

static void activate(ryui_node *n){
	if(n->kind==N_FIELD || n->kind==N_WHEEL){ryui_focus(n);return;}
	if(n->fn){n->fn(n,n->data);}
	dirty=true;
}

static void tapped(ryui_node *v,ryui_node *h,int z,int pd,double x,double y){
	double ky=y+(h->scrolls ? v->scroll.x : 0);
	switch(h->kind){
	case N_WHEEL:
		if(z==Z_UP || z==Z_DOWN){ry_wheel_nudge(&h->wheel,z==Z_UP ? 1 : -1);break;}
		/* a row above or below the middle turns the wheel there */
		{int off=(int)lround((ky-(h->y+h->h/2))/h->fh);if(off){ry_wheel_nudge(&h->wheel,off);}}
		break;
	case N_PAD:{
		int k=ry_pad_at(&h->pad,x,ky);
		if(k<0 || k!=pd){break;}
		const char *alt=h->alts[k];
		if(alt && *alt && app_ms()-down_ms>=LONG_MS){snprintf(typed,sizeof(typed),"%s",alt);}
		else{typed[0]=h->title[k];typed[1]=0;}
		haptics_play(HAPTIC_CLICK);
		if(h->fn){h->fn(h,h->data);}
		dirty=true;
		break;
	}
	case N_TOOLS:h->on=!h->on;haptics_play(HAPTIC_CLICK);break;
	case N_ROW:
		if(z==Z_SWITCH && h->sfn){h->sfn(h,h->sdata);dirty=true;break;}
		activate(h);
		break;
	default:activate(h);
	}
}

void ryui_touch(int state,double x,double y){
	ryui_node *p=ryui_top();
	if(!p || !is_open(&p->slide)){return;}
	ryui_node *v=view(p);
	if(keyboard_up(p) && keyboard_touch(state,x,y,numeric_input(v->fnode))){settle();return;}
	if(state==T_CANCEL){
		if(gesture==G_CANVAS && held){held->touch(T_CANCEL,x,y);}
		if(gesture==G_SWIPE){spring_to(&p->tabx,p->tab);}
		gesture=G_NONE;drag.on=false;held=NULL;pad_down=tab_down=-1;spring_to(&knob,0);spring_to(&press,0);
		return;
	}
	uint32_t now=app_ms();
	if(state==T_DOWN){
		keys=false;down_x=last_x=x;down_y=last_y=y;vel=0;down_ms=moved_ms=now;
		ry_drag_down(&drag,x,y,&v->scroll);
		gesture=G_TAP;tab_down=pad_down=-1;held=hit(p,x,y);
		ryui_node *t=tools_of(p);
		if(t && t->crowded && t->on && !(held && (held==t || (held->spare && held->parent==t)))){t->on=false;gesture=G_NONE;held=NULL;app_redraw();return;}
		if(!held){
			float tw=tabs_w(),tx=(app_w-tw)/2,ty=tabs_y(p);
			if(p->npanes && y>=ty-4 && y<ty+TABS_H && x>=tx && x<tx+tw){gesture=G_TAB;tab_down=(int)((x-tx)*p->npanes/tw);}
			else if(p->title && !p->big && !p->bare && y<RY_HEADER && x<64){gesture=G_BACK;}
			app_redraw();
			return;
		}
		if(editing(v) && held!=v->fnode && held->parent!=v->fnode && held->kind!=N_PAD){leave_field(v,true);}
		switch(held->kind){
		case N_LEVEL:gesture=G_PRESS;v->fnode=held;break;
		case N_WHEEL:
			held->wheel.flinging=false;held->wheel.s.v=0;wheel_from=held->wheel.s.x;held->parent->typed=0;
			if(zone!=Z_NODE){pnode=held;press=(struct spring){1,0,1};}
			if(v->fnode!=held){leave_field(v,true);v->fnode=held;}
			break;
		case N_CANVAS:if(held->touch(T_DOWN,x,y)){gesture=G_CANVAS;}else{held=NULL;}break;
		case N_PAD:pad_down=ry_pad_at(&held->pad,x,y+(held->scrolls ? v->scroll.x : 0));pnode=held;press=(struct spring){1,0,1};break;
		case N_FIELD:break;
		default:pnode=held;press=(struct spring){1,0,1};
		}
		settle();app_redraw();
		return;
	}
	if(state==T_MOVE){
		float dt=(now-moved_ms)/1000.f;
		switch(gesture){
		case G_CANVAS:if(held && !held->touch(T_MOVE,x,y)){gesture=G_NONE;held=NULL;}break;
		case G_SLIDER:slide_level(held,x);break;
		case G_WHEEL:
			if(dt>.0005f){vel=vel*.4+((last_y-y)/held->fh/dt)*.6;}
			held->wheel.s.x=wheel_from+(float)(down_y-y)/held->fh;held->wheel.s.to=held->wheel.s.x;
			break;
		case G_SWIPE:{
			if(dt>.0005f){vel=vel*.4+((last_x-x)/app_w/dt)*.6;}
			float t=p->tab+(float)(down_x-x)/app_w,mx=p->npanes-1;
			p->tabx.x=t<0 ? t*.3f : t>mx ? mx+(t-mx)*.3f : t;p->tabx.v=0;
			break;
		}
		case G_SCROLL:ry_drag_move(&drag,x,y,&v->scroll,true);break;
		case G_PRESS:
			if(fabs(x-down_x)>10 && fabs(x-down_x)>fabs(y-down_y)){gesture=G_SLIDER;spring_to(&knob,1);slide_level(held,x);break;}
			/* fall through */
		case G_TAP:
			if(held && held->kind==N_WHEEL && zone==Z_NODE && fabs(y-down_y)>6){gesture=G_WHEEL;spring_to(&press,0);break;}
			if(p->npanes && fabs(x-down_x)>12 && fabs(x-down_x)>fabs(y-down_y)*1.2){gesture=G_SWIPE;spring_to(&press,0);pad_down=-1;break;}
			if(ry_drag_move(&drag,x,y,&v->scroll,down_y>=v->r0 && down_y<v->r1)){gesture=G_SCROLL;spring_to(&press,0);pad_down=-1;break;}
			if(!ry_tap(&drag,x,y)){gesture=G_NONE;spring_to(&press,0);pad_down=-1;}
			break;
		}
		moved_ms=now;last_x=x;last_y=y;
		app_redraw();
		return;
	}
	int g=gesture,z=zone,pd=pad_down;ryui_node *h=held;
	gesture=G_NONE;held=NULL;pad_down=-1;
	bool thrown=ry_drag_up(&drag,&v->scroll);
	spring_to(&knob,0);spring_to(&press,0);
	switch(g){
	case G_CANVAS:if(h){h->touch(state,x,y);}break;
	case G_SLIDER:dirty=true;break;
	case G_PRESS:slide_level(h,x);dirty=true;break;
	case G_WHEEL:
		if(fabs(vel)>3){h->wheel.flinging=true;h->wheel.fling=(float)vel;}
		else{h->wheel.s.to=roundf(h->wheel.s.x);h->wheel.s.v=(float)vel;}
		break;
	case G_SWIPE:{float t=p->tabx.x+(float)vel*.15f;ryui_tab_show(p,(int)clampf(roundf(t),fmaxf(0,p->tab-1),fminf(p->npanes-1,p->tab+1)));break;}
	case G_TAB:{float tw=tabs_w(),tx=(app_w-tw)/2;int i=(int)((x-tx)*p->npanes/tw);if(i==tab_down){ryui_tab_show(p,i);}break;}
	case G_BACK:if(y<RY_HEADER && x<64){ryui_back();}break;
	case G_TAP:if(h && !thrown){tapped(v,h,z,pd,x,y);}break;
	}
	tab_down=-1;
	settle();app_redraw();
}

/* keys */
static void ensure(ryui_node *v,ryui_node *n,bool first){
	if(!n || !n->scrolls){return;}
	if(first){v->scroll.x=0;}
	else if(n->y+n->h>v->scroll.x+v->r1){v->scroll.x=n->y+n->h-v->r1;}
	else if(n->y<v->scroll.x+v->r0){v->scroll.x=n->y-v->r0;}
	v->scroll.x=clampf(v->scroll.x,0,v->scroll.max);v->scroll.v=0;
}

static void move_to(ryui_node *p,ryui_node *v,ryui_node *n,bool first){
	if(v->fnode!=n){leave_field(v,true);}
	v->fnode=n;prime(n);
	layout_page(p);ensure(v,n,first);
}

static void adjust(ryui_node *n,int d){
	int val=n->v+d*10;val=val<0 ? 0 : val>100 ? 100 : val;
	if(val!=n->v){n->v=val;n->shown.to=val;if(n->fn){n->fn(n,n->data);}}
	dirty=true;
}

static void shift_set(ryui_node *g){
	long e=g->entry;
	for(int i=g->nkids-1;i>=0;i--){ryui_node *w=g->kids[i];int val=(int)(e%100);e/=100;ry_wheel_to(&w->wheel,val<w->wheel.n ? val : w->wheel.n-1);}
}

static void type_digits(ryui_node *v,ryui_node *g,ryui_node *w,const char *s){
	for(;*s;s++){
		if(*s<'0' || *s>'9'){continue;}
		int d=*s-'0';
		if(g->flags&RYUI_SHIFT){
			if(!g->typed){g->entry=0;}
			long cap=1;for(int i=1;i<2*g->nkids;i++){cap*=10;}
			if(g->entry<cap){g->entry=g->entry*10+d;g->typed=1;}
			shift_set(g);
			continue;
		}
		int max=w->wheel.n-1,val=g->typed ? ry_wheel_value(&w->wheel)*10+d : d;
		ry_wheel_to(&w->wheel,val>max ? d : val);
		if(++g->typed==2){
			g->typed=0;
			if(w==g->kids[g->nkids-1]){
				/* the last one done: on to what follows the wheels */
				ryui_node *c[CHAIN];int m=chain(v,c),j=chain_index(v,w)+1;
				if(j>0 && j<m){move_to(ryui_top(),v,c[j],false);}
				break;
			}
			for(int i=0;i+1<g->nkids;i++){if(g->kids[i]==w){w=g->kids[i+1];v->fnode=w;break;}}
		}
	}
	app_redraw();
}

void ryui_key(uint32_t key){
	ryui_node *p=ryui_top();
	if(!p){return;}
	keys=true;
	ryui_node *v=view(p),*f=v->fnode,*c[CHAIN],*g;
	int m=chain(v,c),i=f ? chain_index(v,f) : -1;
	bool enter=key==KEY_OK || key==KEY_ENTER || key==KEY_KPENTER;
	if(f && f->kind==N_FIELD){
		if(enter){
			if(f->sfn){f->sfn(f,f->sdata);dirty=true;}
			else{
				/* past the field's own buttons: OK goes on to what is typed next */
				int j=i+1;while(j<m && c[j]->parent==f){j++;}
				leave_field(v,true);if(i>=0 && j<m){move_to(p,v,c[j],false);}
			}
			goto done;
		}
		/* a form's field goes back to its text, a composer keeps it */
		if(key==KEY_ESC){if(f->sfn){leave_field(v,true);ryui_back();}else{leave_field(v,false);}goto done;}
		int to=p->tab+(key==KEY_RIGHT)-(key==KEY_LEFT);
		if(to!=p->tab && !*f->field.value && to>=0 && to<p->npanes){ryui_tab_show(p,to);goto done;}
		if(key!=KEY_UP && key!=KEY_DOWN && key!=KEY_TAB){if(!(f->off && (key==KEY_BACKSPACE || key==KEY_DELETE)) && field_key(&f->field,key)){dirty=true;}goto done;}
	}
	if((enter || key==KEY_SPACE) && (!f || f->kind==N_WHEEL) && v->dflt && focusable(v->dflt)){activate(v->dflt);goto done;}
	if(f && f->kind==N_WHEEL){
		if(key==KEY_UP || key==KEY_DOWN){ry_wheel_nudge(&f->wheel,key==KEY_UP ? 1 : -1);f->parent->typed=0;goto done;}
		if(enter){if(i+1<m){move_to(p,v,c[i+1],false);}goto done;}
	}
	if(key==KEY_BACKSPACE && (g=find(v,is_shift)) && g->typed){g->entry/=10;g->typed=g->entry!=0;shift_set(g);goto done;}
	if(key==KEY_UP || key==KEY_DOWN || key==KEY_TAB){
		int d=key==KEY_UP ? -1 : 1,j=-1;
		/* up from nothing reaches the header's action */
		if(i<0){j=m && (d>0 || c[0]==p->action) ? 0 : -1;}
		else if(f->kind==N_THUMB){j=thumb_next(c,m,i,d);}
		else if(row_of(f)){
			/* out of a row of buttons or wheels, to the first one of the next row */
			for(j=i;j>=0 && j<m && c[j]->parent==f->parent;j+=d){}
			if(d<0 && j>=0 && row_of(c[j])){ryui_node *r=c[j]->parent;while(j>0 && c[j-1]->parent==r){j--;}}
		}
		else{j=i+d;}
		if(j>=0 && j<m){move_to(p,v,c[j],j==0);}
		else if(key!=KEY_TAB){v->scroll.x=clampf(v->scroll.x+d*55,0,v->scroll.max);v->scroll.v=0;}
		goto done;
	}
	if(key==KEY_LEFT || key==KEY_RIGHT){
		int d=key==KEY_LEFT ? -1 : 1;
		if(f && f->kind==N_LEVEL){adjust(f,d);goto done;}
		if(f && (row_of(f) || f==p->action || f->parent->kind==N_FIELD) && i+d>=0 && i+d<m){move_to(p,v,c[i+d],false);goto done;}
		if(p->npanes){ryui_tab_show(p,p->tab+d);goto done;}
		/* left and right are a slider's when the page has one */
		for(int j=0;j<m;j++){if(c[j]->kind==N_LEVEL){v->fnode=c[j];adjust(c[j],d);goto done;}}
		int j=i<0 ? (d>0 ? 0 : -1) : i+d;
		if(j>=0 && j<m){move_to(p,v,c[j],false);}
		goto done;
	}
	if(key==KEY_SPACE && f && f->kind==N_ROW && f->sfn){f->sfn(f,f->sdata);dirty=true;goto done;}
	if((enter || key==KEY_SPACE) && f){activate(f);goto done;}
	if(key==KEY_PAGEUP || key==KEY_PAGEDOWN){v->scroll.x=clampf(v->scroll.x+(key==KEY_PAGEUP ? -1 : 1)*fmaxf(40,(v->r1-v->r0)/2),0,v->scroll.max);v->scroll.v=0;goto done;}
	if(key==KEY_ESC || key==KEY_BACKSPACE){ryui_back();}
done:
	settle();
	app_redraw();
}

static ryui_node *worded(void){
	ryui_node *p=ryui_top(),*f=p ? view(p)->fnode : NULL;
	return f && f->kind==N_FIELD && !f->off && (f->input==RYUI_TEXT || f->input==RYUI_MULTILINE) ? f : NULL;
}

bool app_edit(const char **text,unsigned *cursor,bool *lines){
	ryui_node *f=worded();
	if(f){*text=f->field.value;*cursor=f->field.cursor;*lines=f->input==RYUI_MULTILINE;}
	return f!=NULL;
}

void app_edited(unsigned back,const char *s){
	ryui_node *n=worded();
	if(!n || back>n->field.cursor){return;}
	struct field *f=&n->field;size_t len=strlen(f->value);
	if(len-back+strlen(s)>=f->capacity || (*s && n->accept && !n->accept(s))){return;}
	memmove(f->value+f->cursor-back,f->value+f->cursor,len-f->cursor+1);f->cursor-=back;
	if(*s){field_text(f,s);}
	dirty=true;settle();app_redraw();
}

bool ryui_text(const char *s){
	ryui_node *p=ryui_top();
	if(!p){return false;}
	ryui_node *v=view(p),*f=v->fnode,*g;
	if(f && f->kind==N_WHEEL){type_digits(v,f->parent,f,s);return true;}
	if(!f || f->kind!=N_FIELD){
		if((g=find(v,is_shift))){type_digits(v,g,g->kids[0],s);return true;}
		/* a time typed anywhere on the page goes into its wheels from the first one */
		if(strpbrk(s,"0123456789") && (g=find(v,is_wheels))){g->typed=0;v->fnode=g->kids[0];type_digits(v,g,g->kids[0],s);return true;}
		ryui_node *a=find(v,is_autofocus);
		if(!a || a->kind!=N_FIELD || a->off || (a->accept && !a->accept(s))){return false;}
		move_to(p,v,a,false);f=a;
	}
	if(f->off || (f->accept && !f->accept(s)) || (f->input==RYUI_PIN && s[strspn(s,"0123456789")])){return false;}
	bool ok=field_text(&f->field,s);
	if(ok){dirty=true;}
	settle();app_redraw();
	return ok;
}
