#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Runs a command next to a private PulseAudio server: PipeWire with its
# PulseAudio protocol (the stack the CardputerZero runs), one mono 16 kHz null
# sink "cz_null" that plays in real time, and, standing in for the session
# manager (WirePlumber), the two things it would do here: give the sink DSP
# ports with a monitor, and link every playback stream to the sink and the
# sink's monitor to every recording stream. What is played is recorded.
# Unix sockets only, under DIR; the server and the loop end with the command.
#
#   tests/audio/pulse_server.sh DIR command [args...]
#
# The command sees CZ_TEST_PULSE_SERVER=unix:DIR/cz-pulse-run/native and
# CZ_TEST_PULSE_SINK=cz_null. PIPEWIRE_BIN may name the pipewire binary;
# otherwise it is taken from PATH or the Nix store. Exit code: the command's,
# 77 when no PipeWire is found.
set -u
if [ $# -lt 2 ] || [ -z "$1" ]; then
  echo "usage: pulse_server.sh DIR command [args...]" >&2
  exit 2
fi
mkdir -p "$1" || exit 2
DIR=$(cd "$1" && pwd)
shift
PW_BIN=${PIPEWIRE_BIN:-$(command -v pipewire 2>/dev/null || true)}
if [ -z "$PW_BIN" ]; then
  PW_BIN=$(find /nix/store -maxdepth 3 -path '*-pipewire-1.*/bin/pipewire' 2>/dev/null | sort | tail -n 1)
fi
if [ -z "$PW_BIN" ] || [ ! -x "$PW_BIN" ]; then
  echo "pulse_server.sh: no pipewire binary found" >&2
  exit 77
fi
BIN=$(dirname "$PW_BIN")
RUN=$DIR/cz-pulse-run  # removed and recreated: only this subdirectory
rm -rf "$RUN"
mkdir -p "$RUN"
CONF=$DIR/pipewire-cz.conf
cat > "$CONF" <<EOF
context.properties = {
    core.daemon = true
    core.name = pipewire-0
    support.dbus = false
    mem.allow-mlock = false
    log.level = 2
    default.clock.rate = 16000
    default.clock.allowed-rates = [ 16000 24000 48000 ]
}
context.spa-libs = {
    audio.convert.* = audioconvert/libspa-audioconvert
    audio.adapt     = audioconvert/libspa-audioconvert
    support.*       = support/libspa-support
}
context.modules = [
    { name = libpipewire-module-protocol-native }
    { name = libpipewire-module-metadata }
    { name = libpipewire-module-spa-node-factory }
    { name = libpipewire-module-client-node }
    { name = libpipewire-module-adapter }
    { name = libpipewire-module-link-factory }
    { name = libpipewire-module-access }
    { name = libpipewire-module-protocol-pulse
      args = { server.address = [ "unix:$RUN/native" ] } }
]
stream.properties = {
    adapter.auto-port-config = { mode = dsp }
}
context.objects = [
    { factory = spa-node-factory
      args = { factory.name = support.node.driver node.name = Dummy-Driver priority.driver = 20000 } }
    { factory = adapter
      args = { factory.name = support.null-audio-sink node.name = cz_null node.description = cz_null
               media.class = Audio/Sink audio.position = [ MONO ] audio.rate = 16000
               object.linger = true } }
]
EOF

export PIPEWIRE_RUNTIME_DIR=$RUN XDG_RUNTIME_DIR=$RUN
"$PW_BIN" -c "$CONF" > "$DIR/pipewire.log" 2>&1 &
PW_PID=$!
i=0
while [ ! -S "$RUN/native" ] && [ $i -lt 100 ]; do
  sleep 0.05
  i=$((i + 1))
done

# The session manager's job, reduced to this test.
"$BIN/pw-cli" set-param cz_null PortConfig '{ "direction": "Input", "mode": "dsp", "monitor": true, "control": false,
  "format": { "mediaType": "audio", "mediaSubtype": "raw", "format": "F32P", "rate": 16000, "channels": 1,
              "position": [ "MONO" ] } }' > /dev/null 2>&1
link_loop() {
  while kill -0 "$PW_PID" 2>/dev/null; do
    "$BIN/pw-link" -o -I > "$RUN/out.txt" 2>/dev/null
    "$BIN/pw-link" -i -I > "$RUN/in.txt" 2>/dev/null
    sink_in=$(grep ' cz_null:playback_' "$RUN/in.txt" | awk '{print $1}' | head -n 1)
    monitor=$(grep ' cz_null:monitor_' "$RUN/out.txt" | awk '{print $1}' | head -n 1)
    if [ -n "$sink_in" ] && [ -n "$monitor" ]; then
      for p in $(grep -v ' cz_null:' "$RUN/out.txt" | awk '{print $1}'); do
        "$BIN/pw-link" "$p" "$sink_in" > /dev/null 2>&1
      done
      for p in $(grep -v ' cz_null:' "$RUN/in.txt" | awk '{print $1}'); do
        "$BIN/pw-link" "$monitor" "$p" > /dev/null 2>&1
      done
    fi
    sleep 0.05
  done
}
link_loop &
LINK_PID=$!

CZ_TEST_PULSE_SERVER=unix:$RUN/native CZ_TEST_PULSE_SINK=cz_null "$@"
RC=$?
kill "$LINK_PID" "$PW_PID" 2>/dev/null
wait 2>/dev/null
exit $RC
