#include "mpdc.h"
#include "ui.h"

#include <disc/lyrics.h>
#include <disc/settings.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RING 350
#define COVER 172
#define VINYL 180
#define LABEL 86
#define SRC 360
#define SCRUB_MS_PER_TURN 60000
#define SWIPE_UP_PX 60
#define HEART_SZ 28
#define DISC_BG_SZ 180

struct np {
	lv_obj_t *scr, *bg_img, *bg_scrim;
	lv_obj_t *ring, *time, *rem, *fmt, *box, *img, *disc, *title, *artist, *bar;
	lv_obj_t *prev_btn, *play_btn, *next_btn, *queue_btn, *menu_btn, *fav_btn;
	lv_obj_t *play_lbl, *fav_lbl, *fav_img, *seek_lbl;
	lv_timer_t *anim;
	int angle, mode;
	bool cover_style, laid_out, bar_drag;
	int press_x, press_y;
	bool scrub, swipe_armed, swiped;
	unsigned scrub_start, scrub_target;
	float scrub_last, scrub_acc;
};

enum { CM_NONE, CM_STATIC, CM_ROTATING, CM_VINYL };
enum { NP_CLASSIC, NP_COVER };

static float clamp01(float v)
{
	return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
}

static float smoothstep(float e0, float e1, float x)
{
	float t = clamp01((x - e0) / (e1 - e0));
	return t * t * (3.0f - 2.0f * t);
}

static float heart_sdf(float x, float y)
{
	x = fabsf(x);
	if (y + x > 1.0f) {
		float dx = x - 0.25f, dy = y - 0.75f;
		return sqrtf(dx * dx + dy * dy) - 0.35355339f;
	}
	float d1x = x, d1y = y - 1.0f;
	float m = 0.5f * (x + y);
	if (m < 0.0f)
		m = 0.0f;
	float d2x = x - m, d2y = y - m;
	float d1 = d1x * d1x + d1y * d1y;
	float d2 = d2x * d2x + d2y * d2y;
	return sqrtf(d1 < d2 ? d1 : d2) * (x - y < 0.0f ? -1.0f : 1.0f);
}

static const lv_image_dsc_t *heart_icon(bool filled)
{
	static lv_image_dsc_t dsc[2];
	static uint32_t px[2][HEART_SZ * HEART_SZ];
	static bool ready;

	if (!ready) {
		const float half = HEART_SZ / 2.0f, scale = 19.0f;
		for (int iy = 0; iy < HEART_SZ; iy++) {
			for (int ix = 0; ix < HEART_SZ; ix++) {
				float ux = (ix + 0.5f - half) / scale;
				float uy = (half - (iy + 0.5f)) / scale + 0.5518f;
				float d = heart_sdf(ux, uy) * scale;
				float c_out = clamp01(0.5f - (fabsf(d + 1.0f) - 1.0f));
				float c_fill = clamp01(0.5f - d);
				px[0][iy * HEART_SZ + ix] = ((uint32_t)(c_out * 255.0f + 0.5f) << 24) | 0x00ffffffu;
				px[1][iy * HEART_SZ + ix] = ((uint32_t)(c_fill * 255.0f + 0.5f) << 24) | 0x00ffffffu;
			}
		}
		for (int i = 0; i < 2; i++) {
			dsc[i].header.magic = LV_IMAGE_HEADER_MAGIC;
			dsc[i].header.cf = LV_COLOR_FORMAT_ARGB8888;
			dsc[i].header.w = HEART_SZ;
			dsc[i].header.h = HEART_SZ;
			dsc[i].header.stride = HEART_SZ * 4;
			dsc[i].data_size = HEART_SZ * HEART_SZ * 4;
			dsc[i].data = (const uint8_t *)px[i];
		}
		ready = true;
	}
	return &dsc[filled ? 1 : 0];
}

