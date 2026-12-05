// SPDX-License-Identifier: GPL-2.0-only
/* each frame is decoded a scanline at a time into the sums: ~8 bytes a pixel, no frame kept whole */
#include <math.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <jpeglib.h>
#include "merge.h"

#define SEARCH 24
#define WMAX 16
#ifndef SHARP
#define SHARP 2
#endif
#ifndef LO
#define LO 2.5f
#endif
#ifndef HI
#define HI 6.f
#endif

struct err{struct jpeg_error_mgr pub;jmp_buf jump;};
static void fail(j_common_ptr c){longjmp(((struct err *)c->err)->jump,1);}

static uint8_t *quarter(const char *path,int *w,int *h){
	FILE *f=fopen(path,"rb");if(!f){return NULL;}
	struct jpeg_decompress_struct d;struct err e;uint8_t *y=NULL,*row=NULL;
	d.err=jpeg_std_error(&e.pub);e.pub.error_exit=fail;
	if(setjmp(e.jump)){jpeg_destroy_decompress(&d);fclose(f);free(y);free(row);return NULL;}
	jpeg_create_decompress(&d);jpeg_stdio_src(&d,f);jpeg_read_header(&d,TRUE);
	d.scale_num=1;d.scale_denom=4;d.out_color_space=JCS_GRAYSCALE;jpeg_start_decompress(&d);
	*w=d.output_width;*h=d.output_height;y=malloc((size_t)*w**h);
	while(y && d.output_scanline<d.output_height){JSAMPROW r=y+(size_t)d.output_scanline**w;jpeg_read_scanlines(&d,&r,1);}
	jpeg_finish_decompress(&d);jpeg_destroy_decompress(&d);fclose(f);return y;
}

static double sad(const uint8_t *a,const uint8_t *b,int w,int h,int sx,int sy,int step){
	uint64_t s=0,n=0;int m=SEARCH*2;
	for(int y=m;y<h-m;y+=step){const uint8_t *ra=a+(size_t)y*w,*rb=b+(size_t)(y+sy)*w+sx;for(int x=m;x<w-m;x+=step){s+=abs(ra[x]-rb[x]);n++;}}
	return n ? (double)s/n : 1e9;
}

static void align(const uint8_t *a,const uint8_t *b,int w,int h,float *fx,float *fy){
	int bx=0,by=0;double best=1e18;
	for(int sy=-SEARCH;sy<=SEARCH;sy+=2){for(int sx=-SEARCH;sx<=SEARCH;sx+=2){double s=sad(a,b,w,h,sx,sy,4);if(s<best){best=s;bx=sx;by=sy;}}}
	int cx=bx,cy=by;best=1e18;
	for(int sy=cy-2;sy<=cy+2;sy++){for(int sx=cx-2;sx<=cx+2;sx++){
		if(abs(sx)>SEARCH || abs(sy)>SEARCH){continue;}
		double s=sad(a,b,w,h,sx,sy,2);if(s<best){best=s;bx=sx;by=sy;}
	}}
	double c=best,l,r,u,d;float ox=0,oy=0;
	if(abs(bx)<SEARCH){l=sad(a,b,w,h,bx-1,by,2);r=sad(a,b,w,h,bx+1,by,2);if(l+r-2*c>1e-9){ox=(float)((l-r)/(2*(l+r-2*c)));}}
	if(abs(by)<SEARCH){u=sad(a,b,w,h,bx,by-1,2);d=sad(a,b,w,h,bx,by+1,2);if(u+d-2*c>1e-9){oy=(float)((u-d)/(2*(u+d-2*c)));}}
	*fx=bx+fmaxf(-.5f,fminf(.5f,ox));*fy=by+fmaxf(-.5f,fminf(.5f,oy));
}


static float noise(const uint8_t *y,int w,int h,int st){
	static uint32_t hist[256];memset(hist,0,sizeof(hist));uint32_t n=0;
	for(int r=h/8;r<h-h/8;r+=3){const uint8_t *p=y+(size_t)r*w*st;for(int x=w/8;x<w-w/8;x+=3){hist[abs(p[(x+1)*st]-p[x*st])]++;n++;}}
	uint32_t c=0;int m=0;while(m<255 && (c+=hist[m])<n/2){m++;}
	return fmaxf(1.5f,fminf(20,1.4826f*m/1.41f));
}

