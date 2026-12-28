// SPDX-License-Identifier: GPL-2.0-only
/* the system apps window
 * xdg toplevel drawn with GLES on the VC (libvcgl wayland-egl), only quads cross the bus:
 * the shell's rounded box shader, a glyph atlas, a texture per picture. a frame loop that
 * runs while the app animates. the app works in logical pixels, app_scale bigger on screen */
#define _GNU_SOURCE
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <linux/input.h>
#include <sys/mman.h>
#include <xkbcommon/xkbcommon.h>
#include <wayland-client.h>
#include <wayland-egl.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include "xdg-shell-client.h"
#include "idle-inhibit-client.h"
#include "text-input-client.h"
#include "app.h"

#define ASSETS "/usr/share/yamashell/"
#define ATLAS 512
#define GLYPHS 1024
#define SLOTS 2048 /* glyph hash, power of two */
#define QUADS 4096 /* per frame, the vertex buffer holds that many */
#define TEXTURES 64
#define TEXTURE_BYTES (1536*1024)

float app_scale=1.25f;
int app_w=512,app_h=360;
/* 20 bytes: positions and box coords in quarter pixels, prm = half size, radius, mode*4 */
struct vtx{int16_t x,y,u,v;uint8_t r,g,b,a;int16_t hw,hh,rad,mode;};
struct glyph{int face,size,x,y,w,h,left,top;uint32_t cp;float adv;};
struct tex{const unsigned char *px;GLuint id;int w,h;size_t bytes;uint32_t used,serial;};
static struct{
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct xdg_wm_base *wm;
	struct zwp_idle_inhibit_manager_v1 *idle;struct zwp_idle_inhibitor_v1 *awake;
	struct wl_seat *seat;
	struct zwp_text_input_manager_v3 *words;struct zwp_text_input_v3 *input;
	struct xkb_context *xkb;
	struct xkb_keymap *keymap;
	struct xkb_state *keys;
	struct wl_surface *surface;
	struct wl_egl_window *win;
	EGLDisplay egl;EGLSurface es;EGLContext ctx;
	GLuint program,flat,atlas,bound,vbo,ebo;GLint ts;
	struct fonts fonts;bool refont;
	struct glyph glyphs[GLYPHS];int nglyphs,slot[SLOTS],ax,ay,arow,dirty0,dirty1;
	struct tex tex[TEXTURES];int ntex;size_t tex_bytes;uint32_t frames;
	struct vtx v[QUADS*4];int nq,first;
	int pw,ph,bounds,touch;uint32_t last;
	bool configured,quit,redraw,moving,resized,focused,caret,activated;
	bool suspended; /* out of sight */
	uint32_t edited,wake,stepped;
	uint32_t held,again;char held_text[64];int rate,delay; /* key repeat */
	bool numeric,touchscreen;
	const char *field;char typed[400];unsigned cursor,back;bool inside;uint32_t commits;char insert[256]; /* what the shell knows of the text */
	int watch;void (*ready)(void);
}a={.pw=640,.ph=450,.touch=-1,.watch=-1};
/* the glyph atlas' coverage, uploaded from here */
static unsigned char coverage[ATLAS*ATLAS];
/* clip in physical pixels */
static float cx0,cy0,cx1,cy1;
static volatile sig_atomic_t stopping;
extern void vcgl_cancel(void) __attribute__((weak));
static void stop(int signal){(void)signal;stopping=1;if(vcgl_cancel){vcgl_cancel();}}

uint32_t app_ms(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint32_t)(t.tv_sec*1000+t.tv_nsec/1000000);}
void app_redraw(void){a.redraw=true;}
void app_numeric(bool on){a.numeric=on;}
void app_wake(uint32_t ms){a.wake=app_ms()+(ms ? ms : 1);}
void app_watch(int fd,void (*ready)(void)){a.watch=fd;a.ready=ready;}
bool app_caret(void){a.caret=true;return a.focused && (app_ms()-a.edited)%1000<500 && !modal_shown();}
bool app_modal_caret(void){a.caret=true;return a.focused && (app_ms()-a.edited)%1000<500;}
void app_quit(void){a.quit=true;}
bool app_focused(void){return a.focused;}
bool app_activated(void){return a.activated;}
bool app_touchscreen(void){return a.touchscreen;}

/* drawing */
/* alacritty's way, proven on the VC: the quads since the last draw go once into the vbo
 * behind the earlier ones of this frame, a static ebo */
/* new glyphs go up in one band of rows, not one upload each: every upload is a VC bulk transfer */
static void upload(void){
	int rows=a.dirty1-a.dirty0;
	if(rows<=0){return;}
	glBindTexture(GL_TEXTURE_2D,a.atlas);
	glTexSubImage2D(GL_TEXTURE_2D,0,0,a.dirty0,ATLAS,rows,GL_ALPHA,GL_UNSIGNED_BYTE,coverage+(size_t)a.dirty0*ATLAS);
	if(a.bound!=a.atlas){glBindTexture(GL_TEXTURE_2D,a.bound);}
	a.dirty0=ATLAS;a.dirty1=0;
}

#define SHEET_W 512
#define SHEET_H 256
#define EMOJIS 512
static struct{
	GLuint id;unsigned char *px;int ax,ay,row,dirty0,dirty1,n;
	struct cell{uint32_t cp;int px;short x,y,w,h,left,top;}e[EMOJIS];
}sheet;

static void sheet_upload(void){
	if(sheet.dirty1<=sheet.dirty0){return;}
	glBindTexture(GL_TEXTURE_2D,sheet.id);
	glTexSubImage2D(GL_TEXTURE_2D,0,0,sheet.dirty0,SHEET_W,sheet.dirty1-sheet.dirty0,GL_RGBA,GL_UNSIGNED_BYTE,sheet.px+(size_t)sheet.dirty0*SHEET_W*4);
	if(a.bound!=sheet.id){glBindTexture(GL_TEXTURE_2D,a.bound);}
	sheet.dirty0=SHEET_H;sheet.dirty1=0;
}

