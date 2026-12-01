# Writes the one result file of a run of bench/ported/run.sh, and prints its table.
# Reads the run directory: the output of Google Benchmark of each arm in each kept round, the check of each arm, the
# rounds, the gates and the context. Computes, for each row, the median and the spread of each arm, the difference
# of core against each other arm, the A/A noise, and whether the difference is over the noise. An arm that has no
# time for a row gets the reason in its place: the row does not build on the arm, or the arm does not have the row.
# The A/A noise of a row comes from the processes of the two builds of the arm core, which run the same code. They
# are split into two halves in many ways, and each split gives the difference of the two medians. The noise is the
# difference that 95 of 100 splits stay under.
# usage: python3 -I summarize.py <run directory> <result file>
import glob
import json
import os
import random
import statistics
import sys
import time

AA_ARMS = ("core", "core_again")
ARM_IS = {
    "before": "include/ of commit 200bd3b0, the last commit before the read core; it comes from git archive in this run",
    "core": "include/ of the commit of this run, which reads through core.hpp",
    "core_again": "the same source and flags as core, built a second time: the A/A arm",
    "at_482a8f79": "include/ of commit 482a8f79 (2026-11-07), whose README compares one field of schema with "
                   "FlatBuffers; from git archive in this run; it reads the message that its own library wrote, and "
                   "it opens the message with cbor::schema<T>::path, the name of view at that commit",
    "at_4dddfaf6": "include/ of commit 4dddfaf6 (2026-11-21), the layout of today with std::expected as the return "
                   "type of the reads of schema; from git archive in this run; it reads the message that its own "
                   "library wrote",
    "at_a0df0b9c": "include/ of commit a0df0b9c, the last commit whose reads of schema return cbor::result; from "
                   "git archive in this run; it reads the message that its own library wrote",
    "flatbuffers": "the same reads with the generated code of FlatBuffers over the FlatBuffers message of the same "
                   "data, with no check of the bytes; schema_view_field and schema_at_path are the same code",
    "flatbuffers_verifier": "as flatbuffers, and each call runs the Verifier of FlatBuffers over the whole message "
                            "before it reads; a sample of its rows of one field makes as many calls as a sample of a "
                            "row that reads the whole message",
}
ARM_OF_THE_SCHEMA_GROUP_IS = {
    "before": "include/ of commit 200bd3b0, the last commit before the read core; it comes from git archive in this "
              "run; it reads the message that its own library wrote",
}
ROW_IS = {
    "item_size": "cbor::item_size(std::string_view): the size of the item that the message is",
    "decode": "cbor::decode(std::string_view): the tree of items of the message; the tree is freed after the timed pass",
    "structs_decode": "cbor::structs<T>::decode(owner, bytes): person {name, age} under tag 1900 with a member that the "
                      "struct does not have under tag 28 (the message of bench/function/structs_decode.cpp), and "
                      "ParkingLot of carsales; the result is freed after the timed pass",
    "schema_decode": "cbor::schema<ParkingLot>::decode(owner, bytes) of the Packed CBOR of carsales; the result is "
                     "freed after the timed pass",
    "schema_view_read": "cbor::schema<ParkingLot>::view(owner, bytes) and a read of every member of every car and "
                        "wheel through at_path of the accessor (mb_read of bench/compare.cpp)",
    "lazy_view": "cbor::lazy::view(owner, bytes); the lazy is freed after the timed pass",
    "lazy_adopt": "cbor::lazy::adopt(std::string &&); each call gets its own copy of the message, made before the "
                  "timed pass; the lazy is freed after the timed pass",
    "lazy_read": "on a lazy that exists: at(\"a\") and get, at(\"b\"), at(1) and get, size and type (the lazy_read "
                 "case of bench/function/lazy_read.cpp)",
    "lazy_view_walk": "cbor::lazy::view(owner, bytes) and a walk that reads every element with type, get, elements "
                      "and entries (lazy_read of bench/compare.cpp)",
    "path_filter": "cbor::at_path(owner, bytes, query) with the compiled query $[?@ == 1.5 || @ < 1.2] over "
                   "[1.5, 1.5, 1, 1.1] (the case of bench/function/path_filter.cpp); the node list is freed after "
                   "the timed pass",
    "path_field": "cbor::at_path<\"$.cars[500].engine.cc\", std::uint32_t>(std::string_view) over carsales",
    "schema_view_field": "cbor::schema<ParkingLot>::view(owner, bytes) and one read of the accessor: "
                         "at_path<\"$.cars[500].engine.cc\">() (mb_field of bench/compare.cpp); one sample makes "
                         "16384 calls on one copy of the message",
    "schema_at_path": "cbor::schema<ParkingLot>::at_path<\"$.cars[500].engine.cc\">(std::string_view); one sample "
                      "makes 16384 calls on one copy of the message",
}
QUARTILES = 4
PARTS_OF_A_ROW_NAME = 3
SPLITS_OF_THE_AA_PROCESSES = 2000
SPLITS_UNDER_THE_NOISE_PERCENT = 95
SEED_OF_THE_SPLITS = 1


