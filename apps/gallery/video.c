// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <libavcodec/avcodec.h>
#include "../camera/vccam.h"
#include "video.h"

#define MAX_W 640
#define HELD 2		/* pictures the VC's decoder keeps until it gets more */
#define LAYER 20	/* as in the camera: above the shell's windows */

struct frame{uint32_t at;bool key;};
struct stream{const uint8_t *map;size_t size;struct frame *frames;int n,cap;};

static bool add_frame(struct stream *s,uint32_t at,bool key){
	if(s->n==s->cap){
		int cap=s->cap ? s->cap*2 : 1024;struct frame *f=realloc(s->frames,(size_t)cap*sizeof(*f));
		if(!f){return false;}
		s->frames=f;s->cap=cap;
	}
	s->frames[s->n++]=(struct frame){at,key};
	return true;
}

/* where each picture starts: its parameter sets belong to it. limit: stop after that many */
static void index_frames(struct stream *s,int limit){
	const uint8_t *p=s->map,*end=p+s->size;uint32_t head=0;bool pending=false;
	while(p+4<end && (p=memchr(p,1,(size_t)(end-p-1)))){
		if(p-s->map<2 || p[-1] || p[-2]){p++;continue;}
		uint32_t at=(uint32_t)(p-s->map)-2;int type=p[1]&31;
		if(at && !s->map[at-1]){at--;}
		if((type==1 || type==5) && p+2<end){
			if(p[2]&0x80){
				if(!add_frame(s,pending ? head : at,type==5) || (limit && s->n>=limit)){return;}
			}
			pending=false;
		}
		else if(type>=6 && type<=9 && !pending){head=at;pending=true;}
		p++;
	}
}

static bool stream_open(struct stream *s,const char *path){
	*s=(struct stream){0};
	int fd=open(path,O_RDONLY|O_CLOEXEC);struct stat st;
	if(fd<0){return false;}
	if(!fstat(fd,&st) && st.st_size>8 && st.st_size<0x7fffffff){
		void *m=mmap(NULL,(size_t)st.st_size,PROT_READ,MAP_PRIVATE,fd,0);
		if(m!=MAP_FAILED){s->map=m;s->size=(size_t)st.st_size;}
	}
	close(fd);
	return s->map;
}
static void stream_close(struct stream *s){if(s->map){munmap((void *)s->map,s->size);}free(s->frames);*s=(struct stream){0};}

static AVCodecContext *decoder(void){
	const AVCodec *c=avcodec_find_decoder(AV_CODEC_ID_H264);AVCodecContext *x=c ? avcodec_alloc_context3(c) : NULL;
	if(!x){return NULL;}
	av_log_set_level(AV_LOG_QUIET);
	/* without the deblocking filter the E6 decodes 13 instead of 8 pictures of 720p a second */
	x->thread_count=1;x->skip_loop_filter=AVDISCARD_ALL;x->flags|=AV_CODEC_FLAG_LOW_DELAY;x->flags2|=AV_CODEC_FLAG2_FAST;
	if(avcodec_open2(x,c,NULL)<0){avcodec_free_context(&x);}
	return x;
}

static bool decode(AVCodecContext *x,AVPacket *q,AVFrame *f,const struct stream *s,int i){
	uint32_t at=s->frames[i].at,end=i+1<s->n ? s->frames[i+1].at : (uint32_t)s->size;
	q->data=(uint8_t *)s->map+at;q->size=(int)(end-at);
	avcodec_send_packet(x,q);
	return !avcodec_receive_frame(x,f) && f->width>0 && (f->format==AV_PIX_FMT_YUV420P || f->format==AV_PIX_FMT_YUVJ420P);
}

/* 16.16 factors: r from v, g from u and v, b from u */
struct matrix{int y,rv,gu,gv,bu,black;};
static struct matrix matrix(const AVFrame *f){
	bool full=f->color_range==AVCOL_RANGE_JPEG || f->format==AV_PIX_FMT_YUVJ420P,hd=f->colorspace==AVCOL_SPC_BT709;
	double s=full ? 1 : 255/224.,rv=hd ? 1.5748 : 1.402,gu=hd ? .1873 : .3441,gv=hd ? .4681 : .7141,bu=hd ? 1.8556 : 1.772;
	return (struct matrix){(int)(65536*(full ? 1 : 255/219.)),(int)(65536*rv*s),(int)(65536*gu*s),(int)(65536*gv*s),(int)(65536*bu*s),full ? 0 : 16};
}

static int step_for(int w){int s=1;while(w/s>MAX_W){s++;}return s;}