static void flush(void){
	int n=a.nq-a.first;
	if(n<=0){return;}
	if(a.dirty1>a.dirty0){upload();}
	sheet_upload();
	size_t off=(size_t)a.first*4*sizeof(struct vtx);
	glBufferSubData(GL_ARRAY_BUFFER,(GLintptr)off,(GLsizeiptr)(n*4*sizeof(struct vtx)),a.v+a.first*4);
	glVertexAttribPointer(0,2,GL_SHORT,GL_FALSE,sizeof(struct vtx),(const void *)(off+offsetof(struct vtx,x)));
	glVertexAttribPointer(1,2,GL_SHORT,GL_FALSE,sizeof(struct vtx),(const void *)(off+offsetof(struct vtx,u)));
	glVertexAttribPointer(2,4,GL_UNSIGNED_BYTE,GL_TRUE,sizeof(struct vtx),(const void *)(off+offsetof(struct vtx,r)));
	glVertexAttribPointer(3,4,GL_SHORT,GL_FALSE,sizeof(struct vtx),(const void *)(off+offsetof(struct vtx,hw)));
	glDrawElements(GL_TRIANGLES,n*6,GL_UNSIGNED_SHORT,NULL);
	a.first=a.nq;
}

static void bind(GLuint id,int w,int h){
	if(a.bound==id){return;}
	flush();
	glBindTexture(GL_TEXTURE_2D,id);glUniform2f(a.ts,.25f/w,.25f/h);
	a.bound=id;
}

static float offset_x,offset_y;
static float view_x0,view_y0,view_x1=100000,view_y1=100000;
void app_offset(float x,float y){offset_x=x*app_scale;offset_y=y*app_scale;}
void app_view(float x0,float y0,float x1,float y1){view_x0=x0*app_scale;view_y0=y0*app_scale;view_x1=x1*app_scale;view_y1=y1*app_scale;}

void clip(float x0,float y0,float x1,float y1){
	flush();
	cx0=fmaxf(floorf(x0*app_scale+offset_x),fmaxf(0,view_x0));cy0=fmaxf(floorf(y0*app_scale+offset_y),fmaxf(0,view_y0));
	cx1=fminf(ceilf(x1*app_scale+offset_x),fminf(a.pw,view_x1));cy1=fminf(ceilf(y1*app_scale+offset_y),fminf(a.ph,view_y1));
	/* gl y is up */
	glScissor((int)cx0,(int)(a.ph-cy1),(int)fmaxf(cx1-cx0,0),(int)fmaxf(cy1-cy0,0));
}

static int16_t q4(float v){return (int16_t)lroundf(v*4);}

/* physical x, y, w, h; u0..v1 the box (mode 0) or texels (modes 1, 2); colours premultiplied */
static void quad(float x,float y,float w,float h,float u0,float v0,float u1,float v1,const uint8_t top[4],const uint8_t bottom[4],float rad,int mode){
	x+=offset_x;y+=offset_y;
	if(w<=0 || h<=0 || x>=cx1 || y>=cy1 || x+w<=cx0 || y+h<=cy0){return;}
	/* shortcut: a frame past QUADS is cut off, more room if an app ever draws that much */
	if(a.nq==QUADS){return;}
	struct vtx *v=a.v+a.nq++*4;int16_t hw=q4(w/2),hh=q4(h/2),r=q4(rad),m=(int16_t)(mode*4);
	v[0]=(struct vtx){q4(x),q4(y),q4(u0),q4(v0),top[0],top[1],top[2],top[3],hw,hh,r,m};
	v[1]=(struct vtx){q4(x+w),q4(y),q4(u1),q4(v0),top[0],top[1],top[2],top[3],hw,hh,r,m};
	v[2]=(struct vtx){q4(x),q4(y+h),q4(u0),q4(v1),bottom[0],bottom[1],bottom[2],bottom[3],hw,hh,r,m};
	v[3]=(struct vtx){q4(x+w),q4(y+h),q4(u1),q4(v1),bottom[0],bottom[1],bottom[2],bottom[3],hw,hh,r,m};
}

static void col(uint32_t c,float al,uint8_t out[4]){
	al=clampf(al,0,1);
	out[0]=(uint8_t)lroundf((c>>16&255)*al);out[1]=(uint8_t)lroundf((c>>8&255)*al);out[2]=(uint8_t)lroundf((c&255)*al);out[3]=(uint8_t)lroundf(255*al);
}

void fill(float x,float y,float w,float h,float rad,uint32_t top,uint32_t bottom,float al){
	if(w<=0 || h<=0 || al<=0){return;}
	uint8_t t[4],b[4];col(top,al,t);col(bottom,al,b);
	x*=app_scale;y*=app_scale;w*=app_scale;h*=app_scale;rad=fminf(rad*app_scale,fminf(w,h)/2);
	/* big square boxes (backgrounds, dimming) skip the box shader, the VC's fill rate is the limit */
	bool flat=rad<=0 && w*h>=16000;
	if(flat){flush();glUseProgram(a.flat);}
	quad(x,y,w,h,-w/2,-h/2,w/2,h/2,t,b,rad,0);
	if(flat){flush();glUseProgram(a.program);}
}

void shade(float x,float y,float w,float h,float top,float bottom){
	if(w<=0 || h<=0){return;}
	uint8_t t[4],b[4];col(0,top,t);col(0,bottom,b);
	x*=app_scale;y*=app_scale;w*=app_scale;h*=app_scale;
	flush();glUseProgram(a.flat);
	quad(x,y,w,h,-w/2,-h/2,w/2,h/2,t,b,0,0);
	flush();glUseProgram(a.program);
}

void background(void){
	/* the shade's gradient is linear in y, the clip's ends are enough */
	float y0=cy0/app_scale,y1=cy1/app_scale;
	uint32_t c0=(uint32_t)(0x26-0x1c*clampf((y0+app_h*.25f)/(app_h*1.25f),0,1))*0x010101;
	uint32_t c1=(uint32_t)(0x26-0x1c*clampf((y1+app_h*.25f)/(app_h*1.25f),0,1))*0x010101;
	fill(cx0/app_scale,y0,(cx1-cx0)/app_scale,y1-y0,0,c0,c1,1);
}

static void evict(size_t bytes){
	while(a.ntex && (a.ntex==TEXTURES || a.tex_bytes+bytes>TEXTURE_BYTES)){
		int old=0;
		for(int i=1;i<a.ntex;i++){if((int32_t)(a.tex[i].used-a.tex[old].used)<0){old=i;}}
		if(a.tex[old].used==a.frames && a.ntex<TEXTURES){return;}
		app_forget(a.tex[old].px);
	}
}

