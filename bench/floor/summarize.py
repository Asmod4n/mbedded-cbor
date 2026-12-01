# Writes the one result file of a run of bench/floor/run.sh, and prints its table.
# Reads the run directory: the output of Google Benchmark of each arm in each kept round, the check of each arm, the
# rounds, the gates and the context. Computes, for each row, the median and the spread of each arm, the floor (the
# lowest median of the arms with no check), how far each arm is above the floor, the A/A noise and whether the floor
# is valid: no arm with a check is under the floor by more than the A/A noise.
# The A/A noise of a row comes from the processes of the two builds of the arm core, which run the same code. They
# are split into two halves in many ways, and each split gives the difference of the two medians. The noise is the
# difference that 95 of 100 splits stay under. One process of a binary can be about 15 % slower than the next process
# of the same binary, so the one difference between the two builds says too little.
# A run compares four arms with a check against the floor in each of its rows. So that all these comparisons together
# stay under the noise in about 95 of 100 runs of equal arms, the validity of a row takes the largest difference of
# all splits (Bonferroni).
# Reads every head of each message a second time here, from RFC 8949 section 3, and compares the CRC32C.
# usage: python3 -I summarize.py <run directory> <directory of .cbor files> <result file>
import glob
import json
import os
import random
import statistics
import sys
import time

UNCHECKED_ARMS = ("hand", "hand_wide")
AA_ARMS = ("core", "core_again")
ARM_IS = {
    "before": "cbor::item_size of commit 200bd3b0, the last commit before the read core; its include directory "
              "comes from git archive in this run. It does the same call for heads and for skip, and for heads "
              "it gives no argument out.",
    "core": "cbor::item_size of the commit of this run, which reads through core.hpp. The library has no public "
            "call that gives each head, so this arm does the same call for heads and for skip, and for heads it "
            "gives no argument out.",
    "core_again": "the same source and flags as core, built a second time: the A/A arm",
    "form_value": "the loop of cbor::item_size, written in floor.cpp over core.hpp, which gives each head out: "
                  "read_head returns taken<head> by value, an argument size is chosen by comparisons with a load "
                  "of that size, the last heads go through the exact reader near the end, the kind of an error is "
                  "in the failed cursor, every read is inlined. Each other form arm changes one of these.",
    "form_out": "form_value with read_head_into: the head goes out through a reference and the cursor comes back",
    "form_shift": "form_value with one load of eight bytes and a shift that is computed from the additional information",
    "form_table": "form_value with one load of eight bytes, the shift and the size from a table of 32 entries by "
                  "the additional information, and a select with no branch for an immediate argument",
    "form_initial": "form_table with a table of 256 entries by the initial byte",
    "form_padded": "form_value, but an input of at most 16 bytes is copied into a zeroed array of 24 bytes and read "
                   "there with one wide load for each head and no call of the reader near the end",
    "form_budget": "form_value, but a read that fails writes the kind of the error into the budget and gives a "
                   "null cursor",
    "form_noinline": "form_value, but read_head and the take of a string are functions that are not inlined; they "
                     "return taken<head> and taken<bytes>, 32 bytes each, through memory",
    "form_noinline_out": "form_noinline with the out form: read_head_into and skip are not inlined and return a "
                         "cursor of 16 bytes in two registers",
    "hand": "the reader in floor.cpp with no check; one branch for each size of an argument, a load of that size",
    "hand_wide": "the reader in floor.cpp with no check; one load of eight bytes and a shift for an argument of each size",
    "hand_checked": "the reader of hand with the bound checks of a safe reader: bytes left before each head, each "
                    "argument and each string; additional information 28 to 31 refused; the items still to read "
                    "never more than the bytes left",
    "tinycbor": "TinyCBOR, the package libtinycbor of Debian: for skip cbor_value_advance, for heads a walk with "
                "cbor_value_enter_container, cbor_value_leave_container and cbor_value_advance_fixed that reads "
                "each value with its cbor_value_get function",
}
CRC32C_POLYNOMIAL_REFLECTED = 0x82F63B78
BYTE_VALUES = 256
BITS_PER_BYTE = 8
ADDITIONAL_INFORMATION_BITS = 5
ONE_BYTE_ARGUMENT = 24
MAJOR_BYTE_STRING = 2
MAJOR_TEXT_STRING = 3
ARGUMENT_BYTES_IN_DIGEST = 8
QUARTILES = 4
SPLITS_OF_THE_AA_PROCESSES = 2000
SPLITS_UNDER_THE_NOISE_PERCENT = 95
SEED_OF_THE_SPLITS = 1