/* the tables turn a pixel into three lookups: 0..255 plus the chroma's push, clipped, in its place in the 565 word */
static uint16_t red[1024],green[1024],blue[1024];
static int luma[256],cr_r[256],cb_g[256],cr_g[256],cb_b[256];
static void tables(const AVFrame *f){
	struct matrix m=matrix(f);
	for(int i=0;i<1024;i++){
		int v=i-384;v=v<0 ? 0 : v>255 ? 255 : v;
		red[i]=(uint16_t)(v>>3<<11);green[i]=(uint16_t)(v>>2<<5);blue[i]=(uint16_t)(v>>3);
	}
	for(int i=0;i<256;i++){
		luma[i]=((i-m.black)*m.y>>16)+384;
		cr_r[i]=(i-128)*m.rv>>16;cb_g[i]=(i-128)*m.gu>>16;cr_g[i]=(i-128)*m.gv>>16;cb_b[i]=(i-128)*m.bu>>16;
	}
}

static void convert(const AVFrame *f,uint16_t *out,int w,int h,int step){
	for(int y=0;y<h;y++){
		int sy=y*step;
		const uint8_t *l=f->data[0]+(ptrdiff_t)sy*f->linesize[0],*u=f->data[1]+(ptrdiff_t)(sy/2)*f->linesize[1],*v=f->data[2]+(ptrdiff_t)(sy/2)*f->linesize[2];
		uint16_t *d=out+(size_t)y*w;
		/* 720p: one chroma sample a pixel, two luma ones averaged */
		if(step==2){
			for(int x=0;x<w;x++){int k=luma[(l[x*2]+l[x*2+1])>>1],b=u[x],r=v[x];d[x]=red[k+cr_r[r]]|green[k-cb_g[b]-cr_g[r]]|blue[k+cb_b[b]];}
			continue;
		}
		for(int x=0;x<w;x++){int sx=x*step,k=luma[l[sx]],b=u[sx/2],r=v[sx/2];d[x]=red[k+cr_r[r]]|green[k-cb_g[b]-cr_g[r]]|blue[k+cb_b[b]];}
	}
}

static double rate(const AVCodecContext *x){
	double r=x->framerate.num>0 && x->framerate.den>0 ? av_q2d(x->framerate) : 0;
	return r>=1 && r<=120 ? r : 30;
}

unsigned char *video_still(const char *path,int w,int h,double *seconds){
	struct stream s;*seconds=0;
	if(!stream_open(&s,path)){return NULL;}
	index_frames(&s,0);
	AVCodecContext *x=decoder();AVPacket *q=av_packet_alloc();AVFrame *f=av_frame_alloc();unsigned char *out=NULL;
	bool got=false;
	for(int i=0;x && q && f && i<s.n && i<8 && !got;i++){got=decode(x,q,f,&s,i);}
	if(got && (out=malloc((size_t)w*h*3))){
		struct matrix m=matrix(f);*seconds=s.n/rate(x);
		float sx=(float)w/f->width,sy=(float)h/f->height,k=sx>sy ? sx : sy,ox=(f->width*k-w)/2,oy=(f->height*k-h)/2;
		for(int j=0;j<h;j++){for(int i=0;i<w;i++){
			int px=(int)((i+ox)/k),py=(int)((j+oy)/k);
			px=px>=f->width ? f->width-1 : px;py=py>=f->height ? f->height-1 : py;
			int l=(f->data[0][py*f->linesize[0]+px]-m.black)*m.y,u=f->data[1][py/2*f->linesize[1]+px/2]-128,v=f->data[2][py/2*f->linesize[2]+px/2]-128;
			int c[3]={(l+v*m.rv)>>16,(l-u*m.gu-v*m.gv)>>16,(l+u*m.bu)>>16};
			for(int n=0;n<3;n++){out[((size_t)j*w+i)*3+n]=(unsigned char)(c[n]<0 ? 0 : c[n]>255 ? 255 : c[n]);}
		}}
	}
	av_frame_free(&f);av_packet_free(&q);avcodec_free_context(&x);stream_close(&s);
	return out;
}

struct player{
	pthread_t thread;pthread_mutex_t lock;pthread_cond_t cond;
	void (*wake)(void);char *path;
	bool quit,all,playing,ended,ready,failed,fresh;
	bool hw,refused,give;	/* the VC decodes; it would not; it has to be given back */
	int fd,px[4];uint32_t px_at;	/* the driver, and where its picture is on the screen */
	int seek;		/* a frame to go to, -1 none */
	int at,n,w,h,vw,vh,shown,count,still;	/* still: the frame in the software's picture */
	double fps,since,rated,woken;	/* since: when the frame `from` was due */
	int from,fed;
	uint32_t serial;
	uint16_t *back,*front,*seen;	/* the thread's two, and the ui's own */
};

