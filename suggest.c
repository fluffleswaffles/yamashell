// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/input.h>
#include "ui.h"
#include "haptics.h"
#include "words.h"
#include "text-input-server.h"

#define TEXT 512
#define SHOWN 3
#define BAR_H 32
#define PURPOSE_NORMAL ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL
#define HINTS_SECRET (ZWP_TEXT_INPUT_V3_CONTENT_HINT_HIDDEN_TEXT|ZWP_TEXT_INPUT_V3_CONTENT_HINT_SENSITIVE_DATA)

struct field{bool on,text,fresh;uint32_t hint,purpose;char before[TEXT];char after;};
struct input{struct server *s;struct wl_resource *r;struct wl_list link;struct field next,now;uint32_t serial;bool inside;};
struct suggest{
	struct wl_list inputs;
	struct words *words;char lang[4];
	char word[SHOWN+1][WORD_MAX];int n,typed; /* offered, for the last typed bytes */
	int taken;	/* the one the answer key put in, -1 none */
	bool space;	/* the one behind the cursor came with a word */
	bool tapped;
	bool wait,want;uint32_t sent; /* a key is on its way through the app, the answer key came after it */
	int pressed;bool shown;
	struct wl_event_source *save;
};

static struct input *active(struct server *s){
	struct suggest *g=s->ui ? s->ui->suggest : NULL;struct input *i;
	if(!g || !s->focus || !s->suggest){return NULL;}
	wl_list_for_each(i,&g->inputs,link){
		struct field *f=&i->now;
		if(i->inside && f->on && f->text && f->purpose==PURPOSE_NORMAL && !(f->hint&HINTS_SECRET) && (*f->before || f->hint&ZWP_TEXT_INPUT_V3_CONTENT_HINT_MULTILINE)){return i;}
	}
	return NULL;
}

static bool ends(const char *s,const char *tail){size_t n=strlen(s),t=strlen(tail);return n>=t && !strcmp(s+n-t,tail);}

static struct words *words(struct server *s){
	struct suggest *g=s->ui->suggest;char lang[8];
	input_layout(s,lang,sizeof(lang));
	if(!g->words || strcmp(lang,g->lang)){
		words_close(g->words);snprintf(g->lang,sizeof(g->lang),"%s",lang);
		g->words=words_open(g->lang);
	}
	return g->words;
}

static void look(struct server *s){
	struct suggest *g=s->ui->suggest;struct input *i=active(s);
	g->n=0;g->taken=-1;
	/* nothing in the middle of a word */
	if(i && !words_letter((char[]){i->now.after,0})){g->n=words_suggest(words(s),i->now.before,g->word,SHOWN,&g->typed);}
	schedule_repaint(s,true);
}

static void edit(struct input *i,int back,const char *text){
	if(back){zwp_text_input_v3_send_delete_surrounding_text(i->r,(uint32_t)back,0);}
	if(text && *text){zwp_text_input_v3_send_commit_string(i->r,text);}
	zwp_text_input_v3_send_done(i->r,i->serial);
	i->s->ui->suggest->wait=true;i->s->ui->suggest->sent=milliseconds();
}

static void take(struct server *s,struct input *i,int k){
	struct suggest *g=s->ui->suggest;char text[WORD_MAX+2];int back=g->typed;
	if(g->taken<0){
		const char *b=i->now.before;size_t n=strlen(b);
		snprintf(g->word[g->n],WORD_MAX,"%s",b+(n>(size_t)g->typed ? n-(size_t)g->typed : 0));
	}
	else{back=(int)strlen(g->word[g->taken])+g->space;}
	g->space=k<g->n && i->now.after!=' ';
	snprintf(text,sizeof(text),"%s%s",g->word[k],g->space ? " " : "");
	g->taken=k;
	edit(i,back,text);
	schedule_repaint(s,true);
}

static void next(struct server *s,struct input *i){
	struct suggest *g=s->ui->suggest;
	if(g->n){take(s,i,g->taken<0 ? 0 : (g->taken+1)%(g->n+1));}
}

static void learn(struct server *s,const char *before){words_learn(words(s),before);wl_event_source_timer_update(s->ui->suggest->save,5000);}

static bool taken(struct suggest *g){return g->taken>=0 && g->taken<g->n;}

static void typed(struct server *s,struct input *i,const struct field *was){
	const char *old=was->before,*now=i->now.before;size_t n=strlen(old),m=strlen(now),tail=n<40 ? n : 40;
	if(!was->on || !was->text || i->now.fresh || !n){return;}
	bool open=words_letter(old+n-1) || (old[n-1]&0x80),sent=!m && n>1;
	size_t more=m>tail ? m-tail : 0;
	bool behind=more>0 && more<=WORD_MAX && !strncmp(now+m-more-tail,old+n-tail,tail) && !words_letter(now+m-more) && (now[m-more]&0x80)==0;
	if(taken(s->ui->suggest) ? sent || m>n : open && (sent || behind)){learn(s,old);}
}