struct frame{struct jpeg_decompress_struct d;struct err e;FILE *f;};

static bool open_frame(struct frame *fr,const char *path,bool markers){
	fr->f=fopen(path,"rb");if(!fr->f){return false;}
	fr->d.err=jpeg_std_error(&fr->e.pub);fr->e.pub.error_exit=fail;
	jpeg_create_decompress(&fr->d);jpeg_stdio_src(&fr->d,fr->f);
	if(markers){jpeg_save_markers(&fr->d,JPEG_APP0+1,0xffff);}
	jpeg_read_header(&fr->d,TRUE);fr->d.out_color_space=JCS_RGB;jpeg_start_decompress(&fr->d);
	return true;
}
static void close_frame(struct frame *fr){jpeg_destroy_decompress(&fr->d);if(fr->f){fclose(fr->f);}fr->f=NULL;}

struct merge{int w,h;float lo,hi;uint16_t *sum;uint8_t *wsum,*ref,*row,*exif;unsigned nexif;};

static bool first_frame(struct merge *m,const char *path){
	struct frame fr;memset(&fr,0,sizeof(fr));
	if(setjmp(fr.e.jump)){close_frame(&fr);return false;}
	if(!open_frame(&fr,path,true)){return false;}
	m->w=fr.d.output_width;m->h=fr.d.output_height;size_t px=(size_t)m->w*m->h;
	m->sum=calloc(px*3,sizeof(*m->sum));m->wsum=calloc(px,1);m->ref=malloc(px*3);m->row=malloc((size_t)m->w*3);
	if(!m->sum || !m->wsum || !m->ref || !m->row){close_frame(&fr);return false;}
	while(fr.d.output_scanline<fr.d.output_height){
		int y=fr.d.output_scanline;JSAMPROW rr=m->row;jpeg_read_scanlines(&fr.d,&rr,1);
		for(int x=0;x<m->w;x++){const uint8_t *p=m->row+3*x;size_t i=(size_t)y*m->w+x;memcpy(m->ref+3*i,p,3);m->wsum[i]=WMAX;for(int ch=0;ch<3;ch++){m->sum[3*i+ch]=(uint16_t)(p[ch]*WMAX);}}
	}
	for(jpeg_saved_marker_ptr k=fr.d.marker_list;k;k=k->next){
		if(k->marker==JPEG_APP0+1 && !m->exif && (m->exif=malloc(k->data_length))){memcpy(m->exif,k->data,k->data_length);m->nexif=k->data_length;}
	}
	jpeg_finish_decompress(&fr.d);close_frame(&fr);
	float sigma=noise(m->ref+1,m->w,m->h,3);
	if(getenv("MERGE_DEBUG")){fprintf(stderr,"merge: noise sigma %.2f\n",sigma);}
	m->lo=LO*sigma*1.41f;m->hi=HI*sigma*1.41f;
	return true;
}

static bool add_frame(struct merge *m,const char *path,int dx,int dy){
	struct frame fr;memset(&fr,0,sizeof(fr));
	if(setjmp(fr.e.jump)){close_frame(&fr);return false;}
	if(!open_frame(&fr,path,false)){return false;}
	if((int)fr.d.output_width!=m->w || (int)fr.d.output_height!=m->h){close_frame(&fr);return false;}
	int w=m->w,h=m->h;float lo=m->lo,hi=m->hi;
	while(fr.d.output_scanline<fr.d.output_height){
		int sy=fr.d.output_scanline;JSAMPROW rr=m->row;jpeg_read_scanlines(&fr.d,&rr,1);
		int y=sy-dy;if(y<0 || y>=h){continue;}
		for(int x=0;x<w;x++){
			int sx=x+dx;if(sx<0 || sx>=w){continue;}
			const uint8_t *p=m->row+3*sx;size_t i=(size_t)y*w+x;
			const uint8_t *q=m->ref+3*i;int d=abs(p[0]-q[0]),e=abs(p[1]-q[1]),g=abs(p[2]-q[2]);if(e>d){d=e;}if(g>d){d=g;}
			int wt=d<=lo ? WMAX : d>=hi ? 0 : (int)lroundf(WMAX*(hi-d)/(hi-lo));
			if(!wt){continue;}
			m->wsum[i]+=(uint8_t)wt;for(int ch=0;ch<3;ch++){m->sum[3*i+ch]+=(uint16_t)(p[ch]*wt);}
		}
	}
	jpeg_finish_decompress(&fr.d);close_frame(&fr);
	return true;
}

