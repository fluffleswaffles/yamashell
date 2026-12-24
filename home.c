// SPDX-License-Identifier: GPL-2.0-only
/* home screen pages and a grid of app icons and widgets per page, the dock below them */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <linux/input.h>
#include "ui.h"
#include "haptics.h"

#define DESK_MAX 64
#define PAGES_MAX 20
#define EDGE_MS 600
#define FLIP_S .75f
#define FLIP_STAGGER .14f
#define FLIP_END (FLIP_S+2*FLIP_STAGGER)
#define LAND_S .5f
#define GONE_S .42f
#define REMOVE_H 44
#define POP_ROW 44
#define POP_W 200
#define SLOT 84
#define SLOT_MIN (ICON+8)
#define PRESS_QUIET 200 /* a tap or the start of a swipe stays without long press feedback */
enum{K_APP,K_CLOCK,K_TIME};
enum{PA_HOME,PA_DOCK,PA_CLOSE,PA_WIDGETS,PA_REMOVE,PA_PAGE_ADD,PA_PAGE_DEL};
struct desk_item{int page,col,row,w,h,kind;char id[64];float t,fx,fy;};
struct gone{int kind;char id[64];float x,y,w,h,t;};
struct desk{
	struct desk_item it[DESK_MAX];int n,pages,pages_before;
	char dock[DOCK_N][64];int ndock;float dock_x[DOCK_N],dock_t[DOCK_N],dock_w;
	bool dragging,fresh,drop_remove;struct desk_item drag,orig;int from_dock,tpage,tcol,trow,tdock,tswap;
	float gx,gy,ox,oy,vx,travel;uint32_t edge_at,move_at;struct spring lift,tilt,rbar,rhot,gulp;
	struct gone gone;
	struct spring pop;int pop_n,pop_act[4],pop_arg[4],pop_focus;bool pop_off[4];const char *pop_label[4];float pop_x,pop_y,pop_w;
	struct spring sheet;int want,sheet_focus,sheet_press;uint32_t sheet_at;float sheet_x0,sheet_y0;
	bool baked;
	float flip;char now[8],was[8],date_now[96],date_was[96],short_now[64],short_was[64];
};

static const struct{const char *name,*title;int kind;}widgets[]={{"clock",N_("Flip clock"),K_CLOCK},{"time",N_("Clock"),K_TIME}};
#define NWIDGETS (int)(sizeof(widgets)/sizeof(*widgets))

static int app_by_id(struct ui *u,const char *id){
	for(int i=0;i<u->napps;i++){if(u->apps[i].id && !strcmp(u->apps[i].id,id)){return i;}}
	return -1;
}

static int cols(void){int c=(int)(ui_w/(ui_w>ui_h ? 105.f : 90.f));return c<3 ? 3 : c;}
static void grid(float *x,float *y,float *cw,float *ch,int *nc,int *nr){
	float top=STATUS+8,bottom=ui_h-BOTTOM-DOCK_H-8;
	*nc=cols();*nr=(int)((bottom-top)/110);if(*nr<1){*nr=1;}
	*x=0;*y=top;*cw=(float)ui_w / *nc;*ch=(bottom-top) / *nr;
}
#define GRID float gx,gy,cw,ch;int nc,nr;grid(&gx,&gy,&cw,&ch,&nc,&nr);(void)gx;(void)gy;(void)cw;(void)ch;(void)nc;(void)nr

/* the dock's slots narrow on a narrow screen, past SLOT_MIN its tiles shrink: a saved dock never loses an app */
static float dock_slot(int n){return fminf(SLOT,(ui_w-40.f)/(n>0 ? n : 1));}
static float dock_shrink(int n){return fminf(1,dock_slot(n)/SLOT_MIN);}
static int dock_max(void){int n=(int)((ui_w-40)/SLOT_MIN);return n<3 ? 3 : n>DOCK_N ? DOCK_N : n;}
static float dock_top(void){return ui_h-BOTTOM-DOCK_H;}

static void widget_size(int kind,int *w,int *h){
	GRID;
	if(kind==K_CLOCK){*w=nc<4 ? nc : 4;*h=nr<2 ? nr : 2;}
	else if(kind==K_TIME){*w=2;*h=1;}
	else{*w=*h=1;}
}

static bool cell_free(struct desk *d,int page,int col,int row,int w,int h,int skip){
	GRID;
	if(col<0 || row<0 || col+w>nc || row+h>nr || page<0){return false;}
	for(int i=0;i<d->n;i++){
		struct desk_item *t=&d->it[i];
		if(i==skip || t->page!=page){continue;}
		if(col<t->col+t->w && t->col<col+w && row<t->row+t->h && t->row<row+h){return false;}
	}
	return true;
}

static bool find_free(struct desk *d,int from,int w,int h,int *page,int *col,int *row){
	GRID;
	for(int k=0;k<=d->pages;k++){
		int p=(from+k)%(d->pages+1);
		for(int r=0;r+h<=nr;r++){for(int c=0;c+w<=nc;c++){if(cell_free(d,p,c,r,w,h,-1)){*page=p;*col=c;*row=r;return true;}}}
	}
	return false;
}

static void count_pages(struct desk *d){
	for(int i=0;i<d->n;i++){if(d->it[i].page+1>d->pages){d->pages=d->it[i].page+1;}}
	if(d->pages<1){d->pages=1;}
}

static bool page_empty(struct desk *d,int p){
	for(int i=0;i<d->n;i++){if(d->it[i].page==p){return false;}}
	return true;
}

static void page_remove(struct ui *u,int p){
	struct desk *d=u->desk;
	for(int i=0;i<d->n;i++){if(d->it[i].page>p){d->it[i].page--;}}
	d->pages--;
	if(u->page.to>d->pages-1 || u->page.to>p){spring_to(&u->page,fmaxf(0,u->page.to-1));}
}

static void reflow(struct ui *u){
	struct desk *d=u->desk;GRID;
	for(int i=0;i<d->n;i++){
		struct desk_item *t=&d->it[i];
		if(t->kind!=K_APP){widget_size(t->kind,&t->w,&t->h);}
		if(cell_free(d,t->page,t->col,t->row,t->w,t->h,i)){continue;}
		struct desk_item keep=*t;d->it[i]=d->it[--d->n];
		if(find_free(d,0,keep.w,keep.h,&keep.page,&keep.col,&keep.row)){d->it[d->n++]=keep;}
		count_pages(d);i--;
	}
}

static bool home_path(char *path,size_t n){
	if(!config_dir(path,n)){return false;}
	return strlen(path)+11<n && strcat(path,"/home.conf");
}

static void save(struct ui *u){
	struct desk *d=u->desk;char path[512],tmp[520];
	if(!home_path(path,sizeof(path))){return;}
	snprintf(tmp,sizeof(tmp),"%s.new",path);
	FILE *f=fopen(tmp,"w");
	if(!f){return;}
	fprintf(f,"pages %d\n",d->pages);
	for(int i=0;i<d->ndock;i++){fprintf(f,"dock %d %s\n",i,d->dock[i]);}
	for(int i=0;i<d->n;i++){
		struct desk_item *t=&d->it[i];
		if(t->kind==K_APP){fprintf(f,"app %d %d %d %s\n",t->page,t->col,t->row,t->id);}
		else{for(int k=0;k<NWIDGETS;k++){if(widgets[k].kind==t->kind){fprintf(f,"widget %d %d %d %d %d %s\n",t->page,t->col,t->row,t->w,t->h,widgets[k].name);}}}
	}
	if(fclose(f)==0){rename(tmp,path);}else{unlink(tmp);}
}

