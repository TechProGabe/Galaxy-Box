/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * SensorHitChecker::doObjColGroup and doObjColInSameGroup, faster: src/port/sensor_hits.cpp. */
#ifndef GXB_SENSOR_HITS_H
#define GXB_SENSOR_HITS_H

class SensorGroup;

void gxb_sensor_hits(const SensorGroup* a, const SensorGroup* b);
void gxb_sensor_hits_inside(const SensorGroup* group);

#endif