def read(path):
    return open(path).read().strip() if os.path.exists(path) else ""


def made_of(path):
    made = {}
    for line in read(path).splitlines():
        _, name, *fields = line.split()
        made[name] = dict(f.split("=", 1) for f in fields)
    return made


def check_of(run, arms_of_the_run, arms_with_their_own_message):
    arms = {arm: {} for arm in arms_of_the_run}
    for arm in arms_of_the_run:
        for line in read(os.path.join(run, "check." + arm)).splitlines():
            _, name, *fields = line.split()
            arms[arm][name] = dict(f.split("=", 1) for f in fields)
    faults = []
    for arm in arms_of_the_run:
        for name, row in arms[arm].items():
            if name not in arms["core"] or row["value"] != arms["core"][name]["value"]:
                faults.append("%s: the value of %s differs from the value of core" % (name, arm))
            elif arm not in arms_with_their_own_message and row != arms["core"][name]:
                faults.append("%s: the check of %s differs from the check of core" % (name, arm))
    if not arms["core"]:
        faults.append("the check is empty")
    made = made_of(os.path.join(run, "made.txt"))
    for name, row in arms["core"].items():
        call, message = name.split("/")
        source = "cc_of_car_500" if call in ("path_field", "schema_view_field", "schema_at_path") else message
        whole = call in ("structs_decode", "schema_decode", "schema_view_read", "lazy_view_walk", "path_field",
                         "schema_view_field", "schema_at_path")
        if whole and source in made and float(made[source]["value"]) != float(row["value"]):
            faults.append("%s: the value is not the value of the source data" % name)
    return {"what": "each arm ran each call once outside a timed pass and printed the bytes of its message and a "
                    "value computed from the result; the value of each arm equals the value of core. The lines of "
                    "the arms that read the message of core are equal byte for byte. Where the call reads carsales, "
                    "the value equals the value of the source data that the program of GROUP_MAKE printed.",
            "rows_equal_in_all_arms": arms["core"],
            "message_bytes_of_each_arm": {arm: {name: int(row["message_bytes"]) for name, row in rows.items()}
                                          for arm, rows in arms.items()},
            "source_data": made, "faults": faults, "passed": not faults}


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
                    cell = cells.setdefault("/".join(b["run_name"].split("/")[:PARTS_OF_A_ROW_NAME]), {}).setdefault(arm, {
                        "ns_per_call": {}, "minor_faults": 0, "major_faults": 0,
                        "calls_per_sample": int(b["messages"]), "message_bytes": int(b["message_bytes"])})
                    cell["ns_per_call"].setdefault(process, []).append(round(b["real_time"] / b["messages"], 3))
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


def reason_of(run, arm, call, arms_of_flatbuffers):
    reason = read(os.path.join(run, "errors", "%s.%s" % (arm, call)))
    if reason:
        return reason
    if arm in arms_of_flatbuffers:
        return "the arm has no such row: the row is a call of the library"
    return "the arm gave no time for the row"


def row_of(run, name, arms, arms_of_the_run, arms_of_flatbuffers):
    out = {"arms": {}}
    for arm in arms_of_the_run:
        if arm not in arms:
            out["arms"][arm] = {"no_time_because": reason_of(run, arm, name.split("/")[0], arms_of_flatbuffers)}
            continue
        cell = arms[arm]
        processes = list(cell["ns_per_call"].values())
        t = sorted(all_samples(processes))
        q = statistics.quantiles(t, n=QUARTILES)
        out["arms"][arm] = {"samples": len(t), "median_ns_per_call": round(statistics.median(t), 3),
                            "minimum": t[0], "maximum": t[-1], "first_quartile": round(q[0], 3),
                            "third_quartile": round(q[-1], 3),
                            "spread_percent_of_median": round(100.0 * (q[-1] - q[0]) / statistics.median(t), 2),
                            "minor_faults_in_all_samples": cell["minor_faults"],
                            "major_faults_in_all_samples": cell["major_faults"],
                            "calls_per_sample": cell["calls_per_sample"], "message_bytes": cell["message_bytes"],
                            "median_of_each_process": [round(statistics.median(p), 3) for p in processes],
                            "ns_per_call_of_each_sample_by_process": processes}
    median = {arm: out["arms"][arm]["median_ns_per_call"] for arm in arms}
    noise, widest = aa_noise_percent(list(arms[AA_ARMS[0]]["ns_per_call"].values()) +
                                     list(arms[AA_ARMS[1]]["ns_per_call"].values()))
    difference = percent(median["core"], median["before"])
    out.update({"core_against_before_percent": difference,
                "core_against_each_arm_percent": {arm: percent(median["core"], median[arm]) for arm in median
                                                  if arm not in AA_ARMS},
                "aa_noise_percent": noise, "aa_noise_of_all_splits_percent": widest,
                "core_again_against_core_percent": percent(median[AA_ARMS[1]], median[AA_ARMS[0]]),
                "verdict": "no difference" if abs(difference) <= noise else ("core faster" if difference < 0 else "core slower")})
    return out


