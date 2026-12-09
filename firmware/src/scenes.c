/* Nordic's scene library plus serial access. */
#include <errno.h>

#include "loox_scenes.h"
#include "loox_zigbee.h"

/* These replace the library's Kconfig options. */
#define CONFIG_ZIGBEE_SCENES_ENDPOINT LOOX_ZIGBEE_ENDPOINT
/* The default of 3 fills quickly. */
#define CONFIG_ZIGBEE_SCENE_TABLE_SIZE 16
#define CONFIG_ZIGBEE_SCENES_LOG_LEVEL LOG_LEVEL_INF

/* Its table is private: compile here. */
#include <zigbee_zcl_scenes.c>

BUILD_ASSERT(!IS_ENABLED(CONFIG_ZIGBEE_SCENES), "The library already compiles here");

/* settings_subsys_init() drops handlers registered earlier. */
SETTINGS_STATIC_HANDLER_DEFINE(loox_scenes, ZIGBEE_SETTINGS_SUBSYS_NAME, NULL, scenes_table_set,
			       NULL, NULL);

/* The library's own save hides failures. */
static int save_table(void)
{
	return settings_save_one(ZIGBEE_SETTINGS_FULL_NAME_SCENES_TABLE, scenes_table,
				 sizeof(scenes_table));
}

static struct scene_table_on_off_entry *stored_entry(uint16_t group, uint8_t id)
{
	zb_uint8_t idx = scene_table_get_entry(group, id);

	if (idx == 0xFF ||
	    scenes_table[idx].common.group_id == ZB_ZCL_SCENES_FREE_SCENE_TABLE_RECORD) {
		return NULL;
	}

	return &scenes_table[idx];
}

bool loox_table_next(unsigned int *cursor, struct loox_scene *scene)
{
	while (*cursor < ARRAY_SIZE(scenes_table)) {
		const struct scene_table_on_off_entry *entry = &scenes_table[(*cursor)++];

		if (entry->common.group_id == ZB_ZCL_SCENES_FREE_SCENE_TABLE_RECORD) {
			continue;
		}
		*scene = (struct loox_scene){
			.group = entry->common.group_id,
			.id = entry->common.scene_id,
			.has_on = entry->on_off.has_on_off,
			.on = entry->on_off.on_off,
			.has_level = entry->level_control.has_current_level,
			.level = entry->level_control.current_level,
		};
		return true;
	}

	return false;
}

int loox_table_put(const struct loox_scene *scene)
{
	zb_uint8_t idx = scene_table_get_entry(scene->group, scene->id);

	if (scene->group == ZB_ZCL_SCENES_FREE_SCENE_TABLE_RECORD) {
		return -EINVAL;
	}
	if (idx == 0xFF) {
		return -ENOMEM;
	}
	scenes_table[idx] = (struct scene_table_on_off_entry){
		.common = {
			.group_id = scene->group,
			.scene_id = scene->id,
		},
		.on_off = {
			.has_on_off = scene->has_on ? ZB_TRUE : ZB_FALSE,
			.on_off = scene->on,
		},
		.level_control = {
			.has_current_level = scene->has_level ? ZB_TRUE : ZB_FALSE,
			.current_level = scene->level,
		},
	};

	return save_table();
}

int loox_table_drop(uint16_t group, uint8_t id)
{
	struct scene_table_on_off_entry *entry = stored_entry(group, id);

	if (!entry) {
		return -ENOENT;
	}
	*entry = (struct scene_table_on_off_entry){
		.common = { .group_id = ZB_ZCL_SCENES_FREE_SCENE_TABLE_RECORD },
	};

	return save_table();
}

int loox_table_apply(uint16_t group, uint8_t id)
{
	struct scene_table_on_off_entry *entry = stored_entry(group, id);

	if (!entry) {
		return -ENOENT;
	}
	recall_scene(entry);

	return 0;
}
