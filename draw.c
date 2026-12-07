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
	FT_Face f=u->face[face];
	if(!f){f=u->face[F_TEXT];}
	if(!f){return NULL;}
	if(u->nglyphs==(int)(sizeof(u->glyphs)/sizeof(*u->glyphs))){u->glyphs_full=true;return NULL;}
	FT_Set_Pixel_Sizes(f,0,size);
	if(FT_Load_Char(f,cp,FT_LOAD_RENDER|FT_LOAD_TARGET_LIGHT)){return NULL;}
	FT_GlyphSlot g=f->glyph;FT_Bitmap *b=&g->bitmap;
	int w=(int)b->width,h=(int)b->rows;
	if(u->ax+w+1>ATLAS_W){u->ax=0;u->ay+=u->arow+1;u->arow=0;}
	if(u->ay+h+1>GLYPHS_H){u->glyphs_full=true;return NULL;}
	int idx=u->nglyphs++;
	struct glyph *gl=&u->glyphs[idx];
	*gl=(struct glyph){cp,face,size,u->ax,u->ay,w,h,g->bitmap_left,g->bitmap_top,(int)((g->advance.x+32)>>6)};
	u->glyph_map[slot]=(int16_t)idx;
	for(int y=0;y<h;y++){for(int x=0;x<w;x++){
		unsigned char *d=u->pixels+((size_t)(u->ay+y)*ATLAS_W+u->ax+x)*4;
		d[0]=d[1]=d[2]=255;d[3]=b->buffer[y*b->pitch+x];
	}}
	dirty_rows(u,u->ay,u->ay+h);
	u->ax+=w+1;if(h>u->arow){u->arow=h;}
	return gl;
}

void ui_glyphs_reset(struct ui *u){
	memset(u->glyph_map,-1,sizeof(u->glyph_map));
	u->nglyphs=0;u->ax=u->ay=u->arow=0;u->glyphs_full=false;
	memset(u->pixels,0,(size_t)ATLAS_W*GLYPHS_H*4);
	dirty_rows(u,0,GLYPHS_H);
}

void ui_atlas_reset(struct ui *u){
	ui_glyphs_reset(u);
	memset(u->nicons,0,sizeof(u->nicons));
	memset(u->pixels,0,(size_t)ATLAS_W*ATLAS_H*4);
	dirty_rows(u,0,ATLAS_H);
}

/* geometry */
static void push(struct layer *l,struct vtx v){
	if(l->n==l->cap){l->cap=l->cap ? l->cap*2 : 256;l->v=realloc(l->v,sizeof(*l->v)*l->cap);if(!l->v){abort();}}
	l->v[l->n++]=v;
}

void rect(struct layer *l,float x,float y,float w,float h,float rad,struct col a,struct col b){
	float hw=w/2,hh=h/2;
	struct vtx tl={x,y,-hw,-hh,a.r,a.g,a.b,a.a,hw,hh,rad,0},tr={x+w,y,hw,-hh,a.r,a.g,a.b,a.a,hw,hh,rad,0};
	struct vtx bl={x,y+h,-hw,hh,b.r,b.g,b.b,b.a,hw,hh,rad,0},br={x+w,y+h,hw,hh,b.r,b.g,b.b,b.a,hw,hh,rad,0};
	push(l,tl);push(l,tr);push(l,bl);push(l,tr);push(l,br);push(l,bl);
}

/* mode 1 = atlas alpha tinted by c (text), 2 = atlas colour faded by c.a (icons) */
static void quad_uv(struct layer *l,float u0,float v0,float u1,float v1,float x,float y,float w,float h,struct col c,float mode){
	struct vtx tl={x,y,u0,v0,c.r,c.g,c.b,c.a,0,0,0,mode},tr={x+w,y,u1,v0,c.r,c.g,c.b,c.a,0,0,0,mode};
	struct vtx bl={x,y+h,u0,v1,c.r,c.g,c.b,c.a,0,0,0,mode},br={x+w,y+h,u1,v1,c.r,c.g,c.b,c.a,0,0,0,mode};
	push(l,tl);push(l,tr);push(l,bl);push(l,tr);push(l,br);push(l,bl);
}

