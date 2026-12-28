// SPDX-License-Identifier: GPL-2.0-only
/* the Sym key window */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <linux/input.h>
#include "ui.h"
#include "config.h"
#include "haptics.h"

enum{P_KEYS,P_MORE,P_RECENT,P_EMOJI,PAGES_N};
enum{K_FN=30,K_SHIFT,K_SYM,K_SPACE,K_LEFT,K_RIGHT,K_CTRL,K_COUNT,K_HIDE,K_TAB,K_GROUP=K_TAB+PAGES_N};
#define COLS 10
#define NKEYS 30
#define PER_SCREEN 28
#define NGROUPS 8
#define K_BACK 19
#define K_ENTER 29
#define BAR 34 /* the tabs under the keys */
#define HIDE 38
#define SLOT_GROUP PER_SCREEN
#define DEFAULT_LIST ASSETS "emoji.list"

static const struct{const char *s;uint16_t code;}cells[2][NKEYS]={{
	{"~",0},{"<",0},{">",0},{"F1",KEY_F1},{"F2",KEY_F2},{"F3",KEY_F3},{"F4",KEY_F4},{"|",0},{"\\",0},{"%",0},
	{"&",0},{"$",0},{"_",0},{"F5",KEY_F5},{"F6",KEY_F6},{"F7",KEY_F7},{"F8",KEY_F8},{"F9",KEY_F9},{"F10",KEY_F10},{"DEL",KEY_DELETE},
	{"`",0},{"^",0},{"[",0},{"F11",KEY_F11},{"F12",KEY_F12},{"]",0},{"{",0},{"}",0},{"TAB",KEY_TAB},{"ESC",KEY_ESC},
},{
	{"€",0},{"£",0},{"¥",0},{"¢",0},{"₹",0},{"₽",0},{"°",0},{"±",0},{"×",0},{"÷",0},
	{"—",0},{"–",0},{"…",0},{"«",0},{"»",0},{"„",0},{"“",0},{"§",0},{"¶",0},{"•",0},
	{"©",0},{"®",0},{"™",0},{"µ",0},{"≠",0},{"≈",0},{"≤",0},{"≥",0},{"¿",0},{"¡",0},
}};
static const uint16_t hardware[K_COUNT]={
	KEY_Q,KEY_W,KEY_E,KEY_R,KEY_T,KEY_Y,KEY_U,KEY_I,KEY_O,KEY_P,
	KEY_A,KEY_S,KEY_D,KEY_F,KEY_G,KEY_H,KEY_J,KEY_K,KEY_L,KEY_BACKSPACE,
	KEY_Z,KEY_X,KEY_C,KEY_V,KEY_B,KEY_N,KEY_M,KEY_COMMA,KEY_DOT,KEY_ENTER,
	0,0,0,KEY_SPACE,KEY_SEMICOLON,KEY_APOSTROPHE,0,
};
static const char *const letters="QWERTYUIOPASDFGHJKL\bZXCVBNM,.\n";

struct symbols{
	int page,focus,pressed,screen,screens,first[NGROUPS+1];
	uint32_t code; /* a hardware key sent on, until it's let go */
	bool used,saved,touching,swiped;double x0,y0;
	struct spring slide,tab,group,glow;int side,lit; /* a new page comes in from its side, the lit key fades */
	char *list;const char **emoji;int n;
	char recent[PER_SCREEN][8],shown[PER_SCREEN][8];
};

static bool recent_path(char *path,size_t n){
	if(!config_dir(path,n-8)){return false;}
	strcat(path,"/emoji");return true;
}

