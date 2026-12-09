#ifndef LOOX_BRIDGE_H
#define LOOX_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

/* Command levels use the ZCL scale. */
#define LOOX_LEVEL_MAX 254U
#define LOOX_PERCENT_MAX 100U

/* Both conversions round to nearest. */
static inline uint8_t loox_level_from_percent(unsigned int percent)
{
	return (percent * LOOX_LEVEL_MAX + LOOX_PERCENT_MAX / 2) / LOOX_PERCENT_MAX;
}

static inline unsigned int loox_percent_from_level(uint8_t level)
{
	return (level * LOOX_PERCENT_MAX + LOOX_LEVEL_MAX / 2) / LOOX_LEVEL_MAX;
}

enum loox_op {
	LOOX_OP_REFRESH,
	LOOX_OP_SET_ON,
	LOOX_OP_SET_LEVEL,
	/* A refresh that reports its result. */
	LOOX_OP_READ,
};

struct loox_command {
	enum loox_op op;
	bool on;
	bool with_onoff;
	uint8_t level;
	uint16_t transition_ms;
	/* Uptime at acceptance; loox_submit sets it. */
	uint32_t accepted_ms;
};

int loox_submit(const struct loox_command *command);

#endif
