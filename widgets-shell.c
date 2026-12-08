// SPDX-License-Identifier: GPL-2.0-only
/* the shared widgets (apps/common/widgets.c) drawn into a shell layer, the one ry_target picked */
#include "ui.h"

static struct ui *ru;
static struct layer *rl;

void ry_target(struct ui *u,struct layer *l){ru=u;rl=l;}
void ry_fill(float x,float y,float w,float h,float rad,uint32_t top,uint32_t bottom,float a){
	if(w>0 && h>0 && a>0){rect(rl,x,y,w,h,fminf(rad,fminf(w,h)/2),rgb(top,a),rgb(bottom,a));}
}
float ry_text(int face,float x,float y,const char *s,int size,uint32_t c,float a,int align){
	return a>0 ? text(ru,rl,face,x,y,s,size,rgb(c,a),align) : text_width(ru,face,s,size);
}
void ry_veil(float x,float y,float w,float h,float rad,float a0,float a1){
	if(w>0 && h>0){rect(rl,x,y,w,h,fminf(rad,fminf(w,h)/2),(struct col){0,0,0,a0},(struct col){0,0,0,a1});}
}
void ry_icon(float cx,float cy,uint32_t cp,int size,uint32_t c,float a){if(a>0){icon(ru,rl,cx,cy,cp,size,rgb(c,a));}}
void ry_scissor(float x0,float y0,float x1,float y1){(void)x0;(void)y0;(void)x1;(void)y1;}
void ry_picture(float x,float y,int pw,int ph,const unsigned char *px,float rad,float a){(void)x;(void)y;(void)pw;(void)ph;(void)px;(void)rad;(void)a;}
float ry_width(void){return ui_w;}
float ry_height(void){return ui_h;}
uint32_t ry_ms(void){return milliseconds();}