static void load(struct symbols *m){
	const char *path=getenv("YAMASHELL_EMOJI_LIST") ? getenv("YAMASHELL_EMOJI_LIST") : DEFAULT_LIST;
	FILE *f=fopen(path,"r");long size;int group=0,cap=0;
	if(!f){fprintf(stderr,"yamashell: no emoji list %s\n",path);return;}
	if(!fseek(f,0,SEEK_END) && (size=ftell(f))>0 && size<65536 && (m->list=malloc((size_t)size+1))){
		rewind(f);size=(long)fread(m->list,1,(size_t)size,f);m->list[size]=0;
	}
	fclose(f);
	for(char *p=m->list;p && *p && group<NGROUPS;){
		size_t len=strcspn(p," \n");char end=p[len];
		if(m->n+PER_SCREEN>=cap){
			const char **grown=realloc(m->emoji,sizeof(*grown)*(size_t)(cap+=512));
			if(!grown){break;}
			m->emoji=grown;
		}
		p[len]=0;
		if(len && len<sizeof(m->recent[0])){m->emoji[m->n++]=p;}
		if(end!=' '){while(m->n%PER_SCREEN){m->emoji[m->n++]=NULL;}m->first[++group]=m->n/PER_SCREEN;}
		p+=len+(end!=0);
	}
	while(m->n%PER_SCREEN){m->n--;}
	m->screens=m->n/PER_SCREEN;
	while(group<NGROUPS){m->first[++group]=m->screens;}
}

static void load_recent(struct symbols *m){
	char path[300],line[PER_SCREEN*8];FILE *f=recent_path(path,sizeof(path)) ? fopen(path,"r") : NULL;int n=0;
	if(!f){return;}
	if(fgets(line,sizeof(line),f)){
		for(char *p=strtok(line," \n");p && n<PER_SCREEN;p=strtok(NULL," \n")){if(strlen(p)<sizeof(m->recent[0])){strcpy(m->recent[n++],p);}}
	}
	fclose(f);
}

static void save_recent(struct symbols *m){
	char path[300],tmp[308];
	if(m->saved || !recent_path(path,sizeof(path))){return;}
	snprintf(tmp,sizeof(tmp),"%s.new",path);
	FILE *f=fopen(tmp,"w");
	if(!f){return;}
	for(int i=0;i<PER_SCREEN && m->recent[i][0];i++){fprintf(f,"%s%s",i ? " " : "",m->recent[i]);}
	fputc('\n',f);
	if(fclose(f) || rename(tmp,path)){unlink(tmp);return;}
	m->saved=true;
}

static void remember(struct symbols *m,const char *s){
	int i=0;
	while(i<PER_SCREEN-1 && strcmp(m->recent[i],s)){i++;}
	memmove(m->recent[1],m->recent[0],sizeof(m->recent[0])*(size_t)i);
	snprintf(m->recent[0],sizeof(m->recent[0]),"%s",s);
	m->saved=false;
}

static int group_of(struct symbols *m){
	int g=0;
	while(g<NGROUPS-1 && m->screen>=m->first[g+1]){g++;}
	return g;
}

static void turn(struct server *s,int page){
	struct symbols *m=s->ui->symbols;
	page=(page+PAGES_N)%PAGES_N;
	if(page!=m->page){m->side=page>m->page ? 1 : -1;m->slide=(struct spring){1,0,0};}
	m->page=page;m->focus=-1;m->glow=(struct spring){0};
	spring_to(&m->tab,page);
	if(m->page==P_RECENT){memcpy(m->shown,m->recent,sizeof(m->shown));}
	schedule_repaint(s,true);
}

static void scroll(struct server *s,int to){
	struct symbols *m=s->ui->symbols;
	if(!m->screens){return;}
	if(to!=m->screen){m->side=to>m->screen ? 1 : -1;m->slide=(struct spring){1,0,0};}
	m->screen=(to+m->screens)%m->screens;m->glow=(struct spring){0};
	spring_to(&m->group,group_of(m));schedule_repaint(s,true);
}

static void let_go(struct server *s){
	struct symbols *m=s->ui->symbols;
	if(m->code){input_key_send(s,m->code,0);m->code=0;}
}

static void fade(struct symbols *m){
	if(m->pressed>=0 && m->pressed<NKEYS){m->lit=m->pressed;m->glow=(struct spring){1,0,0};}
	m->pressed=-1;
}

static void close_window(struct server *s){
	let_go(s);save_recent(s->ui->symbols);
	spring_to(&s->ui->sym,0);schedule_repaint(s,true);
}

