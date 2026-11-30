#!/bin/bash
# Counts the instructions of one call of each kind of work, for each arm of floor.cpp that links with no shared
# library, on one message. Builds each arm in the container localhost/compiler as a static binary with
# -march=x86-64-v3 and -DCOUNT_ONLY, and runs it under callgrind of the host with the collection switched on only
# inside the function of the kind of work. The count is of that build and not of the timed build: the timed build is
# -march=x86-64-v4, and valgrind runs no AVX-512. TinyCBOR has no static library in the image and gets no count.
# Holds /tmp/claude-0/bench.lock. Writes bench/results/floor-instructions-<compiler>-<UTC time>.json.
# usage: count.sh <g++-16|clang++-23> [input, default records]
set -eu -o pipefail
compiler=${1:?usage: count.sh <g++-16|clang++-23> [input]}
input=${2:-records}
case $compiler in g++-16 | clang++-23) ;; *) echo "the compiler is g++-16 or clang++-23" >&2; exit 2 ;; esac
EXPERIMENT_SECONDS=300
arms="library hand hand_wide hand_checked"
flags="-std=c++26 -O2 -march=x86-64-v3 -DNDEBUG -DCOUNT_ONLY -falign-functions=64 -falign-loops=64 -static"
image=localhost/compiler
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd "$here/../.." && pwd)
exec 9< /tmp/claude-0/bench.lock
flock 9
stamp=$(date -u +%Y%m%dT%H%M%SZ)
run=/tmp/claude-0/floor-bench/floor-instructions-$compiler-$stamp
mkdir -p "$run"
chmod 777 "$run"
commit=$(git -C "$repo" rev-parse HEAD)
[ -z "$(git -C "$repo" status --porcelain -- bench/floor bench/docs include cmake)" ] || commit="$commit-dirty"
timeout -k 5 "$EXPERIMENT_SECONDS" podman run --rm --network none --user 65534:65534 -v "$run":/run-dir \
	-v "$repo/include":/include:ro -v "$here":/floor:ro -v "$repo/cmake":/cmake:ro \
	-e COMPILER="$compiler" -e ARMS="$arms" -e FLAGS="$flags" "$image" bash -c '
set -eu
. /cmake/warnings.sh
for arm in $ARMS; do
	define=ARM_$(echo "$arm" | tr a-z A-Z)
	"$COMPILER" $FLAGS $(warnings_for "$COMPILER") -D"$define" -DARM_NAME="\"$arm\"" -I/include /floor/floor.cpp \
		-o "/run-dir/$arm" &
done
wait
for arm in $ARMS; do [ -x "/run-dir/$arm" ]; done
"$COMPILER" --version | head -n 1 > /run-dir/compiler
'
for arm in $arms; do
	for function in read_every_head skip_every_item; do
		FLOOR_DOCS="$repo/bench/docs" FLOOR_MODE="count:$input" valgrind --tool=callgrind \
			--toggle-collect="*$function*" --callgrind-out-file="$run/$arm.$function.callgrind" \
			"$run/$arm" > "$run/$arm.$function.out" 2> "$run/$arm.$function.log"
	done
done
result=$repo/bench/results/floor-instructions-$compiler-$stamp.json
python3 -I - "$run" "$result" "$commit" "$compiler" "$input" "$flags" "$stamp" "$arms" <<'PY'
import json, os, subprocess, sys
run, result, commit, compiler, name, flags, stamp, arms = sys.argv[1:9]
kinds = {"heads": "read_every_head", "skip": "skip_every_item"}
counts = {}
for arm in arms.split():
    counts[arm] = {}
    for kind, function in kinds.items():
        totals = [line for line in open(os.path.join(run, "%s.%s.callgrind" % (arm, function))) if line.startswith("totals:")]
        counts[arm][kind] = int(totals[0].split()[1])
        counts[arm]["output"] = open(os.path.join(run, "%s.%s.out" % (arm, function))).read().strip()
json.dump({
    "name": "floor-instructions-" + compiler, "time": stamp, "commit": commit,
    "bench": ["bench/floor/floor.cpp", "bench/floor/count.sh"],
    "what": "instructions (Ir of callgrind) of one call of read_every_head (heads) and of one call of skip_every_item "
            "(skip) on the message bench/docs/%s.cbor, with everything that the call calls" % name,
    "how": "each arm is a static binary; callgrind of the host counts only inside the function "
           "(--toggle-collect). The build is -march=x86-64-v3 and static, not the timed build (-march=x86-64-v4, "
           "-fPIE -pie, shared libraries): valgrind runs no AVX-512, and the host does not have the libraries of the "
           "image. A count is not a time. TinyCBOR has no count: the image holds no static library of it. bench/docs "
           "holds no carsales message; records is the message of records that it holds.",
    "flags": flags, "compiler": open(os.path.join(run, "compiler")).read().strip(),
    "valgrind": subprocess.run(["valgrind", "--version"], capture_output=True, text=True).stdout.strip(),
    "kernel": os.uname().release, "input": name, "instructions_of_one_call": counts,
}, open(result, "w"), indent=1)
for arm, c in counts.items():
    print("%-13s heads %10d  skip %10d instructions" % (arm, c["heads"], c["skip"]))
PY
echo "result: $result"
