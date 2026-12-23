#include "discsys.h"

#include <disc/settings.h>
#include <errno.h>
#include <mpd/client.h>
#include <stdio.h>
#include <string.h>
#include <syslog.h>

#define DAC_DEFAULT 50
#define BT_DEFAULT 50
#define USB_DEFAULT 50
#define SPDIF_DEFAULT 100
#define AVRCP_MAX 127
#define ECHO_MS 1000
#define RESTORE_MS 2000

static struct {
	bool active, verified, failed, inflight;
	int want, sent;
	gint64 sent_at;
	char mac[24];
	guint restore_src, echo_src;
} av = { .want = -1 };

static bool spdif_out(void)
{
	return sys.output == OUT_DAC && set_get_bool("audio.spdif");
}

static bool spdif_fixed(void)
{
	return spdif_out() && (sys.mode == MODE_USBDAC || sys.mode == MODE_AIRPLAY || sys.mode == MODE_RTP);
}

static void state_key(char *key, size_t len)
{
	if (sys.mode == MODE_BTRX)
		snprintf(key, len, "vol.btrx");
	else if (sys.mode == MODE_AIRPLAY)
		snprintf(key, len, "vol.airplay");
	else if (sys.mode == MODE_RTP)
		snprintf(key, len, "vol.rtp");
	else if (sys.output == OUT_BT)
		snprintf(key, len, "vol.bt.%s", sys.bt_dev[0] ? sys.bt_dev : "any");
	else if (sys.output == OUT_USB)
		snprintf(key, len, "vol.usb.%s", sys.usbdac.id[0] ? sys.usbdac.id : "any");
	else if (sys.mode == MODE_PLAYER && spdif_out())
		snprintf(key, len, "vol.spdif");
	else
		snprintf(key, len, "vol.dac");
}

static int stored(void)
{
	char key[48];

	state_key(key, sizeof(key));
	return state_get_int(key, sys.output == OUT_BT		 ? BT_DEFAULT
				  : sys.output == OUT_USB	 ? USB_DEFAULT
				  : !strcmp(key, "vol.spdif") ? SPDIF_DEFAULT
							      : DAC_DEFAULT);
}

static int clamp_pct(int v)
{
	return v < 0 ? 0 : v > 100 ? 100 : v;
}

static int to_avrcp(int pct)
{
	return (pct * AVRCP_MAX + 50) / 100;
}

static int from_avrcp(int level)
{
	return clamp_pct((level * 100 + AVRCP_MAX / 2) / AVRCP_MAX);
}

static bool pinned(void)
{
	return sys.output == OUT_USB ? sys.usbdac.hw : av.active && av.verified;
}

static void apply_hw(void)
{
	if (sys.output == OUT_DAC && !spdif_out())
		hw_volpct(sys.volume);
	else if (sys.output == OUT_USB && sys.usbdac.hw)
		hw_usbvol(sys.volume);
}

static void park_dac(void)
{
	if (sys.output != OUT_DAC && !sys.fake_hw && hw_request("off", NULL, 0))
		logmsg(LOG_WARNING, "discd off failed");
}

static void announce(const char *src)
{
	struct kvbuf b;

	kv_init(&b);
	kv_raw(&b, "!vol");
	kv_int(&b, "pct", sys.volume);
	kv_str(&b, "out", output_name(sys.output));
	if (src)
		kv_str(&b, "src", src);
	ev_kv(&b);
}

static void push_to_mpd(void)
{
	struct mpd_connection *c = mpdc();

	if (c && !mpd_run_set_volume(c, pinned() ? 100 : sys.volume))
		mpdc_report("setvol");
}

static void remember(const char *src)
{
	char key[48];

	state_key(key, sizeof(key));
	state_set_int(key, sys.volume);
	apply_hw();
	announce(src);
}

static void echo_cancel(void)
{
	if (av.echo_src)
		g_source_remove(av.echo_src);
	av.echo_src = 0;
}

static void abs_send(int level)
{
	echo_cancel();
	av.want = level;
	if (av.inflight)
		return;
	av.inflight = true;
	av.want = -1;
	av.sent = level;
	av.sent_at = now_ms();
	bt_abs_set(level);
}

static void abs_enter(void)
{
	int level = to_avrcp(sys.volume);

	if (av.restore_src) {
		g_source_remove(av.restore_src);
		av.restore_src = 0;
	}
	av.active = true;
	av.verified = false;
	logmsg(LOG_INFO, "bluetooth: absolute volume: probing %s", sys.bt_dev);
	abs_send(level != bt_abs_level() ? level : level ? level - 1 : 1);
}

static gboolean restore_due(gpointer data)
{
	(void)data;
	av.restore_src = 0;
	if (!av.active && sys.output == OUT_BT && bt_abs_ready() && !strcmp(av.mac, sys.bt_dev))
		abs_send(AVRCP_MAX);
	return G_SOURCE_REMOVE;
}

static void abs_leave(bool restore)
{
	bool was_verified = av.verified;

	if (!av.active)
		return;
	av.active = false;
	av.verified = false;
	av.want = -1;
	echo_cancel();
	push_to_mpd();
	if (restore && was_verified && !av.restore_src)
		av.restore_src = g_timeout_add(RESTORE_MS, restore_due, NULL);
}

static bool abs_wanted(void)
{
	return sys.output == OUT_BT && set_get_bool("bt.abs_volume") && !av.failed && bt_abs_ready();
}

