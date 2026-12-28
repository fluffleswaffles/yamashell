// SPDX-License-Identifier: GPL-2.0-only
/* suggested words */
#define _GNU_SOURCE
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "words.h"

#define ASSETS "/usr/share/yamashell/"
#define LEARNED 3000
#define LETTERS 24 /* longer is no word */
#define START "^"

struct pair{char *text;int n;}; /* "word" or "the word before, a space, word" */
struct words{
	char lang[8];
	const char *map;size_t size;
	const char *follow,*end; /* the list, the words that follow, their end */
	struct pair *own;int nown;bool dirty,saved;
};
struct pick{char word[WORD_MAX];float score;};
struct picks{struct pick p[8];int n,max;};

static uint32_t next_cp(const char **p){
	const unsigned char *s=(const unsigned char *)*p;uint32_t c=*s++;int more=c>=0xf0 ? 3 : c>=0xe0 ? 2 : c>=0xc0 ? 1 : 0;
	if(more){c&=0x3f>>more;}
	while(more-- && (*s&0xc0)==0x80){c=c<<6|(*s++&0x3f);}
	*p=(const char *)s;
	return c;
}
static int put_cp(char *out,uint32_t c){
	if(c<0x80){out[0]=(char)c;return 1;}
	if(c<0x800){out[0]=(char)(0xc0|c>>6);out[1]=(char)(0x80|(c&0x3f));return 2;}
	out[0]=(char)(0xe0|c>>12);out[1]=(char)(0x80|(c>>6&0x3f));out[2]=(char)(0x80|(c&0x3f));return 3;
}

static uint32_t lower(uint32_t c){
	if((c>='A' && c<='Z') || (c>=0xc0 && c<=0xde && c!=0xd7) || (c>=0x410 && c<=0x42f)){return c+32;}
	return c>=0x400 && c<=0x40f ? c+80 : c;
}
static uint32_t upper(uint32_t c){
	if((c>='a' && c<='z') || (c>=0xe0 && c<=0xfe && c!=0xf7) || (c>=0x430 && c<=0x44f)){return c-32;}
	return c>=0x450 && c<=0x45f ? c-80 : c;
}
static uint32_t fold(uint32_t c){c=lower(c);return c==0x451 ? 0x435 : c;}
static bool letter(uint32_t c){return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>=0xc0 && c<=0x24f && c!=0xd7 && c!=0xf7) || (c>=0x400 && c<=0x52f);}
bool words_letter(const char *s){uint32_t c=next_cp(&s);return letter(c) || c=='\'' || c=='-';}

static int compare(const char *a,const char *b,const char *b_end,bool *prefix){
	for(*prefix=false;;){
		uint32_t x=*a ? fold(next_cp(&a)) : 0,y=b<b_end ? fold(next_cp(&b)) : 0;
		if(x!=y){*prefix=!x;return x<y ? -1 : 1;}
		if(!x){*prefix=true;return 0;}
	}
}

static const char *word_end(const char *line,const char *nl,bool follow){
	if(!follow){return nl-1;}
	const char *sp=memchr(line,' ',(size_t)(nl-line));
	return sp ? sp : nl;
}

static const char *lower_bound(const char *lo,const char *hi,const char *key,bool follow){
	while(lo<hi){
		const char *mid=lo+(hi-lo)/2;bool prefix;
		while(mid>lo && mid[-1]!='\n'){mid--;}
		const char *nl=memchr(mid,'\n',(size_t)(hi-mid));
		if(!nl){return hi;}
		if(compare(key,mid,word_end(mid,nl,follow),&prefix)>0){lo=nl+1;}else{hi=mid;}
	}
	return lo;
}

static int level_of(struct words *w,const char *word,char out[WORD_MAX]){
	const char *end=w->follow ? w->follow-1 : w->map,*p=lower_bound(w->map,end,word,false);
	int best=-1;bool prefix;
	for(const char *nl;p<end && (nl=memchr(p,'\n',(size_t)(end-p))) && !compare(word,p,nl-1,&prefix);p=nl+1){
		int level=nl[-1]-' ',n=(int)(nl-1-p);
		if(level<=best || n>=WORD_MAX){continue;}
		best=level;
		if(out){memcpy(out,p,(size_t)n);out[n]=0;}
	}
	return best;
}

