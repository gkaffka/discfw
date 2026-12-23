#include "discsys.h"

#include <disc/paths.h>
#include <disc/settings.h>
#include <dirent.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <mpd/client.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <syslog.h>
#include <unistd.h>

#define CID "/sys/block/mmcblk0/device/cid"

static bool mounted;
static bool mpd_seen;

bool library_mounted(void)
{
	char line[512], dev[128], dir[256];
	const char *root = disc_music_root();
	FILE *f = fopen("/proc/self/mounts", "r");
	bool found = false;

	if (sys.fake_hw)
		return access(root, R_OK) == 0;
	while (f && !found && fgets(line, sizeof(line), f))
		if (sscanf(line, "%127s %255s", dev, dir) == 2 && !strcmp(dir, root))
			found = true;
	if (f)
		fclose(f);
	return found;
}

static void card_id(char *out, size_t len)
{
	FILE *f = fopen(CID, "r");

	out[0] = 0;
	if (f) {
		if (fgets(out, len, f))
			out[strcspn(out, "\n")] = 0;
		fclose(f);
	}
}

static unsigned cid_hash(const char *s)
{
	unsigned h = 2166136261u;

	while (*s)
		h = (h ^ (unsigned char)*s++) * 16777619u;
	return h & 0x7fffffff;
}

static bool dir_exists(const char *path)
{
	struct stat st;

	return !stat(path, &st) && S_ISDIR(st.st_mode);
}

/* Case-insensitive look for a well-known folder name at the card root. */
static bool root_dir_named(const char *want, char *out, size_t len)
{
	DIR *d = opendir(disc_music_root());
	struct dirent *e;
	bool found = false;

	if (!d)
		return false;
	while ((e = readdir(d)))
		if (!strcasecmp(e->d_name, want)) {
			snprintf(out, len, "%s", e->d_name);
			char path[4096];
			snprintf(path, sizeof(path), "%s/%s", disc_music_root(), out);
			if ((found = dir_exists(path)))
				break;
		}
	closedir(d);
	return found;
}

/* Auto-set the audiobooks and podcasts folders from well-known names at the
 * card root, and drop saved paths that the current card no longer has. Runs on
 * every mount and boot, so a swapped card resets both settings. */
static void content_dirs_check(void)
{
	static const char *const book_names[] = { "audiobooks", "audiobook", NULL };
	static const char *const pod_names[] = { "podcasts", "podcast", NULL };
	static const char *const keys[] = { "lib.audiobooks_dir", "lib.podcasts_dir" };
	static const char *const *const tables[] = { book_names, pod_names };
	char path[4096];

	for (int i = 0; i < 2; i++) {
		const char *cur = set_get(keys[i]);
		bool ok = false;

		if (cur && *cur) {
			/* "none" is the user's explicit clear: keep it. */
			if (!strcasecmp(cur, "none")) {
				ok = true;
			} else {
				snprintf(path, sizeof(path), "%s/%s", disc_music_root(), cur);
				if (!(ok = dir_exists(path)))
					cfg_set(keys[i], "");
			}
		}
		if (ok)
			continue;
		for (int j = 0; tables[i][j]; j++) {
			char name[256];

			if (root_dir_named(tables[i][j], name, sizeof(name))) {
				cfg_set(keys[i], name);
				break;
			}
		}
	}
}

bool library_update(const char *reason)
{
	struct mpd_connection *c;

	if (!library_mounted()) {
		logmsg(LOG_WARNING, "not scanning (%s): music card not mounted", reason);
		return false;
	}
	if (!(c = mpdc()) || !mpd_run_update(c, NULL)) {
		mpdc_report("update");
		return false;
	}
	logmsg(LOG_INFO, "library scan started (%s)", reason);
	return true;
}

static bool used_over_usb(void)
{
	const char *marker = disc_data_path("usb-storage.used");

	if (access(marker, F_OK))
		return false;
	remove(marker);
	return set_get_bool("lib.scan_after_usb");
}

static bool library_empty(void)
{
	struct mpd_connection *c = mpdc();
	struct mpd_status *st;
	struct mpd_stats *s;
	bool empty = false;

	if (!c || !(st = mpd_run_status(c))) {
		mpdc_report("status");
		return false;
	}
	if (!mpd_status_get_update_id(st) && (s = mpd_run_stats(c))) {
		empty = !mpd_stats_get_number_of_songs(s);
		mpd_stats_free(s);
	}
	mpd_status_free(st);
	mpdc_report("stats");
	return empty;
}

static void check(const char *reason)
{
	const char *policy = set_get("lib.scan");
	char cid[96];
	bool usb;
	int h;

	if (!mounted || !mpd_seen)
		return;
	content_dirs_check();
	/* Positions belong to one card: clear them even when scanning is
	 * manual, or card A's positions would apply to card B's files. */
	card_id(cid, sizeof(cid));
	h = cid[0] ? (int)cid_hash(cid) : 0;
	positions_on_card(h);
	usb = used_over_usb();
	if (!usb && !strcmp(policy, "manual"))
		return;
	if (!usb && !strcmp(policy, "card") && h && state_get_int("card.cid", -1) == h && !library_empty())
		return;
	if (library_update(usb ? "after USB storage" : reason))
		state_set_int("card.cid", h);
}

static void announce(void)
{
	struct kvbuf b;

	kv_init(&b);
	kv_raw(&b, "!mount");
	kv_int(&b, "sd", mounted);
	ev_kv(&b);
	eq_apply();
}

static gboolean on_mounts(gint fd, GIOCondition cond, gpointer data)
{
	bool now;

	(void)fd;
	(void)cond;
	(void)data;
	now = library_mounted();
	if (now != mounted) {
		mounted = now;
		logmsg(LOG_INFO, "music card %s", mounted ? "mounted" : "gone");
		announce();
		if (mounted)
			check("card mounted");
	}
	return G_SOURCE_CONTINUE;
}

void library_on_mpd(void)
{
	if (mpd_seen)
		return;
	mpd_seen = true;
	check("boot");
}

void library_init(void)
{
	int fd = open("/proc/self/mounts", O_RDONLY | O_CLOEXEC);

	mounted = library_mounted();
	if (fd >= 0)
		g_unix_fd_add(fd, G_IO_PRI | G_IO_ERR, on_mounts, NULL);
}