void volume_abs_sync(void)
{
	if (sys.mode == MODE_AIRPLAY || sys.mode == MODE_RTP)
		return;
	if (sys.mode == MODE_BTRX) {
		if (bt_abs_ready())
			abs_send(to_avrcp(sys.volume));
		return;
	}
	if (strcmp(av.mac, sys.bt_dev)) {
		abs_leave(false);
		snprintf(av.mac, sizeof(av.mac), "%s", sys.bt_dev);
		av.verified = av.failed = false;
	}
	if (abs_wanted()) {
		if (!av.active)
			abs_enter();
	} else if (av.active) {
		abs_leave(!set_get_bool("bt.abs_volume") && sys.output == OUT_BT && bt_abs_ready());
	}
}

static gboolean echo_due(gpointer data)
{
	(void)data;
	av.echo_src = 0;
	if (av.active && !av.verified)
		abs_send(to_avrcp(sys.volume));
	return G_SOURCE_REMOVE;
}

void volume_abs_done(int err)
{
	char msg[96];

	av.inflight = false;
	if (sys.mode == MODE_BTRX) {
		if (err)
			logmsg(LOG_WARNING, "bluetooth: phone volume: %s", err == -ENOTSUP ? "not supported" : "failed");
		else if (av.want >= 0)
			abs_send(av.want);
		return;
	}
	if (err) {
		logmsg(LOG_WARNING, "bluetooth: absolute volume on %s %s", sys.bt_dev, err == -ENOTSUP ? "not supported" : "failed");
		if (err == -ENOTSUP && av.active && !av.failed) {
			av.failed = true;
			snprintf(msg, sizeof(msg), "%s: no absolute volume", sys.bt_name[0] ? sys.bt_name : "Headphones");
			ev_toast(msg);
		}
		av.want = -1;
		abs_leave(false);
		return;
	}
	if (av.want >= 0) {
		abs_send(av.want);
		return;
	}
	if (av.active && !av.verified) {
		if (av.sent != to_avrcp(sys.volume)) {
			if (bt_abs_level() == av.sent)
				abs_send(to_avrcp(sys.volume));
			else
				av.echo_src = g_timeout_add(ECHO_MS, echo_due, NULL);
			return;
		}
		av.verified = true;
		logmsg(LOG_INFO, "bluetooth: absolute volume on for %s", sys.bt_dev);
		push_to_mpd();
	}
}

void volume_on_headset(int level)
{
	if (sys.mode == MODE_BTRX) {
		if ((level == av.sent && now_ms() - av.sent_at < ECHO_MS) || level == to_avrcp(sys.volume))
			return;
		sys.volume = from_avrcp(level);
		remember("phone");
		return;
	}
	if (av.echo_src && level == av.sent) {
		abs_send(to_avrcp(sys.volume));
		return;
	}
	if (!pinned() || av.inflight || now_ms() - av.sent_at < ECHO_MS || level == to_avrcp(sys.volume))
		return;
	sys.volume = from_avrcp(level);
	remember("headset");
}

const char *volume_abs_status(void)
{
	if (!set_get_bool("bt.abs_volume"))
		return "off";
	if (av.failed)
		return "unsupported";
	if (pinned())
		return "on";
	return av.active ? "probing" : "unavailable";
}

void volume_init(void)
{
	sys.volume = stored();
}

void volume_reapply(void)
{
	apply_hw();
	park_dac();
}

void volume_on_mpd_connect(void)
{
	sys.volume = stored();
	push_to_mpd();
	apply_hw();
	announce(NULL);
}

void volume_on_mixer(int pct)
{
	if (pinned()) {
		if (pct != 100)
			volume_set(pct);
		return;
	}
	sys.volume = clamp_pct(pct);
	if (av.active)
		abs_send(to_avrcp(sys.volume));
	remember(NULL);
}

void volume_set(int pct)
{
	if (spdif_fixed()) {
		ev_toast("S/PDIF has a fixed level in this mode");
		return;
	}
	sys.volume = clamp_pct(pct);
	if (av.active)
		abs_send(to_avrcp(sys.volume));
	else
		volume_abs_sync();
	push_to_mpd();
	remember(NULL);
}

void volume_step(int delta)
{
	volume_set(sys.volume + delta);
}

void volume_device_changed(enum output o)
{
	if (sys.output != o)
		return;
	sys.volume = stored();
	push_to_mpd();
	apply_hw();
	announce(NULL);
}

void volume_spdif_changed(void)
{
	volume_device_changed(OUT_DAC);
}

void volume_output_changed(void)
{
	struct mpd_connection *c = mpdc();
	struct mpd_output *o;
	enum output out = OUT_DAC;
	int enabled = 0;

	if (!c || !mpd_send_outputs(c))
		return;
	while ((o = mpd_recv_output(c))) {
		if (mpd_output_get_enabled(o)) {
			enabled++;
			if (!strcmp(mpd_output_get_name(o), "BT"))
				out = OUT_BT;
			else if (!strcmp(mpd_output_get_name(o), "USB"))
				out = OUT_USB;
		}
		mpd_output_free(o);
	}
	mpd_response_finish(c);
	sys.outputs_enabled = enabled;
	if (out == sys.output || enabled != 1)
		return;
	sys.output = out;
	sys.volume = stored();
	volume_abs_sync();
	push_to_mpd();
	apply_hw();
	park_dac();
	announce(NULL);
}