static void pack565(uint16_t *d,const unsigned char *p,int w,int h){
	static const unsigned char bayer[16]={0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
	size_t pitch=((size_t)w+1)&~(size_t)1;
	for(int j=0;j<h;j++){for(int i=0;i<w;i++,p+=3){
		int t=bayer[(j&3)*4+(i&3)];
		int r=p[0]+t/2,g=p[1]+t/4,b=p[2]+t/2;
		d[(size_t)j*pitch+i]=(uint16_t)((r>255 ? 255 : r)>>3<<11|(g>255 ? 255 : g)>>2<<5|(b>255 ? 255 : b)>>3);
	}}
}

/* textures for pictures and bitmaps, by their pixel pointer */
enum{T_RGBA,T_RGB,T_565};
static struct tex *texture(const unsigned char *px,int w,int h,int kind){
	for(int i=0;i<a.ntex;i++){if(a.tex[i].px==px){a.tex[i].used=a.frames;return &a.tex[i];}}
	bool rgb=kind==T_RGB;
	size_t bytes=(size_t)w*h*(kind==T_RGBA ? 4 : 2);
	uint16_t *packed=rgb ? malloc((((size_t)w+1)&~(size_t)1)*h*2) : NULL;
	if(rgb && !packed){return NULL;}
	if(rgb){pack565(packed,px,w,h);}
	evict(bytes);
	struct tex *t=&a.tex[a.ntex++];
	*t=(struct tex){px,0,w,h,bytes,a.frames,0};a.tex_bytes+=bytes;
	flush();
	glGenTextures(1,&t->id);glBindTexture(GL_TEXTURE_2D,t->id);a.bound=0;
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
	if(kind==T_565){glTexImage2D(GL_TEXTURE_2D,0,GL_RGB,w,h,0,GL_RGB,GL_UNSIGNED_SHORT_5_6_5,px);}
	else if(rgb){glTexImage2D(GL_TEXTURE_2D,0,GL_RGB,w,h,0,GL_RGB,GL_UNSIGNED_SHORT_5_6_5,packed);}
	else{glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,px);}
	free(packed);
	return t;
}

void app_forget(const unsigned char *px){
	for(int i=0;i<a.ntex;i++){
		if(a.tex[i].px!=px){continue;}
		flush();
		if(a.bound==a.tex[i].id){a.bound=0;}
		glDeleteTextures(1,&a.tex[i].id);a.tex_bytes-=a.tex[i].bytes;
		a.tex[i]=a.tex[--a.ntex];
		return;
	}
}

static void image(float x,float y,int w,int h,const unsigned char *px,bool rgb,float rad,float al){
	if(!px || al<=0){return;}
	struct tex *t=texture(px,w,h,rgb ? T_RGB : T_RGBA);
	if(!t){return;}
	uint8_t c[4];col(C_WHITE,al,c);
	bind(t->id,w,h);
	quad(roundf(x*app_scale),roundf(y*app_scale),(float)w,(float)h,0,0,(float)w,(float)h,c,c,rad,2);
}

void picture(float x,float y,int w,int h,const unsigned char *rgb,float rad,float al){image(x,y,w,h,rgb,true,rad*app_scale,al);}
void bitmap(float x,float y,int w,int h,const unsigned char *rgba,float al){image(x,y,w,h,rgba,false,0,al);}

void image565(float x,float y,float dw,float dh,int w,int h,const uint16_t *px,uint32_t serial){
	const unsigned char *key=(const unsigned char *)px;
	for(int i=0;i<a.ntex;i++){if(a.tex[i].px==key && (a.tex[i].w!=w || a.tex[i].h!=h)){app_forget(key);break;}}
	struct tex *t=texture(key,w,h,T_565);
	if(!t){return;}
	if(t->serial!=serial){
		bind(t->id,w,h);
		if(t->serial){flush();glTexSubImage2D(GL_TEXTURE_2D,0,0,0,w,h,GL_RGB,GL_UNSIGNED_SHORT_5_6_5,px);}
		t->serial=serial;
	}
	uint8_t c[4];col(C_WHITE,1,c);
	bind(t->id,w,h);
	quad(roundf(x*app_scale),roundf(y*app_scale),roundf(dw*app_scale),roundf(dh*app_scale),0,0,(float)w,(float)h,c,c,0,2);
}

static uint32_t utf8(const char **p){
	const unsigned char *s=(const unsigned char *)*p;uint32_t c=*s++;
	if(c>=0xf0 && s[0] && s[1] && s[2]){c=(c&7)<<18|(s[0]&63)<<12|(s[1]&63)<<6|(s[2]&63);s+=3;}
	else if(c>=0xe0 && s[0] && s[1]){c=(c&15)<<12|(s[0]&63)<<6|(s[1]&63);s+=2;}
	else if(c>=0xc0 && s[0]){c=(c&31)<<6|(s[0]&63);s++;}
	*p=(const char *)s;return c;
}

static void atlas_reset(void){
	flush();
	a.nglyphs=0;a.ax=a.ay=a.arow=0;a.dirty0=ATLAS;a.dirty1=0;
	memset(a.slot,0xff,sizeof(a.slot));
}

/* size in physical pixels */
static struct glyph *glyph(int face,int size,uint32_t cp){
	unsigned h=(cp*2654435761u^(unsigned)size*40503u^(unsigned)face)&(SLOTS-1);
	for(;a.slot[h]>=0;h=(h+1)&(SLOTS-1)){struct glyph *g=&a.glyphs[a.slot[h]];if(g->cp==cp && g->size==size && g->face==face){return g;}}
	FT_GlyphSlot f=fonts_glyph(&a.fonts,face,cp,size);
	if(!f){return NULL;}
	FT_Bitmap *b=&f->bitmap;int w=(int)b->width,gh=(int)b->rows;
	if(w+1>ATLAS || gh+1>ATLAS){return NULL;}
	if(a.ax+w+1>ATLAS){a.ax=0;a.ay+=a.arow+1;a.arow=0;}
	/* shortcut: a full atlas starts over, fine for a few screens of text, an lru if apps get text heavy */
	if(a.ay+gh+1>ATLAS || a.nglyphs==GLYPHS){atlas_reset();return glyph(face,size,cp);}
	struct glyph *g=&a.glyphs[a.nglyphs];
	*g=(struct glyph){face,size,a.ax,a.ay,w,gh,f->bitmap_left,f->bitmap_top,cp,f->advance.x/64.f};
	if(w && gh){
		for(int j=0;j<gh;j++){memcpy(coverage+(size_t)(a.ay+j)*ATLAS+a.ax,b->buffer+(ptrdiff_t)j*b->pitch,(size_t)w);}
		if(a.ay<a.dirty0){a.dirty0=a.ay;}
		if(a.ay+gh>a.dirty1){a.dirty1=a.ay+gh;}
	}
	a.ax+=w+1;if(gh>a.arow){a.arow=gh;}
	a.slot[h]=a.nglyphs++;
	return g;
}

