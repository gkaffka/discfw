#!/bin/sh
# On-device: AirPlay receiver mode. Run over SSH while a Mac or iPhone plays to the player; it prints what to do on the
# sender and waits up to 15 min for each step (docs/USAGE.md, AirPlay receiver, has the Mac steps).
# Usage: airplaytest.sh. Changes nothing; the sender controls playback and its own volume, the player keeps its own.
. /usr/lib/discfw/kernel.sh
PCM=$DAC_PCM
pass=0
fail=0

ok() { pass=$((pass + 1)); echo "PASS $1"; }
bad() { fail=$((fail + 1)); echo "FAIL $1: $2"; }
check() { [ "$2" = "$3" ] && ok "$1" || bad "$1" "got '$2', want '$3'"; }
f() { tr ' ' '\n' | sed -n "s/^$1=//p"; }
dec() { printf '%b' "$(echo "$1" | sed 's/%\([0-9A-Fa-f][0-9A-Fa-f]\)/\\x\1/g')"; }
ap() { dec "$(discfw airplay | f "$1")"; }
apstate() { ap apstate; }
pcm() { s=$(sed -n 's/^state: //p' $PCM/status 2>/dev/null); echo "${s:-closed}"; }
rate() { sed -n 's/^rate: \([0-9]*\).*/\1/p' $PCM/hw_params 2>/dev/null; }
hwptr() { sed -n 's/^hw_ptr *: //p' $PCM/status 2>/dev/null; }
listening() { awk -v p="$2" 'NR > 1 { split($2, a, ":"); if (a[2] == p && ($4 == "07" || $4 == "0A")) n++ } END { print n + 0 }' /proc/net/"$1"; }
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
	for p in shairport-sync nqptp avahi-daemon; do
		pid=$(pidof $p | cut -d' ' -f1)
		[ -n "$pid" ] && echo "    $p: $(sed -n 's/^VmRSS: *//p' /proc/$pid/status) RSS, $(top -b -n 1 | awk -v p="$pid" '$1 == p { print $7 " CPU" }')"
	done
}

[ "$(cat /run/discfw.mode 2>/dev/null)" = airplay ] || { echo "not in AirPlay mode (discfw mode airplay once)"; exit 1; }
for p in avahi-daemon nqptp shairport-sync; do
	pidof $p > /dev/null && ok "$p running" || bad "$p running" "not found"
done
pidof mdnsd > /dev/null && bad "mdnsd off" "running next to avahi" || ok "mdnsd off"
check "nqptp on UDP 319" "$(listening udp 013F)" 1
check "nqptp on UDP 320" "$(listening udp 0140)" 1
check "AirPlay on TCP 7000" "$(listening tcp 1B58)" 1
check "D-Bus name" "$(dbus-send --system --print-reply --dest=org.freedesktop.DBus /org/freedesktop/DBus org.freedesktop.DBus.NameHasOwner string:org.gnome.ShairportSync | sed -n 's/.*boolean //p')" true
name=$(ap apname)
echo "    name: $name, Wi-Fi: $(ap apssid) $(ap apip)"
[ -n "$(ap apip)" ] && ok "Wi-Fi address" || bad "Wi-Fi address" "none"
costs idle

prompt "On the Mac: Control Center > Sound > $name, then play something"
wait_for apstate playing 900 "session playing"
wait_for pcm RUNNING 10 "DAC PCM running"
check "rate 44.1 kHz" "$(rate)" 44100
p1=$(hwptr)
sleep 2
p2=$(hwptr)
moved=$(((${p2:-0} - ${p1:-0}) / 2))
[ $moved -gt 40000 ] && [ $moved -lt 48000 ] && ok "DAC position moves ($moved frames/s)" || bad "DAC position moves" "$moved frames/s"
echo "    from $(ap apclient), title '$(ap aptitle)', remote control $(ap apremote)"
sleep 5
costs playing

before=$(discfw state | f vol)
prompt "Move the volume slider on the Mac, then press Enter: the sound follows it, the player's volume stays at $before %"
read -r _
check "player volume untouched by the Mac" "$(discfw state | f vol)" "$before"

prompt "On the Mac: Control Center > Sound > the Mac's own speakers"
wait_for apstate idle 900 "session ended"
wait_for pcm closed 30 "DAC PCM closed"
echo "    $(discctl status)"
echo "$pass passed, $fail failed"
[ "$fail" = 0 ]
