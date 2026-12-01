#!/bin/bash
# The part of bench/ported/run.sh that runs in the container, as the user nobody.
# "build" makes the binaries of ported.cpp, at most BUILDS_AT_A_TIME at a time: one for each arm and, where the group
# reads carsales, the programs that write the carsales messages. An arm whose include directory comes from a commit
# reads the messages that the library of that commit wrote, and the arms of FlatBuffers read the FlatBuffers message.
# Where the binary of such an arm does not build, each row is built as a binary of its own, and a row that still
# does not build is recorded with its error. It runs the check of each arm, compares the values of the checks, and
# records what the binaries are. "measure" runs every binary PASSES times in each round, each time as a process of
# its own: a pass through the arms, then the pass back, and so on. The round that follows starts from the other end.
# It keeps a round whose steal is under STEAL_LIMIT_PERCENT of its cpu time.
# usage: measure.sh <build|measure>, with GROUP, NEEDS_CARSALES, COMPILER, ARMS, ARMS_OF_COMMITS, ARMS_OF_FLATBUFFERS,
# ROWS, BUILDS_AT_A_TIME, ROUNDS, PASSES, LEAST_ROUNDS, MOST_ATTEMPTS, RUN_SECONDS, PORTED_SAMPLES,
# PORTED_LEVEL_THREE_BYTES and GLIBC_TUNABLES in the environment.
set -u
. /cmake/warnings.sh
out=/run-dir
arms=$ARMS
flags="-O2 -march=x86-64-v4 -DNDEBUG -falign-functions=64 -falign-loops=64 -fPIE -pie"
export PORTED_DOCS=/docs

std_of() {
	case $1 in
	g++*) echo "-std=c++26 -freflection" ;;
	*) echo "-std=c++23" ;;
	esac
}

upper() {
	echo "$1" | tr '[:lower:]' '[:upper:]'
}

is_one_of() {
	local word=$1 each
	shift
	for each in "$@"; do
		[ "$each" = "$word" ] && return 0
	done
	return 1
}

include_of() {
	if is_one_of "$1" $ARMS_OF_COMMITS before; then echo "/run-dir/$1/include"; else echo /include; fi
}

made_of() {
	if is_one_of "$1" $ARMS_OF_COMMITS; then
		echo "$out/made.$1"
	elif is_one_of "$1" $ARMS_OF_FLATBUFFERS; then
		echo "$out/made.flatbuffers"
	else
		echo "$out/made"
	fi
}

define_of() {
	if is_one_of "$1" $ARMS_OF_FLATBUFFERS; then
		echo "-DGROUP_SCHEMA_FLATBUFFERS"
		[ "$1" = flatbuffers_verifier ] && echo "-DFLATBUFFERS_VERIFIER"
	else
		echo "-DGROUP_$(upper "$GROUP")"
	fi
}

compile() {
	local name=$1 include=$2
	shift 2
	"$COMPILER" $(std_of "$COMPILER") $flags $(warnings_for "$COMPILER") "$@" -I"$include" -isystem "$out/flatbuffers" \
		/ported/ported.cpp -lbenchmark -lpthread -o "$out/bin/$name" 2> "$out/log/build.$name"
}

build_one() {
	local kind=$1 arm=$2 row=${3:-}
	case $kind in
	make) compile make "$(include_of "$arm")" -DGROUP_MAKE ;;
	make_of_commit) compile "make.$arm" "$(include_of "$arm")" -DGROUP_MAKE -DMAKE_ONLY_PACKED ;;
	make_of_flatbuffers) compile make.flatbuffers /include -DGROUP_MAKE -DMAKE_FLATBUFFERS ;;
	arm) compile "$arm" "$(include_of "$arm")" $(define_of "$arm") ;;
	row) compile "$arm.$row" "$(include_of "$arm")" $(define_of "$arm") "-DONLY_ROW_$(upper "$row")" ;;
	esac
}

build_each() {
	local job running=0
	while read -r job; do
		if [ "$running" = "$BUILDS_AT_A_TIME" ]; then
			wait -n
			running=$((running - 1))
		fi
		build_one $job &
		running=$((running + 1))
	done
	wait
}

first_error_of() {
	grep -m 1 -E 'error' "$1" | cut -c 1-400
}

is_required() {
	is_one_of "$1" before core core_again
}

refuse_rows() {
	local arm=$1 reason=$2 row
	for row in $ROWS; do
		echo "$reason" > "$out/errors/$arm.$row"
	done
	: > "$out/bin/$arm.binaries"
}