static void put(struct glyph *g,float x,float y,const uint8_t c[4]){
	if(!g->w || !g->h){return;}
	bind(a.atlas,ATLAS,ATLAS);
	quad(x+g->left,y-g->top,(float)g->w,(float)g->h,(float)g->x,(float)g->y,(float)(g->x+g->w),(float)(g->y+g->h),c,c,0,1);
}

static void sheet_reset(void){
	flush();
	sheet.n=sheet.ax=sheet.ay=sheet.row=0;sheet.dirty0=SHEET_H;sheet.dirty1=0;
	if(sheet.px){memset(sheet.px,0,SHEET_W*SHEET_H*4);}
}

static void sheet_drop(void){
	if(sheet.id){glDeleteTextures(1,&sheet.id);}
	free(sheet.px);sheet.px=NULL;sheet.id=0;sheet.n=sheet.ax=sheet.ay=sheet.row=sheet.dirty0=sheet.dirty1=0;
}

static struct{uint32_t cp;int face;bool yes;}seen[256];
static bool is_emoji(int face,uint32_t cp){
	if(cp<=0x2000){return false;}
	unsigned h=(cp^(unsigned)face*67u)&255u;
	if(seen[h].cp!=cp || seen[h].face!=face){seen[h].cp=cp;seen[h].face=face;seen[h].yes=fonts_is_emoji(&a.fonts,face,cp);}
	return seen[h].yes;
}

static float emoji_adv(uint32_t cp,int px){
	static struct{int px;float adv;}known[8];static int next;struct emoji e;
	for(int i=0;i<8;i++){if(known[i].px==px){return known[i].adv;}}
	if(!fonts_emoji(&a.fonts,cp,px,&e)){return 0;}
	free(e.rgba);known[next].px=px;known[next].adv=e.adv;next=(next+1)%8;
	return e.adv;
}

static struct cell *emoji(uint32_t cp,int px){
	for(int i=0;i<sheet.n;i++){if(sheet.e[i].cp==cp && sheet.e[i].px==px){return &sheet.e[i];}}
	struct emoji e;
	if(!sheet.px && !(sheet.px=calloc(SHEET_W*SHEET_H,4))){return NULL;}
	if(!sheet.id){
		flush();
		glGenTextures(1,&sheet.id);glBindTexture(GL_TEXTURE_2D,sheet.id);a.bound=0;
		glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
		glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,SHEET_W,SHEET_H,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
		sheet.dirty0=SHEET_H;sheet.dirty1=0;
	}
	if(!fonts_emoji(&a.fonts,cp,px,&e)){return NULL;}
	if(e.w>=SHEET_W || e.h>=SHEET_H){free(e.rgba);return NULL;}
	if(sheet.ax+e.w+1>SHEET_W){sheet.ax=0;sheet.ay+=sheet.row+1;sheet.row=0;}
	if(sheet.ay+e.h+1>SHEET_H || sheet.n==EMOJIS){sheet_reset();}
	struct cell *t=&sheet.e[sheet.n++];
	*t=(struct cell){cp,px,(short)sheet.ax,(short)sheet.ay,(short)e.w,(short)e.h,(short)e.left,(short)e.top};
	for(int j=0;j<e.h;j++){memcpy(sheet.px+((size_t)(sheet.ay+j)*SHEET_W+(size_t)sheet.ax)*4,e.rgba+(size_t)j*(size_t)e.w*4,(size_t)e.w*4);}
	free(e.rgba);
	if(sheet.ay<sheet.dirty0){sheet.dirty0=sheet.ay;}
	if(sheet.ay+e.h>sheet.dirty1){sheet.dirty1=sheet.ay+e.h;}
	sheet.ax+=e.w+1;if(e.h>sheet.row){sheet.row=e.h;}
	return t;
}

float text(int face,float x,float y,const char *s,int size,uint32_t c,float al,int align){
	int ps=(int)lroundf(size*app_scale);float w=0;struct glyph *g;bool any=false;
	for(const char *p=s;*p;){
		uint32_t cp=utf8(&p);
		if(cp==VARIATION){continue;}
		if(is_emoji(face,cp)){w+=emoji_adv(cp,ps);any=true;}
		else if((g=glyph(face,ps,cp))){w+=g->adv;}
	}
	if(al<=0){return w/app_scale;}
	uint8_t k[4];col(c,al,k);
	float px=roundf(x*app_scale-(align==1 ? w/2 : align==2 ? w : 0)),py=roundf(y*app_scale),x0=px;
	if(py+offset_y+ps<cy0 || py+offset_y-2*ps>cy1){return w/app_scale;}
	for(const char *p=s;*p;){
		uint32_t cp=utf8(&p);
		if(cp==VARIATION){continue;}
		if(any && is_emoji(face,cp)){px+=emoji_adv(cp,ps);continue;}
		if(!(g=glyph(face,ps,cp))){continue;}
		put(g,roundf(px),py,k);
		px+=g->adv;
	}
	if(!any){return w/app_scale;}
	/* after the letters, not to switch textures back and forth */
	col(C_WHITE,al,k);px=x0;
	for(const char *p=s;*p;){
		uint32_t cp=utf8(&p);struct cell *e;
		if(cp==VARIATION){continue;}
		if(!is_emoji(face,cp)){if((g=glyph(face,ps,cp))){px+=g->adv;}continue;}
		if(px+offset_x<cx1 && px+offset_x+2*ps>cx0 && (e=emoji(cp,ps))){
			bind(sheet.id,SHEET_W,SHEET_H);
			int q=a.nq;
			quad(roundf(px)+e->left,py-e->top,e->w,e->h,e->x,e->y,(float)(e->x+e->w),(float)(e->y+e->h),k,k,0,2);
			/* the corner mask counts from the texture's corner, so it covers all of the sheet */
			if(a.nq>q){for(int i=0;i<4;i++){a.v[q*4+i].hw=a.v[q*4+i].hh=q4(SHEET_W+8);}}
		}
		px+=emoji_adv(cp,ps);
	}
	return w/app_scale;
}

void icon(float cx,float cy,uint32_t cp,int size,uint32_t c,float al){
	struct glyph *g=glyph(F_ICON,(int)lroundf(size*app_scale),cp);
	if(!g || al<=0){return;}
	uint8_t k[4];col(c,al,k);
	put(g,roundf(cx*app_scale-g->w/2.f)-g->left,roundf(cy*app_scale-g->h/2.f)+g->top,k);
}

/* gl setup */
static GLuint compile(GLenum type,const char *src){
	GLuint id=glCreateShader(type);GLint ok;
	glShaderSource(id,1,&src,NULL);glCompileShader(id);glGetShaderiv(id,GL_COMPILE_STATUS,&ok);
	if(!ok){fprintf(stderr,"yamashell app: shader failed\n");glDeleteShader(id);return 0;}
	return id;
}

