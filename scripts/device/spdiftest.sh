#!/bin/sh
# On-device: play a 1 kHz tone (-20 dBFS) at each S/PDIF rate; verify the PCM pace, the transmitter, its clock and that
# the DACs stay off. Turns audio.spdif on for the test. Usage: spdiftest.sh [SECONDS] [RATE...]
. /usr/lib/discfw/kernel.sh
secs=${1:-3}
[ $# -gt 0 ] && shift
[ $# -gt 0 ] || set -- 44100 48000 88200 96000 176400 192000
pcm=pcm4p
[ "$KERNEL" = mainline ] && pcm=pcm1p
S=/proc/asound/card0/$pcm/sub0
reg() { devmem $((0x10000000 + $1)) 32; }
tone() {
	n=$(($1 / 1000)) c=1
	[ $(($1 % 1000)) = 0 ] || n=$(($1 / 100)) c=10
	printf "$(awk -v n=$n -v c=$c 'BEGIN {
		w = 6.283185307179586 * c / n
		q = w * w
		sw = w * (1 - q / 6 * (1 - q / 20 * (1 - q / 42)))
		cw = 1 - q / 2 * (1 - q / 12 * (1 - q / 30))
		x = 1; y = 0
		for (i = 0; i < n; i++) {
		v = int(838860.7 * y)
		t = x * cw - y * sw; y = x * sw + y * cw; x = t
		if (v < 0) v += 16777216
		s = sprintf("\\%03o\\%03o\\%03o\\000", v % 256, int(v / 256) % 256, int(v / 65536))
		printf "%s%s", s, s } }')" > /tmp/spdif.one
	[ -s /tmp/spdif.one ] || { echo "FAIL no tone"; exit 1; }
	for i in 1 2 3 4 5 6 7 8; do cat /tmp/spdif.one /tmp/spdif.one > /tmp/spdif.raw && mv /tmp/spdif.raw /tmp/spdif.one; done
	mv /tmp/spdif.one /tmp/spdif.raw
}
feed() { while cat /tmp/spdif.raw 2> /dev/null; do :; done; }
ptr() { sed -n 's/^hw_ptr *: //p' $S/status; }
dacs() {
	if [ "$KERNEL" = mainline ]; then
		for d in /sys/bus/i2c/drivers/cs43130/*-00*/power/runtime_status; do cat "$d"; done | sort -u | tr '\n' ' '
	else
		discctl status | grep -q ' off=1' && echo suspended || echo active
	fi
}
old=$(discfw cfg audio.spdif)
trap 'rm -f /tmp/spdif.one /tmp/spdif.raw; [ "$old" = 1 ] || discfw set audio.spdif 0 > /dev/null' EXIT
trap 'exit 1' INT TERM HUP
[ "$old" = 1 ] || { discfw set audio.spdif 1 > /dev/null || { echo "FAIL audio.spdif refused"; exit 1; }; sleep 8; }
pass=0 fail=0
for r in "$@"; do
	tone "$r"
	feed 2> /dev/null | aplay -q -D disc_spdif_hw -t raw -f S24_LE -c 2 -r "$r" -F 10000 -B 80000 -d "$secs" > /tmp/spdif.err 2>&1 &
	sleep 0.8
	h1=$(ptr) t1=$(cut -d' ' -f1 /proc/uptime)
	sleep 1.5
	h2=$(ptr) t2=$(cut -d' ' -f1 /proc/uptime)
	st=$(sed -n 's/^state: //p' $S/status)
	en=$(reg 0x34db000) cf1=$(reg 0x34db008) cf2=$(reg 0x34db00c) div=$(reg 0x34db010) cdr=$(reg 0x84) d=$(dacs)
	clk=$((1080000 * ((cdr >> 20) & 511) / ((cdr & 0xfffff) ? (cdr & 0xfffff) : 1)))
	want=$((r * 768 / 1000))
	fps=$(awk -v a="$h1" -v b="$h2" -v s="$t1" -v e="$t2" 'BEGIN { printf "%d", (e > s) ? (b - a) / (e - s) : 0 }')
	wait
	res=PASS
	[ "$st" = RUNNING ] && [ $((fps * 100 / r)) -ge 96 ] && [ $((fps * 100 / r)) -le 104 ] || res=FAIL
	[ $((en & 1)) = 1 ] && [ $((div)) = 6 ] && [ $((clk - want)) -ge -1 ] && [ $((clk - want)) -le 1 ] || res=FAIL
	[ "${d% }" = suspended ] && [ ! -s /tmp/spdif.err ] || res=FAIL
	[ $res = PASS ] && pass=$((pass + 1)) || fail=$((fail + 1))
	echo "$res $r: $st fps=$fps clk=$clk/$want kHz ena=$en cfg1=$cf1 cfg2=$cf2 div=$div i2s2=$cdr dac=${d% } $(head -c 120 /tmp/spdif.err)"
done
echo "off: ena=$(reg 0x34db000) clkgr1=$(reg 0x28) audiocr=$(reg 0xac) pc14=$(for o in 10 20 30 40 80 a0 b0 c0; do printf %s $((($(reg $((0x10200 + 0x$o))) >> 14) & 1)); done)"
echo "RESULT pass=$pass fail=$fail ($KERNEL)"
[ $fail = 0 ]
