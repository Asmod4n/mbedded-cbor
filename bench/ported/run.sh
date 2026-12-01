#!/bin/bash
# One experiment of the ported bench: the rows of one group of bench/ported/ported.cpp with one compiler.
# The arms: "before" is include/ of commit 200bd3b0, the last commit before the read core, taken from git archive
# in this run; "core" is include/ of this tree; "core_again" is the same source and flags as core, built a second
# time (the A/A arm). Each arm is its own binary.
# The group schema has more arms. "at_482a8f79", "at_4dddfaf6" and "at_a0df0b9c" are include/ of these commits, each
# from git archive: the commit of the README that compares one field with FlatBuffers, the last commit that returned
# std::expected from the reads of schema, and the last commit that returned cbor::result from them. In this group
# each arm of a commit, "before" too, reads the message that the library of its commit wrote. "flatbuffers" and
# "flatbuffers_verifier" read the FlatBuffers message of the same data, without and with the Verifier.
# Holds /tmp/claude-0/bench.lock from the first build to the last run. Reads the gate from vmstat 1 and
# ps --sort=-pcpu, never from the load average. Builds in the container localhost/compiler, compares the check of
# the arms, runs each arm PASSES times in each round as the user nobody on all cpus but one, and writes one file
# bench/results/ported-<group>-<compiler>-<UTC time>.json. The experiment ends within EXPERIMENT_SECONDS.
# usage: run.sh <skip|decode|structs|schema|lazy|path> <g++-16|clang++-23>
set -eu -o pipefail
usage="usage: run.sh <skip|decode|structs|schema|lazy|path> <g++-16|clang++-23>"
group=${1:?$usage}
compiler=${2:?$usage}
sample_bytes=1048576
case $group in
skip | decode) needs_carsales=0 ;;
structs | schema | lazy) needs_carsales=1 ;;
path) needs_carsales=1; sample_bytes=262144 ;;
*) echo "$usage" >&2; exit 2 ;;
esac
case $compiler in g++-16 | clang++-23) ;; *) echo "$usage" >&2; exit 2 ;; esac
arms="before core core_again"
arms_of_commits=""
arms_of_flatbuffers=""
rows=""
BEFORE_COMMIT=200bd3b0
PASSES=6
if [ "$group" = schema ]; then
	arms_of_commits="at_482a8f79 at_4dddfaf6 before at_a0df0b9c"
	arms_of_flatbuffers="flatbuffers flatbuffers_verifier"
	arms="at_482a8f79 at_4dddfaf6 before at_a0df0b9c core core_again $arms_of_flatbuffers"
	rows="schema_decode schema_view_read schema_view_field schema_at_path"
	PASSES=4
fi

EXPERIMENT_SECONDS=300
SECONDS_AFTER_THE_RUNS=30
GATE_SECONDS=5
GATE_MOST_BUSY_PERCENT=10
GATE_TOP_PROCESSES=7
STEAL_LIMIT_PERCENT=3
ROUNDS=${PORTED_ROUNDS:-8}
LEAST_ROUNDS=7
MOST_ATTEMPTS=12
SAMPLES=10
BYTES_PER_KIBIBYTE=1024
image=localhost/compiler
tunables=glibc.malloc.trim_threshold=1073741824:glibc.malloc.top_pad=268435456:glibc.malloc.mmap_threshold=33554432

started=$SECONDS
started_epoch=$(date +%s)
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd "$here/../.." && pwd)
exec 9< /tmp/claude-0/bench.lock
flock 9
stamp=$(date -u +%Y%m%dT%H%M%SZ)
name=ported-$group-$compiler
run=/tmp/claude-0/ported-bench/$name-$stamp
mkdir -p "$run/before"
chmod 777 "$run"
git -C "$repo" archive "$BEFORE_COMMIT" include | tar -x -C "$run/before"
for arm in $arms_of_commits; do
	[ "$arm" = before ] && continue
	mkdir -p "$run/$arm"
	git -C "$repo" archive "${arm#at_}" include | tar -x -C "$run/$arm"
done

