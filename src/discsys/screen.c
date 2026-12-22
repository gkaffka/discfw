#include "discsys.h"

#include <disc/evdev.h>
#include <disc/paths.h>
#include <disc/settings.h>
#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <syslog.h>
#include <unistd.h>

#define BACKLIGHT "/sys/class/backlight/backlight/brightness"
#define BL_POWER "/sys/class/backlight/backlight/bl_power"
#define LCD_DEV "/dev/lcd_st77916"
#define LCD_SLEEP_IN _IO(0xef, 0x01)
#define LCD_SLEEP_OUT _IO(0xef, 0x02)
#define TOUCH_DEV "/dev/cst816t"
#define TOUCH_SLEEP _IO(0xef, 0x03)
#define TOUCH_WAKE _IO(0xef, 0x04)
#define DPU_DEBUG "/sys/class/graphics/fb0/device/debug/"
#define FB_BLANK_FILE "/sys/class/graphics/fb0/blank"
#define CUT_MODULE "/usr/lib/discfw/panelcut.ko"
#define CUT_SETTLE_MS 100
#define PANEL_WAKE_MS 120
#define DRAWN_TIMEOUT_MS 400
#define SCANOUT_MS 40 /* two refreshes: the panel then has the whole new frame */
#define FIRST_DRAWN_TIMEOUT_MS 20000

static guint dim_src, off_src, cut_src, wake_src, drawn_src;
static bool waiting_drawn, fb_panel, cut, cut_failed;
static int cut_fd = -1;
static gint64 off_since;
static char touch_inhibit[96];

static void write_int(const char *path, int v)
{
	FILE *f;

	if (sys.fake_hw)
		return;
	f = fopen(path, "w");
	if (f) {
		fprintf(f, "%d\n", v);
		fclose(f);
	}
}

static void dev_ioctl(const char *dev, unsigned long req)
{
	int fd;

	if (sys.fake_hw)
		return;
	fd = open(dev, O_RDWR | O_CLOEXEC);
	if (fd >= 0) {
		ioctl(fd, req);
		close(fd);
	}
}

/* Reading these files is what starts or stops the display engine's scan-out. */
static void scanout(bool on)
{
	const char *mark = disc_run_path("dpu.stopped");
	char buf[64];
	int fd;

	if (sys.fake_hw || (on && access(mark, F_OK)))
		return;
	if ((fd = open(on ? DPU_DEBUG "test_fb_enable" : DPU_DEBUG "test_fb_disable", O_RDONLY | O_CLOEXEC)) < 0)
		return;
	if (read(fd, buf, sizeof(buf)) < 0)
		logmsg(LOG_WARNING, "display engine %s failed", on ? "start" : "stop");
	close(fd);
	if (on)
		unlink(mark);
	else if ((fd = open(mark, O_WRONLY | O_CREAT | O_CLOEXEC, 0644)) >= 0)
		close(fd);
}

/* Linux 7.4: an FB blank powers the panel and the display engine down; the touch controller sleeps while inhibited. */
static void fb_blank(bool off)
{
	int fd;

	if ((fd = open("/dev/fb0", O_RDWR | O_CLOEXEC)) >= 0) {
		ioctl(fd, FBIOBLANK, off ? FB_BLANK_POWERDOWN : FB_BLANK_UNBLANK);
		close(fd);
	}
	if (touch_inhibit[0])
		write_int(touch_inhibit, off);
}

/* The module refuses to stay loaded: ECANCELED is its success. */
static bool allow_panel_setup(void)
{
	int fd = open(CUT_MODULE, O_RDONLY | O_CLOEXEC);
	bool ok;

	if (fd < 0)
		return false;
	ok = syscall(SYS_finit_module, fd, "", 0) && errno == ECANCELED;
	close(fd);
	return ok;
}

/* FiiO's kernel: panel power, DSI link and display engine clocks off. Nothing may open the framebuffer or start the
 * scan-out until panel_restore(). The held descriptor takes the framebuffer lock without an open. */
