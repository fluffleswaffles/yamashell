// SPDX-License-Identifier: GPL-2.0-only
#ifndef WORDS_H
#define WORDS_H
#include <stdbool.h>
#define WORD_MAX 64
struct words;
struct words *words_open(const char *lang);
void words_close(struct words *w);
void words_save(struct words *w);
int words_suggest(struct words *w,const char *before,char out[][WORD_MAX],int max,int *typed);
void words_learn(struct words *w,const char *before);
bool words_letter(const char *s);
#endif
