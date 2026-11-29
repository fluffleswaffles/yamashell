// SPDX-License-Identifier: GPL-2.0-only
/* settings' developer menu */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "app.h"
#include "sensors.h"
#include "devmenu.h"

#define POLL_MS 60
#define STALE_MS 500
#define PROX_FULL 255
#define LUX_WHITE 1000.f
#define G 9.80665f

struct reading{bool ok[S_COUNT],over[S_COUNT];float v[S_COUNT][3];};
static struct reading got;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_t thread;
static volatile bool running;
static struct sensor *sensors[S_COUNT];
static volatile uint32_t drawn;
static float up[3]={0,0,1};
static int base=-1;

static void hold(bool on){
	for(int k=0;k<S_COUNT;k++){
		if(on && !sensors[k]){sensors[k]=sensor_open(k);}
		else if(!on){sensor_close(sensors[k]);sensors[k]=NULL;}
	}
}

static void *reader(void *arg){
	bool held=false;
	(void)arg;
	while(running){
		bool shown=app_ms()-drawn<STALE_MS;
		if(shown!=held){hold(shown);held=shown;}
		if(held){
			struct reading r={0};
			for(int k=0;k<S_COUNT;k++){errno=0;r.ok[k]=sensor_read(sensors[k],r.v[k]);r.over[k]=!r.ok[k] && errno==ERANGE;}
			pthread_mutex_lock(&lock);got=r;pthread_mutex_unlock(&lock);
		}
		nanosleep(&(struct timespec){0,POLL_MS*1000000L},NULL);
	}
	hold(false);
	return NULL;
}

void dev_open(void){
	if(running){return;}
	base=-1;got=(struct reading){0};
	up[0]=up[1]=0;up[2]=1;
	drawn=app_ms();running=true;
	if(pthread_create(&thread,NULL,reader,NULL)){running=false;}
}

void dev_close(void){
	if(running){running=false;pthread_join(thread,NULL);}
}

bool dev_step(float dt){
	if(!running){return false;}
	if(app_focused()){drawn=app_ms();}
	struct reading r;
	pthread_mutex_lock(&lock);r=got;pthread_mutex_unlock(&lock);
	if(r.ok[S_ACCEL]){
		const float *a=r.v[S_ACCEL];
		float n=sqrtf(a[0]*a[0]+a[1]*a[1]+a[2]*a[2]),k=1-expf(-dt*12);
		if(n>1){for(int i=0;i<3;i++){up[i]+=(a[i]/n-up[i])*k;}}
	}
	int raw=(int)r.v[S_PROX][0];
	if(r.ok[S_PROX] && (base<0 || raw<base)){base=raw;}
	return true;
}

static void card(float x,float y,float w,float h,const char *title,uint32_t cp){
	fill(x,y,w,h,14,C_TILE,C_TILE2,.6f);
	icon(x+22,y+22,cp,20,C_WHITE,.8f);
	text(F_TEXT,x+40,y+28,title,16,C_WHITE,.8f,0);
}

static void missing(float x,float y,float w,float h){text(F_TEXT,x+w/2,y+h/2+12,"Not found",16,C_WHITE,.5f,1);}

static float dot3(const float *a,const float *b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}

static void draw_box(float cx,float cy,float size){
	static const float half[3]={.5f,1,.16f};
	static const float screen[4]={-.42f,.02f,.42f,.9f};
	float u[3],t[3]={0,-1,1},r[3],n=sqrtf(dot3(up,up));
	for(int i=0;i<3;i++){u[i]=up[i]/n;}
	float d=dot3(t,u);
	for(int i=0;i<3;i++){t[i]-=d*u[i];}
	n=sqrtf(dot3(t,t));
	if(n<.2f){t[0]=1;t[1]=t[2]=0;d=dot3(t,u);for(int i=0;i<3;i++){t[i]-=d*u[i];}n=sqrtf(dot3(t,t));}
	for(int i=0;i<3;i++){t[i]/=n;}
	r[0]=u[1]*t[2]-u[2]*t[1];r[1]=u[2]*t[0]-u[0]*t[2];r[2]=u[0]*t[1]-u[1]*t[0];
	const float ce=cosf(.35f),se=sinf(.35f);
	float corner[8][3];
	for(int i=0;i<8;i++){
		corner[i][0]=i&1 ? half[0] : -half[0];corner[i][1]=i&2 ? half[1] : -half[1];corner[i][2]=i&4 ? half[2] : -half[2];
	}
	static const int edges[12][2]={{0,1},{2,3},{0,2},{1,3},{4,5},{6,7},{4,6},{5,7},{0,4},{1,5},{2,6},{3,7}};
	float lines[16][2][3];int nl=0;
	for(int e=0;e<12;e++){memcpy(lines[nl][0],corner[edges[e][0]],sizeof(float)*3);memcpy(lines[nl][1],corner[edges[e][1]],sizeof(float)*3);nl++;}
	float sx[4]={screen[0],screen[2],screen[2],screen[0]},sy[4]={screen[1],screen[1],screen[3],screen[3]};
	for(int e=0;e<4;e++){
		lines[nl][0][0]=sx[e];lines[nl][0][1]=sy[e];lines[nl][0][2]=half[2];
		lines[nl][1][0]=sx[(e+1)%4];lines[nl][1][1]=sy[(e+1)%4];lines[nl][1][2]=half[2];nl++;
	}
	for(int l=0;l<nl;l++){
		bool front=lines[l][0][2]>0 && lines[l][1][2]>0,glass=l>=12;
		int steps=glass ? 12 : 16;
		for(int s=0;s<=steps;s++){
			float p[3],f=(float)s/steps;
			for(int i=0;i<3;i++){p[i]=lines[l][0][i]+(lines[l][1][i]-lines[l][0][i])*f;}
			float a=dot3(p,r),b=dot3(p,u),c=dot3(p,t);
			float y=b*ce-c*se,depth=c*ce+b*se,k=4/(4-depth);
			float px=cx+a*size*k,py=cy-y*size*k,rad=(front ? 2.6f : 2.f)*k,alpha=clampf(.55f+depth*.45f,.25f,1);
			uint32_t col=glass ? C_ACCENT : front ? 0xdddddd : 0x9a9a9a;
			fill(px-rad,py-rad,2*rad,2*rad,rad,col,col,alpha);
		}
	}
}