/* protocol */
static void destroy(struct wl_client *c,struct wl_resource *r){(void)c;wl_resource_destroy(r);}
static void enable(struct wl_client *c,struct wl_resource *r){(void)c;struct input *i=wl_resource_get_user_data(r);i->next=(struct field){.on=true,.fresh=true};}
static void disable(struct wl_client *c,struct wl_resource *r){(void)c;struct input *i=wl_resource_get_user_data(r);i->next=(struct field){0};}
static void surrounding(struct wl_client *c,struct wl_resource *r,const char *text,int32_t cursor,int32_t anchor){
	(void)c;struct field *f=&((struct input *)wl_resource_get_user_data(r))->next;int len=(int)strlen(text);
	f->text=cursor>=0 && cursor<=len && cursor==anchor;
	if(!f->text){return;}
	int from=cursor>=TEXT ? cursor-TEXT+1 : 0;
	while(from<cursor && (text[from]&0xc0)==0x80){from++;}
	memcpy(f->before,text+from,(size_t)(cursor-from));f->before[cursor-from]=0;
	f->after=text[cursor];
	if(f->after&0x80){f->after='x';}
}
static void cause(struct wl_client *c,struct wl_resource *r,uint32_t why){(void)c;(void)r;(void)why;}
static void content(struct wl_client *c,struct wl_resource *r,uint32_t hint,uint32_t purpose){(void)c;struct input *i=wl_resource_get_user_data(r);i->next.hint=hint;i->next.purpose=purpose;}
static void rectangle(struct wl_client *c,struct wl_resource *r,int32_t x,int32_t y,int32_t w,int32_t h){(void)c;(void)r;(void)x;(void)y;(void)w;(void)h;}

static void commit(struct wl_client *c,struct wl_resource *r){
	(void)c;struct input *i=wl_resource_get_user_data(r);struct server *s=i->s;struct field was=i->now;
	i->serial++;i->now=i->next;i->next.fresh=false;
	if(!s->ui || !s->ui->suggest || !i->inside){return;}
	struct suggest *g=s->ui->suggest;
	g->wait=false;
	if(active(s)==i){
		char mine[WORD_MAX+2]="";
		if(g->taken>=0){snprintf(mine,sizeof(mine),"%s%s",g->word[g->taken],g->space ? " " : "");}
		if(g->taken>=0 && !i->now.fresh && strcmp(was.before,i->now.before) && ends(i->now.before,mine)){
			if(g->tapped){learn(s,i->now.before);look(s);}
		}
		else{typed(s,i,&was);if(!ends(i->now.before," ")){g->space=false;}look(s);}
	}
	else{look(s);}
	g->tapped=false;
	if(g->want){g->want=false;if(active(s)==i){next(s,i);}}
}

static const struct zwp_text_input_v3_interface input_impl={.destroy=destroy,.enable=enable,.disable=disable,.set_surrounding_text=surrounding, .set_text_change_cause=cause,.set_content_type=content,.set_cursor_rectangle=rectangle,.commit=commit};

static void input_gone(struct wl_resource *r){
	struct input *i=wl_resource_get_user_data(r);struct server *s=i->s;
	wl_list_remove(&i->link);free(i);
	if(s->ui && s->ui->suggest){look(s);}
}

static bool same(struct input *i,struct surface *v){return v && wl_resource_get_client(i->r)==wl_resource_get_client(v->resource);}

static void get_input(struct wl_client *c,struct wl_resource *r,uint32_t id,struct wl_resource *seat){
	(void)seat;struct server *s=wl_resource_get_user_data(r);struct input *i=calloc(1,sizeof(*i));
	if(!i || !(i->r=wl_resource_create(c,&zwp_text_input_v3_interface,1,id))){free(i);wl_client_post_no_memory(c);return;}
	i->s=s;wl_resource_set_implementation(i->r,&input_impl,i,input_gone);
	if(!s->ui || !s->ui->suggest){wl_list_init(&i->link);return;}
	wl_list_insert(&s->ui->suggest->inputs,&i->link);
	if(same(i,s->focus)){i->inside=true;zwp_text_input_v3_send_enter(i->r,s->focus->resource);}
}
static const struct zwp_text_input_manager_v3_interface manager_impl={.destroy=destroy,.get_text_input=get_input};
static void bind_manager(struct wl_client *c,void *data,uint32_t version,uint32_t id){
	struct wl_resource *r=wl_resource_create(c,&zwp_text_input_manager_v3_interface,(int)version,id);
	if(!r){wl_client_post_no_memory(c);return;}
	wl_resource_set_implementation(r,&manager_impl,data,NULL);
}