/* Accent-tinted concentric disc backdrop for Cover layout when no album art is present. */
static const lv_image_dsc_t *cover_disc_bg(void)
{
	static lv_image_dsc_t dsc;
	static uint32_t *px;

	if (px)
		return &dsc;
	px = calloc(DISC_BG_SZ * DISC_BG_SZ, sizeof(uint32_t));
	if (!px)
		return cover_placeholder();
	const float half = DISC_BG_SZ / 2.0f;
	const float ar = app.accent.red / 255.0f;
	const float ag = app.accent.green / 255.0f;
	const float ab = app.accent.blue / 255.0f;

	for (int y = 0; y < DISC_BG_SZ; y++) {
		for (int x = 0; x < DISC_BG_SZ; x++) {
			float nx = (x + 0.5f - half) / half;
			float ny = (y + 0.5f - half) / half;
			float r = sqrtf(nx * nx + ny * ny);

			/* Deep charcoal radial base with a soft accent glow slightly above center. */
			float base = 0.03f + 0.06f * clamp01(1.0f - r * 0.85f);
			float gr = sqrtf(nx * nx + (ny + 0.14f) * (ny + 0.14f));
			float glow = clamp01(1.0f - gr * 0.82f);
			glow = glow * glow * 0.34f;
			float cr = base + ar * glow;
			float cg = base + ag * glow;
			float cb = base + ab * glow;

			/* Subtle concentric disc grooves with brushed diagonal sheen. */
			float band = smoothstep(0.24f, 0.32f, r) * (1.0f - smoothstep(0.90f, 0.98f, r));
			if (band > 0.0f) {
				float ang = atan2f(ny, nx);
				float sheen = 0.5f + 0.5f * cosf((ang + 0.72f) * 2.0f);
				float groove = 0.5f + 0.5f * sinf(r * 76.0f);
				float g_amt = band * (0.045f * groove + 0.09f * sheen * (0.4f + 0.6f * groove));
				cr += (ar * 0.65f + 0.35f) * g_amt;
				cg += (ag * 0.65f + 0.35f) * g_amt;
				cb += (ab * 0.65f + 0.35f) * g_amt;
			}

			/* Recessed dark center hub with accent ring and spindle dot. */
			float hub = 1.0f - smoothstep(0.22f, 0.25f, r);
			cr *= 1.0f - 0.35f * hub;
			cg *= 1.0f - 0.35f * hub;
			cb *= 1.0f - 0.35f * hub;

			float ring = clamp01(1.0f - fabsf(r - 0.24f) * half / 1.4f) * 0.50f;
			cr = cr * (1.0f - ring) + ar * ring;
			cg = cg * (1.0f - ring) + ag * ring;
			cb = cb * (1.0f - ring) + ab * ring;

			float dot = (1.0f - smoothstep(0.035f, 0.055f, r)) * 0.65f;
			cr = cr * (1.0f - dot) + ar * dot;
			cg = cg * (1.0f - dot) + ag * dot;
			cb = cb * (1.0f - dot) + ab * dot;

			uint32_t ri = (uint32_t)(clamp01(cr) * 255.0f + 0.5f);
			uint32_t gi = (uint32_t)(clamp01(cg) * 255.0f + 0.5f);
			uint32_t bi = (uint32_t)(clamp01(cb) * 255.0f + 0.5f);
			px[y * DISC_BG_SZ + x] = 0xff000000u | (ri << 16) | (gi << 8) | bi;
		}
	}
	dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
	dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
	dsc.header.w = DISC_BG_SZ;
	dsc.header.h = DISC_BG_SZ;
	dsc.header.stride = DISC_BG_SZ * 4;
	dsc.data_size = DISC_BG_SZ * DISC_BG_SZ * 4;
	dsc.data = (const uint8_t *)px;
	return &dsc;
}

static unsigned total_ms(void)
{
	return app.mpd.total_ms ? app.mpd.total_ms : app.mpd.cur.duration_ms;
}

static void update_time_vals(struct np *n, unsigned e, unsigned t)
{
	char a[16], b[16];

	if (n->cover_style) {
		lv_label_set_text(n->time, fmt_time(a, sizeof(a), e));
		if (t) {
			unsigned rem = t > e ? t - e : 0;
			lv_label_set_text_fmt(n->rem, "-%s", fmt_time(b, sizeof(b), rem));
		} else {
			lv_label_set_text(n->rem, "--:--");
		}
	} else {
		lv_label_set_text_fmt(n->time, "%s / %s", fmt_time(a, sizeof(a), e), t ? fmt_time(b, sizeof(b), t) : "--:--");
	}
}

static void update_time(struct np *n)
{
	unsigned e = mpd_elapsed_now(), t = total_ms();
	int val = t ? (int)((uint64_t)e * 1000 / t) : 0;

	if (n->scrub)
		return;
	if (app.mpd.state == PS_STOP || app.mpd.state == PS_UNKNOWN) {
		lv_label_set_text(n->time, "");
		lv_label_set_text(n->rem, "");
		lv_arc_set_value(n->ring, 0);
		if (!n->bar_drag)
			lv_slider_set_value(n->bar, 0, LV_ANIM_OFF);
		return;
	}
	if (n->cover_style && n->bar_drag)
		return;
	update_time_vals(n, e, t);
	if (n->cover_style)
		lv_slider_set_value(n->bar, val, LV_ANIM_OFF);
	else
		lv_arc_set_value(n->ring, val);
}

static const char *rate_bits(char *buf, size_t len)
{
	unsigned b = app.mpd.bits;
	int n = snprintf(buf, len, "%u.%u kHz", app.mpd.rate / 1000, app.mpd.rate % 1000 / 100);

	if (b == MPD_SAMPLE_FORMAT_FLOAT)
		snprintf(buf + n, len - n, " / float");
	else if (b && b <= 32)
		snprintf(buf + n, len - n, " / %u bit", b);
	return buf;
}

static void update_format(struct np *n)
{
	const char *uri = app.mpd.cur.uri, *dot = strrchr(uri, '.');
	char ext[8] = "", rb[48];

	if (dot && strlen(dot) < sizeof(ext))
		for (int i = 0; dot[i + 1]; i++)
			ext[i] = (char)(dot[i + 1] >= 'a' && dot[i + 1] <= 'z' ? dot[i + 1] - 32 : dot[i + 1]), ext[i + 1] = 0;
	if (!app.mpd.rate) {
		lv_label_set_text(n->fmt, ext);
		return;
	}
	lv_label_set_text_fmt(n->fmt, "%s  %s  %s", ext, rate_bits(rb, sizeof(rb)), ui_out_symbol());
}