void ui_symbols(struct server *s){
	struct ui *u=s->ui;
	if(!u){return;}
	if(is_open(&u->sym)){close_window(s);return;}
	struct symbols *m=u->symbols;
	if(!s->focus || u->home || !m){return;}
	if(!m->list){load(m);load_recent(m);m->saved=true;}
	m->used=false;m->pressed=-1;m->touching=false;
	turn(s,P_KEYS);
	m->slide=m->glow=(struct spring){0};m->tab=(struct spring){P_KEYS,0,P_KEYS};
	spring_to(&u->sym,1);
}

bool ui_symbols_press(struct server *s){
	struct ui *u=s->ui;
	if(!u || !is_open(&u->sym)){return false;}
	if(u->symbols->page==P_KEYS){close_window(s);}
	else{turn(s,P_KEYS);}
	u->symbols->used=false;
	return true;
}

void ui_symbols_release(struct server *s){
	struct ui *u=s->ui;
	if(u && is_open(&u->sym) && u->symbols->used){close_window(s);}
}

static const char *emoji_at(struct symbols *m,int i){
	if(i==K_BACK || i>=K_ENTER){return NULL;}
	int k=i-(i>K_BACK);
	if(m->page==P_RECENT){return m->shown[k][0] ? m->shown[k] : NULL;}
	return m->screens ? m->emoji[m->screen*PER_SCREEN+k] : NULL;
}

static const char *side(struct symbols *m,int i,bool shift){
	if(m->page==P_EMOJI){return NULL;}
	if(m->page==P_MORE){return i==K_RIGHT ? "№" : shift ? "Ё" : "ё";}
	return i==K_LEFT ? "/" : "\\";
}

static void type(struct server *s,const char *p){while(*p){input_type(s,utf8(&p));}}

/* a key to send, 0 when all is done */
static uint32_t act(struct server *s,int i){
	struct symbols *m=s->ui->symbols;const char *text=NULL;
	bool emoji=m->page>=P_RECENT;
	if(i==K_HIDE){close_window(s);}
	else if(i>=K_GROUP){scroll(s,m->first[i-K_GROUP]);}
	else if(i>=K_TAB){turn(s,i-K_TAB);}
	else if(i==K_SPACE){turn(s,m->page+(input_mods(s)&MOD_SHIFT ? -1 : 1));}
	else if(i==K_SYM){ui_symbols_press(s);}
	else if(i>=NKEYS){
		if(!(text=side(m,i,input_mods(s)&MOD_SHIFT))){scroll(s,m->screen+(i==K_LEFT ? -1 : 1));}
	}
	else if(emoji && (i==K_BACK || i==K_ENTER)){return i==K_BACK ? KEY_BACKSPACE : KEY_ENTER;}
	else if(emoji){if((text=emoji_at(m,i))){remember(m,text);}}
	else if(cells[m->page][i].code){return cells[m->page][i].code;}
	else{text=cells[m->page][i].s;}
	if(text){if(s->sym_grabbed){m->used=true;}type(s,text);}
	return 0;
}

static int bar(struct symbols *m,int *ids){
	int n=0;
	for(int i=0;i<PAGES_N;i++){ids[n++]=K_TAB+i;}
	if(m->page==P_EMOJI){for(int i=0;i<NGROUPS;i++){ids[n++]=K_GROUP+i;}}
	else{ids[n++]=K_LEFT;ids[n++]=K_RIGHT;}
	ids[n++]=K_HIDE;
	return n;
}

static float bar_box(struct symbols *m,int id,float *w){
	float tab=fminf(48,ui_w*.095f),group=fminf(40,(ui_w-8-HIDE-PAGES_N*tab)/NGROUPS);
	if(id==K_HIDE){*w=HIDE;return ui_w-4-HIDE;}
	if(id>=K_GROUP){*w=group;return ui_w-4-HIDE-(NGROUPS-id+K_GROUP)*group;}
	if(id>=K_TAB){*w=tab;return 4+(id-K_TAB)*tab;}
	(void)m;*w=tab;return ui_w-4-HIDE-(id==K_LEFT ? 2 : 1)*tab;
}

