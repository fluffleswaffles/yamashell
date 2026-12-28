// SPDX-License-Identifier: GPL-2.0-only
/* the ui's drawing parts: glyph atlas, text, rounded rects, the wallpaper texture */
#define _GNU_SOURCE
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "ui.h"
#include "image.h"
#include "config.h"

/* glyph atlas */
uint32_t utf8(const char **p){
	const unsigned char *s=(const unsigned char *)*p;uint32_t c=*s++;
	if(c>=0xf0 && s[0] && s[1] && s[2]){c=(c&7)<<18|(s[0]&63)<<12|(s[1]&63)<<6|(s[2]&63);s+=3;}
	else if(c>=0xe0 && s[0] && s[1]){c=(c&15)<<12|(s[0]&63)<<6|(s[1]&63);s+=2;}
	else if(c>=0xc0 && s[0]){c=(c&31)<<6|(s[0]&63);s++;}
	*p=(const char *)s;return c;
}
void dirty_rows(struct ui *u,int y0,int y1){
	if(y0<u->dirty_y0){u->dirty_y0=y0;}
	if(y1>u->dirty_y1){u->dirty_y1=y1;}
}
static uint32_t glyph_hash(int face,uint32_t cp,int size){
	return (cp*2654435761u)^((uint32_t)size*40503u)^((uint32_t)face*2246822519u);
}
static struct glyph *glyph(struct ui *u,int face,uint32_t cp,int size){
	uint32_t slot=glyph_hash(face,cp,size)&1023u;
	while(u->glyph_map[slot]>=0){
		struct glyph *g=&u->glyphs[u->glyph_map[slot]];
		if(g->cp==cp && g->size==size && g->face==face){return g;}
		slot=(slot+1u)&1023u;
	}
	if(u->nglyphs==(int)(sizeof(u->glyphs)/sizeof(*u->glyphs))){u->glyphs_full=true;return NULL;}
	FT_GlyphSlot g=fonts_glyph(&u->fonts,face,cp,size);
	if(!g){return NULL;}
	FT_Bitmap *b=&g->bitmap;
	int w=(int)b->width,h=(int)b->rows;
	if(w+1>ATLAS_W || h+1>ATLAS_H){return NULL;}
	if(u->ax+w+1>ATLAS_W){u->ax=0;u->ay+=u->arow+1;u->arow=0;}
	if(u->ay+h+1>ATLAS_H){u->glyphs_full=true;return NULL;}
	int idx=u->nglyphs++;
	struct glyph *gl=&u->glyphs[idx];
	*gl=(struct glyph){cp,face,size,u->ax,u->ay,w,h,g->bitmap_left,g->bitmap_top,(int)((g->advance.x+32)>>6)};
	u->glyph_map[slot]=(int16_t)idx;
	for(int y=0;y<h;y++){memcpy(u->pixels+(size_t)(u->ay+y)*ATLAS_W+u->ax,b->buffer+y*b->pitch,(size_t)w);}
	dirty_rows(u,u->ay,u->ay+h);
	u->ax+=w+1;if(h>u->arow){u->arow=h;}
	return gl;
}

void ui_glyphs_reset(struct ui *u){
	memset(u->glyph_map,-1,sizeof(u->glyph_map));
	u->nglyphs=0;u->ax=u->ay=u->arow=0;u->glyphs_full=false;
	for(int i=EMO_TEXT;i<EMO_SLOTS;i++){emo_set(u,i,0,0);}
	memset(u->pixels,0,(size_t)ATLAS_W*ATLAS_H);
	dirty_rows(u,0,ATLAS_H);
}

