# RFC: a dedicated PS4 inference appliance (headless Linux first, bare metal only if it pays)

Status: **draft for discussion** · Scope: PS4 Base/Slim/Pro running Garlic LLM · License of any code: GPL-3.0 (as upstream)

## TL;DR
Garlic LLM already runs Qwen3.5-9B on the PS4 GPU under Orbis. The open question is whether leaving Orbis
gives us **more usable memory** — enough to change what fits (longer context, larger LoRA adapters, a less
compressed 9B or a bigger model). It is **not** a plan to make the current model much faster: decode is
bound by GDDR5 bandwidth, which no OS change touches. We propose to **measure first**, in small gated steps,
and to use a **minimal headless Linux (kexec)** as the vehicle before considering true bare metal.

## Why memory, not speed (numbers from the Garlic fork)
| Fact | Value | Label |
|---|---|---|
| Direct-memory pool Garlic gets under Orbis (Base/Slim) | 4608 MiB pool, 4512 MiB usable limit | Measured |
| Used by 9B + MTP head + voice + 16 MiB LoRA arena | 4510 / 4512 MiB | Measured (v1.49) |
| 9B weights (4-bit) | 4.32 GiB | Measured |
| Decode, chat with MTP speculative decoding | ~44.7 tok/s median | Measured (v1.77) |
| Ceiling for one token per full weight read (176 GB/s ÷ ~4.64 GB) | ~38 tok/s | Calculated |
| Public LoRAs for Qwen3.5-9B that fit the 16 MiB arena | 2 of 60 scanned (19 refused for rank alone) | Measured |

MTP already beats the one-token-per-read ceiling by verifying several drafted tokens per pass, so OS overhead
is not what limits speed. What limits *capability* is the ~4.5 GiB box: almost every useful LoRA, a longer KV
cache or a larger model does not fit.

## Two paths, and why we start with Linux
- **Headless Linux via kexec** (kernel + initramfs + network + storage + patched Liverpool `amdgpu` + one
  `garlic-engine` binary). Reuses existing PS4 Linux work for Ethernet, storage, fan/thermals and GPU
  bring-up. Likely captures most of the memory prize. *Hypothesis to measure, not a promise.*
- **True bare metal** (no kernel). Requires our own drivers for the PS4 southbridge (network, storage,
  fan/thermal) and full GPU init and hang recovery. Only worth it if Linux leaves a measurable gap.

Hidden cost to budget either way: Garlic submits its GCN kernels through Orbis interfaces today. Under Linux
that layer must be rewritten (Vulkan compute via Mesa RADV, which targets this GPU generation, or direct
`amdgpu` command submission — to be validated; ROCm does not support this generation). The kernels can likely be
reused; the submission/synchronization layer is new work.

## Gates (each one decides whether the next is worth doing)
**Gate 0 — Entry.** For each firmware and board revision: does a working kexec/Linux chain exist? Public
payload collections currently list support up to firmware 13.02; later firmwares are unknown.
*Done when:* a table of console model × firmware × "Linux boots headless (yes/no/untested)" with links.

**Gate 1 — GPU compute under our control.** From Linux, run one known Garlic kernel (e.g. a 4-bit matvec)
with an exact checksum, 1,000 times in a row, no hangs, with fan and temperature readings logged.
*Done when:* script + logs reproducible by two different contributors on two consoles.

**Gate 2 — Memory headroom.** Measure GPU-usable memory under Linux with the 9B weights resident.
*Done when:* measured usable bytes, compared with the 4512 MiB Orbis limit, on at least Base and Pro.

**Gate 3 — Decision.** ≥ ~2 GiB extra, stable → build the appliance (storage, network, garlic-chat as the UI).
~1 GiB or unstable → keep improving inside Orbis (voice offload, KV tuning, weight/adapter streaming).

## How you can help
1. **Compatibility reports (Gate 0)** — anyone with a PS4: model (`CUH-xxxx`), firmware, and whether a
   Linux payload boots. No coding needed. Please do not post serial numbers, IPs or account data.
2. **Linux/GPU people (Gate 1)** — kexec chains for newer firmwares, Liverpool `amdgpu`/RADV compute.
3. **Garlic engine people (Gates 1–2)** — porting the kernel-submission layer, writing the checksum harness.

## Non-goals
Faster decode as a headline goal · anything related to games or piracy · replacing the Orbis build, which
stays the supported way to run Garlic.

## References
- fail0verflow PS4 Radeon patches: https://github.com/fail0verflow/ps4-radeon-patches
- PS4 Linux payloads: https://github.com/ArabPixel/ps4-linux-payloads
- postmarketOS PS4 notes: https://wiki.postmarketos.org/wiki/Sony_Playstation_4_(sony-ps4)
