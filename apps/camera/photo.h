// SPDX-License-Identifier: GPL-2.0-only
/* taking photos through /dev/vc-camera: the VC's JPEG, found in its stream, saved */
#ifndef PHOTO_H
#define PHOTO_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
bool jpeg_find(const uint8_t *buf,size_t n,size_t *off,size_t *len);
int photo_take(int fd,const char *path);
bool photo_path(char *out,size_t n,const char *suffix);
#endif
