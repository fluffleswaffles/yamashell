// SPDX-License-Identifier: GPL-2.0-only
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#ifdef RY_SHELL
#include "ui.h"
#else
#include "app.h"
#endif
#include "haptics.h"
#include "i18n.h"
#include "widgets.h"

struct ry_style ry_styles[RY_T_COUNT]={
	[RY_T_ROW]={F_TEXT,19,1},[RY_T_TITLE]={F_LIGHT,34,1},[RY_T_HEADER]={F_LIGHT,28,1},[RY_T_NAME]={F_LIGHT,26,1},[RY_T_TIME]={F_LIGHT,32,1},[RY_T_CARD]={F_TEXT,21,1},[RY_T_ACTION]={F_TEXT,20,1},[RY_T_BIG]={F_TEXT,26,1},
	[RY_T_BUTTON]={F_TEXT,17,1},[RY_T_TAB]={F_TEXT,16,1},[RY_T_BODY]={F_TEXT,16,.75f},[RY_T_HINT]={F_TEXT,17,.7f},
	[RY_T_LEAD]={F_TEXT,18,.6f},[RY_T_SUB]={F_TEXT,15,.65f},[RY_T_CAPTION]={F_TEXT,14,.6f},[RY_T_SMALL]={F_TEXT,12,.55f},
	[RY_T_KEY]={F_TEXT,24,1},
};

static struct ry_hit *hits;
static int nhits,cap_hits;
static float pane0,pane1=1e9,box[4]={0,0,1e9,1e9};

static size_t glyph_end(const char *s,size_t i){i++;while(((unsigned char)s[i]&0xc0)==0x80){i++;}return i;}

/* as many whole characters as fit in w with an ellipsis after them */
const char *ry_fit(const struct ry_style *t,const char *s,float w,char *out,size_t n){
	if(ry_text(t->face,0,0,s,t->size,C_WHITE,0,0)<=w){return s;}
	float dots=ry_text(t->face,0,0,"…",t->size,C_WHITE,0,0);
	size_t i=0,best=0;
	while(s[i] && i<n-4){
		size_t next=glyph_end(s,i);
		if(next>n-4){break;}
		memcpy(out,s,next);out[next]=0;
		if(ry_text(t->face,0,0,out,t->size,C_WHITE,0,0)+dots>w){break;}
		best=i=next;
	}
	while(best && s[best-1]==' '){best--;}
	memcpy(out,s,best);memcpy(out+best,"…",4);
	return out;
}

float ry_label_tint(int style,float x,float y,float w,const char *s,int align,uint32_t c,float a){
	const struct ry_style *t=&ry_styles[style];char cut[256];
	if(w>0){s=ry_fit(t,s,w,cut,sizeof(cut));}
	/* a tinted label is a signal: full tone */
	return ry_text(t->face,x,y,s,t->size,c ? c : C_WHITE,a>0 ? (c ? a : t->a*a) : 0,align);
}
float ry_label(int style,float x,float y,const char *s,int align,float a){return ry_label_tint(style,x,y,0,s,align,0,a);}
float ry_label_fit(int style,float x,float y,float w,const char *s,int align,float a){return ry_label_tint(style,x,y,w,s,align,0,a);}
float ry_label_width(int style,const char *s){return ry_label_tint(style,0,0,0,s,0,0,0);}
float ry_display(float x,float y,const char *s,int size,int align,float a){return ry_text(F_LIGHT,x,y,s,size,C_WHITE,a,align);}

void ry_hits_clear(void){nhits=0;}

struct ry_hit *ry_hit(int act,int arg,float x,float y,float w,float h){
	if(nhits==cap_hits){
		struct ry_hit *n=realloc(hits,sizeof(*hits)*(size_t)(cap_hits ? cap_hits*2 : 64));
		if(!n){return NULL;}
		hits=n;cap_hits=cap_hits ? cap_hits*2 : 64;
	}
	hits[nhits]=(struct ry_hit){act,arg,x,y,w,h};
	return &hits[nhits++];
}

struct ry_hit *ry_find(double x,double y){
	for(int i=nhits-1;i>=0;i--){struct ry_hit *h=&hits[i];if(x>=h->x && x<h->x+h->w && y>=h->y && y<h->y+h->h){return h;}}
	return NULL;
}

struct ry_hit *ry_hits(int *n){*n=nhits;return hits;}

void ry_pane(float x0,float x1){pane0=x0;pane1=x1;ry_clip(0,0,ry_width(),ry_height());}
void ry_clip(float x0,float y0,float x1,float y1){box[0]=fmaxf(x0,pane0);box[1]=y0;box[2]=fminf(x1,pane1);box[3]=y1;ry_scissor(box[0],box[1],box[2],box[3]);}
void ry_clip_save(float out[4]){memcpy(out,box,sizeof(box));}
void ry_clip_restore(const float in[4]){memcpy(box,in,sizeof(box));ry_scissor(box[0],box[1],box[2],box[3]);}
void ry_clip_in(float x0,float y0,float x1,float y1){
	float b[4];ry_clip_save(b);
	box[0]=fmaxf(x0,b[0]);box[1]=fmaxf(y0,b[1]);box[2]=fminf(x1,b[2]);box[3]=fminf(y1,b[3]);ry_scissor(box[0],box[1],box[2],box[3]);
}

void ry_drag_down(struct ry_drag *d,double x,double y,struct scroll *s){
	*d=(struct ry_drag){x,y,y,s ? s->x : 0,0,ry_ms(),false};
	if(s){s->v=0;}
}