static void dock_add(struct desk *d,int at,const char *id,float x){
	if(d->ndock>=DOCK_N){return;}
	if(at>d->ndock){at=d->ndock;}
	memmove(d->dock[at+1],d->dock[at],(size_t)(d->ndock-at)*64);
	memmove(d->dock_x+at+1,d->dock_x+at,(size_t)(d->ndock-at)*sizeof(float));
	memmove(d->dock_t+at+1,d->dock_t+at,(size_t)(d->ndock-at)*sizeof(float));
	snprintf(d->dock[at],64,"%s",id);d->dock_x[at]=x;d->dock_t[at]=1;d->ndock++;
}

static void dock_del(struct desk *d,int at){
	d->ndock--;
	memmove(d->dock[at],d->dock[at+1],(size_t)(d->ndock-at)*64);
	memmove(d->dock_x+at,d->dock_x+at+1,(size_t)(d->ndock-at)*sizeof(float));
	memmove(d->dock_t+at,d->dock_t+at+1,(size_t)(d->ndock-at)*sizeof(float));
}

static void defaults(struct ui *u){
	struct desk *d=u->desk;
	const char *dock[]={"yamashell-phone","yamashell-messages",u->terminal>=0 && dock_max()>=DOCK_N ? u->apps[u->terminal].id : "","yamashell-camera","yamashell-settings"};
	for(int i=0;i<DOCK_N;i++){if(dock[i][0] && app_by_id(u,dock[i])>=0){dock_add(d,d->ndock,dock[i],ui_w/2.f);}}
	struct desk_item c={.kind=K_CLOCK,.t=1};widget_size(K_CLOCK,&c.w,&c.h);d->it[d->n++]=c;
}

void desk_init(struct ui *u){
	struct desk *d=u->desk=calloc(1,sizeof(*d));
	if(!d){abort();}
	d->flip=FLIP_END;d->sheet_press=-1;d->dock_w=-1;
	char path[512],line[256],id[64],name[16];
	FILE *f=home_path(path,sizeof(path)) ? fopen(path,"r") : NULL;
	if(!f){defaults(u);count_pages(d);return;}
	char dock[DOCK_N][64]={{0}};
	while(fgets(line,sizeof(line),f) && d->n<DESK_MAX){
		struct desk_item t={.t=1};int slot,pages;
		if(sscanf(line,"pages %d",&pages)==1 && pages>0 && pages<=PAGES_MAX){d->pages=pages;}
		else if(sscanf(line,"dock %d %63s",&slot,id)==2 && slot>=0 && slot<DOCK_N && app_by_id(u,id)>=0){snprintf(dock[slot],64,"%s",id);}
		else if(sscanf(line,"app %d %d %d %63s",&t.page,&t.col,&t.row,t.id)==4 && app_by_id(u,t.id)>=0 && t.page>=0 && t.page<PAGES_MAX){t.w=t.h=1;d->it[d->n++]=t;}
		else if(sscanf(line,"widget %d %d %d %d %d %15s",&t.page,&t.col,&t.row,&t.w,&t.h,name)==6 && t.page>=0 && t.page<PAGES_MAX && t.w>0 && t.h>0){
			for(int k=0;k<NWIDGETS;k++){if(!strcmp(name,widgets[k].name)){t.kind=widgets[k].kind;widget_size(t.kind,&t.w,&t.h);d->it[d->n++]=t;}}
		}
	}
	fclose(f);
	for(int i=0;i<DOCK_N;i++){if(dock[i][0]){dock_add(d,d->ndock,dock[i],ui_w/2.f);}}
	count_pages(d);reflow(u);
}

void desk_finish(struct ui *u){free(u->desk);u->desk=NULL;}

static void item_rect(const struct desk_item *t,float *x,float *y,float *w,float *h){
	GRID;
	*x=t->page*ui_w+gx+t->col*cw;*y=gy+t->row*ch;*w=t->w*cw;*h=t->h*ch;
}

static void transform(struct layer *l,int from,float cx,float cy,float s,float deg){
	float r=deg*(float)M_PI/180,c=cosf(r)*s,n=sinf(r)*s;
	for(int i=from;i<l->n;i++){float x=l->v[i].x-cx,y=l->v[i].y-cy;l->v[i].x=cx+x*c-y*n;l->v[i].y=cy+x*n+y*c;}
}

static float flap(float t){
	if(t<=0){return 0;}
	if(t>=1){return 180;}
	if(t<.6f){float p=t/.6f;return 180*p*p;}
	float b=(t-.6f)/.4f;return 180-26*fabsf(sinf(b*2*(float)M_PI))*(1-b)*(1-b);
}

static void flip_card(struct ui *u,struct layer *l,float x,float y,float w,float h,const char *now,const char *was,float t,float sf){
	float half=h/2,hinge=y+half,rad=fminf(h*.09f,10),size=h*sf,base=hinge+size*.36f;
	struct col top0=rgb(0x3c3c3c,1),top1=rgb(0x2a2a2a,1),bot0=rgb(0x232323,1),bot1=rgb(0x161616,1),digit=rgb(0xf4f1ea,1);
	rect(l,x-1,y+3,w+2,h+3,rad+1,(struct col){0,0,0,.25f},(struct col){0,0,0,.4f});
	rect(l,x,y,w,half-.5f,rad,top0,top1);
	rect(l,x,hinge+.5f,w,half-.5f,rad,bot0,bot1);
	rect(l,x+rad,y+1,w-2*rad,1,0,white(.12f),white(.12f));
	text_fold(u,l,F_TEXT,x+w/2,base,now,(int)size,digit,hinge,0,1);
	if(t>=1 || !strcmp(now,was)){text_fold(u,l,F_TEXT,x+w/2,base,now,(int)size,digit,hinge,1,1);}
	else{
		text_fold(u,l,F_TEXT,x+w/2,base,was,(int)size,digit,hinge,1,1);
		float a=flap(t),k=cosf(a*(float)M_PI/180),shade=(1-fabsf(k))*.6f;
		if(k>0){
			float fh=half*k,s=.35f*(1-k);
			rect(l,x,hinge,w,half,rad,(struct col){0,0,0,s},(struct col){0,0,0,s*.3f});
			rect(l,x,hinge-fh,w,fh,fminf(rad,fh/2),top0,top1);
			text_fold(u,l,F_TEXT,x+w/2,base,was,(int)size,digit,hinge,0,k);
			rect(l,x,hinge-fh,w,fh,fminf(rad,fh/2),(struct col){0,0,0,shade},(struct col){0,0,0,shade});
		}else{
			float fh=-half*k;
			rect(l,x,hinge,w,fh,fminf(rad,fh/2),bot0,bot1);
			text_fold(u,l,F_TEXT,x+w/2,base,now,(int)size,digit,hinge,1,-k);
			rect(l,x,hinge,w,fh,fminf(rad,fh/2),(struct col){0,0,0,shade},(struct col){0,0,0,shade});
		}
	}
	float seam=h<60 ? .35f : .85f,sh=h<60 ? 1 : 2;
	rect(l,x,hinge-sh/2,w,sh,0,(struct col){0,0,0,seam},(struct col){0,0,0,seam});
	float ph=fmaxf(h*.12f,6);
	rect(l,x-2,hinge-ph/2,4,ph,2,rgb(0x8a8a8a,1),rgb(0x4a4a4a,1));
	rect(l,x+w-2,hinge-ph/2,4,ph,2,rgb(0x8a8a8a,1),rgb(0x4a4a4a,1));
}