static void projection(void){
	glUseProgram(a.flat);glUniform2f(glGetUniformLocation(a.flat,"view"),2.f/a.pw,2.f/a.ph);
	glUseProgram(a.program);glUniform2f(glGetUniformLocation(a.program,"view"),2.f/a.pw,2.f/a.ph);
}

static GLuint program(GLuint v,GLuint f){
	GLuint p=glCreateProgram();GLint ok=0;
	glAttachShader(p,v);glAttachShader(p,f);
	glBindAttribLocation(p,0,"pos");glBindAttribLocation(p,1,"uv");
	glBindAttribLocation(p,2,"col");glBindAttribLocation(p,3,"prm");
	glLinkProgram(p);glGetProgramiv(p,GL_LINK_STATUS,&ok);
	if(!ok){glDeleteProgram(p);return 0;}
	return p;
}

static bool gl_init(void){
	/* mode p.w: 0 rect (rounded box distance in pixels), 1 text (atlas coverage), 2 picture (premultiplied colour) */
	const char *vs="attribute vec2 pos; attribute vec2 uv; attribute vec4 col; attribute vec4 prm; uniform vec2 view; uniform vec2 ts;"
		"varying vec2 b; varying vec2 t; varying vec4 c; varying vec4 p;"
		"void main(){gl_Position=vec4(pos.x*view.x*.25-1.,1.-pos.y*view.y*.25,0.,1.); p=prm*.25; b=uv*.25-step(1.5,p.w)*p.xy; t=uv*ts; c=col;}";
	const char *fs="precision mediump float; uniform sampler2D tex; varying vec2 b; varying vec2 t; varying vec4 c; varying vec4 p;"
		"void main(){vec4 g=texture2D(tex,t); vec2 q=abs(b)-p.xy+p.z; float d=length(max(q,0.))+min(max(q.x,q.y),0.)-p.z;"
		"float k=clamp(.5-d,0.,1.); vec4 a=c*mix(k,g.a,min(p.w,1.)); gl_FragColor=mix(a,g*c.a*k,step(1.5,p.w));}";
	const char *flat="precision mediump float; varying vec2 b; varying vec2 t; varying vec4 c; varying vec4 p; void main(){gl_FragColor=c;}";
	GLuint v=compile(GL_VERTEX_SHADER,vs),f=compile(GL_FRAGMENT_SHADER,fs),ff=compile(GL_FRAGMENT_SHADER,flat);
	if(v && f && ff){a.program=program(v,f);a.flat=program(v,ff);}
	if(v){glDeleteShader(v);}if(f){glDeleteShader(f);}if(ff){glDeleteShader(ff);}
	if(!a.program || !a.flat){return false;}
	glUseProgram(a.program);
	a.ts=glGetUniformLocation(a.program,"ts");
	glUniform1i(glGetUniformLocation(a.program,"tex"),0);
	projection();
	for(int i=0;i<4;i++){glEnableVertexAttribArray(i);}
	glEnable(GL_BLEND);glBlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
	glEnable(GL_SCISSOR_TEST);
	glGenTextures(1,&a.atlas);glBindTexture(GL_TEXTURE_2D,a.atlas);
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
	glTexImage2D(GL_TEXTURE_2D,0,GL_ALPHA,ATLAS,ATLAS,0,GL_ALPHA,GL_UNSIGNED_BYTE,NULL);
	a.bound=0;bind(a.atlas,ATLAS,ATLAS);
	uint16_t *idx=malloc(QUADS*6*sizeof(*idx));
	if(!idx){return false;}
	for(int i=0;i<QUADS;i++){
		uint16_t k=(uint16_t)(i*4),*d=idx+i*6;
		d[0]=k;d[1]=k+1;d[2]=k+2;d[3]=k+1;d[4]=k+3;d[5]=k+2;
	}
	glGenBuffers(1,&a.ebo);glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,a.ebo);
	glBufferData(GL_ELEMENT_ARRAY_BUFFER,QUADS*6*sizeof(*idx),idx,GL_STATIC_DRAW);
	free(idx);
	glGenBuffers(1,&a.vbo);glBindBuffer(GL_ARRAY_BUFFER,a.vbo);
	glBufferData(GL_ARRAY_BUFFER,sizeof(a.v),NULL,GL_DYNAMIC_DRAW);
	atlas_reset();
	return true;
}

void app_fonts(void){a.refont=a.redraw=true;}

static bool frame(void){
	a.frames++;
	if(a.refont){a.refont=false;if(fonts_load(&a.fonts)){atlas_reset();memset(seen,0,sizeof(seen));}}
	uint32_t now=app_ms();
	float dt=a.last ? fminf((now-a.last)/1000.f,.1f) : 1/60.f;
	a.moving=app_step(dt);
	a.moving|=modal_step(dt);
	a.last=a.moving ? now : 0;a.redraw=false;
	if(a.resized){wl_egl_window_resize(a.win,a.pw,a.ph,0,0);projection();a.resized=false;}
	glViewport(0,0,a.pw,a.ph);
	/* a cleared tile isn't loaded back from memory first */
	glDisable(GL_SCISSOR_TEST);glClear(GL_COLOR_BUFFER_BIT);glEnable(GL_SCISSOR_TEST);
	clip(0,0,app_w,app_h);
	a.caret=false;app_draw();
	modal_draw();
	flush();
	a.nq=a.first=0;
	return eglSwapBuffers(a.egl,a.es);
}

/* input */
static void press(uint32_t code,const char *text){
	/* the symbols window types with this code */
	if(code==KEY_ESC && *text){if(modal_shown()){modal_text(text);}else{app_text(text);}}
	else if(!modal_key(code)){
		app_key(code);
		if(*text && !modal_shown()){app_text(text);}
	}
	else if(*text){modal_text(text);}
	a.redraw=true;
}

