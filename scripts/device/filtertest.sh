#!/bin/sh
# The DAC filters: sets each audio.filter value, plays silence and reads the filter register of both chips over I2C.
# On Linux 7.4 the wideband bit must be on at 192 kHz only, also when the rate or the filter changes within a stream.
# FiiO's kernel gets FiiO's codes: its "wideband" is the high-pass filter.
. /usr/lib/discfw/kernel.sh
P=$DAC_PCM/status
pass=0 fail=0 pid=
reg() { for a in 0x30 0x32; do i2ctransfer -f -y 3 "w4@$a" "$1" "$2" "$3" 0 r1; done | tr '\n' ' '; }
# without the reserved bits: bit 3 is on after a reset
filt() { for v in $(reg 9 0 0); do printf '0x%02x ' $((v & 0xe7)); done; }
ptr() { sed -n 's/^hw_ptr *: //p' $P; }
play() { aplay -q -D disc_dac -t raw -f S32_LE -c 2 -r "$1" < /dev/zero 2> /tmp/filter.err & pid=$!; sleep 1.5; }
stop() { kill "$pid" 2> /dev/null; wait "$pid" 2> /dev/null; }
check() {
	a=$(ptr); sleep 0.3; b=$(ptr)
	filt=$(filt) pwdn=$(reg 2 0 0) path=$(reg 9 0 3) res=PASS
	[ "$filt" = "$2 $2 " ] && [ "${b:-0}" -gt "${a:-0}" ] && [ ! -s /tmp/filter.err ] || res=FAIL
	for v in $pwdn; do [ $((v & 0x10)) = 0 ] || res=FAIL; done
	for v in $path; do [ $((v & 3)) = 0 ] || res=FAIL; done
	[ $res = PASS ] && pass=$((pass + 1)) || fail=$((fail + 1))
	echo "$res $1: filter=$filt(want $2) power=$pwdn mute=$path frames=$((${b:-0} - ${a:-0}))"
}
filter() { discfw set audio.filter "$1" > /dev/null; sleep 1.2; }

old=$(discfw cfg audio.filter)
[ -n "$(cat $P 2> /dev/null | grep -v closed)" ] && { echo "the DAC is in use"; exit 1; }
trap 'stop; discfw set audio.filter "$old" > /dev/null; rm -f /tmp/filter.err' EXIT
play 192000
if [ "$KERNEL" = stock ]; then
	for f in fast_ll:0x00 slow_ll:0x80 slow_pc:0xc0 fast_pc:0x40 nos:0x20 wideband:0x02; do
		filter "${f%:*}"; check "change to ${f%:*}" "${f#*:}"
	done
	for f in slow_pc:0xc0 wideband:0x02 slow_ll:0x80; do
		stop; sleep 1; discctl off > /dev/null; filter "${f%:*}"
		play 44100; check "${f%:*} after power-down" "${f#*:}"
	done
	echo "RESULT pass=$pass fail=$fail"
	exit $((fail > 0))
fi
for f in fast_ll:0x02 slow_ll:0x82 slow_pc:0xc2 fast_pc:0x42 nos:0x22 wideband:0x06 fast_ll:0x02 wideband:0x06; do
	filter "${f%:*}"; check "192 kHz, change to ${f%:*}" "${f#*:}"
done
for r in 44100:0x02 192000:0x06 96000:0x02 384000:0x02 192000:0x06; do
	stop; play "${r%:*}"; check "wideband, reopen at ${r%:*}" "${r#*:}"
done
stop; sleep 12
echo "idle: $(cat /sys/bus/i2c/drivers/cs43130/*-00*/power/runtime_status | tr '\n' ' ')"
play 192000; check "wideband, 192 kHz after power-down" 0x06
stop; sleep 12
play 44100; check "wideband, 44.1 kHz after power-down" 0x02
echo "RESULT pass=$pass fail=$fail"
[ $fail = 0 ]