static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec*1e-9;}

static int key_before(const struct stream *s,int i){while(i>0 && !s->frames[i].key){i--;}return i;}

static void restart_clock(struct player *p,int from){p->from=from;p->since=now();p->rated=p->since;p->count=0;}

/* until t, or until the ui wants something */
static void wait_until(struct player *p,double t){
	struct timespec ts={(time_t)t,(long)((t-(double)(time_t)t)*1e9)};
	pthread_cond_timedwait(&p->cond,&p->lock,&ts);
}

/* the parameter sets at the start of the stream */
static bool parameters(const struct stream *s,struct vccam_decode *d){
	const uint8_t *p=s->map;size_t end=s->size<4096 ? s->size : 4096,from=0;
	for(size_t i=2;i+4<end;i++){
		if(p[i]!=1 || p[i-1] || p[i-2]){continue;}
		size_t at=i>2 && !p[i-3] ? i-3 : i-2;int type=p[i+1]&31;
		if(type==7 && !d->profile){from=at;d->profile=p[i+2];d->level=p[i+4];}
		else if(type!=7 && type!=8 && d->profile){
			if(at-from>sizeof(d->extra)){return false;}
			d->extra_size=(uint32_t)(at-from);memcpy(d->extra,p+from,at-from);return true;
		}
	}
	return false;
}

/* -1 when there is no such decoder, it stays taken (the camera needs a moment to let go), or the video is not for it */
static int hw_open(struct player *p,const struct stream *s,int w,int h){
	struct vccam_decode d={.width=(uint32_t)w,.height=(uint32_t)h};
	if(!parameters(s,&d)){return -1;}
	int fd=-1;
	for(int i=0;i<25;i++){
		fd=open("/dev/vc-camera",O_RDWR|O_CLOEXEC);
		if(fd>=0 || errno!=EBUSY){break;}
		pthread_mutex_lock(&p->lock);
		bool on=p->playing && !p->quit && !p->give;
		if(on){wait_until(p,now()+.1);}
		pthread_mutex_unlock(&p->lock);
		if(!on){break;}
	}
	if(fd>=0 && ioctl(fd,VCCAM_IOC_DECODE,&d)){close(fd);fd=-1;}
	return fd;
}

static bool hw_feed(const struct player *p,const struct stream *s,int i){
	uint32_t at=s->frames[i].at,end=i+1<s->n ? s->frames[i+1].at : (uint32_t)s->size;
	struct vccam_feed f={(uintptr_t)(s->map+at),(uint64_t)i,end-at,0};
	return !ioctl(p->fd,VCCAM_IOC_FEED,&f);
}

/* with the lock: the ui moves the picture through the same fd */
static void hw_close(struct player *p){
	if(!p->hw){return;}
	struct vccam_view off={0};
	ioctl(p->fd,VCCAM_IOC_VIEW,&off);ioctl(p->fd,VCCAM_IOC_STOP);close(p->fd);
	p->fd=-1;p->hw=false;memset(p->px,0,sizeof(p->px));
}

/* the picture for the page itself, with the lock held on both ends */
static bool soft(struct player *p,AVCodecContext *x,AVPacket *q,AVFrame *f,const struct stream *s,int i){
	pthread_mutex_unlock(&p->lock);
	bool got=decode(x,q,f,s,i);
	int step=got ? step_for(f->width) : 1,w=got ? f->width/step&~1 : 0,h=got ? f->height/step : 0;
	if(got && !p->back){
		tables(f);
		uint16_t *b=malloc((size_t)w*h*2),*c=malloc((size_t)w*h*2),*d=malloc((size_t)w*h*2);
		pthread_mutex_lock(&p->lock);
		p->back=b;p->front=c;p->seen=d;p->w=w;p->h=h;p->vw=f->width;p->vh=f->height;p->fps=rate(x);
		if(!b || !c || !d){p->failed=true;}
		pthread_mutex_unlock(&p->lock);
	}
	got=got && p->back && p->front && p->seen && w==p->w && h==p->h;
	if(got){convert(f,p->back,w,h,step);}
	pthread_mutex_lock(&p->lock);
	return got;
}
static void swap(struct player *p,int i){uint16_t *t=p->back;p->back=p->front;p->front=t;p->fresh=p->ready=true;p->still=i;}

static void tell(struct player *p){pthread_mutex_unlock(&p->lock);p->wake();pthread_mutex_lock(&p->lock);}

static void count_rate(struct player *p){
	double sec=now()-p->rated;
	if(p->playing && sec>=1){p->shown=(int)(p->count/sec+.5);p->count=0;p->rated=now();}
}

