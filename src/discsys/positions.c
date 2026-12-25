#include "discsys.h"

#include <disc/paths.h>
#include <disc/settings.h>
#include <mpd/client.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <syslog.h>

/* Per-file playback positions for audiobooks and podcasts, kept in a dedicated
 * file (disc_data_path("positions")) so the shared state file does not grow
 * without bound. Writes are debounced and happen only on playback events;
 * between events a 600 s heartbeat saves the calculated position (last
 * elapsed plus the monotonic time since) without asking MPD. The table holds
 * at most POS_MAX entries (oldest dropped first, LRU by save order) and is
 * cleared when the music card changes. */

#define POS_MAX 512
#define POS_MIN_S 10	  /* positions below this count as "not started" */
#define POS_END_MARGIN_S 15 /* within this of the end counts as "finished" */
#define RESTORE_WINDOW_S 5	/* resume only while the track is this young */
#define HEARTBEAT_S 600	/* save a long playback that may never pause */
#define SAVE_DELAY_S 10

struct pos_entry {
	int pos;     /* seconds */
	unsigned seq; /* save order, for LRU */
};

struct pos_item {
	const char *uri;
	struct pos_entry *e;
};

static GHashTable *table;
static unsigned seq_counter;
static int card_hash;
static guint save_src;
static bool dirty;

static char *cur_uri;
static int cur_sid = -1;
static int cur_pos_s, cur_dur_s;
static enum play_state cur_state = PS_UNKNOWN;
static bool restore_armed;
static int last_elapsed_s;
static gint64 last_elapsed_at_ms;
static guint hb_src;

/* The position between playback events, from the last reported elapsed time
 * plus the monotonic time since. MPD sends no events during steady playback,
 * so the heartbeat has to calculate instead of asking. */
static int calculated_pos(void)
{
	gint64 delta_ms;
	int pos;

	if (cur_state != PS_PLAY)
		return last_elapsed_s;
	delta_ms = now_ms() - last_elapsed_at_ms;
	pos = last_elapsed_s + (int)(delta_ms / 1000);
	return cur_dur_s > 0 && pos > cur_dur_s ? cur_dur_s : pos;
}

static gboolean heartbeat_cb(gpointer data)
{
	(void)data;
	if (cur_uri)
		positions_save(cur_uri, calculated_pos(), cur_dur_s);
	return G_SOURCE_CONTINUE;
}

static bool first_component_is(const char *uri, const char *name)
{
	return strcspn(uri, "/") == strlen(name) && !strncasecmp(uri, name, strlen(name));
}

/* The configured folder is a path relative to the music root; a track matches
 * when the uri equals it or lives below it (case-insensitive, so "Books" also
 * covers a card that stores it as "books"). */
static bool dir_matches(const char *uri, const char *key)
{
	const char *dir = set_get(key);
	size_t n = dir ? strlen(dir) : 0;

	while (n && dir[n - 1] == '/')
		n--;
	/* "none" is the explicit clear: never matches, and no fallback either */
	return n && strcasecmp(dir, "none") && !strncasecmp(uri, dir, n) && (!uri[n] || uri[n] == '/');
}

enum content_kind content_kind_of(const char *uri)
{
	if (!uri)
		return CK_MUSIC;
	if (dir_matches(uri, "lib.audiobooks_dir") ||
	    (set_is_default("lib.audiobooks_dir") &&
	     (first_component_is(uri, "audiobooks") || first_component_is(uri, "audiobook"))))
		return CK_BOOK;
	if (dir_matches(uri, "lib.podcasts_dir") ||
	    (set_is_default("lib.podcasts_dir") &&
	     (first_component_is(uri, "podcasts") || first_component_is(uri, "podcast"))))
		return CK_PODCAST;
	return CK_MUSIC;
}

static void trim(void)
{
	while (g_hash_table_size(table) > POS_MAX) {
		GHashTableIter it;
		gpointer k, v;
		const char *oldest_key = NULL;
		unsigned oldest_seq = 0;

		g_hash_table_iter_init(&it, table);
		while (g_hash_table_iter_next(&it, &k, &v)) {
			struct pos_entry *e = v;

			if (!oldest_key || e->seq < oldest_seq) {
				oldest_key = k;
				oldest_seq = e->seq;
			}
		}
		if (!oldest_key)
			break;
		g_hash_table_remove(table, oldest_key);
	}
}

static gboolean save_cb(gpointer data)
{
	(void)data;
	save_src = 0;
	positions_flush();
	return G_SOURCE_REMOVE;
}

static void mark_dirty(void)
{
	dirty = true;
	if (!save_src)
		save_src = g_timeout_add_seconds(SAVE_DELAY_S, save_cb, NULL);
}

int positions_get(const char *uri)
{
	struct pos_entry *e = uri ? g_hash_table_lookup(table, uri) : NULL;

	return e ? e->pos : 0;
}

void positions_del(const char *uri)
{
	if (uri && g_hash_table_remove(table, uri))
		mark_dirty();
}