void suggest_focus(struct server *s,struct surface *to){
	struct suggest *g=s->ui ? s->ui->suggest : NULL;struct input *i;
	if(!g){return;}
	wl_list_for_each(i,&g->inputs,link){
		if(i->inside && s->focus && same(i,s->focus)){zwp_text_input_v3_send_leave(i->r,s->focus->resource);}
		i->inside=same(i,to);i->now=i->next=(struct field){0};
		if(i->inside){zwp_text_input_v3_send_enter(i->r,to->resource);}
	}
	g->wait=g->want=g->space=false;g->n=0;g->taken=-1;
	words_save(g->words);
}

void suggest_language(struct server *s){if(s->ui && s->ui->suggest && active(s)){look(s);}}

int suggest_height(struct server *s){return !s->ui->home && !s->ui->locked && active(s) ? BAR_H : 0;}
static bool up(struct server *s){
	struct ui *u=s->ui;
	return suggest_height(s) && !is_open(&u->sym) && u->sym.x<.02f && u->shade.x<.01f && u->menu.x<.01f && u->tasks.x<.01f;
}
bool suggest_at(struct server *s,double y){return s->ui->suggest && s->ui->suggest->shown && y>=ui_h-BAR_H;}

bool suggest_key(struct server *s,uint32_t key,uint32_t state){
	struct suggest *g=s->ui->suggest;struct input *i=active(s);
	if(!g || !i || !up(s)){return false;}
	if(key==KEY_TAB && !(input_mods(s)&(MOD_SHIFT|MOD_CTRL))){
		if(!state){return true;}
		if(g->wait && milliseconds()-g->sent<300){g->want=true;}
		else{next(s,i);}
		return true;
	}
	if(!state){return false;}
	g->want=false;
	if(g->space && ends(i->now.before," ")){
		char text[8]="";
		xkb_state_key_get_utf8(s->keys,key+8,text,sizeof(text));
		bool space=key==KEY_SPACE,end=key==KEY_ENTER || key==KEY_OK || (*text && strchr(".,!?:;)",*text));
		if((space || end) && taken(g)){learn(s,i->now.before);g->taken=-1;}
		if(space){g->space=false;look(s);return true;}
		if(end){g->space=false;edit(i,1,NULL);}
	}
	g->wait=true;g->sent=milliseconds();
	return false;
}

void suggest_press(struct server *s,double x,int state){
	struct suggest *g=s->ui->suggest;struct input *i=active(s);
	int k=(int)(x*SHOWN/ui_w);
	if(state==1){g->pressed=k;}
	else if(g->pressed>=0){
		int was=g->pressed;g->pressed=-1;
		if(!state && i && was==k && k<g->n){
			haptics_play(HAPTIC_TICK);
			g->tapped=true; /* picked by eye, no need for the others */
			take(s,i,k);
		}
	}
	schedule_repaint(s,true);
}

void suggest_draw(struct server *s,struct layer *dyn){
	struct ui *u=s->ui;struct suggest *g=u->suggest;
	if(!g){return;}
	g->shown=up(s);
	if(!g->shown){return;}
	float y=ui_h-BAR_H,w=(ui_w-8)/(float)SHOWN;
	ry_target(u,dyn);
	ry_fill(0,y,ui_w,BAR_H,0,0x1c1c1c,0x121212,1);
	int lit=g->taken<0 ? 0 : g->taken;
	for(int k=0;k<g->n && k<SHOWN;k++){
		float x=4+k*w;
		if(k==g->pressed || k==lit){ry_shape(x+1,y+2,w-2,BAR_H-4,8,k==g->pressed || g->taken>=0 ? B_ACCENT : B_TILE,k==g->pressed,1);}
		ry_label_fit(RY_T_BUTTON,x+w/2,y+BAR_H/2.f+6,w-12,g->word[k],1,1);
	}
}

static int save(void *data){struct server *s=data;if(s->ui && s->ui->suggest){words_save(s->ui->suggest->words);}return 0;}

void suggest_init(struct server *s){
	struct suggest *g=calloc(1,sizeof(*g));
	if(!g){return;}
	wl_list_init(&g->inputs);g->taken=g->pressed=-1;
	g->save=wl_event_loop_add_timer(s->loop,save,s);
	s->ui->suggest=g;
	wl_global_create(s->display,&zwp_text_input_manager_v3_interface,1,s,bind_manager);
}

void suggest_finish(struct server *s){
	struct suggest *g=s->ui->suggest;struct input *i,*next;
	if(!g){return;}
	wl_list_for_each_safe(i,next,&g->inputs,link){wl_list_remove(&i->link);wl_list_init(&i->link);}
	words_close(g->words);wl_event_source_remove(g->save);free(g);s->ui->suggest=NULL;
}
