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

static bool store_uri(const char *uri, const char *key, char *out, size_t len)
{
	int r;

	if (!strncmp(uri, "file://", 7)) {
		r = snprintf(out, len, "%s", uri);
		return r >= 0 && (size_t)r < len;
	}
	if (key[0] == '#') {
		r = snprintf(out, len, "%s/%s", disc_music_root(), key);
		return r > 0 && (size_t)r < len && out[0] == '/';
	}
	r = snprintf(out, len, "%s", key);
	return r >= 0 && (size_t)r < len;
}

static void detach_if_loaded(void)
{
	if (!strcmp(app_loaded_playlist(), FAV_PLAYLIST))
		mpdc_set_origin("");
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

static bool ensure_loaded(void)
{
	char path[1200], buf[2048];
	size_t cap = 64, need;
	int r;

	if (!dirty)
		return true;
	cache_clear();
	dirty = false;
	r = snprintf(path, sizeof(path), "%s/%s.m3u", disc_data_path("mpd/playlists"), FAV_PLAYLIST);
	if (r < 0 || (size_t)r >= sizeof(path))
		return false;
	if (m3u_read_entries(path, &entries) <= 0)
		return true;
	if ((size_t)entries.n > M3U_MAX) {
		cache_clear();
		dirty = true;
		return false;
	}
	need = ((size_t)entries.n + 1) * 2;
	while (cap < need) {
		if (cap > SIZE_MAX / 2) {
			cache_clear();
			dirty = true;
			return false;
		}
		cap *= 2;
	}
	keys = calloc((size_t)entries.n, sizeof(char *));
	ht = malloc(cap * sizeof(int));
	if (!keys || !ht) {
		cache_clear();
		dirty = true;
		return false;
	}
	ht_cap = cap;
	for (size_t i = 0; i < cap; i++)
		ht[i] = -1;
	for (int i = 0; i < entries.n; i++) {
		const char *k = norm_key(entries.uris[i], buf, sizeof(buf));
		keys[i] = strdup(k ? k : entries.uris[i]);
		if (!keys[i]) {
			cache_clear();
			dirty = true;
			return false;
		}
		size_t j = (size_t)fnv(keys[i]) & (cap - 1);
		while (ht[j] >= 0) {
			if (!strcmp(keys[ht[j]], keys[i]))
				break;
			j = (j + 1) & (cap - 1);
		}
		if (ht[j] < 0)
			ht[j] = i;
	}
	return true;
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

	if (!k || !ensure_loaded())
		return false;
	return find_key(k) >= 0;
}

int favs_add(char *const *uris, int n)
{
	char key[2048], store[2048];
	char **out_uris = NULL, **seen = NULL;
	int *seen_ht = NULL;
	size_t seen_cap = 64, need;
	int n_out = 0, r = 0;

	if (n <= 0)
		return 0;
	if ((size_t)n > M3U_MAX || !ensure_loaded())
		return -1;
	need = ((size_t)n + 1) * 2;
	while (seen_cap < need) {
		if (seen_cap > SIZE_MAX / 2)
			return -1;
		seen_cap *= 2;
	}
	out_uris = calloc((size_t)n, sizeof(char *));
	seen = calloc((size_t)n, sizeof(char *));
	seen_ht = malloc(seen_cap * sizeof(int));
	if (!out_uris || !seen || !seen_ht) {
		r = -1;
		goto out;
	}
	for (size_t i = 0; i < seen_cap; i++)
		seen_ht[i] = -1;
	for (int i = 0; i < n; i++) {
		const char *k = norm_key(uris[i], key, sizeof(key));
		size_t j;
		bool dup = false;

		if (!k || find_key(k) >= 0)
			continue;
		j = (size_t)fnv(k) & (seen_cap - 1);
		while (seen_ht[j] >= 0) {
			if (!strcmp(seen[seen_ht[j]], k)) {
				dup = true;
				break;
			}
			j = (j + 1) & (seen_cap - 1);
		}
		if (dup || !store_uri(uris[i], k, store, sizeof(store)))
			continue;
		seen[n_out] = strdup(k);
		out_uris[n_out] = strdup(store);
		if (!seen[n_out] || !out_uris[n_out]) {
			r = -1;
			goto out;
		}
		seen_ht[j] = n_out++;
	}
	if (n_out > 0) {
		r = mpdc_stored_append(FAV_PLAYLIST, out_uris, n_out);
		if (r >= 0)
			detach_if_loaded();
	}
out:
	for (int i = 0; i < n; i++) {
		free(out_uris ? out_uris[i] : NULL);
		free(seen ? seen[i] : NULL);
	}
	free(out_uris);
	free(seen);
	free(seen_ht);
	return r;
}

int favs_toggle(const char *uri)
{
	char key[2048], store[2048];
	const char *k = norm_key(uri, key, sizeof(key));
	char *u;

	if (!k) {
		ui_toast("Cannot favorite this song");
		return -1;
	}
	if (!ensure_loaded()) {
		ui_toast("Could not update favorites");
		return -1;
	}
	if (find_key(k) >= 0) {
		for (int i = entries.n - 1; i >= 0; i--) {
			if (keys[i] && !strcmp(keys[i], k) && !mpdc_stored_remove(FAV_PLAYLIST, i)) {
				dirty = true;
				ui_toast("Could not update favorites");
				return -1;
			}
		}
		detach_if_loaded();
		app_notify(EV_PLAYLISTS);
		ui_toast("Removed from favorites");
		return 0;
	}
	if (!store_uri(uri, k, store, sizeof(store))) {
		ui_toast("Cannot favorite this song");
		return -1;
	}
	u = store;
	if (mpdc_stored_append(FAV_PLAYLIST, &u, 1) < 0) {
		ui_toast("Could not save favorites");
		return -1;
	}
	detach_if_loaded();
	ui_toast("Added to favorites");
	return 1;
}

int favs_count(void)
{
	return ensure_loaded() ? entries.n : 0;
}

char *const *favs_uris(void)
{
	return ensure_loaded() ? entries.uris : NULL;
}