static bool panel_cut(void)
{
	const char *mark = disc_run_path("panel.cut");
	int fd;

	if (sys.fake_hw)
		return true;
	if (!allow_panel_setup())
		return false;
	scanout(true);
	g_usleep(CUT_SETTLE_MS * 1000);
	if ((fd = open(mark, O_WRONLY | O_CREAT | O_CLOEXEC, 0644)) < 0)
		return false;
	close(fd);
	cut_fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
	if (cut_fd >= 0 && !ioctl(cut_fd, FBIOBLANK, FB_BLANK_POWERDOWN))
		return true;
	if (cut_fd >= 0)
		close(cut_fd);
	cut_fd = -1;
	unlink(mark);
	return false;
}

static void panel_restore(void)
{
	if (!cut)
		return;
	cut = false;
	if (sys.fake_hw)
		return;
	if (cut_fd >= 0) {
		ioctl(cut_fd, FBIOBLANK, FB_BLANK_UNBLANK);
		close(cut_fd);
		cut_fd = -1;
	} else {
		write_int(FB_BLANK_FILE, FB_BLANK_UNBLANK);
	}
	unlink(disc_run_path("panel.cut"));
	g_usleep(CUT_SETTLE_MS * 1000);
}

static void panel(bool on)
{
	panel_restore();
	if (fb_panel) {
		fb_blank(!on);
	} else if (on) {
		scanout(true);
		dev_ioctl(LCD_DEV, LCD_SLEEP_OUT);
		dev_ioctl(TOUCH_DEV, TOUCH_WAKE);
	} else {
		dev_ioctl(TOUCH_DEV, TOUCH_SLEEP);
		dev_ioctl(LCD_DEV, LCD_SLEEP_IN);
		scanout(false);
	}
}

static void stop(guint *src)
{
	if (*src)
		g_source_remove(*src);
	*src = 0;
}

static void announce(void)
{
	struct kvbuf b;

	kv_init(&b);
	kv_raw(&b, "!screen");
	kv_str(&b, "state", sys.screen == SCR_ON ? "on" : sys.screen == SCR_DIM ? "dim" : "off");
	kv_int(&b, "locked", sys.locked);
	ev_kv(&b);
}

static void backlight(int level)
{
	if (level > 0) {
		write_int(BL_POWER, 0);
		write_int(BACKLIGHT, level);
	} else {
		write_int(BACKLIGHT, 0);
		write_int(BL_POWER, 4);
	}
}

static int dim_level(void)
{
	int b = set_get_int("ui.brightness") / 6;
	return b < 1 ? 1 : b;
}

static gboolean on_dim(gpointer data)
{
	(void)data;
	dim_src = 0;
	if (sys.screen != SCR_ON)
		return G_SOURCE_REMOVE;
	sys.screen = SCR_DIM;
	backlight(dim_level());
	announce();
	return G_SOURCE_REMOVE;
}

static gboolean on_off(gpointer data)
{
	(void)data;
	off_src = 0;
	screen_set(SCR_OFF, false);
	return G_SOURCE_REMOVE;
}

static gboolean on_cut(gpointer data)
{
	(void)data;
	cut_src = 0;
	if ((cut = panel_cut()))
		return G_SOURCE_REMOVE;
	cut_failed = true;
	scanout(false);
	logmsg(LOG_WARNING, "cannot cut the panel power, the screen stays in normal sleep");
	return G_SOURCE_REMOVE;
}

static void schedule_cut(void)
{
	int mins = power_profile_int("panel_off_min");
	gint64 left = off_since + mins * (gint64)power_minute_ms() - now_ms();

	stop(&cut_src);
	if (mins > 0 && !cut && !cut_failed && !fb_panel && !sys.shutting_down)
		cut_src = g_timeout_add(left > 0 ? (guint)left : 0, on_cut, NULL);
}

bool screen_panel_cut(void)
{
	return cut;
}

void screen_reschedule(void)
{
	int dim = power_profile_int("dim_s"), off = power_profile_int("off_s");

	stop(&dim_src);
	stop(&off_src);
	if (sys.screen == SCR_OFF)
		schedule_cut();
	if (sys.screen == SCR_OFF || sys.shutting_down || ota_installing())
		return;
	if (dim > 0 && (off <= 0 || dim < off))
		dim_src = g_timeout_add_seconds(dim, on_dim, NULL);
	if (off > 0)
		off_src = g_timeout_add_seconds(off, on_off, NULL);
}

static void lights_on(void)
{
	stop(&drawn_src);
	waiting_drawn = false;
	if (sys.screen == SCR_ON)
		backlight(set_get_int("ui.brightness"));
}

