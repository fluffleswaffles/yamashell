// SPDX-License-Identifier: GPL-2.0-only
/* Private per-message files; conversations are grouped by number by the UI. */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "modem.h"
#include "messages.h"
#include "i18n.h"

static bool directory(char path[512]){
	const char *base=getenv("XDG_DATA_HOME"),*home=getenv("HOME");
	if(base && *base){snprintf(path,512,"%s/yamashell/messages",base);}
	else{snprintf(path,512,"%s/.local/share/yamashell/messages",home ? home : "/root");}
	for(char *p=path+1;*p;p++){
		if(*p=='/'){*p=0;mkdir(path,0700);*p='/';}
	}
	mkdir(path,0700);
	struct stat st;
	return !lstat(path,&st) && S_ISDIR(st.st_mode) && st.st_uid==geteuid() && !(st.st_mode&077);
}

#define MESSAGE_V1 0x594d5331
#define MESSAGE_V2 0x594d5332
/* the first version ended at id; its files are read with the address type taken from the number */
struct message_v1{uint32_t magic,outgoing,status;uint64_t time;char number[24],body[MESSAGE_TEXT],id[48];};

unsigned message_type(const char *s){
	if(*s=='+'){return 0x91;}
	for(const char *p=s;*p;p++){if(*p<'0' || *p>'9'){return 0xd0;}}
	return 0x81;
}

void message_merge(struct message *m){
	char dir[512],path[640];if(!*m->id || !directory(dir)){return;}
	snprintf(path,sizeof(path),"%s/%s.msg",dir,m->id);
	static struct message d;
	int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);if(fd<0){return;}
	ssize_t n=read(fd,&d,sizeof(d));close(fd);
	if(n!=(ssize_t)sizeof(d) || d.magic!=MESSAGE_V2 || !d.outgoing){return;}
	if(d.delivered || d.status==MESSAGE_FAILED){m->report=d.report;}
	m->delivered|=d.delivered;
	if(d.status==MESSAGE_FAILED){m->status=MESSAGE_FAILED;}
	else if(m->refs && m->delivered==(1u<<m->refs)-1){m->status=MESSAGE_SENT;}
}

bool message_save(struct message *m){
	char dir[512],path[640],tmp[660];
	if(!(m->outgoing ? modem_sms_number(m->number) : message_sender(m->number)) || !directory(dir)){return false;}
	if(!*m->id){
		static unsigned sequence;struct timespec now;clock_gettime(CLOCK_REALTIME,&now);
		snprintf(m->id,sizeof(m->id),"%016llx-%08x-%08x",(unsigned long long)now.tv_sec,(unsigned)getpid(),(unsigned)now.tv_nsec+sequence++);
	}
	for(const char *p=m->id;*p;p++){if((*p<'0' || *p>'9') && (*p<'a' || *p>'f') && *p!='-'){return false;}}
	m->magic=MESSAGE_V2;if(!m->time){m->time=time(NULL);}
	if(!m->type){m->type=message_type(m->number);}
	snprintf(path,sizeof(path),"%s/%s.msg",dir,m->id);
	snprintf(tmp,sizeof(tmp),"%s.tmp-%u",path,(unsigned)getpid());
	int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
	if(fd<0){return false;}
	bool ok=write(fd,m,sizeof(*m))==(ssize_t)sizeof(*m);
	if(ok){ok=!fsync(fd);}close(fd);
	if(ok){ok=!rename(tmp,path);}if(!ok){unlink(tmp);}return ok;
}

static int by_time(const void *a,const void *b){
	const struct message *x=a,*y=b;
	if(x->time!=y->time){return x->time<y->time ? -1 : 1;}return strcmp(x->id,y->id);
}