/* geometry */
static void run_for(struct layer *l,int tex){
	if(!l->n){l->nr=0;}
	struct run *r=l->nr ? &l->r[l->nr-1] : NULL;
	if(r && (tex<0 || r->tex==tex)){return;}
	if(r && r->tex<0){r->tex=tex;return;}
	if(l->nr==l->rcap){l->rcap=l->rcap ? l->rcap*2 : 16;l->r=realloc(l->r,sizeof(*l->r)*(size_t)l->rcap);if(!l->r){abort();}}
	l->r[l->nr++]=(struct run){tex,l->n,0,0,0,0};
}

static void push(struct layer *l,struct vtx v){
	if(l->n==l->cap){l->cap=l->cap ? l->cap*2 : 256;l->v=realloc(l->v,sizeof(*l->v)*l->cap);if(!l->v){abort();}}
	l->v[l->n++]=v;
}

static void quad(struct layer *l,int tex,struct vtx tl,struct vtx tr,struct vtx bl,struct vtx br){
	run_for(l,tex);
	push(l,tl);push(l,tr);push(l,bl);push(l,tr);push(l,br);push(l,bl);
}

void rect(struct layer *l,float x,float y,float w,float h,float rad,struct col a,struct col b){
	float hw=w/2,hh=h/2;
	struct vtx tl={x,y,-hw,-hh,a.r,a.g,a.b,a.a,hw,hh,rad,0},tr={x+w,y,hw,-hh,a.r,a.g,a.b,a.a,hw,hh,rad,0};
	struct vtx bl={x,y+h,-hw,hh,b.r,b.g,b.b,b.a,hw,hh,rad,0},br={x+w,y+h,hw,hh,b.r,b.g,b.b,b.a,hw,hh,rad,0};
	quad(l,-1,tl,tr,bl,br);
}

/* mode 1 = atlas alpha tinted by c (text), 2 = atlas colour faded by c.a (icons) */
static void quad_uv(struct layer *l,int tex,float u0,float v0,float u1,float v1,float x,float y,float w,float h,struct col c,float mode){
	struct vtx tl={x,y,u0,v0,c.r,c.g,c.b,c.a,0,0,0,mode},tr={x+w,y,u1,v0,c.r,c.g,c.b,c.a,0,0,0,mode};
	struct vtx bl={x,y+h,u0,v1,c.r,c.g,c.b,c.a,0,0,0,mode},br={x+w,y+h,u1,v1,c.r,c.g,c.b,c.a,0,0,0,mode};
	quad(l,tex,tl,tr,bl,br);
}

void quad_icon(struct layer *l,int page,int cell,int dx,int size,float x,float y,float a){
	int ax=cell_x(cell)+dx,ay=cell_y(cell);
	quad_uv(l,1+page,(float)ax/ATLAS_W,(float)ay/PAGE_H,(float)(ax+size)/ATLAS_W,(float)(ay+size)/PAGE_H,
		roundf(x*ui_scale)/ui_scale,roundf(y*ui_scale)/ui_scale,size/ui_scale,size/ui_scale,white(a),2);
}

void emo_drop(struct ui *u){
	if(u->emoji){glDeleteTextures(1,&u->emoji);u->emoji=0;}
	free(u->emo_px);u->emo_px=NULL;
}

static void emo_put(struct ui *u,int i){
	const struct emoji *e=&u->emo[i].e;int y=i/EMO_COLS*EMO_CELL;
	for(int k=0;k<EMO_CELL;k++){memset(u->emo_px+((size_t)(y+k)*EMO_W+(size_t)(i%EMO_COLS*EMO_CELL))*4,0,EMO_CELL*4);}
	for(int k=0;k<e->h;k++){memcpy(u->emo_px+((size_t)(y+k)*EMO_W+(size_t)(i%EMO_COLS*EMO_CELL))*4,e->rgba+(size_t)k*(size_t)e->w*4,(size_t)e->w*4);}
	if(y<u->emo_y0){u->emo_y0=y;}
	if(y+EMO_CELL>u->emo_y1){u->emo_y1=y+EMO_CELL;}
}