static void key(void *data,struct wl_keyboard *k,uint32_t serial,uint32_t time,uint32_t code,uint32_t state){
	(void)data;(void)k;(void)serial;(void)time;
	if(state!=WL_KEYBOARD_KEY_STATE_PRESSED){if(code==a.held){a.again=0;}return;}
	a.edited=app_ms();
	char value[64];
	int n=a.keys ? xkb_state_key_get_utf8(a.keys,code+8,value,sizeof(value)) : 0;
	/* a PIN field: the letter keys type their Fn digits */
	xkb_mod_index_t lv3=a.keymap ? xkb_keymap_mod_get_index(a.keymap,"Mod5") : XKB_MOD_INVALID;
	if((modal_numeric() || (a.numeric && !modal_shown())) && n>0 && (value[0]<'0' || value[0]>'9') && lv3!=XKB_MOD_INVALID){
		struct xkb_state *fn=xkb_state_new(a.keymap);
		if(fn){
			char digit[8];xkb_state_update_mask(fn,0,0,1u<<lv3,0,0,xkb_state_serialize_layout(a.keys,XKB_STATE_LAYOUT_EFFECTIVE));
			int d=xkb_state_key_get_utf8(fn,code+8,digit,sizeof(digit));
			if(d==1 && digit[0]>='0' && digit[0]<='9'){memcpy(value,digit,2);n=1;}
			xkb_state_unref(fn);
		}
	}
	value[n>0 && n<(int)sizeof(value) && (unsigned char)value[0]>=32 ? n : 0]=0;
	a.held=code;snprintf(a.held_text,sizeof(a.held_text),"%s",value);
	a.again=a.rate>0 ? a.edited+(uint32_t)a.delay : 0;
	press(code,value);
}

/* only where text goes in, or a held backspace would leave page after page */
static bool repeats(void){
	if(a.held==KEY_UP || a.held==KEY_DOWN){return true;}
	return a.caret && (a.held_text[0] || a.held==KEY_BACKSPACE || a.held==KEY_DELETE || a.held==KEY_LEFT || a.held==KEY_RIGHT);
}

static void repeat_held(void){
	uint32_t now=app_ms();
	if(!a.again || (int32_t)(a.again-now)>0){return;}
	if(!a.focused || a.suspended || a.rate<=0 || !repeats()){a.again=0;return;}
	a.edited=now;a.again=now+1000/(uint32_t)a.rate;
	press(a.held,a.held_text);
}
static void keymap(void *data,struct wl_keyboard *k,uint32_t format,int32_t fd,uint32_t size){
	(void)data;(void)k;
	if(format!=WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || !size || size>1024*1024){close(fd);return;}
	char *map=mmap(NULL,size,PROT_READ,MAP_PRIVATE,fd,0);
	close(fd);
	if(map==MAP_FAILED){return;}
	if(!a.xkb){a.xkb=xkb_context_new(XKB_CONTEXT_NO_FLAGS);}
	struct xkb_keymap *next=a.xkb && map[size-1]==0 ? xkb_keymap_new_from_string(a.xkb,map,XKB_KEYMAP_FORMAT_TEXT_V1,XKB_KEYMAP_COMPILE_NO_FLAGS) : NULL;
	munmap(map,size);
	if(!next){return;}
	struct xkb_state *keys=xkb_state_new(next);
	if(!keys){xkb_keymap_unref(next);return;}
	xkb_state_unref(a.keys);xkb_keymap_unref(a.keymap);
	a.keymap=next;a.keys=keys;
}
/* app may have changed meanwhile */
static void enter(void *data,struct wl_keyboard *k,uint32_t serial,struct wl_surface *v,struct wl_array *keys){(void)data;(void)k;(void)serial;(void)v;(void)keys;a.focused=true;a.edited=app_ms();a.redraw=true;}
static void leave(void *data,struct wl_keyboard *k,uint32_t serial,struct wl_surface *v){(void)data;(void)k;(void)serial;(void)v;a.focused=false;a.again=0;a.redraw=true;}
static void mods(void *data,struct wl_keyboard *k,uint32_t serial,uint32_t d,uint32_t l,uint32_t lk,uint32_t g){
	(void)data;(void)k;(void)serial;
	if(a.keys){xkb_state_update_mask(a.keys,d,l,lk,0,0,g);}
}
static void repeat(void *data,struct wl_keyboard *k,int32_t rate,int32_t delay){(void)data;(void)k;a.rate=rate;a.delay=delay;}
static const struct wl_keyboard_listener keyboard_listener={.keymap=keymap,.enter=enter,.leave=leave,.key=key,.modifiers=mods,.repeat_info=repeat};

static double touch_x,touch_y;
static void touch(int state,double x,double y){
	if(state==T_DOWN){a.edited=app_ms();}
	if(state!=T_UP){touch_x=x;touch_y=y;}
	else if(x<0){x=touch_x;y=touch_y;}
	if(!modal_touch(state,x,y)){app_touch(state,x,y);}
}

static void touch_down(void *data,struct wl_touch *t,uint32_t serial,uint32_t time,struct wl_surface *v,int32_t id,wl_fixed_t x,wl_fixed_t y){
	(void)data;(void)t;(void)serial;(void)time;(void)v;
	if(a.touch>=0){return;}
	a.touch=id;touch(T_DOWN,wl_fixed_to_double(x)/app_scale,wl_fixed_to_double(y)/app_scale);a.redraw=true;
}
static void touch_motion(void *data,struct wl_touch *t,uint32_t time,int32_t id,wl_fixed_t x,wl_fixed_t y){
	(void)data;(void)t;(void)time;
	if(id==a.touch){touch(T_MOVE,wl_fixed_to_double(x)/app_scale,wl_fixed_to_double(y)/app_scale);a.redraw=true;}
}

static void touch_up(void *data,struct wl_touch *t,uint32_t serial,uint32_t time,int32_t id){
	(void)data;(void)t;(void)serial;(void)time;
	if(id==a.touch){a.touch=-1;touch(T_UP,-1,-1);a.redraw=true;}
}

static void touch_frame(void *data,struct wl_touch *t){(void)data;(void)t;}
static void touch_cancel(void *data,struct wl_touch *t){(void)data;(void)t;if(a.touch>=0){a.touch=-1;touch(T_CANCEL,0,0);a.redraw=true;}}
static const struct wl_touch_listener touch_listener={.down=touch_down,.up=touch_up,.motion=touch_motion,.frame=touch_frame,.cancel=touch_cancel};

static void capabilities(void *data,struct wl_seat *seat,uint32_t caps){
	(void)data;
	if(caps & WL_SEAT_CAPABILITY_KEYBOARD){wl_keyboard_add_listener(wl_seat_get_keyboard(seat),&keyboard_listener,NULL);}
	if(caps & WL_SEAT_CAPABILITY_TOUCH){wl_touch_add_listener(wl_seat_get_touch(seat),&touch_listener,NULL);a.touchscreen=true;}
}

static void seat_name(void *data,struct wl_seat *seat,const char *name){(void)data;(void)seat;(void)name;}
static const struct wl_seat_listener seat_listener={.capabilities=capabilities,.name=seat_name};

void app_awake(bool on){
	if(on && a.idle && !a.awake){a.awake=zwp_idle_inhibit_manager_v1_create_inhibitor(a.idle,a.surface);}
	else if(!on && a.awake){zwp_idle_inhibitor_v1_destroy(a.awake);a.awake=NULL;}
}