static unsigned put_utf8(char *out,unsigned cap,unsigned at,unsigned value){
	unsigned need=value<128 ? 1 : value<2048 ? 2 : value<65536 ? 3 : 4;
	if(at+need>=cap){return at;}
	if(value<128){out[at++]=value;}
	else if(value<2048){out[at++]=0xc0|(value>>6);out[at++]=0x80|(value&63);}
	else if(value<65536){out[at++]=0xe0|(value>>12);out[at++]=0x80|((value>>6)&63);out[at++]=0x80|(value&63);}
	else{out[at++]=0xf0|(value>>18);out[at++]=0x80|((value>>12)&63);out[at++]=0x80|((value>>6)&63);out[at++]=0x80|(value&63);}
	out[at]=0;return at;
}

static const unsigned short gsm7[128]={
	64,163,36,165,232,233,249,236,242,199,10,216,248,13,197,229,916,95,934,915,923,937,928,936,931,920,926,0x1b,198,230,223,201,
	32,33,34,35,164,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,
	161,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,196,214,209,220,167,
	191,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119,120,121,122,228,246,241,252,224};
static unsigned gsm7_ext(unsigned v){
	switch(v){case 0x0a:return 12;case 0x14:return '^';case 0x28:return '{';case 0x29:return '}';case 0x2f:return '\\';
	case 0x3c:return '[';case 0x3d:return '~';case 0x3e:return ']';case 0x40:return '|';case 0x65:return 0x20ac;default:return 0xa0;}
}
static unsigned septet(const unsigned char *p,unsigned j){
	unsigned bit=j*7,value=p[bit/8]>>(bit%8);
	if(bit%8>1){value|=(unsigned)p[bit/8+1]<<(8-bit%8);}
	return value&127;
}
static unsigned put_gsm7(char *out,unsigned cap,unsigned at,const unsigned char *p,unsigned n,unsigned from,unsigned count){
	if((count*7+7)/8>n){count=n*8/7;}
	for(unsigned j=from;j<count;j++){
		unsigned v=septet(p,j);
		if(v==0x1b && j+1<count){at=put_utf8(out,cap,at,gsm7_ext(septet(p,++j)));}
		else{at=put_utf8(out,cap,at,v==0x1b ? 32 : gsm7[v]);}
	}
	return at;
}

static int alphabet(unsigned dcs){
	if(dcs<0x80){return dcs&0x20 || (dcs&12)==12 ? -1 : (int)(dcs>>2)&3;}
	if(dcs<0xe0){return 0;}
	if(dcs<0xf0){return 2;}
	return dcs&4 ? 1 : 0;
}

struct sms{char number[24],text[MESSAGE_TEXT];uint64_t time;unsigned ref,total,seq,type;};

static uint64_t sms_time(const unsigned char *t){
	int v[7];
	for(int i=0;i<7;i++){
		unsigned lo=t[i]&(i==6 ? 7 : 15),hi=t[i]>>4;
		if(lo>9 || hi>9){return 0;}
		v[i]=lo*10+hi;
	}
	struct tm tm={.tm_year=v[0]+100,.tm_mon=v[1]-1,.tm_mday=v[2],.tm_hour=v[3],.tm_min=v[4],.tm_sec=v[5]};
	if(v[1]<1 || v[1]>12 || v[2]<1 || v[2]>31 || v[3]>23 || v[4]>59 || v[5]>59 || v[6]>72){return 0;}
	long long at=timegm(&tm),zone=v[6]*900LL;
	at+=t[6]&8 ? zone : -zone;
	return at>0 ? (uint64_t)at : 0;
}

