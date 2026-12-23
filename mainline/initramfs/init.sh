#!/bin/sh
# Initramfs: USB serial console first, then the discfw rootfs (mtd2 squashfs) under a tmpfs overlay whose upper
# layer starts as /ml (empty, or disc-ml's dev layer). "disc.shell" on the command line, or any failure, stays here with a
# shell on ttyGS0; then the watchdog is fed only while USB is up, so an unattended failure resets into stock.
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t devtmpfs devtmpfs /dev
mount -t configfs configfs /sys/kernel/config

log() { echo "initramfs: $*" > /dev/kmsg; }

gadget() {
	G=/sys/kernel/config/usb_gadget/disc
	mkdir -p $G/strings/0x409 $G/configs/c.1/strings/0x409 $G/functions/acm.usb0
	echo 0x0525 > $G/idVendor
	echo 0xa4a7 > $G/idProduct
	echo 0x0200 > $G/bcdUSB
	echo 0x02 > $G/bDeviceClass
	echo discfw > $G/strings/0x409/manufacturer
	echo "discfw Serial" > $G/strings/0x409/product
	echo discfw > $G/strings/0x409/serialnumber
	echo ACM > $G/configs/c.1/strings/0x409/configuration
	echo 250 > $G/configs/c.1/MaxPower
	ln -s $G/functions/acm.usb0 $G/configs/c.1/
	for i in 1 2 3 4 5; do
		udc=$(ls /sys/class/udc 2>/dev/null | head -1)
		[ -n "$udc" ] && echo "$udc" > $G/UDC && return
		sleep 0.2
	done
	log "no USB device controller"
}

stay() {
	log "$*: staying in the initramfs"
	mount -t tmpfs tmpfs /tmp
	mount -t debugfs debugfs /sys/kernel/debug
	(for i in $(seq 1 60); do
		[ "$(cat /sys/class/udc/*/state 2>/dev/null)" = configured ] && exec watchdog -T 20 -t 5 /dev/watchdog
		sleep 1
	done) &
	exec /sbin/init
}

gadget
grep -q disc.shell /proc/cmdline && stay "disc.shell"
mkdir -p /lower /upper /newroot
mount -t squashfs -o ro /dev/mtdblock_bbt_ro2 /lower || stay "no squashfs on mtd2"
mount -t tmpfs -o mode=755 upper /upper || stay "no tmpfs"
mkdir -p /upper/u /upper/w && cp -a /ml/. /upper/u/ || stay "no dev layer"
mount -t overlay -o lowerdir=/lower,upperdir=/upper/u,workdir=/upper/w overlay /newroot || stay "no overlay"
[ -x /newroot/sbin/init ] || stay "no init in the rootfs"
log "rootfs $(head -1 /newroot/etc/discfw-release)"
watchdog -T 20 -t 5 /dev/watchdog
# S14usbgadget builds the gadget of the boot mode, as at a boot from NAND
echo > $G/UDC
rm $G/configs/c.1/acm.usb0
rmdir $G/configs/c.1/strings/0x409 $G/configs/c.1 $G/functions/acm.usb0 $G/strings/0x409 $G
for d in dev proc sys; do mount --move /$d /newroot/$d; done
exec switch_root /newroot /sbin/init
