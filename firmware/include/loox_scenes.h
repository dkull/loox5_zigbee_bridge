#ifndef LOOX_SCENES_H
#define LOOX_SCENES_H

#include <stdbool.h>
#include <stdint.h>

/* One scene, as Zigbee stores it. */
struct loox_scene {
	uint16_t group;
	uint8_t id;
	bool has_on;
	bool on;
	bool has_level;
	/* On the ZCL scale. */
	uint8_t level;
};

/* The scene table: ZBOSS thread only. */
bool loox_table_next(unsigned int *cursor, struct loox_scene *scene);
int loox_table_put(const struct loox_scene *scene);
int loox_table_drop(uint16_t group, uint8_t id);
int loox_table_apply(uint16_t group, uint8_t id);

#endif
