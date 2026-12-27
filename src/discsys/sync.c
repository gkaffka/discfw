#include "discsys.h"

#include <disc/paths.h>
#include <disc/settings.h>
#include <errno.h>
#include <glib-unix.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <syslog.h>
#include <unistd.h>

enum sync_state { S_IDLE, S_CHECKING, S_CURRENT, S_READY, S_SYNCING, S_DONE, S_ERROR };
static const char *const state_names[] = { "idle", "checking", "current", "ready", "syncing", "done", "error" };

static struct {
	enum sync_state st;
	int copy, del, done, total;
	char file[128], err[24], msg[128];
	GPid pid;
	int fd;
	guint out_src, child_src, gen;
	char buf[1024];
	size_t len;
} s = { .fd = -1 };

void sync_fields(struct kvbuf *b)
{
	kv_str(b, "sync", state_names[s.st]);
	kv_int(b, "synccopy", s.copy);
	kv_int(b, "syncdel", s.del);
	kv_int(b, "syncdone", s.done);
	kv_int(b, "synctotal", s.total);
	kv_str(b, "syncfile", s.st == S_SYNCING ? s.file : "");
	kv_str(b, "syncerr", s.st == S_ERROR ? s.err : "");
	kv_str(b, "syncmsg", s.st == S_ERROR ? s.msg : "");
}

static void announce(void)
{
	struct kvbuf b;

	kv_init(&b);
	kv_raw(&b, "!sync");
	sync_fields(&b);
	ev_kv(&b);
}

static void set_state(enum sync_state st)
{
	s.st = st;
	power_on_play_state();
	announce();
}

static void clear_counts(void)
{
	s.copy = s.del = s.done = s.total = 0;
	s.file[0] = 0;
}

static void fail(const char *kind, const char *msg)
{
	if (s.st == S_SYNCING && (s.done > 0 || s.del > 0))
		library_update("music sync");
	snprintf(s.err, sizeof(s.err), "%s", kind && *kind ? kind : "rsync");
	snprintf(s.msg, sizeof(s.msg), "%s", msg && *msg ? msg : "Sync failed");
	set_state(S_ERROR);
}

bool sync_busy(void)
{
	return s.st == S_CHECKING || s.st == S_SYNCING;
}

static const char *helper_path(void)
{
	const char *env = getenv("DISC_SYNC_HELPER");

	if (env && *env)
		return env;
	return disc_libexec_path("musicsync");
}

static bool valid_port(const char *p)
{
	char *end;
	long v;

	if (!p || p[0] < '0' || p[0] > '9')
		return false;
	errno = 0;
	v = strtol(p, &end, 10);
	return !errno && end != p && !*end && v >= 1 && v <= 65535;
}

static void on_line(const char *line)
{
	char kind[24] = "", msg[128] = "";

	sys.wifi_used = now_ms();
	if (!strncmp(line, "preview ", 8)) {
		s.copy = (int)kv_get_int(line, "copy", 0);
		s.del = (int)kv_get_int(line, "del", 0);
		s.total = s.copy;
		s.done = 0;
		s.file[0] = 0;
		set_state(s.copy > 0 || s.del > 0 ? S_READY : S_CURRENT);
	} else if (!strncmp(line, "progress ", 9)) {
		const char *p = strstr(line, "file=");
		s.done = (int)kv_get_int(line, "done", s.done);
		s.total = (int)kv_get_int(line, "total", s.total);
		if (p)
			snprintf(s.file, sizeof(s.file), "%s", p + 5);
		else
			s.file[0] = 0;
		set_state(S_SYNCING);
	} else if (!strncmp(line, "done ", 5)) {
		s.done = (int)kv_get_int(line, "copied", s.done);
		s.del = (int)kv_get_int(line, "deleted", 0);
		s.file[0] = 0;
		set_state(S_DONE);
		if (s.done > 0 || s.del > 0) {
			char toast[96];
			library_update("music sync");
			if (s.done > 0 && s.del > 0)
				snprintf(toast, sizeof(toast), "Synced %d · deleted %d", s.done, s.del);
			else if (s.done > 0)
				snprintf(toast, sizeof(toast), "Synced %d file%s", s.done, s.done == 1 ? "" : "s");
			else
				snprintf(toast, sizeof(toast), "Deleted %d file%s", s.del, s.del == 1 ? "" : "s");
			ev_toast(toast);
		}
	} else if (!strncmp(line, "error ", 6)) {
		const char *p = strstr(line, "msg=");
		kv_get(line, "kind", kind, sizeof(kind));
		if (p)
			snprintf(msg, sizeof(msg), "%s", p + 4);
		logmsg(LOG_WARNING, "sync: %s", line);
		fail(kind, msg);
	}
}