static void add(struct picks *k,const char *word,int n,float score){
	int i=0,at;
	if(n<=0 || n>=WORD_MAX){return;}
	while(i<k->n && ((int)strlen(k->p[i].word)!=n || memcmp(k->p[i].word,word,(size_t)n))){i++;}
	if(i<k->n){
		if(k->p[i].score>=score){return;}
		memmove(k->p+i,k->p+i+1,(size_t)(--k->n-i)*sizeof(*k->p));
	}
	for(at=k->n;at>0 && k->p[at-1].score<score;at--){}
	if(at>=k->max){return;}
	if(k->n<k->max){k->n++;}
	memmove(k->p+at+1,k->p+at,(size_t)(k->n-1-at)*sizeof(*k->p));
	memcpy(k->p[at].word,word,(size_t)n);k->p[at].word[n]=0;k->p[at].score=score;
}

static const char *last_word(const char *s,const char *end,bool *ok){
	const char *p=end;int n=0;
	while(p>s){
		const char *q=p-1;
		while(q>s && (*q&0xc0)==0x80){q--;}
		if(!words_letter(q)){break;}
		p=q;n++;
	}
	*ok=n<=LETTERS && (p==s || !strchr("0123456789@#/\\_&=+",p[-1]));
	while(p<end && (*p=='\'' || *p=='-')){p++;}
	return p;
}

static void copy_word(char *out,const char *s,const char *end,bool small){
	int n=0;
	while(s<end && n<WORD_MAX-4){uint32_t c=next_cp(&s);n+=put_cp(out+n,small ? lower(c) : c);}
	out[n]=0;
}

static void context(const char *s,const char *start,char out[WORD_MAX]){
	const char *p=start;bool ok;
	out[0]=0;
	while(p>s && p[-1]==' '){p--;}
	if(p==s || strchr(".!?\n",p[-1])){strcpy(out,START);return;}
	if(p==start){return;}
	const char *b=last_word(s,p,&ok);
	if(ok && b<p){copy_word(out,b,p,true);}
}

static const char *own_word(struct words *w,int i,const char *prev){
	const char *t=w->own[i].text,*sp=strchr(t,' ');
	if(!prev){return sp ? NULL : t;}
	size_t n=strlen(prev);
	return sp && (size_t)(sp-t)==n && !memcmp(t,prev,n) ? sp+1 : NULL;
}

static bool starts(const char *prefix,const char *word){bool yes;compare(prefix,word,word+strlen(word),&yes);return yes;}

static void near(struct words *w,struct picks *k,const char *typed){
	static const uint32_t ranges[][2]={{'a','z'},{0x430,0x44f}};
	uint32_t c[LETTERS+2];int n=0;char word[WORD_MAX],found[WORD_MAX];
	for(const char *p=typed;*p && n<LETTERS;){c[n++]=lower(next_cp(&p));}
	if(n<3){return;}
	const uint32_t *r=ranges[c[0]>=0x400];
	for(int i=0;i<=n;i++){for(uint32_t kind=0;kind<2+2*(r[1]-r[0]+1);kind++){
		uint32_t to=r[0]+(kind-2)/2;int m=0,level;bool swap=kind==0,drop=kind==1,insert=kind>1 && kind&1;
		if((swap && i+1>=n) || (i==n && !insert) || (n<4 && !swap)){continue;}
		for(int j=0;j<=n;j++){
			if(j==i && insert){m+=put_cp(word+m,to);}
			if(j==n || (j==i && drop)){continue;}
			uint32_t x=swap && j==i ? c[i+1] : swap && j==i+1 ? c[i] : kind>1 && !insert && j==i ? to : c[j];
			m+=put_cp(word+m,x);
			if(m>WORD_MAX-8){return;}
		}
		word[m]=0;
		if((level=level_of(w,word,found))>=0){add(k,found,(int)strlen(found),(float)level-(n<4 ? 20 : 60)-(i ? 0 : 15)+(swap ? 8 : 0));}
	}}
}