build() {
	local arm row binary made kept line name value
	mkdir -p "$out/bin" "$out/log" "$out/context" "$out/errors" "$out/flatbuffers" "$out/made"
	if [ -n "$ARMS_OF_FLATBUFFERS" ]; then
		flatc --cpp -o "$out/flatbuffers" /carsales.fbs || { echo "flatc failed" >&2; exit 1; }
	fi
	{
		[ "$NEEDS_CARSALES" = 1 ] && echo "make core"
		for arm in $ARMS_OF_COMMITS; do echo "make_of_commit $arm"; done
		[ -n "$ARMS_OF_FLATBUFFERS" ] && echo "make_of_flatbuffers flatbuffers"
		for arm in $arms; do echo "arm $arm"; done
	} > "$out/builds"
	build_each < "$out/builds"
	for arm in $arms; do
		[ -x "$out/bin/$arm" ] && continue
		for row in $ROWS; do echo "row $arm $row"; done
	done > "$out/builds_of_rows"
	build_each < "$out/builds_of_rows"
	if [ "$NEEDS_CARSALES" = 1 ]; then
		"$out/bin/make" /cars.json "$out/made" > "$out/made.txt" || { echo "the carsales messages were not made" >&2; exit 1; }
	fi
	for arm in $arms; do
		made=$(made_of "$arm")
		: > "$out/bin/$arm.binaries"
		: > "$out/check.$arm"
		if [ -x "$out/bin/$arm" ]; then
			echo "$arm" > "$out/bin/$arm.binaries"
		else
			if is_required "$arm" || [ -z "$ROWS" ]; then
				echo "the build of $arm failed:" >&2
				head -n 30 "$out/log/build.$arm" >&2
				exit 1
			fi
			for row in $ROWS; do
				if [ -x "$out/bin/$arm.$row" ]; then
					echo "$arm.$row" >> "$out/bin/$arm.binaries"
				else
					echo "the row does not build: $(first_error_of "$out/log/build.$arm.$row")" > "$out/errors/$arm.$row"
				fi
			done
		fi
		if [ "$made" != "$out/made" ] && [ ! -e "$made/made.txt" ]; then
			mkdir -p "$made"
			name=make.$arm
			is_one_of "$arm" $ARMS_OF_FLATBUFFERS && name=make.flatbuffers
			if [ ! -x "$out/bin/$name" ]; then
				refuse_rows "$arm" "the program that writes the message does not build: $(first_error_of "$out/log/build.$name")"
				continue
			fi
			"$out/bin/$name" /cars.json "$made" > "$made/made.txt" 2> "$out/log/made.$arm" ||
				{ refuse_rows "$arm" "the program that writes the message failed"; continue; }
		fi
		kept=""
		for binary in $(cat "$out/bin/$arm.binaries"); do
			if PORTED_MADE=$made PORTED_MODE=check "$out/bin/$binary" > "$out/check.$binary.part" 2> "$out/log/check.$binary"; then
				cat "$out/check.$binary.part" >> "$out/check.$arm"
				kept="$kept $binary"
			elif is_required "$arm"; then
				echo "the check of $arm failed" >&2
				cat "$out/check.$binary.part" "$out/log/check.$binary" >&2
				exit 1
			else
				for row in ${binary#"$arm".} $([ "$binary" = "$arm" ] && echo "$ROWS"); do
					is_one_of "$row" $ROWS && echo "the check of the call failed: $(tail -n 1 "$out/log/check.$binary" | cut -c 1-400)" > "$out/errors/$arm.$row"
				done
			fi
		done
		echo $kept | tr ' ' '\n' > "$out/bin/$arm.binaries"
		{
			echo "binary $arm"
			for binary in $kept; do
				readelf -h "$out/bin/$binary" | grep 'Type:' | tr -s ' '
				readelf -p .comment "$out/bin/$binary" | grep -v '^$' | tr -s ' '
				ldd "$out/bin/$binary" | tr -s ' \t' ' '
			done
		} > "$out/context/binary.$arm" 2>&1
	done
	for arm in $arms; do
		while read -r _ name _ value; do
			[ "$(grep -F "check $name " "$out/check.core" | cut -d ' ' -f 4)" = "$value" ] && continue
			echo "the check of $arm gives another value for $name than the check of core" >&2
			exit 1
		done < "$out/check.$arm"
	done
	if ! is_one_of before $ARMS_OF_COMMITS; then
		cmp "$out/check.before" "$out/check.core" || { echo "the check of core differs from the check of before" >&2; exit 1; }
	fi
	cmp "$out/check.core" "$out/check.core_again" || { echo "the check of core_again differs from the check of core" >&2; exit 1; }
	cat "$out/check.core"
	"$COMPILER" --version | head -n 1 > "$out/context/compiler"
	echo "$(std_of "$COMPILER") $flags $(warnings_for "$COMPILER" | tr '\n' ' ')" > "$out/context/flags"
	echo | "$COMPILER" -march=x86-64-v4 -dM -E -x c++ - | grep -E '__(AVX|AVX2|AVX512[A-Z]+|BMI2?|MOVBE|LZCNT|FMA|SSE4_2|POPCNT)__ ' |
		sort | tr '\n' ' ' > "$out/context/instruction_set"
	dpkg-query -W -f '${Package} ${Version}\n' libc6 libstdc++6 libbenchmark1.9.1 g++-16 clang-23 nlohmann-json3-dev \
		libflatbuffers-dev flatbuffers-compiler > "$out/context/packages" 2>&1
	ldd --version | head -n 1 > "$out/context/libc"
	id > "$out/context/user"
}

read_cpu_time() {
	local user nice system idle iowait irq softirq stolen rest
	read -r _ user nice system idle iowait irq softirq stolen rest < /proc/stat
	echo "$stolen $((user + nice + system + idle + iowait + irq + softirq + stolen))"
}

measure() {
	local kept=0 attempt=0 arm binary pass forward backward order s0 t0 s1 t1 steal verdict started=$SECONDS runner=""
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
				for binary in $(cat "$out/bin/$arm.binaries"); do
					PORTED_MADE=$(made_of "$arm") $runner "$out/bin/$binary" --benchmark_out_format=json \
						--benchmark_out="$out/attempt$attempt/$binary.$pass.json" > "$out/attempt$attempt/$binary.$pass.txt" 2>&1 ||
						{ echo "the run of $binary failed in attempt $attempt" >&2; tail -n 5 "$out/attempt$attempt/$binary.$pass.txt" >&2; exit 1; }
				done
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
