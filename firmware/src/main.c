#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "loox_bridge.h"
#include "loox_mesh.h"
#include "loox_zigbee.h"

LOG_MODULE_REGISTER(loox_bridge, LOG_LEVEL_INF);

#define MESH_LEVEL_MAX UINT16_MAX

/* CryptoCell key generation runs here. */
#define BRIDGE_STACK_SIZE 8192
#define BRIDGE_PRIORITY 7
BUILD_ASSERT(BRIDGE_PRIORITY < CONFIG_ZBOSS_DEFAULT_THREAD_PRIORITY,
	     "Bridge must outrank the busy-waiting ZBOSS thread");
/* Leaves time to reach the console. */
#define BRIDGE_START_DELAY_MS 3000
/* Zigbee answers its sender before Bluetooth wakes. */
#define ZIGBEE_SETTLE K_MSEC(100)
#define REFRESH_PERIOD K_SECONDS(30)
/* Bluetooth windows one command may use. */
#define COMMAND_WINDOWS 3
/* Zigbee reaches its parent between windows. */
#define ZIGBEE_BREATH K_MSEC(2 * LOOX_ZIGBEE_POLL_MS)

/* What the light last confirmed. */
struct light {
	struct loox_mesh_state confirmed;
	uint8_t last_level;
	bool known;
	bool unpublished;
};

K_MSGQ_DEFINE(commands, sizeof(struct loox_command), 16, 4);

int loox_submit(const struct loox_command *command)
{
	struct loox_command accepted = *command;

	if (command->op == LOOX_OP_SET_LEVEL && command->level > LOOX_LEVEL_MAX) {
		return -EINVAL;
	}

	accepted.accepted_ms = k_uptime_get_32();
	return k_msgq_put(&commands, &accepted, K_NO_WAIT);
}

static uint16_t mesh_level(uint8_t level)
{
	return ((uint32_t)level * MESH_LEVEL_MAX + LOOX_LEVEL_MAX / 2) / LOOX_LEVEL_MAX;
}

static uint8_t zigbee_level(uint16_t actual)
{
	return ((uint32_t)actual * LOOX_LEVEL_MAX + MESH_LEVEL_MAX / 2) / MESH_LEVEL_MAX;
}

/* Prints what Zigbee is told too. */
static void report(const struct light *light, unsigned int took_ms)
{
	const struct loox_mesh_state *state = &light->confirmed;

	if (state->on) {
		LOG_INF("Light on at %u%%, %d dBm, %u ms, %u lost",
			loox_percent_from_level(light->last_level), state->rssi, took_ms,
			state->lost);
	} else {
		LOG_INF("Light off, %d dBm, %u ms, %u lost", state->rssi, took_ms, state->lost);
	}
}

/* Folds a queued level into this command. */
static bool absorb(struct loox_command *command, const struct loox_command *next)
{
	if (next->op != LOOX_OP_SET_LEVEL) {
		return false;
	}
	if (command->op == LOOX_OP_SET_LEVEL && next->with_onoff == command->with_onoff) {
		/* The newer level wins. */
		*command = *next;
		return true;
	}
	if (command->op != LOOX_OP_SET_ON) {
		return false;
	}
	if (command->on && next->level) {
		/* On, then a level: one switching level. */
		*command = *next;
		command->with_onoff = true;
		return true;
	}
	/* A plain level cannot reach an off light. */
	return !command->on && !next->with_onoff;
}

/* A scene recall queues on/off, then level. */
static void coalesce(struct loox_command *command)
{
	struct loox_command next;

	while (!k_msgq_peek(&commands, &next) && absorb(command, &next)) {
		k_msgq_get(&commands, &next, K_NO_WAIT);
	}
}

/* Bluetooth rests here; a timeout means refresh. */
static void wait_command(struct loox_command *command)
{
	if (!k_msgq_get(&commands, command, REFRESH_PERIOD)) {
		k_sleep(ZIGBEE_SETTLE);
		return;
	}
	*command = (struct loox_command){
		.op = LOOX_OP_REFRESH,
		.accepted_ms = k_uptime_get_32(),
	};
}

