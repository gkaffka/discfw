#include "usbhost.h"
#include "power.h"

#include <alsa/asoundlib.h>
#include <dirent.h>
#include <disc/kv.h>
#include <disc/paths.h>
#include <disc/settings.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>

#ifndef HW_ROOT
#define HW_ROOT ""
#endif

#define ROLE_STOCK HW_ROOT "/sys/class/usb_role/13500000.otg_new-role-switch/role"
#define ROLE_MAINLINE HW_ROOT "/sys/class/usb_role/13500000.otg-role-switch/role"
#define TYPEC HW_ROOT "/sys/bus/i2c/devices/2-0022/control/"
#define TCPM HW_ROOT "/sys/class/typec/port0"
#define USB_DEVICES HW_ROOT "/sys/bus/usb/devices"
#define CARD_ID "DiscUSB"
#define MAX_CARDS 8
#define ATTACH_TICKS 2
#define CARD_TICKS 1
#define REJOIN_TICKS 6
#define UNBOUND_TICKS 2
#define UNBOUND_MS 2000
#define NO_DEVICE_MS 10000
#define PARK_MS 30000
#define REATTACH_MS 3000
#define MIN_RANGE_CDB 3000
#define BAL_CDB 50

enum state { UH_OFF, UH_HOST, UH_READY, UH_REJECT };
enum port { PORT_NONE, PORT_SOURCE, PORT_SINK };

static const char *const state_names[] = { "off", "host", "ready", "unsupported" };
static const char *const port_names[] = { "none", "source", "sink" };

static struct {
	enum state state;
	enum port port, seen_port;
	bool tcpm, player, changed, hw, rejoin, parked, retry;
	int attach_ticks, unbound_ticks, card, seen_card, stable, ctl_index, volpct;
	long long since, device_at, retry_at;
	char id[16], name[64], ctl[32];
} uh = { .card = -1, .seen_card = -1, .volpct = -1 };

static bool read_line(const char *path, char *out, size_t len)
{
	FILE *f = fopen(path, "r");
	bool ok;

	out[0] = 0;
	if (!f)
		return false;
	ok = fgets(out, len, f) != NULL;
	fclose(f);
	out[strcspn(out, "\n")] = 0;
	return ok;
}

static int write_str(const char *path, const char *s)
{
	int fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC), r;

	if (fd < 0)
		return -1;
	r = write(fd, s, strlen(s)) == (ssize_t)strlen(s) ? 0 : -1;
	close(fd);
	return r;
}

static const char *role_path(void)
{
	return uh.tcpm ? ROLE_MAINLINE : ROLE_STOCK;
}

/* After an unplug, only the role of the controller goes back; the partner of a source without USB PD appears after 6 s */
static enum port tcpm_port(void)
{
	char role[16], power[32];

	if (!read_line(ROLE_MAINLINE, role, sizeof(role)) || strcmp(role, "host"))
		return PORT_NONE;
	return read_line(TCPM "/power_role", power, sizeof(power)) && strstr(power, "[source]") ? PORT_SOURCE : PORT_SINK;
}

static enum port port_kind(void)
{
	char s[48], name[32];

	if (uh.tcpm)
		return tcpm_port();
	if (!read_line(TYPEC "typec_state", s, sizeof(s)) || sscanf(s, "%*d %31s", name) != 1)
		return PORT_NONE;
	if (!strcmp(name, "AttachedSource"))
		return PORT_SOURCE;
	if (!strcmp(name, "AttachedSink") && read_line(TYPEC "data_role", s, sizeof(s)) && !strncmp(s, "DFP", 3))
		return PORT_SINK;
	return PORT_NONE;
}

static void set_role(const char *role)
{
	char cur[16];

	if (uh.tcpm || !read_line(ROLE_STOCK, cur, sizeof(cur)) || !strcmp(cur, role))
		return;
	if (write_str(ROLE_STOCK, role))
		syslog(LOG_ERR, "usb role %s: %m", role);
	else
		syslog(LOG_INFO, "usb role %s", role);
}

static void set_port_type(const char *type)
{
	if (write_str(TCPM "/port_type", type))
		syslog(LOG_ERR, "USB-C port type %s: %m", type);
}