static int bar_at(struct symbols *m,float x){
	int ids[PAGES_N+NGROUPS+3],n=bar(m,ids);float w;
	for(int i=0;i<n;i++){float x0=bar_box(m,ids[i],&w);if(x>=x0 && x<x0+w){return ids[i];}}
	return -1;
}

static void move(struct server *s,uint32_t key){
	struct symbols *m=s->ui->symbols;int f=m->focus,d=key==KEY_LEFT ? -1 : 1;
	int ids[PAGES_N+NGROUPS+3],n=bar(m,ids);
	schedule_repaint(s,true);
	if(f<0){m->focus=0;return;}
	if(f>=NKEYS){
		int i=0;float w;
		while(i<n-1 && ids[i]!=f){i++;}
		if(key==KEY_UP){float x=bar_box(m,f,&w)+w/2;m->focus=2*COLS+(int)clampf((x-4)*COLS/(ui_w-8),0,COLS-1);}
		else if(key!=KEY_DOWN && i+d>=0 && i+d<n){m->focus=ids[i+d];}
		return;
	}
	int c=f%COLS;
	if(key==KEY_UP){if(f>=COLS){m->focus=f-COLS;}}
	else if(key==KEY_DOWN){
		if(f<2*COLS){m->focus=f+COLS;return;}
		int id=bar_at(m,4+(c+.5f)*(ui_w-8)/COLS);m->focus=id<0 ? K_TAB+m->page : id;
	}
	else if(c+d>=0 && c+d<COLS){m->focus=f+d;}
	else if(m->page==P_EMOJI){scroll(s,m->screen+d);m->focus=f-d*(COLS-1);}
}

bool symbols_key(struct server *s,uint32_t key,uint32_t state){
	struct ui *u=s->ui;struct symbols *m=u->symbols;
	if(!m || !is_open(&u->sym)){return false;}
	if(key==KEY_HOMEPAGE || key==KEY_HANGUP_PHONE || key==KEY_MESSENGER || key==KEY_ADDRESSBOOK || key==KEY_PICKUP_PHONE){
		if(state){close_window(s);}
		return state && key==KEY_HANGUP_PHONE;
	}
	if(key==KEY_ESC){if(state){close_window(s);}return true;}
	if(key==KEY_LEFT || key==KEY_RIGHT || key==KEY_UP || key==KEY_DOWN){if(state){move(s,key);}return true;}
	int i=0;
	while(i<K_COUNT && hardware[i]!=key){i++;}
	if(key==KEY_OK){i=m->focus;}
	else if(i==K_COUNT){return false;}
	if(!state){let_go(s);fade(m);schedule_repaint(s,true);return true;}
	if(i<0){return true;}
	m->pressed=i;schedule_repaint(s,true);
	let_go(s);
	if((m->code=act(s,i))){
		if(s->sym_grabbed){m->used=true;}
		input_key_send(s,m->code,1);
	}
	return true;
}

static float row_h(void){return clampf(floorf((ui_h*.34f-BAR)/3),32,42);}
static float height(void){return 3*row_h()+BAR+6;}
static float top_of(struct ui *u){return ui_h-height()*u->sym.x;}

static int key_at(struct ui *u,double x,double y){
	int r=(int)((y-top_of(u)-3)/row_h());
	return r<3 ? r*COLS+(int)clampf(((float)x-4)*COLS/(ui_w-8),0,COLS-1) : bar_at(u->symbols,(float)x);
}