static int run_command(const struct loox_command *command, struct loox_mesh_state *state)
{
	switch (command->op) {
	case LOOX_OP_REFRESH:
	case LOOX_OP_READ:
		return loox_mesh_get(state);
	case LOOX_OP_SET_ON:
		return loox_mesh_set_on(command->on, command->transition_ms, state);
	case LOOX_OP_SET_LEVEL:
		return loox_mesh_set_level(mesh_level(command->level), command->with_onoff,
					   command->transition_ms, state);
	}

	return -EINVAL;
}

static void rest_bluetooth(void)
{
	int err = loox_mesh_rest();

	if (err) {
		LOG_WRN("Bluetooth did not rest: %d", err);
	}
}

/* Repeats an unanswered command in new windows. */
static int run_patiently(const struct loox_command *command, struct loox_mesh_state *state)
{
	unsigned int lost = 0;
	int err;

	for (int window = 1;; window++) {
		err = run_command(command, state);
		lost += state->lost;
		if (err != -ETIMEDOUT || command->op == LOOX_OP_REFRESH ||
		    window == COMMAND_WINDOWS) {
			break;
		}
		rest_bluetooth();
		k_sleep(ZIGBEE_BREATH);
		/* A newer command replaces this one. */
		if (k_msgq_num_used_get(&commands)) {
			break;
		}
	}
	state->lost = MIN(lost, UINT8_MAX);

	return err;
}

/* Returns whether the light answered. */
static bool run_and_track(const struct loox_command *command, struct light *light)
{
	struct loox_mesh_state status = {0};
	int err = run_patiently(command, &status);
	unsigned int took_ms = k_uptime_get_32() - command->accepted_ms;

	if (!err) {
		light->confirmed = status;
		light->known = true;
		if (status.actual) {
			light->last_level = MAX(1, zigbee_level(status.actual));
		}
		if (command->op != LOOX_OP_REFRESH) {
			report(light, took_ms);
		}
	} else if (command->op != LOOX_OP_REFRESH || err != -ETIMEDOUT) {
		LOG_WRN("Mesh operation %d failed: %d after %u ms", command->op, err, took_ms);
	}

	/* A failed command republishes the old state. */
	if (light->known && (!err || command->op != LOOX_OP_REFRESH)) {
		light->unpublished = true;
	}

	return !err;
}

static void bridge_thread(void *unused1, void *unused2, void *unused3)
{
	const struct loox_command first_refresh = {.op = LOOX_OP_REFRESH};
	struct light light = {.last_level = LOOX_LEVEL_MAX};
	int err = loox_zigbee_init();

	ARG_UNUSED(unused1);
	ARG_UNUSED(unused2);
	ARG_UNUSED(unused3);
	if (err) {
		LOG_ERR("Zigbee initialization failed: %d", err);
		return;
	}

	/* Mesh init loads settings; Zigbee registers first. */
	err = loox_mesh_init();
	if (err) {
		LOG_ERR("Mesh initialization failed: %d", err);
		return;
	}
	loox_zigbee_start();
	/* Read the light's state right away. */
	(void)loox_submit(&first_refresh);

	for (;;) {
		struct loox_command command;
		bool answered;

		wait_command(&command);
		/* A burst shares one window until a failure. */
		do {
			coalesce(&command);
			answered = run_and_track(&command, &light);
		} while (answered && !k_msgq_get(&commands, &command, K_NO_WAIT));

		rest_bluetooth();
		/* Zigbee reports once the radio is free. */
		if (light.unpublished) {
			loox_zigbee_publish(light.confirmed.on, light.last_level);
			light.unpublished = false;
		}
	}
}

K_THREAD_DEFINE(bridge_worker, BRIDGE_STACK_SIZE, bridge_thread, NULL, NULL, NULL,
		BRIDGE_PRIORITY, 0, BRIDGE_START_DELAY_MS);
