/* Zigbee Dimmable Light endpoint.  Cluster declarations follow Nordic's
 * light_bulb sample and its zb_dimmable_light.h endpoint definition.
 */
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zboss_api.h>
#include <zboss_api_addons.h>
#include <zb_nrf_platform.h>
#include <zigbee/zigbee_app_utils.h>
#include <zigbee/zigbee_zcl_scenes.h>
#include "zb_dimmable_light.h"
#include "loox_bridge.h"
#include "loox_zigbee.h"

LOG_MODULE_REGISTER(loox_zigbee, LOG_LEVEL_INF);

#define MANUFACTURER "Loox5"
#define MODEL "Loox5 Mesh Bridge"

static struct {
	zb_zcl_basic_attrs_ext_t basic;
	zb_zcl_identify_attrs_t identify;
	zb_zcl_scenes_attrs_t scenes;
	zb_zcl_groups_attrs_t groups;
	zb_zcl_on_off_attrs_t on_off;
	zb_zcl_level_control_attrs_t level;
} attrs;

ZB_ZCL_DECLARE_IDENTIFY_ATTRIB_LIST(identify_attrs, &attrs.identify.identify_time);
ZB_ZCL_DECLARE_GROUPS_ATTRIB_LIST(groups_attrs, &attrs.groups.name_support);
ZB_ZCL_DECLARE_SCENES_ATTRIB_LIST(scenes_attrs, &attrs.scenes.scene_count,
	&attrs.scenes.current_scene, &attrs.scenes.current_group,
	&attrs.scenes.scene_valid, &attrs.scenes.name_support);
ZB_ZCL_DECLARE_BASIC_ATTRIB_LIST_EXT(basic_attrs, &attrs.basic.zcl_version,
	&attrs.basic.app_version, &attrs.basic.stack_version, &attrs.basic.hw_version,
	attrs.basic.mf_name, attrs.basic.model_id, attrs.basic.date_code,
	&attrs.basic.power_source, attrs.basic.location_id, &attrs.basic.ph_env,
	attrs.basic.sw_ver);
ZB_ZCL_DECLARE_ON_OFF_ATTRIB_LIST(on_off_attrs, &attrs.on_off.on_off);
ZB_ZCL_DECLARE_LEVEL_CONTROL_ATTRIB_LIST(level_attrs, &attrs.level.current_level,
	&attrs.level.remaining_time);
ZB_DECLARE_DIMMABLE_LIGHT_CLUSTER_LIST(light_clusters, basic_attrs, identify_attrs,
	groups_attrs, scenes_attrs, on_off_attrs, level_attrs);
ZB_DECLARE_DIMMABLE_LIGHT_EP(light_ep, LOOX_ZIGBEE_ENDPOINT, light_clusters);
ZBOSS_DECLARE_DEVICE_CTX_1_EP(light_ctx, light_ep);

/* Publish on the ZBOSS thread; callers can be arbitrary Zephyr threads. */
static struct k_spinlock state_lock;
static bool pending_on;
static uint8_t pending_level;
/* Accessed only from ZBOSS callbacks. */
static bool publishing;
static bool level_with_onoff;

/* Longest payload shown, in bytes. */
#define FRAME_SHOWN 96U

static const char *const deliveries[] = {
	[ZB_APS_DELIVERY_UNICAST] = "Direct",
	[ZB_APS_DELIVERY_BROADCAST] = "Broadcast",
	[ZB_APS_DELIVERY_GROUP] = "Group",
};

