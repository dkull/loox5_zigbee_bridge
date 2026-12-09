/* Serial requests run on Zigbee's thread. */
#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zboss_api.h>
#include <zb_nrf_platform.h>

#include "loox_admin.h"
#include "loox_bridge.h"
#include "loox_scenes.h"
#include "loox_zigbee.h"

LOG_MODULE_DECLARE(loox_bridge, LOG_LEVEL_INF);

enum admin_op {
	ADMIN_SCENE_SET,
	ADMIN_SCENE_CLEAR,
	ADMIN_SCENE_RECALL,
	ADMIN_SCENE_RECALL_ANY,
	ADMIN_SCENE_LIST,
	ADMIN_GROUP_LIST,
};

struct admin_request {
	enum admin_op op;
	struct loox_scene scene;
};

K_MSGQ_DEFINE(admin_requests, sizeof(struct admin_request), 4, 4);

static void show(const struct loox_scene *scene)
{
	if (scene->has_on && !scene->on) {
		LOG_INF("Scene %u/%u: off", scene->group, scene->id);
	} else if (scene->has_level) {
		LOG_INF("Scene %u/%u: %u%%", scene->group, scene->id,
			loox_percent_from_level(scene->level));
	} else {
		LOG_INF("Scene %u/%u: on", scene->group, scene->id);
	}
}

static void set_scene(const struct loox_scene *scene)
{
	int err = loox_table_put(scene);

	if (!err) {
		show(scene);
		/* A group recall needs membership too. */
		if (scene->group &&
		    !zb_aps_is_endpoint_in_group(scene->group, LOOX_ZIGBEE_ENDPOINT)) {
			LOG_WRN("Bridge is not in group %u", scene->group);
		}
	} else if (err == -ENOMEM) {
		LOG_WRN("Scene table full, clear one first");
	} else {
		LOG_WRN("Scene table not saved: %d", err);
	}
}

static void clear_scene(const struct loox_scene *scene)
{
	int err = loox_table_drop(scene->group, scene->id);

	if (err == -ENOENT) {
		LOG_WRN("Scene %u/%u is not stored", scene->group, scene->id);
	} else if (err) {
		LOG_WRN("Scene table not saved: %d", err);
	} else {
		LOG_INF("Scene %u/%u cleared", scene->group, scene->id);
	}
}

/* The light's answer follows separately. */
static void recall_scene_by(const struct loox_scene *scene)
{
	if (loox_table_apply(scene->group, scene->id)) {
		LOG_WRN("Scene %u/%u is not stored", scene->group, scene->id);
	}
}

static void recall_any(uint8_t id)
{
	struct loox_scene scene;
	struct loox_scene found;
	unsigned int cursor = 0;
	unsigned int matches = 0;

	while (loox_table_next(&cursor, &scene)) {
		if (scene.id == id) {
			found = scene;
			matches++;
		}
	}
	if (matches == 1) {
		recall_scene_by(&found);
	} else if (!matches) {
		LOG_WRN("Scene %u is not stored", id);
	} else {
		LOG_WRN("Scene %u is in several groups; name one", id);
	}
}

static void list_scenes(void)
{
	struct loox_scene scene;
	unsigned int cursor = 0;
	bool any = false;

	while (loox_table_next(&cursor, &scene)) {
		show(&scene);
		any = true;
	}
	if (!any) {
		LOG_INF("No scenes stored");
	}
}

/* ZBOSS offers no list of groups. */
static void list_groups(void)
{
	bool any = false;

	for (uint32_t group = 1; group <= LOOX_GROUP_MAX; group++) {
		if (zb_aps_is_endpoint_in_group(group, LOOX_ZIGBEE_ENDPOINT)) {
			LOG_INF("Group %u", group);
			any = true;
		}
	}
	if (!any) {
		LOG_INF("Not in any group");
	}
}

static void serve(zb_uint8_t unused)
{
	struct admin_request request;

	ZVUNUSED(unused);
	while (!k_msgq_get(&admin_requests, &request, K_NO_WAIT)) {
		switch (request.op) {
		case ADMIN_SCENE_SET:
			set_scene(&request.scene);
			break;
		case ADMIN_SCENE_CLEAR:
			clear_scene(&request.scene);
			break;
		case ADMIN_SCENE_RECALL:
			recall_scene_by(&request.scene);
			break;
		case ADMIN_SCENE_RECALL_ANY:
			recall_any(request.scene.id);
			break;
		case ADMIN_SCENE_LIST:
			list_scenes();
			break;
		case ADMIN_GROUP_LIST:
			list_groups();
			break;
		}
	}
}

static void ask(enum admin_op op, const struct loox_scene *scene)
{
	const struct admin_request request = {.op = op, .scene = *scene};

	if (k_msgq_put(&admin_requests, &request, K_NO_WAIT) ||
	    ZB_SCHEDULE_APP_CALLBACK(serve, 0) != RET_OK) {
		LOG_WRN("Zigbee busy, try again");
	}
}

void loox_scene_set(uint16_t group, uint8_t id, unsigned int percent)
{
	/* An off scene carries no level. */
	ask(ADMIN_SCENE_SET, &(struct loox_scene){
		.group = group,
		.id = id,
		.has_on = true,
		.on = percent > 0,
		.has_level = percent > 0,
		.level = loox_level_from_percent(percent),
	});
}

void loox_scene_clear(uint16_t group, uint8_t id)
{
	ask(ADMIN_SCENE_CLEAR, &(struct loox_scene){.group = group, .id = id});
}

void loox_scene_recall(uint16_t group, uint8_t id)
{
	ask(ADMIN_SCENE_RECALL, &(struct loox_scene){.group = group, .id = id});
}

void loox_scene_recall_any(uint8_t id)
{
	ask(ADMIN_SCENE_RECALL_ANY, &(struct loox_scene){.id = id});
}

void loox_scene_list(void)
{
	ask(ADMIN_SCENE_LIST, &(struct loox_scene){0});
}

void loox_group_list(void)
{
	ask(ADMIN_GROUP_LIST, &(struct loox_scene){0});
}
