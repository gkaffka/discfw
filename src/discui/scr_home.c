#include "ui.h"

#include <disc/settings.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum home_layout { HL_GRID, HL_RING, HL_DIAL, HL_PILLS, HL_WHEEL, HL_COUNT };

#define WHEEL_CX SCR_R
#define WHEEL_CY 188
#define WHEEL_OUT_R 148
#define WHEEL_IN_R 38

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
	bool accent;
} ring_slots[] = {
	{ 0, 0, 7, 100, true },       /* Playing: center hub */
	{ 1, -67, -91, 96, false },   /* Folders: upper-left */
	{ 3, 67, -91, 96, false },    /* Library: upper-right */
	{ 2, -110, 36, 96, false },   /* Playlists: mid-left */
	{ 4, 110, 36, 96, false },    /* Queue: mid-right */
	{ 5, 0, 118, 96, false },     /* Settings: bottom */
};

/* 6 equal circles spaced 60 degrees apart around an open center ring. */
static const struct {
	int tile;
	int dx, dy;
	bool accent;
} dial_slots[] = {
	{ 0, -56, -91, true },   /* Playing: 11 o'clock */
	{ 1, 56, -91, false },   /* Folders: 1 o'clock */
	{ 3, 112, 6, false },    /* Library: 3 o'clock */
	{ 4, 56, 103, false },   /* Queue: 5 o'clock */
	{ 5, -56, 103, false },  /* Settings: 7 o'clock */
	{ 2, -112, 6, false },   /* Playlists: 9 o'clock */
};

/* 1-2-2-1 horizontal capsules matched to the circular chords of the display. */
static const struct {
	int tile;
	int dx, dy;
	int w, h;
	bool row, accent;
} pill_slots[] = {
	{ 0, 0, -98, 168, 58, true, true },     /* Playing: top wide */
	{ 1, -74, -26, 136, 66, false, false }, /* Folders: upper-left */
	{ 3, 74, -26, 136, 66, false, false },  /* Library: upper-right */
	{ 2, -74, 50, 136, 66, false, false },  /* Playlists: lower-left */
	{ 4, 74, 50, 136, 66, false, false },   /* Queue: lower-right */
	{ 5, 0, 121, 160, 56, true, false },    /* Settings: bottom wide */
};

/* 6 radial 56-degree wedges around (WHEEL_CX, WHEEL_CY). LVGL angles: 0=right, 90=bottom, 180=left, 270=top. */
static const struct {
	int tile;
	int a0, a1;
	int dx, dy;
	bool accent;
} wheel_slots[] = {
	{ 0, 212, 268, -50, -79, true },  /* Playing: 240 deg (11 o'clock) */
	{ 1, 272, 328, 50, -79, false },  /* Folders: 300 deg (1 o'clock) */
	{ 3, 332, 28, 100, 8, false },    /* Library: 0 deg (3 o'clock) */
	{ 4, 32, 88, 50, 95, false },     /* Queue: 60 deg (5 o'clock) */
	{ 5, 92, 148, -50, 95, false },   /* Settings: 120 deg (7 o'clock) */
	{ 2, 152, 208, -100, 8, false },  /* Playlists: 180 deg (9 o'clock) */
};

struct home {
	lv_obj_t *scr, *body;
	lv_obj_t *arcs[sizeof(wheel_slots) / sizeof(wheel_slots[0])];
	int pressed_wedge, lit_wedge;
	enum home_layout layout;
};

static enum home_layout current_layout(void)
{
	int v = set_get_enum("ui.home_layout");
	return v >= 0 && v < HL_COUNT ? (enum home_layout)v : HL_GRID;
}

static void on_tile(lv_event_t *e)
{
	const struct tile *t = lv_event_get_user_data(e);
	nav_push(t->ops, NULL);
}

static lv_obj_t *make_wrap(lv_obj_t *parent)
{
	lv_obj_t *wrap = lv_obj_create(parent);

	lv_obj_remove_style_all(wrap);
	lv_obj_set_size(wrap, SCR_W, SCR_H);
	lv_obj_center(wrap);
	lv_obj_set_scrollable(wrap, false);
	lv_obj_set_clickable(wrap, false);
	return wrap;
}

