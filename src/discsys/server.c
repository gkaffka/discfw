#include "discsys.h"

#include <disc/conn.h>
#include <disc/paths.h>
#include <disc/settings.h>
#include <mpd/client.h>
#include <errno.h>
#include <glib-unix.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <syslog.h>
#include <unistd.h>

#define MAX_CLIENTS 24
#define OUT_MAX (256 * 1024)
#define UI_MISSES 3

struct client {
	struct lconn c;
	bool used, watch, ui;
	pid_t pid;
	guint src;
	int missed;
};

static struct client clients[MAX_CLIENTS];
static unsigned ping_seq;

static void reply(struct client *cl, struct kvbuf *b)
{
	kv_end(b);
	lc_puts(&cl->c, b->s);
	kv_free(b);
}

static void ok(struct client *cl)
{
	lc_puts(&cl->c, "ok\n");
}

static void err(struct client *cl, const char *msg)
{
	struct kvbuf b;
	kv_init(&b);
	kv_raw(&b, "err");
	kv_str(&b, "msg", msg);
	reply(cl, &b);
}

/* The UI loads the settings file on startup, which can happen before the
 * system service has saved its own changes (auto-detected folders wait for
 * MPD to connect). Push every current value so a fresh UI starts in sync.
 * The font and accent stay out: a failed save would make the UI restart with
 * the old values, the sync would push the new ones again, and the crash
 * guard (which ui_restart clears) would not stop the loop. */
static void sync_settings(struct client *cl)
{
	for (int i = 0; i < set_ndefs; i++) {
		struct kvbuf b;
		const char *key = set_defs[i].key;

		if (!strcmp(key, "ui.font") || !strcmp(key, "ui.accent"))
			continue;
		kv_init(&b);
		kv_raw(&b, "!set");
		kv_str(&b, "key", set_defs[i].key);
		kv_str(&b, "val", set_get(set_defs[i].key));
		reply(cl, &b);
	}
}

void ev_send(const char *line)
{
	for (int i = 0; i < MAX_CLIENTS; i++)
		if (clients[i].used && clients[i].watch)
			lc_puts(&clients[i].c, line);
}

void ev_kv(struct kvbuf *b)
{
	kv_end(b);
	ev_send(b->s);
	kv_free(b);
}

void ev_toast(const char *text)
{
	struct kvbuf b;
	kv_init(&b);
	kv_raw(&b, "!toast");
	kv_str(&b, "text", text);
	ev_kv(&b);
}

bool server_ui_connected(void)
{
	for (int i = 0; i < MAX_CLIENTS; i++)
		if (clients[i].used && clients[i].ui)
			return true;
	return false;
}

static void snapshot(struct client *cl, const char *tag)
{
	struct kvbuf b;

	kv_init(&b);
	kv_raw(&b, tag);
	kv_str(&b, "screen", sys.screen == SCR_ON ? "on" : sys.screen == SCR_DIM ? "dim" : "off");
	kv_int(&b, "locked", sys.locked);
	kv_int(&b, "vol", sys.volume);
	kv_str(&b, "out", output_name(sys.output));
	kv_int(&b, "jack", sys.jack);
	kv_int(&b, "mpd", mpdc_connected());
	output_usb_fields(&b);
	kv_str(&b, "btdev", sys.bt_dev);
	kv_str(&b, "btname", sys.bt_name);
	kv_int(&b, "btbat", sys.bt_bat);
	kv_str(&b, "btcodec", sys.bt_codec);
	kv_str(&b, "mode", mode_name());
	kv_str(&b, "missing", disc_missing());
	kv_int(&b, "usb", mode_usb());
	kv_int(&b, "always", sys.mode_always);
	kv_int(&b, "uacrate", sys.uac_rate);
	if (sys.mode == MODE_BTRX) {
		kv_str(&b, "rxstatus", sys.rx.status);
		kv_str(&b, "rxtitle", sys.rx.title);
		kv_str(&b, "rxartist", sys.rx.artist);
		kv_str(&b, "rxalbum", sys.rx.album);
		kv_int(&b, "rxrate", sys.rx.rate);
		kv_int(&b, "rxvisible", sys.rx.visible);
		kv_str(&b, "rxname", sys.rx.name);
	}
	if (sys.mode == MODE_AIRPLAY)
		airplay_fields(&b);
	if (sys.mode == MODE_RTP)
		rtp_fields(&b);
	kv_int(&b, "sleep", sys.sleep_left_s);
	power_status(&b);
	ota_fields(&b);
	reply(cl, &b);
}

