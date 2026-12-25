#include "mpdc.h"
#include "ui.h"

#include <disc/m3u.h>
#include <disc/paths.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct m3u_result entries;
static char **keys;
static int *ht;
static size_t ht_cap;
static bool dirty = true;

static uint32_t fnv(const char *s)
{
	uint32_t h = 2166136261u;

	while (*s)
		h = (h ^ (unsigned char)*s++) * 16777619u;
	return h;
}

static const char *norm_key(const char *uri, char *buf, size_t len)
{
	int r;

	if (!uri || !uri[0] || strpbrk(uri, "\r\n"))
		return NULL;
	if (!strncmp(uri, "file://", 7) || uri[0] == '/') {
		char *abs = mpdc_path_for_uri(uri);
		char *rel = abs ? mpdc_uri_for_path(abs) : NULL;
		bool ok = rel && rel[0] && (r = snprintf(buf, len, "%s", rel)) >= 0 && (size_t)r < len;
		free(abs);
		free(rel);
		return ok ? buf : NULL;
	}
	if (strstr(uri, "://"))
		return NULL;
	r = snprintf(buf, len, "%s", uri);
	return r >= 0 && (size_t)r < len ? buf : NULL;
}

static void cache_clear(void)
{
	if (keys)
		for (int i = 0; i < entries.n; i++)
			free(keys[i]);
	free(keys);
	free(ht);
	m3u_result_free(&entries);
	keys = NULL;
	ht = NULL;
	ht_cap = 0;
}

static void ensure_loaded(void)
{
	char path[1200], buf[2048];
	size_t cap = 64;
	int r;

	if (!dirty)
		return;
	cache_clear();
	dirty = false;
	r = snprintf(path, sizeof(path), "%s/%s.m3u", disc_data_path("mpd/playlists"), FAV_PLAYLIST);
	if (r < 0 || (size_t)r >= sizeof(path))
		return;
	if (m3u_read_entries(path, &entries) <= 0)
		return;
	while ((size_t)(entries.n + 1) * 2 > cap)
		cap *= 2;
	keys = calloc(entries.n, sizeof(char *));
	ht = malloc(cap * sizeof(int));
	if (!keys || !ht) {
		cache_clear();
		dirty = true;
		return;
	}
	ht_cap = cap;
	for (size_t i = 0; i < cap; i++)
		ht[i] = -1;
	for (int i = 0; i < entries.n; i++) {
		const char *k = norm_key(entries.uris[i], buf, sizeof(buf));
		keys[i] = strdup(k ? k : entries.uris[i]);
		if (!keys[i])
			continue;
		size_t j = (size_t)fnv(keys[i]) & (cap - 1);
		while (ht[j] >= 0) {
			if (!strcmp(keys[ht[j]], keys[i]))
				break;
			j = (j + 1) & (cap - 1);
		}
		if (ht[j] < 0)
			ht[j] = i;
	}
}

static int find_key(const char *key)
{
	if (!key || !key[0] || !ht)
		return -1;
	for (size_t j = (size_t)fnv(key) & (ht_cap - 1); ht[j] >= 0; j = (j + 1) & (ht_cap - 1))
		if (keys[ht[j]] && !strcmp(keys[ht[j]], key))
			return ht[j];
	return -1;
}

void favs_invalidate(void)
{
	dirty = true;
}

bool favs_has(const char *uri)
{
	char buf[2048];
	const char *k = norm_key(uri, buf, sizeof(buf));

	if (!k)
		return false;
	ensure_loaded();
	return find_key(k) >= 0;
}

int favs_toggle(const char *uri)
{
	char key[2048], store[2048];
	const char *k = norm_key(uri, key, sizeof(key));
	char *u;
	int r;

	if (!k) {
		ui_toast("Cannot favorite this song");
		return -1;
	}
	ensure_loaded();
	if (find_key(k) >= 0) {
		for (int i = entries.n - 1; i >= 0; i--) {
			if (keys[i] && !strcmp(keys[i], k) && !mpdc_playlist_remove(FAV_PLAYLIST, i)) {
				dirty = true;
				ui_toast("Could not update favorites");
				return -1;
			}
		}
		app_notify(EV_PLAYLISTS);
		ui_toast("Removed from favorites");
		return 0;
	}
	r = snprintf(store, sizeof(store), "%s", !strncmp(uri, "file://", 7) ? uri : k);
	if (r < 0 || (size_t)r >= sizeof(store)) {
		ui_toast("Cannot favorite this song");
		return -1;
	}
	u = store;
	if (mpdc_playlist_append(FAV_PLAYLIST, &u, 1) < 0) {
		ui_toast("Could not save favorites");
		return -1;
	}
	ui_toast("Added to favorites");
	return 1;
}

int favs_count(void)
{
	ensure_loaded();
	return entries.n;
}

char *const *favs_uris(void)
{
	ensure_loaded();
	return entries.uris;
}
