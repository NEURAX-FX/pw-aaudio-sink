#!/data/data/com.termux/files/usr/bin/bash
set -euo pipefail

runtime=${PW_AAUDIO_RUNTIME:-$PREFIX/tmp/pw-aaudio-runtime}
node_name=${PW_AAUDIO_NODE:-aaudio_output}
format=${PW_AAUDIO_FORMAT:-S16LE}
sample=${PW_AAUDIO_SAMPLE:-$PREFIX/share/sounds/alsa/Front_Center.wav}
play_seconds=${PW_AAUDIO_PLAY_SECONDS:-0}
plays=${PW_AAUDIO_PLAYS:-2}
extra_props=${PW_AAUDIO_EXTRA_PROPS:-}
log_file=${PW_AAUDIO_LOG:-$runtime/pipewire.log}

export XDG_RUNTIME_DIR=$runtime
export PIPEWIRE_RUNTIME_DIR=$runtime
export PIPEWIRE_REMOTE=pipewire-0

open_before=$(rg -c 'AAudio stream opened' "$log_file" 2>/dev/null || true)
open_before=${open_before:-0}
log_start=$(wc -l < "$log_file")

pw-cli create-node adapter "{
  factory.name = api.aaudio.pcm.sink
  library.name = aaudio/libspa-aaudio
  node.name = $node_name
  node.description = \"AAudio Output\"
  media.class = Audio/Sink
  object.linger = true
  node.driver = true
  priority.driver = 250000
  audio.format = $format
  audio.rate = 48000
  audio.channels = 2
  audio.position = [ FL FR ]
  $extra_props
}"

node_id=
for unused in $(seq 1 50); do
	node_id=$(pw-dump | jq -r --arg name "$node_name" \
		'.[] | select(.type == "PipeWire:Interface:Node" and .info.props["node.name"] == $name) | .id')
	[ -n "$node_id" ] && break
	sleep 0.1
done
[ -n "$node_id" ]
trap 'pw-cli destroy "$node_id" >/dev/null 2>&1 || true' EXIT

play_once() {
	pw-play --target "$node_name" "$sample" &
	play_pid=$!
	running=false
	for unused in $(seq 1 50); do
		if pw-dump | jq -e --arg name "$node_name" \
			'any(.[]; .type == "PipeWire:Interface:Node" and .info.props["node.name"] == $name and .info.state == "running")' \
			>/dev/null; then
			running=true
			break
		fi
		if ! kill -0 "$play_pid" 2>/dev/null; then
			break
		fi
		sleep 0.1
	done

	if [ "$running" != true ]; then
		kill "$play_pid" 2>/dev/null || true
		wait "$play_pid" 2>/dev/null || true
		return 1
	fi
	if [ "$play_seconds" -gt 0 ]; then
		sleep "$play_seconds"
		kill -INT "$play_pid" 2>/dev/null || true
		wait "$play_pid" 2>/dev/null || true
	else
		wait "$play_pid"
	fi
}

for unused in $(seq 1 "$plays"); do
	play_once
done

if [ "${PW_AAUDIO_EXPECT_REOPEN:-true}" = true ]; then
	open_after=$(rg -c 'AAudio stream opened' "$log_file" 2>/dev/null || true)
	open_after=${open_after:-0}
	[ $((open_after - open_before)) -ge "$plays" ]
fi

stats=
for unused in $(seq 1 50); do
	run_log=$(tail -n "+$((log_start + 1))" "$log_file")
	stats=$(printf '%s\n' "$run_log" | rg 'AAudio stats:' | tail -n 1 || true)
	[ -n "$stats" ] && break
	sleep 0.1
done
[ -n "$stats" ]
timer_cycles=$(printf '%s\n' "$stats" | rg -o 'timer_cycles=[0-9]+' | cut -d= -f2)
[ "$timer_cycles" -gt 0 ]
printf '%s\n' "$stats" | rg -q 'timer_skipped=0([, ]|$)'
printf '%s\n' "$stats" | rg -q 'timer_invalid=0([, ]|$)'
printf '%s\n' "$stats" | rg -q 'timer_ready_errors=0([, ]|$)'
printf '%s\n' "$stats" | rg -q 'underruns=0([, ]|$)'
printf '%s\n' "$stats" | rg -q 'ring_fill=0([, ]|$)'
printf '%s\n' "$stats" | rg -q 'drain_timeouts=0([, ]|$)'
printf '%s\n' "$stats" | rg -q 'producer_state=0([, ]|$)'
ring_target=$(printf '%s\n' "$stats" | rg -o 'ring_target=[0-9]+' | cut -d= -f2)
ring_start_fill=$(printf '%s\n' "$stats" | rg -o 'ring_start_fill=[0-9]+' | cut -d= -f2)
[ "$ring_target" -gt 0 ]
[ "$ring_start_fill" -ge "$ring_target" ]
graph_xruns=$(printf '%s\n' "$run_log" | rg -c \
	'client missed|graph xrun|xrun state' || true)
graph_xruns=${graph_xruns:-0}
[ "$graph_xruns" -eq 0 ]
aaudio_xruns=$(printf '%s\n' "$run_log" | rg 'AAudio xrun count:' | tail -n 1 | \
	rg -o '[0-9]+$' || true)
aaudio_xruns=${aaudio_xruns:-0}
[ "$aaudio_xruns" -eq 0 ]

pw-cli destroy "$node_id"
trap - EXIT
