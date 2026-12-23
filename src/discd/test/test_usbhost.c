#include "../../common/test/check.h"
#include "../power.h"
#include "../usbhost.h"

#include <alsa/asoundlib.h>
#include <disc/kv.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ROOT "test/usbhost-root"
#define CONTROL "/sys/bus/i2c/devices/2-0022/control/"
#define ROLE "/sys/class/usb_role/13500000.otg_new-role-switch/role"
#define PORT "/sys/class/typec/port0"
#define TCPM_ROLE "/sys/class/usb_role/13500000.otg-role-switch/role"
#define DEVICES "/sys/bus/usb/devices/"
#define TICK_MS 250

static int vbus, boost_offs;
static long long now = 1000;

int power_vbus(bool fresh)
{
	(void)fresh;
	return vbus;
}

void power_boost_off(void)
{
	boost_offs++;
	vbus = 0;
}

int vol_att_cdb(int pct)
{
	return (100 - pct) * 100;
}

static void mkdirs(const char *path)
{
	char p[256];

	snprintf(p, sizeof(p), "%s", path);
	for (char *s = p + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(p, 0755);
			*s = '/';
		}
	mkdir(p, 0755);
}

static void put(const char *rel, const char *text)
{
	char path[256], dir[256];
	FILE *f;

	snprintf(path, sizeof(path), ROOT "%s", rel);
	snprintf(dir, sizeof(dir), "%s", path);
	*strrchr(dir, '/') = 0;
	mkdirs(dir);
	f = fopen(path, "w");
	fputs(text, f);
	fclose(f);
}

static void del(const char *rel)
{
	char cmd[300];

	snprintf(cmd, sizeof(cmd), "rm -rf " ROOT "%s", rel);
	CHECK(system(cmd) == 0);
}

static void get(const char *rel, char *out, size_t len)
{
	char path[256];
	FILE *f;

	snprintf(path, sizeof(path), ROOT "%s", rel);
	out[0] = 0;
	if ((f = fopen(path, "r"))) {
		if (!fgets(out, len, f))
			out[0] = 0;
		fclose(f);
	}
	out[strcspn(out, "\n")] = 0;
}

static void typec(const char *state, const char *data_role)
{
	put(CONTROL "typec_state", state);
	put(CONTROL "data_role", data_role);
}

static void device(const char *name, bool bound)
{
	char rel[128];

	snprintf(rel, sizeof(rel), DEVICES "%s/idVendor", name);
	put(rel, "05e3\n");
	snprintf(rel, sizeof(rel), DEVICES "%s:1.0/bInterfaceClass", name);
	put(rel, "09\n");
	if (bound) {
		snprintf(rel, sizeof(rel), DEVICES "%s:1.0/driver/bind", name);
		put(rel, "");
	}
}

static void unplug_devices(void)
{
	del(DEVICES "1-1*");
	del("/proc/asound/card7");
}

static enum { NOTHING, NEEDS_5V, GIVES_5V, GIVES_5V_AS_DEVICE } plugged;
static int attaches;
static long long source_since;

static void tcpm(void)
{
	char type[16], role[16];
	bool source;

	get(PORT "/port_type", type, sizeof(type));
	get(TCPM_ROLE, role, sizeof(role));
	source = plugged == NEEDS_5V && !strcmp(type, "dual");
	if (source || plugged >= GIVES_5V) {
		if (source && strcmp(role, "host")) {
			attaches++;
			source_since = now;
		}
		put(PORT "/power_role", source ? "[source] sink\n" : "source [sink]\n");
		put(PORT "/data_role", plugged == GIVES_5V ? "host [device]\n" : "[host] device\n");
		put(TCPM_ROLE, plugged == GIVES_5V ? "device" : "host");
		if (!source || now - source_since >= 6000)
			put(PORT "-partner/type", "");
		vbus = source ? VBUS_OTG : 1;
	} else {
		put(TCPM_ROLE, "none");
		del(PORT "-partner");
		vbus = 0;
	}
}

static void run_tcpm(int ms)
{
	for (int t = 0; t < ms; t += TICK_MS) {
		tcpm();
		now += TICK_MS;
		usbhost_tick(now);
	}
}

static void plug(int what)
{
	plugged = what;
	tcpm();
}

static void run(int ms)
{
	for (int t = 0; t < ms; t += TICK_MS) {
		now += TICK_MS;
		usbhost_tick(now);
	}
}