static float card_t(struct desk *d,int i){return clampf((d->flip-i*FLIP_STAGGER)/FLIP_S,0,1);}

static void clock_widget(struct ui *u,struct layer *l,float x,float y,float w,float h){
	struct desk *d=u->desk;
	float gap=fmaxf(w*.035f,8),vgap=8,dh=clampf(h*.2f,30,46),chh=fminf(fminf(h-16-dh-vgap,(w-16-gap)/2/1.1f),170),cw=chh*1.1f;
	float bw=2*cw+gap,bh=chh+vgap+dh,bx=x+(w-bw)/2,by=y+(h-bh)/2;
	char hn[3]={d->now[0],d->now[1],0},mn[3]={d->now[3],d->now[4],0},hw[3]={d->was[0],d->was[1],0},mw[3]={d->was[3],d->was[4],0};
	flip_card(u,l,bx,by,cw,chh,hn,hw,card_t(d,1),.78f);
	flip_card(u,l,bx+cw+gap,by,cw,chh,mn,mw,card_t(d,0),.78f);
	bool tight=bw<330;
	flip_card(u,l,bx,by+chh+vgap,bw,dh,tight ? d->short_now : d->date_now,tight ? d->short_was : d->date_was,card_t(d,2),.46f);
}

static void time_widget(struct ui *u,struct layer *l,float x,float y,float w,float h){
	struct desk *d=u->desk;
	float pw=w-16,ph=fminf(h-16,pw*.5f),px=x+8,py=y+(h-ph)/2;
	ry_target(u,l);
	ry_veil(px,py,pw,ph,ph*.22f,.42f,.55f);
	ry_display(px+pw/2,py+ph*.62f,d->now,(int)(ph*.5f),1,1);
	ry_text(F_TEXT,px+pw/2,py+ph*.86f,d->short_now,(int)fmaxf(ph*.14f,12),C_WHITE,.85f,1);
}

static void widget(struct ui *u,struct layer *l,int kind,float x,float y,float w,float h){
	if(kind==K_CLOCK){clock_widget(u,l,x,y,w,h);}
	else{time_widget(u,l,x,y,w,h);}
}

static void app_label(struct ui *u,struct layer *l,int app,float cx,float y,float w){
	ry_target(u,l);ry_label_tint(RY_T_SUB,cx,y+8+ICON+28,w-6,u->apps[app].name,1,C_WHITE,1);
}

static void app_tile(struct ui *u,struct layer *l,int app,float cx,float y,float w){
	app_icon(u,l,cx-ICON/2.f,y+8,app);app_label(u,l,app,cx,y,w);
}

static void draw_item(struct ui *u,struct layer *l,const struct desk_item *t,float x,float y,float w,float h){
	if(t->kind!=K_APP){widget(u,l,t->kind,x,y,w,h);return;}
	int a=app_by_id(u,t->id);
	if(a>=0){app_tile(u,l,a,x+w/2,y+(h-ICON-40)/2,SLOT);}
}

/* the landing: a spring into place with a little overshoot, the size settling down from the lifted one */
static void landing(float t,float *k,float *s){
	float x=t*LAND_S*10;
	*k=1-expf(-x)*(cosf(x*1.1f)+.9f*sinf(x*1.1f));
	*s=1+.12f*expf(-x*.9f)*cosf(x*1.6f);
}

static void dates(char *full,size_t n,char *shortened,size_t sn){
	time_t now=time(NULL);struct tm tm;localtime_r(&now,&tm);
	/* TRANSLATORS: the home screen's date: weekday, day of the month, month ("Thursday, 10 December") */
	snprintf(full,n,_("%1$s, %2$d %3$s"),i18n_weekday(tm.tm_wday,false),tm.tm_mday,i18n_month(tm.tm_mon));
	/* TRANSLATORS: the short home screen date when the widget is narrow: short weekday, day of the month, short month ("Thu, 10 Dec") */
	snprintf(shortened,sn,_("%1$s, %2$d %3$s"),i18n_weekday(tm.tm_wday,true),tm.tm_mday,i18n_month_short(tm.tm_mon));
}

static void draw_dock(struct ui *u,struct layer *l);
static bool dock_still(struct ui *u);

void desk_build(struct ui *u,struct layer *home,struct layer *dock,const char *hm){
	struct desk *d=u->desk;GRID;(void)dock;
	char full[96],shortd[64];dates(full,sizeof(full),shortd,sizeof(shortd));
	if(strcmp(hm,d->now) || strcmp(full,d->date_now)){
		if(d->now[0]){
			memcpy(d->was,d->now,sizeof(d->was));memcpy(d->date_was,d->date_now,sizeof(d->date_was));memcpy(d->short_was,d->short_now,sizeof(d->short_was));d->flip=0;
		}
		snprintf(d->now,sizeof(d->now),"%s",hm);snprintf(d->date_now,sizeof(d->date_now),"%s",full);snprintf(d->short_now,sizeof(d->short_now),"%s",shortd);
	}
	static int lc,lr;
	if(nc!=lc || nr!=lr){lc=nc;lr=nr;reflow(u);}
	bool flipping=d->flip<FLIP_END;
	for(int i=0;i<d->n;i++){
		struct desk_item *t=&d->it[i];float x,y,w,h;item_rect(t,&x,&y,&w,&h);
		int a=t->kind==K_APP && t->t>=1 ? app_by_id(u,t->id) : -1;
		if(a>=0){app_icon(u,home,x+(w-ICON)/2,y+(h-ICON-40)/2+8,a);}
	}
	for(int i=0;i<d->n;i++){
		struct desk_item *t=&d->it[i];float x,y,w,h;item_rect(t,&x,&y,&w,&h);
		int a=t->kind==K_APP ? app_by_id(u,t->id) : -1;
		if(t->t>=1 && a>=0){app_label(u,home,a,x+w/2,y+(h-ICON-40)/2,SLOT);}
		else if(t->t>=1 && t->kind!=K_APP && !(t->kind==K_CLOCK && flipping)){draw_item(u,home,t,x,y,w,h);}
		if(t->kind==K_APP && a<0){continue;}
		if(t->kind==K_APP){item(u,L_HOME,A_LAUNCH,a,x+(w-SLOT)/2,y+(h-ICON-40)/2,SLOT,ICON+40);}
		else{item(u,L_HOME,A_NONE,0,x,y,w,h);}
		u->items[u->nitems-1].ref=i;
	}
	float sw=dock_slot(d->ndock),bw=d->ndock*sw+16,bx=(ui_w-bw)/2,by=dock_top();
	u->dock[0]=bx;u->dock[1]=by;u->dock[2]=bw;u->dock[3]=DOCK_H;
	for(int i=0;i<d->ndock;i++){
		int a=app_by_id(u,d->dock[i]);
		if(a<0){continue;}
		item(u,L_DOCK,A_LAUNCH,a,bx+8+i*sw,by+2,sw,DOCK_H-4);u->items[u->nitems-1].ref=100+i;
	}
	d->baked=dock_still(u);
	if(d->baked){draw_dock(u,dock);}
}

