// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "photo.h"
#include "vccam.h"

static bool walk(const uint8_t *p,size_t n,size_t *len){
	size_t i=2;
	while(i+2<=n){
		if(p[i]!=0xff){return false;}
		uint8_t m=p[i+1];
		if(m==0xff){i++;continue;}
		if(m==0xd9){*len=i+2;return true;}
		if(m>=0xd0 && m<=0xd7){i+=2;continue;}
		if(i+4>n){return false;}
		size_t seg=(size_t)p[i+2]<<8|p[i+3];
		if(seg<2 || i+2+seg>n){return false;}
		i+=2+seg;
		if(m!=0xda){continue;}
		/* entropy data: up to a marker that is not a stuffed 00 or a restart */
		while(i+1<n && !(p[i]==0xff && p[i+1]!=0 && !(p[i+1]>=0xd0 && p[i+1]<=0xd7))){i++;}
	}
	return false;
}

bool jpeg_find(const uint8_t *buf,size_t n,size_t *off,size_t *len){
	for(size_t i=0;i+3<n;i++){
		if(buf[i]==0xff && buf[i+1]==0xd8 && buf[i+2]==0xff && walk(buf+i,n-i,len)){*off=i;return true;}
	}
	return false;
}

static bool save(const char *path,const void *p,size_t n){
	char tmp[600];snprintf(tmp,sizeof(tmp),"%s.part",path);
	FILE *f=fopen(tmp,"wb");if(!f){return false;}
	bool ok=fwrite(p,1,n,f)==n;
	if(fclose(f)){ok=false;}
	if(!ok || rename(tmp,path)){unlink(tmp);return false;}
	return true;
}

int photo_take(int fd,const char *path){
	struct vccam_capture c={0};
	if(ioctl(fd,VCCAM_IOC_CAPTURE,&c)){return errno;}
	uint8_t *buf=malloc(c.size ? c.size : 1);if(!buf){return ENOMEM;}
	size_t got=0;ssize_t r;
	if(lseek(fd,0,SEEK_SET)<0){free(buf);return errno;}
	while(got<c.size && (r=read(fd,buf+got,c.size-got))>0){got+=(size_t)r;}
	size_t off,len;int ret=0;
	if(jpeg_find(buf,got,&off,&len)){ret=save(path,buf+off,len) ? 0 : EIO;}
	else{ret=EBADMSG;}
	free(buf);return ret;
}

bool photo_path(char *out,size_t n,const char *suffix){
	const char *home=getenv("HOME");char dir[512];
	snprintf(dir,sizeof(dir),"%s/Pictures",home ? home : "/tmp");mkdir(dir,0755);
	snprintf(dir,sizeof(dir),"%s/Pictures/Camera",home ? home : "/tmp");
	if(mkdir(dir,0755) && errno!=EEXIST){return false;}
	time_t t=time(NULL);struct tm tm;localtime_r(&t,&tm);
	char stamp[32];strftime(stamp,sizeof(stamp),"%Y%m%d_%H%M%S",&tm);
	snprintf(out,n,"%s/IMG_%s%s.jpg",dir,stamp,suffix);
	for(int k=2;!access(out,F_OK);k++){
		if(k>=100){errno=EEXIST;return false;}
		snprintf(out,n,"%s/IMG_%s%s_%d.jpg",dir,stamp,suffix,k);
	}
	return true;
}