/* Shows each frame the controller sends. */
static void log_frame(zb_bufid_t bufid, const zb_zcl_parsed_hdr_t *hdr)
{
	char payload[2 * FRAME_SHOWN + 1];
	size_t length = MIN(zb_buf_len(bufid), FRAME_SHOWN);
	const char *delivery =
		deliveries[ZB_APS_FC_GET_DELIVERY_MODE(ZB_ZCL_PARSED_HDR_SHORT_DATA(hdr).fc)];

	bin2hex(zb_buf_begin(bufid), length, payload, sizeof(payload));
	LOG_INF("%s from 0x%04x: cluster 0x%04x %s 0x%02x seq %u [%s]",
		delivery ? delivery : "Other",
		ZB_ZCL_PARSED_HDR_SHORT_DATA(hdr).source.u.short_addr, hdr->cluster_id,
		hdr->is_common_command ? "general" : "command", hdr->cmd_id, hdr->seq_number,
		payload);
}

/* Runs before ZBOSS handles the frame. */
static zb_uint8_t endpoint_cb(zb_uint8_t bufid)
{
	zb_zcl_parsed_hdr_t hdr;
	ZB_ZCL_COPY_PARSED_HEADER(bufid, &hdr);
	log_frame(bufid, &hdr);
	if (!hdr.is_common_command && hdr.cluster_id == ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL &&
	    hdr.cmd_direction == ZB_ZCL_FRAME_DIRECTION_TO_SRV) {
		switch (hdr.cmd_id) {
		case 0x00: /* Move to level */
		case 0x01: /* Move */
		case 0x02: /* Step */
		case 0x03: /* Stop */
			level_with_onoff = false;
			break;
		case 0x04: /* Move to level with On/Off */
		case 0x05: /* Move with On/Off */
		case 0x06: /* Step with On/Off */
		case 0x07: /* Stop with On/Off */
			level_with_onoff = true;
			break;
		default:
			break;
		}
	}
	return ZB_FALSE;
}

static void publish_cb(zb_uint8_t unused)
{
	k_spinlock_key_t key = k_spin_lock(&state_lock);
	zb_uint8_t on = pending_on ? ZB_TRUE : ZB_FALSE;
	zb_uint8_t level = pending_level;
	k_spin_unlock(&state_lock, key);
	ZVUNUSED(unused);
	publishing = true;
	ZB_ZCL_SET_ATTRIBUTE(LOOX_ZIGBEE_ENDPOINT, ZB_ZCL_CLUSTER_ID_ON_OFF,
		ZB_ZCL_CLUSTER_SERVER_ROLE, ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID, &on, ZB_FALSE);
	ZB_ZCL_SET_ATTRIBUTE(LOOX_ZIGBEE_ENDPOINT, ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL,
		ZB_ZCL_CLUSTER_SERVER_ROLE, ZB_ZCL_ATTR_LEVEL_CONTROL_CURRENT_LEVEL_ID,
		&level, ZB_FALSE);
	publishing = false;
}

void loox_zigbee_publish(bool on, uint8_t level)
{
	k_spinlock_key_t key = k_spin_lock(&state_lock);
	pending_on = on;
	pending_level = MIN(level, LOOX_LEVEL_MAX);
	k_spin_unlock(&state_lock, key);
	if (ZB_SCHEDULE_APP_CALLBACK(publish_cb, 0) != RET_OK) {
		LOG_ERR("Could not schedule Zigbee state publication");
	}
}

