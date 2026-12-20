#include <disc/evdev.h>

#include <dirent.h>
#include <stdio.h>
#include <string.h>

static const char *const names[][2] = {
	[EVDEV_KEYS] = { "x2000_key", "gpio-keys" },
	[EVDEV_TOUCH] = { "cst816t", "Hynitron" },
};

/* The index of the device name that matched: 0 on FiiO's kernel, 1 on Linux 7.4; -1 for none. */
int evdev_find(enum evdev_kind kind, char *path, size_t len)
{
	char p[300], n[64];
	struct dirent *e;
	DIR *dir = opendir("/sys/class/input");
	int found = -1;

	while (dir && found < 0 && (e = readdir(dir))) {
		if (strncmp(e->d_name, "event", 5))
			continue;
		snprintf(p, sizeof(p), "/sys/class/input/%s/device/name", e->d_name);
		FILE *f = fopen(p, "r");
		if (!f)
			continue;
		if (fgets(n, sizeof(n), f))
			for (int i = 0; i < 2 && found < 0; i++)
				if (!strncmp(n, names[kind][i], strlen(names[kind][i]))) {
					snprintf(path, len, "/dev/input/%.32s", e->d_name);
					found = i;
				}
		fclose(f);
	}
	if (dir)
		closedir(dir);
	return found;
}
