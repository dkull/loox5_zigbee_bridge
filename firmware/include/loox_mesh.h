#ifndef LOOX_MESH_H
#define LOOX_MESH_H

#include <stdbool.h>
#include <stdint.h>

struct loox_mesh_state {
	bool on;
	/* Target level; zero while off or unread. */
	uint16_t actual;
	/* Signal of the light's last reply. */
	int8_t rssi;
	/* Unanswered exchanges; set on failure too. */
	uint8_t lost;
};

int loox_mesh_init(void);
int loox_mesh_get(struct loox_mesh_state *state);
int loox_mesh_set_on(bool on, uint16_t transition_ms, struct loox_mesh_state *state);
int loox_mesh_set_level(uint16_t actual, bool with_onoff, uint16_t transition_ms,
			struct loox_mesh_state *state);
/* Hands the radio back to Zigbee. */
int loox_mesh_rest(void);

#endif
