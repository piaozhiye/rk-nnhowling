#!/usr/bin/env sh
# RK3562 + ES8388 ALSA mixer setup for 2mic + 2ref (4ch capture, 2ch playback).
#
# Routing:
#   - SAI1 SDI0: 2x onboard analog microphone channels (ch0, ch1)
#   - SAI1 SDI1: 2x hardware loopback reference channels from SDO0 (ch2, ch3)
#   - Playback:  2ch speaker output via ES8388 DAC + PA switch
#
# Optional environment variables:
#   AUDIO_CARD  ALSA numeric card index (default: auto-detected from /proc/asound/cards)
#   MIC_PGA     Left/Right mic PGA gain 0..8, 3 dB/step (default: 8 = +24 dB)
#   SPK_VOL     Output 1/2 playback volume 0..33, 1.5 dB/step (default: 17)
#   DAC_VOL     PCM DAC digital volume 0..192 (default: 184)
#   PA_GPIO     Optional fallback PA enable GPIO number (default: 49)

set -eu

CARD="${AUDIO_CARD:-}"
if [ -z "$CARD" ]; then
    CARD=$(awk '/^[[:space:]]*[0-9]+ \[/ {print $1; exit}' /proc/asound/cards)
fi
[ -n "$CARD" ] || { echo "Error: ALSA sound card not found in /proc/asound/cards" >&2; exit 1; }

MIC_PGA="${MIC_PGA:-8}"
SPK_VOL="${SPK_VOL:-17}"
DAC_VOL="${DAC_VOL:-184}"
PA_GPIO="${PA_GPIO:-49}"

set_control() {
    amixer -c "$CARD" cset name="$1" "$2" >/dev/null 2>&1 \
        || { echo "Error: failed to set mixer control: $1 = $2" >&2; exit 1; }
}

set_switch() {
    amixer -c "$CARD" sset "$1" "$2" >/dev/null 2>&1 \
        || { echo "Error: failed to set mixer switch: $1 = $2" >&2; exit 1; }
}

# Capture: dual onboard microphones
set_control "Left Channel Capture Volume" "$MIC_PGA"
set_control "Right Channel Capture Volume" "$MIC_PGA"
set_switch "Main Mic" on

# Playback: speaker + external PA enable (with GPIO fallback if DTB lacks spk-con-gpio)
set_switch "Speaker" on
set_switch "spk switch" on || true
if ! amixer -c "$CARD" cget name="spk switch" 2>/dev/null | grep -q ': values=on'; then
    GPIO_ROOT="/sys/class/gpio"
    if [ -d "$GPIO_ROOT" ] && [ -w "$GPIO_ROOT/export" ]; then
        [ -d "$GPIO_ROOT/gpio${PA_GPIO}" ] || echo "$PA_GPIO" > "$GPIO_ROOT/export" 2>/dev/null || true
        if [ -d "$GPIO_ROOT/gpio${PA_GPIO}" ] && [ -w "$GPIO_ROOT/gpio${PA_GPIO}/direction" ]; then
            echo out > "$GPIO_ROOT/gpio${PA_GPIO}/direction"
            echo 1 > "$GPIO_ROOT/gpio${PA_GPIO}/value"
        fi
    fi
fi

set_control "Output 1 Playback Volume" "$SPK_VOL"
set_control "Output 2 Playback Volume" "$SPK_VOL"
set_control "PCM Volume" "${DAC_VOL},${DAC_VOL}"

# 4-channel capture routing: SDI0 = 2 mic, SDI1 = 2 SDO0 hardware loopback ref
set_control "SAI1 SDI0 Loopback Src Select" "From SDO0"
set_control "SAI1 SDI0 Loopback Switch" "Disable"
set_control "SAI1 SDI1 Loopback Src Select" "From SDO0"
set_control "SAI1 SDI1 Loopback Switch" "Enable"

echo "ES8388 mixer ready (card${CARD}): 4ch capture (2mic+2ref), MIC_PGA=${MIC_PGA}, SPK_VOL=${SPK_VOL}/33, DAC_VOL=${DAC_VOL}"
