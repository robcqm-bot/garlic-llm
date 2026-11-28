#!/usr/bin/env python3
"""Deterministic simulator for P3-01 MoE GDDR5 expert cache and P3-07 PS4 LAN cluster.

Distilled from PS4 overnight architectural drafts (I_p3_architecture_deepdives.md):
- MoeCacheSim: models a 32 MiB LRU expert cache over 500 MB/s storage with 60% I/O overlap,
  matching chat/moe_cache.c capacity, pin protection, and lookahead prefetch behavior.
- ClusterSim: models heterogeneous PS4 Base (4608 MiB) + PS4 Pro (5120 MiB) layer splitting
  under node drop, RTT spike (> max_sync_overhead_ms), and quorum-loss fail-closed fallback.
"""

from __future__ import annotations

import argparse
from collections import OrderedDict
from dataclasses import dataclass

DEFAULT_MOE_BUDGET_BYTES = 32 * 1024 * 1024
DEFAULT_PREFETCH_STEP_BYTES = 8 * 1024 * 1024
DEFAULT_MAX_SLOTS = 64
DEFAULT_SSD_MB_S = 500.0
DEFAULT_IO_OVERLAP = 0.60


@dataclass
class SimNode:
    node_id: str
    role: str
    usable_vram_mb: int
    rtt_ms: int
    last_seen_ms: int
    is_local: bool = False
    active: bool = True


class MoeCacheSim:
    """LRU + lookahead prefetch simulator calibrated to P3-01 GDDR5 streaming."""

    def __init__(
        self,
        *,
        budget_bytes: int = DEFAULT_MOE_BUDGET_BYTES,
        prefetch_step_budget_bytes: int = DEFAULT_PREFETCH_STEP_BYTES,
        max_slots: int = DEFAULT_MAX_SLOTS,
        ssd_mb_s: float = DEFAULT_SSD_MB_S,
        io_overlap: float = DEFAULT_IO_OVERLAP,
    ) -> None:
        if budget_bytes <= 0 or max_slots <= 0:
            raise ValueError("budget_bytes and max_slots must be positive")
        self.budget_bytes = budget_bytes
        self.prefetch_step_budget_bytes = prefetch_step_budget_bytes
        self.max_slots = max_slots
        self.ssd_mb_s = ssd_mb_s
        self.io_overlap = io_overlap
        self.slots: OrderedDict[tuple[int, int], dict] = OrderedDict()
        self.prefetch_queue: list[tuple[int, int, int]] = []
        self.used_bytes = 0
        self.hits = 0
        self.misses = 0
        self.evictions = 0
        self.prefetches_issued = 0
        self.prefetches_hit = 0
        self.bytes_loaded = 0

    def _evict_if_needed(self, incoming_bytes: int) -> bool:
        if incoming_bytes > self.budget_bytes:
            return False
        while self.used_bytes + incoming_bytes > self.budget_bytes or len(self.slots) >= self.max_slots:
            victim_key = None
            for k, meta in self.slots.items():
                if meta["pins"] == 0:
                    victim_key = k
                    break
            if victim_key is None:
                return False
            victim = self.slots.pop(victim_key)
            self.used_bytes -= victim["bytes"]
            self.evictions += 1
        return True

    def request_expert(self, layer_id: int, expert_id: int, expert_bytes: int, pin: bool = False) -> bool:
        key = (layer_id, expert_id)
        self.prefetch_queue = [q for q in self.prefetch_queue if (q[0], q[1]) != key]
        if key in self.slots:
            self.slots.move_to_end(key)
            meta = self.slots[key]
            if pin:
                meta["pins"] += 1
            self.hits += 1
            if meta["prefetched"]:
                self.prefetches_hit += 1
                meta["prefetched"] = False
            return True
        self.misses += 1
        if not self._evict_if_needed(expert_bytes):
            raise RuntimeError("MoE budget/pin saturation")
        self.slots[key] = {"bytes": expert_bytes, "pins": 1 if pin else 0, "prefetched": False}
        self.used_bytes += expert_bytes
        self.bytes_loaded += expert_bytes
        return False

    def unpin_expert(self, layer_id: int, expert_id: int) -> None:
        key = (layer_id, expert_id)
        if key not in self.slots or self.slots[key]["pins"] <= 0:
            raise KeyError(f"Expert {key} not pinned")
        self.slots[key]["pins"] -= 1

    def queue_prefetch(self, layer_id: int, expert_id: int, expert_bytes: int) -> None:
        key = (layer_id, expert_id)
        if key in self.slots:
            return
        if any((q[0], q[1]) == key for q in self.prefetch_queue):
            return
        self.prefetch_queue.append((layer_id, expert_id, expert_bytes))

    def prefetch_step(self, max_items: int = 4) -> int:
        issued = 0
        step_bytes = 0
        while self.prefetch_queue and issued < max_items:
            layer_id, expert_id, expert_bytes = self.prefetch_queue[0]
            if step_bytes + expert_bytes > self.prefetch_step_budget_bytes:
                break
            self.prefetch_queue.pop(0)
            key = (layer_id, expert_id)
            if key in self.slots:
                continue
            if not self._evict_if_needed(expert_bytes):
                break
            self.slots[key] = {"bytes": expert_bytes, "pins": 0, "prefetched": True}
            self.used_bytes += expert_bytes
            self.bytes_loaded += expert_bytes
            step_bytes += expert_bytes
            issued += 1
            self.prefetches_issued += 1
        return issued

    def summary(self, tokens: int = 1) -> dict:
        total = max(1, self.hits + self.misses)
        hit_rate = self.hits / total
        effective_mb_s = max(1.0, self.ssd_mb_s * self.io_overlap)
        stall_ms_total = (self.misses * (self.bytes_loaded / max(1, self.misses + self.prefetches_issued)) / (1024 * 1024)) / effective_mb_s * 1000.0 if self.misses else 0.0
        return {
            "hits": self.hits,
            "misses": self.misses,
            "hit_rate": round(hit_rate, 4),
            "evictions": self.evictions,
            "prefetches_issued": self.prefetches_issued,
            "prefetches_hit": self.prefetches_hit,
            "used_bytes": self.used_bytes,
            "pred_stall_ms_per_tok": round(stall_ms_total / max(1, tokens), 3),
        }


