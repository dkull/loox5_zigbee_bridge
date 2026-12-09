#include "loox_mesh.h"
#include <loox_credentials.h>

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/mesh.h>
#include <zephyr/bluetooth/mesh/cfg.h>
#include <bluetooth/mesh/gen_onoff_cli.h>
#include <bluetooth/mesh/lightness_cli.h>

/* Longest wait for one answer. */
#define PATIENCE_MS 2000
#define ATTEMPTS (PATIENCE_MS / CONFIG_BT_MESH_MOD_ACKD_TIMEOUT_BASE)
BUILD_ASSERT(ATTEMPTS > 0, "Reply timeout exceeds the patience");
/* The sequence number must survive restarts. */
BUILD_ASSERT(IS_ENABLED(CONFIG_SETTINGS_NVS), "Mesh state needs the NVS settings backend");

/* Calls are serialized: Nordic model acknowledged transactions share state. */
K_MUTEX_DEFINE(mesh_lock);
static bool ready;
static bool init_attempted;
/* Suspended while Zigbee owns the radio. */
static bool resting;
/* Link quality of the running operation. */
static int8_t last_rssi;
static uint8_t lost;

static void heard_onoff(struct bt_mesh_onoff_cli *cli, struct bt_mesh_msg_ctx *ctx,
			const struct bt_mesh_onoff_status *status)
{
	ARG_UNUSED(cli);
	ARG_UNUSED(status);
	last_rssi = ctx->recv_rssi;
}

static void heard_level(struct bt_mesh_lightness_cli *cli, struct bt_mesh_msg_ctx *ctx,
			const struct bt_mesh_lightness_status *status)
{
	ARG_UNUSED(cli);
	ARG_UNUSED(status);
	last_rssi = ctx->recv_rssi;
}

static const struct bt_mesh_lightness_cli_handlers level_handlers = {
	.light_status = heard_level,
};
static struct bt_mesh_onoff_cli onoff_cli = BT_MESH_ONOFF_CLI_INIT(heard_onoff);
static struct bt_mesh_lightness_cli light_cli = BT_MESH_LIGHTNESS_CLI_INIT(&level_handlers);

static const struct bt_mesh_model models[] = {
	BT_MESH_MODEL_CFG_SRV,
	BT_MESH_MODEL_ONOFF_CLI(&onoff_cli),
	BT_MESH_MODEL_LIGHTNESS_CLI(&light_cli),
};
static const struct bt_mesh_elem elements[] = {
	BT_MESH_ELEM(0, models, BT_MESH_MODEL_NONE),
};
static const struct bt_mesh_comp composition = {
	.cid = 0x0059,
	.elem = elements,
	.elem_count = ARRAY_SIZE(elements),
};
static const uint8_t uuid[16] = { 0x6c, 0x6f, 0x6f, 0x78 };
static const struct bt_mesh_prov provisioning = { .uuid = uuid };

static struct bt_mesh_msg_ctx target(void)
{
	return (struct bt_mesh_msg_ctx) {
		.net_idx = LOOX_NET_IDX,
		.app_idx = LOOX_APP_IDX,
		.addr = LOOX_LIGHT_ADDR,
		.send_ttl = BT_MESH_TTL_DEFAULT,
	};
}

/* Repeats an exchange the light left unanswered. */
#define RETRIED(ctx, call) ({                                                  \
	int err_ = -ETIMEDOUT;                                                 \
	for (int try_ = 0; try_ < ATTEMPTS && err_ == -ETIMEDOUT; try_++) {    \
		struct bt_mesh_msg_ctx ctx = target();                         \
		err_ = (call);                                                 \
		lost += err_ == -ETIMEDOUT;                                    \
	}                                                                      \
	err_; })

int loox_mesh_init(void)
{
	int err;

	k_mutex_lock(&mesh_lock, K_FOREVER);
	if (ready) {
		k_mutex_unlock(&mesh_lock);
		return 0;
	}
	/* A partial stack initialization cannot safely be repeated in-process. */
	if (init_attempted) {
		k_mutex_unlock(&mesh_lock);
		return -EALREADY;
	}
	init_attempted = true;
	if (!BT_MESH_ADDR_IS_UNICAST(LOOX_BRIDGE_ADDR) ||
	    !BT_MESH_ADDR_IS_UNICAST(LOOX_LIGHT_ADDR) ||
	    LOOX_BRIDGE_ADDR == LOOX_LIGHT_ADDR ||
	    LOOX_NET_IDX > 0xfff || LOOX_APP_IDX > 0xfff) {
		err = -EINVAL;
		goto out;
	}
	err = bt_enable(NULL);
	if (err) goto out;
	err = bt_mesh_init(&provisioning, &composition);
	if (err) goto out;
	err = settings_load();
	if (err) goto out;
	if (!bt_mesh_is_provisioned()) {
		err = bt_mesh_provision(loox_net_key, LOOX_NET_IDX,
			LOOX_IV_UPDATE ? 0x02 : 0, LOOX_IV_INDEX,
			LOOX_BRIDGE_ADDR, loox_dev_key);
		if (err) goto out;
	}
	if (elements[0].rt->addr != LOOX_BRIDGE_ADDR ||
	    !bt_mesh_subnet_exists(LOOX_NET_IDX)) {
		err = -EINVAL;
		goto out;
	}
	/* On an existing index this compares the key; it does not create one. */
	if (bt_mesh_subnet_add(LOOX_NET_IDX, loox_net_key)) {
		err = -EINVAL;
		goto out;
	}
	/* Adding an existing identical key succeeds; mismatched keys fail. */
	if (bt_mesh_app_key_add(LOOX_APP_IDX, LOOX_NET_IDX, loox_app_key)) {
		err = -EINVAL;
		goto out;
	}
	/* Restore bindings each boot; the key itself is stored by the stack. */
	if (!onoff_cli.model || !light_cli.model || !onoff_cli.model->keys_cnt ||
	    !light_cli.model->keys_cnt) {
		err = -EINVAL;
		goto out;
	}
	onoff_cli.model->keys[0] = LOOX_APP_IDX;
	light_cli.model->keys[0] = LOOX_APP_IDX;
	ready = true;
out:
	k_mutex_unlock(&mesh_lock);
	return err;
}

