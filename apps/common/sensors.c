// SPDX-License-Identifier: GPL-2.0-only
/* sensors.h on sysfs */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>
#include "config.h"
#include "sensors.h"

#define DIR_LEN 600
#define PROX_REG 0x8f

struct sensor{int kind,bus,addr;char dir[DIR_LEN];float mat[9],scale;bool sfh;};

static const char *root(void){const char *r=getenv("YAMASHELL_SYSFS");return r && *r ? r : "/sys";}

static bool read_text(const char *dir,const char *name,char *buf,size_t n){
	char path[DIR_LEN+64];snprintf(path,sizeof(path),"%s/%s",dir,name);
	int fd=open(path,O_RDONLY|O_CLOEXEC);
	if(fd<0){return false;}
	ssize_t r=read(fd,buf,n-1);
	close(fd);
	if(r<=0){return false;}
	buf[r]=0;
	return true;
}

static bool read_num(const char *dir,const char *name,float *v){
	char buf[64];
	if(!read_text(dir,name,buf,sizeof(buf))){return false;}
	*v=strtof(buf,NULL);
	return true;
}

static void write_text(const char *dir,const char *name,const char *v){
	char path[DIR_LEN+64];snprintf(path,sizeof(path),"%s/%s",dir,name);
	int fd=open(path,O_WRONLY|O_CLOEXEC);
	if(fd<0){return;}
	if(write(fd,v,strlen(v))<0){fprintf(stderr,"sensors: %s: write failed\n",path);}
	close(fd);
}

static void read_matrix(struct sensor *s,const char *const *names){
	char buf[128];float *m=s->mat;
	for(;*names;names++){
		if(read_text(s->dir,*names,buf,sizeof(buf)) &&
		   sscanf(buf,"%f, %f, %f; %f, %f, %f; %f, %f, %f",&m[0],&m[1],&m[2],&m[3],&m[4],&m[5],&m[6],&m[7],&m[8])==9){return;}
	}
	for(int i=0;i<9;i++){m[i]=i%4==0;}
}

static bool find_iio(const char *want,char *out){
	char dir[300],probe[DIR_LEN+64];DIR *d;struct dirent *e;bool found=false;
	snprintf(dir,sizeof(dir),"%s/bus/iio/devices",root());
	if(!(d=opendir(dir))){return false;}
	while(!found && (e=readdir(d))){
		if(strncmp(e->d_name,"iio:device",10)){continue;}
		snprintf(probe,sizeof(probe),"%s/%s/%s",dir,e->d_name,want);
		if(!access(probe,R_OK)){snprintf(out,DIR_LEN,"%s/%s",dir,e->d_name);found=true;}
	}
	closedir(d);
	return found;
}

static bool find_bh(struct sensor *s){
	char dir[300];DIR *d;struct dirent *e;bool found=false;
	snprintf(dir,sizeof(dir),"%s/bus/i2c/drivers/bh1770glc",root());
	if(!(d=opendir(dir))){return false;}
	while(!found && (e=readdir(d))){
		if(sscanf(e->d_name,"%d-%x",&s->bus,&s->addr)==2){snprintf(s->dir,DIR_LEN,"%s/%s",dir,e->d_name);found=true;}
	}
	closedir(d);
	return found;
}

static void prox_threshold(struct sensor *s){
	char v[16];int raw=0,adj;
	if(config_get("proximity_near",v,sizeof(v))){raw=atoi(v);}
	/* the у6's glass alone reflects about 100, a finger over the sensor 150 and more */
	if(raw<=0 && !strcmp(config_device(),"e6")){raw=150;}
	if(raw<=0 || raw>255){return;}
	adj=s->sfh ? (raw+40)*819/1000 : raw;
	snprintf(v,sizeof(v),"%d",adj>255 ? 255 : adj);
	write_text(s->dir,"prox0_thresh_above0_value",v);
}

struct sensor *sensor_open(int kind){
	static const char *const acc_mats[]={"in_accel_mount_matrix","mount_matrix",NULL};
	static const char *const mag_mats[]={"in_magn_mount_matrix","in_mount_matrix","mount_matrix",NULL};
	struct sensor *s=calloc(1,sizeof(*s));
	char id[64];
	if(!s){return NULL;}
	s->kind=kind;s->bus=-1;
	if(kind==S_ACCEL && find_iio("in_accel_x_raw",s->dir)){
		read_matrix(s,acc_mats);
		if(!read_num(s->dir,"in_accel_x_scale",&s->scale) && !read_num(s->dir,"in_accel_scale",&s->scale)){s->scale=1;}
		return s;
	}
	if(kind==S_MAGN && find_iio("in_magn_x_raw",s->dir)){
		read_matrix(s,mag_mats);
		if(!read_num(s->dir,"in_magn_x_scale",&s->scale) && !read_num(s->dir,"in_magn_scale",&s->scale)){s->scale=1;}
		s->scale*=100;
		return s;
	}
	if((kind==S_LIGHT || kind==S_PROX) && find_bh(s)){
		s->sfh=read_text(s->dir,"chip_id",id,sizeof(id)) && !strncmp(id,"SFH7770",7);
		write_text(s->dir,"power_state","1");
		if(kind==S_PROX){prox_threshold(s);write_text(s->dir,"prox0_raw_en","1");}
		return s;
	}
	free(s);
	return NULL;
}

void sensor_close(struct sensor *s){
	if(!s){return;}
	if(s->kind==S_PROX){write_text(s->dir,"prox0_raw_en","0");}
	if(s->kind==S_LIGHT || s->kind==S_PROX){write_text(s->dir,"power_state","0");}
	free(s);
}

static int prox_register(struct sensor *s){
	char dev[32];unsigned char reg=PROX_REG,v;
	if(s->bus<0 || strcmp(root(),"/sys")){return -1;}
	snprintf(dev,sizeof(dev),"/dev/i2c-%d",s->bus);
	int fd=open(dev,O_RDWR|O_CLOEXEC);
	if(fd<0){return -1;}
	struct i2c_msg msgs[2]={{.addr=(unsigned short)s->addr,.len=1,.buf=&reg},{.addr=(unsigned short)s->addr,.flags=I2C_M_RD,.len=1,.buf=&v}};
	struct i2c_rdwr_ioctl_data data={msgs,2};
	int r=ioctl(fd,I2C_RDWR,&data)<0 ? -1 : v;
	close(fd);
	return r;
}

bool sensor_read(struct sensor *s,float v[3]){
	static const char *const ch[2][3]={{"in_accel_x_raw","in_accel_y_raw","in_accel_z_raw"},{"in_magn_x_raw","in_magn_y_raw","in_magn_z_raw"}};
	float raw[3];
	if(!s){return false;}
	if(s->kind==S_ACCEL || s->kind==S_MAGN){
		for(int i=0;i<3;i++){if(!read_num(s->dir,ch[s->kind][i],&raw[i])){return false;}raw[i]*=s->scale;}
		for(int i=0;i<3;i++){v[i]=s->mat[3*i]*raw[0]+s->mat[3*i+1]*raw[1]+s->mat[3*i+2]*raw[2];}
		return true;
	}
	v[0]=v[1]=v[2]=0;
	if(s->kind==S_LIGHT){return read_num(s->dir,"lux0_input",&v[0]);}
	float f;
	if(!read_num(s->dir,"prox0_raw",&f)){return false;}
	int r=prox_register(s);
	v[0]=r>=0 ? (float)r : f;v[1]=f>0;
	return true;
}