void positions_save(const char *uri, int pos_s, int dur_s)
{
	struct pos_entry *e;

	if (!uri || content_kind_of(uri) == CK_MUSIC || strchr(uri, '\t') || strchr(uri, '\n'))
		return;
	if (pos_s < POS_MIN_S || (dur_s > 0 && pos_s >= dur_s - POS_END_MARGIN_S)) {
		positions_del(uri);
		return;
	}
	e = g_hash_table_lookup(table, uri);
	if (e && e->pos == pos_s)
		return;
	if (!e) {
		e = g_new(struct pos_entry, 1);
		g_hash_table_insert(table, g_strdup(uri), e);
	}
	e->pos = pos_s;
	e->seq = ++seq_counter;
	trim();
	mark_dirty();
}

static int by_seq(const void *a, const void *b)
{
	const struct pos_item *ia = a, *ib = b;

	return (ia->e->seq > ib->e->seq) - (ia->e->seq < ib->e->seq);
}

void positions_flush(void)
{
	GHashTableIter it;
	gpointer k, v;
	FILE *f;
	struct pos_item *items;
	guint i, n;

	if (save_src) {
		g_source_remove(save_src);
		save_src = 0;
	}
	if (!dirty)
		return;
	trim();
	n = g_hash_table_size(table);
	items = g_new(struct pos_item, n ? n : 1);
	i = 0;
	g_hash_table_iter_init(&it, table);
	while (g_hash_table_iter_next(&it, &k, &v))
		items[i++] = (struct pos_item){ k, v };
	qsort(items, i, sizeof(*items), by_seq);
	if ((f = fopen(disc_data_path("positions.new"), "w"))) {
		fprintf(f, "#v1 card=%d\n", card_hash);
		for (guint j = 0; j < i; j++)
			fprintf(f, "%d\t%u\t%s\n", items[j].e->pos, items[j].e->seq, items[j].uri);
		if (fclose(f) == 0 && rename(disc_data_path("positions.new"), disc_data_path("positions")) == 0)
			dirty = false;
		else
			logmsg(LOG_ERR, "saving positions failed");
	}
	g_free(items);
}

static void load(void)
{
	char line[2048];
	FILE *f = fopen(disc_data_path("positions"), "r");

	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		char *t1, *t2;
		struct pos_entry *e;

		line[strcspn(line, "\n")] = 0;
		if (line[0] == '#') {
			int h;

			if (sscanf(line, "#v1 card=%d", &h) == 1)
				card_hash = h;
			continue;
		}
		if (!(t1 = strchr(line, '\t')) || !(t2 = strchr(t1 + 1, '\t')))
			continue;
		*t1 = *t2 = 0;
		e = g_new(struct pos_entry, 1);
		e->pos = atoi(line);
		e->seq = (unsigned)strtoul(t1 + 1, NULL, 10);
		if (e->pos < POS_MIN_S) {
			g_free(e);
			continue;
		}
		g_hash_table_insert(table, g_strdup(t2 + 1), e);
		if (e->seq > seq_counter)
			seq_counter = e->seq;
	}
	fclose(f);
	trim();
}

void positions_init(void)
{
	table = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	load();
}

void positions_on_card(int hash)
{
	if (!hash)
		return;
	if (card_hash && hash != card_hash) {
		int n = (int)g_hash_table_size(table);

		g_hash_table_remove_all(table);
		logmsg(LOG_INFO, "positions: card changed, dropped %d entries", n);
		mark_dirty();
		/* The current track belongs to the old card: forget it, or the
		 * next save would write its position into the empty table (and
		 * a same-path file on the new card would resume there). */
		g_free(cur_uri);
		cur_uri = NULL;
		cur_sid = -1;
		cur_pos_s = 0;
		cur_dur_s = 0;
		last_elapsed_s = 0;
		restore_armed = false;
		if (hb_src) {
			g_source_remove(hb_src);
			hb_src = 0;
		}
	}
	card_hash = hash;
}

/* Folders plays files that are not in the MPD database under a file:// uri
 * with the absolute path (through the sdfile link). The key is always the
 * path relative to the music root, so both forms share one position. */
static char *uri_key(const char *uri)
{
	const char *root = disc_music_root();
	const char *link = disc_run_path("sdfile");
	size_t rn = strlen(root), ln = strlen(link);

	if (uri && !strncmp(uri, "file://", 7))
		uri += 7;
	if (uri && ln && !strncmp(uri, link, ln) && uri[ln] == '/')
		uri += ln + 1;
	else if (uri && !strncmp(uri, root, rn) && uri[rn] == '/')
		uri += rn + 1;
	return g_strdup(uri ? uri : "");
}

/* Save the current track's position, calculated from the last reported
 * elapsed time: for paths that cannot wait for the next MPD event (power-off
 * pauses MPD and flushes settings before the pause event arrives). Only while
 * playing: a pause and a stop already save the position, and a track that
 * never played would store 0 and delete the saved one. */
void positions_save_now(void)
{
	if (cur_uri && cur_state == PS_PLAY)
		positions_save(cur_uri, calculated_pos(), cur_dur_s);
}