bool ry_drag_move(struct ry_drag *d,double x,double y,struct scroll *s,bool may){
	if(!d->on && may && s && fabs(y-d->y0)>10 && fabs(y-d->y0)>fabs(x-d->x0)){d->on=true;}
	if(!d->on){return false;}
	uint32_t now=ry_ms();float dt=(now-d->at)/1000.f;
	if(dt>.0005f){d->vel=d->vel*.4f+(float)((d->last-y)/dt)*.6f;}
	d->at=now;d->last=y;
	s->x=scroll_rubber(s,d->from-(float)(y-d->y0));
	return true;
}

bool ry_drag_up(struct ry_drag *d,struct scroll *s){
	if(!d->on){return false;}
	d->on=false;if(s){s->v=d->vel;}
	return true;
}

bool ry_tap(const struct ry_drag *d,double x,double y){return !d->on && fabs(x-d->x0)<=10 && fabs(y-d->y0)<=10;}

void ry_shape(float x,float y,float w,float h,float rad,int style,bool down,float a){
	uint32_t top=C_TILE,bottom=C_TILE2;
	switch(style){
	case B_FLAT:return;
	case B_GLASS:ry_fill(x,y,w,h,rad,C_WHITE,C_WHITE,(down ? .22f : .12f)*a);return;
	case B_ACCENT:top=down ? C_ACCENT2 : C_ACCENT;bottom=C_ACCENT2;break;
	case B_DANGER:top=down ? C_DANGER2 : C_DANGER;bottom=C_DANGER2;break;
	case B_GO:top=down ? 0x205732 : 0x34864f;bottom=0x205732;break;
	case B_SENT:top=0x17558b;bottom=0x103b61;break;
	case B_BUBBLE:top=bottom=C_BUBBLE;break;
	case B_CARD:top=0x343434;bottom=0x232323;break;
	default:if(down){top=C_DOWN;bottom=C_DOWN2;}
	}
	ry_fill(x,y,w,h,rad,top,bottom,a);
}

void ry_scrim(float x0,float x1,float k){ry_fill(x0,0,x1-x0,ry_height(),0,0,0,.5f*clampf(k,0,1));}
void ry_backdrop(float a){ry_fill(0,0,ry_width(),ry_height(),0,0x1f1f1f,0x080808,a);}
void ry_avatar(float cx,float cy,float r,uint32_t cp,float a){ry_fill(cx-r,cy-r,2*r,2*r,r,C_ACCENT,C_ACCENT2,.09f*a);ry_icon(cx,cy,cp,(int)(r*1.1f),C_WHITE,a);}
void ry_card(float x,float y,float w,float h,float a){ry_shape(x,y,w,h,18,B_CARD,false,a);}
void ry_menu(float x,float y,float w,float rh,const char *const *labels,const bool *off,int n,int focus,float a){
	float h=n*rh+16;
	ry_veil(x,y+3,w,h,18,.25f*a,.35f*a);
	ry_card(x,y,w,h,a);
	for(int i=0;i<n;i++){
		float ry=y+8+i*rh;
		if(i==focus){ry_select(x+6,ry,w-12,rh,1.4f*a);}
		ry_label_fit(RY_T_BUTTON,x+18,ry+rh/2+6,w-36,labels[i],0,(off && off[i] ? .4f : 1)*a);
	}
}

float ry_menu_width(const char *const *labels,int n){
	float w=0;
	for(int i=0;i<n;i++){w=fmaxf(w,ry_label_width(RY_T_BUTTON,labels[i])+40);}
	return w;
}

void ry_select(float x,float y,float w,float h,float k){ry_fill(x,y,w,h,RY_RADIUS,C_SELECT,C_SELECT2,.35f*k);}
void ry_ring(float x,float y,float w,float h,float rad,float a){ry_fill(x-3,y-3,w+6,h+6,rad+3,C_WHITE,C_WHITE,.85f*a);}

static int button_style(float h){return h>=80 ? RY_T_BIG : h>=52 ? RY_T_ACTION : RY_T_BUTTON;}

void ry_button(float x,float y,float w,float h,uint32_t cp,const char *label,int style,bool down,bool focused,float a){
	if(focused){ry_ring(x,y,w,h,RY_RADIUS,a);}
	ry_shape(x,y,w,h,RY_RADIUS,style,down,a);
	if(cp && label && h>=64 && w<h*1.5f){
		ry_icon(x+w/2,y+h*.36f,cp,24,C_WHITE,a);
		ry_label_tint(RY_T_CAPTION,x+w/2,y+h*.79f,w-8,label,1,C_WHITE,a);
		return;
	}
	int ts=button_style(h),is=h>=80 ? 34 : h>=52 ? 26 : 22;
	float tw=label ? ry_label_width(ts,label) : 0,k=is/22.f;
	bool both=cp && label && w>=tw+is+30;
	if(cp && (both || !label)){ry_icon(both ? x+w/2-tw/2-8*k : x+w/2,y+h/2,cp,is,C_WHITE,a);}
	/* a label that fits keeps it, also in a narrow chip where the padding alone would cut it */
	if(label){ry_label_fit(ts,both ? x+w/2+12*k : x+w/2,y+h/2+ry_styles[ts].size*.35f,fminf(w-4,fmaxf(w-16,tw)),label,1,a);}
}

