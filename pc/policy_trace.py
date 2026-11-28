#!/usr/bin/env python3
"""Join a same-launch benchmark with request-end policy log records by response ID.

Requires the benchmark client that preserves SSE request_id. Missing/duplicate
IDs, invalid JSON and configuration mismatches fail closed; never match by order.
"""
import argparse
import hashlib
import json
import math
import statistics
from pathlib import Path


def traces(log):
    found = {}
    for line_number, line in enumerate(log.splitlines(), 1):
        if '"type":"spec_policy"' not in line:
            continue
        try:
            record = json.loads(line[line.index("{"):])
        except (ValueError, json.JSONDecodeError) as exc:
            raise ValueError(f"invalid policy JSON at log line {line_number}") from exc
        identifier = record.get("request_id")
        if record.get("schema_version") != 1 or not isinstance(identifier, str) or not identifier:
            raise ValueError("unsupported policy schema or absent request ID")
        if identifier in found:
            raise ValueError("duplicate policy ID: " + identifier)
        found[identifier] = record
    return found


def finite(value, minimum=0, strict=False):
    return (not isinstance(value,bool) and isinstance(value,(int,float)) and math.isfinite(value)
            and (value > minimum if strict else value >= minimum))


def integer(value, minimum=0):
    return isinstance(value,int) and not isinstance(value,bool) and value >= minimum


