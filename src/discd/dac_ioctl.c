#include "cs43131_ioctl.h"
#include "dac.h"

#include <fcntl.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <syslog.h>
#include <unistd.h>

static int fda = -1, fdc = -1;

static int xioctl(int fd, unsigned long req, void *arg, const char *what)
{
	if (ioctl(fd, req, arg) >= 0)
		return 0;
	syslog(LOG_ERR, "%s: %m", what);
	return -1;
}

static int set_u8(int fd, unsigned long req, int v, const char *what)
{
	unsigned char b = v;
	return xioctl(fd, req, &b, what);
}

static void ioctl_close(void)
{
	if (fda >= 0)
		close(fda);
	if (fdc >= 0)
		close(fdc);
	fda = fdc = -1;
}

static int ioctl_open(void)
{
	ioctl_close();
	fda = open(CS43131_DEV_A, O_RDWR | O_CLOEXEC);
	fdc = open(CS43131_DEV_C, O_RDWR | O_CLOEXEC);
	if (fda < 0 || fdc < 0) {
		syslog(LOG_ERR, "open DAC: %m");
		return -1;
	}
	return 0;
}

static int ioctl_mute(bool on)
{
	return xioctl(fda, on ? CS43131_MUTE_ALL : CS43131_UNMUTE_ALL, NULL, on ? "mute" : "unmute");
}

static int ioctl_volume(int left, int right)
{
	if (set_u8(fda, CS43131A_SET_VOL_A, left, "A vol a") || set_u8(fda, CS43131A_SET_VOL_B, left, "A vol b") ||
	    set_u8(fdc, CS43131C_SET_VOL_A, right, "C vol a") || set_u8(fdc, CS43131C_SET_VOL_B, right, "C vol b"))
		return -1;
	return 0;
}

static int ioctl_rate(int code)
{
	return set_u8(fda, CS43131A_SET_SRATE, code, "A srate") || set_u8(fdc, CS43131C_SET_SRATE, code, "C srate") ? -1 : 0;
}

static int ioctl_filter(int filter)
{
	static const uint8_t pcm_filt_opt[] = { [CS43131_FILTER_FAST_LL] = 0x00, [CS43131_FILTER_SLOW_LL] = 0x80,
						[CS43131_FILTER_SLOW_PC] = 0xc0, [CS43131_FILTER_FAST_PC] = 0x40,
						[CS43131_FILTER_NOS] = 0x20,	 [CS43131_FILTER_WIDEBAND_FF] = 0x02 };
	uint8_t v = pcm_filt_opt[filter];

	return set_u8(fda, CS43131A_SET_FILTER, v, "A filter") || set_u8(fdc, CS43131C_SET_FILTER, v, "C filter") ? -1 : 0;
}

static int ioctl_dre(bool on)
{
	return set_u8(fda, CS43131_SET_DRE, on, "dre");
}

static const struct dac_ops ops = {
	.pcm_proc = "/proc/asound/card0/pcm3p/sub0/",
	.init_filter = CS43131_FILTER_WIDEBAND_FF,
	.open = ioctl_open,
	.close = ioctl_close,
	.mute = ioctl_mute,
	.volume = ioctl_volume,
	.rate = ioctl_rate,
	.filter = ioctl_filter,
	.dre = ioctl_dre,
};

const struct dac_ops *dac_ioctl_probe(void)
{
	return access(CS43131_DEV_A, F_OK) ? NULL : &ops;
}
