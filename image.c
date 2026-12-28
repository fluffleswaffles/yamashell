// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <math.h>
#include <png.h>
#include <jpeglib.h>
#include "image.h"

struct jpeg_fail{struct jpeg_error_mgr mgr;jmp_buf jump;};
static void jpeg_fail(j_common_ptr c){longjmp(((struct jpeg_fail *)c->err)->jump,1);}

/* the exif orientation, 1 upright */
static int orientation(jpeg_saved_marker_ptr m){
	for(;m;m=m->next){
		const unsigned char *p=m->data;unsigned n=m->data_length;
		if(m->marker!=JPEG_APP0+1 || n<14 || memcmp(p,"Exif\0",6)){continue;}
		p+=6;n-=6;
		bool le=p[0]=='I';
		#define U16(o) (unsigned)(le ? p[o]|p[(o)+1]<<8 : p[o]<<8|p[(o)+1])
		unsigned at=le ? p[4]|p[5]<<8 : p[6]<<8|p[7];
		if(at+2>n){return 1;}
		unsigned k=U16(at);
		for(at+=2;k-- && at+12<=n;at+=12){if(U16(at)==0x112){return (int)U16(at+8);}}
		#undef U16
	}
	return 1;
}

/* 3, 6 and 8 are turned cameras, the mirrored ones show as they are */
static unsigned char *upright(unsigned char *rgb,int *w,int *h,int how){
	if(how!=3 && how!=6 && how!=8){return rgb;}
	int sw=*w,sh=*h,dw=how==3 ? sw : sh,dh=how==3 ? sh : sw;
	unsigned char *out=malloc((size_t)dw*dh*3);
	if(!out){return rgb;}
	for(int y=0;y<dh;y++){for(int x=0;x<dw;x++){
		int sx=how==3 ? sw-1-x : how==6 ? y : sw-1-y,sy=how==3 ? sh-1-y : how==6 ? sh-1-x : x;
		memcpy(out+((size_t)y*dw+x)*3,rgb+((size_t)sy*sw+sx)*3,3);
	}}
	free(rgb);*w=dw;*h=dh;
	return out;
}

static unsigned shrink(unsigned w,unsigned h,unsigned want_w,unsigned want_h){
	unsigned d=1;
	while(d<8 && w/(d*2)>=want_w && h/(d*2)>=want_h){d*=2;}
	return d;
}

static unsigned char *load_jpeg(FILE *f,int *w,int *h,int want_w,int want_h,int *fw,int *fh){
	struct jpeg_decompress_struct c;struct jpeg_fail e;unsigned char *volatile rgb=NULL;
	c.err=jpeg_std_error(&e.mgr);e.mgr.error_exit=jpeg_fail;
	if(setjmp(e.jump)){jpeg_destroy_decompress(&c);free(rgb);return NULL;}
	jpeg_create_decompress(&c);jpeg_stdio_src(&c,f);jpeg_save_markers(&c,JPEG_APP0+1,0xffff);jpeg_read_header(&c,TRUE);
	int how=orientation(c.marker_list);
	bool side=how>=5 && how<=8;
	*fw=(int)(side ? c.image_height : c.image_width);*fh=(int)(side ? c.image_width : c.image_height);
	/* DCT scaling decodes  straight at about the wanted size */
	c.scale_num=1;c.scale_denom=shrink(c.image_width,c.image_height,(unsigned)(side ? want_h : want_w),(unsigned)(side ? want_w : want_h));
	c.out_color_space=JCS_RGB;
	jpeg_start_decompress(&c);
	*w=(int)c.output_width;*h=(int)c.output_height;
	rgb=malloc((size_t)*w**h*3);
	if(!rgb){jpeg_destroy_decompress(&c);return NULL;}
	while(c.output_scanline<c.output_height){JSAMPROW row=rgb+(size_t)c.output_scanline**w*3;jpeg_read_scanlines(&c,&row,1);}
	jpeg_finish_decompress(&c);jpeg_destroy_decompress(&c);
	return upright(rgb,w,h,how);
}

static unsigned char *load_png(FILE *f,int *w,int *h){
	png_image img={.version=PNG_IMAGE_VERSION};
	if(!png_image_begin_read_from_stdio(&img,f)){return NULL;}
	img.format=PNG_FORMAT_RGB;
	unsigned char *rgb=malloc(PNG_IMAGE_SIZE(img));
	if(!rgb || !png_image_finish_read(&img,NULL,rgb,0,NULL)){free(rgb);png_image_free(&img);return NULL;}
	*w=(int)img.width;*h=(int)img.height;
	return rgb;
}

unsigned char *image_read(const char *path,int want_w,int want_h,int *w,int *h,int *fw,int *fh){
	FILE *f=fopen(path,"rb");
	unsigned char magic[4]={0},*rgb=NULL;*w=*h=*fw=*fh=0;
	if(f && fread(magic,1,4,f)==4){
		rewind(f);
		rgb=magic[0]==0xff && magic[1]==0xd8 ? load_jpeg(f,w,h,want_w,want_h,fw,fh) : magic[0]==0x89 && magic[1]=='P' ? load_png(f,w,h) : NULL;
		if(!*fw){*fw=*w;*fh=*h;}
	}
	if(f){fclose(f);}
	return rgb;
}

unsigned char *image_load(const char *path,int ww,int wh){
	int w,h,fw,fh;unsigned char *rgb=image_read(path,ww,wh,&w,&h,&fw,&fh),*out;
	if(!rgb || !(out=malloc((size_t)ww*wh*3))){free(rgb);return NULL;}
	float s=fmaxf((float)ww/w,(float)wh/h),ox=(w*s-ww)/2,oy=(h*s-wh)/2;
	for(int y=0;y<wh;y++){
		int sy=(int)((y+oy)/s);if(sy>=h){sy=h-1;}
		for(int x=0;x<ww;x++){
			int sx=(int)((x+ox)/s);if(sx>=w){sx=w-1;}
			const unsigned char *p=rgb+((size_t)sy*w+sx)*3;unsigned char *d=out+((size_t)y*ww+x)*3;
			d[0]=p[0];d[1]=p[1];d[2]=p[2];
		}
	}
	free(rgb);
	return out;
}

const char *wallpaper_default(void){
	const char *p=getenv("YAMASHELL_WALLPAPER");
	return p && *p ? p : "/usr/share/yamashell/wallpaper.jpg";
}