class ClusterSim:
    """Deterministic multi-PS4 LAN layer planner mirroring chat/cluster_coord.c."""

    def __init__(
        self,
        *,
        heartbeat_timeout_ms: int = 10000,
        max_sync_overhead_ms: int = 25,
        per_hop_sync_ms: int = 4,
    ) -> None:
        self.heartbeat_timeout_ms = heartbeat_timeout_ms
        self.max_sync_overhead_ms = max_sync_overhead_ms
        self.per_hop_sync_ms = per_hop_sync_ms
        self.nodes: dict[str, SimNode] = {}
        self.last_ms = 0

    def register_node(
        self,
        node_id: str,
        role: str,
        usable_vram_mb: int,
        rtt_ms: int,
        now_ms: int,
        is_local: bool = False,
    ) -> None:
        if now_ms < self.last_ms:
            raise ValueError("Non-monotonic clock")
        if node_id in self.nodes and self.nodes[node_id].active:
            raise ValueError(f"Duplicate node {node_id}")
        self.last_ms = now_ms
        self.nodes[node_id] = SimNode(
            node_id=node_id,
            role=role,
            usable_vram_mb=usable_vram_mb,
            rtt_ms=0 if is_local else rtt_ms,
            last_seen_ms=now_ms,
            is_local=is_local,
            active=True,
        )

    def heartbeat(self, node_id: str, now_ms: int, rtt_ms: int) -> None:
        if now_ms < self.last_ms:
            raise ValueError("Non-monotonic clock")
        if node_id not in self.nodes or not self.nodes[node_id].active:
            raise KeyError(f"Unknown node {node_id}")
        self.last_ms = now_ms
        n = self.nodes[node_id]
        n.last_seen_ms = now_ms
        n.rtt_ms = 0 if n.is_local else rtt_ms

    def drop_node(self, node_id: str) -> None:
        if node_id in self.nodes:
            self.nodes[node_id].active = False

    def plan_layers(self, total_layers: int, layer_vram_mb: int, now_ms: int) -> dict:
        if now_ms < self.last_ms:
            raise ValueError("Non-monotonic clock")
        self.last_ms = now_ms
        live = [
            n for n in self.nodes.values()
            if n.active and (now_ms - n.last_seen_ms) <= self.heartbeat_timeout_ms
        ]
        if not live:
            raise RuntimeError("CLUSTER_ERR_CAPACITY: no live nodes")

        sync_ms = 0
        if len(live) >= 2:
            sync_ms = max(n.rtt_ms for n in live if not n.is_local) + (len(live) - 1) * self.per_hop_sync_ms

        total_vram = sum(n.usable_vram_mb for n in live)
        need_vram = total_layers * layer_vram_mb
        local_nodes = [n for n in live if n.is_local]

        if len(live) < 2 or sync_ms > self.max_sync_overhead_ms:
            if local_nodes and local_nodes[0].usable_vram_mb >= need_vram:
                ln = local_nodes[0]
                return {
                    "mode": "local_fallback",
                    "estimated_sync_ms": 0,
                    "assignments": [{
                        "node_id": ln.node_id,
                        "start_layer": 0,
                        "end_layer": total_layers - 1,
                        "layer_count": total_layers,
                    }],
                }
            raise RuntimeError("CLUSTER_ERR_CAPACITY: sync or quorum fallback insufficient")

        if total_vram < need_vram:
            raise RuntimeError("CLUSTER_ERR_CAPACITY: aggregate VRAM insufficient")

        caps = [n.usable_vram_mb // layer_vram_mb for n in live]
        counts = [min(caps[i], (total_layers * live[i].usable_vram_mb) // total_vram) for i in range(len(live))]
        assigned = sum(counts)
        while assigned < total_layers:
            progressed = False
            for i in range(len(live)):
                if counts[i] < caps[i] and assigned < total_layers:
                    counts[i] += 1
                    assigned += 1
                    progressed = True
            if not progressed:
                raise RuntimeError("CLUSTER_ERR_CAPACITY: fragmented VRAM")

        assignments = []
        cursor = 0
        for n, cnt in zip(live, counts):
            if cnt == 0:
                continue
            assignments.append({
                "node_id": n.node_id,
                "start_layer": cursor,
                "end_layer": cursor + cnt - 1,
                "layer_count": cnt,
            })
            cursor += cnt
        return {
            "mode": "distributed",
            "estimated_sync_ms": sync_ms,
            "assignments": assignments,
        }


def run_selftest() -> int:
    # 1. MoE sticky Zipf-like locality vs cold misses under 32 MiB budget
    sim = MoeCacheSim(budget_bytes=8 * 1024 * 1024, prefetch_step_budget_bytes=4 * 1024 * 1024, max_slots=8)
    expert_bytes = 2 * 1024 * 1024
    sim.request_expert(0, 1, expert_bytes, pin=True)
    sim.queue_prefetch(1, 2, expert_bytes)
    assert sim.prefetch_step(2) == 1
    assert sim.request_expert(1, 2, expert_bytes) is True
    assert sim.prefetches_hit == 1
    for e in (3, 4, 5, 6):
        sim.request_expert(2, e, expert_bytes)
    # Pinned (0, 1) must survive eviction
    assert (0, 1) in sim.slots
    sim.unpin_expert(0, 1)
    assert sim.evictions >= 1
    s = sim.summary(tokens=6)
    assert s["hits"] == 1 and s["misses"] == 5

    # 2. Cluster distributed -> RTT spike fallback -> node drop -> quorum loss fail-closed
    cl = ClusterSim(heartbeat_timeout_ms=5000, max_sync_overhead_ms=25, per_hop_sync_ms=4)
    cl.register_node("ps4-local", "ps4_base", 4608, 0, now_ms=100, is_local=True)
    cl.register_node("ps4-pro-peer", "ps4_pro", 5120, 6, now_ms=100, is_local=False)
    p1 = cl.plan_layers(total_layers=32, layer_vram_mb=128, now_ms=200)
    assert p1["mode"] == "distributed" and sum(a["layer_count"] for a in p1["assignments"]) == 32

    # High RTT spike (> 25 ms sync overhead) triggers safe local fallback for 32 layers (4096 <= 4608)
    cl.heartbeat("ps4-pro-peer", now_ms=300, rtt_ms=40)
    p2 = cl.plan_layers(total_layers=32, layer_vram_mb=128, now_ms=350)
    assert p2["mode"] == "local_fallback" and p2["assignments"][0]["layer_count"] == 32

    # Quorum loss when 64 layers exceed local node capacity -> fail-closed
    cl.drop_node("ps4-pro-peer")
    try:
        cl.plan_layers(total_layers=64, layer_vram_mb=128, now_ms=400)
        raise AssertionError("Expected capacity failure")
    except RuntimeError:
        pass

    print("SELFTEST PASS")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Deterministic P3-01 MoE cache & P3-07 LAN cluster simulator.")
    ap.add_argument("--selftest", action="store_true", help="Run self-test suite and exit")
    args = ap.parse_args(argv)
    if args.selftest:
        return run_selftest()
    ap.print_help()
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