static bool sms_deliver(const unsigned char *p,unsigned n,struct sms *m){
	memset(m,0,sizeof(*m));
	if(n<3 || (p[0]&3)!=0 || !p[1] || p[1]>20){return false;}
	unsigned digits=p[1],type=p[2],address=(digits+1)/2,pos=3+address;
	if(pos+10>n){return false;}
	m->type=type;
	if((type&0x70)==0x50){
		put_gsm7(m->number,sizeof(m->number),0,p+3,address,0,digits*4/7);
		for(unsigned i=0;m->number[i];i++){if((unsigned char)m->number[i]<32 || m->number[i]=='/'){m->number[i]='_';}}
		if(!*m->number){return false;}
	}
	else{
		unsigned at=0;
		if((type&0x70)==0x10){m->number[at++]='+';}
		for(unsigned i=0;i<digits;i++){
			unsigned d=(p[3+i/2]>>(4*(i%2)))&15;
			if(d>9 || at+1>=sizeof(m->number)){return false;}
			m->number[at++]='0'+d;
		}
	}
	int code=alphabet(p[pos+1]);
	m->time=sms_time(p+pos+2);pos+=9;
	unsigned length=p[pos++],header=0,bytes=code==0 ? (length*7+7)/8 : length;
	if(bytes>n-pos){return false;}
	const unsigned char *ud=p+pos;
	if((p[0]&0x40) && bytes){
		header=ud[0]+1;
		if(header>bytes){return false;}
		for(unsigned i=1;i+2<=header;i+=2+ud[i+1]){
			unsigned id=ud[i],len=ud[i+1];
			if(i+2+len>header){break;}
			if(id==0 && len==3){m->ref=ud[i+2];m->total=ud[i+3];m->seq=ud[i+4];}
			if(id==8 && len==4){m->ref=(unsigned)ud[i+2]<<8|ud[i+3];m->total=ud[i+4];m->seq=ud[i+5];}
		}
		if(m->total<2 || !m->seq || m->seq>m->total){m->total=m->seq=0;}
	}
	if(code==0){put_gsm7(m->text,sizeof(m->text),0,ud,bytes,(header*8+6)/7,length);}
	else if(code==2){
		unsigned at=0;
		for(unsigned j=header;j+1<length;j+=2){
			unsigned cp=(unsigned)ud[j]<<8|ud[j+1];
			if(cp>=0xd800 && cp<=0xdbff && j+3<length){unsigned low=(unsigned)ud[j+2]<<8|ud[j+3];if(low>=0xdc00 && low<=0xdfff){cp=0x10000+((cp-0xd800)<<10)+low-0xdc00;j+=2;}}
			if(cp>=0xd800 && cp<=0xdfff){cp=0xfffd;}at=put_utf8(m->text,sizeof(m->text),at,cp);
		}
	}
	else{snprintf(m->text,sizeof(m->text),_("(a data message, not shown)"));}
	return true;
}

struct report{unsigned ref,status;char number[24];uint64_t time;};
static bool sms_report(const unsigned char *p,unsigned n,struct report *r){
	memset(r,0,sizeof(*r));
	if(n<4 || (p[0]&3)!=2 || p[2]>20){return false;}
	unsigned digits=p[2],type=p[3],pos=4+(digits+1)/2,at=0;
	if(pos+15>n || (type&0x70)==0x50){return false;}
	r->ref=p[1];
	if((type&0x70)==0x10){r->number[at++]='+';}
	for(unsigned i=0;i<digits;i++){
		unsigned d=(p[4+i/2]>>(4*(i%2)))&15;
		if(d>9){return false;}
		r->number[at++]='0'+d;
	}
	r->time=sms_time(p+pos+7);r->status=p[pos+14];return true;
}

static bool same_number(const char *a,const char *b){
	if(*a=='+'){a++;}if(*b=='+'){b++;}
	size_t x=strlen(a),y=strlen(b),n=x<y ? x : y;
	if(x==y){return !strcmp(a,b);}
	return n>=7 && !strcmp(a+x-n,b+y-n);
}