def validate(record):
    config = record["config"]
    decisions = record["decisions"]
    warmup = record["warmup_seconds"]
    total = record["decisions_total"]
    if not all(integer(config[k]) for k in ("k_min","k_start","k_max","window","dwell","warmup")):
        raise ValueError("invalid integer configuration")
    if not (1 <= config["k_min"] <= config["k_start"] <= config["k_max"] <= 3
            and 2 <= config["window"] <= 128 and config["window"] <= config["dwell"] <= 1000000
            and 2 <= config["warmup"] <= 128):
        raise ValueError("configuration outside limits")
    if not all(finite(config[k]) for k in ("low","high","improve","worsen","draft_ratio")) or not (
            0 <= config["low"] < config["high"] <= 1 and 0 < config["improve"] < 1
            and 0 < config["worsen"] < 1 and 0 < config["draft_ratio"] <= 100):
        raise ValueError("invalid numeric configuration")
    if not integer(total) or len(decisions) != min(total,128):
        raise ValueError("invalid decision count")
    if record["decisions_dropped"] != total-len(decisions):
        raise ValueError("incorrect overwritten decision count")
    if not 0 <= len(warmup) <= config["warmup"] <= 128:
        raise ValueError("invalid warmup count")
    if any(not finite(v,strict=True) or v > 3600 for v in warmup):
        raise ValueError("invalid warmup sample")
    reference = sum(warmup)/len(warmup) if len(warmup) == config["warmup"] else 0
    if not finite(record["normal_seconds"]) or not math.isclose(record["normal_seconds"],reference,rel_tol=1e-12,abs_tol=1e-15):
        raise ValueError("reference differs from recorded warmup")
    previous = None
    for sequence, decision in enumerate(decisions, total-len(decisions)+1):
        if decision["sequence"] != sequence:
            raise ValueError("decision sequence is not chronological")
        n = decision["window_samples"]
        before, after = decision["k_before"], decision["k_after"]
        if not all(integer(decision[k]) for k in ("sequence","k_before","k_after","candidate","window_samples","age","tokens","proposed","accepted")):
            raise ValueError("invalid decision integer")
        if decision["candidate"] not in (0,1): raise ValueError("invalid candidate flag")
        if n != config["window"] or decision["age"] != config["dwell"]:
            raise ValueError("decision made before window/dwell")
        if (not config["k_min"] <= before <= config["k_max"] or
                not (after == 0 or config["k_min"] <= after <= config["k_max"])):
            raise ValueError("decision K outside limits")
        if not 0 <= decision["accepted"] <= decision["proposed"] <= before*n:
            raise ValueError("invalid proposal/acceptance counts")
        if decision["tokens"] != decision["accepted"]+n:
            raise ValueError("incorrect cost denominator")
        if (not finite(decision["draft_seconds"]) or not finite(decision["verify_seconds"],strict=True)
                or not finite(decision["per_token_seconds"],strict=True)
                or not finite(decision["previous_cost_seconds"]) or not finite(decision["normal_seconds"])):
            raise ValueError("invalid decision cost")
        cost = (decision["draft_seconds"]+decision["verify_seconds"])/decision["tokens"]
        if not math.isclose(decision["per_token_seconds"],cost,rel_tol=1e-12,abs_tol=1e-15):
            raise ValueError("cost differs from recorded window")
        if decision["normal_seconds"] != record["normal_seconds"]:
            raise ValueError("normal reference changed during decisions")
        if previous is not None and (before != previous["k"] or decision["candidate"] != previous["candidate"]
                                     or decision["previous_cost_seconds"] != previous["reference"]):
            raise ValueError("decision state is discontinuous")
        if sequence == 1 and (before != config["k_start"] or decision["candidate"] or decision["previous_cost_seconds"]):
            raise ValueError("initial decision differs from reset state")
        prior = decision["previous_cost_seconds"]
        acceptance = decision["accepted"]/decision["proposed"] if decision["proposed"] else 0
        next_candidate = 0
        next_reference = decision["per_token_seconds"]
        expected = before
        if reference > 0 and decision["per_token_seconds"] > reference*(1+config["worsen"]):
            expected = before-1 if before > config["k_min"] else 0
            reason = "economic_down" if expected else "economic_fallback"
            next_reference = 0
        elif decision["candidate"]:
            if prior <= 0: raise ValueError("trial has no reference cost")
            if decision["per_token_seconds"] > prior*(1-config["improve"]):
                expected = before-1; reason = "trial_revert"; next_reference = prior
            else: reason = "trial_accept"
        elif acceptance < config["low"] or (prior > 0 and decision["per_token_seconds"] > prior*(1+config["worsen"])):
            expected = max(config["k_min"],before-1)
            reason = ("acceptance" if acceptance < config["low"] else "cost") + ("_down" if expected < before else "_floor")
            next_reference = 0
        elif (acceptance > config["high"] and before < config["k_max"]
              and decision["draft_seconds"] <= decision["verify_seconds"]*config["draft_ratio"]):
            expected = before+1; reason = "trial_up"; next_candidate = 1
        else: reason = "hold"
        if decision["reason"] != reason or after != expected:
            raise ValueError("decision reason or transition differs from recorded inputs")
        previous = dict(k=after,candidate=next_candidate,reference=next_reference)
    expected_final = previous["k"] if previous else config["k_start"]
    if not integer(record["final_k"]) or record["final_k"] != expected_final:
        raise ValueError("final K differs from decision state")
    return record


def join(report, log):
    if report.get("kind") != "same_launch_modes" or not report.get("complete") or report.get("restoration") != "verified":
        raise ValueError("requires a completed and restored same-launch report")
    config = {}
    for raw in report["adaptive_config"].splitlines():
        line = raw.strip()
        if line and not line.startswith("#"):
            key,value = line.split("=",1)
            key = key.strip()
            if key in config: raise ValueError("duplicate benchmark config key")
            config[key] = float(value.strip())
    records = traces(log)
    matched, seen = [], set()
    for run in report["runs"]:
        identifier = run.get("request_id")
        if not isinstance(identifier,str) or not identifier or identifier in seen:
            raise ValueError("missing or duplicate benchmark request ID; old clients cannot be joined")
        seen.add(identifier)
        if run["mode"] != "adaptive":
            if identifier in records: raise ValueError("policy trace attached to a nonadaptive request")
            continue
        if identifier not in records: raise ValueError("missing policy trace for " + identifier)
        record = validate(records[identifier])
        if record["config"] != config: raise ValueError("policy config differs from benchmark")
        matched.append(dict(request_id=identifier,scenario=run["scenario"],round=run["round"],policy=record))
    return dict(schema_version=1,kind="joined_policy_trace",requests=matched)



