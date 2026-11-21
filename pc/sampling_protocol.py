#!/usr/bin/env python3
"""Plan and evaluate a preregistered categorical sampling screen, entirely offline.

Counts can screen only the declared categories, not the complete token distribution.
No function in this module collects samples or connects to a console.
"""
import argparse
import copy
import hashlib
import json
import math
from pathlib import Path

import bench


MODES = ("normal", "fixed", "adaptive")
CATEGORIES = tuple(f"{finish}:{first}" for finish in ("stop", "length", "other")
                   for first in ("empty", "ascii_alpha", "ascii_digit", "other"))


def digest(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(",", ":"),
                                     allow_nan=False).encode()).hexdigest()


def category(text, finish_reason):
    if not isinstance(text, str):
        raise ValueError("response text must be a string")
    first = "empty" if not text else ("ascii_alpha" if text[0] in
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ" else
            "ascii_digit" if text[0] in "0123456789" else "other")
    finish = finish_reason if finish_reason in ("stop", "length") else "other"
    return f"{finish}:{first}"


def make_plan():
    scenarios = copy.deepcopy(bench.SCENARIOS)
    alpha, beta, margin, true_difference = .05, .20, .05, 0.0
    comparisons = len(scenarios) * 2 * len(CATEGORIES)
    # two independent equal-size empirical proportions: radius sqrt(log(2M/a)/n).
    # a second union bound gives power >= 1-beta when every true gap <= delta0.
    n = math.ceil(((math.sqrt(math.log(2 * comparisons / alpha)) +
                    math.sqrt(math.log(2 * comparisons / beta))) /
                   (margin - true_difference)) ** 2) + 1
    return dict(schema_version=1, kind="categorical_sampling_plan", scenarios=scenarios,
                modes=list(MODES), categories=list(CATEGORIES), alpha=alpha, beta=beta,
                margin=margin, power_at_max_true_difference=true_difference,
                comparisons=comparisons, samples_per_arm=n,
                total_requests=n * len(MODES) * len(scenarios),
                classifier="finish_reason plus first Unicode codepoint; no stripping; v1",
                assumptions="jointly independent responses within and across arms; identically distributed within each arm; fixed conditions",
                seed_policy="independent uniform uint32 draws with replacement per request; never paired or fixed seed=1",
                collection_status="planning only; campaign provenance manifest and collector not implemented",
                scope="categorical screen only; not full sampler or GPU equivalence")


def evaluate(plan, counts):
    if digest(plan) != digest(make_plan()):
        raise ValueError("unsupported or modified plan; preregister a new version explicitly")
    if (not isinstance(counts, dict) or set(counts) != {"schema_version", "plan_sha256", "counts"}
            or type(counts["schema_version"]) is not int or counts["schema_version"] != 1):
        raise ValueError("unsupported counts schema")
    if counts["plan_sha256"] != digest(plan):
        raise ValueError("counts belong to another plan")
    data = counts["counts"]
    if not isinstance(data, dict) or set(data) != set(plan["scenarios"]):
        raise ValueError("scenario set differs from the plan")
    n = plan["samples_per_arm"]
    radius = math.sqrt(math.log(2 * plan["comparisons"] / plan["alpha"]) / n)
    cells = []
    for scenario, arms in data.items():
        if not isinstance(arms, dict) or set(arms) != set(MODES):
            raise ValueError("all three arms are required")
        for values in arms.values():
            if not isinstance(values, dict) or set(values) != set(CATEGORIES):
                raise ValueError("category set differs from the plan")
            if any(isinstance(v, bool) or not isinstance(v, int) or v < 0 for v in values.values()):
                raise ValueError("counts must be nonnegative integers")
            if sum(values.values()) != n:
                raise ValueError("incomplete or excess samples; no optional stopping")
        for mode in MODES[1:]:
            for name in CATEGORIES:
                gap = (arms[mode][name] - arms["normal"][name]) / n
                cells.append(dict(scenario=scenario, mode=mode, category=name, difference=gap,
                                  upper_absolute_difference=min(1.0, abs(gap) + radius)))
    return dict(schema_version=1, kind="categorical_sampling_screen", plan_sha256=digest(plan),
                simultaneous_radius=radius, cells=cells,
                categorical_bound_met=all(c["upper_absolute_difference"] < plan["margin"] for c in cells),
                provenance_verified=False, gpu_gate_closed=False,
                limitation="aggregate counts do not verify independence, conditions, errors or seed provenance")


def selftest():
    plan = make_plan()
    n = plan["samples_per_arm"]
    values = dict.fromkeys(CATEGORIES, 0)
    values[CATEGORIES[0]] = n
    report = dict(schema_version=1, plan_sha256=digest(plan), counts={
        name: {mode: dict(values) for mode in MODES} for name in plan["scenarios"]})
    assert evaluate(plan, report)["categorical_bound_met"]
    bad = copy.deepcopy(report)
    name = next(iter(bad["counts"]))
    bad["counts"][name]["adaptive"][CATEGORIES[0]] = 0
    bad["counts"][name]["adaptive"][CATEGORIES[1]] = n
    assert not evaluate(plan, bad)["categorical_bound_met"]
    for value in (-1, True, 1.5, n - 1, n + 1):
        bad = copy.deepcopy(report)
        bad["counts"][name]["fixed"][CATEGORIES[0]] = value
        try:
            evaluate(plan, bad)
        except ValueError:
            pass
        else:
            raise AssertionError("invalid count accepted")
    for change in (lambda r: r.update(plan_sha256="wrong"),
                   lambda r: r.update(schema_version=True),
                   lambda r: r["counts"].pop(name),
                   lambda r: r["counts"][name].pop("normal"),
                   lambda r: r["counts"][name]["fixed"].pop(CATEGORIES[1])):
        bad = copy.deepcopy(report)
        change(bad)
        try:
            evaluate(plan, bad)
        except ValueError:
            pass
        else:
            raise AssertionError("incomplete or unrelated report accepted")
    assert category("", "stop") == "stop:empty"
    assert category(" 9", "length") == "length:other"
    assert category("9", "stop") == "stop:ascii_digit"
    assert category("ñ", None) == "other:other"
    assert category("A", "stop") == "stop:ascii_alpha"
    # the power guarantee at zero gap is a mathematical bound, not a simulation.
    rb = math.sqrt(math.log(2 * plan["comparisons"] / plan["beta"]) / n)
    ra = evaluate(plan, report)["simultaneous_radius"]
    assert ra + rb < plan["margin"]
    print("sampling protocol: planner, bounds, classifier and negative cases PASS")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("--plan-out", type=Path)
    parser.add_argument("--plan", type=Path)
    parser.add_argument("--counts", type=Path)
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    if args.selftest:
        return selftest()
    if args.plan_out and not any((args.plan, args.counts, args.out)):
        plan = make_plan()
        args.plan_out.write_text(json.dumps(plan, indent=2) + "\n", encoding="utf-8")
        print(f"plan {digest(plan)}: {plan['total_requests']} requests; no collection performed")
        return
    if not all((args.plan, args.counts, args.out)) or args.plan_out:
        parser.error("use --plan-out PATH, or --plan PATH --counts PATH --out PATH")
    plan = json.loads(args.plan.read_text(encoding="utf-8"))
    counts = json.loads(args.counts.read_text(encoding="utf-8"))
    args.out.write_text(json.dumps(evaluate(plan, counts), indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