static bool write_out(struct merge *m,const char *out,int quality){
	struct jpeg_compress_struct c;struct err ce;int w=m->w,h=m->h;
	uint8_t *ring=malloc((size_t)w*3*3),*outrow=malloc((size_t)w*3);FILE *of=fopen(out,"wb");
	if(!ring || !outrow || !of){free(ring);free(outrow);if(of){fclose(of);}return false;}
	c.err=jpeg_std_error(&ce.pub);ce.pub.error_exit=fail;
	jpeg_create_compress(&c);
	if(setjmp(ce.jump)){jpeg_destroy_compress(&c);fclose(of);free(ring);free(outrow);return false;}
	jpeg_stdio_dest(&c,of);
	c.image_width=w;c.image_height=h;c.input_components=3;c.in_color_space=JCS_RGB;
	jpeg_set_defaults(&c);jpeg_set_quality(&c,quality,TRUE);c.optimize_coding=TRUE;
	c.comp_info[0].h_samp_factor=c.comp_info[0].v_samp_factor=1;
	jpeg_start_compress(&c,TRUE);
	if(m->exif){jpeg_write_marker(&c,JPEG_APP0+1,m->exif,m->nexif);}
	for(int y=-1;y<h;y++){
		if(y+1<h){
			uint8_t *mr=ring+(size_t)((y+1)%3)*w*3;
			for(size_t i=(size_t)(y+1)*w,x=0;x<(size_t)w;x++,i++){unsigned ws=m->wsum[i];for(int ch=0;ch<3;ch++){mr[3*x+ch]=(uint8_t)((m->sum[3*i+ch]+ws/2)/ws);}}
		}
		if(y<0){continue;}
		const uint8_t *a=ring+(size_t)((y>0 ? y-1 : y)%3)*w*3,*b=ring+(size_t)(y%3)*w*3,*cc=ring+(size_t)((y+1<h ? y+1 : y)%3)*w*3;
		for(int x=0;x<w;x++){
			int l=x>0 ? x-1 : x,rr=x+1<w ? x+1 : x;
			for(int ch=0;ch<3;ch++){
				int box=a[3*l+ch]+a[3*x+ch]+a[3*rr+ch]+b[3*l+ch]+b[3*x+ch]+b[3*rr+ch]+cc[3*l+ch]+cc[3*x+ch]+cc[3*rr+ch];
				int mv=b[3*x+ch],v=mv+(SHARP*(9*mv-box)+45)/90;
				outrow[3*x+ch]=(uint8_t)(v<0 ? 0 : v>255 ? 255 : v);
			}
		}
		JSAMPROW orow=outrow;jpeg_write_scanlines(&c,&orow,1);
	}
	jpeg_finish_compress(&c);jpeg_destroy_compress(&c);free(ring);free(outrow);
	return fclose(of)==0;
}

bool merge_burst(const char *const *in,int n,const char *out,int quality,struct merge_report *rep){
	if(n<1 || n>MERGE_MAX){return false;}
	struct merge_report r={.n=n};
	int qw=0,qh=0,w2,h2;uint8_t *q0=quarter(in[0],&qw,&qh);float fx[MERGE_MAX]={0},fy[MERGE_MAX]={0};bool use[MERGE_MAX]={false};
	if(!q0){return false;}
	for(int k=1;k<n;k++){
		uint8_t *qk=quarter(in[k],&w2,&h2);
		if(qk && w2==qw && h2==qh){align(q0,qk,qw,qh,&fx[k],&fy[k]);use[k]=true;}
		free(qk);
	}
	free(q0);

	struct merge m={0};bool ok=false;
	if(first_frame(&m,in[0])){
		r.used=1;
		for(int k=1;k<n;k++){
			if(!use[k]){continue;}
			r.dx[k]=(int)lroundf(fx[k]*m.w/qw);r.dy[k]=(int)lroundf(fy[k]*m.h/qh);
			if(add_frame(&m,in[k],r.dx[k],r.dy[k])){r.used++;}
		}
		ok=write_out(&m,out,quality);
	}
	if(!ok){unlink(out);}
	free(m.sum);free(m.wsum);free(m.ref);free(m.row);free(m.exif);
	if(ok && rep){*rep=r;}
	return ok;
}