static bool animate(struct np *n)
{
	char key[48];

	snprintf(key, sizeof(key), "power.%s.anim", app.sys.profile[0] ? app.sys.profile : "balanced");
	return !n->cover_style && !n->scrub && (n->mode == CM_ROTATING || n->mode == CM_VINYL) && app.mpd.state == PS_PLAY &&
	       app.sys.screen_on && lv_screen_active() == n->scr && !ui_modal_active() && set_get_bool(key);
}

static void anim_cb(lv_timer_t *t)
{
	struct np *n = lv_timer_get_user_data(t);
	int fps = set_get_int("ui.anim_fps");
	int per_s = n->mode == CM_VINYL ? 2000 : 300;

	if (!animate(n))
		return;
	n->angle = (n->angle + per_s / (fps > 0 ? fps : 10)) % 3600;
	lv_image_set_rotation(n->img, n->angle);
}

static void update_anim(struct np *n)
{
	int fps = set_get_int("ui.anim_fps");

	if (animate(n)) {
		if (!n->anim)
			n->anim = lv_timer_create(anim_cb, 1000 / (fps > 0 ? fps : 10), n);
	} else if (n->anim) {
		lv_timer_delete(n->anim);
		n->anim = NULL;
	}
}

static void update_cover(struct np *n)
{
	const lv_image_dsc_t *c = cover_current();

	if (n->cover_style) {
		const lv_image_dsc_t *bg = c ? c : cover_disc_bg();
		lv_image_set_src(n->bg_img, bg);
		lv_image_set_pivot(n->bg_img, bg->header.w / 2, bg->header.h / 2);
		lv_image_set_scale(n->bg_img, 256 * SCR_W / (bg->header.w ? bg->header.w : SRC));
		lv_obj_center(n->bg_img);
		lv_obj_set_style_bg_opa(n->bg_scrim, c ? LV_OPA_50 : LV_OPA_10, 0);
		return;
	}
	int size = n->mode == CM_VINYL ? LABEL : COVER;
	if (n->mode == CM_NONE)
		return;
	if (!c)
		c = n->mode == CM_VINYL ? vinyl_label() : cover_placeholder();
	lv_image_set_src(n->img, c);
	lv_image_set_pivot(n->img, c->header.w / 2, c->header.h / 2);
	lv_image_set_scale(n->img, 256 * size / (c->header.w ? c->header.w : SRC));
	lv_obj_center(n->img);
}

static void style_transport(lv_obj_t *b, int size, int dx, int dy, bool cover_style)
{
	lv_obj_t *lbl = lv_obj_get_child(b, 0);

	lv_obj_set_size(b, size, size);
	lv_obj_align(b, LV_ALIGN_CENTER, dx, dy);
	if (cover_style) {
		lv_obj_set_style_bg_color(b, lv_color_hex(0x141414), 0);
		lv_obj_set_style_bg_opa(b, LV_OPA_60, 0);
		lv_obj_set_style_border_width(b, 2, 0);
		lv_obj_set_style_border_color(b, app.accent, 0);
		lv_obj_set_style_border_opa(b, LV_OPA_COVER, 0);
		lv_obj_set_style_text_color(lbl, app.accent, 0);
	} else {
		lv_obj_set_style_bg_color(b, app.accent, 0);
		lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
		lv_obj_set_style_border_width(b, 0, 0);
		lv_obj_set_style_text_color(lbl, lv_color_white(), 0);
	}
}

