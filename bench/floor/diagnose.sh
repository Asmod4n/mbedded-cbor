#!/bin/bash
# One controlled experiment on the row "heads, tweet cold" of the floor bench, whose processes of one binary
# differed by up to 25 % in the runs of 2026-12-01. Builds two arms with g++-16, the reader with no check (hand)
# and cbor::item_size of commit 200bd3b0 (before), and runs the rows of tweet as many processes in four
# settings that alternate: the bench as it is; the cold buffer written message by message, as the runs of that
# day wrote it (FLOOR_FILL); the cold buffer on huge pages (FLOOR_HUGE_PAGES=1); a sample of three times the
# bytes (FLOOR_SAMPLE_BYTES). If the two ways to write the buffer differ, the cause is what the write leaves in
# the caches. Two more arms run in each setting: the reader of hand with the bound checks (hand_checked), and
# the reader of hand that takes the lesser of a string length and the bytes left with no branch (hand_clamped).
# hand_clamped makes no check and reads no byte outside the buffer on a path that the cpu guessed wrong. If it
# is as fast as hand_checked on the cold row and hand is slower, the cost of hand is the reads outside the
# buffer on such paths. If the huge pages take the difference between processes away, the
# cause is the walk of the page tables for the 4 KiB pages of the cold buffer. If the longer sample takes it
# away, the sample was too short. The hot row of each process is the control for the frequency of the cpu.
# Holds /tmp/claude-0/bench.lock and reads the gate as run.sh does. Writes
# bench/results/floor-diagnosis-<UTC time>.json. usage: diagnose.sh
set -eu -o pipefail
EXPERIMENT_SECONDS=300
PROCESSES=${FLOOR_PROCESSES:-20}
GATE_SECONDS=5
GATE_MOST_BUSY_PERCENT=10
SAMPLES=30
LONG_SAMPLE_BYTES=3145728
BYTES_PER_KIBIBYTE=1024
BEFORE_COMMIT=200bd3b0
image=localhost/compiler
tunables=glibc.malloc.trim_threshold=1073741824:glibc.malloc.top_pad=268435456:glibc.malloc.mmap_threshold=33554432
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd "$here/../.." && pwd)
exec 9< /tmp/claude-0/bench.lock
flock 9
stamp=$(date -u +%Y%m%dT%H%M%SZ)
run=/tmp/claude-0/floor-bench/floor-diagnosis-$stamp
mkdir -p "$run/before"
chmod 777 "$run"
git -C "$repo" archive "$BEFORE_COMMIT" include | tar -x -C "$run/before"
{
	podman ps --format '{{.ID}} {{.Image}}'
	vmstat 1 "$GATE_SECONDS"
	ps -eo pid,user,pcpu,ni,comm --sort=-pcpu | head -n 8
} > "$run/gate"
busy=$(awk '$1 ~ /^[0-9]+$/ && NF >= 15 { n++; if (n > 1) { busy += 100 - $15; rows++ } } END { printf "%d", rows ? busy / rows + 0.5 : 100 }' "$run/gate")
if [ "$(podman ps -q | wc -l)" != 0 ] || [ "$busy" -gt "$GATE_MOST_BUSY_PERCENT" ]; then
	cat "$run/gate"
	echo "the machine is busy; no run was made" >&2
	exit 3
fi
level_three=$(cat /sys/devices/system/cpu/cpu0/cache/index3/size)
commit=$(git -C "$repo" rev-parse HEAD)
[ -z "$(git -C "$repo" status --porcelain -- bench/floor bench/docs include cmake)" ] || commit="$commit-dirty"
timeout -k 5 "$EXPERIMENT_SECONDS" podman run --rm --network none --user 65534:65534 --cap-add SYS_NICE \
	--cpus=$(($(nproc) - 1)) -v "$run":/run-dir -v "$here":/floor:ro -v "$repo/bench/docs":/docs:ro \
	-v "$repo/cmake":/cmake:ro -e PROCESSES="$PROCESSES" -e FLOOR_SAMPLES="$SAMPLES" -e GLIBC_TUNABLES="$tunables" \
	-e LONG_SAMPLE_BYTES="$LONG_SAMPLE_BYTES" -e FLOOR_LEVEL_THREE_BYTES=$((${level_three%K} * BYTES_PER_KIBIBYTE)) \
	"$image" bash -c '
set -eu
. /cmake/warnings.sh
flags="-std=c++26 -O2 -march=x86-64-v4 -DNDEBUG -falign-functions=64 -falign-loops=64 -fPIE -pie"
g++-16 $flags $(warnings_for g++-16) -DARM_HAND -DARM_NAME="\"hand\"" /floor/floor.cpp -lbenchmark -lpthread -o /run-dir/hand &
g++-16 $flags $(warnings_for g++-16) -DARM_HAND_CHECKED -DARM_NAME="\"hand_checked\"" /floor/floor.cpp -lbenchmark -lpthread -o /run-dir/hand_checked &
g++-16 $flags $(warnings_for g++-16) -DARM_HAND_CLAMPED -DARM_NAME="\"hand_clamped\"" /floor/floor.cpp -lbenchmark -lpthread -o /run-dir/hand_clamped &
wait -n
wait -n
g++-16 $flags $(warnings_for g++-16) -DARM_LIBRARY -DARM_NAME="\"before\"" -I/run-dir/before/include /floor/floor.cpp \
	-lbenchmark -lpthread -o /run-dir/before.bin &