static void drain(void)
{
	ssize_t n;
	char *nl;

	if (s.fd < 0)
		return;
	while ((n = read(s.fd, s.buf + s.len, sizeof(s.buf) - 1 - s.len)) > 0) {
		s.len += (size_t)n;
		s.buf[s.len] = 0;
		while ((nl = strchr(s.buf, '\n'))) {
			*nl = 0;
			on_line(s.buf);
			s.len -= (size_t)(nl + 1 - s.buf);
			memmove(s.buf, nl + 1, s.len + 1);
		}
		if (s.len == sizeof(s.buf) - 1)
			s.len = 0;
	}
}

static void close_out(void)
{
	if (s.out_src)
		g_source_remove(s.out_src);
	s.out_src = 0;
	if (s.fd >= 0)
		close(s.fd);
	s.fd = -1;
	s.len = 0;
}

static gboolean on_out(gint fd, GIOCondition cond, gpointer data)
{
	(void)fd;
	(void)data;
	drain();
	if (cond & (G_IO_HUP | G_IO_ERR)) {
		s.out_src = 0;
		close_out();
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

static void on_exit_cb(GPid pid, gint status, gpointer data)
{
	g_spawn_close_pid(pid);
	if (GPOINTER_TO_UINT(data) != s.gen)
		return;
	s.pid = 0;
	s.child_src = 0;
	drain();
	close_out();
	if (s.st == S_CHECKING || s.st == S_SYNCING) {
		logmsg(LOG_WARNING, "sync: helper ended without a result (status %d)", status);
		fail("rsync", "Sync interrupted");
	}
}

static void child_setup(gpointer data)
{
	(void)data;
	setpgid(0, 0);
	prctl(PR_SET_PDEATHSIG, SIGTERM);
}

static char **build_env(bool with_pass)
{
	char **env = g_get_environ();
	char total[16];

	snprintf(total, sizeof(total), "%d", s.total);
	env = g_environ_setenv(env, "SYNC_HOST", set_get("sync.host"), TRUE);
	env = g_environ_setenv(env, "SYNC_PORT", set_get("sync.port"), TRUE);
	env = g_environ_setenv(env, "SYNC_USER", set_get("sync.user"), TRUE);
	if (with_pass)
		env = g_environ_setenv(env, "SYNC_PASS", set_get("sync.password"), TRUE);
	else
		env = g_environ_unsetenv(env, "SYNC_PASS");
	env = g_environ_setenv(env, "SYNC_PATH", set_get("sync.path"), TRUE);
	env = g_environ_setenv(env, "SYNC_DEST", set_get("sync.dest"), TRUE);
	env = g_environ_setenv(env, "SYNC_MODE", set_get("sync.mode"), TRUE);
	env = g_environ_setenv(env, "SYNC_ROOT", disc_music_root(), TRUE);
	env = g_environ_setenv(env, "SYNC_SSH_DIR", disc_data_path("ssh"), TRUE);
	env = g_environ_setenv(env, "SYNC_LOCK", disc_run_path("musicsync.lock"), TRUE);
	env = g_environ_setenv(env, "SYNC_TOTAL", total, TRUE);
	if (sys.fake_hw)
		env = g_environ_setenv(env, "DISC_FAKE_HW", "1", TRUE);
	return env;
}

static bool spawn(const char *verb)
{
	char *argv[] = { (char *)helper_path(), (char *)verb, NULL };
	char **env = build_env(true);
	GError *e = NULL;
	gint out;
	bool ok;

	ok = g_spawn_async_with_pipes(NULL, argv, env, G_SPAWN_DO_NOT_REAP_CHILD, child_setup, NULL, &s.pid, NULL, &out, NULL, &e);
	g_strfreev(env);
	if (!ok) {
		logmsg(LOG_ERR, "sync: %s", e->message);
		g_error_free(e);
		return false;
	}
	g_unix_set_fd_nonblocking(out, TRUE, NULL);
	s.fd = out;
	s.len = 0;
	s.out_src = g_unix_fd_add(out, G_IO_IN | G_IO_HUP | G_IO_ERR, on_out, NULL);
	s.child_src = g_child_watch_add(s.pid, on_exit_cb, GUINT_TO_POINTER(++s.gen));
	sys.wifi_used = now_ms();
	return true;
}

static void stop_job(bool wait_exit)
{
	GPid pid = s.pid;

	s.pid = 0;
	s.gen++;
	close_out();
	if (pid <= 0)
		return;
	kill(-pid, SIGTERM);
	if (wait_exit) {
		int st;
		if (s.child_src) {
			g_source_remove(s.child_src);
			s.child_src = 0;
		}
		for (int i = 0; i < 50; i++) {
			pid_t r = waitpid(pid, &st, WNOHANG);
			if (r > 0 || (r < 0 && errno != EINTR)) {
				g_spawn_close_pid(pid);
				return;
			}
			usleep(100000);
		}
		kill(-pid, SIGKILL);
		while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
			;
		g_spawn_close_pid(pid);
	}
}

static bool online(void)
{
	char ssid[64], ip[20];

	if (sys.fake_hw && !strcmp(set_get("sync.host"), "local"))
		return true;
	wifi_link(ssid, sizeof(ssid), ip, sizeof(ip));
	return ip[0] != 0;
}

static int run_key(struct kvbuf *out, char *err, size_t errlen)
{
	char *argv[] = { (char *)helper_path(), "key", NULL };
	char **env = build_env(false);
	gchar *stdout_s = NULL;
	gint status = 0;
	GError *e = NULL;

	if (!g_spawn_sync(NULL, argv, env, G_SPAWN_DEFAULT, NULL, NULL, &stdout_s, NULL, &status, &e)) {
		snprintf(err, errlen, "%s", e->message);
		g_error_free(e);
		g_strfreev(env);
		return -1;
	}
	g_strfreev(env);
	if (stdout_s && !strncmp(stdout_s, "key ", 4)) {
		stdout_s[strcspn(stdout_s, "\n")] = 0;
		kv_raw(out, "=");
		kv_str(out, "key", stdout_s + 4);
		kv_end(out);
		g_free(stdout_s);
		return 0;
	}
	g_free(stdout_s);
	snprintf(err, errlen, "could not read SSH key");
	return -1;
}

static bool preflight(void)
{
	if (!set_get("sync.host")[0] || !set_get("sync.path")[0]) {
		fail("config", "Set server host and folder first");
		return false;
	}
	if (!valid_port(set_get("sync.port"))) {
		fail("config", "Invalid SSH port");
		return false;
	}
	if (!library_mounted()) {
		fail("nosd", "No SD card mounted");
		return false;
	}
	if (!online()) {
		fail("nolink", "No Wi-Fi connection");
		return false;
	}
	return true;
}

int sync_command(const char *verb, struct kvbuf *out, char *err, size_t errlen)
{
	if (!verb[0] || !strcmp(verb, "status")) {
		kv_raw(out, "=");
		sync_fields(out);
		kv_end(out);
		return 0;
	}
	if (!strcmp(verb, "key"))
		return run_key(out, err, errlen);
	if (!strcmp(verb, "cancel")) {
		bool had_changes = s.st == S_SYNCING && (s.done > 0 || s.del > 0);
		stop_job(false);
		clear_counts();
		set_state(S_IDLE);
		if (had_changes)
			library_update("music sync");
		return 0;
	}
	if (!strcmp(verb, "preview")) {
		if (sync_busy()) {
			snprintf(err, errlen, "sync already running");
			return -1;
		}
		if (!preflight())
			return 0;
		clear_counts();
		s.err[0] = s.msg[0] = 0;
		if (!spawn("preview")) {
			fail("tool", "Could not start sync helper");
			return 0;
		}
		set_state(S_CHECKING);
		return 0;
	}
	if (!strcmp(verb, "start")) {
		if (sync_busy()) {
			snprintf(err, errlen, "sync already running");
			return -1;
		}
		if (!preflight())
			return 0;
		if (s.st != S_READY)
			clear_counts();
		s.done = 0;
		s.file[0] = s.err[0] = s.msg[0] = 0;
		if (!spawn("run")) {
			fail("tool", "Could not start sync helper");
			return 0;
		}
		set_state(S_SYNCING);
		return 0;
	}
	snprintf(err, errlen, "usage: sync status|preview|start|cancel|key");
	return -1;
}

void sync_config_changed(void)
{
	if (s.st == S_SYNCING)
		return;
	if (s.st == S_CHECKING)
		stop_job(false);
	if (s.st != S_IDLE || s.copy || s.del || s.done || s.total) {
		clear_counts();
		set_state(S_IDLE);
	}
}

void sync_on_unmount(void)
{
	if (!sync_busy())
		return;
	stop_job(false);
	clear_counts();
	fail("nosd", "SD card removed");
}

void sync_stop(void)
{
	if (s.pid > 0)
		stop_job(true);
}

void sync_init(void)
{
	s.st = S_IDLE;
}