def main():
    run, result = sys.argv[1:3]
    host = dict(line.split("=", 1) for line in read(os.path.join(run, "host")).splitlines())
    rounds = rounds_of(run)
    kept = sum(r["kept"] for r in rounds)
    arms_of_the_run = host["arms"].split()
    arms_of_commits = host.get("arms_of_commits", "").split()
    arms_of_flatbuffers = host.get("arms_of_flatbuffers", "").split()
    check = check_of(run, arms_of_the_run, arms_of_commits + arms_of_flatbuffers)
    rows = {name: row_of(run, name, arms, arms_of_the_run, arms_of_flatbuffers)
            for name, arms in cells_of(run, rounds, arms_of_the_run).items()}
    arm_is = dict(ARM_IS, **(ARM_OF_THE_SCHEMA_GROUP_IS if arms_of_commits else {}))
    reasons = []
    if kept < int(host["least_rounds"]):
        reasons.append("%d rounds were kept, fewer than %s" % (kept, host["least_rounds"]))
    if not check["passed"]:
        reasons.append("the check found faults")
    context = {k: host[k] for k in host if k not in ("name", "time", "group", "commit")}
    for f in sorted(glob.glob(os.path.join(run, "context", "*"))):
        context[os.path.basename(f)] = read(f).splitlines()
    context.update({"threads": 1, "pinned": False,
                    "gate_before_build": read(os.path.join(run, "gate-before-build")).splitlines(),
                    "gate_before_runs": read(os.path.join(run, "gate-before-runs")).splitlines(),
                    "page_faults": "getrusage in the bench process around each sample; perf stat has no permission "
                                   "for its events in the container",
                    "experiment_seconds": int(time.time()) - int(host["started_epoch"])})
    calls = sorted({name.split("/")[0] for name in rows})
    json.dump({
        "name": host["name"], "time": host["time"], "commit": host["commit"],
        "bench": ["bench/ported/ported.cpp", "bench/ported/run.sh", "bench/ported/measure.sh", "bench/ported/summarize.py"],
        "what": {call: ROW_IS[call] for call in calls},
        "how": "A row is <call>/<message>/<hot|cold>. Each arm is its own binary, built from the same file against "
               "its include directory. In each round every binary runs passes_of_a_round times as a process of its own: a pass "
               "through the arms, then the pass back, and so on; the round that follows starts from the other end. "
               "One sample is one timed pass that makes one call for each message of about sample_bytes bytes (at "
               "least one call); the time of a sample divided by its calls is ns per call. The first 5 passes of "
               "each row in each process are dropped. The cold row reads copies of the message that lie one after "
               "the other in one buffer of two times the level three cache; the buffer is written whole before the "
               "row, and the row reads at most the first half of one level three cache of it, each copy once. The "
               "hot row reads one copy again and again. A result that owns memory is kept in a vector with "
               "reserved space until the timed pass has ended; another result goes to benchmark::DoNotOptimize. "
               "The estimator is the median of all samples of an arm in all kept rounds. core_against_before_percent "
               "is 100 * (core - before) / before of these medians; a negative number says that core is faster. "
               "core_against_each_arm_percent holds the same difference of core against each other arm. A row of "
               "one short read makes 16384 calls in one sample, on one copy of the message, and has no cold row. The "
               "A/A noise of a row: the processes of core and core_again run the same code; they are split into two "
               "halves in %d ways, each split gives the difference of the two medians, and the noise is the "
               "difference that %d of 100 splits stay under. The verdict is \"no difference\" when the difference "
               "is not over that noise." % (SPLITS_OF_THE_AA_PROCESSES, SPLITS_UNDER_THE_NOISE_PERCENT),
        "arms": {arm: arm_is[arm] for arm in arms_of_the_run},
        "valid": not reasons, "not_valid_because": reasons,
        "rounds_kept": kept, "processes_of_each_arm": int(host["passes_of_a_round"]) * kept, "rounds": rounds, "check": check, "rows": rows, "context": context,
    }, open(result, "w"), indent=1)
    print("%s: %s; %d rounds kept; check %s" % (host["name"], "valid" if not reasons else "NOT VALID: " + "; ".join(reasons),
                                               kept, "passed" if check["passed"] else check["faults"]))
    for name, r in rows.items():
        m = r["arms"]
        print("%-34s before %12.2f core %12.2f ns | %+7.2f %% | A/A %.2f %% (again %+.2f %%) | %s" % (
            name, m["before"]["median_ns_per_call"], m["core"]["median_ns_per_call"],
            r["core_against_before_percent"], r["aa_noise_percent"], r["core_again_against_core_percent"], r["verdict"]))
        for arm in arms_of_the_run:
            if arm not in ("before",) + AA_ARMS:
                print("    %-22s %s" % (arm, "%12.2f ns" % m[arm]["median_ns_per_call"] if "median_ns_per_call" in m[arm]
                                        else m[arm]["no_time_because"]))


main()
