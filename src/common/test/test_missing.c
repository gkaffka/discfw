#include "check.h"

#include <disc/paths.h>
#include <disc/settings.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define DIR "test/missing-run"

int main(void)
{
	FILE *f;

	mkdir(DIR, 0755);
	setenv("DISC_RUN_DIR", DIR, 1);
	f = fopen(DIR "/discfw.missing", "w");
	fprintf(f, "spdif usbdac usbhost\n");
	fclose(f);

	CHECK(!strcmp(disc_missing(), "spdif usbdac usbhost"));
	CHECK(!disc_has("spdif") && !disc_has("usbdac") && !disc_has("usbhost"));
	CHECK(disc_has("usb") && disc_has("storage") && disc_has("dac") && disc_has("spd"));

	CHECK(!set_available(set_lookup("audio.spdif")));
	CHECK(set_available(set_lookup("audio.filter")));
	CHECK(set_available(set_lookup("audio.dre")));
	CHECK(set_put("audio.spdif", "1") == 0 && !strcmp(set_get("audio.spdif"), "0") && !set_get_bool("audio.spdif"));
	CHECK(set_put("audio.filter", "nos") == 0 && !strcmp(set_get("audio.filter"), "nos"));
	CHECK(set_put("eq.usb", "Flat") == 0 && !strcmp(set_get("eq.usb"), ""));

	unlink(DIR "/discfw.missing");
	rmdir(DIR);
	CHECK_DONE();
}