static void input_enter(void *data,struct zwp_text_input_v3 *t,struct wl_surface *v){(void)data;(void)t;(void)v;a.inside=true;a.field=NULL;}
static void input_leave(void *data,struct zwp_text_input_v3 *t,struct wl_surface *v){(void)data;(void)t;(void)v;a.inside=false;a.field=NULL;}
static void input_preedit(void *data,struct zwp_text_input_v3 *t,const char *s,int32_t from,int32_t to){(void)data;(void)t;(void)s;(void)from;(void)to;}
static void input_insert(void *data,struct zwp_text_input_v3 *t,const char *s){(void)data;(void)t;snprintf(a.insert,sizeof(a.insert),"%s",s ? s : "");}
static void input_delete(void *data,struct zwp_text_input_v3 *t,uint32_t before,uint32_t after){(void)data;(void)t;(void)after;a.back=before;}
static void input_done(void *data,struct zwp_text_input_v3 *t,uint32_t serial){
	(void)data;(void)t;
	if(serial==a.commits && a.field && !modal_shown() && (a.back || a.insert[0])){a.edited=app_ms();app_edited(a.back,a.insert);a.redraw=true;}
	a.back=0;a.insert[0]=0;
}
static const struct zwp_text_input_v3_listener input_listener={input_enter,input_leave,input_preedit,input_insert,input_delete,input_done};

static void tell_text(void){
	const char *s=NULL;unsigned cursor=0;bool lines=false;
	if(!a.input || !a.inside){return;}
	if(modal_shown() || !app_edit(&s,&cursor,&lines)){
		if(a.field){a.field=NULL;zwp_text_input_v3_disable(a.input);zwp_text_input_v3_commit(a.input);a.commits++;}
		return;
	}
	unsigned from=cursor>300 ? cursor-300 : 0,to=cursor;
	while(from<cursor && (s[from]&0xc0)==0x80){from++;}
	while(s[to] && to<cursor+60){to++;}
	while(to>cursor && (s[to]&0xc0)==0x80){to--;}
	if(a.field==s && a.cursor==cursor-from && strlen(a.typed)==to-from && !memcmp(a.typed,s+from,to-from)){return;}
	if(a.field!=s){zwp_text_input_v3_enable(a.input);zwp_text_input_v3_set_content_type(a.input,ZWP_TEXT_INPUT_V3_CONTENT_HINT_COMPLETION|(lines ? ZWP_TEXT_INPUT_V3_CONTENT_HINT_MULTILINE : 0),ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL);}
	a.field=s;a.cursor=cursor-from;memcpy(a.typed,s+from,to-from);a.typed[to-from]=0;
	zwp_text_input_v3_set_surrounding_text(a.input,a.typed,(int32_t)a.cursor,(int32_t)a.cursor);
	zwp_text_input_v3_commit(a.input);a.commits++;
}

static void global(void *data,struct wl_registry *r,uint32_t id,const char *iface,uint32_t version){
	(void)data;
	if(!strcmp(iface,"wl_compositor")){a.compositor=wl_registry_bind(r,id,&wl_compositor_interface,4);}
	else if(!strcmp(iface,"zwp_idle_inhibit_manager_v1")){a.idle=wl_registry_bind(r,id,&zwp_idle_inhibit_manager_v1_interface,1);}
	else if(!strcmp(iface,"zwp_text_input_manager_v3")){a.words=wl_registry_bind(r,id,&zwp_text_input_manager_v3_interface,1);}
	else if(!strcmp(iface,"xdg_wm_base")){a.wm=wl_registry_bind(r,id,&xdg_wm_base_interface,version<6 ? version : 6);}
	else if(!strcmp(iface,"wl_seat") && !a.seat){a.seat=wl_registry_bind(r,id,&wl_seat_interface,version<5 ? version : 5);wl_seat_add_listener(a.seat,&seat_listener,NULL);}
}

static void global_remove(void *data,struct wl_registry *r,uint32_t id){(void)data;(void)r;(void)id;}
static const struct wl_registry_listener registry_listener={global,global_remove};

static void ping(void *data,struct xdg_wm_base *wm,uint32_t serial){(void)data;xdg_wm_base_pong(wm,serial);}
static const struct xdg_wm_base_listener wm_listener={ping};
static void xdg_configure(void *data,struct xdg_surface *x,uint32_t serial){(void)data;xdg_surface_ack_configure(x,serial);a.configured=true;a.redraw=true;}
static const struct xdg_surface_listener xdg_listener={xdg_configure};
/* the part of the window nothing covers, comes before the size */
static void top_bounds(void *data,struct xdg_toplevel *t,int32_t w,int32_t h){(void)data;(void)t;(void)w;a.bounds=h;}
static void top_configure(void *data,struct xdg_toplevel *t,int32_t w,int32_t h,struct wl_array *states){
	(void)data;(void)t;
	/* the shell takes ACTIVATED away while its own UI (shade, menus, lock, calls) is over the window */
	bool on=false;uint32_t *st;
	a.suspended=false;
	wl_array_for_each(st,states){if(*st==XDG_TOPLEVEL_STATE_ACTIVATED){on=true;}else if(*st==XDG_TOPLEVEL_STATE_SUSPENDED){a.suspended=true;}}
	if(on!=a.activated){a.activated=on;a.redraw=true;a.refont|=on;}
	if(w>0 && h>0 && (w!=a.pw || h!=a.ph)){a.pw=w;a.ph=h;a.resized=a.win!=NULL;}
	app_w=(int)lroundf(a.pw/app_scale);app_h=(int)lroundf((a.bounds>0 && a.bounds<a.ph ? a.bounds : a.ph)/app_scale);
}


static void top_capabilities(void *data,struct xdg_toplevel *t,struct wl_array *c){(void)data;(void)t;(void)c;}
static void top_close(void *data,struct xdg_toplevel *t){(void)data;(void)t;a.quit=true;}
static const struct xdg_toplevel_listener top_listener={.configure=top_configure,.close=top_close,.configure_bounds=top_bounds,.wm_capabilities=top_capabilities};

