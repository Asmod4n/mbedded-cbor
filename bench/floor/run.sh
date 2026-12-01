#!/bin/bash
# One experiment of the floor bench: one kind of work (heads or skip) with one compiler and one set of arms.
# The sets "final_small" and "final_large" compare cbor::item_size of this tree (core) with cbor::item_size of
# commit a3b58014 (step_1b), the read core before the work on its speed, with cbor::item_size of commit 200bd3b0
# (before), the last commit before the read core, and with the readers of floor.cpp. The two older arms are
# built fresh from their commits in this run. Each of the two sets holds a part of the messages, because a
# process writes a cold buffer of two level three caches for each message and all messages in one experiment
# leave too few rounds in five minutes. The sets "widths" and "calls" compare open forms of the read core: each
# arm form_<name> is cbor::item_size of a copy of include/ in the directory of the run with
# bench/floor/forms/<name>.patch applied, and the tree holds none of these forms. The first line of a patch
# says what its form is. Each set holds the A/A pair core and core_again.
# Holds /tmp/claude-0/bench.lock from the first build to the last run. Reads the gate from vmstat 1 and
# ps --sort=-pcpu, never from the load average. Builds each arm of floor.cpp as its own binary in the container
# localhost/compiler, runs the check of each arm, runs each arm twice in each round as the user nobody on all cpus but one, and
# writes one file bench/results/floor-<kind>-<compiler>-<set>-<UTC time>.json. The experiment ends within
# EXPERIMENT_SECONDS.
# usage: run.sh <heads|skip> <g++-16|clang++-23> <final_small|final_large|widths|calls>
set -eu -o pipefail
operation=${1:?usage: run.sh <heads|skip> <g++-16|clang++-23> <final_small|final_large|widths|calls>}
compiler=${2:?usage: run.sh <heads|skip> <g++-16|clang++-23> <final_small|final_large|widths|calls>}
arm_set=${3:?usage: run.sh <heads|skip> <g++-16|clang++-23> <final_small|final_large|widths|calls>}
final_arms="before step_1b core core_again hand hand_wide hand_checked"
case $arm_set in
final_small) arms=$final_arms; inputs="bytes01|bytes08|bytes16|cwt|deep|senml|tweet" ;;
final_large) arms=$final_arms; inputs="floats|floats64|ints|records|strings|twitter" ;;
widths)
	arms="core core_again hand hand_checked form_comparisons form_one_byte form_one_and_eight form_low_bits"
	inputs="senml|tweet|deep|records|ints|strings|floats" ;;
calls)
	arms="core core_again hand hand_checked form_inline form_not_constexpr"
	inputs="bytes01|bytes08|bytes16|cwt|deep|senml|tweet|records|ints|strings" ;;
*) echo "the set of arms is final_small, final_large, widths or calls" >&2; exit 2 ;;
esac
BEFORE_COMMIT=200bd3b0
STEP_1B_COMMIT=a3b58014
case $operation in heads | skip) ;; *) echo "the kind of work is heads or skip" >&2; exit 2 ;; esac
case $compiler in g++-16 | clang++-23) ;; *) echo "the compiler is g++-16 or clang++-23" >&2; exit 2 ;; esac

EXPERIMENT_SECONDS=300
SECONDS_AFTER_THE_RUNS=40
GATE_SECONDS=5
GATE_MOST_BUSY_PERCENT=10
GATE_TOP_PROCESSES=7
STEAL_LIMIT_PERCENT=3
ROUNDS=${FLOOR_ROUNDS:-8}
LEAST_ROUNDS=7
MOST_ATTEMPTS=12
SAMPLES=30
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
name=floor-$operation-$compiler-$arm_set
run=/tmp/claude-0/floor-bench/$name-$stamp
mkdir -p "$run/before" "$run/step_1b" "$run/forms"
chmod 777 "$run"
git -C "$repo" archive "$BEFORE_COMMIT" include | tar -x -C "$run/before"
git -C "$repo" archive "$STEP_1B_COMMIT" include | tar -x -C "$run/step_1b"
for arm in $arms; do
	case $arm in
	form_*)
		form=${arm#form_}
		mkdir "$run/forms/$form"
		cp -r "$repo/include" "$run/forms/$form/include"
		patch -s -d "$run/forms/$form" -p1 < "$here/forms/$form.patch"
		head -n 1 "$here/forms/$form.patch" > "$run/forms/$form/what"
		;;
	esac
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
		--cpus=$(($(nproc) - 1)) -v "$run":/run-dir -v "$repo/include":/include:ro -v "$here":/floor:ro \
		-v "$repo/bench/docs":/docs:ro -v "$repo/cmake":/cmake:ro \
		-e ARMS="$arms" -e INPUTS="$inputs" -e FLOOR_HUGE_PAGES="${FLOOR_HUGE_PAGES:-0}" \
		-e OPERATION="$operation" -e COMPILER="$compiler" -e ROUNDS="$ROUNDS" -e LEAST_ROUNDS="$LEAST_ROUNDS" \
		-e MOST_ATTEMPTS="$MOST_ATTEMPTS" -e STEAL_LIMIT_PERCENT="$STEAL_LIMIT_PERCENT" -e RUN_SECONDS="$3" \
		-e FLOOR_SAMPLES="$SAMPLES" -e FLOOR_LEVEL_THREE_BYTES="$level_three_bytes" -e GLIBC_TUNABLES="$tunables" \
		"$image" bash /floor/measure.sh "$step"
}

level_three=$(cat /sys/devices/system/cpu/cpu0/cache/index3/size)
level_three_bytes=$((${level_three%K} * BYTES_PER_KIBIBYTE))
commit=$(git -C "$repo" rev-parse HEAD)
[ -z "$(git -C "$repo" status --porcelain -- bench/floor bench/docs include cmake)" ] || commit="$commit-dirty"

gate "$run/gate-before-build"
in_container build $((EXPERIMENT_SECONDS - (SECONDS - started))) 0
build_ended=$SECONDS
gate "$run/gate-before-runs"
left=$((EXPERIMENT_SECONDS - (SECONDS - started) - SECONDS_AFTER_THE_RUNS))
in_container measure $((left + SECONDS_AFTER_THE_RUNS / 2)) "$left"
runs_ended=$SECONDS

{
	echo "name=$name"
	echo "time=$stamp"
	echo "operation=$operation"
	echo "arms=$arms"
	echo "inputs=$inputs"
	echo "before_commit=$(git -C "$repo" rev-parse "$BEFORE_COMMIT")"
	echo "step_1b_commit=$(git -C "$repo" rev-parse "$STEP_1B_COMMIT")"
	echo "huge_pages_asked=${FLOOR_HUGE_PAGES:-0}"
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
	echo "rounds_asked=$ROUNDS"
	echo "least_rounds=$LEAST_ROUNDS"
	echo "steal_limit_percent=$STEAL_LIMIT_PERCENT"
	echo "build_seconds=$((build_ended - started))"
	echo "run_seconds=$((runs_ended - build_ended))"
	echo "started_epoch=$started_epoch"
	echo "experiment_seconds_limit=$EXPERIMENT_SECONDS"
} > "$run/host"

result=$repo/bench/results/$name-$stamp.json
python3 -I "$here/summarize.py" "$run" "$repo/bench/docs" "$result"
echo "experiment: $((SECONDS - started)) s of at most $EXPERIMENT_SECONDS s"
echo "run directory: $run"
echo "result: $result"