static void dock_layout(struct desk *d,int *gap,float *target_w){
	*gap=-1;
	if(d->dragging && d->tdock>=0 && d->tswap<0){*gap=d->tdock;}
	int slots=d->ndock+(*gap>=0);
	*target_w=(slots ? slots : 1)*dock_slot(slots)+16;
}

static float dock_slot_x(struct desk *d,int i,int gap){
	return (ui_w-d->dock_w)/2+8+(i+(gap>=0 && i>=gap)+.5f)*dock_slot(d->ndock+(gap>=0));
}

static void draw_dock(struct ui *u,struct layer *l){
	struct desk *d=u->desk;
	float by=dock_top(),bx=(ui_w-d->dock_w)/2;
	if(d->ndock || d->dragging){ry_target(u,l);ry_veil(bx,by,d->dock_w,DOCK_H,18,.38f,.48f);}
	int gap;float tw;dock_layout(d,&gap,&tw);
	int slots=d->ndock+(gap>=0);float sw=dock_slot(slots),k0=dock_shrink(slots);
	for(int k=0;k<2*d->ndock;k++){
		int i=k%d->ndock,a=app_by_id(u,d->dock[i]);
		if(a<0){continue;}
		int from=l->n;float sc=k0;
		if(k<d->ndock){app_icon(u,l,d->dock_x[i]-ICON/2.f,by+10,a);}
		else{app_label(u,l,a,d->dock_x[i],by+2,sw/k0);}
		if(d->dock_t[i]<1){float t;landing(d->dock_t[i],&t,&sc);sc*=k0;}
		if(d->dragging && d->tswap==i){sc*=.88f;}
		if(sc!=1){transform(l,from,d->dock_x[i],by+DOCK_H/2,sc,0);}
	}
	ry_target(u,l);ry_dots(ui_w/2.f,ui_h-14,d->pages<PAGES_MAX ? d->pages : PAGES_MAX,u->page.x,6,1);
}

static void pop_open(struct ui *u,float x,float y){
	struct desk *d=u->desk;
	d->pop_w=POP_W;
	ry_target(u,&u->dynamic);d->pop_w=fmaxf(d->pop_w,ry_menu_width(d->pop_label,d->pop_n));
	x+=POP_W/2.f-d->pop_w/2;
	d->pop_x=clampf(x,8,ui_w-d->pop_w-8);d->pop_y=clampf(y,STATUS+8,ui_h-8-d->pop_n*POP_ROW-16);
	d->pop_focus=u->keys ? 0 : -1;spring_to(&d->pop,1);
	haptics_play(HAPTIC_HEAVY);
}

static void pop_add(struct desk *d,const char *label,int act,int arg,bool off){
	d->pop_label[d->pop_n]=label;d->pop_act[d->pop_n]=act;d->pop_arg[d->pop_n]=arg;d->pop_off[d->pop_n]=off;d->pop_n++;
}

static bool app_running(struct app *a){return a->pid>0 && kill(a->pid,0)==0;}

static void item_menu(struct ui *u,int ref,float x,float y){
	struct desk *d=u->desk;
	const char *id=ref>=100 ? d->dock[ref-100] : d->it[ref].kind==K_APP ? d->it[ref].id : NULL;
	int a=id ? app_by_id(u,id) : -1;
	d->pop_n=0;
	pop_add(d,ref>=100 ? _("Remove from quick launch") : _("Remove from home"),PA_REMOVE,ref,false);
	if(a>=0 && app_running(&u->apps[a])){pop_add(d,_("Close app"),PA_CLOSE,a,false);}
	pop_open(u,x-POP_W/2,y+10);
}

static void home_menu(struct ui *u,float x,float y){
	struct desk *d=u->desk;GRID;
	int page=(int)lroundf(u->page.to),col=(int)clampf(floorf((x-gx)/cw),0,63),row=(int)clampf(floorf((y-gy)/ch),0,63);
	d->pop_n=0;
	pop_add(d,_("Widgets"),PA_WIDGETS,page<<16|col<<8|row,false);
	pop_add(d,_("Add page"),PA_PAGE_ADD,0,d->pages>=PAGES_MAX);
	pop_add(d,_("Remove page"),PA_PAGE_DEL,page,d->pages<2 || !page_empty(d,page));
	pop_open(u,x-POP_W/2,y+10);
}

static void lift(struct ui *u,float x,float y){
	struct desk *d=u->desk;
	d->orig=d->drag;d->dragging=true;d->drop_remove=false;d->tdock=-1;d->tswap=-1;d->tpage=-1;d->edge_at=0;d->pages_before=d->pages;
	d->gx=x;d->gy=y;d->vx=0;d->move_at=milliseconds();
	d->lift=(struct spring){0,0,1};d->tilt=(struct spring){0,0,0};spring_to(&d->rbar,1);d->rhot=(struct spring){0,0,0};
	haptics_play(HAPTIC_HEAVY);
	u->gesture=G_DRAG;u->dirty=true;
}

static void start_drag(struct ui *u,int ref,float x,float y){
	struct desk *d=u->desk;GRID;float ix,iy;
	d->fresh=false;d->travel=0;
	if(ref>=100){
		int k=ref-100;
		d->drag=(struct desk_item){.w=1,.h=1,.kind=K_APP,.t=1};snprintf(d->drag.id,sizeof(d->drag.id),"%s",d->dock[k]);
		ix=d->dock_x[k]-cw/2;iy=dock_top()+DOCK_H/2-ch/2;
		d->from_dock=k;dock_del(d,k);
	}else{
		d->drag=d->it[ref];d->drag.t=1;d->from_dock=-1;d->it[ref]=d->it[--d->n];
		float w,h;item_rect(&d->drag,&ix,&iy,&w,&h);ix-=u->page.x*ui_w;
	}
	d->ox=x-ix;d->oy=y-iy;
	lift(u,x,y);
}

static void start_fresh(struct ui *u,int kind,float x,float y){
	struct desk *d=u->desk;GRID;
	d->drag=(struct desk_item){.kind=kind,.t=1};widget_size(kind,&d->drag.w,&d->drag.h);
	d->fresh=true;d->from_dock=-1;d->travel=99;d->ox=d->drag.w*cw/2;d->oy=d->drag.h*ch/2;
	lift(u,x,y);
}

bool desk_hold(struct server *s,struct item *it,double x,double y){
	struct ui *u=s->ui;struct desk *d=u->desk;
	if(it && it->layer==L_APPS && it->act==A_LAUNCH){
		struct app *a=&u->apps[it->arg];
		d->pop_n=0;
		pop_add(d,_("Add to home"),PA_HOME,it->arg,false);
		pop_add(d,_("Add to quick launch"),PA_DOCK,it->arg,d->ndock>=dock_max());
		if(app_running(a)){pop_add(d,_("Close app"),PA_CLOSE,it->arg,false);}
		pop_open(u,(float)x-POP_W/2,(float)y+10);u->gesture=G_HELD;return true;
	}
	if(it && (it->layer==L_HOME || it->layer==L_DOCK) && it->ref>=0){
		if(u->keys){item_menu(u,it->ref,(float)x,(float)y);u->gesture=G_HELD;}
		else{start_drag(u,it->ref,(float)x,(float)y);}
		return true;
	}
	if(!it && u->home && !is_open(&u->menu) && !is_open(&u->shade) && !is_open(&u->tasks)){home_menu(u,(float)x,(float)y);u->gesture=G_HELD;return true;}
	return false;
}