void positions_observe(struct mpd_connection *c, const char *uri, int sid, int pos_s, int dur_s, enum play_state st)
{
	/* The song id changes whenever the track is queued again, so a replay
	 * of the same file counts as a new track while a seek does not. */
	char *key = uri ? uri_key(uri) : NULL;
	bool new_track = key ? sid != cur_sid : cur_uri != NULL;
	enum play_state prev = cur_state;

	(void)c;
	/* Music has no position: when the old and the new track are both
	 * music, only keep the track fields in step. */
	if ((!key || content_kind_of(key) == CK_MUSIC) &&
	    (!cur_uri || content_kind_of(cur_uri) == CK_MUSIC)) {
		g_free(cur_uri);
		cur_uri = key;
		cur_sid = key ? sid : -1;
		cur_pos_s = 0;
		cur_dur_s = key ? dur_s : 0;
		last_elapsed_s = 0;
		last_elapsed_at_ms = now_ms();
		restore_armed = false;
		if (hb_src) {
			g_source_remove(hb_src);
			hb_src = 0;
		}
		cur_state = st;
		return;
	}
	if (new_track) {
		/* Save the outgoing track's calculated position (steady playback
		 * sends no events) before the track fields change. */
		int old_pos = cur_uri ? calculated_pos() : 0;

		if (cur_uri && old_pos >= POS_MIN_S)
			positions_save(cur_uri, old_pos, cur_dur_s);
		g_free(cur_uri);
		cur_uri = key;
		key = NULL;
		cur_sid = uri ? sid : -1;
		cur_pos_s = 0;
		cur_dur_s = uri ? dur_s : 0;
		last_elapsed_s = 0;
		last_elapsed_at_ms = now_ms();
		/* Every fresh track gets a resume chance, whether playback
		 * started from a stop or the queue moved on seamlessly. */
		restore_armed = true;
	} else {
		cur_dur_s = dur_s;
	}
	g_free(key);
	if ((st == PS_PLAY || st == PS_PAUSE) && pos_s > 0) {
		cur_pos_s = pos_s;
		last_elapsed_s = pos_s;
		last_elapsed_at_ms = now_ms();
	}

	/* Past the restore window there is nothing to restore (a pause after
	 * a seek, or events that merged into one observation); disarm first
	 * so the position may be saved again below. */
	if (restore_armed && pos_s > RESTORE_WINDOW_S)
		restore_armed = false;

	/* Save the progress of the track that is already under way. A track
	 * that just appeared (new_track) has no progress yet: saving it would
	 * store a bogus position and can delete the restored one. While a
	 * restore is armed the current track must not be saved either: its
	 * first observation (a pause at 0 after a resume-seek to 0, say)
	 * would delete the position about to be restored. A merged batch can
	 * make the first observation a pause past 0: that is real progress
	 * and is saved. */
	if (!restore_armed && cur_uri && content_kind_of(cur_uri) != CK_MUSIC) {
		if (st == PS_PAUSE && (!new_track || pos_s >= POS_MIN_S))
			positions_save(cur_uri, pos_s, dur_s);
		else if (st == PS_STOP && !new_track && prev != PS_STOP && prev != PS_UNKNOWN)
			positions_save(cur_uri, calculated_pos(), cur_dur_s);
		else if (st == PS_PLAY && (prev == PS_PLAY || (new_track && pos_s >= POS_MIN_S)))
			positions_save(cur_uri, pos_s, dur_s); /* seeks while playing land here */
	}

	if (restore_armed && st == PS_PLAY && cur_uri && content_kind_of(cur_uri) != CK_MUSIC) {
		int saved = positions_get(cur_uri);

		if (pos_s > RESTORE_WINDOW_S) {
			restore_armed = false; /* already listening, don't yank */
		} else if (saved >= POS_MIN_S && (cur_dur_s == 0 || saved < cur_dur_s - POS_END_MARGIN_S)) {
			/* The seek runs off the main loop: a decoder that
			 * cannot seek must not stall keys and volume. MPD
			 * keeps the seek until the decoder is ready. */
			mpdc_seek_async(cur_sid, saved);
			restore_armed = false;
			logmsg(LOG_INFO, "positions: resume %s at %ds", cur_uri, saved);
		} else {
			restore_armed = false;
		}
	}
	if (!cur_uri)
		restore_armed = false;

	/* Stop then play of the same track: the song id does not change, so
	 * arm here or the restart would lose the position. After the save
	 * block, so the stop itself still saves. */
	if (st == PS_STOP && prev != PS_STOP)
		restore_armed = true;

	/* The heartbeat runs only while a book or a podcast plays, and saves
	 * the calculated position: no request to MPD. */
	if (cur_uri && content_kind_of(cur_uri) != CK_MUSIC && st == PS_PLAY) {
		if (!hb_src)
			hb_src = g_timeout_add_seconds(HEARTBEAT_S, heartbeat_cb, NULL);
	} else if (hb_src) {
		g_source_remove(hb_src);
		hb_src = 0;
	}
	cur_state = st;
}
