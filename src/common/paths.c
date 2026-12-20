#include <disc/paths.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SLOTS 16

static const char *join(const char *env, const char *def, const char *name)
{
	static char bufs[SLOTS][256];
	static int next;
	const char *dir = getenv(env);
	char *b = bufs[next++ % SLOTS];

	snprintf(b, sizeof(bufs[0]), "%s/%s", dir && *dir ? dir : def, name);
	return b;
}

const char *disc_run_path(const char *name)
{
	return join("DISC_RUN_DIR", "/run", name);
}

const char *disc_data_path(const char *name)
{
	return join("DISC_DATA_DIR", "/usr/data/discfw", name);
}

const char *disc_share_path(const char *name)
{
	return join("DISC_SHARE_DIR", "/usr/share/discfw", name);
}

const char *disc_libexec_path(const char *name)
{
	return join("DISC_LIBEXEC_DIR", "/usr/libexec/discfw", name);
}

const char *disc_missing(void)
{
	static char list[256];
	static bool loaded;
	FILE *f;

	if (!loaded && (f = fopen(disc_run_path("discfw.missing"), "r"))) {
		if (fgets(list, sizeof(list), f))
			list[strcspn(list, "\n")] = 0;
		fclose(f);
	}
	loaded = true;
	return list;
}

bool disc_has(const char *feature)
{
	const char *p = disc_missing();
	size_t n = strlen(feature);

	for (; *p; p += strcspn(p, " "), p += *p == ' ')
		if (!strncmp(p, feature, n) && (p[n] == ' ' || !p[n]))
			return false;
	return true;
}

const char *disc_music_root(void)
{
	const char *r = getenv("DISC_MUSIC_ROOT");
	return r && *r ? r : "/media/sd";
}

const char *disc_boot_mode(void)
{
	static const char *const modes[] = { "storage", "usbdac", "btrx", "airplay", "rtp" };
	static char mode[16];
	FILE *f = fopen(disc_run_path("discfw.mode"), "r");

	mode[0] = 0;
	if (f) {
		if (fgets(mode, sizeof(mode), f))
			mode[strcspn(mode, "\n")] = 0;
		fclose(f);
	}
	for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++)
		if (!strcmp(mode, modes[i]))
			return mode;
	return "player";
}