static void hw_failed(struct player *p){hw_close(p);p->refused=true;p->seek=p->at;}

/* one turn of the loop below with the VC decoding, the lock held; cur is the last frame it got */
static void hw_turn(struct player *p,AVCodecContext *x,AVPacket *q,AVFrame *f,const struct stream *s,int *cur){
	if(p->seek>=0){
		int k=key_before(s,p->seek<s->n ? p->seek : s->n-1),last=k+HELD<s->n ? k+HELD : s->n-1;bool ok=true;
		p->seek=-1;pthread_mutex_unlock(&p->lock);
		for(int i=k;i<=last && ok;i++){ok=hw_feed(p,s,i);}
		pthread_mutex_lock(&p->lock);
		if(!ok){hw_failed(p);return;}
		*cur=p->fed=last;p->at=k;restart_clock(p,last+1);tell(p);
		return;
	}
	if(!p->playing){
		/* the page needs a picture of its own while something is over it */
		int k=key_before(s,p->at);
		if(p->still==k){pthread_cond_wait(&p->cond,&p->lock);return;}
		wait_until(p,now()+.4);
		if(p->playing || p->seek>=0 || p->quit || p->give){return;}
		avcodec_flush_buffers(x);
		if(soft(p,x,q,f,s,k)){swap(p,k);}
		p->still=k;tell(p);
		return;
	}
	int next=*cur+1;
	if(next>=s->n){p->playing=false;p->ended=true;p->shown=0;tell(p);return;}
	double due=p->since+(next-p->from)/p->fps;
	if(now()<due){wait_until(p,due);return;}
	if(now()>due+.25){p->from=next;p->since=now();}
	pthread_mutex_unlock(&p->lock);
	struct vccam_decoded d={0};uint32_t had=0;
	if(!ioctl(p->fd,VCCAM_IOC_DECODED,&d)){had=d.shown;}
	bool ok=hw_feed(p,s,next) && !ioctl(p->fd,VCCAM_IOC_DECODED,&d);
	pthread_mutex_lock(&p->lock);
	if(!ok){hw_failed(p);return;}
	*cur=p->fed=next;p->count+=(int)(d.shown-had);
	if(p->seek<0){p->at=next>HELD ? next-HELD : 0;}
	count_rate(p);
	/* the scrub bar does not need every picture */
	if(now()-p->woken>=.2){p->woken=now();tell(p);}
}

static void *run(void *data){
	struct player *p=data;struct stream s={0};
	AVCodecContext *x=decoder();AVPacket *q=av_packet_alloc();AVFrame *f=av_frame_alloc();
	bool ok=x && q && f && stream_open(&s,p->path);
	if(ok){index_frames(&s,0);}
	pthread_mutex_lock(&p->lock);
	if(!ok || !s.n){p->failed=true;}
	p->n=s.n;p->seek=0;
	int cur=-1,misses=0;
	while(!p->quit && !p->failed){
		int next;
		if(p->give){
			if(p->hw){hw_close(p);p->seek=p->at;cur=-2;}
			p->give=false;
		}
		if(p->playing && !p->hw && !p->refused){
			pthread_mutex_unlock(&p->lock);
			int fd=hw_open(p,&s,p->vw,p->vh);
			pthread_mutex_lock(&p->lock);
			p->fd=fd;p->hw=fd>=0;p->refused=fd<0;
			if(p->hw){if(p->seek<0){p->seek=p->at;}continue;}
			restart_clock(p,cur+1);
		}
		if(p->hw){hw_turn(p,x,q,f,&s,&cur);if(!p->hw){cur=-2;}continue;}
		if(p->seek>=0){next=key_before(&s,p->seek<s.n ? p->seek : s.n-1);p->seek=-1;if(next!=cur+1){avcodec_flush_buffers(x);}restart_clock(p,next);}
		else if(!p->playing && p->ready){pthread_cond_wait(&p->cond,&p->lock);continue;}
		else{
			next=cur+1;
			if(!p->all && p->ready){
				int due=p->from+(int)((now()-p->since)*p->fps);
				if(due>next){int k=key_before(&s,due<s.n ? due : s.n-1);if(k>next){next=k;avcodec_flush_buffers(x);}}
			}
			if(next>=s.n && !p->ready){p->failed=true;continue;}
			if(next>=s.n){p->playing=false;p->ended=true;p->shown=0;tell(p);continue;}
		}
		bool got=soft(p,x,q,f,&s,next);
		cur=next;
		misses=got ? 0 : misses+1;
		if(misses>=30 && !p->ready){p->failed=true;}
		if(!got){continue;}
		double due=p->since+(next-p->from)/p->fps;
		while(p->playing && !p->quit && p->seek<0 && now()<due){wait_until(p,due);}
		if(p->all && now()>due+.02){p->from=next;p->since=now();}
		swap(p,next);p->at=next;p->count++;
		count_rate(p);
		tell(p);
	}
	hw_close(p);
	pthread_mutex_unlock(&p->lock);
	if(p->failed){p->wake();}
	av_frame_free(&f);av_packet_free(&q);avcodec_free_context(&x);stream_close(&s);
	return NULL;
}