/* new things land where they were put, the first free place otherwise */
static void place(struct ui *u,struct desk_item t,int page,int col,int row){
	struct desk *d=u->desk;
	if(d->n>=DESK_MAX){return;}
	if(!cell_free(d,page,col,row,t.w,t.h,-1) && !find_free(d,page,t.w,t.h,&page,&col,&row)){return;}
	t.page=page;t.col=col;t.row=row;
	float x,y,w,h;item_rect(&t,&x,&y,&w,&h);
	t.t=0;t.fx=x;t.fy=y-24;
	d->it[d->n++]=t;count_pages(d);spring_to(&u->page,(float)page);
}

static void sheet_add(struct ui *u,int k){
	struct desk *d=u->desk;
	struct desk_item t={.kind=widgets[k].kind};widget_size(t.kind,&t.w,&t.h);
	spring_to(&d->sheet,0);
	place(u,t,d->want>>16,d->want>>8&255,d->want&255);
	haptics_play(HAPTIC_CONFIRM);save(u);u->dirty=true;
}

/* removed things swoosh into the remove bar's bin */
static void vanish(struct desk *d,int kind,const char *id,float x,float y,float w,float h){
	d->gone=(struct gone){kind,"",x,y,w,h,0};snprintf(d->gone.id,sizeof(d->gone.id),"%s",id);
	spring_to(&d->rbar,1);spring_to(&d->rhot,1);
}

static void pop_act(struct server *s,int i){
	struct ui *u=s->ui;struct desk *d=u->desk;int arg=d->pop_arg[i];
	spring_to(&d->pop,0);
	if(d->pop_off[i]){haptics_play(HAPTIC_REJECT);return;}
	haptics_play(HAPTIC_CLICK);
	switch(d->pop_act[i]){
	case PA_HOME:{
		struct desk_item t={.w=1,.h=1,.kind=K_APP};snprintf(t.id,sizeof(t.id),"%s",u->apps[arg].id);
		int p,c,r;if(find_free(d,(int)lroundf(u->page.to),1,1,&p,&c,&r)){place(u,t,p,c,r);}
		spring_to(&u->menu,0);break;
	}
	case PA_DOCK:dock_add(d,d->ndock,u->apps[arg].id,ui_w/2.f);d->dock_t[d->ndock-1]=0;spring_to(&u->menu,0);break;
	case PA_CLOSE:close_windows(s,u->apps[arg].pid);break;
	case PA_WIDGETS:d->want=arg;d->sheet_focus=u->keys ? 0 : -1;spring_to(&d->sheet,1);break;
	case PA_PAGE_ADD:d->pages++;spring_to(&u->page,(float)(d->pages-1));break;
	case PA_PAGE_DEL:if(page_empty(d,arg) && d->pages>1){page_remove(u,arg);}break;
	case PA_REMOVE:
		if(arg>=100){
			int k=arg-100;
			float sw=dock_slot(d->ndock);vanish(d,K_APP,d->dock[k],d->dock_x[k]-sw/2,dock_top()+2,sw,DOCK_H-4);dock_del(d,k);
		}else{
			float x,y,w,h;item_rect(&d->it[arg],&x,&y,&w,&h);
			vanish(d,d->it[arg].kind,d->it[arg].id,x-u->page.x*ui_w,y,w,h);d->it[arg]=d->it[--d->n];
		}
		haptics_play(HAPTIC_CONFIRM);break;
	}
	save(u);u->dirty=true;
	schedule_repaint(s,true);
}

static void target(struct ui *u){
	struct desk *d=u->desk;GRID;
	d->drop_remove=d->gy<STATUS+REMOVE_H+8;d->tdock=-1;d->tswap=-1;d->tpage=-1;
	if(d->drop_remove){return;}
	if(d->drag.kind==K_APP && d->gy>=dock_top()-8){
		float left=(ui_w-d->dock_w)/2+8;
		if(d->ndock>=dock_max()){d->tswap=(int)clampf(floorf((d->gx-left)/dock_slot(d->ndock)),0,(float)(d->ndock-1));d->tdock=d->tswap;}
		else{d->tdock=(int)clampf(floorf((d->gx-left)/dock_slot(d->ndock+1)+.5f),0,(float)d->ndock);}
		return;
	}
	float x=d->gx-d->ox+cw/2,y=d->gy-d->oy+ch/2;
	d->tpage=(int)lroundf(u->page.to);
	d->tcol=(int)clampf(floorf((x-gx)/cw),0,(float)(nc-d->drag.w));d->trow=(int)clampf(floorf((y-gy)/ch),0,(float)(nr-d->drag.h));
}

static int occupant(struct desk *d,int page,int col,int row){
	for(int i=0;i<d->n;i++){struct desk_item *t=&d->it[i];if(t->page==page && col>=t->col && col<t->col+t->w && row>=t->row && row<t->row+t->h){return i;}}
	return -1;
}

/* the dragged item's top left in page-strip coordinates */
static void drag_at(struct ui *u,float *x,float *y){
	struct desk *d=u->desk;float s=1+.12f*d->lift.x;
	*x=d->gx-d->ox*s+u->page.x*ui_w;*y=d->gy-d->oy*s;
}

static void put_back(struct ui *u,struct desk_item t,float fx,float fy){
	struct desk *d=u->desk;
	if(d->from_dock>=0){dock_add(d,d->from_dock,t.id,fx-u->page.x*ui_w+dock_slot(d->ndock+1)/2);d->dock_t[d->from_dock]=0;return;}
	t.page=d->orig.page;t.col=d->orig.col;t.row=d->orig.row;t.t=0;t.fx=fx;t.fy=fy;d->it[d->n++]=t;
}