float ry_button_width(uint32_t cp,const char *label,float h,float min){
	float w=label ? ry_label_width(button_style(h),label)+(cp ? (h>=80 ? 80 : h>=52 ? 68 : 60) : 32) : h;
	return fmaxf(min,ceilf(w));
}

void ry_slide(float x,float y,float w,float h,uint32_t cp,const char *label,uint32_t color,float t,float lit,float label_a,float a){
	float d=h-12,kx=x+6+clampf(t,0,1)*(w-h),ky=y+6;
	ry_shape(x,y,w,h,h/2,B_GLASS,false,a);
	if(lit>0){ry_fill(x,y,w,h,h/2,C_WHITE,C_WHITE,lit*a);}
	if(t>0){ry_fill(x,y,kx+d+6-x,h,h/2,color,color,.42f*a);}
	if(label_a>0){ry_label_fit(RY_T_BIG,x+h+(w-h)/2,y+h/2+9,w-h-16,label,1,.9f*label_a);}
	ry_fill(kx,ky,d,d,d/2,color,color,a);
	ry_icon(kx+d/2,ky+d/2,cp,(int)(d/2),C_WHITE,a);
}

void ry_round(float x,float y,float d,uint32_t cp,int style,bool down,bool focused,float a){
	if(focused){ry_ring(x,y,d,d,d/2,a);}
	ry_shape(x,y,d,d,d/2,style,down,style==B_BUBBLE ? .82f*a : a);
	ry_icon(x+d/2,y+d/2,cp,style==B_BUBBLE ? 24 : 22,C_WHITE,a);
}

void ry_tile(float x,float y,float size,uint32_t cp,float a){
	ry_fill(x,y,size,size,size*.27f,C_TILE,C_TILE2,a);
	ry_icon(x+size/2,y+size/2,cp,(int)(size*.58f),C_WHITE,a);
}

void ry_toggle(float x,float y,float w,float h,uint32_t cp,int size,const char *name,int style,bool on,float a){
	ry_shape(x,y,w,h,RY_RADIUS,on ? B_ACCENT : B_TILE,false,a);
	ry_icon(x+w/2,y+h/2,cp,size,C_WHITE,a);
	if(name && style){ry_label_tint(style,x+w/2,y+h+ry_styles[style].size+8,w+24,name,1,C_WHITE,.75f*a);}
}

void ry_badge(float cx,float cy,float d,uint32_t cp,int style,float a){
	ry_shape(cx-d/2,cy-d/2,d,d,d/2,style,false,a);
	ry_icon(cx,cy,cp,(int)(d*.78f),C_WHITE,.9f*a);
}

void ry_title(float x,float y,const char *title){ry_label_fit(RY_T_TITLE,x,y,ry_width()-x-16,title,0,1);}

void ry_header(float x,float top,const char *title,float right,int act,bool front){
	ry_round(x+14,16+top,40,I_BACK,B_BUBBLE,false,false,1);
	ry_label_fit(RY_T_HEADER,x+68,46+top,(right>0 ? right : x+ry_width())-x-68-16,title,0,1);
	if(front){ry_hit(act,0,x,top,64,RY_HEADER);}
}

void ry_section(float x,float y,const char *label){ry_label_fit(RY_T_SUB,x,y,ry_width()-x-16,label,0,1);}

void ry_row_text(float x,float y,float w,float h,const char *title,const char *sub,float a){
	ry_label_fit(RY_T_ROW,x,sub ? y+31 : y+h/2+7,w,title,0,a);
	if(sub){ry_label_fit(RY_T_SUB,x,y+54,w,sub,0,a);}
}

void ry_row(float x,float y,float w,float h,uint32_t cp,const char *title,const char *sub,float a){
	if(cp){ry_tile(x+16,y+(h-RY_TILE)/2,RY_TILE,cp,a);}
	ry_row_text(x+(cp ? 76 : 20),y,w-(cp ? 92 : 36),h,title,sub,a);
}

void ry_separator(float x0,float y,float x1,float a){ry_fill(x0,y,x1-x0,1,0,C_WHITE,C_WHITE,.12f*a);}

void ry_handle(float cx,float y,float w,float a){ry_fill(cx-w/2,y,w,6,3,C_WHITE,C_WHITE,.5f*a);}

void ry_check(float cx,float cy,bool on,float a){
	if(on){ry_fill(cx-13,cy-13,26,26,13,C_ACCENT,C_ACCENT2,a);ry_icon(cx,cy,I_CHECK,18,C_WHITE,a);}
	else{ry_fill(cx-12,cy-12,24,24,12,C_WHITE,C_WHITE,.5f*a);ry_fill(cx-10,cy-10,20,20,10,C_TILE2,C_TILE2,a);}
}

void ry_switch(float x,float y,float k,float a){
	ry_fill(x,y,52,30,15,C_TILE,C_TILE2,a);
	if(k>0){ry_fill(x,y,52,30,15,C_ACCENT,C_ACCENT2,a*clampf(k,0,1));}
	ry_fill(x+3+22*k,y+3,24,24,12,C_WHITE,0xdddddd,a);
}

void ry_chevron(float cx,float cy,float a){ry_icon(cx,cy,I_CHEVRON,24,C_WHITE,.5f*a);}

void ry_slider(float x,float cy,float w,float f,float k,float a){
	ry_fill(x,cy-3,w,6,3,C_TRACK,C_TRACK,a);
	if(f<0){return;}
	float at=w*clampf(f,0,1),r=10+3*k;
	ry_fill(x,cy-3,at,6,3,C_ACCENT,C_ACCENT2,a);
	ry_fill(x+at-r,cy-r,2*r,2*r,r,C_WHITE,C_WHITE,a);
}