bool symbols_touch(struct server *s,double x,double y,int state){
	struct ui *u=s->ui;struct symbols *m=u->symbols;
	if(!m){return false;}
	if(state==1){
		if(!is_open(&u->sym) || y<top_of(u) || y<STATUS+6){return false;}
		m->touching=true;m->swiped=false;m->x0=x;m->y0=y;m->pressed=key_at(u,x,y);
		haptics_play(HAPTIC_TICK);schedule_repaint(s,true);
		return true;
	}
	if(!m->touching){return false;}
	double dx=x-m->x0,dy=y-m->y0;
	if(state==2){
		if(!m->swiped && (fabs(dx)>40 || fabs(dy)>50)){
			m->swiped=true;m->pressed=-1;schedule_repaint(s,true);
			if(fabs(dx)<fabs(dy)){if(dy>0){close_window(s);}}
			else if(m->page==P_EMOJI){scroll(s,m->screen+(dx<0 ? 1 : -1));}
			else{turn(s,m->page+(dx<0 ? 1 : -1));}
		}
		return true;
	}
	int i=m->pressed;
	m->touching=false;fade(m);schedule_repaint(s,true);
	if(m->swiped || i<0 || !is_open(&u->sym)){return true;}
	uint32_t code=act(s,i);
	if(code){input_key_send(s,code,1);input_key_send(s,code,0);}
	return true;
}

static uint32_t first_cp(const char *s){return s ? utf8(&s) : 0;}

static void draw_bar(struct server *s,float y){
	static const char *const names[]={"#~","€©"};
	static const char *const next[]={N_("More symbols"),N_("Recent emojis"),N_("Emojis")};
	static const uint32_t icons[]={0,0,0xe8b5,0xe24e},groups[NGROUPS]={0x1f600,0x1f44b,0x1f43b,0x1f34f,0x1f697,0x26bd,0x1f4a1,0x1f499};
	struct ui *u=s->ui;struct symbols *m=u->symbols;
	int ids[PAGES_N+NGROUPS+3],n=bar(m,ids),group=m->page==P_EMOJI && m->screens ? group_of(m) : -1;
	float cy=y+BAR/2.f,x,w,left=0;
	/* the lit tab slides to its place, under the icons */
	x=bar_box(m,K_TAB,&w);ry_shape(x+m->tab.x*w+1,y+2,w-2,BAR-4,8,B_ACCENT,false,1);
	if(group>=0){x=bar_box(m,K_GROUP,&w);ry_shape(x+m->group.x*w+1,y+2,w-2,BAR-4,8,B_ACCENT,false,1);}
	for(int i=0;i<n;i++){
		int id=ids[i],page=id-K_TAB,g=id-K_GROUP;bool tab=page>=0 && page<PAGES_N,on=(tab && page==m->page) || (g>=0 && g==group);
		x=bar_box(m,id,&w);
		bool tile=id==m->pressed || (on && id==m->focus);
		if(id==m->focus){ry_ring(x+4,y+5,w-8,BAR-10,6,1);}
		if(tile || id==m->focus){ry_shape(x+(id==m->focus ? 4 : 1),y+(id==m->focus ? 5 : 2),w-(id==m->focus ? 8 : 2),BAR-(id==m->focus ? 10 : 4),id==m->focus ? 6 : 8,on ? B_ACCENT : B_TILE,id==m->pressed,1);}
		if(tab){left=x+w;}
		if(id==K_HIDE){ry_icon(x+w/2,cy,0xe31a,20,C_WHITE,.7f);}
		else if(g>=0){if(emo_set(u,SLOT_GROUP+g,groups[g],phys(17))){emo_draw(u,&u->dynamic,SLOT_GROUP+g,x+w/2,cy,on ? 1 : .6f);}}
		else if(tab && icons[page]){ry_icon(x+w/2,cy,icons[page],20,C_WHITE,on ? 1 : .7f);}
		else if(tab){ry_label(RY_T_BUTTON,x+w/2,cy+6,names[page],1,on ? 1 : .7f);}
		else{ry_label(RY_T_KEY,x+w/2,cy+8,side(m,id,input_mods(s)&MOD_SHIFT),1,1);}
	}
	if(m->page!=P_EMOJI && ui_w>=440){
		float right=bar_box(m,K_LEFT,&w);
		ry_label_fit(RY_T_SUB,(left+right)/2,cy+5,right-left-16,_(next[m->page]),1,1);
	}
}