static void drop(struct server *s){
	struct ui *u=s->ui;struct desk *d=u->desk;float fx,fy;GRID;
	d->dragging=false;target(u);drag_at(u,&fx,&fy);
	if(!d->drop_remove){spring_to(&d->rbar,0);}
	float sx=fx-u->page.x*ui_w;
	if(!d->fresh && d->travel<10){
		struct desk_item t=d->orig;
		if(d->from_dock>=0){dock_add(d,d->from_dock,t.id,sx+cw/2);item_menu(u,100+d->from_dock,d->gx,d->gy);}
		else{d->it[d->n++]=t;item_menu(u,d->n-1,d->gx,d->gy);}
		u->gesture=G_HELD;u->dirty=true;return;
	}
	if(d->drop_remove){vanish(d,d->drag.kind,d->drag.id,sx,fy,d->drag.w*cw*1.12f,d->drag.h*ch*1.12f);haptics_play(HAPTIC_CONFIRM);}
	else if(d->tdock>=0){
		if(d->tswap>=0){
			struct desk_item had={.w=1,.h=1,.kind=K_APP,.t=1};snprintf(had.id,sizeof(had.id),"%s",d->dock[d->tswap]);
			float hx=d->dock_x[d->tswap]-cw/2+u->page.x*ui_w;
			snprintf(d->dock[d->tswap],64,"%s",d->drag.id);d->dock_x[d->tswap]=sx+cw/2;d->dock_t[d->tswap]=0;
			put_back(u,had,hx,dock_top());
		}
		else{dock_add(d,d->tdock,d->drag.id,sx+cw/2);d->dock_t[d->tdock]=0;}
		haptics_play(HAPTIC_CLICK);
	}
	else if(d->tpage>=0 && cell_free(d,d->tpage,d->tcol,d->trow,d->drag.w,d->drag.h,-1)){
		d->drag.page=d->tpage;d->drag.col=d->tcol;d->drag.row=d->trow;d->drag.t=0;d->drag.fx=fx;d->drag.fy=fy;d->it[d->n++]=d->drag;haptics_play(HAPTIC_CLICK);
	}
	else{
		int o=d->tpage>=0 ? occupant(d,d->tpage,d->tcol,d->trow) : -1;
		if(o>=0 && !d->fresh && d->drag.kind==K_APP && d->it[o].kind==K_APP){
			struct desk_item had=d->it[o];float hx,hy,hw,hh;item_rect(&had,&hx,&hy,&hw,&hh);
			d->it[o]=d->drag;d->it[o].page=had.page;d->it[o].col=had.col;d->it[o].row=had.row;d->it[o].t=0;d->it[o].fx=fx;d->it[o].fy=fy;
			put_back(u,had,hx,hy);haptics_play(HAPTIC_CLICK);
		}
		else if(d->fresh){vanish(d,d->drag.kind,d->drag.id,sx,fy,d->drag.w*cw,d->drag.h*ch);haptics_play(HAPTIC_REJECT);}
		else{put_back(u,d->orig,fx,fy);haptics_play(HAPTIC_REJECT);}
	}
	while(d->pages>d->pages_before && page_empty(d,d->pages-1)){page_remove(u,d->pages-1);}
	count_pages(d);save(u);u->dirty=true;
}

static void sheet_card(struct ui *u,int k,float *x,float *y,float *w,float *h){
	struct desk *d=u->desk;
	float cw=fminf(260,(ui_w-48)/2.f),top=STATUS+64+(1-d->sheet.x)*ui_h;
	int per=(int)((ui_w-16)/(cw+16));if(per<1){per=1;}
	float left=(ui_w-per*(cw+16)+16)/2;
	*w=cw;*h=cw*.62f+46;*x=left+(k%per)*(cw+16);*y=top+(k/per)*(*h+16);
}

static int sheet_hit(struct ui *u,float x,float y){
	for(int k=0;k<NWIDGETS;k++){float cx,cy,cw,ch;sheet_card(u,k,&cx,&cy,&cw,&ch);if(x>=cx && y>=cy && x<cx+cw && y<cy+ch){return k;}}
	return -1;
}

void desk_cancel(struct ui *u){
	struct desk *d=u->desk;
	if(d->dragging){
		d->dragging=false;
		if(d->fresh){}
		else if(d->from_dock>=0){dock_add(d,d->from_dock,d->orig.id,ui_w/2.f);}
		else if(d->n<DESK_MAX){d->it[d->n++]=d->orig;}
		while(d->pages>d->pages_before && page_empty(d,d->pages-1)){page_remove(u,d->pages-1);}
		u->dirty=true;
	}
	spring_to(&d->rbar,0);spring_to(&d->rhot,0);spring_to(&d->pop,0);spring_to(&d->sheet,0);d->sheet_press=-1;
	if(u->gesture==G_DRAG){u->gesture=G_NONE;}
}

bool desk_touch(struct server *s,double x,double y,int state){
	struct ui *u=s->ui;struct desk *d=u->desk;
	if(!u->home){return false;}
	if(is_open(&d->pop)){
		if(state==1){
			int hit=-1;
			for(int i=0;i<d->pop_n;i++){if(x>=d->pop_x && x<d->pop_x+d->pop_w && y>=d->pop_y+8+i*POP_ROW && y<d->pop_y+8+(i+1)*POP_ROW){hit=i;}}
			if(hit>=0){pop_act(s,hit);}else{spring_to(&d->pop,0);}
			u->gesture=G_HELD;schedule_repaint(s,true);
		}
		else if(state==0){u->gesture=G_NONE;}
		return true;
	}
	if(is_open(&d->sheet)){
		if(state==1){
			d->sheet_x0=(float)x;d->sheet_y0=(float)y;d->sheet_at=milliseconds();d->sheet_press=sheet_hit(u,(float)x,(float)y);
			if(x>ui_w-60 && y<STATUS+60){spring_to(&d->sheet,0);d->sheet_press=-1;haptics_play(HAPTIC_CLICK);}
		}
		else if(state==2 && d->sheet_press>=0 && hypotf((float)x-d->sheet_x0,(float)y-d->sheet_y0)>10){d->sheet_press=-1;}
		else if(state==0){
			if(d->sheet_press>=0 && sheet_hit(u,(float)x,(float)y)==d->sheet_press){sheet_add(u,d->sheet_press);}
			d->sheet_press=-1;
		}
		schedule_repaint(s,true);
		return true;
	}
	if(u->gesture!=G_DRAG){return false;}
	uint32_t now=milliseconds();float dt=(now-d->move_at)/1000.f;
	if(dt>.001f){d->vx=d->vx*.5f+((float)x-d->gx)/dt*.5f;}
	d->travel+=hypotf((float)x-d->gx,(float)y-d->gy);d->move_at=now;
	d->gx=(float)x;d->gy=(float)y;
	spring_to(&d->tilt,clampf(d->vx/80,-12,12));
	if(state==0){drop(s);if(u->gesture==G_DRAG){u->gesture=G_NONE;}}
	schedule_repaint(s,true);
	return true;
}

bool desk_key(struct server *s,uint32_t key,uint32_t state){
	struct ui *u=s->ui;struct desk *d=u->desk;
	if(is_open(&d->sheet)){
		if(!state){return true;}
		u->keys=true;
		if(key==KEY_LEFT || key==KEY_UP){d->sheet_focus=d->sheet_focus>0 ? d->sheet_focus-1 : 0;}
		else if(key==KEY_RIGHT || key==KEY_DOWN){d->sheet_focus=d->sheet_focus<NWIDGETS-1 ? d->sheet_focus+1 : NWIDGETS-1;}
		else if((key==KEY_OK || key==KEY_ENTER) && d->sheet_focus>=0){sheet_add(u,d->sheet_focus);}
		else if(key==KEY_BACKSPACE || key==KEY_ESC || key==KEY_HANGUP_PHONE || key==KEY_HOMEPAGE){spring_to(&d->sheet,0);}
		schedule_repaint(s,true);
		return true;
	}
	if(!is_open(&d->pop)){return false;}
	if(!state){return true;}
	u->keys=true;
	if(key==KEY_UP){d->pop_focus=d->pop_focus>0 ? d->pop_focus-1 : 0;}
	else if(key==KEY_DOWN){d->pop_focus=d->pop_focus<d->pop_n-1 ? d->pop_focus+1 : d->pop_n-1;}
	else if((key==KEY_OK || key==KEY_ENTER) && d->pop_focus>=0){pop_act(s,d->pop_focus);}
	else if(key==KEY_BACKSPACE || key==KEY_ESC || key==KEY_HANGUP_PHONE || key==KEY_HOMEPAGE){spring_to(&d->pop,0);}
	schedule_repaint(s,true);
	return true;
}