void ry_meter(float x,float y,float w,float f,float m,float a){
	ry_fill(x,y,w,4,2,C_TRACK,C_TRACK,a);
	ry_fill(x,y,w*clampf(f,0,1),4,2,C_ACCENT,C_ACCENT2,a);
	if(m>=0){ry_fill(x+w*clampf(m,0,1)-1,y-4,2,12,1,C_WHITE,C_WHITE,.7f*a);}
}

void ry_empty(float cx,float cy,uint32_t cp,const char *label){
	ry_icon(cx,cy,cp,48,C_WHITE,.25f);
	ry_label_fit(RY_T_LEAD,cx,cy+48,ry_width()-32,label,1,1);
}

void ry_indicator(const struct scroll *s,float top,float bottom,float right,bool moving){
	if(s->max<=0){return;}
	float track=bottom-top-8,view=bottom-top,thumb=fmaxf(24,track*view/(view+s->max));
	float y=top+4+(track-thumb)*clampf(s->x/s->max,0,1);
	ry_fill(right-6,y,3,thumb,1.5f,C_WHITE,C_WHITE,moving ? .6f : .3f);
}

void ry_tabs(float x,float y,float w,const char *const *names,const uint32_t *icons,int n,float pos,int hot,int act,bool front){
	float tw=w/n,widest=0;
	for(int i=0;i<n;i++){widest=fmaxf(widest,ry_label_width(RY_T_TAB,names[i]));}
	bool room=icons && tw>widest+46;
	ry_fill(x,y,w,40,RY_RADIUS,C_TILE,C_TILE2,1);
	ry_fill(x+clampf(pos,0,n-1)*tw,y,tw,40,RY_RADIUS,C_ACCENT,C_ACCENT2,1);
	for(int i=0;i<n;i++){
		float tx=x+i*tw,lw=ry_label_width(RY_T_TAB,names[i]);
		if(hot==i){ry_fill(tx+2,y+2,tw-4,36,9,C_DOWN,C_DOWN2,1);}
		if(room){ry_icon(tx+tw/2-lw/2-8,y+20,icons[i],19,C_WHITE,1);}
		ry_label_fit(RY_T_TAB,room ? tx+tw/2+11 : tx+tw/2,y+26,tw-12,names[i],1,1);
		if(front){ry_hit(act,i,tx,y-4,tw,48);}
	}
}

void ry_dots(float cx,float cy,int n,float pos,float size,float a){
	float total=0;
	for(int p=0;p<n;p++){total+=size+2*size*clampf(1-fabsf(p-pos),0,1)+size;}
	float x=cx-(total-size)/2;
	for(int p=0;p<n;p++){
		float near=clampf(1-fabsf(p-pos),0,1),w=size+2*size*near;
		ry_fill(x,cy-size/2,w,size,size/2,C_WHITE,C_WHITE,(.4f+.5f*near)*a);
		x+=w+size;
	}
}

void ry_list_begin(struct ry_list *l,float x,float y,float w,bool front,bool line){*l=(struct ry_list){x,y,w,0,0,front,line};}

static float tail_room(const struct ry_item *it){
	return it->tail==RY_TAIL_SWITCH ? 86 : it->tail==RY_TAIL_VALUE && it->value ? 36+ry_label_width(RY_T_SUB,it->value) : it->tail ? 70 : 16;
}
static float text_x(const struct ry_item *it){return it->icon || it->bitmap || it->swatch || it->lead ? 76 : 20;}

float ry_list_row_height(const struct ry_item *it,float w){
	if(!it->wrap || !it->sub){return RY_ROW;}
	return RY_ROW+fmaxf(0,ry_paragraph_height(RY_T_SUB,w-tail_room(it)-text_x(it),it->sub)-ry_paragraph_height(RY_T_SUB,1e6f,"x"));
}

float ry_list_row(struct ry_list *l,const struct ry_item *it){
	float x=l->x,y=l->y,w=l->w,h=it->h>0 ? it->h : ry_list_row_height(it,l->w),a=it->a>0 ? it->a : 1;
	/* a wrapped row keeps its icon, title and tail where a plain row has them, the lines run on below */
	float c=it->wrap && it->sub ? RY_ROW : h;
	if(l->front && it->tap){ry_hit(it->act,it->arg,x,y,w,h);}
	if(y+h>0 && y<ry_height()){
		float tx=x+text_x(it),right=tail_room(it),ty;
		if(l->n || l->line){ry_separator(tx,y-1,x+w-16,1);}
		float sel=it->focused ? 1 : it->press;
		if(l->front && sel>0){ry_select(x+6,y+2,w-12,h-4,sel);}
		if(it->bitmap){ry_picture(x+16,y+(c-RY_TILE)/2,it->bitmap_px,it->bitmap_px,it->bitmap,-1,a);}
		else if(it->swatch){ry_fill(x+16,y+(c-RY_TILE)/2,RY_TILE,RY_TILE,14,it->swatch,it->swatch2,a);}
		else if(it->icon){ry_tile(x+16,y+(c-RY_TILE)/2,RY_TILE,it->icon,a);}
		const struct ry_style *t=&ry_styles[it->title_style];
		float lift=(t->size-19)*.6f;
		ty=it->sub ? y+c/2-4+lift : y+c/2+t->size*.37f;
		ry_label_fit(it->title_style,tx,ty,x+w-right-tx,it->title,0,a);
		if(it->sub && it->wrap){
			const struct ry_style *s=&ry_styles[RY_T_SUB];
			ry_wrap(tx,ty+23-lift*.6f,x+w-right-tx,it->sub,s->size,s->size+6,it->sub_tint ? it->sub_tint : C_WHITE,(it->sub_tint ? 1 : s->a)*a,true);
		}
		else if(it->sub){ry_label_tint(RY_T_SUB,tx,ty+23-lift*.6f,x+w-right-tx,it->sub,0,it->sub_tint,a);}
		if(it->tail==RY_TAIL_CHECK){ry_check(x+w-34,y+c/2,it->on,a);}
		else if(it->tail==RY_TAIL_SWITCH){ry_switch(x+w-68,y+(c-30)/2,it->k,a);}
		else if(it->tail==RY_TAIL_CHEVRON){ry_chevron(x+w-30,y+c/2,a);}
		else if(it->tail==RY_TAIL_VALUE && it->value){ry_label(RY_T_SUB,x+w-20,ty,it->value,2,a);}
	}
	l->y+=h;l->n++;l->total++;
	return y;
}

