#!/bin/bash
# The part of bench/floor/run.sh that runs in the container, as the user nobody.
# "build" makes one binary for each arm of floor.cpp, at most four at a time, runs the check of each arm and records
# what the binaries are. "measure" runs every binary twice in each round, once in a pass through the arms and once in
# the pass back, and the round that follows starts from the other end. It keeps a round whose steal is under
# STEAL_LIMIT_PERCENT of its cpu time.
# usage: measure.sh <build|measure>, with OPERATION, COMPILER, ROUNDS, LEAST_ROUNDS, MOST_ATTEMPTS, RUN_SECONDS,
# FLOOR_SAMPLES, FLOOR_LEVEL_THREE_BYTES and GLIBC_TUNABLES in the environment.
set -u
. /cmake/warnings.sh
out=/run-dir
arms=$ARMS
builds_at_a_time=4
flags="-std=c++26 -O2 -march=x86-64-v4 -DNDEBUG -falign-functions=64 -falign-loops=64 -fPIE -pie"
export FLOOR_DOCS=/docs

define_of() {
	case $1 in
	before | step_1b | core | core_again | form_*) echo -DARM_LIBRARY ;;
	hand) echo -DARM_HAND ;;
	hand_wide) echo -DARM_HAND_WIDE ;;
	hand_checked) echo -DARM_HAND_CHECKED ;;
	tinycbor) echo -DARM_TINYCBOR ;;
	esac
}

build_arm() {
	local arm=$1 library="" include=/include
	[ "$arm" = tinycbor ] && library=-ltinycbor
	[ "$arm" = before ] && include=/run-dir/before/include
	[ "$arm" = step_1b ] && include=/run-dir/step_1b/include
	case $arm in form_*) include=/run-dir/forms/${arm#form_}/include ;; esac
	"$COMPILER" $flags $(warnings_for "$COMPILER") $(define_of "$arm") -DARM_NAME="\"$arm\"" -I"$include" \
		/floor/floor.cpp $library -lbenchmark -lpthread -o "$out/bin/$arm" 2> "$out/log/build.$arm"
}

build() {
	local arm running=0 failed=0
	mkdir -p "$out/bin" "$out/log" "$out/asm" "$out/context"
	for arm in $arms; do
		if [ "$running" -ge "$builds_at_a_time" ]; then
			wait -n || failed=1
			running=$((running - 1))
		fi
		build_arm "$arm" &
		running=$((running + 1))
	done
	while [ "$running" -gt 0 ]; do
		wait -n || failed=1
		running=$((running - 1))
	done
	if [ "$failed" != 0 ]; then
		echo "a build failed:" >&2
		cat "$out"/log/build.* >&2
		exit 1
	fi
	for arm in $arms; do
		FLOOR_MODE=check "$out/bin/$arm" > "$out/check.$arm" || { echo "the check of $arm failed" >&2; cat "$out/check.$arm" >&2; exit 1; }
		objdump -d -C --no-show-raw-insn "$out/bin/$arm" |
			awk '/^[0-9a-f]+ <.*(read_every_head|skip_every_item|skip_item|cbor_value_advance|not_inlined|read_head_near_end)/,/^$/' > "$out/asm/$arm.txt"
		{
			echo "binary $arm"
			readelf -h "$out/bin/$arm" | grep 'Type:' | tr -s ' '
			readelf -p .comment "$out/bin/$arm" | grep -v '^$' | tr -s ' '
			ldd "$out/bin/$arm" | tr -s ' \t' ' '
		} > "$out/context/binary.$arm" 2>&1
	done
	"$COMPILER" --version | head -n 1 > "$out/context/compiler"
	echo "$flags $(warnings_for "$COMPILER" | tr '\n' ' ')" > "$out/context/flags"
	echo | "$COMPILER" -march=x86-64-v4 -dM -E -x c++ - | grep -E '__(AVX|AVX2|AVX512[A-Z]+|BMI2?|MOVBE|LZCNT|FMA|SSE4_2|POPCNT)__ ' |
		sort | tr '\n' ' ' > "$out/context/instruction_set"
	dpkg-query -W -f '${Package} ${Version}\n' libc6 libstdc++6 libbenchmark1.9.1 libtinycbor0 g++-16 clang-23 \
		> "$out/context/packages" 2>&1
	ldd --version | head -n 1 > "$out/context/libc"
	id > "$out/context/user"
}

read_cpu_time() {
	local user nice system idle iowait irq softirq stolen rest
	read -r _ user nice system idle iowait irq softirq stolen rest < /proc/stat
	echo "$stolen $((user + nice + system + idle + iowait + irq + softirq + stolen))"
}

measure() {
	local kept=0 attempt=0 arm pass forward backward order s0 t0 s1 t1 steal verdict started=$SECONDS runner=""
	[ "$(id -u)" != 0 ] || { echo "the bench never runs as root" >&2; exit 2; }
	if [ "$(nice -n -10 nice 2> "$out/log/nice")" = -10 ]; then
		runner="nice -n -10"
		echo "nice -10 granted" > "$out/context/priority"
	else
		echo "nice 0 (nice -10 refused: $(tr '\n' ' ' < "$out/log/nice"))" > "$out/context/priority"
	fi
	chrt -p $$ > "$out/context/scheduling_policy" 2>&1
	: > "$out/rounds"
	while [ "$kept" -lt "$ROUNDS" ] && [ "$attempt" -lt "$MOST_ATTEMPTS" ]; do
		if [ "$kept" -ge "$LEAST_ROUNDS" ] && [ $((SECONDS - started)) -ge "$RUN_SECONDS" ]; then
			break
		fi
		attempt=$((attempt + 1))
		forward=$arms
		backward=$(echo $arms | tr ' ' '\n' | tac | tr '\n' ' ')
		[ $((attempt % 2)) = 1 ] || { forward=$backward; backward=$arms; }
		mkdir -p "$out/attempt$attempt"
		read -r s0 t0 < <(read_cpu_time)
		pass=0
		for order in "$forward" "$backward"; do
			pass=$((pass + 1))
			for arm in $order; do
				$runner "$out/bin/$arm" --benchmark_filter="^$OPERATION/($INPUTS)/" --benchmark_out_format=json \
					--benchmark_out="$out/attempt$attempt/$arm.$pass.json" > "$out/attempt$attempt/$arm.$pass.txt" 2>&1 ||
					{ echo "the run of $arm failed in attempt $attempt" >&2; tail -n 5 "$out/attempt$attempt/$arm.$pass.txt" >&2; exit 1; }
			done
		done
		read -r s1 t1 < <(read_cpu_time)
		[ "$t1" -gt "$t0" ] || { echo "no cpu time passed in attempt $attempt" >&2; exit 1; }
		steal=$(awk -v s="$((s1 - s0))" -v t="$((t1 - t0))" 'BEGIN { printf "%.3f", 100 * s / t }')
		if [ $((100 * (s1 - s0))) -lt $((STEAL_LIMIT_PERCENT * (t1 - t0))) ]; then
			kept=$((kept + 1))
			verdict=kept
		else
			verdict=discarded
		fi
		echo "$attempt $verdict $steal $((SECONDS - started)) $forward" >> "$out/rounds"
		echo "attempt $attempt: steal $steal %, $verdict ($kept of $ROUNDS rounds), $((SECONDS - started)) s"
	done
}

"$1"
