#include "discsys.h"

#include <disc/settings.h>
#include <mpd/client.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>

#define CHECK_S 30
#define LOWBAT_COUNTDOWN_S 30
#define RELEASE_WAIT_MS 10000

static gint64 idle_since, sleep_deadline, wifi_unused, bt_unused;
static int minute_ms = 60000;
static int lowbat_hits, lowbat_left;
static bool lowbat_forced;
static bool warned;
static guint lowbat_src, sleep_src, release_src;
static bool pending_reboot;

const char *power_profile(void)
{
	return set_profile(sys.powered);
}

int power_profile_int(const char *field)
{
	return set_profile_int(sys.powered, field);
}

void power_status(struct kvbuf *b)
{
	kv_int(b, "powered", sys.powered);
	kv_str(b, "profile", power_profile());
	if (sys.bat.valid) {
		kv_int(b, "cap", sys.bat.cap);
		kv_str(b, "batstate", sys.bat.state);
		kv_int(b, "batskip", sys.bat.skip);
	}
}

static void announce(void)
{
	struct kvbuf b;

	kv_init(&b);
	kv_raw(&b, "!power");
	power_status(&b);
	if (lowbat_src)
		kv_int(&b, "lowbat", lowbat_left);
	ev_kv(&b);
}

int power_charge_full(bool on)
{
	char msg[64];

	if (sys.fake_hw) {
		sys.bat.skip = on;
		announce();
	} else if (hw_request(on ? "charge full" : "charge limit", NULL, 0)) {
		return -1;
	}
	if (on)
		snprintf(msg, sizeof(msg), "Charging to 100%% once");
	else
		snprintf(msg, sizeof(msg), "Charge limit %d%%", set_get_int("battery.limit"));
	ev_toast(msg);
	return 0;
}

static gboolean lowbat_tick(gpointer data)
{
	(void)data;
	if (sys.powered) {
		lowbat_src = 0;
		lowbat_hits = 0;
		announce();
		return G_SOURCE_REMOVE;
	}
	if (--lowbat_left <= 0) {
		lowbat_src = 0;
		logmsg(LOG_WARNING, "battery empty (%d%%, %d mV), powering off", sys.bat.cap, sys.bat.mv);
		lowbat_forced = true;
		power_off(false);
		return G_SOURCE_REMOVE;
	}
	announce();
	return G_SOURCE_CONTINUE;
}

void power_on_bat(void)
{
	bool powered = sys.bat.valid && strcmp(sys.bat.state, "battery");
	char msg[64];

	if (!sys.bat.valid)
		return;
	if (powered != sys.powered) {
		sys.powered = powered;
		warned = false;
		screen_reschedule();
		announce();
	}
	if (powered)
		return;
	if (!warned && sys.bat.cap <= set_get_int("power.lowbat_warn")) {
		warned = true;
		snprintf(msg, sizeof(msg), "Battery low: %d%%", sys.bat.cap);
		ev_toast(msg);
	}
	if (sys.bat.cap <= set_get_int("power.lowbat_off") || (sys.bat.mv > 0 && sys.bat.mv < set_get_int("power.lowbat_mv")))
		lowbat_hits++;
	else
		lowbat_hits = 0;
	if (lowbat_hits >= 2 && !lowbat_src) {
		lowbat_left = LOWBAT_COUNTDOWN_S;
		lowbat_src = g_timeout_add_seconds(1, lowbat_tick, NULL);
		screen_set(SCR_ON, false);
		announce();
	}
}

static bool busy(void)
{
	return ota_busy() || sync_busy() || sys.play == PS_PLAY || (sys.mode == MODE_BTRX && sys.bt_dev[0]) ||
	       (sys.mode == MODE_AIRPLAY && sys.ap.active) || (sys.mode == MODE_RTP && rtp_playing());
}

void power_on_play_state(void)
{
	if (busy())
		idle_since = 0;
	else if (!idle_since)
		idle_since = now_ms();
}

static gboolean idle_check(gpointer data)
{
	int mins = power_profile_int("idle_off_min");
	gint64 since = idle_since > sys.last_activity ? idle_since : sys.last_activity;

	(void)data;
	if (mins <= 0 || busy() || sys.screen != SCR_OFF || sys.shutting_down || !idle_since)
		return G_SOURCE_CONTINUE;
	if (sys.mode != MODE_PLAYER && mode_usb())
		return G_SOURCE_CONTINUE;
	if (now_ms() - since >= mins * 60000LL) {
		logmsg(LOG_INFO, "idle for %d min, powering off", mins);
		power_off(false);
	}
	return G_SOURCE_CONTINUE;
}

static bool tcp_session(void)
{
	bool mpd = set_get_bool("net.mpd"), found = false;
	char line[256];
	unsigned port, st;
	FILE *f;

	if (sys.fake_hw || !(f = fopen("/proc/net/tcp", "r")))
		return false;
	while (!found && fgets(line, sizeof(line), f))
		found = sscanf(line, " %*d: %*x:%x %*x:%*x %x", &port, &st) == 2 && st == 1 && (port == 22 || (mpd && port == 6600));
	fclose(f);
	return found;
}