static const char *rest_of_line(const char *line, int words)
{
	const char *p = line;
	for (int i = 0; i < words; i++) {
		while (*p == ' ')
			p++;
		while (*p && *p != ' ')
			p++;
	}
	if (*p == ' ')
		p++;
	return p;
}

static void handle(struct client *cl, char *line)
{
	char cmd[32], a1[128], a2[64];
	struct kvbuf b;

	kv_word(line, 0, cmd, sizeof(cmd));
	kv_word(line, 1, a1, sizeof(a1));
	kv_word(line, 2, a2, sizeof(a2));
	kv_init(&b);

	if (!strcmp(cmd, "hello")) {
		cl->watch = true;
		if (!strcmp(a1, "ui")) {
			for (int i = 0; i < MAX_CLIENTS; i++)
				clients[i].ui = false;
			cl->ui = true;
			cl->missed = 0;
			screen_ui_started();
		}
		ok(cl);
		snapshot(cl, "!state");
		if (cl->ui) {
			ota_ui_hello();
			sync_settings(cl);
		}
	} else if (!strcmp(cmd, "pong")) {
		cl->missed = 0;
	} else if (!strcmp(cmd, "drawn")) {
		screen_ui_drawn();
	} else if (!strcmp(cmd, "get")) {
		const char *v = set_get(a1);
		if (!v) {
			err(cl, "unknown key");
		} else {
			kv_raw(&b, "ok");
			kv_str(&b, "key", a1);
			kv_str(&b, "val", v);
			reply(cl, &b);
		}
	} else if (!strcmp(cmd, "set") || !strcmp(cmd, "reset")) {
		const struct set_def *d = set_lookup(a1);
		int r = d ? cfg_set(a1, !strcmp(cmd, "reset") ? d->def : rest_of_line(line, 2)) : -1;
		if (r == -1)
			err(cl, "unknown key");
		else if (r)
			err(cl, "invalid value");
		else
			ok(cl);
	} else if (!strcmp(cmd, "list") || !strcmp(cmd, "schema")) {
		(cmd[0] == 'l' ? cfg_list : cfg_schema)(&b, a1);
		lc_puts(&cl->c, b.s ? b.s : "");
		kv_free(&b);
		ok(cl);
	} else if (!strcmp(cmd, "state")) {
		snapshot(cl, "=");
		ok(cl);
	} else if (!strcmp(cmd, "screen")) {
		if (!strcmp(a1, "on"))
			screen_set(SCR_ON, false);
		else if (!strcmp(a1, "off"))
			screen_set(SCR_OFF, false);
		else if (!strcmp(a1, "lock"))
			screen_set(SCR_OFF, true);
		else if (!strcmp(a1, "unlock"))
			screen_unlock();
		else if (!strcmp(a1, "toggle"))
			screen_toggle();
		else if (!strcmp(a1, "activity"))
			screen_activity();
		else if (!strcmp(a1, "hold"))
			screen_hold(true);
		else if (!strcmp(a1, "release"))
			screen_hold(false);
		else {
			err(cl, "usage: screen on|off|lock|unlock|toggle|activity|hold|release");
			return;
		}
		ok(cl);
	} else if (!strcmp(cmd, "key")) {
		keys_simulate(a1, a2[0] ? a2 : "short");
		ok(cl);
	} else if (!strcmp(cmd, "action")) {
		if (action_run(a1))
			ok(cl);
		else
			err(cl, "unknown action");
	} else if (!strcmp(cmd, "vol")) {
		if (a1[0] == '+' || a1[0] == '-')
			volume_step(atoi(a1));
		else
			volume_set(atoi(a1));
		ok(cl);
	} else if (!strcmp(cmd, "sleep")) {
		power_sleep_timer(atoi(a1));
		ok(cl);
	} else if (!strcmp(cmd, "poweroff") || !strcmp(cmd, "reboot")) {
		ok(cl);
		lc_flush(&cl->c);
		power_off(!strcmp(cmd, "reboot"));
	} else if (!strcmp(cmd, "library") && (!strcmp(a1, "scan") || !strcmp(a1, "rescan"))) {
		struct mpd_connection *c;
		bool started = false;
		if (!strcmp(a1, "scan"))
			started = library_update("requested");
		else if ((c = mpdc()) && library_mounted())
			started = mpd_run_rescan(c, NULL) != 0;
		if (started)
			ok(cl);
		else
			err(cl, "music card not mounted or music service down");
	} else if (!strcmp(cmd, "library") && !strcmp(a1, "reset")) {
		char *argv[] = { "/usr/libexec/discfw/library", "reset", NULL };
		GError *e = NULL;
		if (sys.fake_hw || g_spawn_async(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, &e)) {
			ev_toast("Library reset, scanning…");
			ok(cl);
		} else {
			err(cl, e->message);
			g_error_free(e);
		}
	} else if (!strcmp(cmd, "wifi") || !strcmp(cmd, "bt")) {
		char ssid[160] = "", pass[160] = "", mac[32] = "", arg[32] = "", e[160] = "";
		struct kvbuf out;
		int r;
		kv_get(line, "ssid", ssid, sizeof(ssid));
		kv_get(line, "pass", pass, sizeof(pass));
		kv_get(line, "mac", mac, sizeof(mac));
		if (!mac[0])
			kv_word(line, 2, mac, sizeof(mac));
		kv_word(line, 3, arg, sizeof(arg));
		kv_init(&out);
		*(cmd[0] == 'w' ? &sys.wifi_used : &sys.bt_used) = now_ms();
		r = cmd[0] == 'w' ? wifi_command(a1, ssid, pass, kv_get_int(line, "hidden", 0), &out, e, sizeof(e)) : bt_command(a1, mac, arg, &out, e, sizeof(e));
		if (out.s)
			lc_puts(&cl->c, out.s);
		kv_free(&out);
		if (r)
			err(cl, e);
		else
			ok(cl);
	} else if (!strcmp(cmd, "eq")) {
		char e[96] = "";
		struct kvbuf out;
		kv_init(&out);
		if (eq_command(a1, line, &out, e, sizeof(e)))
			err(cl, e);
		else {
			if (out.s)
				lc_puts(&cl->c, out.s);
			ok(cl);
		}
		kv_free(&out);
	} else if (!strcmp(cmd, "charge") && (!strcmp(a1, "full") || !strcmp(a1, "limit"))) {
		if (power_charge_full(a1[0] == 'f'))
			err(cl, "charger not available");
		else
			ok(cl);
	} else if (!strcmp(cmd, "time") && !strcmp(a1, "set")) {
		char e[96];
		if (cfg_time_set(atol(a2), e, sizeof(e))) {
			err(cl, e);
		} else {
			ok(cl);
			ev_toast("Clock set");
		}
	} else if (!strcmp(cmd, "mode")) {
		char e[96];
		if (mode_request(a1, a2, e, sizeof(e)))
			err(cl, e);
		else
			ok(cl);
	} else if (!strcmp(cmd, "usb") || !strcmp(cmd, "jack")) {
		char e[96] = "";
		struct kvbuf out;
		kv_init(&out);
		if ((cmd[0] == 'u' ? output_command : hw_jack_command)(a1, a2, &out, e, sizeof(e))) {
			err(cl, e);
		} else {
			lc_puts(&cl->c, out.s ? out.s : "");
			ok(cl);
		}
		kv_free(&out);
	} else if (!strcmp(cmd, "airplay") || !strcmp(cmd, "rtp")) {
		char e[160] = "";
		struct kvbuf out;
		kv_init(&out);
		if ((cmd[0] == 'a' ? airplay_command : rtp_command)(a1, line, &out, e, sizeof(e))) {
			err(cl, e);
		} else {
			lc_puts(&cl->c, out.s ? out.s : "");
			ok(cl);
		}
		kv_free(&out);
	} else if (!strcmp(cmd, "uac")) {
		mode_uac(kv_get_int(line, "rate", 0));
		ok(cl);
	} else if (!strcmp(cmd, "ota")) {
		char e[96] = "";
		struct kvbuf out;
		kv_init(&out);
		if (ota_command(a1, &out, e, sizeof(e))) {
			err(cl, e);
		} else {
			lc_puts(&cl->c, out.s ? out.s : "");
			ok(cl);
		}
		kv_free(&out);
	} else if (!strcmp(cmd, "bat") && !strcmp(a1, "fake") && sys.fake_hw) {
		hw_fake_bat(rest_of_line(line, 2));
		ok(cl);
	} else if (!strcmp(cmd, "toast")) {
		ev_toast(rest_of_line(line, 1));
		ok(cl);
	} else {
		err(cl, "unknown command");
	}
}