bool emo_set(struct ui *u,int i,uint32_t cp,int px){
	struct emo *m=&u->emo[i];
	if(px>EMO_PX){px=EMO_PX;}
	if(m->cp==cp && m->px==px){return cp;}
	free(m->e.rgba);*m=(struct emo){0};
	if(!cp || !fonts_emoji(&u->fonts,cp,px,&m->e)){return false;}
	if(m->e.w>=EMO_CELL || m->e.h>=EMO_CELL){free(m->e.rgba);m->e.rgba=NULL;return false;}
	m->cp=cp;m->px=px;
	if(u->emo_px){emo_put(u,i);}
	return true;
}

static void quad_emoji(struct layer *l,int i,const struct emoji *e,float px,float py,float a){
	float x=i%EMO_COLS*EMO_CELL,y=i/EMO_COLS*EMO_CELL;
	quad_uv(l,TEX_EMOJI,x/EMO_W,y/EMO_H,(x+e->w)/EMO_W,(y+e->h)/EMO_H,px/ui_scale,py/ui_scale,e->w/ui_scale,e->h/ui_scale,white(a),2);
}

void emo_draw(struct ui *u,struct layer *l,int i,float cx,float cy,float a){
	const struct emoji *e=&u->emo[i].e;
	if(e->rgba){quad_emoji(l,i,e,roundf(cx*ui_scale-e->w/2.f),roundf(cy*ui_scale-e->h/2.f),a);}
}

static int emo_text(struct ui *u,int face,uint32_t cp,int px){
	if(!fonts_is_emoji(&u->fonts,face,cp)){return -1;}
	if(px>EMO_PX){px=EMO_PX;}
	for(int i=EMO_TEXT;i<EMO_SLOTS;i++){
		if(u->emo[i].cp==cp && u->emo[i].px==px){return i;}
		if(!u->emo[i].cp){return emo_set(u,i,cp,px) ? i : -1;}
	}
	/* too many at once: a reset helps with old ones, not when all are in sight */
	uint32_t now=milliseconds();
	if(now-u->emo_reset>2000){u->emo_reset=now;u->glyphs_full=true;}
	return -1;
}

static void quad_glyph(struct layer *l,struct glyph *g,float px,float py,struct col c){
	quad_uv(l,0,(float)g->x/ATLAS_W,(float)g->y/ATLAS_H,(float)(g->x+g->w)/ATLAS_W,(float)(g->y+g->h)/ATLAS_H,px/ui_scale,py/ui_scale,g->w/ui_scale,g->h/ui_scale,c,1);
}

static float measure(struct ui *u,int face,const char *s,int size){
	float w=0;int ps=phys(size);
	while(*s){
		uint32_t cp=utf8(&s);int e;
		if(cp==VARIATION){continue;}
		if((e=emo_text(u,face,cp,ps))>=0){w+=u->emo[e].e.adv;continue;}
		struct glyph *g=glyph(u,face,cp,ps);if(g){w+=g->adv;}
	}
	return w;
}

float text_width(struct ui *u,int face,const char *s,int size){return measure(u,face,s,size)/ui_scale;}

/* align: 0 left, 1 centre, 2 right; y is the baseline */
float text(struct ui *u,struct layer *l,int face,float x,float y,const char *s,int size,struct col c,int align){
	float w=measure(u,face,s,size);int ps=phys(size);
	float px=roundf(x*ui_scale-(align==1 ? w/2 : align==2 ? w : 0)),py=roundf(y*ui_scale);
	while(*s){
		uint32_t cp=utf8(&s);int e;
		if(cp==VARIATION){continue;}
		if((e=emo_text(u,face,cp,ps))>=0){quad_emoji(l,e,&u->emo[e].e,roundf(px)+u->emo[e].e.left,py-u->emo[e].e.top,c.a);px+=u->emo[e].e.adv;continue;}
		struct glyph *g=glyph(u,face,cp,ps);
		if(!g){continue;}
		if(g->w && g->h){quad_glyph(l,g,px+g->left,py-g->top,c);}
		px+=g->adv;
	}
	return w/ui_scale;
}

