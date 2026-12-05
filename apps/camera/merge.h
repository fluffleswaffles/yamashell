// SPDX-License-Identifier: GPL-2.0-only
/* burst merging: n handheld JPEGs of one scene -> one with less noise */
#ifndef MERGE_H
#define MERGE_H
#include <stdbool.h>
#define MERGE_MAX 8
struct merge_report{int n,used,dx[MERGE_MAX],dy[MERGE_MAX];};
bool merge_burst(const char *const *in,int n,const char *out,int quality,struct merge_report *r);
#endif