void dev_draw(float ox,float top){
	struct reading r;char buf[64];
	pthread_mutex_lock(&lock);r=got;pthread_mutex_unlock(&lock);
	float pad=16,gap=12,lw=228,x=ox+pad,y=top,h=app_h-top-pad,rx=x+lw+gap,rw=app_w-pad-lw-gap-pad,ch=(h-2*gap)/3;

	/* tilt: the box */
	card(x,y,lw,h,"Accelerometer",0xe1c1);
	if(running && r.ok[S_ACCEL]){
		const float *a=r.v[S_ACCEL];
		draw_box(x+lw/2,y+h/2+4,56);
		snprintf(buf,sizeof(buf),"%.1f  %.1f  %.1f m/s\xc2\xb2",a[0],a[1],a[2]);
		text(F_TEXT,x+lw/2,y+h-14,buf,14,C_WHITE,.75f,1);
		float g=sqrtf(dot3(a,a))/G;
		snprintf(buf,sizeof(buf),"%.2f g",g);
		text(F_TEXT,x+lw-14,y+28,buf,14,C_WHITE,.6f,2);
	}
	else{missing(x,y,lw,h);}

	card(rx,y,rw,ch,"Proximity",0xe8f4);
	if(running && r.ok[S_PROX]){
		int raw=(int)r.v[S_PROX][0];bool near=r.v[S_PROX][1]>0;
		float bw=rw-28,bx=rx+14,by=y+ch-18;
		snprintf(buf,sizeof(buf),"%d",raw);
		text(F_LIGHT,rx+14,y+60,buf,26,C_WHITE,1,0);
		int s=raw-(base<0 ? 0 : base);
		if(s<4){snprintf(buf,sizeof(buf),"> 10 cm");}
		else{snprintf(buf,sizeof(buf),"\xe2\x89\x88 %.0f cm",fminf(10,sqrtf((PROX_FULL-(float)base)/s)));}
		text(F_TEXT,rx+rw-14,y+46,buf,16,C_WHITE,.9f,2);
		text(F_TEXT,rx+rw-14,y+64,near ? "Near" : "Far",13,near ? C_ACCENT : C_WHITE,near ? 1 : .55f,2);
		fill(bx,by,bw,5,2.5f,C_TRACK,C_TRACK,1);
		fill(bx,by,bw*clampf(raw/255.f,0,1),5,2.5f,C_ACCENT,C_ACCENT2,1);
		if(base>0){fill(bx+bw*base/255.f-1,by-4,2,13,1,C_WHITE,C_WHITE,.7f);}
	}
	else{missing(rx,y,rw,ch);}

	float ly=y+ch+gap;
	if(running && r.ok[S_LIGHT]){
		int lx=(int)r.v[S_LIGHT][0];
		float g=clampf(log10f(lx+1.f)/log10f(LUX_WHITE+1),0,1);
		uint32_t c=(uint32_t)lroundf(g*255)*0x010101,ink=g>.55f ? 0x111111 : C_WHITE;
		fill(rx,ly,rw,ch,14,c,c,1);
		icon(rx+22,ly+22,0xe430,20,ink,.8f);
		text(F_TEXT,rx+40,ly+28,"Light",16,ink,.8f,0);
		snprintf(buf,sizeof(buf),"%d lux",lx);
		text(F_LIGHT,rx+14,ly+60,buf,26,ink,1,0);
	}
	else{card(rx,ly,rw,ch,"Light",0xe430);missing(rx,ly,rw,ch);}

	float my=ly+ch+gap;
	card(rx,my,rw,ch,"Magnetometer",0xe87a);
	if(running && r.ok[S_MAGN]){
		const float *m=r.v[S_MAGN];
		snprintf(buf,sizeof(buf),"%.0f  %.0f  %.0f",m[0],m[1],m[2]);
		text(F_TEXT,rx+14,my+54,buf,17,C_WHITE,1,0);
		snprintf(buf,sizeof(buf),"|B| %.0f \xc2\xb5T, not calibrated",sqrtf(dot3(m,m)));
		text(F_TEXT,rx+14,my+74,buf,13,C_WHITE,.6f,0);
	}
	else if(running && r.over[S_MAGN]){
		text(F_TEXT,rx+14,my+54,"Overloaded",17,0xff8a65,1,0);
		text(F_TEXT,rx+14,my+74,"Too strong a field, a magnet nearby?",13,C_WHITE,.6f,0);
	}
	else{missing(rx,my,rw,ch);}
}
