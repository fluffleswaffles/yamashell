#include <stdio.h>
#include <string.h>
#include <time.h>
#include "../words.h"
int main(int c,char **v){
	struct words *w=words_open(v[1]);char out[3][WORD_MAX];int typed;
	for(int i=2;i<c;i++){
		if(*v[i]=='+'){words_learn(w,v[i]+1);continue;}
		struct timespec a,b;clock_gettime(CLOCK_MONOTONIC,&a);
		int n=words_suggest(w,v[i],out,3,&typed);clock_gettime(CLOCK_MONOTONIC,&b);
		printf("%-22s| ",v[i]);for(int k=0;k<n;k++){printf("%s%s",k ? ", " : "",out[k]);}
		printf("  (%.2f ms)\n",(b.tv_sec-a.tv_sec)*1e3+(b.tv_nsec-a.tv_nsec)/1e6);
	}
	words_close(w);
	return 0;
}