static void make_circle_btn(lv_obj_t *parent, const struct tile *t, int dx, int dy, int size, bool accent, bool big_icon)
{
	lv_obj_t *b = lv_button_create(parent), *icon, *label;

	lv_obj_set_size(b, size, size);
	lv_obj_align(b, LV_ALIGN_CENTER, dx, dy);
	lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_pad_all(b, 0, 0);
	lv_obj_set_style_shadow_width(b, 0, 0);
	lv_obj_set_style_bg_color(b, lv_color_hex(0x262626), 0);
	if (accent) {
		lv_obj_set_style_border_width(b, 2, 0);
		lv_obj_set_style_border_color(b, app.accent, 0);
	}
	lv_obj_add_event_cb(b, on_tile, LV_EVENT_CLICKED, (void *)t);
	icon = ui_label(b, big_icon ? app.font.icon_big : app.font.icon, t->sym);
	lv_obj_align(icon, LV_ALIGN_CENTER, accent ? 2 : 0, big_icon ? -11 : -14);
	lv_obj_set_style_text_color(icon, app.accent, 0);
	label = ui_label(b, app.font.s, t->label);
	lv_obj_align(label, LV_ALIGN_CENTER, 0, big_icon ? 22 : 15);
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
	lv_obj_t *wrap = make_wrap(h->scr);

	for (size_t i = 0; i < sizeof(ring_slots) / sizeof(ring_slots[0]); i++)
		make_circle_btn(wrap, &tiles[ring_slots[i].tile], ring_slots[i].dx, ring_slots[i].dy,
				ring_slots[i].size, ring_slots[i].accent, ring_slots[i].accent);
	h->body = wrap;
}

