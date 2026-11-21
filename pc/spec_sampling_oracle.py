#!/usr/bin/env python3
"""Offline exact oracle for speculative sampling; no model, GPU or network.

Enumerate complete toy-model sequence probabilities using rational arithmetic.
This checks the mathematical acceptance/residual contract, not the GPU kernels.
"""
import argparse
from collections import defaultdict
from fractions import Fraction as F
import json
from itertools import product
from pathlib import Path


def distribution(values):
    row = tuple(F(v) for v in values)
    if not row or any(v < 0 for v in row) or sum(row) != 1:
        raise ValueError("probabilities must be nonnegative and sum to one")
    return row


def enumerate_sequences(target, draft, choose_k, length, stop=None, broken=False):
    if isinstance(length, bool) or not isinstance(length, int) or not 1 <= length <= 8:
        raise ValueError("length must be 1..8")
    result = defaultdict(F)

    def terminal(prefix):
        return len(prefix) == length or (prefix and prefix[-1] == stop)

    def emit(prefix, mass, budget):
        if not mass:
            return
        if terminal(prefix):
            result[prefix] += mass
            return
        p = distribution(target(prefix))
        if budget == 0:
            # the bonus (or normal decode) token ends this block.
            for token, probability in enumerate(p):
                advance(prefix + (token,), mass * probability)
            return
        q = distribution(draft(prefix))
        if len(q) != len(p):
            raise ValueError("draft must be padded to the target vocabulary")
        for token, (pr, qr) in enumerate(zip(p, q)):
            # summing q(d)*min(1,p(d)/q(d)) avoids division when q(d)=0.
            accepted = qr if broken else min(pr, qr)
            emit(prefix + (token,), mass * accepted, budget - 1)
            # sum_d q(d)*(1-accept(d)) times normalized positive residual.
            # its total mass is exactly sum(max(p-q,0)); no normalization needed.
            if not broken:
                advance(prefix + (token,), mass * max(pr - qr, 0))

    def advance(prefix, mass):
        if not mass:
            return
        if terminal(prefix):
            result[prefix] += mass
            return
        k = choose_k(prefix)
        if isinstance(k, bool) or not isinstance(k, int) or not 0 <= k <= 3:
            raise ValueError("policy K must be 0..3")
        emit(prefix, mass, min(k, length - len(prefix)))

    advance((), F(1))
    return dict(result)


def run():
    # history-dependent rows include identical/disjoint support and target-only tokens.
    p = [distribution(r) for r in [(F(1,2), F(1,3), F(1,6)),
                                  (0, F(1,4), F(3,4)), (1, 0, 0)]]
    q = [distribution(r) for r in [(F(3,4), F(1,4), 0), (1, 0, 0), (1, 0, 0)]]
    target = lambda prefix: p[prefix[-1] if prefix else 0]
    draft = lambda prefix: q[prefix[-1] if prefix else 0]
    policies = {"fixed_1": lambda _: 1, "fixed_2": lambda _: 2, "fixed_3": lambda _: 3,
                "history_k": lambda prefix: (sum(prefix) + len(prefix)) % 4}
    cases = []
    for stop in (None, 2):
        # independent autoregressive product, without block/acceptance code.
        baseline = {}
        for size in range(1, 5):
            for sequence in product(range(3), repeat=size):
                if stop is not None and stop in sequence[:-1]:
                    continue
                if size < 4 and (stop is None or sequence[-1] != stop):
                    continue
                mass = F(1)
                for position, token in enumerate(sequence):
                    mass *= target(sequence[:position])[token]
                if mass:
                    baseline[sequence] = mass
        if sum(baseline.values()) != 1:
            raise AssertionError("normal mass is not one")
        for name, policy in {"normal": lambda _: 0, **policies}.items():
            actual = enumerate_sequences(target, draft, policy, 4, stop)
            if actual != baseline:
                raise AssertionError(f"distribution changed: {name}, stop={stop}")
            cases.append(dict(policy=name, stop=stop, outcomes=len(actual), exact_equal=True))
    bad = enumerate_sequences(target, draft, lambda _: 2, 4, broken=True)
    baseline = enumerate_sequences(target, draft, lambda _: 0, 4)
    if bad == baseline:
        raise AssertionError("negative control failed to detect uncorrected draft sampling")
    for row in [(F(1,2),), (-1, 2), ()]:
        try:
            distribution(row)
        except ValueError:
            pass
        else:
            raise AssertionError("malformed probability row accepted")
    return dict(schema_version=1, kind="exact_sampling_oracle", cases=cases,
                negative_control_detected=True, gpu_validated=False,
                limitation="ideal rational probabilities; no GPU numerics, RNG or cache validation")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    report = run()
    if args.out:
        args.out.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"sampling oracle: {len(report['cases'])} exact cases PASS; negative control PASS; GPU pending")


if __name__ == "__main__":
    main()
