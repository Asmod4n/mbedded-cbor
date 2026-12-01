#!/bin/bash
# Runs one of the two proofs for code outside the core, from the root of the tree.
# "allow_list": clang dumps the AST of unit.cpp, and check.py passes it against ported.txt and allowed.txt. Then
# clang dumps planted.cpp, and check.py must refuse each planted fault of planted.hpp.
# "use_after_move": clang-tidy bugprone-use-after-move passes unit.cpp with the ported headers, and must refuse
# stale.cpp.
# usage: run.sh <allow_list|use_after_move> <clang++ or clang-tidy> <directory for the output>
set -u
proof=${1:?usage: run.sh <allow_list|use_after_move> <tool> <output directory>}
tool=${2:?usage: run.sh <allow_list|use_after_move> <tool> <output directory>}
out=${3:?usage: run.sh <allow_list|use_after_move> <tool> <output directory>}
here=test/allow_list
flags="-std=c++23 -I include -I third_party"
mkdir -p "$out"
case $proof in
allow_list)
	"$tool" $flags -fsyntax-only -Xclang -ast-dump=json -Xclang -ast-dump-filter=cbor $here/unit.cpp \
		> "$out/unit.json" 2> "$out/unit.log" || { cat "$out/unit.log"; exit 1; }
	python3 -I $here/check.py "$out/unit.json" $here/ported.txt $here/allowed.txt || exit 1
	"$tool" $flags -fsyntax-only -Xclang -ast-dump=json -Xclang -ast-dump-filter=cbor $here/planted.cpp \
		> "$out/planted.json" 2> "$out/planted.log" || { cat "$out/planted.log"; exit 1; }
	python3 -I $here/check.py "$out/planted.json" $here/ported_planted.txt /dev/null > "$out/planted.out"
	[ $? = 1 ] || { echo "check.py did not fail on the planted faults"; exit 1; }
	for fault in 'construct.const std::span' 'begin' 'remove_prefix' 'front' 'a subscript' 'operator\[\]' '_Drop' 'a cast of C'; do
		grep -q "FAULT.*$fault" "$out/planted.out" || { echo "check.py did not refuse the planted fault: $fault"; exit 1; }
	done
	echo "check.py refused each planted fault"
	;;
use_after_move)
	checks="-checks=-*,bugprone-use-after-move"
	"$tool" "$checks" '-warnings-as-errors=*' '-header-filter=include/cbor/(decode|encode|item|item_size|lazy|path|query|schema|sequence|sequence_reader|structs)\.hpp' $here/unit.cpp \
		-- $flags > "$out/tidy.out" 2> "$out/tidy.log" || { cat "$out/tidy.out"; exit 1; }
	"$tool" "$checks" '-warnings-as-errors=*' $here/stale.cpp -- $flags > "$out/stale.out" 2> "$out/stale.log"
	[ $? != 0 ] && grep -q "'c' used after it was moved \[bugprone-use-after-move" "$out/stale.out" ||
		{ echo "clang-tidy did not refuse the planted use after a move"; cat "$out/stale.out"; exit 1; }
	echo "clang-tidy passed the ported headers and refused the planted use after a move"
	;;
*)
	echo "the proof is allow_list or use_after_move" >&2
	exit 2
	;;
esac
