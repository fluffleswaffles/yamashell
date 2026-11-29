// SPDX-License-Identifier: GPL-2.0-only
/* the phone's sensors for apps and the shell */
#ifndef SENSORS_H
#define SENSORS_H
#include <stdbool.h>

enum{S_ACCEL,S_MAGN,S_LIGHT,S_PROX,S_COUNT};
struct sensor;

struct sensor *sensor_open(int kind);
void sensor_close(struct sensor *s);
bool sensor_read(struct sensor *s,float v[3]);
#endif