def summarize_trace_ab(report):
    """Compare completed matched work; differences are traced minus untraced."""
    if (report.get("kind") != "same_launch_modes" or report.get("complete") is not True
            or report.get("restoration") != "verified"):
        raise ValueError("requires a completed and restored same-launch report")
    modes = ("adaptive", "adaptive_untraced")
    pairs, identifiers = {}, set()
    for run in report.get("runs", []):
        scenario, round_index = run.get("scenario"), run.get("round")
        mode, identifier = run.get("mode"), run.get("request_id")
        if not isinstance(scenario, str) or not scenario or not integer(round_index) or mode not in modes:
            raise ValueError("invalid trace A/B scenario, round or mode")
        if not isinstance(identifier, str) or not identifier or identifier in identifiers:
            raise ValueError("missing or duplicate benchmark request ID")
        identifiers.add(identifier)
        if (run.get("error") is not None or run.get("exact_tokens") is not True
                or not isinstance(run.get("text"), str) or not integer(run.get("tokens"))
                or run.get("finish_reason") not in ("stop", "length")):
            raise ValueError("trace A/B requires successful requests with exact tokens and finish reason")
        if not finite(run.get("wall"), strict=True) or not finite(run.get("post_done_seconds")):
            raise ValueError("invalid trace A/B timing")
        pair = pairs.setdefault((scenario, round_index), {})
        if mode in pair:
            raise ValueError("duplicate mode in trace A/B pair")
        pair[mode] = run
    if not pairs:
        raise ValueError("empty trace A/B report")
    scenarios = {}
    for (scenario, round_index), pair in sorted(pairs.items()):
        if set(pair) != set(modes):
            raise ValueError("incomplete trace A/B pair")
        traced, untraced = (pair[mode] for mode in modes)
        if any(traced[field] != untraced[field] for field in ("text", "tokens", "finish_reason")):
            raise ValueError(f"work differs for {scenario} round {round_index}")
        scenarios.setdefault(scenario, []).append(pair)
    summaries = {}
    for scenario, matched in scenarios.items():
        arms = {mode: {field + "_median": statistics.median(pair[mode][field] for pair in matched)
                       for field in ("wall", "post_done_seconds")} for mode in modes}
        for mode in modes:
            for field in ("wall", "post_done_seconds"):
                ordered = sorted(pair[mode][field] for pair in matched)
                arms[mode][field + "_p95"] = ordered[math.ceil(.95 * len(ordered)) - 1]
        differences = {}
        for field in ("wall", "post_done_seconds"):
            values = [pair["adaptive"][field] - pair["adaptive_untraced"][field] for pair in matched]
            differences[field] = dict(median=statistics.median(values), min=min(values), max=max(values))
        relative = [(pair["adaptive"]["wall"] / pair["adaptive_untraced"]["wall"] - 1) * 100
                    for pair in matched]
        summaries[scenario] = dict(pairs=len(matched), arms=arms, paired_difference=differences,
                                   paired_wall_percent_median=statistics.median(relative))
    return dict(schema_version=1, kind="trace_ab_summary",
                difference="adaptive minus adaptive_untraced", scenarios=summaries)

