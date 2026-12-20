#!/bin/sh
# On-device: RTP receiver mode. Run over SSH while a Linux PC with the PipeWire drop-in (docs/USAGE.md, RTP receiver)
# plays to the player; it prints what to do on the PC and waits up to 15 min for each step.
# Usage: rtptest.sh [SOAK_MIN] (with SOAK_MIN, also logs discrtp's stats every minute that long and checks for underruns).
# Changes nothing but holding and resuming the stream with the play key action.
. /usr/lib/discfw/kernel.sh
PCM=$DAC_PCM
SOAK=${1:-0}
pass=0
fail=0

ok() { pass=$((pass + 1)); echo "PASS $1"; }
bad() { fail=$((fail + 1)); echo "FAIL $1: $2"; }
check() { [ "$2" = "$3" ] && ok "$1" || bad "$1" "got '$2', want '$3'"; }
f() { tr ' ' '\n' | sed -n "s/^$1=//p"; }
dec() { printf '%b' "$(echo "$1" | sed 's/%\([0-9A-Fa-f][0-9A-Fa-f]\)/\\x\1/g')"; }
rtp() { dec "$(discfw rtp | f "$1")"; }
stat() { discfw rtp stats | f "$1"; }
rtpstate() { rtp rtpstate; }
pcm() { s=$(sed -n 's/^state: //p' $PCM/status 2>/dev/null); echo "${s:-closed}"; }
rate() { sed -n 's/^rate: \([0-9]*\).*/\1/p' $PCM/hw_params 2>/dev/null; }
hwptr() { sed -n 's/^hw_ptr *: //p' $PCM/status 2>/dev/null; }
listening() { awk -v p="$1" 'NR > 1 { split($2, a, ":"); if (a[2] == p && $4 == "07") n++ } END { print n + 0 }' /proc/net/udp; }
wait_for() {
	i=0
	while [ "$($1)" != "$2" ] && [ $i -lt $(($3 * 4)) ]; do
		sleep 0.25
		i=$((i + 1))
	done
	check "$4" "$($1)" "$2"
}
prompt() { echo ">>> $1"; }
costs() {
	echo "    battery $1: $(discctl battery | f ma) mA"
	for p in discrtp avahi-daemon; do
		pid=$(pidof $p | cut -d' ' -f1)
		[ -n "$pid" ] && echo "    $p: $(sed -n 's/^VmRSS:[[:space:]]*//p' /proc/$pid/status) RSS, $(top -b -n 1 | awk -v p="$pid" '$1 == p { print $7 " CPU" }')"
	done
}
stats_line() {
	s=$(discfw rtp stats)
	echo "    $(date +%T) $(echo "$s" | tr ' ' '\n' | grep -E '^(state|level_ms|low_ms|gap_ms|slip_ppb|lost|late|underruns|rebuffers|dropped|repeated|resyncs)=' | tr '\n' ' ')"
}

[ "$(cat /run/discfw.mode 2>/dev/null)" = rtp ] || { echo "not in RTP mode (discfw mode rtp once)"; exit 1; }
for p in avahi-daemon discrtp; do
	pidof $p > /dev/null && ok "$p running" || bad "$p running" "not found"
done
pidof mdnsd > /dev/null && bad "mdnsd off" "running next to avahi" || ok "mdnsd off"
for port in B414 B415 B416 B417; do
	check "UDP $((0x$port))" "$(listening $port)" 1
done
name=$(rtp rtpname)
echo "    name: $name, Wi-Fi: $(rtp rtpssid) $(rtp rtpip)"
[ -n "$(rtp rtpip)" ] && ok "Wi-Fi address" || bad "Wi-Fi address" "none"
costs idle

prompt "On the PC: choose the output '$name 48 kHz' (or 44.1 kHz) and play something"
wait_for rtpstate playing 900 "stream playing"
wait_for pcm RUNNING 10 "DAC PCM running"
r=$(rate)
check "PCM rate = stream rate" "$r" "$(rtp rtprate)"
p1=$(hwptr)
sleep 2
p2=$(hwptr)
moved=$(((${p2:-0} - ${p1:-0}) / 2))
[ $moved -gt $((r * 95 / 100)) ] && [ $moved -lt $((r * 105 / 100)) ] && ok "DAC position moves ($moved frames/s)" || bad "DAC position moves" "$moved frames/s"
echo "    from $(rtp rtppeer) ($(rtp rtpaddr)), $(rtp rtprate) Hz, output $(rtp rtpout)"
sleep 5
costs playing
stats_line

discfw action play_pause > /dev/null
wait_for rtpstate held 5 "play key holds"
wait_for pcm closed 5 "DAC PCM closed while held"
discfw action play_pause > /dev/null
wait_for rtpstate playing 10 "play key resumes"
wait_for pcm RUNNING 10 "DAC PCM running again"

if [ "$SOAK" -gt 0 ]; then
	u0=$(stat underruns)
	echo "    soak: $SOAK min"
	for m in $(seq 1 "$SOAK"); do
		sleep 60
		stats_line
	done
	check "no underruns during the soak" "$(stat underruns)" "$u0"
	echo "    PC clock vs the DAC: $(($(stat slip_ppb) / 1000)) ppm"
fi

prompt "On the PC: stop playback (or switch the output away)"
wait_for rtpstate idle 900 "stream ended"
wait_for pcm closed 30 "DAC PCM closed"
stats_line
echo "    $(discctl status)"
echo "$pass passed, $fail failed"
[ "$fail" = 0 ]