static gboolean on_drawn_timeout(gpointer data)
{
	(void)data;
	drawn_src = 0;
	lights_on();
	return G_SOURCE_REMOVE;
}

void screen_ui_drawn(void)
{
	if (!waiting_drawn)
		return;
	stop(&drawn_src);
	drawn_src = g_timeout_add(SCANOUT_MS, on_drawn_timeout, NULL);
}

static gboolean on_panel_awake(gpointer data)
{
	(void)data;
	wake_src = 0;
	if (sys.screen != SCR_ON)
		return G_SOURCE_REMOVE;
	waiting_drawn = true;
	announce();
	drawn_src = g_timeout_add(server_ui_connected() ? DRAWN_TIMEOUT_MS : 1, on_drawn_timeout, NULL);
	return G_SOURCE_REMOVE;
}

void screen_set(enum screen_state s, bool lock)
{
	enum screen_state prev = sys.screen;

	if (s == SCR_OFF) {
		sys.locked = lock || set_get_bool("lock.enabled") || sys.locked;
		stop(&wake_src);
		stop(&drawn_src);
		waiting_drawn = false;
		if (prev != SCR_OFF) {
			sys.screen = SCR_OFF;
			off_since = now_ms();
			backlight(0);
			panel(false);
		}
		screen_reschedule();
		announce();
		return;
	}
	sys.screen = SCR_ON;
	sys.last_activity = now_ms();
	screen_reschedule();
	if (prev == SCR_OFF) {
		stop(&cut_src);
		panel(true);
		wake_src = g_timeout_add(PANEL_WAKE_MS, on_panel_awake, NULL);
		return;
	}
	if (!waiting_drawn)
		backlight(set_get_int("ui.brightness"));
	announce();
}

void screen_ui_started(void)
{
	if (sys.screen != SCR_OFF)
		return;
	if (fb_panel)
		fb_blank(true);
	else
		scanout(false);
}

/* A restarted UI opens the framebuffer, so the panel gets its power back first and sleeps again. */
void screen_ui_gone(void)
{
	if (!cut || sys.shutting_down)
		return;
	panel(true);
	g_usleep(PANEL_WAKE_MS * 1000);
	panel(false);
	off_since = now_ms();
	schedule_cut();
}

void screen_unlock(void)
{
	sys.locked = false;
	if (sys.screen == SCR_OFF)
		screen_set(SCR_ON, false);
	else
		announce();
}

void screen_toggle(void)
{
	screen_set(sys.screen == SCR_OFF ? SCR_ON : SCR_OFF, false);
}

void screen_activity(void)
{
	sys.last_activity = now_ms();
	if (sys.screen == SCR_OFF)
		return;
	if (sys.screen == SCR_DIM)
		screen_set(SCR_ON, false);
	else
		screen_reschedule();
}

void screen_brightness_changed(void)
{
	if (sys.screen == SCR_ON && !waiting_drawn)
		backlight(set_get_int("ui.brightness"));
}

static gboolean on_touch(gint fd, GIOCondition cond, gpointer data)
{
	struct input_event ev;
	bool any = false;

	(void)cond;
	(void)data;
	while (read(fd, &ev, sizeof(ev)) == sizeof(ev))
		any = true;
	if (any)
		screen_activity();
	return G_SOURCE_CONTINUE;
}

void screen_init(void)
{
	char path[64];
	int fd;

	sys.screen = SCR_ON;
	sys.last_activity = now_ms();
	fb_panel = !sys.fake_hw && access(LCD_DEV, F_OK);
	if (!sys.fake_hw && evdev_find(EVDEV_TOUCH, path, sizeof(path)) >= 0) {
		snprintf(touch_inhibit, sizeof(touch_inhibit), "/sys/class/input/%s/device/inhibited", strrchr(path, '/') + 1);
		if ((fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC)) >= 0)
			g_unix_fd_add(fd, G_IO_IN, on_touch, NULL);
	}
	cut = !sys.fake_hw && !access(disc_run_path("panel.cut"), F_OK);
	panel(true);
	waiting_drawn = true;
	drawn_src = g_timeout_add(FIRST_DRAWN_TIMEOUT_MS, on_drawn_timeout, NULL);
	screen_reschedule();
}