gate() {
	local file=$1 busy
	{
		echo "podman ps:"
		podman ps --format '{{.ID}} {{.Image}} {{.Command}}'
		echo "vmstat 1 $GATE_SECONDS:"
		vmstat 1 "$GATE_SECONDS"
		echo "ps --sort=-pcpu (top $GATE_TOP_PROCESSES):"
		ps -eo pid,user,pcpu,ni,comm --sort=-pcpu | head -n $((GATE_TOP_PROCESSES + 1))
	} > "$file"
	busy=$(awk '/^vmstat/ { v = 1; next } /^ps / { v = 0 } v && $1 ~ /^[0-9]+$/ { n++; if (n > 1) { busy += 100 - $15; rows++ } }
		END { printf "%d", rows ? busy / rows + 0.5 : 100 }' "$file")
	echo "gate: busy $busy % of all cpus, limit $GATE_MOST_BUSY_PERCENT %" >> "$file"
	if [ "$(podman ps -q | wc -l)" != 0 ] || [ "$busy" -gt "$GATE_MOST_BUSY_PERCENT" ]; then
		cat "$file"
		echo "the machine is busy; no run was made" >&2
		exit 3
	fi
}

in_container() {
	local step=$1 limit=$2
	timeout -k 5 "$limit" podman run --rm --network none --user 65534:65534 --cap-add SYS_NICE \
		--cpus=$(($(nproc) - 1)) -v "$run":/run-dir -v "$repo/include":/include:ro -v "$here":/ported:ro \
		-v "$repo/bench/docs":/docs:ro -v "$repo/bench/cars.json":/cars.json:ro -v "$repo/cmake":/cmake:ro \
		-v "$repo/bench/carsales.fbs":/carsales.fbs:ro \
		-e ARMS="$arms" -e ARMS_OF_COMMITS="$arms_of_commits" -e ARMS_OF_FLATBUFFERS="$arms_of_flatbuffers" \
		-e ROWS="$rows" -e BUILDS_AT_A_TIME=$(($(nproc) - 1)) -e GROUP="$group" -e NEEDS_CARSALES="$needs_carsales" \
		-e COMPILER="$compiler" -e ROUNDS="$ROUNDS" -e PASSES="$PASSES" -e LEAST_ROUNDS="$LEAST_ROUNDS" \
		-e MOST_ATTEMPTS="$MOST_ATTEMPTS" -e STEAL_LIMIT_PERCENT="$STEAL_LIMIT_PERCENT" -e RUN_SECONDS="$3" \
		-e PORTED_SAMPLES="$SAMPLES" -e PORTED_SAMPLE_BYTES="$sample_bytes" \
		-e PORTED_LEVEL_THREE_BYTES="$level_three_bytes" -e GLIBC_TUNABLES="$tunables" \
		"$image" bash /ported/measure.sh "$step"
}

level_three=$(cat /sys/devices/system/cpu/cpu0/cache/index3/size)
level_three_bytes=$((${level_three%K} * BYTES_PER_KIBIBYTE))
commit=$(git -C "$repo" rev-parse HEAD)
[ -z "$(git -C "$repo" status --porcelain -- bench/ported bench/docs bench/cars.json bench/carsales.fbs include cmake)" ] || commit="$commit-dirty"

gate "$run/gate-before-build"
in_container build $((EXPERIMENT_SECONDS - (SECONDS - started))) 0
build_ended=$SECONDS
if [ "${PORTED_BUILD_ONLY:-0}" = 1 ]; then
	echo "build and check: $((build_ended - started)) s; run directory: $run"
	exit 0
fi
gate "$run/gate-before-runs"
left=$((EXPERIMENT_SECONDS - (SECONDS - started) - SECONDS_AFTER_THE_RUNS))
in_container measure $((left + SECONDS_AFTER_THE_RUNS / 2)) "$left"
runs_ended=$SECONDS

{
	echo "name=$name"
	echo "time=$stamp"
	echo "group=$group"
	echo "arms=$arms"
	echo "arms_of_commits=$arms_of_commits"
	echo "arms_of_flatbuffers=$arms_of_flatbuffers"
	echo "rows=$rows"
	echo "before_commit=$(git -C "$repo" rev-parse "$BEFORE_COMMIT")"
	echo "transparent_hugepage=$(cat /sys/kernel/mm/transparent_hugepage/enabled)"
	echo "compiler_command=$compiler"
	echo "commit=$commit"
	echo "image=$image $(podman image inspect --format '{{.Id}}' "$image")"
	echo "container=podman $(podman --version | cut -d' ' -f3), network none, user 65534:65534, cap SYS_NICE, --cpus=$(($(nproc) - 1)), not pinned"
	echo "glibc_tunables=$tunables"
	echo "kernel=$(uname -r)"
	echo "scheduler=$([ -r /sys/kernel/sched_ext/state ] && echo "sched_ext $(cat /sys/kernel/sched_ext/state)" || echo "kernel default, no sched_ext state")"
	echo "virtualization=$(systemd-detect-virt 2>&1 | tr '\n' ' ')"
	echo "host_in_container=$([ -e /run/.containerenv ] || [ -e /.dockerenv ] && echo yes || echo no)"
	echo "host_user=$(id -un) $(id -u)"
	echo "cpus=$(nproc)"
	echo "cpu_model=$(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2 | sed 's/^ //')"
	echo "cpu_flags_sha256=$(grep -m1 '^flags' /proc/cpuinfo | cut -d: -f2 | sha256sum | cut -d' ' -f1)"
	echo "level_one_data=$(cat /sys/devices/system/cpu/cpu0/cache/index0/size)"
	echo "level_two=$(cat /sys/devices/system/cpu/cpu0/cache/index2/size)"
	echo "level_three=$level_three"
	echo "level_three_shared_by_cpus=$(cat /sys/devices/system/cpu/cpu0/cache/index3/shared_cpu_list)"
	echo "memory_kibibytes=$(awk '/MemTotal/ { print $2 }' /proc/meminfo)"
	echo "samples=$SAMPLES"
	echo "sample_bytes=$sample_bytes"
	echo "rounds_asked=$ROUNDS"
	echo "passes_of_a_round=$PASSES"
	echo "least_rounds=$LEAST_ROUNDS"
	echo "steal_limit_percent=$STEAL_LIMIT_PERCENT"
	echo "build_seconds=$((build_ended - started))"
	echo "run_seconds=$((runs_ended - build_ended))"
	echo "started_epoch=$started_epoch"
	echo "experiment_seconds_limit=$EXPERIMENT_SECONDS"
} > "$run/host"

result=$repo/bench/results/$name-$stamp.json
python3 -I "$here/summarize.py" "$run" "$result"
echo "experiment: $((SECONDS - started)) s of at most $EXPERIMENT_SECONDS s"
echo "run directory: $run"
echo "result: $result"
