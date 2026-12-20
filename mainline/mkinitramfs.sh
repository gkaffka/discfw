#!/bin/sh
# The gen_init_cpio list of disc-ml's initramfs, on stdout: busybox with its loader, libraries and applet links from
# TARGET_DIR, init.sh as /init, and the Cypress radio firmware at /lib/firmware/brcm (FiiO's nvram and Bluetooth patch
# there are links into /fiio: left out, S35radio loads the radio modules later). /ml carries the rootfs overlay and the
# binaries that changed since the image on the player; init.sh puts it over the rootfs.
#
# Usage: mkinitramfs.sh [--dev] BUILD_DIR TARGET_DIR
set -e
DEV=
[ "$1" = --dev ] && { DEV=1; shift; }
HERE=$(cd "$(dirname "$0")" && pwd)
B=$(mkdir -p "$1" && cd "$1" && pwd)
T=$(cd "$2" && pwd)
READELF=${CROSS_COMPILE:-mipsel-linux-}readelf

S=$B/ml
rm -rf "$S"
mkdir -p "$S"
if [ -n "$DEV" ]; then
	cp -a "$HERE/../board/disc/rootfs-overlay/." "$S/"
	for f in bin/busybox usr/sbin/discd usr/bin/discui; do
		mkdir -p "$S/${f%/*}"
		cp "$T/$f" "$S/$f"
	done
fi

sed -e "s#@TARGET@#$T#g" -e "s#@HERE@#$HERE/initramfs#g" "$HERE/initramfs/initramfs.list"
interp=$("$READELF" -l "$T/bin/busybox" | sed -n 's/.*Requesting program interpreter: \(.*\)]$/\1/p')
for f in "$interp" $("$READELF" -d "$T/bin/busybox" | sed -n 's/.*(NEEDED).*\[\(.*\)\]$/\/lib\/\1/p'); do
	echo "file $f $(readlink -f "$T$f") 755 0 0"
done
for d in bin sbin usr/bin usr/sbin; do
	for f in "$T/$d"/*; do
		[ -L "$f" ] || continue
		case $(readlink "$f") in *busybox) echo "slink /$d/${f##*/} /bin/busybox 777 0 0" ;; esac
	done
done
echo "dir /lib/firmware 755 0 0"
echo "dir /lib/firmware/brcm 755 0 0"
for f in "$T"/lib/firmware/brcm/*; do
	if [ -f "$f" ] && [ ! -L "$f" ]; then echo "file /lib/firmware/brcm/${f##*/} $f 644 0 0"; fi
done
echo "dir /ml 755 0 0"
find "$S" -mindepth 1 -type d -printf 'dir /ml/%P %m 0 0\n'
find "$S" -mindepth 1 -type f -printf 'file /ml/%P %p %m 0 0\n'
find "$S" -mindepth 1 -type l -printf 'slink /ml/%P %l 777 0 0\n'