static const char *field(const char *key)
{
	static char out[64];
	struct kvbuf b;

	kv_init(&b);
	usbhost_status(&b);
	kv_end(&b);
	if (!kv_get(b.s, key, out, sizeof(out)))
		out[0] = 0;
	kv_free(&b);
	return out;
}

static const char *role(void)
{
	static char out[16];

	get(ROLE, out, sizeof(out));
	return out;
}

static void fresh(const char *mode)
{
	CHECK(system("rm -rf " ROOT) == 0);
	put("/run/discfw.mode", mode);
	put(ROLE, "device");
	put(DEVICES "usb1/idVendor", "1d6b\n");
	put(DEVICES "1-0:1.0/driver/bind", "");
	typec("2 Unattached", "UFP");
	vbus = 0;
	boost_offs = 0;
	usbhost_init(now);
}

static void fresh_tcpm(const char *mode)
{
	CHECK(system("rm -rf " ROOT) == 0);
	put("/run/discfw.mode", mode);
	put(PORT "/port_type", "[dual] source sink\n");
	put(DEVICES "usb1/idVendor", "1d6b\n");
	put(DEVICES "1-0:1.0/driver/bind", "");
	boost_offs = attaches = 0;
	plug(NOTHING);
	usbhost_init(now);
}

static const char *port_type(void)
{
	static char out[32];

	get(PORT "/port_type", out, sizeof(out));
	return out;
}

static void dac(void)
{
	put("/proc/asound/card7/usbid", "2972:0055\n");
	put("/proc/asound/card7/pcm0p", "");
	put("/proc/asound/card7/id", "KA5\n");
	put("/sys/class/sound/card7/id", "KA5\n");
}

static void test_tcpm_dac(void)
{
	char typec_text[48];

	fresh_tcpm("player");
	run_tcpm(2000);
	CHECK(!strcmp(field("state"), "off"));
	usbhost_typec(typec_text, sizeof(typec_text));
	CHECK(!strcmp(typec_text, "Unattached"));
	plug(NEEDS_5V);
	run_tcpm(1000);
	CHECK(!strcmp(field("state"), "host"));
	CHECK(!strcmp(field("port"), "source"));
	usbhost_typec(typec_text, sizeof(typec_text));
	CHECK(!strcmp(typec_text, "source, host"));
	device("1-1", true);
	dac();
	run_tcpm(1000);
	CHECK(!strcmp(field("state"), "ready"));
	unplug_devices();
	plug(NOTHING);
	run_tcpm(TICK_MS);
	CHECK(!strcmp(field("state"), "off"));
	CHECK(!strcmp(port_type(), "dual"));
	CHECK(attaches == 1 && boost_offs == 0);
}

static void test_tcpm_pc_and_swapped_hub(void)
{
	fresh_tcpm("player");
	plug(GIVES_5V);
	run_tcpm(15000);
	CHECK(!strcmp(field("state"), "off"));
	plug(NOTHING);
	run_tcpm(1000);
	plug(GIVES_5V_AS_DEVICE);
	device("1-1", true);
	run_tcpm(15000);
	CHECK(!strcmp(field("state"), "host"));
	CHECK(!strcmp(field("port"), "sink"));
	unplug_devices();
	run_tcpm(12000);
	CHECK(!strcmp(field("state"), "unsupported"));
	CHECK(!strcmp(port_type(), "dual"));
	plug(NOTHING);
	run_tcpm(TICK_MS);
	CHECK(!strcmp(field("state"), "off"));
	CHECK(boost_offs == 0);
}

static void test_tcpm_refusal_turns_5v_off_and_retries_quietly(void)
{
	fresh_tcpm("player");
	plug(NEEDS_5V);
	device("1-1", false);
	run_tcpm(4000);
	CHECK(!strcmp(field("state"), "unsupported"));
	CHECK(!strcmp(port_type(), "sink"));
	CHECK(vbus == 0 && attaches == 1);
	for (int i = 0; i < 80; i++) {
		run_tcpm(1000);
		CHECK(!strcmp(field("state"), "unsupported"));
	}
	CHECK(attaches >= 2 && attaches <= 4);
	unplug_devices();
	plug(NOTHING);
	run_tcpm(40000);
	CHECK(!strcmp(field("state"), "off"));
	CHECK(!strcmp(port_type(), "dual"));
	plug(NEEDS_5V);
	device("1-1", true);
	dac();
	run_tcpm(2000);
	CHECK(!strcmp(field("state"), "ready"));
	CHECK(boost_offs == 0);
}