static void build_dial(struct home *h)
{
	lv_obj_t *wrap = make_wrap(h->scr);
	lv_obj_t *guide = lv_obj_create(wrap);

	lv_obj_remove_style_all(guide);
	lv_obj_set_size(guide, 224, 224);
	lv_obj_align(guide, LV_ALIGN_CENTER, 0, 6);
	lv_obj_set_style_radius(guide, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_border_width(guide, 2, 0);
	lv_obj_set_style_border_color(guide, lv_color_hex(0x222222), 0);
	lv_obj_set_style_border_opa(guide, LV_OPA_COVER, 0);
	lv_obj_set_clickable(guide, false);
	for (size_t i = 0; i < sizeof(dial_slots) / sizeof(dial_slots[0]); i++)
		make_circle_btn(wrap, &tiles[dial_slots[i].tile], dial_slots[i].dx, dial_slots[i].dy,
				96, dial_slots[i].accent, false);
	h->body = wrap;
}

static void build_pills(struct home *h)
{
	lv_obj_t *wrap = make_wrap(h->scr);

	for (size_t i = 0; i < sizeof(pill_slots) / sizeof(pill_slots[0]); i++) {
		const struct tile *t = &tiles[pill_slots[i].tile];
		lv_obj_t *b = lv_button_create(wrap), *icon, *label;

		lv_obj_set_size(b, pill_slots[i].w, pill_slots[i].h);
		lv_obj_align(b, LV_ALIGN_CENTER, pill_slots[i].dx, pill_slots[i].dy);
		lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_pad_all(b, 0, 0);
		lv_obj_set_style_shadow_width(b, 0, 0);
		lv_obj_set_style_bg_color(b, lv_color_hex(0x262626), 0);
		if (pill_slots[i].accent) {
			lv_obj_set_style_border_width(b, 2, 0);
			lv_obj_set_style_border_color(b, app.accent, 0);
		}
		lv_obj_add_event_cb(b, on_tile, LV_EVENT_CLICKED, (void *)t);
		if (pill_slots[i].row) {
			lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
			lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
			lv_obj_set_style_pad_column(b, 10, 0);
			icon = ui_label(b, app.font.icon, t->sym);
			lv_obj_set_style_text_color(icon, app.accent, 0);
			ui_label(b, app.font.s, t->label);
		} else {
			icon = ui_label(b, app.font.icon, t->sym);
			lv_obj_align(icon, LV_ALIGN_CENTER, 0, -13);
			lv_obj_set_style_text_color(icon, app.accent, 0);
			label = ui_label(b, app.font.s, t->label);
			lv_obj_align(label, LV_ALIGN_CENTER, 0, 14);
		}
	}
	h->body = wrap;
}

static int wheel_wedge_at(int x, int y)
{
	int dx = x - WHEEL_CX, dy = y - WHEEL_CY;
	int r2 = dx * dx + dy * dy;
	float deg;

	if (r2 < WHEEL_IN_R * WHEEL_IN_R || r2 > WHEEL_OUT_R * WHEEL_OUT_R)
		return -1;
	deg = atan2f((float)dy, (float)dx) * (180.0f / 3.14159265f);
	if (deg < 0.0f)
		deg += 360.0f;
	for (int i = 0; i < (int)(sizeof(wheel_slots) / sizeof(wheel_slots[0])); i++) {
		float a0 = (float)wheel_slots[i].a0;
		float a1 = (float)wheel_slots[i].a1;
		bool in = a0 < a1 ? (deg >= a0 && deg <= a1) : (deg >= a0 || deg <= a1);
		if (in)
			return i;
	}
	return -1;
}

static void wheel_set_lit(struct home *h, int w)
{
	if (w < 0 || w >= (int)(sizeof(h->arcs) / sizeof(h->arcs[0])) || !h->arcs[w])
		w = -1;
	if (h->lit_wedge == w)
		return;
	if (h->lit_wedge >= 0 && h->arcs[h->lit_wedge])
		lv_obj_set_style_arc_color(h->arcs[h->lit_wedge], lv_color_hex(0x262626), LV_PART_MAIN);
	h->lit_wedge = w;
	if (w >= 0)
		lv_obj_set_style_arc_color(h->arcs[w], lv_color_hex(0x3a3a3a), LV_PART_MAIN);
}

static void on_wheel_event(lv_event_t *e)
{
	struct home *h = lv_event_get_user_data(e);
	lv_obj_t *target = lv_event_get_target_obj(e);
	lv_event_code_t code = lv_event_get_code(e);
	lv_indev_t *in = lv_indev_active();
	lv_point_t p;

	if (h->layout != HL_WHEEL)
		return;
	if (code == LV_EVENT_PRESSED) {
		int w = -1;
		if (target != h->scr)
			w = (int)(uintptr_t)lv_obj_get_user_data(target);
		else if (in) {
			lv_indev_get_point(in, &p);
			w = wheel_wedge_at(p.x, p.y);
		}
		h->pressed_wedge = w;
		wheel_set_lit(h, w);
	} else if (code == LV_EVENT_PRESSING) {
		if (h->pressed_wedge < 0 || !in)
			return;
		lv_indev_get_point(in, &p);
		wheel_set_lit(h, wheel_wedge_at(p.x, p.y) == h->pressed_wedge ? h->pressed_wedge : -1);
	} else if (code == LV_EVENT_RELEASED) {
		wheel_set_lit(h, -1);
	} else if (code == LV_EVENT_PRESS_LOST) {
		wheel_set_lit(h, -1);
		h->pressed_wedge = -1;
	} else if (code == LV_EVENT_CLICKED) {
		int w = h->pressed_wedge;
		wheel_set_lit(h, -1);
		h->pressed_wedge = -1;
		if (w < 0 || w >= (int)(sizeof(wheel_slots) / sizeof(wheel_slots[0])))
			return;
		if (in) {
			lv_indev_get_point(in, &p);
			if (wheel_wedge_at(p.x, p.y) != w)
				return;
		} else if (target == h->scr) {
			return;
		}
		nav_push(tiles[wheel_slots[w].tile].ops, NULL);
	}
}

static void add_wheel_events(lv_obj_t *o, struct home *h)
{
	lv_obj_add_event_cb(o, on_wheel_event, LV_EVENT_PRESSED, h);
	lv_obj_add_event_cb(o, on_wheel_event, LV_EVENT_PRESSING, h);
	lv_obj_add_event_cb(o, on_wheel_event, LV_EVENT_RELEASED, h);
	lv_obj_add_event_cb(o, on_wheel_event, LV_EVENT_PRESS_LOST, h);
	lv_obj_add_event_cb(o, on_wheel_event, LV_EVENT_CLICKED, h);
}

static lv_obj_t *make_wedge_arc(lv_obj_t *parent, int a0, int a1, int width, lv_color_t color)
{
	lv_obj_t *arc = lv_arc_create(parent);

	lv_obj_set_size(arc, WHEEL_OUT_R * 2, WHEEL_OUT_R * 2);
	lv_obj_align(arc, LV_ALIGN_CENTER, 0, WHEEL_CY - SCR_R);
	lv_arc_set_bg_angles(arc, a0, a1);
	lv_arc_set_angles(arc, 0, 0);
	lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
	lv_obj_set_style_arc_width(arc, width, LV_PART_MAIN);
	lv_obj_set_style_arc_color(arc, color, LV_PART_MAIN);
	lv_obj_set_style_arc_rounded(arc, false, LV_PART_MAIN);
	lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_INDICATOR);
	lv_obj_set_clickable(arc, false);
	return arc;
}