/* Callers hold mesh_lock. */
static int begin(void)
{
	int err;

	lost = 0;
	if (!ready) {
		return -EAGAIN;
	}
	if (!resting) {
		return 0;
	}
	err = bt_mesh_resume();
	if (err && err != -EALREADY) {
		return err;
	}
	resting = false;
	return 0;
}

int loox_mesh_rest(void)
{
	int err = 0;

	k_mutex_lock(&mesh_lock, K_FOREVER);
	if (ready && !resting) {
		err = bt_mesh_suspend();
		if (!err || err == -EALREADY) {
			resting = true;
			err = 0;
		}
	}
	k_mutex_unlock(&mesh_lock);
	return err;
}

static void fill(struct loox_mesh_state *state, bool on, uint16_t actual)
{
	*state = (struct loox_mesh_state){
		.on = on,
		.actual = actual,
		.rssi = last_rssi,
		.lost = lost,
	};
}

/* A failure still reports its lost exchanges. */
static int finish(int err, struct loox_mesh_state *state)
{
	if (err) {
		*state = (struct loox_mesh_state){ .lost = lost };
	}
	k_mutex_unlock(&mesh_lock);
	return err;
}

/* An unread level stays zero. */
static void fill_level(struct loox_mesh_state *state, bool on)
{
	struct bt_mesh_lightness_status level = {0};

	if (on) {
		(void)RETRIED(ctx, bt_mesh_lightness_cli_light_get(&light_cli, &ctx, &level));
	}
	fill(state, on, level.target);
}

/* Statuses name the target, not the fade. */
static int read_state(struct loox_mesh_state *state)
{
	struct bt_mesh_onoff_status onoff = {0};
	int err = RETRIED(ctx, bt_mesh_onoff_cli_get(&onoff_cli, &ctx, &onoff));

	if (!err) {
		fill_level(state, onoff.target_on_off);
	}
	return err;
}

int loox_mesh_get(struct loox_mesh_state *state)
{
	int err;
	if (!state) return -EINVAL;
	k_mutex_lock(&mesh_lock, K_FOREVER);
	err = begin();
	if (!err) err = read_state(state);
	return finish(err, state);
}

/* The light's answer to a Set confirms it. */
int loox_mesh_set_on(bool on, uint16_t transition_ms, struct loox_mesh_state *state)
{
	struct bt_mesh_model_transition trans = { .time = transition_ms };
	struct bt_mesh_onoff_set set = { .on_off = on, .transition = &trans };
	struct bt_mesh_onoff_status rsp = {0};
	int err;
	if (!state) return -EINVAL;
	k_mutex_lock(&mesh_lock, K_FOREVER);
	err = begin();
	if (!err) err = RETRIED(ctx, bt_mesh_onoff_cli_set(&onoff_cli, &ctx, &set, &rsp));
	if (!err && rsp.target_on_off != on) err = -EIO;
	if (!err) fill_level(state, on);
	return finish(err, state);
}

int loox_mesh_set_level(uint16_t actual, bool with_onoff, uint16_t transition_ms,
			struct loox_mesh_state *state)
{
	struct bt_mesh_model_transition trans = { .time = transition_ms };
	struct bt_mesh_lightness_set set = { .lvl = actual, .transition = &trans };
	struct bt_mesh_lightness_status rsp = {0};
	struct loox_mesh_state before;
	int err;
	if (!state) return -EINVAL;
	k_mutex_lock(&mesh_lock, K_FOREVER);
	err = begin();
	if (!err && !with_onoff) {
		err = read_state(&before);
		if (!err && (!before.on || !actual)) err = -ENOTSUP;
	}
	if (!err) err = RETRIED(ctx, bt_mesh_lightness_cli_light_set(&light_cli, &ctx, &set, &rsp));
	if (!err) fill(state, rsp.target > 0, rsp.target);
	return finish(err, state);
}