static bool egl_init(const char *id){
	static const EGLint cfg_attr[]={EGL_SURFACE_TYPE,EGL_WINDOW_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_RED_SIZE,5,EGL_GREEN_SIZE,6,EGL_BLUE_SIZE,5,EGL_NONE};
	static const EGLint ctx_attr[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
	EGLConfig cfg;EGLint n=0;
	a.egl=eglGetDisplay((EGLNativeDisplayType)a.display);
	if(a.egl==EGL_NO_DISPLAY || !eglInitialize(a.egl,NULL,NULL) || !eglChooseConfig(a.egl,cfg_attr,&cfg,1,&n) || n<1){fprintf(stderr,"%s: no egl\n",id);return false;}
	a.win=wl_egl_window_create(a.surface,a.pw,a.ph);
	a.ctx=eglCreateContext(a.egl,cfg,EGL_NO_CONTEXT,ctx_attr);
	a.es=eglCreateWindowSurface(a.egl,cfg,(EGLNativeWindowType)a.win,NULL);
	if(a.ctx==EGL_NO_CONTEXT || a.es==EGL_NO_SURFACE || !eglMakeCurrent(a.egl,a.es,a.es,a.ctx)){fprintf(stderr,"%s: no egl surface %#x\n",id,eglGetError());return false;}
	if(!gl_init()){fprintf(stderr,"%s: no gl program\n",id);return false;}
	return true;
}

static void egl_finish(void){
	if(a.es!=EGL_NO_SURFACE && a.ctx!=EGL_NO_CONTEXT){
		while(a.ntex){app_forget(a.tex[0].px);}
		sheet_drop();
		glDeleteTextures(1,&a.atlas);glDeleteBuffers(1,&a.vbo);glDeleteBuffers(1,&a.ebo);
		glDeleteProgram(a.program);glDeleteProgram(a.flat);
	}
	eglMakeCurrent(a.egl,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
	if(a.es!=EGL_NO_SURFACE){eglDestroySurface(a.egl,a.es);}
	if(a.ctx!=EGL_NO_CONTEXT){eglDestroyContext(a.egl,a.ctx);}
	if(a.win){wl_egl_window_destroy(a.win);}
	a.es=EGL_NO_SURFACE;a.ctx=EGL_NO_CONTEXT;a.win=NULL;
	a.program=a.flat=a.atlas=a.vbo=a.ebo=a.bound=0;a.moving=a.resized=false;
}

/* events without blocking, while frames run */
static void pump(void){
	while(wl_display_prepare_read(a.display)){wl_display_dispatch_pending(a.display);}
	wl_display_flush(a.display);
	struct pollfd p={wl_display_get_fd(a.display),POLLIN,0};
	if(poll(&p,1,0)>0){wl_display_read_events(a.display);}
	else{wl_display_cancel_read(a.display);}
	wl_display_dispatch_pending(a.display);
}

int app_run(const char *title,const char *id){
	struct sigaction action={.sa_handler=stop};sigemptyset(&action.sa_mask);
	sigaction(SIGTERM,&action,NULL);sigaction(SIGINT,&action,NULL);
	theme_load();
	app_scale=1.25f*config_scale();
	a.display=wl_display_connect(NULL);
	if(!a.display){fprintf(stderr,"%s: no wayland display\n",id);return 1;}
	struct wl_registry *registry=wl_display_get_registry(a.display);
	wl_registry_add_listener(registry,&registry_listener,NULL);
	wl_display_roundtrip(a.display);
	if(!a.compositor || !a.wm){fprintf(stderr,"%s: compositor lacks xdg-shell\n",id);return 1;}
	fonts_load(&a.fonts);
	xdg_wm_base_add_listener(a.wm,&wm_listener,NULL);
	if(a.words && a.seat){a.input=zwp_text_input_manager_v3_get_text_input(a.words,a.seat);zwp_text_input_v3_add_listener(a.input,&input_listener,NULL);}
	a.surface=wl_compositor_create_surface(a.compositor);
	struct xdg_surface *xdg=xdg_wm_base_get_xdg_surface(a.wm,a.surface);
	xdg_surface_add_listener(xdg,&xdg_listener,NULL);
	struct xdg_toplevel *top=xdg_surface_get_toplevel(xdg);
	xdg_toplevel_add_listener(top,&top_listener,NULL);
	xdg_toplevel_set_title(top,title);
	xdg_toplevel_set_app_id(top,id);
	wl_surface_commit(a.surface);
	while(!a.configured && !stopping && wl_display_dispatch(a.display)>=0){}
	int ret=a.configured && egl_init(id) ? 0 : 1;
	/* the swap waits for the compositor's frame callback, that paces the animation */
	while(!ret && !a.quit && !stopping){
		repeat_held();
		tell_text();
		if(a.suspended && a.win){egl_finish();wl_display_flush(a.display);}
		if((a.redraw || a.moving) && !a.suspended){
			pump();
			if(!a.win && !egl_init(id)){egl_finish();usleep(200000);continue;} /* the VC is full: the shell still shows the shot */
			if(!frame()){fprintf(stderr,"%s: swap failed %#x\n",id,eglGetError());ret=1;}
		}
		else{

			struct pollfd pending[2]={{wl_display_get_fd(a.display),POLLIN,0},{a.watch,POLLIN,0}};
			while(wl_display_prepare_read(a.display)){wl_display_dispatch_pending(a.display);}
			wl_display_flush(a.display);
			bool blink=a.caret && a.focused;
			uint32_t now=app_ms();
			if(now-a.stepped>1000){a.stepped=now;}
			int delay=blink ? 500-(int)((now-a.edited)%500) : 1000-(int)(now-a.stepped);
			if(a.wake){int w=(int)(a.wake-now);delay=w<=0 ? 0 : w<delay ? w : delay;}
			if(a.again){int w=(int)(a.again-now);delay=w<=0 ? 0 : w<delay ? w : delay;}
			int ready=poll(pending,2,delay);
			if(ready>0 && pending[0].revents){if(wl_display_read_events(a.display)<0 || wl_display_dispatch_pending(a.display)<0){break;}}
			else{wl_display_cancel_read(a.display);}
			if(ready>0 && pending[1].revents){a.ready();}
			now=app_ms();
			bool woken=a.wake && (int)(a.wake-now)<=0;
			/* the steps keep their second while events keep coming */
			if(!ready || woken || now-a.stepped>=1000){
				if(woken){a.wake=0;}
				float dt=(now-a.stepped)/1000.f;a.stepped=now;
				a.redraw|=app_step(dt) || (blink && !ready);
			}
		}
	}
	if(a.egl!=EGL_NO_DISPLAY){egl_finish();eglTerminate(a.egl);}
	xdg_toplevel_destroy(top);xdg_surface_destroy(xdg);wl_surface_destroy(a.surface);
	wl_display_disconnect(a.display);
	xkb_state_unref(a.keys);xkb_keymap_unref(a.keymap);xkb_context_unref(a.xkb);
	fonts_free(&a.fonts);
	return ret;
}