void desk_key_hold(struct server *s){
	struct ui *u=s->ui;
	struct item *it=u->focus>=0 ? &u->items[u->focus] : NULL;
	if(it && (it->layer==L_APPS || it->layer==L_HOME || it->layer==L_DOCK)){
		float ox=it->layer==L_HOME ? -u->page.x*ui_w : 0,oy=it->layer==L_APPS ? (1-u->menu.x)*ui_h-u->apps_scroll.x : 0;
		desk_hold(s,it,it->x+ox+it->w/2,it->y+oy+it->h/2);
	}
	else if(u->home && !is_open(&u->menu)){home_menu(u,ui_w/2.f,ui_h/3.f);}
	schedule_repaint(s,true);
}

void desk_turn(struct ui *u,int dir){
	struct desk *d=u->desk;
	int p=(int)lroundf(u->page.to)+dir;
	if(p<0){return;}
	if(p>d->pages-1){
		if(!d->dragging || d->pages>=PAGES_MAX){return;}
		d->pages++;
	}
	spring_to(&u->page,(float)p);haptics_play(HAPTIC_TICK);u->dirty=true;
}

void desk_step(struct server *s,float dt){
	struct ui *u=s->ui;struct desk *d=u->desk;
	if((u->locked || !u->home || u->call_shown) && (d->dragging || is_open(&d->pop) || is_open(&d->sheet))){desk_cancel(u);}
	if(u->gesture!=G_PAGE){spring_step(&u->page,dt,400);}
	spring_step(&d->pop,dt,500);spring_step(&d->sheet,dt,300);
	spring_step(&d->lift,dt,500);spring_step(&d->tilt,dt,300);spring_step(&d->rbar,dt,400);spring_step(&d->rhot,dt,600);
	if(d->dragging && milliseconds()-d->move_at>80){spring_to(&d->tilt,0);d->vx=0;}
	if(d->flip<FLIP_END){d->flip+=dt;if(d->flip>=FLIP_END){u->dirty=true;}}
	for(int i=0;i<d->n;i++){if(d->it[i].t<1){d->it[i].t+=dt/LAND_S;if(d->it[i].t>=1){d->it[i].t=1;u->dirty=true;}}}
	spring_step(&d->gulp,dt,700);
	if(d->gone.w>0 && d->gone.t<1){
		d->gone.t+=dt/GONE_S;
		if(d->gone.t>=1){d->gulp.v=9;spring_to(&d->rbar,0);spring_to(&d->rhot,0);haptics_play(HAPTIC_TICK);}
	}
	int gap;float tw;dock_layout(d,&gap,&tw);
	float e=fminf(1,dt*14);
	d->dock_w=d->dock_w<0 ? tw : d->dock_w+(tw-d->dock_w)*e;
	if(fabsf(d->dock_w-tw)<.3f){d->dock_w=tw;}
	for(int i=0;i<d->ndock;i++){
		float to=dock_slot_x(d,i,gap);
		d->dock_x[i]+=(to-d->dock_x[i])*e;
		if(fabsf(to-d->dock_x[i])<.3f){d->dock_x[i]=to;}
		if(d->dock_t[i]<1){d->dock_t[i]=fminf(1,d->dock_t[i]+dt/LAND_S);}
	}
	if(u->press_at && (u->gesture==G_TAP || u->gesture==G_MENU || u->gesture==G_MENU_OPEN)){
		float p=((int)(milliseconds()-u->press_at)-PRESS_QUIET)/(float)(HOLD-PRESS_QUIET);
		if(p>0){haptics_texture(clampf(p,0,1));}
	}
	if(d->sheet_press>=0 && is_open(&d->sheet) && milliseconds()-d->sheet_at>HOLD){
		int k=d->sheet_press;d->sheet_press=-1;spring_to(&d->sheet,0);
		start_fresh(u,widgets[k].kind,d->sheet_x0,d->sheet_y0);
	}
	if(dock_still(u)!=d->baked){u->dirty=true;}
	if(!d->dragging){return;}
	bool edge=d->gx<EDGE || d->gx>ui_w-EDGE;uint32_t now=milliseconds();
	if(!edge){d->edge_at=0;}
	else if(!d->edge_at){d->edge_at=now;}
	else if(now-d->edge_at>EDGE_MS){desk_turn(u,d->gx<EDGE ? -1 : 1);d->edge_at=now;}
	bool hot=d->drop_remove;target(u);
	if(hot!=d->drop_remove){spring_to(&d->rhot,d->drop_remove ? 1 : 0);haptics_play(d->drop_remove ? HAPTIC_CLICK : HAPTIC_TICK);}
}

static bool dock_still(struct ui *u){
	struct desk *d=u->desk;int gap;float tw;dock_layout(d,&gap,&tw);
	if(d->dragging || d->dock_w!=tw || u->gesture==G_PAGE || spring_moving(&u->page)){return false;}
	for(int i=0;i<d->ndock;i++){if(d->dock_x[i]!=dock_slot_x(d,i,gap) || d->dock_t[i]<1){return false;}}
	return true;
}

bool desk_moving(struct ui *u){
	struct desk *d=u->desk;
	int gap;float tw;dock_layout(d,&gap,&tw);
	bool busy=d->dock_w!=tw;
	for(int i=0;i<d->ndock && !busy;i++){busy=d->dock_x[i]!=dock_slot_x(d,i,gap) || d->dock_t[i]<1;}
	for(int i=0;i<d->n && !busy;i++){busy=d->it[i].t<1;}
	return busy || d->dragging || d->flip<FLIP_END || spring_moving(&d->pop) || spring_moving(&d->sheet) || spring_moving(&d->rbar) ||
		spring_moving(&d->rhot) || spring_moving(&d->gulp) || (d->gone.w>0 && d->gone.t<1) || u->press_at || (u->gesture!=G_PAGE && spring_moving(&u->page));
}

void desk_draw_under(struct ui *u,struct layer *l){
	struct desk *d=u->desk;GRID;
	float off=-u->page.x*ui_w;
	bool flipping=d->flip<FLIP_END;
	for(int i=0;i<d->n;i++){
		struct desk_item *t=&d->it[i];float x,y,w,h;item_rect(t,&x,&y,&w,&h);
		if(t->t<1){
			float k,sc;landing(t->t,&k,&sc);
			float lx=t->fx+(x-t->fx)*k+off,ly=t->fy+(y-t->fy)*k;int from=l->n;
			draw_item(u,l,t,lx,ly,w,h);transform(l,from,lx+w/2,ly+h/2,sc,0);
		}
		else if(t->kind==K_CLOCK && flipping){draw_item(u,l,t,x+off,y,w,h);}
	}
	if(d->dragging && d->tpage>=0){
		bool ok=cell_free(d,d->tpage,d->tcol,d->trow,d->drag.w,d->drag.h,-1);
		float x=gx+d->tcol*cw+d->tpage*ui_w+off,y=gy+d->trow*ch;
		ry_target(u,l);ry_fill(x+4,y+4,d->drag.w*cw-8,d->drag.h*ch-8,16,C_WHITE,C_WHITE,ok ? .18f : .06f);
	}
	if(!d->baked){draw_dock(u,l);}
}