void ry_list_section(struct ry_list *l,const char *label){
	if(l->total){l->y+=20;}
	ry_section(l->x+20,l->y+6,label);
	l->y+=18;l->n=0;l->line=false;l->total++;
}

void ry_list_note(struct ry_list *l,const char *text,float a){l->y+=9+ry_paragraph(RY_T_SUB,l->x+20,l->y+22,l->w-40,text,a);l->total++;}
void ry_list_gap(struct ry_list *l,float h){l->y+=h;}

void ry_level(float x,float y,float w,uint32_t cp,const char *title,const char *value,float f,float k,float a){
	float tx=x+76,tw=w-100,vw=value ? ry_label_width(RY_T_SUB,value) : 0;
	ry_tile(x+16,y+12,RY_TILE,cp,a);
	ry_label_fit(RY_T_ROW,tx,y+31,tw-vw-12,title,0,a);
	if(value){ry_label(RY_T_SUB,x+w-24,y+31,value,2,a);}
	ry_slider(tx,y+56,tw,f,k,a);
}

static float hero_lines(const char *line1,const char *line2){return 26+(line1 ? 24 : 0)+(line2 ? 22 : 0);}
static bool hero_stacked(float w,float size){return w-size-52<180;}
float ry_hero_height(float w,float size,const char *line1,const char *line2){return hero_stacked(w,size) ? size+12+hero_lines(line1,line2) : size;}

float ry_hero(float x,float y,float w,float size,const unsigned char *bitmap,int px,uint32_t cp,const char *title,const char *line1,const char *line2){
	bool stack=hero_stacked(w,size);
	float px0=stack ? x+(w-size)/2 : x+16;
	if(bitmap){ry_picture(px0,y,px,px,bitmap,-1,1);}
	else{ry_tile(px0,y,size,cp,1);}
	float h=hero_lines(line1,line2),tx=stack ? x+w/2 : x+size+36,tw=stack ? w-32 : x+w-16-tx,ty=stack ? y+size+12+21 : y+size/2-h/2+21;
	int al=stack ? 1 : 0;
	ry_label_fit(RY_T_NAME,tx,ty,tw,title,al,1);
	if(line1){ty+=24;ry_label_fit(line2 ? RY_T_BUTTON : RY_T_SUB,tx,ty,tw,line1,al,1);}
	if(line2){ty+=22;ry_label_fit(RY_T_SUB,tx,ty,tw,line2,al,1);}
	return y+ry_hero_height(w,size,line1,line2);
}

void ry_thumb(float x,float y,float w,float h,const unsigned char *rgb,int pw,int ph,float fade,bool failed,float pick,float press,bool focused){
	if(focused){ry_fill(x-7,y-7,w+14,h+14,19,C_WHITE,C_WHITE,.85f);ry_fill(x-5,y-5,w+10,h+10,17,0x1c1c1c,0x1c1c1c,1);}
	if(pick>0){float r=4*pick;ry_fill(x-r,y-r,w+2*r,h+2*r,12+r,C_ACCENT,C_ACCENT2,clampf(pick,0,1));}
	if(!rgb || fade<1){ry_fill(x,y,w,h,12,C_TILE,C_TILE2,1);ry_icon(x+w/2,y+h/2,0xe3f4,32,C_WHITE,failed ? .5f : .2f);}
	if(rgb){ry_picture(x,y,pw,ph,rgb,12,clampf(fade,0,1));}
	if(press>0){ry_fill(x,y,w,h,12,0,0,.35f*press);}
	if(pick>0){
		float r=13*clampf(pick,0,1.2f);
		ry_fill(x+w-17-r,y+h-17-r,2*r,2*r,r,C_ACCENT,C_ACCENT2,1);
		ry_icon(x+w-17,y+h-17,I_CHECK,(int)(18*clampf(pick,0,1.2f))+1,C_WHITE,clampf(pick,0,1));
	}
}