static void radio_idle(const char *key, const char *name, int mins, bool used, gint64 *since)
{
	char msg[64];

	if (used || mins <= 0 || !set_get_bool(key) || sys.mode != MODE_PLAYER) {
		*since = 0;
		return;
	}
	if (!*since)
		*since = now_ms();
	if (now_ms() - *since < (gint64)mins * minute_ms)
		return;
	*since = 0;
	logmsg(LOG_INFO, "%s unused for %d min, turning it off", name, mins);
	cfg_set(key, "0");
	snprintf(msg, sizeof(msg), "%s off: unused for %d min", name, mins);
	ev_toast(msg);
}

static gboolean radio_check(gpointer data)
{
	static int powered = -1;
	gint64 now = now_ms();

	(void)data;
	if (powered != sys.powered) {
		powered = sys.powered;
		wifi_unused = bt_unused = 0;
	}
	radio_idle("wifi.enabled", "Wi-Fi", power_profile_int("wifi_idle_min"),
		   now - sys.wifi_used < minute_ms || tcp_session() || sync_busy(), &wifi_unused);
	radio_idle("bt.enabled", "Bluetooth", power_profile_int("bt_idle_min"), now - sys.bt_used < minute_ms || sys.bt_dev[0] || bt_busy(),
		   &bt_unused);
	return G_SOURCE_CONTINUE;
}

static void announce_sleep(void)
{
	struct kvbuf b;

	kv_init(&b);
	kv_raw(&b, "!sleep");
	kv_int(&b, "left", sys.sleep_left_s);
	ev_kv(&b);
}

static gboolean sleep_tick(gpointer data)
{
	struct mpd_connection *c;

	(void)data;
	sys.sleep_left_s = (int)((sleep_deadline - now_ms()) / 1000);
	if (sys.sleep_left_s > 0) {
		if (sys.sleep_left_s % 60 == 0)
			announce_sleep();
		return G_SOURCE_CONTINUE;
	}
	sleep_src = 0;
	sys.sleep_left_s = 0;
	announce_sleep();
	logmsg(LOG_INFO, "sleep timer expired");
	if (!strcmp(set_get("play.sleep_action"), "poweroff")) {
		power_off(false);
	} else if (sys.mode == MODE_BTRX) {
		bt_rx_action("pause");
	} else if (sys.mode == MODE_AIRPLAY) {
		airplay_action(sys.ap.remote ? "pause" : "stop");
	} else if (sys.mode == MODE_RTP) {
		rtp_action("pause");
	} else if ((c = mpdc())) {
		mpd_run_pause(c, true);
		mpdc_report("pause");
	}
	return G_SOURCE_REMOVE;
}

void power_sleep_timer(int minutes)
{
	char msg[48];

	if (sleep_src)
		g_source_remove(sleep_src);
	sleep_src = 0;
	sys.sleep_left_s = minutes > 0 ? minutes * 60 : 0;
	if (minutes > 0) {
		sleep_deadline = now_ms() + minutes * (gint64)minute_ms;
		sleep_src = g_timeout_add_seconds(1, sleep_tick, NULL);
		snprintf(msg, sizeof(msg), "Sleep in %d min", minutes);
	} else {
		snprintf(msg, sizeof(msg), "Sleep timer off");
	}
	ev_toast(msg);
	announce_sleep();
}

static void finish(void)
{
	char *argv[] = { pending_reboot ? "/sbin/reboot" : "/sbin/poweroff", NULL };
	GError *e = NULL;

	if (sys.fake_hw) {
		g_main_loop_quit(sys.loop);
		return;
	}
	if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, &e)) {
		logmsg(LOG_ERR, "%s: %s", argv[0], e->message);
		g_error_free(e);
	}
}

static gboolean wait_release(gpointer data)
{
	static int waited;

	(void)data;
	waited += 100;
	if (keys_power_held() && waited < RELEASE_WAIT_MS)
		return G_SOURCE_CONTINUE;
	release_src = 0;
	finish();
	return G_SOURCE_REMOVE;
}

void power_off(bool reboot)
{
	struct mpd_connection *c;
	struct kvbuf b;

	if (sys.shutting_down)
		return;
	if (ota_installing() && !lowbat_forced) {
		logmsg(LOG_INFO, "%s refused: installing an update", reboot ? "reboot" : "power-off");
		ev_toast("Installing update. Don't turn off the player");
		return;
	}
	if (sync_busy() && !lowbat_forced) {
		logmsg(LOG_INFO, "%s refused: syncing music", reboot ? "reboot" : "power-off");
		ev_toast("Syncing music. Stop sync first");
		return;
	}
	sync_stop();
	sys.shutting_down = true;
	pending_reboot = reboot;
	logmsg(LOG_INFO, "%s requested", reboot ? "reboot" : "power-off");
	kv_init(&b);
	kv_raw(&b, "!shutdown");
	kv_int(&b, "reboot", reboot);
	ev_kv(&b);
	if ((c = mpdc()) && sys.play == PS_PLAY)
		mpd_run_pause(c, true);
	/* The pause event will not arrive before the flush (and rcK unmounts
	 * /usr/data right after), so save the calculated position here. */
	positions_save_now();
	cfg_flush();
	sync();
	if (keys_power_held())
		release_src = g_timeout_add(100, wait_release, NULL);
	else
		finish();
}

void power_init(void)
{
	const char *m = getenv("DISC_MINUTE_MS");

	idle_since = now_ms();
	g_timeout_add_seconds(CHECK_S, idle_check, NULL);
	if (sys.fake_hw && m && atoi(m) > 0)
		minute_ms = atoi(m);
	g_timeout_add(minute_ms / 2, radio_check, NULL);
}