static void set_state(enum state s, long long now)
{
	uh.state = s;
	uh.since = now;
	uh.changed = true;
}

static void forget_card(void)
{
	uh.card = uh.seen_card = -1;
	uh.stable = 0;
	uh.id[0] = uh.name[0] = uh.ctl[0] = 0;
	uh.hw = false;
}

static void teardown(const char *why, long long now)
{
	if (why)
		syslog(LOG_INFO, "USB host off: %s", why);
	if (!uh.tcpm) {
		set_role("device");
		if (power_vbus(true) == VBUS_OTG)
			power_boost_off();
	}
	forget_card();
	uh.rejoin = uh.parked = uh.retry = false;
	uh.port = PORT_NONE;
	set_state(UH_OFF, now);
}

static void reject(const char *why, long long now)
{
	if (!uh.retry)
		syslog(LOG_WARNING, "USB device not used: %s", why);
	if (uh.tcpm && uh.port == PORT_SOURCE) {
		/* tcpm attaches again when only the 5 V goes off, and as a sink it can't see an unplug */
		set_port_type("sink");
		uh.parked = true;
		uh.retry_at = now + PARK_MS;
	} else {
		set_role("device");
		if (uh.port == PORT_SOURCE)
			power_boost_off();
	}
	forget_card();
	set_state(UH_REJECT, now);
}

static bool card_file(int card, const char *file, char *out, size_t len)
{
	char path[128];

	snprintf(path, sizeof(path), HW_ROOT "/proc/asound/card%d/%s", card, file);
	return out ? read_line(path, out, len) : access(path, F_OK) == 0;
}

static int find_card(void)
{
	for (int i = 1; i < MAX_CARDS; i++)
		if (card_file(i, "usbid", NULL, 0) && card_file(i, "pcm0p", NULL, 0))
			return i;
	return -1;
}

static bool usb_scan(bool *bound)
{
	DIR *d = opendir(USB_DEVICES);
	struct dirent *e;
	bool any = false;
	char path[384];

	*bound = false;
	while (d && (e = readdir(d))) {
		if (strncmp(e->d_name, "1-", 2) || !strncmp(e->d_name, "1-0:", 4))
			continue;
		if (!strchr(e->d_name, ':')) {
			any = true;
			continue;
		}
		snprintf(path, sizeof(path), USB_DEVICES "/%s/driver", e->d_name);
		if (access(path, F_OK) == 0)
			*bound = true;
	}
	if (d)
		closedir(d);
	return any;
}

static snd_mixer_t *mixer_open(void)
{
	snd_mixer_t *m;
	char dev[16];

	snprintf(dev, sizeof(dev), "hw:%d", uh.card);
	if (snd_mixer_open(&m, 0) < 0)
		return NULL;
	if (snd_mixer_attach(m, dev) < 0 || snd_mixer_selem_register(m, NULL, NULL) < 0 || snd_mixer_load(m) < 0) {
		snd_mixer_close(m);
		return NULL;
	}
	return m;
}

static void probe_mixer(void)
{
	static const char *const prefer[] = { "PCM", "Master", "Headphone", "Speaker" };
	int best = sizeof(prefer) / sizeof(prefer[0]) + 1;
	snd_mixer_t *m = mixer_open();

	uh.hw = false;
	for (snd_mixer_elem_t *e = m ? snd_mixer_first_elem(m) : NULL; e; e = snd_mixer_elem_next(e)) {
		const char *name = snd_mixer_selem_get_name(e);
		int rank = best - 1;
		long lo, hi;

		if (!snd_mixer_selem_is_active(e) || !snd_mixer_selem_has_playback_volume(e) ||
		    snd_mixer_selem_get_playback_dB_range(e, &lo, &hi) < 0 || hi - lo < MIN_RANGE_CDB)
			continue;
		for (int i = 0; i < (int)(sizeof(prefer) / sizeof(prefer[0])); i++)
			if (!strcmp(name, prefer[i]))
				rank = i;
		if (rank >= best)
			continue;
		best = rank;
		uh.hw = true;
		snprintf(uh.ctl, sizeof(uh.ctl), "%s", name);
		uh.ctl_index = snd_mixer_selem_get_index(e);
	}
	if (m)
		snd_mixer_close(m);
}