/* a square of a full grid */
void ry_square(float x,float y,float w,float h,const unsigned char *rgb,int pw,int ph,float fade,bool failed,uint32_t cp,const char *label,float press,bool focused){
	if(!rgb || fade<1){ry_fill(x,y,w,h,0,C_TILE,C_TILE2,1);ry_icon(x+w/2,y+h/2,0xe3f4,32,C_WHITE,failed ? .5f : .2f);}
	if(rgb){ry_picture(x,y,pw,ph,rgb,0,clampf(fade,0,1));}
	if(label || cp){
		float in=x+8;
		ry_veil(x,y+h-32,w,32,0,0,.7f);
		if(cp){ry_icon(x+15,y+h-13,cp,18,C_WHITE,1);in=x+27;}
		if(label){ry_label(RY_T_CAPTION,in,y+h-8,label,0,1);}
	}
	if(press>0){ry_fill(x,y,w,h,0,0,0,.35f*press);}
	if(focused){
		for(int i=0;i<2;i++){
			float in=i ? 0 : 4,t=i ? 4 : 2;uint32_t c=i ? C_WHITE : 0x1c1c1c;
			ry_fill(x+in,y+in,w-2*in,t,0,c,c,1);ry_fill(x+in,y+h-in-t,w-2*in,t,0,c,c,1);
			ry_fill(x+in,y+in+t,t,h-2*(in+t),0,c,c,1);ry_fill(x+w-in-t,y+in+t,t,h-2*(in+t),0,c,c,1);
		}
	}
}

void ry_panel(float x,float y,float w,float h,uint32_t cp,const char *title,const char *value,uint32_t tint){
	uint32_t ink=C_WHITE;
	if(tint){
		ry_fill(x,y,w,h,14,tint,tint,1);
		if(((tint>>16&255)*299+(tint>>8&255)*587+(tint&255)*114)/1000>140){ink=0x111111;}
	}
	else{ry_fill(x,y,w,h,14,C_TILE,C_TILE2,.6f);}
	ry_icon(x+22,y+22,cp,20,ink,.8f);
	ry_label_tint(RY_T_TAB,x+40,y+28,w-54,title,0,ink,.8f);
	if(value){ry_text(F_LIGHT,x+14,y+60,value,26,ink,1,0);}
}

void ry_cells(float x,float y,float w,float h,const char *left,const char *mid,const char *right,uint32_t tint,float a){
	float base=y+h/2+6;
	ry_label_fit(RY_T_BODY,x+20,base,w/3-24,left,0,a);
	ry_label_tint(RY_T_TAB,x+w/2,base,w/3,mid,1,tint,a);
	ry_label_fit(RY_T_BODY,x+w-20,base,w/3-24,right,2,a);
	ry_separator(x+14,y+h-1,x+w-14,a);
}

void ry_field(float x,float y,float w,float h,bool focused,bool error,float a){
	ry_fill(x,y,w,h,10,C_BUBBLE,C_BUBBLE,a);
	if(error){ry_fill(x+10,y+h-2,w-20,2,1,C_ERROR,C_ERROR,a);}
	else if(focused){ry_fill(x+10,y+h-2,w-20,2,1,C_ACCENT,C_ACCENT2,a);}
}

void ry_caret(float x,float y,float h,float a){ry_fill(x,y,2,h,1,C_ACCENT,C_ACCENT2,a);}
void ry_edge(float x,float y0,float y1,float a){ry_fill(x,y0,2,y1-y0,1,C_ACCENT,C_ACCENT2,a);}

float ry_mask(float x,float cy,int n,float w,bool caret,float a){
	float dot=12,gap=10;int max=(int)((w-24)/(dot+gap));
	if(n>max){n=max;}
	for(int i=0;i<n;i++){ry_fill(x+i*(dot+gap),cy-dot/2,dot,dot,dot/2,C_WHITE,C_WHITE,a);}
	float end=x+n*(dot+gap)-(n ? 4 : 0);
	if(caret){ry_caret(end,cy-12,24,a);}
	return end;
}

void ry_bubble_size(const char *text,float maxw,float *w,float *h){
	*w=clampf(ry_text(F_TEXT,0,0,text,17,C_WHITE,0,0)+24,120,maxw);
	*h=fmaxf(ry_wrap(0,0,*w-24,text,17,22,C_WHITE,0,false),22)+35;
}

void ry_bubble(float x,float y,float w,float h,const char *text,const char *status,uint32_t cp,bool outgoing,float a){
	ry_shape(x,y,w,h,RY_RADIUS,outgoing ? B_SENT : B_TILE,false,a);
	ry_wrap(x+12,y+24,w-24,text,17,22,C_WHITE,a,true);
	ry_label_fit(RY_T_SMALL,x+w-(cp ? 31 : 12),y+h-9,w-(cp ? 43 : 24),status,2,a);
	if(cp){ry_icon(x+w-16,y+h-13,cp,15,C_WHITE,.65f*a);}
}

void ry_dial(float cx,float cy,float r,int n,float f,float a){
	for(int i=0;i<n;i++){
		float th=i*2*(float)M_PI/n,x=cx+sinf(th)*r,y=cy-cosf(th)*r,lit=clampf(f*n-i,0,1);
		ry_fill(x-2.5f,y-2.5f,5,5,2.5f,C_TILE,C_TILE2,a);
		if(lit>0){ry_fill(x-2.5f,y-2.5f,5,5,2.5f,C_ACCENT,C_ACCENT2,a*lit);}
	}
}

void ry_spinner(float cx,float cy,float r,float phase,float a){
	float d=r>16 ? 6 : 4;
	for(int i=0;i<8;i++){float t=phase+i*.785f;ry_fill(cx+cosf(t)*r-d/2,cy+sinf(t)*r-d/2,d,d,d/2,C_WHITE,C_WHITE,(.15f+.1f*i)*a);}
}

