/* Serial commands; the README lists them. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <hal/nrf_power.h>
#include <zephyr/console/console.h>
#include <zephyr/debug/thread_analyzer.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/reboot.h>

#include "loox_admin.h"
#include "loox_bridge.h"
#include "loox_zigbee.h"

LOG_MODULE_DECLARE(loox_bridge, LOG_LEVEL_INF);

#define SCENE_ID_MAX UINT8_MAX
/* Adafruit bootloader: stay in UF2 mode. */
#define UF2_RESET_MAGIC 0x57U
/* Recovery must outrank a stuck stack. */
#define CONSOLE_PRIORITY K_HIGHEST_APPLICATION_THREAD_PRIO
#define CONSOLE_STACK_SIZE 2048

static const char *skip_blanks(const char *text)
{
	while (*text == ' ' || *text == '\t') {
		text++;
	}

	return text;
}

static bool at_end(const char *text)
{
	return *skip_blanks(text) == '\0';
}

/* Returns the text after one word. */
static const char *after_word(const char *text, const char *word)
{
	size_t length = strlen(word);
	char next;

	text = skip_blanks(text);
	if (strncasecmp(text, word, length)) {
		return NULL;
	}
	next = text[length];

	return next == ' ' || next == '\t' || next == '\0' ? text + length : NULL;
}

static bool is_word(const char *text, const char *word)
{
	const char *rest = after_word(text, word);

	return rest && at_end(rest);
}

/* Reads one number, stepping past it. */
static int take_number(const char **text, unsigned int max, unsigned int *value)
{
	const char *start = skip_blanks(*text);
	const char *end;

	*value = 0;
	for (end = start; *end >= '0' && *end <= '9'; end++) {
		*value = *value * 10U + (*end - '0');
		if (*value > max) {
			return -EINVAL;
		}
	}
	if (end == start) {
		return -EINVAL;
	}
	*text = end;

	return 0;
}

/* "off" reads as zero percent. */
static int parse_percent(const char *text, unsigned int *percent)
{
	*percent = 0;
	if (is_word(text, "off")) {
		return 0;
	}

	return take_number(&text, LOOX_PERCENT_MAX, percent) || !at_end(text) ? -EINVAL : 0;
}

/* Reads a group, then a scene id. */
static int take_scene(const char **text, unsigned int *group, unsigned int *id)
{
	return take_number(text, LOOX_GROUP_MAX, group) ||
	       take_number(text, SCENE_ID_MAX, id) ? -EINVAL : 0;
}

static void enter_bootloader(void)
{
	LOG_INF("Restarting into the bootloader");
	/* Let the log line leave first. */
	k_sleep(K_MSEC(200));
	nrf_power_gpregret_set(NRF_POWER, 0, UF2_RESET_MAGIC);
	sys_reboot(SYS_REBOOT_COLD);
}

/* Handles what follows the word "scene". */
static int run_scene(const char *args)
{
	const char *rest;
	unsigned int group;
	unsigned int id;
	unsigned int percent;

	if (is_word(args, "list")) {
		loox_scene_list();
		return 0;
	}
	rest = after_word(args, "recall");
	if (rest && !take_number(&rest, LOOX_GROUP_MAX, &group)) {
		if (at_end(rest) && group <= SCENE_ID_MAX) {
			/* A lone number names the scene. */
			loox_scene_recall_any(group);
			return 0;
		}
		if (!take_number(&rest, SCENE_ID_MAX, &id) && at_end(rest)) {
			loox_scene_recall(group, id);
			return 0;
		}
		return -EINVAL;
	}
	rest = after_word(args, "clear");
	if (rest && !take_scene(&rest, &group, &id) && at_end(rest)) {
		loox_scene_clear(group, id);
		return 0;
	}
	rest = after_word(args, "set");
	if (rest && !take_scene(&rest, &group, &id) && !parse_percent(rest, &percent)) {
		loox_scene_set(group, id, percent);
		return 0;
	}

	return -EINVAL;
}

/* Zero percent switches the light off. */
static int submit_percent(unsigned int percent)
{
	if (!percent) {
		return loox_submit(&(struct loox_command){ .op = LOOX_OP_SET_ON });
	}

	return loox_submit(&(struct loox_command){
		.op = LOOX_OP_SET_LEVEL,
		.with_onoff = true,
		.level = loox_level_from_percent(percent),
	});
}

static int submit_light(const char *line)
{
	unsigned int percent;

	if (is_word(line, "state")) {
		return loox_submit(&(struct loox_command){ .op = LOOX_OP_READ });
	}
	if (is_word(line, "on")) {
		return loox_submit(&(struct loox_command){ .op = LOOX_OP_SET_ON, .on = true });
	}
	if (parse_percent(line, &percent)) {
		return -EINVAL;
	}

	return submit_percent(percent);
}

static void run_line(const char *line)
{
	const char *rest;
	int err;

	if (at_end(line)) {
		return;
	}
	if (is_word(line, "bootloader")) {
		enter_bootloader();
	}
	if (is_word(line, "join")) {
		loox_zigbee_join();
		LOG_INF("Zigbee join requested");
		return;
	}
	if (IS_ENABLED(CONFIG_THREAD_ANALYZER) && is_word(line, "threads")) {
		thread_analyzer_print(0);
		return;
	}
	if (is_word(line, "scenes")) {
		loox_scene_list();
		return;
	}
	rest = after_word(line, "scene");
	if (rest) {
		if (run_scene(rest)) {
			LOG_WRN("Use: scene list|set|clear|recall <group> <id> [0-100|off]");
		}
		return;
	}
	rest = after_word(line, "groups");
	if (rest) {
		if (at_end(rest) || is_word(rest, "list")) {
			loox_group_list();
		} else {
			LOG_WRN("Use: groups list");
		}
		return;
	}

	err = submit_light(line);
	if (err == -EINVAL) {
		LOG_WRN("Use 0-100, on, off, state, scene or groups");
	} else if (err) {
		LOG_WRN("Bridge busy, try again");
	}
}

static void console_thread(void *unused1, void *unused2, void *unused3)
{
	ARG_UNUSED(unused1);
	ARG_UNUSED(unused2);
	ARG_UNUSED(unused3);

	console_getline_init();
	for (;;) {
		run_line(console_getline());
	}
}

K_THREAD_DEFINE(loox_console, CONSOLE_STACK_SIZE, console_thread, NULL, NULL, NULL,
		CONSOLE_PRIORITY, 0, 0);