static void test_tcpm_dac_plugged_during_a_refusal(void)
{
	fresh_tcpm("player");
	plug(NEEDS_5V);
	device("1-1", false);
	run_tcpm(4000);
	CHECK(!strcmp(field("state"), "unsupported"));
	unplug_devices();
	device("1-1", true);
	dac();
	run_tcpm(40000);
	CHECK(!strcmp(field("state"), "ready"));
	unplug_devices();
	device("1-1", true);
	run_tcpm(TICK_MS);
	CHECK(!strcmp(field("state"), "host"));
}

static void test_tcpm_other_modes_never_give_5v(void)
{
	fresh_tcpm("storage");
	CHECK(!strcmp(port_type(), "sink"));
	plug(NEEDS_5V);
	run_tcpm(60000);
	CHECK(!strcmp(field("state"), "off"));
	CHECK(attaches == 0 && vbus == 0);
	plug(GIVES_5V);
	run_tcpm(5000);
	CHECK(!strcmp(field("state"), "off"));
}

static void test_tcpm_restart_keeps_the_dac(void)
{
	fresh_tcpm("player");
	plug(NEEDS_5V);
	device("1-1", true);
	dac();
	run_tcpm(2000);
	CHECK(!strcmp(field("state"), "ready"));
	usbhost_init(now);
	CHECK(!strcmp(field("state"), "ready"));
	run_tcpm(2000);
	CHECK(!strcmp(field("state"), "ready"));
	CHECK(attaches == 1);
}

static void unplug(void)
{
	unplug_devices();
	typec("2 Unattached", "UFP");
	run(TICK_MS);
}

static void test_pd_hub_powers_player(void)
{
	fresh("player");
	typec("4 AttachedSink", "DFP");
	vbus = 1;
	run(1000);
	CHECK(!strcmp(role(), "host"));
	CHECK(!strcmp(field("state"), "host"));
	CHECK(!strcmp(field("port"), "sink"));
	device("1-1", true);
	device("1-1.4", true);
	run(15000);
	CHECK(!strcmp(field("state"), "host"));
	CHECK(!strcmp(role(), "host"));
	unplug();
	CHECK(!strcmp(field("state"), "off"));
	CHECK(!strcmp(role(), "device"));
	CHECK(boost_offs == 0);
}

static void test_charger_or_pc_without_data_role(void)
{
	fresh("player");
	typec("4 AttachedSink", "UFP");
	vbus = 1;
	run(15000);
	CHECK(!strcmp(field("state"), "off"));
	CHECK(!strcmp(role(), "device"));
	CHECK(boost_offs == 0);
}

static void test_pd_hub_without_devices_is_refused_without_boost_change(void)
{
	fresh("player");
	typec("4 AttachedSink", "DFP");
	vbus = 1;
	run(12000);
	CHECK(!strcmp(field("state"), "unsupported"));
	CHECK(!strcmp(role(), "device"));
	CHECK(boost_offs == 0);
	unplug();
	CHECK(!strcmp(field("state"), "off"));
}

static void test_pd_hub_outside_player_mode(void)
{
	fresh("storage");
	typec("4 AttachedSink", "DFP");
	vbus = 1;
	run(1000);
	CHECK(!strcmp(field("state"), "unsupported"));
	CHECK(!strcmp(role(), "device"));
	CHECK(boost_offs == 0);
	unplug();
}

static void test_plain_hub_stays_powered(void)
{
	fresh("player");
	typec("6 AttachedSource", "DFP");
	vbus = VBUS_OTG;
	run(500);
	CHECK(!strcmp(role(), "host"));
	CHECK(!strcmp(field("port"), "source"));
	device("1-1", true);
	run(15000);
	CHECK(!strcmp(field("state"), "host"));
	CHECK(boost_offs == 0);
	device("1-1.1", true);
	device("1-1.2", true);
	del(DEVICES "1-1.2");
	del(DEVICES "1-1.2:1.0");
	run(3000);
	CHECK(!strcmp(field("state"), "host"));
	unplug();
	CHECK(!strcmp(field("state"), "off"));
	CHECK(!strcmp(role(), "device"));
	CHECK(boost_offs == 1);
}