def selftest():
    import copy
    config=dict(k_min=2,k_start=2,k_max=2,window=2,dwell=2,warmup=2,low=.3,high=.8,improve=.05,worsen=.1,draft_ratio=1)
    decision=dict(sequence=1,reason="economic_fallback",k_before=2,k_after=0,candidate=0,
                  window_samples=2,age=2,tokens=6,proposed=4,accepted=4,draft_seconds=4,
                  verify_seconds=14,per_token_seconds=3,normal_seconds=2,previous_cost_seconds=0)
    record=dict(type="spec_policy",schema_version=1,request_id="a",final_k=0,decisions_total=1,
                decisions_dropped=0,normal_seconds=2,config=config,warmup_seconds=[1,3],decisions=[decision])
    report=dict(kind="same_launch_modes",complete=True,restoration="verified",
                adaptive_config="\n".join(f"{k}={v}" for k,v in config.items()),
                runs=[dict(mode="adaptive",request_id="a",scenario="x",round=0)])
    log="[garlic 1.0] "+json.dumps(record,separators=(",",":"))
    assert len(join(report,log)["requests"]) == 1
    for broken_log in (log+"\n"+log,log[:-2],log.replace('"normal_seconds":2','"normal_seconds":1')):
        try: join(report,broken_log)
        except ValueError: pass
        else: raise AssertionError("invalid trace accepted")
    report["runs"][0]["request_id"] = None
    try: join(report,log)
    except ValueError: pass
    else: raise AssertionError("unmatched report accepted")
    for changes in (dict(draft_seconds=-1,verify_seconds=19),dict(reason="unknown"),dict(k_after=1),
                    dict(per_token_seconds=float("nan")),dict(verify_seconds=0)):
        broken=copy.deepcopy(record); broken["decisions"][0].update(changes)
        try: validate(broken)
        except ValueError: pass
        else: raise AssertionError("invalid decision accepted")
    broken=copy.deepcopy(record); broken["final_k"]=2
    try: validate(broken)
    except ValueError: pass
    else: raise AssertionError("invalid final K accepted")
    sample = dict(scenario="x", round=0, text="same", tokens=3, exact_tokens=True,
                  finish_reason="stop", error=None, wall=2.0, post_done_seconds=.2)
    ab = dict(kind="same_launch_modes", complete=True, restoration="verified",
              runs=[dict(sample, mode="adaptive", request_id="a"),
                    dict(sample, mode="adaptive_untraced", request_id="b", wall=1.0, post_done_seconds=.1)])
    summary = summarize_trace_ab(ab)["scenarios"]["x"]
    assert summary["pairs"] == 1 and summary["paired_difference"]["wall"]["median"] == 1
    assert summary["paired_wall_percent_median"] == 100
    assert summary["arms"]["adaptive_untraced"]["post_done_seconds_median"] == .1
    for field, value in (("text", "different"), ("tokens", 4), ("finish_reason", "length"),
                         ("exact_tokens", False), ("error", "cancelled"), ("wall", float("nan")),
                         ("post_done_seconds", None), ("request_id", "a")):
        bad = copy.deepcopy(ab); bad["runs"][1][field] = value
        try: summarize_trace_ab(bad)
        except ValueError: pass
        else: raise AssertionError("invalid A/B request accepted")
    for bad in (dict(ab, complete=False), dict(ab, restoration="pending"),
                dict(ab, runs=[]), dict(ab, runs=ab["runs"][:1]),
                dict(ab, runs=ab["runs"] + [ab["runs"][1]])):
        try: summarize_trace_ab(bad)
        except ValueError: pass
        else: raise AssertionError("invalid A/B report accepted")
    print("policy_trace selftest passed")


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--selftest",action="store_true")
    parser.add_argument("--report",type=Path)
    parser.add_argument("--log",type=Path)
    parser.add_argument("--out",type=Path)
    parser.add_argument("--trace-ab-summary",action="store_true",help="summarize matched tracing-on/off pairs")
    args=parser.parse_args()
    if args.selftest: return selftest()
    if args.trace_ab_summary:
        if not args.report or not args.out: parser.error("--report and --out are required")
        report_bytes = args.report.read_bytes()
        result = summarize_trace_ab(json.loads(report_bytes))
        result["report_sha256"] = hashlib.sha256(report_bytes).hexdigest()
        args.out.write_text(json.dumps(result,indent=2)+"\n",encoding="utf-8")
        return
    if not all((args.report,args.log,args.out)): parser.error("--report, --log and --out are required")
    report_bytes=args.report.read_bytes(); log_bytes=args.log.read_bytes()
    result=join(json.loads(report_bytes),log_bytes.decode("utf-8",errors="strict"))
    result.update(report_sha256=hashlib.sha256(report_bytes).hexdigest(),log_sha256=hashlib.sha256(log_bytes).hexdigest())
    args.out.write_text(json.dumps(result,indent=2)+"\n",encoding="utf-8")


if __name__ == "__main__": main()
