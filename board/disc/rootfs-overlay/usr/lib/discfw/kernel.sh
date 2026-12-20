# Sourced. KERNEL: stock (FiiO's 4.4.94) or mainline. DAC_PCM: the DAC's playback substream in /proc/asound.
case $(uname -r) in
4.4.94) KERNEL=stock DAC_PCM=/proc/asound/card0/pcm3p/sub0 ;;
*) KERNEL=mainline DAC_PCM=/proc/asound/card0/pcm0p/sub0 ;;
esac