def crc32c_table():
    table = []
    for value in range(BYTE_VALUES):
        for _ in range(BITS_PER_BYTE):
            value = (value >> 1) ^ CRC32C_POLYNOMIAL_REFLECTED if value & 1 else value >> 1
        table.append(value)
    return table


def heads_of(message, table):
    count, crc, at = 0, 0, 0
    while at < len(message):
        initial = message[at]
        major, information = initial >> ADDITIONAL_INFORMATION_BITS, initial & ((1 << ADDITIONAL_INFORMATION_BITS) - 1)
        at += 1
        argument = information
        if information >= ONE_BYTE_ARGUMENT:
            size = 1 << (information - ONE_BYTE_ARGUMENT)
            argument = int.from_bytes(message[at:at + size], "big")
            at += size
        for byte in bytes([major]) + argument.to_bytes(ARGUMENT_BYTES_IN_DIGEST, "little"):
            crc = table[(crc ^ byte) & (BYTE_VALUES - 1)] ^ (crc >> BITS_PER_BYTE)
        count += 1
        if major in (MAJOR_BYTE_STRING, MAJOR_TEXT_STRING):
            at += argument
    return {"count": count, "crc32c": "%08x" % crc, "size": at}


def read(path):
    return open(path).read().strip() if os.path.exists(path) else ""


def check_of(run, docs, arms_of_the_run):
    table = crc32c_table()
    expected = {os.path.basename(f)[:-len(".cbor")]: heads_of(open(f, "rb").read(), table)
                for f in sorted(glob.glob(os.path.join(docs, "*.cbor")))}
    arms, faults = {}, []
    for arm in arms_of_the_run:
        arms[arm] = {}
        for line in read(os.path.join(run, "check." + arm)).splitlines():
            _, _, name, *fields = line.split()
            got = dict(f.split("=", 1) for f in fields)
            arms[arm][name] = got
            want = expected[name]
            if got["good"] != "read" or int(got["size"]) != want["size"]:
                faults.append("%s %s: the size is not the size of the message" % (arm, name))
            if got["count"] != "none" and (int(got["count"]) != want["count"] or got["crc32c"] != want["crc32c"]):
                faults.append("%s %s: count or CRC32C differ from the reader of summarize.py" % (arm, name))
            if arm not in UNCHECKED_ARMS and got["cut"] != "refused":
                faults.append("%s %s: a cut message was not refused" % (arm, name))
        if set(arms[arm]) != set(expected):
            faults.append("%s: the check does not hold every input" % arm)
    return {"digest": "CRC32C (raw, start 0) over the major type as one byte and the argument as eight bytes, little "
                      "endian, of every head in order; an arm that gives no heads shows none",
            "expected_from_summarize_py": expected, "arms": arms, "faults": faults, "passed": not faults}


def rounds_of(run):
    rounds = []
    for line in read(os.path.join(run, "rounds")).splitlines():
        attempt, verdict, steal, seconds, *order = line.split()
        rounds.append({"attempt": int(attempt), "kept": verdict == "kept", "steal_percent_of_cpu_time": float(steal),
                       "seconds_since_the_first_run": int(seconds), "order_of_the_first_pass": order})
    return rounds