static void layout_mode(struct np *n)
{
	int mode = set_get_enum("ui.cover_mode");
	bool cover_style = set_get_enum("ui.np_layout") == NP_COVER;

	if (n->laid_out && mode == n->mode && cover_style == n->cover_style)
		return;
	n->laid_out = true;
	n->mode = mode;
	n->cover_style = cover_style;
	n->bar_drag = false;
	if (n->scrub) {
		n->scrub = false;
		lv_obj_set_hidden(n->seek_lbl, true);
	}

	lv_obj_set_hidden(n->bg_img, !n->cover_style);
	lv_obj_set_hidden(n->bg_scrim, !n->cover_style);
	lv_obj_set_hidden(n->bar, !n->cover_style);
	lv_obj_set_hidden(n->rem, !n->cover_style);

	lv_obj_set_hidden(n->ring, n->cover_style);
	lv_obj_set_hidden(n->box, n->cover_style || n->mode == CM_NONE);
	lv_obj_set_hidden(n->disc, n->cover_style || n->mode != CM_VINYL);

	if (n->cover_style) {
		lv_obj_set_style_text_color(n->fmt, lv_color_hex(0xc8c8c8), 0);
		lv_obj_align(n->fmt, LV_ALIGN_TOP_MID, 0, 42);
		lv_obj_set_width(n->title, 290);
		lv_obj_set_width(n->artist, 270);
		lv_obj_align(n->title, LV_ALIGN_CENTER, 0, -40);
		lv_obj_align(n->artist, LV_ALIGN_CENTER, 0, -8);
		lv_obj_set_style_text_color(n->artist, lv_color_hex(0xd8d8d8), 0);
		lv_obj_align(n->time, LV_ALIGN_TOP_LEFT, 42, 214);
		lv_obj_set_style_text_color(n->time, lv_color_hex(0xd8d8d8), 0);
		lv_obj_align(n->rem, LV_ALIGN_TOP_RIGHT, -42, 214);
		lv_obj_set_style_text_color(n->rem, lv_color_hex(0xd8d8d8), 0);
		style_transport(n->prev_btn, 56, -96, 86, true);
		style_transport(n->play_btn, 64, 0, 124, true);
		style_transport(n->next_btn, 56, 96, 86, true);
		lv_obj_align(n->queue_btn, LV_ALIGN_CENTER, -118, -78);
		lv_obj_align(n->menu_btn, LV_ALIGN_CENTER, 118, -78);
		lv_obj_align(n->fav_btn, LV_ALIGN_CENTER, 0, 68);
	} else {
		if (n->mode == CM_VINYL) {
			lv_obj_set_size(n->box, LABEL, LABEL);
			lv_obj_set_style_radius(n->box, LV_RADIUS_CIRCLE, 0);
			lv_image_set_src(n->disc, vinyl_disc());
			lv_image_set_scale(n->disc, 256 * VINYL / vinyl_disc()->header.w);
		} else {
			lv_obj_set_size(n->box, COVER, COVER);
			lv_obj_set_style_radius(n->box, n->mode == CM_STATIC ? 14 : LV_RADIUS_CIRCLE, 0);
		}
		lv_obj_align(n->box, LV_ALIGN_CENTER, 0, -30);
		lv_obj_align(n->disc, LV_ALIGN_CENTER, 0, -30);
		lv_obj_set_style_text_color(n->fmt, lv_color_hex(0x8a8a8a), 0);
		lv_obj_align(n->fmt, LV_ALIGN_TOP_MID, 0, 46);
		lv_obj_align(n->time, LV_ALIGN_TOP_MID, 0, 26);
		lv_obj_set_style_text_color(n->time, lv_color_white(), 0);
		lv_obj_set_width(n->title, n->mode == CM_NONE ? 280 : 250);
		lv_obj_set_width(n->artist, n->mode == CM_NONE ? 220 : 240);
		lv_obj_align(n->title, LV_ALIGN_CENTER, 0, n->mode == CM_NONE ? -30 : 72);
		lv_obj_align(n->artist, LV_ALIGN_CENTER, 0, n->mode == CM_NONE ? 4 : 98);
		lv_obj_set_style_text_color(n->artist, lv_color_hex(0xb0b0b0), 0);
		style_transport(n->prev_btn, 48, -68, 134, false);
		style_transport(n->play_btn, 62, 0, 134, false);
		style_transport(n->next_btn, 48, 68, 134, false);
		lv_obj_align(n->queue_btn, LV_ALIGN_CENTER, -128, -30);
		lv_obj_align(n->menu_btn, LV_ALIGN_CENTER, 128, -30);
		lv_obj_align(n->fav_btn, LV_ALIGN_CENTER, 128, 26);
	}
	n->angle = 0;
	lv_image_set_rotation(n->img, 0);
	update_cover(n);
	update_time(n);
}

static void update_fav(struct np *n)
{
	bool has = app.mpd.cur.uri[0] != 0;
	bool fav = has && favs_has(app.mpd.cur.uri);

	lv_label_set_text(n->fav_lbl, fav ? "♥" : "♡");
	lv_image_set_src(n->fav_img, heart_icon(fav));
	lv_obj_set_style_image_recolor(n->fav_img, fav ? app.accent : has ? lv_color_white() : lv_color_hex(0x5a5a5a), 0);
}

static void update_song(struct np *n)
{
	char line[600];
	const struct song *s = &app.mpd.cur;

	update_fav(n);
	if (!s->uri[0]) {
		lv_label_set_text(n->title, app.mpd.connected ? "Nothing playing" : "Music service starting…");
		lv_label_set_text(n->artist, "");
		return;
	}
	if (strcmp(lv_label_get_text(n->title), s->title))
		lv_label_set_text(n->title, s->title);
	snprintf(line, sizeof(line), "%s%s%s", s->artist, s->artist[0] && s->album[0] ? " — " : "", s->album);
	lv_label_set_text(n->artist, line);
}

