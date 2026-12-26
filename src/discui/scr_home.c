#include "ui.h"

#include <disc/settings.h>
#include <stdlib.h>

enum home_layout { HL_GRID, HL_RING };

struct tile {
	const char *sym, *label;
	const struct screen_ops *ops;
};

static const struct tile tiles[] = {
	{ LV_SYMBOL_PLAY, "Playing", &scr_np },
	{ LV_SYMBOL_DIRECTORY, "Folders", &scr_folders },
	{ LV_SYMBOL_FILE, "Playlists", &scr_playlists },
	{ LV_SYMBOL_AUDIO, "Library", &scr_library },
	{ LV_SYMBOL_LIST, "Queue", &scr_queue },
	{ LV_SYMBOL_SETTINGS, "Settings", &scr_settings },
};

/* Center hub (Playing) + 5 outer circles arranged evenly around the circular display. */
static const struct {
	int tile;
	int dx, dy;
	int size;
	bool center;
} ring_slots[] = {
	{ 0, 0, 7, 100, true },       /* Playing: center hub */
	{ 1, -67, -91, 96, false },   /* Folders: upper-left */
	{ 3, 67, -91, 96, false },    /* Library: upper-right */
	{ 2, -110, 36, 96, false },   /* Playlists: mid-left */
	{ 4, 110, 36, 96, false },    /* Queue: mid-right */
	{ 5, 0, 118, 96, false },     /* Settings: bottom */
};

struct home {
	lv_obj_t *scr, *body;
	enum home_layout layout;
};

static enum home_layout current_layout(void)
{
	return set_get_enum("ui.home_layout") == HL_RING ? HL_RING : HL_GRID;
}

static void on_tile(lv_event_t *e)
{
	const struct tile *t = lv_event_get_user_data(e);
	nav_push(t->ops, NULL);
}

static void build_grid(struct home *h)
{
	lv_obj_t *grid = lv_obj_create(h->scr);

	lv_obj_remove_style_all(grid);
	lv_obj_set_size(grid, 270, 260);
	lv_obj_align(grid, LV_ALIGN_CENTER, 0, 10);
	lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_SPACE_EVENLY);
	lv_obj_set_scrollable(grid, false);
	lv_obj_set_clickable(grid, false);
	for (size_t i = 0; i < sizeof(tiles) / sizeof(tiles[0]); i++) {
		lv_obj_t *b = lv_button_create(grid), *icon, *label;
		lv_obj_set_size(b, 120, 74);
		lv_obj_set_style_radius(b, 18, 0);
		lv_obj_set_style_shadow_width(b, 0, 0);
		lv_obj_set_style_bg_color(b, lv_color_hex(0x262626), 0);
		lv_obj_add_event_cb(b, on_tile, LV_EVENT_CLICKED, (void *)&tiles[i]);
		icon = ui_label(b, app.font.icon, tiles[i].sym);
		lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, 4);
		lv_obj_set_style_text_color(icon, app.accent, 0);
		label = ui_label(b, app.font.s, tiles[i].label);
		lv_obj_align(label, LV_ALIGN_BOTTOM_MID, 0, -2);
	}
	h->body = grid;
}

static void build_ring(struct home *h)
{
	lv_obj_t *wrap = lv_obj_create(h->scr);

	lv_obj_remove_style_all(wrap);
	lv_obj_set_size(wrap, SCR_W, SCR_H);
	lv_obj_center(wrap);
	lv_obj_set_scrollable(wrap, false);
	lv_obj_set_clickable(wrap, false);
	for (size_t i = 0; i < sizeof(ring_slots) / sizeof(ring_slots[0]); i++) {
		const struct tile *t = &tiles[ring_slots[i].tile];
		bool center = ring_slots[i].center;
		lv_obj_t *b = lv_button_create(wrap), *icon, *label;

		lv_obj_set_size(b, ring_slots[i].size, ring_slots[i].size);
		lv_obj_align(b, LV_ALIGN_CENTER, ring_slots[i].dx, ring_slots[i].dy);
		lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_pad_all(b, 0, 0);
		lv_obj_set_style_shadow_width(b, 0, 0);
		lv_obj_set_style_bg_color(b, lv_color_hex(0x262626), 0);
		if (center) {
			lv_obj_set_style_border_width(b, 2, 0);
			lv_obj_set_style_border_color(b, app.accent, 0);
		}
		lv_obj_add_event_cb(b, on_tile, LV_EVENT_CLICKED, (void *)t);
		icon = ui_label(b, center ? app.font.icon_big : app.font.icon, t->sym);
		lv_obj_align(icon, LV_ALIGN_CENTER, center ? 2 : 0, center ? -11 : -14);
		lv_obj_set_style_text_color(icon, app.accent, 0);
		label = ui_label(b, app.font.s, t->label);
		lv_obj_align(label, LV_ALIGN_CENTER, 0, center ? 22 : 15);
	}
	h->body = wrap;
}

static void rebuild(struct home *h, enum home_layout layout)
{
	if (h->body)
		lv_obj_delete(h->body);
	h->layout = layout;
	if (layout == HL_RING)
		build_ring(h);
	else
		build_grid(h);
}

static void on_event(uint32_t evs, void *ctx)
{
	struct home *h = ctx;
	enum home_layout layout = current_layout();

	(void)evs;
	if (layout != h->layout)
		rebuild(h, layout);
}

static void on_delete(lv_event_t *e)
{
	free(lv_event_get_user_data(e));
}

static lv_obj_t *create(void *arg)
{
	struct home *h = calloc(1, sizeof(*h));

	(void)arg;
	if (!h)
		return NULL;
	h->scr = ui_screen("", NULL);
	rebuild(h, current_layout());
	app_listen(h->scr, EV_SETTINGS, on_event, h);
	lv_obj_add_event_cb(h->scr, on_delete, LV_EVENT_DELETE, h);
	return h->scr;
}

const struct screen_ops scr_home = { .name = "home", .create = create };
