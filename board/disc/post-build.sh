#!/bin/sh
set -e
TARGET="$1"
BOARD="$(dirname "$0")"

mkdir -p "$TARGET/media/sd" "$TARGET/usr/share/discfw"
printf 'P6\n1 1\n255\n\0\0\0' > "$TARGET/usr/share/discfw/splash.ppm"
install -m 0644 "$BOARD/../../CHANGELOG.md" "$TARGET/usr/share/discfw/CHANGELOG.md"
date +%s > "$TARGET/etc/discfw-build"
version=$(date -u +%Y-%m-%dT%H:%M:%SZ)
commit=$(GIT_OPTIONAL_LOCKS=0 git -C "$BOARD" rev-parse --short=7 HEAD 2>/dev/null) || commit=unknown
[ "$commit" = unknown ] || GIT_OPTIONAL_LOCKS=0 git -C "$BOARD" diff --quiet HEAD -- 2>/dev/null || commit="$commit-dirty"
base=$(cat "$BOARD/../../VERSION")
release=
[ -z "$DISCFW_RELEASE" ] || release=$base
shown=${release:-$version}
repo=$(sed -n 's/^BR2_DISCFW_REPO="\(.*\)"$/\1/p' "$BR2_CONFIG")
{
	echo "discfw $version $commit${release:+ $release}"
	echo "buildroot $BR2_VERSION"
	echo "version $base"
} > "$TARGET/etc/discfw-release"
cat > "$TARGET/usr/lib/os-release" <<EOF
NAME=discfw
ID=discfw
VERSION="$shown ($commit)"
BUILD_ID=$commit
PRETTY_NAME="discfw $shown ($commit)"
HOME_URL=https://github.com/${repo:-olegantonyan/discfw}
EOF
printf 'type _discfw._tcp\nport 22\ntxt model=FiiO Snowsky Disc\ntxt version=%s\n' "$shown" > "$TARGET/etc/mdns.d/discfw.service"
printf '<?xml version="1.0" standalone="no"?>\n<!DOCTYPE service-group SYSTEM "avahi-service.dtd">\n<service-group>\n  <name replace-wildcards="yes">%%h</name>\n  <service>\n    <type>_discfw._tcp</type>\n    <port>22</port>\n    <txt-record>model=FiiO Snowsky Disc</txt-record>\n    <txt-record>version=%s</txt-record>\n  </service>\n</service-group>\n' "$shown" > "$TARGET/etc/avahi/services/discfw.service"
rm -f "$TARGET/etc/init.d/S95mpd" "$TARGET/etc/init.d/S50crond" "$TARGET/etc/init.d/S50mdnsd" "$TARGET/etc/mpd.conf" "$TARGET/etc/default/dropbear"
rm -f "$TARGET/etc/init.d/S50avahi-daemon" "$TARGET/etc/init.d/S05avahi-setup.sh" "$TARGET/etc/init.d/S90nqptp" "$TARGET/etc/init.d/S99shairport-sync" "$TARGET/etc/shairport-sync.conf" "$TARGET/etc/default/nqptp"
install -d "$TARGET/usr/data" "$TARGET/oldroot"
rm -rf "$TARGET/var/lib/bluetooth" "$TARGET/var/lib/bluealsa" "$TARGET/etc/dropbear" "$TARGET/root/.ssh"
ln -s /usr/data/discfw/bluealsa "$TARGET/var/lib/bluealsa"
ln -s /usr/data/discfw/bluetooth "$TARGET/var/lib/bluetooth"
ln -s /usr/data/discfw/ssh "$TARGET/etc/dropbear"
ln -s /usr/data/discfw/ssh/root "$TARGET/root/.ssh"
ln -sfn /media/sd "$TARGET/root/sd"
ln -sfn /usr/data/discfw "$TARGET/root/discfw"
ln -sfn /usr/data/discfw/TZ "$TARGET/etc/TZ"
install -d "$TARGET/fiio" "$TARGET/lib/firmware/wifi_bcm" "$TARGET/lib/firmware/bt_bcm"
for f in wifi_bcm/fw_bcm43438a1.bin wifi_bcm/nvram_ap6212a.txt bt_bcm/BCM4343A1_001.002.009.1026.1055.hcd; do
	ln -sfn "/fiio/lib/firmware/$f" "$TARGET/lib/firmware/$f"
done
fiio=$(find "$TARGET" -type f \( -name '*.ko' -o -path "$TARGET/lib/firmware/*" \) ! -path "$TARGET/usr/lib/discfw/kernel/*" ! -path "$TARGET/usr/lib/discfw/panelcut.ko" ! -path "$TARGET/lib/firmware/wifi_bcm/config.txt" ! -path "$TARGET/lib/firmware/brcm/*")
if [ -n "$fiio" ]; then
	echo "post-build: the image must not contain FiiO files (stale from disc-stock-blobs? delete them):" >&2
	echo "$fiio" >&2
	exit 1
fi
rm -rf "$TARGET/usr/libexec/discfw-test"
install -d "$TARGET/usr/libexec/discfw-test"
install -m 0755 "$BOARD"/../../scripts/device/*.sh "$TARGET/usr/libexec/discfw-test/"
"$BOARD/check-abi.sh" "$TARGET" "$HOST_DIR"