static void update_state(struct np *n)
{
	lv_label_set_text(n->play_lbl, app.mpd.state == PS_PLAY ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
	update_time(n);
	update_format(n);
	update_anim(n);
}

static void on_event(uint32_t evs, void *ctx)
{
	struct np *n = ctx;

	if (evs & EV_SETTINGS)
		layout_mode(n);
	if (evs & EV_SONG)
		update_song(n);
	if (evs & EV_PLAYLISTS)
		update_fav(n);
	if (evs & EV_COVER)
		update_cover(n);
	if (evs & (EV_STATUS | EV_SYS | EV_SETTINGS | EV_VOLUME))
		update_state(n);
	if (evs & EV_SECOND)
		update_time(n);
}

static void on_ctl(lv_event_t *e)
{
	switch ((int)(intptr_t)lv_event_get_user_data(e)) {
	case 0:
		mpdc_prev();
		break;
	case 1:
		mpdc_toggle();
		break;
	case 2:
		mpdc_next();
		break;
	}
}

static void bar_event(lv_event_t *e)
{
	struct np *n = lv_event_get_user_data(e);
	lv_event_code_t code = lv_event_get_code(e);
	unsigned t = total_ms(), target;

	if (!n->cover_style) {
		n->bar_drag = false;
		return;
	}
	if (code == LV_EVENT_PRESS_LOST) {
		n->bar_drag = false;
		update_time(n);
		return;
	}
	if (!t || app.mpd.state == PS_STOP || app.mpd.state == PS_UNKNOWN) {
		n->bar_drag = false;
		lv_slider_set_value(n->bar, 0, LV_ANIM_OFF);
		return;
	}
	if (code == LV_EVENT_PRESSED) {
		n->bar_drag = true;
		return;
	}
	target = (unsigned)((uint64_t)lv_slider_get_value(n->bar) * t / 1000);
	if (code == LV_EVENT_VALUE_CHANGED) {
		n->bar_drag = true;
		update_time_vals(n, target, t);
	} else if (code == LV_EVENT_RELEASED) {
		n->bar_drag = false;
		if (t > 1000 && target > t - 1000) {
			target = t - 1000;
			lv_slider_set_value(n->bar, (int)((uint64_t)target * 1000 / t), LV_ANIM_OFF);
		}
		update_time_vals(n, target, t);
		mpdc_seek_ms(target);
	}
}

static float touch_angle(struct np *n)
{
	lv_point_t p;
	lv_area_t a;

	lv_indev_get_point(lv_indev_active(), &p);
	lv_obj_get_coords(n->box, &a);
	return atan2f(p.y - (a.y1 + a.y2) / 2.0f, p.x - (a.x1 + a.x2) / 2.0f);
}

static void scrub_end(struct np *n, bool commit)
{
	if (!n->scrub)
		return;
	n->scrub = false;
	if (commit)
		mpdc_seek_ms(n->scrub_target);
	lv_image_set_rotation(n->img, n->angle);
	lv_obj_set_hidden(n->seek_lbl, true);
	update_state(n);
}

static void scrub(lv_event_t *e)
{
	struct np *n = lv_event_get_user_data(e);
	lv_event_code_t code = lv_event_get_code(e);
	char a[16], b[24];

	if (code == LV_EVENT_LONG_PRESSED) {
		if (n->cover_style || n->mode == CM_NONE || !total_ms() || app.mpd.state == PS_STOP || app.mpd.state == PS_UNKNOWN)
			return;
		n->scrub = true;
		n->swipe_armed = false;
		n->scrub_last = touch_angle(n);
		n->scrub_acc = 0;
		n->scrub_start = n->scrub_target = mpd_elapsed_now();
		lv_label_set_text(n->seek_lbl, fmt_time(a, sizeof(a), n->scrub_target));
		lv_obj_set_hidden(n->seek_lbl, false);
		update_anim(n);
		return;
	}
	if (!n->scrub)
		return;
	if (code == LV_EVENT_PRESSING) {
		float ang = touch_angle(n), d = ang - n->scrub_last;
		int64_t t;
		if (d > (float)M_PI)
			d -= 2 * (float)M_PI;
		else if (d < -(float)M_PI)
			d += 2 * (float)M_PI;
		n->scrub_last = ang;
		n->scrub_acc += d;
		t = (int64_t)n->scrub_start + (int64_t)(n->scrub_acc / (2 * (float)M_PI) * SCRUB_MS_PER_TURN);
		if (t < 0)
			t = 0;
		if (t > (int64_t)total_ms() - 1000)
			t = total_ms() > 1000 ? total_ms() - 1000 : 0;
		n->scrub_target = (unsigned)t;
		lv_image_set_rotation(n->img, n->angle + (int)(n->scrub_acc * 1800 / (float)M_PI));
		lv_label_set_text(n->seek_lbl, fmt_time(a, sizeof(a), n->scrub_target));
		unsigned delta = n->scrub_target > n->scrub_start ? n->scrub_target - n->scrub_start : n->scrub_start - n->scrub_target;
		snprintf(b, sizeof(b), "%s%s", n->scrub_target >= n->scrub_start ? ">> +" : "<< -", fmt_time(a, sizeof(a), delta));
		lv_label_set_text(n->time, b);
		lv_arc_set_value(n->ring, (int)((uint64_t)n->scrub_target * 1000 / total_ms()));
	} else if (code == LV_EVENT_RELEASED) {
		scrub_end(n, true);
	} else if (code == LV_EVENT_PRESS_LOST) {
		scrub_end(n, false);
	}
}

static void open_lyrics(void)
{
	if (!app.mpd.cur.uri[0])
		ui_toast("Nothing playing");
	else if (lyrics_current() || lyrics_pending())
		coverview_open(1);
	else
		ui_toast("No lyrics for this song");
}

static void np_swipe(lv_event_t *e)
{
	struct np *n = lv_event_get_user_data(e);
	lv_event_code_t code = lv_event_get_code(e);
	lv_indev_t *in = lv_indev_active();
	lv_point_t p;

	if (code == LV_EVENT_PRESS_LOST) {
		n->swipe_armed = false;
		return;
	}
	if (!in)
		return;
	lv_indev_get_point(in, &p);
	if (code == LV_EVENT_PRESSED) {
		n->swiped = false;
		if (!app.sys.locked && !ui_modal_active() && !shade_is_open()) {
			n->press_x = p.x;
			n->press_y = p.y;
			n->swipe_armed = true;
		} else {
			n->swipe_armed = false;
		}
	} else if (code == LV_EVENT_RELEASED) {
		bool armed = n->swipe_armed;
		n->swipe_armed = false;
		if (armed && !n->scrub && !app.sys.locked && !ui_modal_active() && !shade_is_open()) {
			int dy = n->press_y - p.y;
			int dx = abs(p.x - n->press_x);
			if (dy >= SWIPE_UP_PX && dy > dx) {
				n->swiped = true;
				open_lyrics();
			}
		}
	}
}

static void cover_click(lv_event_t *e)
{
	struct np *n = lv_event_get_user_data(e);

	if (n->swiped) {
		n->swiped = false;
		return;
	}
	if (cover_current() || lyrics_current() || lyrics_pending())
		coverview_open(-1);
}

static const char *const orders[] = { "seq", "random", "noloop", "single", "once" };
static const char *const order_labels[] = { "Sequential", "Shuffle", "Sequential, no loop", "Repeat one", "Single track" };

static void order_picked(int idx, void *ctx)
{
	(void)ctx;
	mpdc_set_order(orders[idx]);
}

static const char *const cover_modes[] = { "none", "static", "rotating", "vinyl" };
static const char *const cover_labels[] = { "None", "Static", "Rotating", "Vinyl" };

static void cover_picked(int idx, void *ctx)
{
	(void)ctx;
	sysc_set("ui.cover_mode", cover_modes[idx]);
}

static const int sleep_mins[] = { 0, 15, 30, 45, 60, 90, 120 };

static void sleep_picked(int idx, void *ctx)
{
	(void)ctx;
	sysc_send("sleep %d", sleep_mins[idx]);
}

static void info_line(char *buf, size_t len, const char *label, const char *val)
{
	size_t n = strlen(buf);

	if (val[0] && n < len)
		snprintf(buf + n, len - n, "%s: %s\n", label, val);
}

static void song_info(void)
{
	const struct song *s = &app.mpd.cur;
	const struct lyr_found *l = lyrics_current();
	char buf[3200] = "", d[16], lyr[400], out[96], fmt[96] = "", rb[48], ch[24], kbps[16] = "";

	if (app.sys.out == OUT_USB)
		snprintf(out, sizeof(out), "USB DAC (%s)", app.sys.usb_name);
	else
		snprintf(out, sizeof(out), "%s", app.sys.out == OUT_BT ? "Bluetooth" : "DAC");
	if (l)
		snprintf(lyr, sizeof(lyr), "%s, %s, %s, %d lines%s%s", l->l.synced ? "synced" : "plain", l->src, l->cs,
			 l->l.n, l->file[0] ? "\n" : "", l->file);
	else
		snprintf(lyr, sizeof(lyr), "%s", lyrics_pending() ? "looking…" : "none");
	if (app.mpd.channels > 2)
		snprintf(ch, sizeof(ch), ", %u channels", app.mpd.channels);
	else
		snprintf(ch, sizeof(ch), "%s", app.mpd.channels == 1 ? ", mono" : app.mpd.channels == 2 ? ", stereo" : "");
	if (app.mpd.rate)
		snprintf(fmt, sizeof(fmt), "%s%s", rate_bits(rb, sizeof(rb)), ch);
	if (app.mpd.kbps)
		snprintf(kbps, sizeof(kbps), "%u kbps", app.mpd.kbps);
	info_line(buf, sizeof(buf), "Title", s->title);
	info_line(buf, sizeof(buf), "Artist", s->artist);
	info_line(buf, sizeof(buf), "Album", s->album);
	info_line(buf, sizeof(buf), "Album artist", s->albumartist);
	info_line(buf, sizeof(buf), "Date", s->date);
	info_line(buf, sizeof(buf), "Genre", s->genre);
	info_line(buf, sizeof(buf), "Track", s->track);
	info_line(buf, sizeof(buf), "Disc", s->disc);
	info_line(buf, sizeof(buf), "Length", fmt_time(d, sizeof(d), total_ms()));
	info_line(buf, sizeof(buf), "Format", fmt);
	info_line(buf, sizeof(buf), "Bitrate", kbps);
	info_line(buf, sizeof(buf), "Output", out);
	info_line(buf, sizeof(buf), "Lyrics", lyr);
	snprintf(buf + strlen(buf), sizeof(buf) - strlen(buf), "\n%s", s->uri);
	ui_info("Song info", buf);
}

static void add_to_playlist(void)
{
	char *u = app.mpd.cur.uri;

	if (!u[0] || !strncmp(u, "file://", 7) || u[0] == '/') {
		ui_toast("Song not in library yet");
		return;
	}
	playlist_add_uris(&u, 1, "", NULL);
}

static void menu_picked(int idx, void *ctx)
{
	const char *const sleep_labels[] = { "Off", "15 min", "30 min", "45 min", "1 hour", "1.5 hours", "2 hours" };
	int cur = 0;

	(void)ctx;
	switch (idx) {
	case 0:
		for (int i = 0; i < 5; i++)
			if (!strcmp(orders[i], mpdc_order()))
				cur = i;
		ui_pick("Play order", order_labels, 5, cur, order_picked, NULL);
		break;
	case 1:
		nav_push(&scr_queue, NULL);
		break;
	case 2:
		add_to_playlist();
		break;
	case 3:
		folders_open_uri(app.mpd.cur.uri);
		break;
	case 4:
		open_lyrics();
		break;
	case 5:
		song_info();
		break;
	case 6:
		ui_pick("Cover", cover_labels, 4, set_get_enum("ui.cover_mode"), cover_picked, NULL);
		break;
	case 7:
		ui_pick("Sleep timer", sleep_labels, 7, -1, sleep_picked, NULL);
		break;
	}
}

static void open_menu(lv_event_t *e)
{
	static const char *const items[] = { "Play order", "Queue", "Add to playlist…", "Go to folder", "Lyrics", "Song info",
					     "Cover style", "Sleep timer" };
	(void)e;
	ui_menu("Now playing", items, 8, menu_picked, NULL);
}

static void open_queue(lv_event_t *e)
{
	(void)e;
	nav_push(&scr_queue, NULL);
}

static void toggle_fav(lv_event_t *e)
{
	(void)e;
	if (!app.mpd.cur.uri[0]) {
		ui_toast("Nothing playing");
		return;
	}
	favs_toggle(app.mpd.cur.uri);
}

static void on_delete(lv_event_t *e)
{
	struct np *n = lv_event_get_user_data(e);

	if (n->anim)
		lv_timer_delete(n->anim);
	free(n);
}

static lv_obj_t *create(void *arg)
{
	struct np *n = calloc(1, sizeof(*n));
	lv_color_t bar_hi = lv_color_mix(lv_color_white(), app.accent, 80);

	(void)arg;
	if (!n)
		return NULL;
	n->scr = ui_screen("", NULL);
	lv_obj_set_user_data(n->scr, n);
	lv_obj_set_press_lock(n->scr, true);
	lv_obj_add_event_cb(n->scr, np_swipe, LV_EVENT_PRESSED, n);
	lv_obj_add_event_cb(n->scr, np_swipe, LV_EVENT_RELEASED, n);
	lv_obj_add_event_cb(n->scr, np_swipe, LV_EVENT_PRESS_LOST, n);

	/* Full-bleed cover background + dark scrim for Cover layout. */
	n->bg_img = lv_image_create(n->scr);
	lv_obj_center(n->bg_img);
	lv_obj_set_clickable(n->bg_img, false);
	n->bg_scrim = lv_obj_create(n->scr);
	lv_obj_remove_style_all(n->bg_scrim);
	lv_obj_set_size(n->bg_scrim, SCR_W, SCR_H);
	lv_obj_center(n->bg_scrim);
	lv_obj_set_style_bg_color(n->bg_scrim, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(n->bg_scrim, LV_OPA_50, 0);
	lv_obj_set_clickable(n->bg_scrim, false);

	n->ring = lv_arc_create(n->scr);
	lv_obj_set_size(n->ring, RING, RING);
	lv_obj_center(n->ring);
	lv_arc_set_rotation(n->ring, 270);
	lv_arc_set_bg_angles(n->ring, 0, 360);
	lv_arc_set_range(n->ring, 0, 1000);
	lv_obj_set_style_arc_width(n->ring, 6, LV_PART_MAIN);
	lv_obj_set_style_arc_width(n->ring, 6, LV_PART_INDICATOR);
	lv_obj_set_style_arc_color(n->ring, lv_color_hex(0x2a2a2a), LV_PART_MAIN);
	lv_obj_set_style_pad_all(n->ring, 3, LV_PART_KNOB);
	lv_obj_set_clickable(n->ring, false);

	n->time = ui_label(n->scr, app.font.s, "");
	n->rem = ui_label(n->scr, app.font.s, "");
	n->fmt = ui_label(n->scr, &lv_font_montserrat_14, "");

	n->disc = lv_image_create(n->scr);
	lv_obj_set_clickable(n->disc, false);
	n->box = lv_obj_create(n->scr);
	lv_obj_remove_style_all(n->box);
	lv_obj_set_style_clip_corner(n->box, true, 0);
	lv_obj_set_style_bg_color(n->box, lv_color_hex(0x202020), 0);
	lv_obj_set_style_bg_opa(n->box, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(n->box, false);
	lv_obj_add_event_cb(n->box, np_swipe, LV_EVENT_PRESSED, n);
	lv_obj_add_event_cb(n->box, np_swipe, LV_EVENT_RELEASED, n);
	lv_obj_add_event_cb(n->box, np_swipe, LV_EVENT_PRESS_LOST, n);
	lv_obj_add_event_cb(n->box, cover_click, LV_EVENT_SHORT_CLICKED, n);
	lv_obj_set_press_lock(n->box, true);
	lv_obj_add_event_cb(n->box, scrub, LV_EVENT_LONG_PRESSED, n);
	lv_obj_add_event_cb(n->box, scrub, LV_EVENT_PRESSING, n);
	lv_obj_add_event_cb(n->box, scrub, LV_EVENT_RELEASED, n);
	lv_obj_add_event_cb(n->box, scrub, LV_EVENT_PRESS_LOST, n);
	n->img = lv_image_create(n->box);
	lv_obj_set_clickable(n->img, false);

	n->title = ui_label(n->scr, app.font.l, "");
	lv_obj_set_style_text_align(n->title, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_long_mode(n->title, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
	n->artist = ui_label(n->scr, app.font.s, "");
	lv_obj_set_size(n->artist, 240, lv_font_get_line_height(app.font.s));
	lv_obj_set_style_text_align(n->artist, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_long_mode(n->artist, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);

	/* Seekable horizontal accent progress bar for Cover layout. */
	n->bar = lv_slider_create(n->scr);
	lv_obj_set_size(n->bar, 276, 6);
	lv_obj_align(n->bar, LV_ALIGN_CENTER, 0, 22);
	lv_slider_set_range(n->bar, 0, 1000);
	lv_obj_set_ext_click_area(n->bar, 12);
	lv_obj_set_style_bg_color(n->bar, lv_color_white(), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(n->bar, LV_OPA_30, LV_PART_MAIN);
	lv_obj_set_style_radius(n->bar, LV_RADIUS_CIRCLE, LV_PART_MAIN);
	lv_obj_set_style_bg_color(n->bar, app.accent, LV_PART_INDICATOR);
	lv_obj_set_style_bg_grad_color(n->bar, bar_hi, LV_PART_INDICATOR);
	lv_obj_set_style_bg_grad_dir(n->bar, LV_GRAD_DIR_HOR, LV_PART_INDICATOR);
	lv_obj_set_style_bg_opa(n->bar, LV_OPA_COVER, LV_PART_INDICATOR);
	lv_obj_set_style_radius(n->bar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
	lv_obj_set_style_bg_color(n->bar, lv_color_white(), LV_PART_KNOB);
	lv_obj_set_style_bg_opa(n->bar, LV_OPA_COVER, LV_PART_KNOB);
	lv_obj_set_style_pad_all(n->bar, 4, LV_PART_KNOB);
	lv_obj_set_style_border_width(n->bar, 2, LV_PART_KNOB);
	lv_obj_set_style_border_color(n->bar, app.accent, LV_PART_KNOB);
	lv_obj_set_style_border_opa(n->bar, LV_OPA_COVER, LV_PART_KNOB);
	lv_obj_add_event_cb(n->bar, bar_event, LV_EVENT_PRESSED, n);
	lv_obj_add_event_cb(n->bar, bar_event, LV_EVENT_VALUE_CHANGED, n);
	lv_obj_add_event_cb(n->bar, bar_event, LV_EVENT_RELEASED, n);
	lv_obj_add_event_cb(n->bar, bar_event, LV_EVENT_PRESS_LOST, n);

	n->prev_btn = ui_round_button(n->scr, LV_SYMBOL_PREV, 48, on_ctl, (void *)0);
	n->play_btn = ui_round_button(n->scr, LV_SYMBOL_PLAY, 62, on_ctl, (void *)1);
	n->play_lbl = lv_obj_get_child(n->play_btn, 0);
	n->next_btn = ui_round_button(n->scr, LV_SYMBOL_NEXT, 48, on_ctl, (void *)2);

	n->queue_btn = ui_round_button(n->scr, LV_SYMBOL_LIST, 40, open_queue, n);
	lv_obj_set_style_bg_opa(n->queue_btn, LV_OPA_TRANSP, 0);
	n->menu_btn = ui_round_button(n->scr, LV_SYMBOL_BARS, 40, open_menu, n);
	lv_obj_set_style_bg_opa(n->menu_btn, LV_OPA_TRANSP, 0);
	n->fav_btn = ui_round_button(n->scr, "♡", 40, toggle_fav, n);
	lv_obj_set_style_bg_opa(n->fav_btn, LV_OPA_TRANSP, 0);
	n->fav_lbl = lv_obj_get_child(n->fav_btn, 0);
	lv_obj_set_style_text_opa(n->fav_lbl, LV_OPA_TRANSP, 0);
	n->fav_img = lv_image_create(n->fav_btn);
	lv_obj_center(n->fav_img);
	lv_obj_set_clickable(n->fav_img, false);
	lv_obj_set_style_image_recolor_opa(n->fav_img, LV_OPA_COVER, 0);

	n->seek_lbl = ui_label(n->scr, app.font.clock, "");
	lv_obj_set_style_bg_color(n->seek_lbl, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(n->seek_lbl, LV_OPA_80, 0);
	lv_obj_set_style_radius(n->seek_lbl, 16, 0);
	lv_obj_set_style_pad_hor(n->seek_lbl, 12, 0);
	lv_obj_center(n->seek_lbl);
	lv_obj_set_hidden(n->seek_lbl, true);

	layout_mode(n);
	update_song(n);
	update_state(n);
	app_listen(n->scr, EV_STATUS | EV_SONG | EV_COVER | EV_SECOND | EV_SETTINGS | EV_SYS | EV_VOLUME | EV_PLAYLISTS, on_event, n);
	lv_obj_add_event_cb(n->scr, on_delete, LV_EVENT_DELETE, n);
	return n->scr;
}

static void shown(lv_obj_t *scr)
{
	struct np *n = lv_obj_get_user_data(scr);
	update_fav(n);
	update_state(n);
}

const struct screen_ops scr_np = { .name = "nowplaying", .create = create, .shown = shown };

bool np_continue(bool current)
{
	if (!current || (app.mpd.state != PS_PLAY && app.mpd.state != PS_PAUSE))
		return false;
	if (app.mpd.state == PS_PAUSE)
		mpdc_toggle();
	nav_back_or_push(&scr_np);
	return true;
}