static void light_cb(zb_bufid_t bufid)
{
	zb_zcl_device_callback_param_t *p =
		ZB_BUF_GET_PARAM(bufid, zb_zcl_device_callback_param_t);
	struct loox_command command = {0};
	bool submit = false;

	p->status = RET_OK;
	if (publishing) {
		return;
	}
	if (p->endpoint != LOOX_ZIGBEE_ENDPOINT) {
		p->status = RET_NOT_IMPLEMENTED;
		return;
	}
	if (p->device_cb_id == ZB_ZCL_LEVEL_CONTROL_SET_VALUE_CB_ID) {
		zb_uint16_t level = p->cb_param.level_control_set_value_param.new_value;
		if (level > LOOX_LEVEL_MAX) {
			p->status = RET_ERROR;
			return;
		}
		command.op = LOOX_OP_SET_LEVEL;
		command.level = (uint8_t)level;
		command.with_onoff = level_with_onoff;
		submit = true;
	} else if (p->device_cb_id == ZB_ZCL_SET_ATTR_VALUE_CB_ID) {
		if (p->cb_param.set_attr_value_param.cluster_id == ZB_ZCL_CLUSTER_ID_ON_OFF &&
		    p->cb_param.set_attr_value_param.attr_id == ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID) {
			command.op = LOOX_OP_SET_ON;
			command.on = p->cb_param.set_attr_value_param.values.data8 != 0;
			submit = true;
		} else if (p->cb_param.set_attr_value_param.cluster_id == ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL &&
			   p->cb_param.set_attr_value_param.attr_id == ZB_ZCL_ATTR_LEVEL_CONTROL_CURRENT_LEVEL_ID) {
			command.op = LOOX_OP_SET_LEVEL;
			command.level = p->cb_param.set_attr_value_param.values.data16;
			submit = true;
		}
	} else if (!zcl_scenes_cb(bufid)) {
		p->status = RET_NOT_IMPLEMENTED;
	}
	if (submit && loox_submit(&command) != 0) {
		p->status = RET_ERROR;
		LOG_WRN("Bridge command queue full");
	}
}

/* ZBOSS resets the poll interval on joining. */
static bool joined_by(zb_zdo_app_signal_type_t signal)
{
	return signal == ZB_BDB_SIGNAL_STEERING || signal == ZB_BDB_SIGNAL_DEVICE_REBOOT ||
	       signal == ZB_BDB_SIGNAL_TC_REJOIN_DONE;
}

void zboss_signal_handler(zb_bufid_t bufid)
{
	zb_zdo_app_signal_type_t signal = zb_get_app_signal(bufid, NULL);
	zb_ret_t status = ZB_GET_APP_SIGNAL_STATUS(bufid);
	zb_ret_t ret = zigbee_default_signal_handler(bufid);

	if (ret != RET_OK) {
		LOG_WRN("Zigbee signal failed: %d", ret);
	}
	if (status == RET_OK && joined_by(signal)) {
		zb_zdo_pim_set_long_poll_interval(LOOX_ZIGBEE_POLL_MS);
	}
	if (bufid) {
		zb_buf_free(bufid);
	}
}

int loox_zigbee_init(void)
{
	attrs.basic.zcl_version = ZB_ZCL_VERSION;
	attrs.basic.app_version = 1;
	attrs.basic.stack_version = 1;
	attrs.basic.hw_version = 1;
	attrs.basic.power_source = ZB_ZCL_BASIC_POWER_SOURCE_DC_SOURCE;
	attrs.basic.ph_env = ZB_ZCL_BASIC_ENV_UNSPECIFIED;
	ZB_ZCL_SET_STRING_VAL(attrs.basic.mf_name, MANUFACTURER,
		ZB_ZCL_STRING_CONST_SIZE(MANUFACTURER));
	ZB_ZCL_SET_STRING_VAL(attrs.basic.model_id, MODEL,
		ZB_ZCL_STRING_CONST_SIZE(MODEL));
	attrs.identify.identify_time = ZB_ZCL_IDENTIFY_IDENTIFY_TIME_DEFAULT_VALUE;
	attrs.level.current_level = LOOX_LEVEL_MAX;
	attrs.level.remaining_time = ZB_ZCL_LEVEL_CONTROL_REMAINING_TIME_DEFAULT_VALUE;
	ZB_ZCL_REGISTER_DEVICE_CB(light_cb);
	ZB_AF_REGISTER_DEVICE_CTX(&light_ctx);
	ZB_AF_SET_ENDPOINT_HANDLER(LOOX_ZIGBEE_ENDPOINT, endpoint_cb);
	zcl_scenes_init();
	return 0;
}

void loox_zigbee_start(void)
{
	/* Polling leaves the radio to Bluetooth. */
	zigbee_configure_sleepy_behavior(true);
	zigbee_enable();
}

void loox_zigbee_join(void)
{
	user_input_indicate();
}