void quad_atlas(struct layer *l,int ax,int ay,int aw,int ah,float x,float y,float w,float h,struct col c,float mode){
	quad_uv(l,(float)ax/ATLAS_W,(float)ay/ATLAS_H,(float)(ax+aw)/ATLAS_W,(float)(ay+ah)/ATLAS_H,x,y,w,h,c,mode);
}

void quad_pixels(struct layer *l,int ax,int ay,int aw,int ah,float x,float y,struct col c,float mode){
	quad_atlas(l,ax,ay,aw,ah,roundf(x*ui_scale)/ui_scale,roundf(y*ui_scale)/ui_scale,aw/ui_scale,ah/ui_scale,c,mode);
}

static void quad_glyph(struct layer *l,struct glyph *g,float px,float py,struct col c){quad_atlas(l,g->x,g->y,g->w,g->h,px/ui_scale,py/ui_scale,g->w/ui_scale,g->h/ui_scale,c,1);}
static float measure(struct ui *u,int face,const char *s,int size){
	float w=0;int ps=phys(size);
	while(*s){struct glyph *g=glyph(u,face,utf8(&s),ps);if(g){w+=g->adv;}}
	return w;
}

float text_width(struct ui *u,int face,const char *s,int size){return measure(u,face,s,size)/ui_scale;}

/* align: 0 left, 1 centre, 2 right; y is the baseline */
float text(struct ui *u,struct layer *l,int face,float x,float y,const char *s,int size,struct col c,int align){
	float w=measure(u,face,s,size);int ps=phys(size);
	float px=roundf(x*ui_scale-(align==1 ? w/2 : align==2 ? w : 0)),py=roundf(y*ui_scale);
	while(*s){
		struct glyph *g=glyph(u,face,utf8(&s),ps);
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
			quad_uv(l,(float)g->x/ATLAS_W,v0+(y0-gy)/gh*dv,(float)(g->x+g->w)/ATLAS_W,v0+(y1-gy)/gh*dv,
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
	if(u->frost){glDeleteTextures(1,&u->frost);}
	glGenTextures(1,&u->frost);glBindTexture(GL_TEXTURE_2D,u->frost);
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
	glPixelStorei(GL_UNPACK_ALIGNMENT,1);
	glTexImage2D(GL_TEXTURE_2D,0,GL_RGB,fw,fh,0,GL_RGB,GL_UNSIGNED_BYTE,px);
	glPixelStorei(GL_UNPACK_ALIGNMENT,4);
	free(a);free(b);free(px);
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
	if(u->wall){glDeleteTextures(1,&u->wall);}
	glGenTextures(1,&u->wall);glBindTexture(GL_TEXTURE_2D,u->wall);
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
	glPixelStorei(GL_UNPACK_ALIGNMENT,2);
	glTexImage2D(GL_TEXTURE_2D,0,GL_RGB,screen_w,screen_h,0,GL_RGB,GL_UNSIGNED_SHORT_5_6_5,px);
	glPixelStorei(GL_UNPACK_ALIGNMENT,4);
	free(px);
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

void draw_layer(struct ui *u,int l,float x,float y){
	struct layer *ly=&u->layers[l];
	if(!ly->drawn){return;}
	glUniform2f(u->off,x,y);
	glBindBuffer(GL_ARRAY_BUFFER,ly->vbo);
	attribs(NULL);
	glDrawArrays(GL_TRIANGLES,0,ly->drawn);
	glBindBuffer(GL_ARRAY_BUFFER,0);
}

void draw_dynamic(struct ui *u,struct layer *l){
	if(!l->n){return;}
	glUniform2f(u->off,0,0);
	if(!l->vbo){glGenBuffers(1,&l->vbo);}
	glBindBuffer(GL_ARRAY_BUFFER,l->vbo);
	glBufferData(GL_ARRAY_BUFFER,sizeof(*l->v)*l->n,l->v,GL_STREAM_DRAW);
	attribs(NULL);
	glDrawArrays(GL_TRIANGLES,0,l->n);
	glBindBuffer(GL_ARRAY_BUFFER,0);
}

void begin(struct server *s){
	struct ui *u=s->ui;
	glUseProgram(u->program);
	glEnableVertexAttribArray(2);glEnableVertexAttribArray(3);
	glBindTexture(GL_TEXTURE_2D,u->atlas);
}

void end(struct server *s){
	glDisableVertexAttribArray(2);glDisableVertexAttribArray(3);
	glUseProgram(s->program);
}