static void pop_draw(struct ui *u,struct layer *l){
	struct desk *d=u->desk;float a=clampf(d->pop.x,0,1);
	if(a<=.01f){return;}
	float x=d->pop_x,y=d->pop_y+(1-a)*8;int from=l->n;
	ry_target(u,l);ry_menu(x,y,d->pop_w,POP_ROW,d->pop_label,d->pop_off,d->pop_n,u->keys ? d->pop_focus : -1,a);
	transform(l,from,x+d->pop_w/2,y,.92f+.08f*a,0);
}

static void sheet_draw(struct ui *u,struct layer *l){
	struct desk *d=u->desk;
	if(d->sheet.x<=.001f){return;}
	float y0=(1-d->sheet.x)*ui_h;
	ry_target(u,l);
	ry_veil(0,y0,ui_w,ui_h*1.25f,0,.94f,.97f);
	ry_label_fit(RY_T_HEADER,24,y0+STATUS+44,ui_w-90,_("Widgets"),0,1);
	ry_icon(ui_w-34,y0+STATUS+30,0xe5cd,26,C_WHITE,.85f);
	for(int k=0;k<NWIDGETS;k++){
		float x,y,w,h;sheet_card(u,k,&x,&y,&w,&h);
		ry_target(u,l);
		if(u->keys && k==d->sheet_focus){ry_ring(x,y,w,h,18,1);}
		ry_card(x,y,w,h,1);
		/* the preview sits on a wallpaper-like tile */
		float pw=w-16,ph=h-54;
		ry_fill(x+8,y+8,pw,ph,12,0x3d3a6b,0x2a2650,1);
		int wc,wr;widget_size(widgets[k].kind,&wc,&wr);
		widget(u,l,widgets[k].kind,x+8,y+8,pw,ph);
		char sz[32];snprintf(sz,sizeof(sz),"%d \xc3\x97 %d",wc,wr);
		ry_target(u,l);
		float sw=ry_label_width(RY_T_SUB,sz);
		ry_label_fit(RY_T_BUTTON,x+14,y+h-16,w-sw-40,_(widgets[k].title),0,1);
		ry_label(RY_T_SUB,x+w-14,y+h-16,sz,2,1);
		if(k==d->sheet_press){ry_fill(x,y,w,h,18,C_WHITE,C_WHITE,.08f);}
	}
	ry_label_fit(RY_T_SUB,ui_w/2.f,ui_h-20+y0,ui_w-32,_("Tap to add, hold to place it yourself"),1,.85f);
}

static void remove_bar(struct ui *u,struct layer *l){
	struct desk *d=u->desk;float b=clampf(d->rbar.x,0,1.2f),hot=clampf(d->rhot.x,0,1.2f);
	if(b<=.01f){return;}
	float h=REMOVE_H+10*hot,y=STATUS-(1-b)*(h+STATUS);
	/* dark red that glows as an item hovers over it */
	uint32_t top=(uint32_t)lroundf(255*(.08f+.7f*hot))<<16|0x0a0a,bottom=(uint32_t)lroundf(255*(.05f+.55f*hot))<<16|0x0505;
	ry_target(u,l);
	ry_fill(0,y,ui_w,h,0,top,bottom,.72f);
	int from=l->n;float cx=ui_w/2.f-48,cy=y+h/2;
	ry_icon(cx,cy,hot>.5f ? 0xe92b : 0xe872,22,C_WHITE,1);
	transform(l,from,cx,cy,1+.3f*hot+.5f*d->gulp.x,d->dragging && hot>.05f ? 14*sinf(milliseconds()/45.f)*hot : 0);
	ry_text(F_TEXT,cx+20,cy+6,_("Remove"),17+(int)(2*hot),C_WHITE,1,0);
}

static void gone_draw(struct ui *u,struct layer *l){
	struct desk *d=u->desk;struct gone *g=&d->gone;
	if(g->w<=0 || g->t>=1){return;}
	struct desk_item it={.kind=g->kind,.t=1};snprintf(it.id,sizeof(it.id),"%s",g->id);
	float sx=g->x+g->w/2,sy=g->y+g->h/2,tx=ui_w/2.f-48,ty=STATUS+REMOVE_H/2.f,base=fminf(1,ICON/fmaxf(g->w,g->h));
	/* the newest copy last: a short trail of fainter, earlier copies behind it */
	for(int k=3;k>=0;k--){
		float t=g->t-k*.07f;
		if(t<0){continue;}
		float e=t*t,cx=sx+(tx-sx)*e,cy=sy+(ty-sy)*e-sinf(t*(float)M_PI)*fminf(40,hypotf(tx-sx,ty-sy)*.3f),s=(1-e)*(1-.4f*(1-base)*t)+.02f,a=(k ? .3f/k : 1)*(1-clampf((t-.6f)/.4f,0,1));
		int from=l->n;
		draw_item(u,l,&it,g->x,g->y,g->w,g->h);
		for(int i=from;i<l->n;i++){l->v[i].x=cx+(l->v[i].x-sx)*s;l->v[i].y=cy+(l->v[i].y-sy)*s;l->v[i].r*=a;l->v[i].g*=a;l->v[i].b*=a;l->v[i].a*=a;}
	}
}

static void press_ring(struct ui *u,struct layer *l){
	if(!u->press_at || (u->gesture!=G_TAP && u->gesture!=G_MENU && u->gesture!=G_MENU_OPEN)){return;}
	float p=clampf(((int)(milliseconds()-u->press_at)-PRESS_QUIET)/(float)(HOLD-PRESS_QUIET),0,1);
	if(p<=0){return;}
	float r=22+6*p,spin=milliseconds()/300.f;
	for(int i=0;i<8;i++){
		float on=clampf(p*8-i,0,1),a=i*.785f+spin;
		if(on<=0){continue;}
		ry_target(u,l);ry_fill((float)u->x0+cosf(a)*r-3,(float)u->y0+sinf(a)*r-3,6,6,3,C_WHITE,C_WHITE,.85f*on);
	}
}

void desk_draw_over(struct ui *u,struct layer *l){
	struct desk *d=u->desk;
	remove_bar(u,l);
	gone_draw(u,l);
	if(d->dragging){
		GRID;
		float s=1+.12f*d->lift.x,w=d->drag.w*cw,h=d->drag.h*ch,x=d->gx-d->ox*s,y=d->gy-d->oy*s;
		int from=l->n;
		if(d->drag.kind==K_APP){float is=ICON*s;ry_target(u,l);ry_veil(x+(w*s-is)/2+3,y+(h*s-(ICON+40)*s)/2+8*s+10,is,is,16,.25f*d->lift.x,.25f*d->lift.x);}
		int body=l->n;
		draw_item(u,l,&d->drag,x,y,w,h);
		transform(l,body,x,y,s,0);
		transform(l,from,d->gx,d->gy,d->drop_remove ? .8f : 1,d->tilt.x);
	}
	press_ring(u,l);
	sheet_draw(u,l);
	pop_draw(u,l);
}