int words_suggest(struct words *w,const char *before,char out[][WORD_MAX],int max,int *typed){
	const char *end=before+strlen(before);bool ok;const char *start=last_word(before,end,&ok);
	char prefix[WORD_MAX],prev[WORD_MAX];struct picks k={.max=max<6 ? max+2 : 8};
	*typed=(int)(end-start);
	if(!w || !ok){return 0;}
	context(before,start,prev);copy_word(prefix,start,end,false);
	if(!*prefix && !*prev){return 0;}
	if(*prefix && w->map){
		const char *stop=w->follow ? w->follow-1 : w->map;
		for(const char *p=lower_bound(w->map,stop,prefix,false),*nl;p<stop && (nl=memchr(p,'\n',(size_t)(stop-p)));p=nl+1){
			bool yes;int same=compare(prefix,p,nl-1,&yes);
			if(!yes){break;}
			add(&k,p,(int)(nl-1-p),(float)(nl[-1]-' ')+(same ? 0 : 12));
		}
	}
	if(*prev && w->follow){
		const char *p=lower_bound(w->follow,w->end,prev,true),*nl=memchr(p,'\n',(size_t)(w->end-p));bool yes;
		if(nl && !compare(prev,p,word_end(p,nl,true),&yes)){
			float bonus=45;
			for(p=word_end(p,nl,true);p<nl;bonus-=bonus>14 ? 4 : bonus>1 ? .5f : 0){
				char next[WORD_MAX],known[WORD_MAX];const char *e;p++;e=memchr(p,' ',(size_t)(nl-p));
				if(!e){e=nl;}
				copy_word(next,p,e,false);p=e;
				if(!*prefix || starts(prefix,next)){int level=level_of(w,next,known);add(&k,next,(int)strlen(next),(level<0 ? 0 : (float)level)*(*prefix ? 1 : .2f)+bonus);}
			}
		}
	}
	for(int i=0;i<w->nown;i++){
		const char *t=own_word(w,i,NULL),*after=*prev ? own_word(w,i,prev) : NULL;int level;
		float more=9*log2f(1+(float)w->own[i].n);
		if(after && (!*prefix || starts(prefix,after)) && ((level=level_of(w,after,NULL))>=0 || w->own[i].n>1)){add(&k,after,(int)strlen(after),(level<0 ? 40 : (float)level)*(*prefix ? 1 : .2f)+42+more);}
		if(!t || !*prefix || !starts(prefix,t)){continue;}
		level=level_of(w,t,NULL);
		if(level>=0 || w->own[i].n>1){add(&k,t,(int)strlen(t),(level<0 ? 40 : (float)level)+more);}
	}
	if(*prefix && (k.n<max || strlen(prefix)<8) && level_of(w,prefix,NULL)<0){near(w,&k,prefix);}
	/* written like what is there */
	const char *q=prefix;uint32_t c=next_cp(&q);bool first=*prefix ? upper(c)==c && lower(c)!=c : !strcmp(prev,START),all=first && *prefix && *q;
	for(;all && *q;){c=next_cp(&q);all=lower(c)!=c || c=='\'' || c=='-';}
	int n=0;
	for(int i=0;i<k.n && n<max;i++){
		int at=0;const char *p=k.p[i].word;
		for(int j=0;*p && at<WORD_MAX-4;j++){c=next_cp(&p);at+=put_cp(out[n]+at,all || (first && !j) ? upper(c) : c);}
		out[n][at]=0;
		if(strcmp(out[n],prefix)){n++;}
	}
	return n;
}

static void append(struct words *w,const char *text,int n){
	if(!(w->nown%256)){
		struct pair *more=realloc(w->own,(size_t)(w->nown+256)*sizeof(*more));
		if(!more){return;}
		w->own=more;
	}
	if((w->own[w->nown].text=strdup(text))){w->own[w->nown++].n=n;}
}

static void count(struct words *w,const char *text){
	int i=0;
	while(i<w->nown && strcmp(w->own[i].text,text)){i++;}
	w->dirty=true;
	if(i<w->nown){if(w->own[i].n<10000){w->own[i].n++;}return;}
	if(w->nown==LEARNED){
		int n=0;
		for(i=0;i<w->nown;i++){w->own[i].n/=2;if(w->own[i].n){w->own[n++]=w->own[i];}else{free(w->own[i].text);}}
		w->nown=n;
		if(n==LEARNED){return;}
	}
	append(w,text,1);
}