void ry_shutter(float cx,float cy,float r,bool video,bool armed,float press,bool busy,float phase,uint32_t cp,float a){
	float in=r-5-press*2,dim=busy && !armed ? .45f : 1;
	ry_fill(cx-r,cy-r,2*r,2*r,r,C_WHITE,0xd8d8d8,a);
	if(video){ry_fill(cx-in,cy-in,2*in,2*in,in,0xe53935,0xc62828,dim*a);}
	else{ry_fill(cx-in,cy-in,2*in,2*in,in,C_ACCENT,C_ACCENT2,dim*a);}
	if(busy && !video){ry_spinner(cx,cy,14,phase,a);}
	else{ry_icon(cx,cy,cp,26,C_WHITE,a);}
}

void ry_key(float x,float y,float w,float h,const char *label,const char *alt,uint32_t cp,int style,bool down,bool focused,float a){
	if(focused){ry_ring(x,y,w,h,RY_RADIUS,a);}
	ry_shape(x,y,w,h,RY_RADIUS,style,down,a);
	bool small=h<44;
	if(cp){ry_icon(x+w/2,y+h/2,cp,small ? 22 : 26,C_WHITE,a);}
	else if(label){ry_label_fit(small ? RY_T_BUTTON : RY_T_KEY,x+w/2,y+h/2+(small ? 6 : 9),w-6,label,1,a);}
	if(alt){ry_label(RY_T_CAPTION,x+w/2+20,y+h/2+9,alt,1,.85f*a);}
}

void ry_pad_place(struct ry_pad *p,float l,float t,float r,float b){
	p->gap=10;p->kw=fminf(RY_KEY_W,((r-l)-2*p->gap)/3);p->kh=fminf(RY_KEY_H,((b-t)-3*p->gap)/4);
	p->x=l+((r-l)-(3*p->kw+2*p->gap))/2;p->y=t+((b-t)-(4*p->kh+3*p->gap))/2;
}

void ry_pad_box(const struct ry_pad *p,int k,float *x,float *y,float *w,float *h){
	*w=p->kw;*h=p->kh;*x=p->x+(k%3)*(p->kw+p->gap);*y=p->y+(k/3)*(p->kh+p->gap);
}

int ry_pad_at(const struct ry_pad *p,double x,double y){
	for(int k=0;k<12;k++){float kx,ky,kw,kh;ry_pad_box(p,k,&kx,&ky,&kw,&kh);if(x>=kx-4 && x<kx+kw+4 && y>=ky-4 && y<ky+kh+4){return k;}}
	return -1;
}

void ry_pad_key(const struct ry_pad *p,int k,const char *label,const char *alt,uint32_t cp,int style,bool down,bool focused,float a){
	float x,y,w,h;ry_pad_box(p,k,&x,&y,&w,&h);ry_key(x,y,w,h,label,alt,cp,style,down,focused,a);
}

float ry_pad_width(const struct ry_pad *p){return 3*p->kw+2*p->gap;}

static float wrap(float x,float y,float w,const char *s,int size,float line,uint32_t c,float a,bool draw,int align){
	char piece[256];
	while(*s){
		size_t fit=0;float width=0;
		while(s[fit] && s[fit]!='\n'){
			size_t end=fit;
			while(s[end]==' '){end++;}
			while(s[end] && s[end]!=' ' && s[end]!='\n' && end-fit<sizeof(piece)-5){end++;}
			memcpy(piece,s+fit,end-fit);piece[end-fit]=0;
			float pw=ry_text(F_TEXT,0,0,piece,size,c,0,0);
			if(width+pw>w){
				if(fit){break;}
				/* one word wider than the line: as many characters as fit */
				for(size_t i=0;s[i] && s[i]!=' ' && s[i]!='\n';){
					size_t next=glyph_end(s,i);
					memcpy(piece,s+i,next-i);piece[next-i]=0;
					float gw=ry_text(F_TEXT,0,0,piece,size,c,0,0);
					if(i && width+gw>w){break;}
					width+=gw;i=fit=next;
				}
				break;
			}
			width+=pw;fit=end;
		}
		if(draw && fit){
			char out[1024];size_t n=fit<sizeof(out) ? fit : sizeof(out)-1;
			memcpy(out,s,n);out[n]=0;ry_text(F_TEXT,align==1 ? x+w/2 : x,y,out,size,c,a,align);
		}
		s+=fit;
		while(*s==' '){s++;}
		if(*s=='\n'){s++;}
		y+=line;
	}
	return y;
}

float ry_wrap(float x,float y,float w,const char *s,int size,float line,uint32_t c,float a,bool draw){return wrap(x,y,w,s,size,line,c,a,draw,0);}
float ry_paragraph_centred(int style,float x,float y,float w,const char *s,float a){
	const struct ry_style *t=&ry_styles[style];
	return wrap(x,y,w,s,t->size,t->size+6,C_WHITE,t->a*a,a>0,1)-y;
}
float ry_paragraph_tint(int style,float x,float y,float w,const char *s,uint32_t c,int align,float a){
	const struct ry_style *t=&ry_styles[style];
	return wrap(x,y,w,s,t->size,t->size+6,c ? c : C_WHITE,t->a*a,a>0,align)-y;
}
float ry_paragraph(int style,float x,float y,float w,const char *s,float a){
	const struct ry_style *t=&ry_styles[style];
	return ry_wrap(x,y,w,s,t->size,t->size+6,C_WHITE,t->a*a,a>0)-y;
}
float ry_paragraph_height(int style,float w,const char *s){return ry_paragraph(style,0,0,w,s,0);}