static int set_db(snd_mixer_elem_t *e, snd_mixer_selem_channel_id_t ch, long db, long lo)
{
	return snd_mixer_selem_set_playback_dB(e, ch, db < lo ? lo : db, -1) < 0 ? -1 : 0;
}

static int apply_vol(void)
{
	snd_mixer_t *m;
	snd_mixer_elem_t *e;
	snd_mixer_selem_id_t *sid;
	int pct = uh.volpct < 0 ? 0 : uh.volpct, bal = set_get_int("audio.balance") * BAL_CDB, r = -1;
	long lo, hi, level;

	if (uh.state != UH_READY || !uh.hw || !(m = mixer_open()))
		return -1;
	snd_mixer_selem_id_alloca(&sid);
	snd_mixer_selem_id_set_name(sid, uh.ctl);
	snd_mixer_selem_id_set_index(sid, uh.ctl_index);
	if ((e = snd_mixer_find_selem(m, sid)) && snd_mixer_selem_get_playback_dB_range(e, &lo, &hi) == 0) {
		bool sw = snd_mixer_selem_has_playback_switch(e);

		level = pct > 0 || sw ? (hi < 0 ? hi : 0) - vol_att_cdb(pct) : lo;
		if (snd_mixer_selem_is_playback_mono(e))
			r = set_db(e, SND_MIXER_SCHN_MONO, level, lo);
		else
			r = set_db(e, SND_MIXER_SCHN_FRONT_LEFT, level - (bal > 0 ? bal : 0), lo) |
			    set_db(e, SND_MIXER_SCHN_FRONT_RIGHT, level - (bal < 0 ? -bal : 0), lo);
		if (sw && snd_mixer_selem_set_playback_switch_all(e, pct > 0) < 0)
			r = -1;
	}
	snd_mixer_close(m);
	return r;
}

static void card_ready(int card, long long now, bool set_vol)
{
	char id[16], path[128];

	if (card_file(card, "id", id, sizeof(id)) && strcmp(id, CARD_ID)) {
		snprintf(path, sizeof(path), HW_ROOT "/sys/class/sound/card%d/id", card);
		if (write_str(path, CARD_ID)) {
			syslog(LOG_WARNING, "USB audio card %d: rename: %m", card);
			return;
		}
	}
	uh.card = card;
	card_file(card, "usbid", uh.id, sizeof(uh.id));
	snprintf(path, sizeof(path), HW_ROOT "/sys/class/sound/card%d/device/../product", card);
	if (!read_line(path, uh.name, sizeof(uh.name)) || !uh.name[0])
		snprintf(uh.name, sizeof(uh.name), "USB DAC");
	probe_mixer();
	uh.retry = false;
	set_state(UH_READY, now);
	if (set_vol)
		apply_vol();
	syslog(LOG_INFO, "USB DAC %s (%s) on card %d, %s%s", uh.name, uh.id, card, uh.hw ? "hardware volume " : "software volume",
	       uh.hw ? uh.ctl : "");
}

static void host_tick(long long now)
{
	int card = find_card();
	bool any, bound;
	char role[16];

	if (read_line(role_path(), role, sizeof(role)) && strcmp(role, "host"))
		set_role("host");
	uh.stable = card >= 0 && card == uh.seen_card ? uh.stable + 1 : 0;
	uh.seen_card = card;
	if (uh.stable >= (uh.rejoin ? REJOIN_TICKS : CARD_TICKS)) {
		card_ready(card, now, true);
		if (uh.state == UH_READY)
			return;
	}
	any = usb_scan(&bound);
	if (any)
		uh.device_at = now;
	uh.unbound_ticks = any && !bound ? uh.unbound_ticks + 1 : 0;
	if (now - uh.device_at > NO_DEVICE_MS)
		reject("no USB device appeared", now);
	else if (uh.unbound_ticks >= UNBOUND_TICKS && now - uh.since > UNBOUND_MS)
		reject("no driver for it", now);
}

static bool card_alive(void)
{
	char id[16];

	return card_file(uh.card, "usbid", id, sizeof(id)) && !strcmp(id, uh.id);
}