void text_fold(struct ui *u,struct layer *l,int face,float x,float y,const char *s,int size,struct col c,float hinge,int half,float k){
	float w=measure(u,face,s,size);int ps=phys(size);
	float px=roundf(x*ui_scale-w/2),py=roundf(y*ui_scale);
	while(*s){
		struct glyph *g=glyph(u,face,utf8(&s),ps);
		if(!g){continue;}
		float gy=(py-g->top)/ui_scale,gh=g->h/ui_scale,y0=half ? fmaxf(gy,hinge) : gy,y1=half ? gy+gh : fminf(gy+gh,hinge);
		if(g->w && g->h && y1>y0){
			float v0=(float)g->y/ATLAS_H,dv=(float)g->h/ATLAS_H;
			quad_uv(l,0,(float)g->x/ATLAS_W,v0+(y0-gy)/gh*dv,(float)(g->x+g->w)/ATLAS_W,v0+(y1-gy)/gh*dv,
				(px+g->left)/ui_scale,hinge+(y0-hinge)*k,g->w/ui_scale,(y1-y0)*k,c,1);
		}
		px+=g->adv;
	}
}

/* cut to max pixels with an ellipsis */
void fit_text(struct ui *u,int face,const char *s,int size,float max,char *out,size_t n){
	snprintf(out,n,"%s",s);
	max*=ui_scale;
	if(measure(u,face,out,size)<=max){return;}
	size_t len=strlen(out);
	while(len>0){
		do{len--;}while(len>0 && ((unsigned char)out[len]&0xc0)==0x80);
		if(len+4>=n){continue;}
		memcpy(out+len,"\xe2\x80\xa6",4);
		if(measure(u,face,out,size)<=max){return;}
	}
}

/* icon glyph centred on (cx, cy) */
void icon(struct ui *u,struct layer *l,float cx,float cy,uint32_t cp,int size,struct col c){
	struct glyph *g=glyph(u,F_ICON,cp,phys(size));
	if(g && g->w && g->h){quad_glyph(l,g,roundf(cx*ui_scale-g->w/2.f),roundf(cy*ui_scale-g->h/2.f),c);}
}

void item(struct ui *u,int layer,int act,int arg,float x,float y,float w,float h){
	if(u->nitems<(int)(sizeof(u->items)/sizeof(*u->items))){u->items[u->nitems++]=(struct item){layer,act,arg,x,y,w,h,-1};}
}

static GLuint texture(GLint filter){
	GLuint id;
	glGenTextures(1,&id);glBindTexture(GL_TEXTURE_2D,id);
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,filter);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,filter);
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
	return id;
}

void ui_atlas_create(struct ui *u){
	u->atlas=texture(GL_NEAREST);
	glTexImage2D(GL_TEXTURE_2D,0,GL_ALPHA,ATLAS_W,ATLAS_H,0,GL_ALPHA,GL_UNSIGNED_BYTE,NULL);
}

void ui_atlas_upload(struct ui *u){
	int y0=u->dirty_y0,y1=u->dirty_y1;
	u->dirty_y0=ATLAS_H;u->dirty_y1=0;
	if(y1<=y0){return;}
	glBindTexture(GL_TEXTURE_2D,u->atlas);
	glTexSubImage2D(GL_TEXTURE_2D,0,0,y0,ATLAS_W,y1-y0,GL_ALPHA,GL_UNSIGNED_BYTE,u->pixels+(size_t)y0*ATLAS_W);
}

#ifdef YAMASHELL_HOST
static bool vc_failed(void){return glGetError()!=GL_NO_ERROR;}
#else
extern GLenum vcglError(void) __attribute__((weak));
static bool vc_failed(void){return vcglError && vcglError()!=GL_NO_ERROR;}
#endif