/* one report is one part's: the newest message's first part with that reference and no report yet */
static int apply_report(const struct report *r){
	char dir[512];if(!directory(dir)){return -1;}
	DIR *d=opendir(dir);if(!d){return -1;}struct dirent *e;
	static struct message m,best;bool found=false,known=false;unsigned part=0;uint64_t now=time(NULL);
	while((e=readdir(d))){
		if(e->d_name[0]=='.' || !strstr(e->d_name,".msg")){continue;}
		int fd=openat(dirfd(d),e->d_name,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);if(fd<0){continue;}
		ssize_t got=read(fd,&m,sizeof(m));close(fd);
		if(got!=(ssize_t)sizeof(m) || m.magic!=MESSAGE_V2 || !m.outgoing || m.refs>sizeof(m.ref) || !memchr(m.number,0,sizeof(m.number))){continue;}
		if(m.time+7*86400<now || !same_number(m.number,r->number)){continue;}
		for(unsigned i=0;i<m.refs;i++){
			if(m.ref[i]!=r->ref){continue;}
			known=true;
			if(m.delivered>>i&1){continue;}
			if(!found || m.time>best.time){best=m;part=i;found=true;}
			break;
		}
	}
	closedir(d);
	if(!found){return known ? 1 : 0;}
	best.report=r->status;
	if(r->status<0x20){
		best.delivered|=1u<<part;
		if(best.status!=MESSAGE_FAILED && best.delivered==(1u<<best.refs)-1){best.status=MESSAGE_SENT;}
	}
	else if(r->status>=0x40){best.status=MESSAGE_FAILED;}
	return message_save(&best) ? 1 : -1;
}

bool message_sender(const char *s){
	if(!s || !*s){return false;}
	if(*s=='+'){return modem_number(s);}
	size_t n=strlen(s);
	if(n>=24){return false;}
	for(size_t i=0;i<n;i++){if((unsigned char)s[i]<32 || s[i]=='/'){return false;}}
	return true;
}

static uint64_t fnv(uint64_t h,const void *data,size_t n){
	const unsigned char *p=data;for(size_t i=0;i<n;i++){h=(h^p[i])*1099511628211ULL;}return h;
}

static bool save_incoming(const char *number,unsigned type,const char *text,uint64_t when,uint64_t hash){
	struct message m={.type=type};
	snprintf(m.number,sizeof(m.number),"%s",number);snprintf(m.body,sizeof(m.body),"%s",text);
	m.time=when ? when : (uint64_t)time(NULL);m.status=MESSAGE_SENT;
	snprintf(m.id,sizeof(m.id),"%016llx",(unsigned long long)hash);
	char stored[512],file[640];if(!directory(stored)){return false;}
	snprintf(file,sizeof(file),"%s/%s.msg",stored,m.id);
	return !access(file,F_OK) || message_save(&m);
}