static void test_device_without_driver_is_refused(void)
{
	fresh("player");
	typec("6 AttachedSource", "DFP");
	vbus = VBUS_OTG;
	run(500);
	device("1-1", false);
	run(1500);
	CHECK(!strcmp(field("state"), "host"));
	run(1000);
	CHECK(!strcmp(field("state"), "unsupported"));
	CHECK(!strcmp(role(), "device"));
	CHECK(boost_offs == 1);
	run(5000);
	CHECK(!strcmp(field("state"), "unsupported"));
	unplug();
	CHECK(!strcmp(field("state"), "off"));
	CHECK(boost_offs == 1);
}

static void test_nothing_enumerates(void)
{
	fresh("player");
	typec("6 AttachedSource", "DFP");
	vbus = VBUS_OTG;
	run(9000);
	CHECK(!strcmp(field("state"), "host"));
	run(3000);
	CHECK(!strcmp(field("state"), "unsupported"));
	CHECK(boost_offs == 1);
	unplug();
}

static void test_dac_behind_hub(void)
{
	fresh("player");
	typec("6 AttachedSource", "DFP");
	vbus = VBUS_OTG;
	run(500);
	device("1-1", true);
	run(3000);
	put("/proc/asound/card7/usbid", "2972:0055\n");
	put("/proc/asound/card7/pcm0p", "");
	put("/proc/asound/card7/id", "KA5\n");
	put("/sys/class/sound/card7/id", "KA5\n");
	run(1000);
	CHECK(!strcmp(field("state"), "ready"));
	CHECK(!strcmp(field("id"), "2972:0055"));
	{
		char id[16];

		get("/sys/class/sound/card7/id", id, sizeof(id));
		CHECK(!strcmp(id, "DiscUSB"));
	}
	del("/proc/asound/card7");
	run(TICK_MS);
	CHECK(!strcmp(field("state"), "host"));
	run(15000);
	CHECK(!strcmp(field("state"), "host"));
	unplug();
	CHECK(boost_offs == 1);
}

static void test_port_role_change(void)
{
	fresh("player");
	typec("6 AttachedSource", "DFP");
	vbus = VBUS_OTG;
	run(500);
	device("1-1", true);
	run(1000);
	CHECK(!strcmp(field("port"), "source"));
	typec("4 AttachedSink", "DFP");
	run(TICK_MS);
	CHECK(!strcmp(field("state"), "off"));
	CHECK(boost_offs == 1);
	vbus = 1;
	run(1000);
	CHECK(!strcmp(field("state"), "host"));
	CHECK(!strcmp(field("port"), "sink"));
	CHECK(!strcmp(role(), "host"));
	unplug();
	CHECK(boost_offs == 1);
}

static void test_restart_keeps_session(void)
{
	fresh("player");
	typec("4 AttachedSink", "DFP");
	vbus = 1;
	run(1000);
	device("1-1", true);
	usbhost_init(now);
	CHECK(!strcmp(field("state"), "host"));
	CHECK(!strcmp(field("port"), "sink"));
	run(15000);
	CHECK(!strcmp(field("state"), "host"));
	CHECK(!strcmp(role(), "host"));
	unplug();
	CHECK(!strcmp(role(), "device"));
}

static void alsa_quiet(const char *file, int line, const char *function, int err, const char *fmt, ...)
{
	(void)file;
	(void)line;
	(void)function;
	(void)err;
	(void)fmt;
}

int main(void)
{
	snd_lib_error_set_handler(alsa_quiet);
	setenv("DISC_RUN_DIR", ROOT "/run", 1);
	setenv("DISC_DATA_DIR", ROOT "/data", 1);
	setenv("ALSA_CONFIG_PATH", "/dev/null", 1);
	test_pd_hub_powers_player();
	test_charger_or_pc_without_data_role();
	test_pd_hub_without_devices_is_refused_without_boost_change();
	test_pd_hub_outside_player_mode();
	test_plain_hub_stays_powered();
	test_device_without_driver_is_refused();
	test_nothing_enumerates();
	test_dac_behind_hub();
	test_port_role_change();
	test_restart_keeps_session();
	test_tcpm_dac();
	test_tcpm_pc_and_swapped_hub();
	test_tcpm_refusal_turns_5v_off_and_retries_quietly();
	test_tcpm_dac_plugged_during_a_refusal();
	test_tcpm_other_modes_never_give_5v();
	test_tcpm_restart_keeps_the_dac();
	CHECK(system("rm -rf " ROOT) == 0);
	CHECK_DONE();
}