wait -n
wait -n
g++-16 --version | head -n 1 > /run-dir/compiler
echo "$flags" > /run-dir/flags
export FLOOR_DOCS=/docs
read -r _ u n s i w q sq st0 rest < /proc/stat
t0=$((u + n + s + i + w + q + sq + st0))
for process in $(seq "$PROCESSES"); do
	for setting in as_it_is message_by_message huge_pages long_sample; do
		for arm in hand hand_checked hand_clamped before; do
			binary=/run-dir/$arm
			[ "$arm" = before ] && binary=/run-dir/before.bin
			huge=0
			bytes=""
			fill=""
			[ "$setting" = message_by_message ] && fill=message_by_message
			[ "$setting" = huge_pages ] && huge=1
			[ "$setting" = long_sample ] && bytes=$LONG_SAMPLE_BYTES
			FLOOR_FILL=$fill FLOOR_HUGE_PAGES=$huge FLOOR_SAMPLE_BYTES=$bytes nice -n -10 "$binary" --benchmark_filter="^heads/tweet/" \
				--benchmark_out_format=json --benchmark_out="/run-dir/$setting.$arm.$process.json" \
				> "/run-dir/$setting.$arm.$process.txt" 2>&1
		done
	done
	echo "process $process of $PROCESSES in each setting, $SECONDS s"
done
read -r _ u n s i w q sq st1 rest < /proc/stat
t1=$((u + n + s + i + w + q + sq + st1))
echo "$((st1 - st0)) $((t1 - t0))" > /run-dir/steal
'
result=$repo/bench/results/floor-diagnosis-$stamp.json
python3 -I - "$run" "$result" "$commit" "$stamp" <<'PY'
import glob, json, os, statistics, sys
run, result, commit, stamp = sys.argv[1:5]
QUARTILES = 4
cells = {}
for setting in ("as_it_is", "message_by_message", "huge_pages", "long_sample"):
    for arm in ("hand", "hand_checked", "hand_clamped", "before"):
        for row in ("cold", "hot"):
            medians, huge = [], []
            for f in sorted(glob.glob(os.path.join(run, "%s.%s.*.json" % (setting, arm)))):
                samples = [b for b in json.load(open(f))["benchmarks"]
                           if b.get("run_type") == "iteration" and "/%s/" % row in b["run_name"] + "/"]
                medians.append(round(statistics.median(b["real_time"] / b["messages"] for b in samples), 2))
                huge.append(int(samples[0].get("huge_mebibytes", 0)))
            q = statistics.quantiles(medians, n=QUARTILES)
            cells["%s %s %s" % (setting, arm, row)] = {
                "processes": len(medians), "median_of_the_process_medians_ns_per_message": statistics.median(medians),
                "least": min(medians), "greatest": max(medians),
                "greatest_above_least_percent": round(100.0 * (max(medians) - min(medians)) / min(medians), 1),
                "spread_of_the_process_medians_percent": round(100.0 * (q[-1] - q[0]) / statistics.median(medians), 1),
                "huge_mebibytes_of_a_process": sorted(set(huge)),
                "median_ns_per_message_of_each_process": medians}
stolen, total = map(int, open(os.path.join(run, "steal")).read().split())
json.dump({
    "name": "floor-diagnosis", "time": stamp, "commit": commit,
    "bench": ["bench/floor/floor.cpp", "bench/floor/diagnose.sh"],
    "what": "the rows cold and hot of heads on bench/docs/tweet.cbor (2176 bytes), for the reader with no check of "
            "floor.cpp (hand), for that reader with the bound checks (hand_checked), for that reader with a string "
            "length that is clamped to the bytes left with no branch (hand_clamped) and for cbor::item_size of "
            "commit 200bd3b0 (before); each process gives the median of "
            "its 30 samples, in ns per message",
    "how": "g++-16; four settings alternate, process after process: as_it_is (a sample reads 1 MiB of copies, the "
           "cold buffer of two level three caches lies on pages of 4 KiB and is written by copies that double "
           "it), message_by_message (the buffer is written one message after the other), huge_pages (madvise MADV_HUGEPAGE on the "
           "cold buffer before it is written), long_sample (a sample reads 3 MiB). The spread is the interquartile "
           "range of the process medians in percent of their median.",
    "flags": open(os.path.join(run, "flags")).read().strip(), "compiler": open(os.path.join(run, "compiler")).read().strip(),
    "kernel": os.uname().release, "transparent_hugepage": open("/sys/kernel/mm/transparent_hugepage/enabled").read().strip(),
    "steal_percent_of_cpu_time": round(100.0 * stolen / total, 3),
    "gate": open(os.path.join(run, "gate")).read().splitlines(), "cells": cells,
}, open(result, "w"), indent=1)
for name, c in cells.items():
    print("%-28s median %7.1f ns  least %7.1f  greatest %7.1f (+%5.1f %%)  spread %5.1f %%  huge MiB %s" % (
        name, c["median_of_the_process_medians_ns_per_message"], c["least"], c["greatest"],
        c["greatest_above_least_percent"], c["spread_of_the_process_medians_percent"], c["huge_mebibytes_of_a_process"]))
print("steal %.3f %%; result: %s" % (100.0 * stolen / total, result))
PY