#define PART_MAGIC 0x594d5032
#define PART_WAIT (24*3600)
struct part{uint32_t magic,ref,total,seq;struct sms sms;};
static bool parts_directory(char path[512]){
	char base[512];if(!directory(base)){return false;}
	if(snprintf(path,512,"%s-parts",base)>=512){return false;}mkdir(path,0700);
	struct stat st;
	return !lstat(path,&st) && S_ISDIR(st.st_mode) && st.st_uid==geteuid() && !(st.st_mode&077);
}
static void part_name(char *out,size_t n,const char *dir,uint64_t key,unsigned ref,unsigned total,unsigned seq){
	snprintf(out,n,"%s/%016llx-%04x-%03u-%03u.part",dir,(unsigned long long)key,ref,total,seq);
}
static bool part_read(const char *path,struct part *p){
	int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);if(fd<0){return false;}
	ssize_t n=read(fd,p,sizeof(*p));close(fd);
	return n==(ssize_t)sizeof(*p) && p->magic==PART_MAGIC && memchr(p->sms.number,0,sizeof(p->sms.number)) && memchr(p->sms.text,0,sizeof(p->sms.text));
}
static void assemble(const char *dir,uint64_t key,unsigned ref,unsigned total,bool force){
	static struct part parts[255];bool have[255]={0};unsigned count=0;char path[640];
	for(unsigned i=0;i<total;i++){
		part_name(path,sizeof(path),dir,key,ref,total,i+1);
		have[i]=part_read(path,&parts[i]) && parts[i].ref==ref && parts[i].total==total && parts[i].seq==i+1;
		count+=have[i];
	}
	if(!count || (count<total && !force)){return;}
	static char text[MESSAGE_TEXT];unsigned at=0,type=0;uint64_t when=0;const char *number=NULL;
	text[0]=0;
	for(unsigned i=0;i<total;i++){
		const char *piece=have[i] ? parts[i].sms.text : "[\xe2\x80\xa6]";
		size_t len=strlen(piece);
		if(at+len>=sizeof(text)){len=sizeof(text)-1-at;while(len && ((unsigned char)piece[len]&0xc0)==0x80){len--;}}
		memcpy(text+at,piece,len);at+=len;text[at]=0;
		if(have[i]){if(!number){number=parts[i].sms.number;type=parts[i].sms.type;}if(parts[i].sms.time && (!when || parts[i].sms.time<when)){when=parts[i].sms.time;}}
	}
	uint64_t hash=fnv(fnv(1469598103934665603ULL,&key,sizeof(key)),text,at);
	if(!save_incoming(number,type,text,when,hash)){return;}
	for(unsigned i=0;i<total;i++){if(have[i]){part_name(path,sizeof(path),dir,key,ref,total,i+1);unlink(path);}}
}
static bool keep_part(const struct sms *s){
	char dir[512],path[640],tmp[660];if(!parts_directory(dir)){return false;}
	uint64_t key=fnv(1469598103934665603ULL,s->number,strlen(s->number));
	part_name(path,sizeof(path),dir,key,s->ref,s->total,s->seq);
	/* the sender used the reference again (it is 8 bits): the old message is saved as it is */
	static struct part old;
	if(!access(path,F_OK) && part_read(path,&old) && old.sms.time && s->time && old.sms.time!=s->time){
		assemble(dir,key,s->ref,s->total,true);
	}
	if(access(path,F_OK)){
		static struct part p;memset(&p,0,sizeof(p));
		p=(struct part){.magic=PART_MAGIC,.ref=s->ref,.total=s->total,.seq=s->seq,.sms=*s};
		snprintf(tmp,sizeof(tmp),"%s.tmp-%u",path,(unsigned)getpid());
		int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);if(fd<0){return false;}
		bool ok=write(fd,&p,sizeof(p))==(ssize_t)sizeof(p);
		if(ok){ok=!fsync(fd);}close(fd);
		if(ok){ok=!rename(tmp,path);}if(!ok){unlink(tmp);return false;}
	}
	assemble(dir,key,s->ref,s->total,false);
	return true;
}
static void expire_parts(void){
	char dir[512];if(!parts_directory(dir)){return;}
	DIR *d=opendir(dir);if(!d){return;}struct dirent *e;time_t now=time(NULL);
	while((e=readdir(d))){
		unsigned long long key;unsigned ref,total,seq;struct stat st;
		if(sscanf(e->d_name,"%16llx-%4x-%3u-%3u.part",&key,&ref,&total,&seq)!=4 || total<2 || total>255){continue;}
		if(fstatat(dirfd(d),e->d_name,&st,AT_SYMLINK_NOFOLLOW) || now-st.st_mtime<PART_WAIT){continue;}
		assemble(dir,key,ref,total,true);
	}
	closedir(d);
}

/* an unparsable file is acknowledged already: set aside so the spool can't fill */
#define REJECT_AGE 60
#define REPORT_WAIT (2*86400)
#define REJECT_KEEP 32
static void reject(const char *source,const char *name,const char *path){
	char dir[640],to[900];snprintf(dir,sizeof(dir),"%s-rejected",source);mkdir(dir,0700);
	DIR *d=opendir(dir);unsigned count=0;char oldest[256]="";time_t at=0;
	if(d){
		struct dirent *e;
		while((e=readdir(d))){
			struct stat st;if(e->d_name[0]=='.' || fstatat(dirfd(d),e->d_name,&st,AT_SYMLINK_NOFOLLOW)){continue;}
			count++;if(!*oldest || st.st_mtime<at){at=st.st_mtime;snprintf(oldest,sizeof(oldest),"%s",e->d_name);}
		}
		closedir(d);
	}
	if(count>=REJECT_KEEP && *oldest){snprintf(to,sizeof(to),"%s/%s",dir,oldest);unlink(to);}
	snprintf(to,sizeof(to),"%s/%s",dir,name);
	if(rename(path,to)){unlink(path);}
	fprintf(stderr,"messages: %s has no SMS in it; moved to %s\n",name,dir);
}