static void on_line(struct lconn *c, char *line, void *arg)
{
	(void)c;
	if (line[0])
		handle(arg, line);
}

static void drop(struct client *cl)
{
	if (cl->src)
		g_source_remove(cl->src);
	cl->src = 0;
	lc_close(&cl->c);
	if (cl->ui)
		screen_hold(false);
	cl->used = cl->watch = cl->ui = false;
}

static gboolean on_client(gint fd, GIOCondition cond, gpointer data)
{
	struct client *cl = data;

	(void)fd;
	if (cond & (G_IO_IN | G_IO_HUP | G_IO_ERR))
		lc_read(&cl->c, on_line, cl);
	if (cond & G_IO_OUT)
		lc_flush(&cl->c);
	if (cl->c.dead || (cl->c.eof && !lc_pending(&cl->c))) {
		cl->src = 0;
		lc_close(&cl->c);
		if (cl->ui)
			screen_hold(false);
		cl->used = cl->watch = cl->ui = false;
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

static gboolean flush_all(gpointer data)
{
	(void)data;
	for (int i = 0; i < MAX_CLIENTS; i++) {
		struct client *cl = &clients[i];
		if (!cl->used)
			continue;
		if (lc_pending(&cl->c))
			lc_flush(&cl->c);
		if (cl->c.dead)
			drop(cl);
	}
	return G_SOURCE_CONTINUE;
}

static gboolean on_accept(gint lfd, GIOCondition cond, gpointer data)
{
	struct ucred cred;
	socklen_t len = sizeof(cred);
	int fd;

	(void)cond;
	(void)data;
	while ((fd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK)) >= 0) {
		int i;
		for (i = 0; i < MAX_CLIENTS && clients[i].used; i++)
			;
		if (i == MAX_CLIENTS) {
			close(fd);
			continue;
		}
		struct client *cl = &clients[i];
		lc_init(&cl->c, fd, OUT_MAX);
		cl->used = true;
		cl->watch = cl->ui = false;
		cl->missed = 0;
		cl->pid = getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) ? 0 : cred.pid;
		cl->src = g_unix_fd_add(fd, G_IO_IN | G_IO_HUP | G_IO_ERR, on_client, cl);
	}
	return G_SOURCE_CONTINUE;
}

void server_ping_ui(void)
{
	char line[32];

	snprintf(line, sizeof(line), "!ping n=%u\n", ++ping_seq);
	for (int i = 0; i < MAX_CLIENTS; i++) {
		struct client *cl = &clients[i];
		if (!cl->used || !cl->ui)
			continue;
		if (++cl->missed > UI_MISSES) {
			logmsg(LOG_ERR, "UI pid %d stopped answering, killing it", (int)cl->pid);
			if (cl->pid > 1)
				kill(cl->pid, SIGKILL);
			drop(cl);
			continue;
		}
		lc_puts(&cl->c, line);
	}
}

void server_init(void)
{
	int lfd = unix_listen(DISCSYS_SOCK, 0666);

	if (lfd < 0) {
		logmsg(LOG_ERR, "listen %s: %s", DISCSYS_SOCK, strerror(errno));
		exit(1);
	}
	g_unix_fd_add(lfd, G_IO_IN, on_accept, NULL);
	g_timeout_add(100, flush_all, NULL);
}
