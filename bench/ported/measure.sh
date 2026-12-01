#!/bin/bash
# The part of bench/ported/run.sh that runs in the container, as the user nobody.
# "build" makes one binary for each arm of ported.cpp and, where the group reads carsales, the program that writes
# the carsales messages, at most four at a time. It runs the check of each arm, compares the checks, and records
# what the binaries are. "measure" runs every binary PASSES times in each round, each time as a process of its own: a pass
# through the arms, then the pass back, and so on. The round that follows starts from the other end. It keeps a round whose steal is under
# STEAL_LIMIT_PERCENT of its cpu time.
# usage: measure.sh <build|measure>, with GROUP, NEEDS_CARSALES, COMPILER, ROUNDS, PASSES, LEAST_ROUNDS, MOST_ATTEMPTS,
# RUN_SECONDS, PORTED_SAMPLES, PORTED_LEVEL_THREE_BYTES and GLIBC_TUNABLES in the environment.
set -u
. /cmake/warnings.sh
out=/run-dir
arms=$ARMS
flags="-O2 -march=x86-64-v4 -DNDEBUG -falign-functions=64 -falign-loops=64 -fPIE -pie"
export PORTED_DOCS=/docs
export PORTED_MADE=$out/made

std_of() {
	case $1 in
	g++*) echo "-std=c++26 -freflection" ;;
	*) echo "-std=c++23" ;;
	esac
}

define_of() {
	echo "-DGROUP_$(echo "$1" | tr '[:lower:]' '[:upper:]')"
}

build_arm() {
	local arm=$1 include=/include define
	define=$(define_of "$GROUP")
	[ "$arm" = before ] && include=/run-dir/before/include
	[ "$arm" = make ] && define=-DGROUP_MAKE
	"$COMPILER" $(std_of "$COMPILER") $flags $(warnings_for "$COMPILER") $define -I"$include" \
		/ported/ported.cpp -lbenchmark -lpthread -o "$out/bin/$arm" 2> "$out/log/build.$arm"
}

build() {
	local arm failed=0 builds=$arms
	mkdir -p "$out/bin" "$out/log" "$out/context"
	[ "$NEEDS_CARSALES" = 1 ] && builds="make $arms"
	for arm in $builds; do
		build_arm "$arm" &
	done
	for arm in $builds; do
		wait -n || failed=1
	done
	if [ "$failed" != 0 ]; then
		echo "a build failed:" >&2
		for arm in $builds; do
			echo "== $arm" >&2
			head -n 30 "$out/log/build.$arm" >&2
		done
		exit 1
	fi
	if [ "$NEEDS_CARSALES" = 1 ]; then
		"$out/bin/make" /cars.json "$out/made" > "$out/made.txt" || { echo "the carsales messages were not made" >&2; exit 1; }
	fi
	for arm in $arms; do
		PORTED_MODE=check "$out/bin/$arm" > "$out/check.$arm" || { echo "the check of $arm failed" >&2; cat "$out/check.$arm" >&2; exit 1; }
		cmp "$out/check.before" "$out/check.$arm" || { echo "the check of $arm differs from the check of before" >&2; exit 1; }
		{
			echo "binary $arm"
			readelf -h "$out/bin/$arm" | grep 'Type:' | tr -s ' '
			readelf -p .comment "$out/bin/$arm" | grep -v '^$' | tr -s ' '
			ldd "$out/bin/$arm" | tr -s ' \t' ' '
		} > "$out/context/binary.$arm" 2>&1
	done
	cat "$out/check.before"
	"$COMPILER" --version | head -n 1 > "$out/context/compiler"
	echo "$(std_of "$COMPILER") $flags $(warnings_for "$COMPILER" | tr '\n' ' ')" > "$out/context/flags"
	echo | "$COMPILER" -march=x86-64-v4 -dM -E -x c++ - | grep -E '__(AVX|AVX2|AVX512[A-Z]+|BMI2?|MOVBE|LZCNT|FMA|SSE4_2|POPCNT)__ ' |
		sort | tr '\n' ' ' > "$out/context/instruction_set"
	dpkg-query -W -f '${Package} ${Version}\n' libc6 libstdc++6 libbenchmark1.9.1 g++-16 clang-23 nlohmann-json3-dev \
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
		if [ "$kept" -ge "$LEAST_ROUNDS" ] && [ $(((SECONDS - started) * (attempt + 1))) -ge $((RUN_SECONDS * attempt)) ]; then
			break
		fi
		attempt=$((attempt + 1))
		forward=$arms
		backward=$(echo $arms | tr ' ' '\n' | tac | tr '\n' ' ')
		[ $((attempt % 2)) = 1 ] || { forward=$backward; backward=$arms; }
		mkdir -p "$out/attempt$attempt"
		read -r s0 t0 < <(read_cpu_time)
		for pass in $(seq "$PASSES"); do
			order=$forward
			[ $((pass % 2)) = 1 ] || order=$backward
			for arm in $order; do
				$runner "$out/bin/$arm" --benchmark_out_format=json \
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