static void import_inbox(const char *source){
	DIR *dir=opendir(source);if(!dir){return;}struct dirent *entry;
	static struct sms sms;
	time_t now=time(NULL);
	while((entry=readdir(dir))){
		if(entry->d_name[0]=='.'){continue;}
		char path[768];snprintf(path,sizeof(path),"%s/%s",source,entry->d_name);
		int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);if(fd<0){continue;}
		struct stat st;if(fstat(fd,&st) || !S_ISREG(st.st_mode)){close(fd);continue;}
		unsigned char raw[2048];ssize_t got=read(fd,raw,sizeof(raw));close(fd);
		time_t age=now-st.st_mtime;
		if(got<4 || raw[1]!=0x43){if(age>REJECT_AGE){reject(source,entry->d_name,path);}continue;}
		unsigned size=got,off=4,n=0;const unsigned char *p=NULL;
		for(unsigned i=0;i<raw[3] && off+4<=size;i++){
			unsigned length=(unsigned)raw[off+2]<<8|raw[off+3];
			if(length<4 || length>size-off){break;}
			if(raw[off]==0 && raw[off+1]==0x1c && length>=6 && raw[off+4]<=length-6){p=raw+off+6;n=raw[off+4];}
			off+=length;
		}
		static struct report report;
		if(p && sms_report(p,n,&report)){
			/* one for a message whose references are not saved yet waits for them (two days) */
			int applied=apply_report(&report);
			if(applied>0 || (!applied && age>REPORT_WAIT)){unlink(path);}
			continue;
		}
		if(!p || !sms_deliver(p,n,&sms)){if(age>REJECT_AGE){reject(source,entry->d_name,path);}continue;}
		bool done;
		if(sms.total){done=keep_part(&sms);}
		else{done=save_incoming(sms.number,sms.type,sms.text,sms.time,fnv(1469598103934665603ULL,raw,size));}
		if(done){unlink(path);}
	}
	closedir(dir);
}

int messages_load(struct message *list,int capacity){
	char path[512];if(!directory(path)){return 0;}
	char incoming[544];snprintf(incoming,sizeof(incoming),"%s-incoming",path);import_inbox(incoming);import_inbox("/tmp/modem-sms-inbox");expire_parts();
	DIR *dir=opendir(path);if(!dir){return 0;}struct dirent *entry;int count=0;
	while(count<capacity && (entry=readdir(dir))){
		if(!strstr(entry->d_name,".msg") || entry->d_name[0]=='.'){continue;}
		int fd=openat(dirfd(dir),entry->d_name,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);if(fd<0){continue;}
		struct message m;memset(&m,0,sizeof(m));ssize_t n=read(fd,&m,sizeof(m));close(fd);
		bool v1=n==(ssize_t)sizeof(struct message_v1) && m.magic==MESSAGE_V1;
		if(v1 && memchr(m.number,0,sizeof(m.number))){memset(&m.type,0,sizeof(m)-offsetof(struct message,type));m.type=message_type(m.number);}
		else if(v1 || n!=(ssize_t)sizeof(m) || m.magic!=MESSAGE_V2 || m.refs>sizeof(m.ref)){continue;}
		if(m.outgoing && m.status==MESSAGE_PENDING && m.time+600<(uint64_t)time(NULL)){m.status=MESSAGE_UNCONFIRMED;}
		if(!memchr(m.number,0,sizeof(m.number)) || !memchr(m.body,0,sizeof(m.body)) || !memchr(m.id,0,sizeof(m.id)) || !(m.outgoing ? modem_sms_number(m.number) : message_sender(m.number))){continue;}
		list[count++]=m;
	}
	closedir(dir);qsort(list,count,sizeof(*list),by_time);return count;
}