def cells_of(run, rounds, arms_of_the_run):
    cells = {}
    for r in rounds:
        if not r["kept"]:
            continue
        for arm in arms_of_the_run:
            for process in sorted(glob.glob(os.path.join(run, "attempt%d" % r["attempt"], arm + ".*.json"))):
                for b in json.load(open(process))["benchmarks"]:
                    if b.get("run_type") != "iteration":
                        continue
                    _, name, row = b["run_name"].split("/")[:3]
                    cell = cells.setdefault(name, {}).setdefault(row, {}).setdefault(arm, {
                        "ns_per_message": {}, "minor_faults": 0, "major_faults": 0,
                        "huge_mebibytes": int(b.get("huge_mebibytes", 0)),
                        "messages_per_sample": int(b["messages"]), "message_bytes": int(b["message_bytes"])})
                    cell["ns_per_message"].setdefault(process, []).append(round(b["real_time"] / b["messages"], 3))
                    cell["minor_faults"] += int(b["minor_faults"])
                    cell["major_faults"] += int(b["major_faults"])
    return cells


def percent(a, b):
    return round(100.0 * (a - b) / b, 2)


def all_samples(processes):
    return [t for process in processes for t in process]


def aa_noise_percent(processes):
    shuffled, differences, half = list(processes), [], len(processes) // 2
    order = random.Random(SEED_OF_THE_SPLITS)
    for _ in range(SPLITS_OF_THE_AA_PROCESSES):
        order.shuffle(shuffled)
        differences.append(abs(percent(statistics.median(all_samples(shuffled[:half])),
                                       statistics.median(all_samples(shuffled[half:])))))
    differences.sort()
    return differences[len(differences) * SPLITS_UNDER_THE_NOISE_PERCENT // 100 - 1], differences[-1]


def row_of(arms):
    out = {"arms": {}}
    for arm, cell in arms.items():
        processes = list(cell["ns_per_message"].values())
        t = sorted(all_samples(processes))
        q = statistics.quantiles(t, n=QUARTILES)
        out["arms"][arm] = {"samples": len(t), "median_ns_per_message": round(statistics.median(t), 3),
                            "minimum": t[0], "maximum": t[-1], "first_quartile": round(q[0], 3),
                            "third_quartile": round(q[-1], 3),
                            "spread_percent_of_median": round(100.0 * (q[-1] - q[0]) / statistics.median(t), 2),
                            "minor_faults_in_all_samples": cell["minor_faults"],
                            "major_faults_in_all_samples": cell["major_faults"],
                            "huge_mebibytes_of_the_process": cell["huge_mebibytes"],
                            "messages_per_sample": cell["messages_per_sample"], "message_bytes": cell["message_bytes"],
                            "median_of_each_process": [round(statistics.median(p), 3) for p in processes],
                            "ns_per_message_of_each_sample_by_process": processes}
    median = {arm: out["arms"][arm]["median_ns_per_message"] for arm in out["arms"]}
    floor_arm = min(UNCHECKED_ARMS, key=lambda arm: median[arm])
    noise, widest = aa_noise_percent(list(arms[AA_ARMS[0]]["ns_per_message"].values()) +
                                     list(arms[AA_ARMS[1]]["ns_per_message"].values()))
    under = [arm for arm in median if arm not in UNCHECKED_ARMS and percent(median[floor_arm], median[arm]) > widest]
    out.update({"floor_arm": floor_arm, "floor_median_ns_per_message": median[floor_arm],
                "percent_above_the_floor": {arm: percent(median[arm], median[floor_arm]) for arm in median},
                "aa_noise_percent": noise, "aa_noise_of_all_splits_percent": widest,
                "core_again_above_core_percent": percent(median[AA_ARMS[1]], median[AA_ARMS[0]]),
                "checked_arms_under_the_floor_by_more_than_the_noise": under,
                "floor": "VALID" if not under else "NOT VALID"})
    return out


def main():
    run, docs, result = sys.argv[1:4]
    host = dict(line.split("=", 1) for line in read(os.path.join(run, "host")).splitlines())
    rounds = rounds_of(run)
    kept = sum(r["kept"] for r in rounds)
    arms_of_the_run = host["arms"].split()
    check = check_of(run, docs, arms_of_the_run)
    rows = {name: {row: row_of(arms) for row, arms in sorted(by_row.items())}
            for name, by_row in sorted(cells_of(run, rounds, arms_of_the_run).items())}
    not_valid = ["%s %s" % (name, row) for name, by_row in rows.items() for row, r in by_row.items()
                 if r["floor"] != "VALID"]
    reasons = []
    if not_valid:
        reasons.append("a checked arm is under the floor by more than the A/A noise of all splits in: " + ", ".join(not_valid))
    if kept < int(host["least_rounds"]):
        reasons.append("%d rounds were kept, fewer than %s" % (kept, host["least_rounds"]))
    if not check["passed"]:
        reasons.append("the check found faults")
    context = {k: host[k] for k in host if k not in ("name", "time", "operation", "commit")}
    for f in sorted(glob.glob(os.path.join(run, "context", "*"))):
        context[os.path.basename(f)] = read(f).splitlines()
    context.update({"threads": 1, "pinned": False,
                    "gate_before_build": read(os.path.join(run, "gate-before-build")).splitlines(),
                    "gate_before_runs": read(os.path.join(run, "gate-before-runs")).splitlines(),
                    "page_faults": "getrusage in the bench process around each sample; perf stat has no permission "
                                   "for its events in the container",
                    "experiment_seconds": int(time.time()) - int(host["started_epoch"])})
    kind = {"heads": "read every head of a message and give the count of the heads and the sum of their major "
                     "types and arguments (read_every_head in floor.cpp)",
            "skip": "give the size of the item that the message is (skip_every_item in floor.cpp)"}[host["operation"]]
    json.dump({
        "name": host["name"], "time": host["time"], "commit": host["commit"],
        "bench": ["bench/floor/floor.cpp", "bench/floor/run.sh", "bench/floor/measure.sh", "bench/floor/summarize.py"],
        "what": kind + "; each message is one file of bench/docs",
        "how": "Each arm is its own binary. In each round every binary runs twice as a process of its own: once in a "
               "pass through the arms and once in the pass back; the round that follows starts from the other end. One "
               "sample is one timed call that reads the messages of about 1 MiB one after the other (at least one "
               "message); the time of a sample divided by its messages is ns per message. The first 5 calls of each "
               "row in each process are dropped. The cold row reads copies of the message that lie one after the "
               "other in one buffer of two times the level three cache; the buffer is written whole before the row, "
               "and the row reads at most the first half of one level three cache of it, each copy once. The hot "
               "row reads one copy again and again. The digest of --check is not computed in a timed call; the "
               "timed call gives its result to benchmark::DoNotOptimize. The estimator is the median of all samples "
               "of an arm in all kept rounds. The floor of a row is the lowest median of hand and hand_wide. The "
               "A/A noise of a row: the processes of core and core_again run the same code; they are split "
               "into two halves in %d ways, each split gives the difference of the two medians, and the noise is "
               "the difference that %d of 100 splits stay under. A row is VALID when no arm with a check is under "
               "the floor by more than the largest difference of all splits: a run makes several such comparisons in "
               "each row, and the largest difference keeps all of them together under the noise in about 95 of 100 "
               "runs of equal arms." % (SPLITS_OF_THE_AA_PROCESSES, SPLITS_UNDER_THE_NOISE_PERCENT),
        "arms": {arm: ARM_IS[arm] for arm in arms_of_the_run}, "floor": "VALID" if not reasons else "NOT VALID", "not_valid_because": reasons,
        "rounds_kept": kept, "processes_of_each_arm": 2 * kept, "rounds": rounds, "check": check, "rows": rows, "context": context,
    }, open(result, "w"), indent=1)
    print("%s: floor %s; %d rounds kept; check %s" % (host["name"], "VALID" if not reasons else "NOT VALID: " +
                                                         "; ".join(reasons), kept,
                                                         "passed" if check["passed"] else check["faults"]))
    for name, by_row in rows.items():
        for row, r in by_row.items():
            m = r["arms"]
            print("%-9s %-4s floor %-9s %10.1f ns | %s | A/A %.2f %% | %s" % (
                name, row, r["floor_arm"], r["floor_median_ns_per_message"],
                " ".join("%s %+.1f%%" % (arm, r["percent_above_the_floor"][arm]) for arm in arms_of_the_run if arm in m),
                r["aa_noise_percent"], r["floor"] + " (all splits %.2f %%)" % r["aa_noise_of_all_splits_percent"]))


main()