static void start(enum port port, long long now)
{
	uh.port = port;
	if (!uh.player) {
		reject("not in player mode", now);
		return;
	}
	if (!uh.retry)
		syslog(LOG_INFO, "USB host: %s", port == PORT_SINK ? "the port powers the player" : "the player powers the port");
	set_role("host");
	forget_card();
	uh.rejoin = false;
	uh.unbound_ticks = 0;
	uh.device_at = now;
	set_state(UH_HOST, now);
}

static void reject_tick(enum port port, long long now)
{
	if (uh.tcpm && uh.port == PORT_SOURCE) {
		if (now < uh.retry_at)
			return;
		if (uh.parked) {
			set_port_type("dual");
			uh.parked = false;
			uh.retry_at = now + REATTACH_MS;
			return;
		}
		if (port == PORT_NONE) {
			teardown(NULL, now);
		} else {
			uh.retry = true;
			start(port, now);
		}
		return;
	}
	if (port != uh.port)
		teardown(NULL, now);
}

void usbhost_init(long long now)
{
	enum port port;
	char role[16];
	int card;

	uh.tcpm = access(TCPM "/port_type", F_OK) == 0;
	uh.parked = uh.retry = false;
	uh.player = !strcmp(disc_boot_mode(), "player");
	if (uh.tcpm)
		set_port_type(uh.player ? "dual" : "sink");
	port = port_kind();
	uh.since = uh.device_at = now;
	if (port != PORT_NONE && uh.player) {
		if (!read_line(role_path(), role, sizeof(role)) || strcmp(role, "host"))
			return;
		uh.port = uh.seen_port = port;
		set_state(UH_HOST, now);
		uh.attach_ticks = ATTACH_TICKS;
		if ((card = find_card()) >= 0)
			card_ready(card, now, false);
		return;
	}
	if (port == PORT_NONE)
		teardown(NULL, now);
}

bool usbhost_tick(long long now)
{
	enum port port = port_kind();

	uh.changed = false;
	uh.attach_ticks = port == PORT_NONE ? 0 : port == uh.seen_port ? uh.attach_ticks + 1 : 1;
	uh.seen_port = port;
	switch (uh.state) {
	case UH_OFF:
		if (uh.attach_ticks >= ATTACH_TICKS)
			start(port, now);
		else if (!uh.tcpm && port == PORT_NONE && power_vbus(false) == VBUS_OTG)
			teardown("5 V left on", now);
		break;
	case UH_HOST:
	case UH_READY:
		if (port != uh.port) {
			teardown(port == PORT_NONE ? "unplugged" : "port role changed", now);
		} else if (uh.state == UH_HOST) {
			host_tick(now);
		} else if (!card_alive()) {
			syslog(LOG_INFO, "USB DAC %s gone, waiting for it", uh.name);
			forget_card();
			uh.rejoin = true;
			uh.device_at = now;
			set_state(UH_HOST, now);
		}
		break;
	case UH_REJECT:
		reject_tick(port, now);
		break;
	}
	return uh.changed;
}

void usbhost_typec(char *out, size_t len)
{
	enum port port;

	if (!uh.tcpm) {
		read_line(TYPEC "typec_state", out, len);
		return;
	}
	port = tcpm_port();
	snprintf(out, len, "%s", port == PORT_SOURCE ? "source, host" : port == PORT_SINK ? "sink, host" :
		 access(TCPM "-partner", F_OK) ? "Unattached" : "sink, device");
}

void usbhost_status(struct kvbuf *b)
{
	kv_str(b, "state", state_names[uh.retry ? UH_REJECT : uh.state]);
	kv_str(b, "port", port_names[uh.port]);
	kv_int(b, "card", uh.card);
	kv_str(b, "id", uh.id);
	kv_str(b, "name", uh.name);
	kv_int(b, "hw", uh.hw);
	kv_str(b, "ctl", uh.ctl);
	kv_int(b, "volpct", uh.volpct);
}

int usbhost_vol(int pct)
{
	uh.volpct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
	return apply_vol();
}

void usbhost_reload(void)
{
	if (uh.volpct >= 0)
		apply_vol();
}