static void place(int n,int *page,int *cell){
	int first=PAGE_CELLS-NOTE_SLOTS;
	*page=n<first ? 0 : 1+(n-first)/PAGE_CELLS;*cell=n<first ? n : (n-first)%PAGE_CELLS;
}

void page_put(struct ui *u,int page,int cell,int dx,int size,const unsigned char *rgba){
	glBindTexture(GL_TEXTURE_2D,u->pages[page]);
	glTexSubImage2D(GL_TEXTURE_2D,0,cell_x(cell)+dx,cell_y(cell),size,size,GL_RGBA,GL_UNSIGNED_BYTE,rgba);
}

bool icon_cell(struct ui *u,struct app *a,int *page,int *cell){
	bool given=!a->slot;
	if(given){
		place(u->ncells,page,cell);
		if(*page>=PAGES){return false;}
		a->slot=++u->ncells;
	}
	place(a->slot-1,page,cell);
	if(given && u->pages[*page]){page_put(u,*page,*cell,0,phys(ICON),a->icon);}
	return true;
}

bool page_ready(struct ui *u,int page){
	GLuint *g=&u->pages[page];uint32_t now=milliseconds();
	if(*g){return true;}
	if(u->page_retry && now-u->page_retry<250){return false;}
	vc_failed();
	*g=texture(GL_NEAREST);
	glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,ATLAS_W,PAGE_H,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
	if(vc_failed()){glDeleteTextures(1,g);*g=0;u->page_retry=now|1;return false;}
	u->page_retry=0;
	for(int i=0;i<u->napps;i++){
		struct app *a=&u->apps[i];int p,c;
		if(!a->slot || !a->icon){continue;}
		place(a->slot-1,&p,&c);
		if(p==page){page_put(u,p,c,0,phys(ICON),a->icon);}
	}
	return true;
}

static bool emoji_ready(struct ui *u){
	uint32_t now=milliseconds();
	if(u->emoji){
		/* one upload a frame, however many changed */
		if(u->emo_y1>u->emo_y0){
			glBindTexture(GL_TEXTURE_2D,u->emoji);
			glTexSubImage2D(GL_TEXTURE_2D,0,0,u->emo_y0,EMO_W,u->emo_y1-u->emo_y0,GL_RGBA,GL_UNSIGNED_BYTE,u->emo_px+(size_t)u->emo_y0*EMO_W*4);
			u->emo_y0=EMO_H;u->emo_y1=0;
		}
		return true;
	}
	if(u->emo_retry && now-u->emo_retry<250){return false;}
	if(!u->emo_px && !(u->emo_px=calloc(EMO_W*EMO_H,4))){return false;}
	for(int i=0;i<EMO_SLOTS;i++){if(u->emo[i].e.rgba){emo_put(u,i);}}
	vc_failed();
	u->emoji=texture(GL_NEAREST);
	glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,EMO_W,EMO_H,0,GL_RGBA,GL_UNSIGNED_BYTE,u->emo_px);
	if(vc_failed()){emo_drop(u);u->emo_retry=now|1;return false;}
	u->emo_retry=0;u->emo_y0=EMO_H;u->emo_y1=0;
	return true;
}

void pages_trim(struct ui *u){
	for(int i=1;i<PAGES;i++){if(u->pages[i]){glDeleteTextures(1,&u->pages[i]);u->pages[i]=0;}}
}

void pages_drop(struct ui *u){
	for(int i=0;i<PAGES;i++){if(u->pages[i]){glDeleteTextures(1,&u->pages[i]);u->pages[i]=0;}}
	memset(u->nicons,0,sizeof(u->nicons));
	emo_drop(u);
}