static void build_wheel(struct home *h)
{
	lv_obj_t *wrap = make_wrap(h->scr);
	lv_obj_t *hub, *dot;

	for (size_t i = 0; i < sizeof(wheel_slots) / sizeof(wheel_slots[0]); i++) {
		h->arcs[i] = make_wedge_arc(wrap, wheel_slots[i].a0, wheel_slots[i].a1,
					    WHEEL_OUT_R - WHEEL_IN_R, lv_color_hex(0x262626));
		if (wheel_slots[i].accent)
			make_wedge_arc(wrap, wheel_slots[i].a0, wheel_slots[i].a1, 3, app.accent);
	}

	/* Center hub with accent spindle dot. */
	hub = lv_obj_create(wrap);
	lv_obj_remove_style_all(hub);
	lv_obj_set_size(hub, (WHEEL_IN_R - 4) * 2, (WHEEL_IN_R - 4) * 2);
	lv_obj_align(hub, LV_ALIGN_CENTER, 0, WHEEL_CY - SCR_R);
	lv_obj_set_style_radius(hub, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_bg_color(hub, lv_color_hex(0x141414), 0);
	lv_obj_set_style_bg_opa(hub, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(hub, 1, 0);
	lv_obj_set_style_border_color(hub, lv_color_hex(0x333333), 0);
	lv_obj_set_style_border_opa(hub, LV_OPA_COVER, 0);
	lv_obj_set_clickable(hub, false);

	dot = lv_obj_create(hub);
	lv_obj_remove_style_all(dot);
	lv_obj_set_size(dot, 10, 10);
	lv_obj_center(dot);
	lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_bg_color(dot, app.accent, 0);
	lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
	lv_obj_set_clickable(dot, false);

	/* Transparent interior buttons carry icon/label & focus; h->scr polar fallback covers the rest of each wedge. */
	for (size_t i = 0; i < sizeof(wheel_slots) / sizeof(wheel_slots[0]); i++) {
		const struct tile *t = &tiles[wheel_slots[i].tile];
		lv_obj_t *b = lv_button_create(wrap), *icon, *label;

		lv_obj_remove_style_all(b);
		lv_obj_set_size(b, 78, 58);
		lv_obj_align(b, LV_ALIGN_CENTER, wheel_slots[i].dx, wheel_slots[i].dy);
		lv_obj_set_user_data(b, (void *)(uintptr_t)i);
		add_wheel_events(b, h);
		icon = ui_label(b, app.font.icon, t->sym);
		lv_obj_align(icon, LV_ALIGN_CENTER, wheel_slots[i].accent ? 2 : 0, -12);
		lv_obj_set_style_text_color(icon, app.accent, 0);
		label = ui_label(b, app.font.s, t->label);
		lv_obj_align(label, LV_ALIGN_CENTER, 0, 13);
		lv_obj_set_style_text_color(label, lv_color_white(), 0);
	}
	h->body = wrap;
}

static void rebuild(struct home *h, enum home_layout layout)
{
	h->pressed_wedge = -1;
	h->lit_wedge = -1;
	memset(h->arcs, 0, sizeof(h->arcs));
	if (h->body)
		lv_obj_delete(h->body);
	h->layout = layout;
	switch (layout) {
	case HL_RING:
		build_ring(h);
		break;
	case HL_DIAL:
		build_dial(h);
		break;
	case HL_PILLS:
		build_pills(h);
		break;
	case HL_WHEEL:
		build_wheel(h);
		break;
	default:
		build_grid(h);
		break;
	}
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
	h->pressed_wedge = -1;
	h->lit_wedge = -1;
	add_wheel_events(h->scr, h);
	rebuild(h, current_layout());
	app_listen(h->scr, EV_SETTINGS, on_event, h);
	lv_obj_add_event_cb(h->scr, on_delete, LV_EVENT_DELETE, h);
	return h->scr;
}

const struct screen_ops scr_home = { .name = "home", .create = create };
