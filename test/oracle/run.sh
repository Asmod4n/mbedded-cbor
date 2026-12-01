#!/bin/bash
# Builds and runs the oracle of test/oracle in the container localhost/compiler: the library of this tree
# against the library of commit 200bd3b0 over fuzz/corpus and over the test vectors. The new side builds with
# ASan and UBSan, and the old side builds with no sanitizer, as the old code is not what the run checks. No side
# builds with debug information: with it the build and the run do not end in five minutes.
# Keeps its log and its inputs in the directory that it gets. A worktree has no checkout of the submodule
# test-vectors, so the second argument names the directory of the test vectors. The third argument names the
# oracle: "decode" compares item_size, sequence, decode, decode_cycles and parse_edn, and "lazy" compares lazy,
# at_path and sequence_reader. The oracle "lazy" reads one part of the files in a run: the fourth and the fifth
# argument name the part and the count of the parts, so that each run ends within five minutes.
# usage: run.sh <output directory> [directory of the test vectors] [decode|lazy] [part] [parts]
set -eu -o pipefail
out=${1:?usage: run.sh <output directory>}
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd "$here/../.." && pwd)
vectors=${2:-$repo/test-vectors}
case ${3:-decode} in
decode) old=old now=oracle parts="" ;;
lazy) old=lazy_old now=lazy_oracle parts="${4:-0} ${5:-1}" ;;
*) echo "the oracle is decode or lazy" >&2; exit 2 ;;
esac
mkdir -p "$out/old" "$out/vectors"
git -C "$repo" archive 200bd3b0 include | tar -x -C "$out/old"
python3 -I - "$vectors" "$out/vectors" <<'PY'
import json, os, sys
source, out = sys.argv[1:3]
for name in ("appendix_a.json", "fail.json"):
    for index, vector in enumerate(json.load(open(os.path.join(source, name)))):
        open(os.path.join(out, "%s-%04d" % (name, index)), "wb").write(bytes.fromhex(vector["hex"]))
PY
timeout -k 5 280 podman run --rm --network none -e old="$old" -e now="$now" -e parts="$parts" -v "$repo":/src:ro -v "$out":/out \
	localhost/compiler bash -c '
set -eu
cd /src
. cmake/warnings.sh
export WARNINGS_DIR=/src/cmake
flags="-std=c++26 -freflection -O1"
g++-16 $flags -Dcbor=cbor_200bd3b0 -I /out/old/include -I test/oracle -c test/oracle/$old.cpp -o /out/old.o &
g++-16 $flags $(warnings_for g++-16) -fsanitize=address,undefined -fno-sanitize-recover=all -I include -I test/oracle \
	-c test/oracle/$now.cpp -o /out/oracle.o &
wait -n
wait -n
g++-16 -fsanitize=address,undefined /out/oracle.o /out/old.o -o /out/oracle
/out/oracle $parts fuzz/corpus /out/vectors
' 2>&1 | tee "$out/log"