struct player *player_open(const char *path,void (*wake)(void)){
	struct player *p=calloc(1,sizeof(*p));
	if(!p || !(p->path=strdup(path))){free(p);return NULL;}
	p->wake=wake;p->fps=30;p->seek=p->still=p->fd=-1;
	pthread_condattr_t a;pthread_condattr_init(&a);pthread_condattr_setclock(&a,CLOCK_MONOTONIC);
	pthread_mutex_init(&p->lock,NULL);pthread_cond_init(&p->cond,&a);pthread_condattr_destroy(&a);
	if(pthread_create(&p->thread,NULL,run,p)){free(p->path);free(p);return NULL;}
	return p;
}

void player_close(struct player *p){
	if(!p){return;}
	pthread_mutex_lock(&p->lock);p->quit=true;pthread_cond_signal(&p->cond);pthread_mutex_unlock(&p->lock);
	pthread_join(p->thread,NULL);
	pthread_cond_destroy(&p->cond);pthread_mutex_destroy(&p->lock);
	free(p->back);free(p->front);free(p->seen);free(p->path);free(p);
}

void player_play(struct player *p,bool on){
	pthread_mutex_lock(&p->lock);
	if(p->ready && on!=p->playing){
		if(on && p->ended){p->seek=0;p->ended=false;}
		p->playing=on;p->shown=0;p->refused=false;restart_clock(p,p->hw ? p->fed+1 : p->at);
		pthread_cond_signal(&p->cond);
	}
	pthread_mutex_unlock(&p->lock);
}

void player_seek(struct player *p,double seconds){
	pthread_mutex_lock(&p->lock);
	if(p->ready){
		int to=(int)(seconds*p->fps);
		p->seek=to<0 ? 0 : to>=p->n ? p->n-1 : to;p->ended=false;
		pthread_cond_signal(&p->cond);
	}
	pthread_mutex_unlock(&p->lock);
}

void player_all(struct player *p,bool on){
	pthread_mutex_lock(&p->lock);p->all=on;restart_clock(p,p->at);pthread_mutex_unlock(&p->lock);
}

bool player_show(struct player *p,const int px[4]){
	static const int none[4];bool on=px && px[2]>0 && px[3]>0;
	if(!on){px=none;}
	pthread_mutex_lock(&p->lock);
	if(p->hw && memcmp(px,p->px,sizeof(p->px)) && (uint32_t)(now()*1e3)-p->px_at>=(p->px_at ? 1000u : 0u)){
		struct vccam_view v={px[0],px[1],(uint32_t)px[2],(uint32_t)px[3],LAYER,on};
		if(!on){v=(struct vccam_view){0};}
		if(!ioctl(p->fd,VCCAM_IOC_VIEW,&v)){memcpy(p->px,px,sizeof(p->px));p->px_at=0;}
		else{p->px_at=(uint32_t)(now()*1e3)|1;}
	}
	bool shown=p->hw && p->px[2]>0;
	pthread_mutex_unlock(&p->lock);
	return shown;
}

void player_release(struct player *p){
	pthread_mutex_lock(&p->lock);p->give=true;pthread_cond_signal(&p->cond);pthread_mutex_unlock(&p->lock);
}

void player_state(struct player *p,struct player_state *s){
	pthread_mutex_lock(&p->lock);
	*s=(struct player_state){p->ready,p->failed,p->playing,p->ended,p->vw,p->vh,p->shown,p->ended ? p->n/p->fps : p->at/p->fps,p->n/p->fps,p->fps,p->hw};
	pthread_mutex_unlock(&p->lock);
}

const uint16_t *player_picture(struct player *p,int *w,int *h,uint32_t *serial){
	pthread_mutex_lock(&p->lock);
	if(p->fresh){memcpy(p->seen,p->front,(size_t)p->w*p->h*2);p->fresh=false;p->serial++;}
	*w=p->w;*h=p->h;*serial=p->serial;
	const uint16_t *px=p->ready ? p->seen : NULL;
	pthread_mutex_unlock(&p->lock);
	return px;
}