static void draw_key(struct ui *u,int i,float top,float dx,float a){
	struct symbols *m=u->symbols;bool emoji=m->page>=P_RECENT;
	float w=(ui_w-8)/(float)COLS,h=row_h(),x=4+dx+i%COLS*w,y=top+3+i/COLS*h,cx=x+w/2,cy=y+h/2;
	if(i==m->focus){ry_ring(x+4,y+4,w-8,h-8,6,1);ry_shape(x+4,y+4,w-8,h-8,6,i==m->pressed ? B_ACCENT : B_TILE,false,1);}
	else if(i==m->pressed){ry_shape(x+1,y+1,w-2,h-2,8,B_ACCENT,false,1);}
	else if(i==m->lit && m->glow.x>.02f){float in=1+(1-m->glow.x)*5;ry_shape(x+in,y+in,w-2*in,h-2*in,8,B_ACCENT,false,m->glow.x);}
	if(emoji && (i==K_BACK || i==K_ENTER)){ry_icon(cx,cy,i==K_BACK ? 0xe14a : 0xe31b,22,C_WHITE,.8f*a);return;}
	if(emoji){
		const char *face=emoji_at(m,i);int slot=i-(i>K_BACK);
		if(face && emo_set(u,slot,first_cp(face),phys(26))){emo_draw(u,&u->dynamic,slot,cx,cy,a);}
		return;
	}
	bool wide=w>=44,name=cells[m->page][i].code;
	if(name){ry_label(wide ? RY_T_SUB : RY_T_SMALL,cx+(wide ? 5 : 0),cy+5,cells[m->page][i].s,1,a);}
	else{ry_label(RY_T_KEY,cx+(wide ? 5 : 3),cy+9,cells[m->page][i].s,1,a);}
	if(name && !wide){return;}
	if(letters[i]=='\b' || letters[i]=='\n'){ry_icon(x+10,y+10,letters[i]=='\b' ? 0xe14a : 0xe31b,11,C_WHITE,.4f*a);}
	else{char hint[2]={letters[i],0};ry_label(RY_T_SMALL,x+(wide ? 6 : 2),y+13,hint,0,.7f*a);}
}

void symbols_draw(struct server *s,struct layer *dyn){
	struct ui *u=s->ui;struct symbols *m=u->symbols;
	if(!m){return;}
	if(is_open(&u->sym) && (u->home || u->locked || !s->focus)){close_window(s);}
	surface_bottom(s,is_open(&u->sym) && u->sym.x>.98f ? phys(height()) : phys(suggest_height(s)));
	if(u->sym.x<=.01f){
		if(u->emoji && !is_open(&u->sym) && !u->emo[EMO_TEXT].cp){emo_drop(u);}
		return;
	}
	float top=top_of(u);
	ry_target(u,dyn);
	ry_fill(0,top,ui_w,ui_h-top+20,0,0x1c1c1c,0x121212,1);
	for(int i=0;i<NKEYS;i++){draw_key(u,i,top,m->side*m->slide.x*ui_w*.22f,clampf(1-m->slide.x,0,1));}
	draw_bar(s,top+3+3*row_h());
	if(m->page==P_RECENT && !m->shown[0][0]){ry_label(RY_T_LEAD,ui_w*.45f,top+3+row_h()*1.5f+6,_("No recent emojis yet"),1,1);}
}

void symbols_step(struct ui *u,float dt){
	struct symbols *m=u->symbols;
	if(!m){return;}
	spring_step(&m->slide,dt,420);spring_step(&m->tab,dt,420);spring_step(&m->group,dt,420);spring_step(&m->glow,dt,260);
}
bool symbols_moving(struct ui *u){
	struct symbols *m=u->symbols;
	return m && u->sym.x>.01f && (spring_moving(&m->slide) || spring_moving(&m->tab) || spring_moving(&m->group) || spring_moving(&m->glow));
}
void symbols_init(struct ui *u){if((u->symbols=calloc(1,sizeof(*u->symbols)))){u->symbols->focus=u->symbols->pressed=-1;}}
void symbols_finish(struct ui *u){
	struct symbols *m=u->symbols;
	if(!m){return;}
	free(m->list);free(m->emoji);free(m);u->symbols=NULL;
}
