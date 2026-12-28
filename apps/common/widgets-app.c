// SPDX-License-Identifier: GPL-2.0-only
#include "app.h"

void ry_fill(float x,float y,float w,float h,float rad,uint32_t top,uint32_t bottom,float a){fill(x,y,w,h,rad,top,bottom,a);}
float ry_text(int face,float x,float y,const char *s,int size,uint32_t c,float a,int align){return text(face,x,y,s,size,c,a,align);}
void ry_icon(float cx,float cy,uint32_t cp,int size,uint32_t c,float a){icon(cx,cy,cp,size,c,a);}
void ry_scissor(float x0,float y0,float x1,float y1){clip(x0,y0,x1,y1);}
float ry_width(void){return app_w;}
float ry_height(void){return app_h;}
uint32_t ry_ms(void){return app_ms();}
void ry_picture(float x,float y,int pw,int ph,const unsigned char *px,float rad,float a){if(rad<0){bitmap(x,y,pw,ph,px,a);}else{picture(x,y,pw,ph,px,rad,a);}}
void ry_veil(float x,float y,float w,float h,float rad,float a0,float a1){if(rad<=0){shade(x,y,w,h,a0,a1);}else{fill(x,y,w,h,rad,0,0,(a0+a1)/2);}}