static uint32_t ticked;
static float wheel_goal(const struct ry_wheel *w){return w->flinging ? roundf(w->s.x) : w->s.to;}
static int wheel_mod(const struct ry_wheel *w,float p){int v=(int)lroundf(p)%w->n;return v<0 ? v+w->n : v;}
int ry_wheel_value(const struct ry_wheel *w){return wheel_mod(w,wheel_goal(w));}
void ry_wheel_jump(struct ry_wheel *w,int v){w->s=(struct spring){(float)v,0,(float)v};w->flinging=false;w->fling=0;w->shown=v;}

void ry_wheel_to(struct ry_wheel *w,int v){
	int d=v-ry_wheel_value(w);
	if(d>w->n/2){d-=w->n;}else if(d<-w->n/2){d+=w->n;}
	w->flinging=false;w->s.to=roundf(wheel_goal(w))+d;
}

void ry_wheel_nudge(struct ry_wheel *w,int d){w->flinging=false;w->s.to=roundf(wheel_goal(w))+d;}

bool ry_wheel_step(struct ry_wheel *w,float dt,bool held){
	bool moving=held;
	if(!held && w->flinging){
		w->s.x+=w->fling*dt;w->fling*=expf(-dt*2.6f);
		if(fabsf(w->fling)<3){w->flinging=false;w->s.v=w->fling;w->s.to=roundf(w->s.x+w->fling*.1f);}
		moving=true;
	}
	if(!held && !w->flinging){moving|=spring_step(&w->s,dt,320);}
	int v=wheel_mod(w,w->s.x);
	if(v!=w->shown){w->shown=v;if(ry_ms()-ticked>45){ticked=ry_ms();haptics_play(HAPTIC_TICK);}}
	return moving;
}

void ry_wheel_band(float cx,float cy,float w,float rh,float a){ry_shape(cx-w/2,cy-rh/2,w,rh,10,B_TILE,false,a);}

/* the rows squeeze and fade towards the cylinder's edges */
void ry_wheel_draw(struct ry_wheel *w,float cx,float cy,float ww,int rows,float rh,int size,const char *unit,bool focused,float a){
	float step=1.4f/(rows+1),r=rh/sinf(step),b[4],half_w=fmaxf(60,ww/2);int half=rows/2+2;
	if(focused){ry_fill(cx-ww/2-3,cy-rh/2-3,ww+6,rh+6,13,C_WHITE,C_WHITE,.5f*a);}
	ry_clip_save(b);ry_clip_in(cx-half_w,cy-rh*rows/2.f,cx+half_w,cy+rh*rows/2.f);
	for(int k=-half;k<=half;k++){
		float idx=floorf(w->s.x)+k,off=idx-w->s.x,th=off*step;
		if(fabsf(th)>=1.45f){continue;}
		float y=cy+sinf(th)*r,c=cosf(th)*clampf((rh*rows/2.f-fabsf(y-cy))/(rh*.7f),0,1);
		char v[4];snprintf(v,sizeof(v),"%02d",wheel_mod(w,idx));
		ry_text(F_LIGHT,cx-(unit ? 8 : 0),y+size*.36f,v,size,C_WHITE,a*(fabsf(off)<.5f ? 1 : .55f)*c*c,1);
	}
	ry_clip_restore(b);
	if(unit){ry_label(RY_T_CAPTION,cx+20,cy+6,unit,0,a);}
}

static float ease(float t){t=clampf(t,0,1);return 1-(1-t)*(1-t)*(1-t);}

void ry_roll_draw(struct ry_roll *r,float cx,float base,const char *s,int size,float a){
	uint32_t now=ry_ms();size_t n=strlen(s);
	float cell=ry_text(F_LIGHT,0,0,"0",size,C_WHITE,0,0),colon=ry_text(F_LIGHT,0,0,":",size,C_WHITE,0,0),total=0,b[4];
	for(size_t i=0;i<n;i++){total+=s[i]==':' ? colon : cell;}
	float x=cx-total/2;
	ry_clip_save(b);
	for(size_t i=0;i<n && i<sizeof(r->now)-1;i++){
		if(r->now[i]!=s[i]){r->old[i]=r->now[i];r->now[i]=s[i];r->at[i]=now;}
		float w=s[i]==':' ? colon : cell,t=r->old[i] ? ease((now-r->at[i])/260.f) : 1;
		char c[2]={s[i],0},o[2]={r->old[i],0};
		ry_clip_restore(b);ry_clip_in(x,base-size*.95f,x+w,base+size*.2f);
		if(t<1){ry_text(F_LIGHT,x+w/2,base+size*.8f*t,o,size,C_WHITE,a*(1-t),1);}
		ry_text(F_LIGHT,x+w/2,base-size*.8f*(1-t),c,size,C_WHITE,a*t,1);
		if(t>=1){r->old[i]=0;}
		x+=w;
	}
	r->now[n<sizeof(r->now) ? n : sizeof(r->now)-1]=0;
	ry_clip_restore(b);
}

bool ry_rolling(const struct ry_roll *r){for(int i=0;r->now[i];i++){if(r->old[i]){return true;}}return false;}
