#ifndef LOOX_ZIGBEE_H
#define LOOX_ZIGBEE_H

#include <stdbool.h>
#include <stdint.h>

/* The light's only Zigbee endpoint. */
#define LOOX_ZIGBEE_ENDPOINT 10
/* Longest wait for a queued Zigbee frame. */
#define LOOX_ZIGBEE_POLL_MS 250

int loox_zigbee_init(void);
/* Call after all settings handlers have registered and settings have loaded. */
void loox_zigbee_start(void);
/* Publish confirmed physical state from the bridge worker. */
void loox_zigbee_publish(bool on, uint8_t level);
/* Restarts a network search that timed out. */
void loox_zigbee_join(void);

#endif