static void frost(struct ui *u,const unsigned char *rgb){
	int fw=screen_w/4,fh=screen_h/4;
	float *a=calloc((size_t)fw*fh*3,sizeof(float)),*b=calloc((size_t)fw*fh*3,sizeof(float));
	unsigned char *px=malloc((size_t)fw*fh*3);
	if(!a || !b || !px){free(a);free(b);free(px);return;}
	for(int y=0;y<fh;y++){for(int x=0;x<fw;x++){for(int c=0;c<3;c++){
		float sum=0;
		for(int j=0;j<4;j++){for(int i=0;i<4;i++){sum+=rgb ? rgb[((size_t)(y*4+j)*screen_w+x*4+i)*3+c] : (c==0 ? 24 : c==1 ? 28 : 40);}}
		a[((size_t)y*fw+x)*3+c]=sum/16;
	}}}
	for(int pass=0;pass<2;pass++){
		for(int y=0;y<fh;y++){for(int x=0;x<fw;x++){for(int c=0;c<3;c++){
			float sum=0;for(int k=-3;k<=3;k++){int xx=x+k<0 ? 0 : x+k>=fw ? fw-1 : x+k;sum+=a[((size_t)y*fw+xx)*3+c];}
			b[((size_t)y*fw+x)*3+c]=sum/7;
		}}}
		for(int y=0;y<fh;y++){for(int x=0;x<fw;x++){for(int c=0;c<3;c++){
			float sum=0;for(int k=-3;k<=3;k++){int yy=y+k<0 ? 0 : y+k>=fh ? fh-1 : y+k;sum+=b[((size_t)yy*fw+x)*3+c];}
			a[((size_t)y*fw+x)*3+c]=sum/7;
		}}}
	}
	for(int i=0;i<fw*fh;i++){
		float r=a[i*3],g=a[i*3+1],bl=a[i*3+2],l=.3f*r+.59f*g+.11f*bl;
		r=(l+(r-l)*.8f)*.3f;g=(l+(g-l)*.8f)*.3f;bl=(l+(bl-l)*.8f)*.3f+4;
		px[i*3]=(unsigned char)fminf(r,255);px[i*3+1]=(unsigned char)fminf(g,255);px[i*3+2]=(unsigned char)fminf(bl,255);
	}
	free(u->frost_px);u->frost_px=px;
	free(a);free(b);
}

void wallpaper_upload(struct ui *u){
	if(u->frost_px){
		if(u->frost){glDeleteTextures(1,&u->frost);}
		u->frost=texture(GL_LINEAR);
		glPixelStorei(GL_UNPACK_ALIGNMENT,1);
		glTexImage2D(GL_TEXTURE_2D,0,GL_RGB,screen_w/4,screen_h/4,0,GL_RGB,GL_UNSIGNED_BYTE,u->frost_px);
	}
	if(u->wall_px){
		if(u->wall){glDeleteTextures(1,&u->wall);}
		u->wall=texture(GL_NEAREST);
		glPixelStorei(GL_UNPACK_ALIGNMENT,2);
		glTexImage2D(GL_TEXTURE_2D,0,GL_RGB,screen_w,screen_h,0,GL_RGB,GL_UNSIGNED_SHORT_5_6_5,u->wall_px);
	}
	glPixelStorei(GL_UNPACK_ALIGNMENT,4);
}

/* wallpaper: RGB565 texture */
void wallpaper(struct ui *u){
	char path[300];unsigned char *rgb=NULL;
	if(!config_get("wallpaper",path,sizeof(path)) || !(rgb=image_load(path,screen_w,screen_h))){
		snprintf(path,sizeof(path),"%s",wallpaper_default());
		rgb=image_load(path,screen_w,screen_h);
	}
	uint16_t *px=calloc((size_t)screen_w*screen_h,2);
	if(!px){free(rgb);return;}
	frost(u,rgb);
	if(rgb){
		for(int i=0;i<screen_w*screen_h;i++){const unsigned char *p=rgb+(size_t)i*3;px[i]=(uint16_t)((p[0]>>3)<<11|(p[1]>>2)<<5|(p[2]>>3));}
		free(rgb);
	}
	else{
		fprintf(stderr,"yamashell: no wallpaper %s, plain background\n",path);
		for(int i=0;i<screen_w*screen_h;i++){px[i]=0x18e5;}
	}
	free(u->wall_px);u->wall_px=px;
	wallpaper_upload(u);
}

