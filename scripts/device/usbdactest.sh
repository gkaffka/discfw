#!/bin/sh
# On-device: external USB DAC on the USB-C port. Run over SSH (the USB serial shell goes away while hosting), detached
# if the link may drop: it prints what to plug or unplug and waits up to 15 min for each step.
# Usage: usbdactest.sh [URI]  (URI: a song to play, default: the current queue)
# Changes playback and the volume; audio.pause_usb_loss is restored at the end.
URI=${1:-}
M="mpc -h /run/mpd.sock"
ROLE=$(ls /sys/class/usb_role/*/role | head -1)
pass=0
fail=0

ok() { pass=$((pass + 1)); echo "PASS $1"; }
bad() { fail=$((fail + 1)); echo "FAIL $1: $2"; }
check() { [ "$2" = "$3" ] && ok "$1" || bad "$1" "got '$2', want '$3'"; }
f() { tr ' ' '\n' | sed -n "s/^$1=//p"; }
usb() { discctl usbdac | f "$1"; }
bat() { discctl battery | f "$1"; }
out() { discfw state | f out; }
mstate() { $M status | sed -n 's/^\[\([a-z]*\)\].*/\1/p'; }
wait_for() {
	i=0
	while [ "$($1)" != "$2" ] && [ $i -lt $(($3 * 4)) ]; do
		sleep 0.25
		i=$((i + 1))
	done
	check "$4" "$($1)" "$2"
}
prompt() { echo ">>> $1"; }
card_status() { cat /proc/asound/DiscUSB/pcm0p/sub0/status 2>/dev/null | sed -n 's/^state: //p'; }
hw_params() { sed -n 's/^rate: \([0-9]*\).*/\1/p' /proc/asound/DiscUSB/pcm0p/sub0/hw_params 2>/dev/null; }
role() { cat $ROLE; }
vbus() { bat vbus; }
usbstate() { usb state; }

[ "$(cat /run/discfw.mode 2>/dev/null || echo player)" = player ] || { echo "not in Player mode"; exit 1; }
loss=$(discfw cfg audio.pause_usb_loss)
check "idle before plug" "$(usb state)" off

prompt "Plug the USB DAC in"
wait_for usbstate ready 900 "DAC ready"
check "role host" "$(role)" host
check "5 V on (vbus otg)" "$(vbus)" otg
[ -e /proc/asound/DiscUSB ] && ok "card DiscUSB" || bad "card DiscUSB" "missing"
echo "    $(discctl usbdac)"
wait_for out usb 3 "discsys output usb"
sleep 2
check "internal DAC powered down" "$(discctl status | f off)" 1
echo "    battery idle with the DAC: $(bat ma) mA"

[ -n "$URI" ] && { $M -q clear; $M -q add "$URI"; }
$M -q play
wait_for card_status RUNNING 5 "USB PCM running"
check "USB rate = MPD rate" "$(hw_params)" "$($M status %samplerate%)"
sleep 3
echo "    battery playing: $(bat ma) mA, $(top -b -n 1 | grep -E ' mpd$| mpd ' | head -1)"

discfw vol 37 > /dev/null
sleep 0.5
if [ "$(usb hw)" = 1 ]; then
	check "MPD volume pinned at 100" "$($M volume | tr -dc 0-9)" 100
	check "DAC volume 37" "$(usb volpct)" 37
	amixer -c DiscUSB sget "$(usb ctl)" | grep -E 'dB|Limits' | sed 's/^/    /'
else
	check "software volume 37" "$($M volume | tr -dc 0-9)" 37
fi

discfw set audio.pause_usb_loss 1 > /dev/null
prompt "Unplug the USB DAC while it plays"
wait_for usbstate off 900 "DAC gone"
[ "$(role)" != host ] && ok "role not host" || bad "role not host" host
[ "$(vbus)" != otg ] && ok "5 V off" || bad "5 V off" "vbus otg"
wait_for mstate paused 3 "paused (audio.pause_usb_loss=1)"
echo "    output now $(out)"

discfw set audio.pause_usb_loss 0 > /dev/null
prompt "Plug the USB DAC in again"
wait_for usbstate ready 900 "DAC ready again"
$M -q play
wait_for card_status RUNNING 5 "USB PCM running again"
prompt "Unplug the USB DAC while it plays"
wait_for usbstate off 900 "DAC gone again"
sleep 1
check "keeps playing (audio.pause_usb_loss=0)" "$(mstate)" playing
$M -q pause
discfw set audio.pause_usb_loss "$loss" > /dev/null

echo "Plug the PC back in to check charging and the serial shell: discctl battery should show vbus=sdp, state=charging."
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
