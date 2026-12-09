#ifndef LOOX_ADMIN_H
#define LOOX_ADMIN_H

#include <stdint.h>

/* ZBOSS reserves higher group addresses. */
#define LOOX_GROUP_MAX 0xFFF7U

/* Serial's Zigbee requests; answers are logged. */
void loox_scene_set(uint16_t group, uint8_t id, unsigned int percent);
void loox_scene_clear(uint16_t group, uint8_t id);
void loox_scene_recall(uint16_t group, uint8_t id);
/* The id must match one scene. */
void loox_scene_recall_any(uint8_t id);
void loox_scene_list(void);
void loox_group_list(void);

#endif