/* drawing */
/* base is a client array, or NULL for offsets into the bound VBO */
static void attribs(const struct vtx *base){
	uintptr_t p=(uintptr_t)base;
	glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,sizeof(struct vtx),(const void *)(p+offsetof(struct vtx,x)));
	glVertexAttribPointer(1,2,GL_FLOAT,GL_FALSE,sizeof(struct vtx),(const void *)(p+offsetof(struct vtx,u)));
	glVertexAttribPointer(2,4,GL_FLOAT,GL_FALSE,sizeof(struct vtx),(const void *)(p+offsetof(struct vtx,r)));
	glVertexAttribPointer(3,4,GL_FLOAT,GL_FALSE,sizeof(struct vtx),(const void *)(p+offsetof(struct vtx,hw)));
}

void layer_boxes(struct layer *l){
	for(int i=0;i<l->nr;i++){
		struct run *r=&l->r[i];int end=i+1<l->nr ? r[1].start : l->n;
		r->x0=r->y0=1e9f;r->x1=r->y1=-1e9f;
		for(int k=r->start;k<end;k++){
			const struct vtx *v=&l->v[k];
			r->x0=fminf(r->x0,v->x);r->y0=fminf(r->y0,v->y);r->x1=fmaxf(r->x1,v->x);r->y1=fmaxf(r->y1,v->y);
		}
	}
}

static void draw_run(struct ui *u,const struct layer *l,int i,int n){
	const struct run *r=&l->r[i];
	if(r->tex==TEX_EMOJI ? !emoji_ready(u) : r->tex>0 && !page_ready(u,r->tex-1)){return;}
	glBindTexture(GL_TEXTURE_2D,r->tex==TEX_EMOJI ? u->emoji : r->tex>0 ? u->pages[r->tex-1] : u->atlas);
	glDrawArrays(GL_TRIANGLES,r->start,(i+1<l->nr ? r[1].start : n)-r->start);
}

void draw_layer(struct ui *u,int l,float x,float y){
	struct layer *ly=&u->layers[l];
	if(!ly->drawn){return;}
	glUniform2f(u->off,x,y);
	glBindBuffer(GL_ARRAY_BUFFER,ly->vbo);
	attribs(NULL);
	for(int i=0;i<ly->nr;i++){
		const struct run *r=&ly->r[i];
		if(r->x1+x>0 && r->y1+y>0 && r->x0+x<ui_w && r->y0+y<ui_h){draw_run(u,ly,i,ly->drawn);}
	}
	glBindBuffer(GL_ARRAY_BUFFER,0);
}

void draw_dynamic(struct ui *u,struct layer *l){
	if(!l->n){return;}
	glUniform2f(u->off,0,0);
	if(!l->vbo){glGenBuffers(1,&l->vbo);}
	glBindBuffer(GL_ARRAY_BUFFER,l->vbo);
	glBufferData(GL_ARRAY_BUFFER,sizeof(*l->v)*l->n,l->v,GL_STREAM_DRAW);
	attribs(NULL);
	for(int i=0;i<l->nr;i++){draw_run(u,l,i,l->n);}
	glBindBuffer(GL_ARRAY_BUFFER,0);
}

void begin(struct server *s){
	struct ui *u=s->ui;
	glUseProgram(u->program);
	glEnableVertexAttribArray(2);glEnableVertexAttribArray(3);
}

void end(struct server *s){
	glDisableVertexAttribArray(2);glDisableVertexAttribArray(3);
	glUseProgram(s->program);
}

void layer_free(struct layer *l){
	if(l->vbo){glDeleteBuffers(1,&l->vbo);}
	free(l->v);free(l->r);
}