void words_learn(struct words *w,const char *before){
	const char *end=before+strlen(before);char word[WORD_MAX],known[WORD_MAX],prev[WORD_MAX],both[2*WORD_MAX];bool ok;
	while(end>before && !words_letter(end-1) && (end[-1]&0x80)==0){end--;}
	const char *start=last_word(before,end,&ok);
	while(end>start && (end[-1]=='-' || end[-1]=='\'')){end--;}
	if(!w || !ok || end-start<2){return;}
	context(before,start,prev);copy_word(word,start,end,false);
	if(level_of(w,word,known)>=0){
		bool yo=false;for(const char *p=word;*p;){uint32_t c=lower(next_cp(&p));yo|=c==0x451;}
		if(!yo || strstr(known,"ё")){strcpy(word,known);}
	}
	else if(!strcmp(prev,START)){copy_word(word,start,end,true);}
	count(w,word);
	if(*prev){snprintf(both,sizeof(both),"%s %s",prev,word);count(w,both);}
}

static bool own_path(struct words *w,char *path,size_t n){
	const char *base=getenv("XDG_DATA_HOME"),*home=getenv("HOME");
	int len=base && *base ? snprintf(path,n,"%s/yamashell/words-%s",base,w->lang) : snprintf(path,n,"%s/.local/share/yamashell/words-%s",home ? home : "/root",w->lang);
	if(len<0 || (size_t)len>=n){return false;}
	for(char *p=path+1;*p;p++){if(*p=='/'){*p=0;mkdir(path,0700);*p='/';}}
	return true;
}

static void clear(struct words *w){
	for(int i=0;i<w->nown;i++){free(w->own[i].text);}
	free(w->own);w->own=NULL;w->nown=0;w->dirty=false;
}

static void load(struct words *w){
	char path[300],line[2*WORD_MAX+16];FILE *f=own_path(w,path,sizeof(path)) ? fopen(path,"r") : NULL;
	if(!f){return;}
	while(w->nown<LEARNED && fgets(line,sizeof(line),f)){
		char *text;int n=(int)strtol(line,&text,10);
		line[strcspn(line,"\n")]=0;
		if(n<1 || *text++!=' ' || !*text || strlen(text)>=2*WORD_MAX){continue;}
		append(w,text,n<10000 ? n : 10000);
	}
	fclose(f);w->dirty=false;w->saved=true;
}

void words_save(struct words *w){
	char path[300],tmp[308];
	if(!w || !own_path(w,path,sizeof(path))){return;}
	if(w->saved && access(path,F_OK)){clear(w);w->saved=false;return;}
	if(!w->dirty){return;}
	snprintf(tmp,sizeof(tmp),"%s.new",path);
	int fd=open(tmp,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW|O_CLOEXEC,0600);FILE *f=fd<0 ? NULL : fdopen(fd,"w");
	if(!f){if(fd>=0){close(fd);}return;}
	for(int i=0;i<w->nown;i++){fprintf(f,"%d %s\n",w->own[i].n,w->own[i].text);}
	bool bad=ferror(f);
	if(fclose(f) || bad || rename(tmp,path)){unlink(tmp);return;}
	w->dirty=false;w->saved=true;
}

struct words *words_open(const char *lang){
	const char *dir=getenv("YAMASHELL_WORDS");char path[300];struct stat st;
	struct words *w=calloc(1,sizeof(*w));
	if(!w){return NULL;}
	snprintf(w->lang,sizeof(w->lang),"%s",lang);
	snprintf(path,sizeof(path),"%s/%s",dir ? dir : ASSETS "words",w->lang);
	int fd=open(path,O_RDONLY|O_CLOEXEC);
	if(fd>=0 && !fstat(fd,&st) && st.st_size>2){
		const char *m=mmap(NULL,(size_t)st.st_size,PROT_READ,MAP_PRIVATE,fd,0),*gap;
		if(m!=MAP_FAILED){
			w->map=m;w->size=(size_t)st.st_size;
			if((gap=memmem(m,w->size,"\n\n",2)) && m[w->size-1]=='\n'){w->follow=gap+2;w->end=m+w->size;}
		}
	}
	if(fd>=0){close(fd);}
	load(w);
	return w;
}

void words_close(struct words *w){
	if(!w){return;}
	words_save(w);clear(w);
	if(w->map){munmap((void *)w->map,w->size);}
	free(w);
}
