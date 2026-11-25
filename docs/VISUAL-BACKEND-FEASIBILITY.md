# Native visual backend feasibility (s076)

Garlic's Qwen adapters change language-model weights; they cannot be attached to
an image/video diffusion model. The existing prompt/storyboard JSON probes remain
language-stage tests, with zero rendered artifacts. A renderer must produce and
verify actual image/video bytes before visual capability can be claimed.

This study preserves the native Orbis/GCN product direction. No companion/cloud
renderer has been selected, installed or substituted for console generation.
No new dependency was linked to Garlic and no visual weights were downloaded.

## Concrete source findings

[stable-diffusion.cpp](https://github.com/leejet/stable-diffusion.cpp) is a C/C++
GGML-based implementation with image/video and LoRA APIs. Pinned commit
`79dc7ca9074d79419a46380cdb95a4524db9b74c`, actual tree
`4c6cc59dff36eb8f002a0a38f97be4089ab1bb5f`. Seventeen selected source/config/card
files were downloaded boundedly and verified by Git blob; receipts under
build/hardware-s076. Header exposes sd_generate_image/sd_generate_video;
these functions are not provided by Garlic's current engine.

The pinned CMake file requires C++17 and links GGML. This is not a drop-in C99
adapter. Its UNet configuration explicitly handles SD1/SD2 Tiny variants by
changing residual blocks to1 and channel multipliers to1,2,4. Thus Tiny-SD has a
concrete source lead, not just a name-based size guess. Full model detection,
format conversion, dependency compatibility and inference are still unverified.

The installed OpenOrbis SDK contains libc++ headers and libraries. A compile-only
probe including vector, mutex, thread, filesystem and the actual diffusion C API
failed with the unmodified feature-macro flags (nanosleep/locale declarations).
The same strict C++17 btver2/FreeBSD-target probe passed with -D_GNU_SOURCE.
This proves only compilation of that small translation unit. It does not prove
linkage, GGML operation, threading/filesystem behavior, CPU ISA suitability,
GPU submission or usable inference speed on PS4.

## Model and memory preflight

Exact upstream revisions and per-file SHA256 are retained in
validation/visual-backend-preflight.json. Serialized text-encoder+UNet+VAE sizes:

| Model | Serialized component bytes | Distinction |
| --- | ---: | --- |
| SD1.5 | 2,132,605,510 | Selected FP16 safetensors; SD1.x LoRA architecture lead |
| Tiny-SD | 1,060,519,363 | Published component .bin files; no safe tensor import performed |
| SD-Turbo | 2,580,060,470 | Selected FP16 safetensors; SD2.1 lineage, not SD1.5 LoRA geometry |

Sources: [SD1.5](https://huggingface.co/stable-diffusion-v1-5/stable-diffusion-v1-5),
[Tiny-SD](https://huggingface.co/segmind/tiny-sd),
[SD-Turbo](https://huggingface.co/stabilityai/sd-turbo). Tiny-SD's card declares
CreativeML OpenRAIL-M; SD-Turbo's card links its use/license terms. Do not inherit
Apache licensing or base compatibility from Garlic's Qwen adapters. Exact model,
engine, third-party and LoRA notices must be reviewed before integration.

These byte sums are file sizes, not allocated RAM or peak VRAM. They exclude
activation/scheduler/conversion buffers, allocator overhead, image encoding,
optional safety components and the current LLM's resident allocations. Never
claim simultaneous LLM+diffusion fit from them. A hypothetical dense FP32
self-attention score tensor at batch2,8heads,4096spatial tokens alone is
1,073,741,824 B. That is a calculated illustration, not measured peak or a lower
bound on an implementation using tiled attention.

Configuration differences matter: SD1.5 has four320/640/1280/1280 stages,
2residual blocks and768 context; Tiny-SD has three320/640/1280 stages,
1residual block and768 context; SD-Turbo has1024 context. Arbitrary SD1.5 LoRAs
may reference layers missing from Tiny-SD. No silent skipping/pruning of an
adapter can qualify it as the original expert. Check every target and actual
base before importing visual LoRAs. The existing Qwen geometry scanner does
not validate these architectures.

## GPU and video gap

A source search found existing1D audio convolution/GEMM support in engine_s3g.inc,
not a verified general2D convolution, GroupNorm, spatial diffusion attention,
VAE decoder or image-model lifecycle. This is a source inventory limit, not proof
that no helper anywhere can be reused. GGML Vulkan/OpenCL support upstream does
not establish an Orbis GNM backend. Console timing and peak direct/flexible memory
measurements are required; no desktop timing may stand in for them.

The official [Wan2.1 repository](https://github.com/Wan-Video/Wan2.1) reports8.19GB
VRAM for its1.3B example without quantization optimization. That example does not
fit our4512MiB direct pool as stated. It does not prove every quantized/staged
video implementation impossible; it establishes that a native video port needs
its own complete weight, activation, temporal-cache and timing plan. A storyboard,
slideshow or independent still-frame sequence is not equivalent to a temporal
generative video model. Video remains in scope and unimplemented.

## Ordered implementation gates

1. Preserve native placement. Audit/pin the full dependency graph and licensing;
   establish minimal linked GGML CPU operations under OpenOrbis and host references.
2. Measure independent2D convolution, normalization, spatial attention and VAE
   operators before selecting/reusing native GCN kernels. Prove numerical behavior
   and allocation lifetimes; retain current GPU ambiguous-submit protections.
3. Design an explicit mode switch and resource ownership before attempting model
   coexistence. No unmeasured unload/reload, memory reuse or GPU-pending release.
4. Complete one native image end to end with source/model/output hashes, seed,
   dimensions, peak memory, timing and inspected pixels. This is an initial
   milestone, not completion of the requested visual specialist capability.
5. Evaluate compatible image LoRAs against the same base/prompts/seeds, including
   quality and regressions, then add temporal generation and verify a real video
   artifact and motion quality. Track creators without auto-adopting revisions.

The source watcher now covers ten sources. Visual-engine tracking is intentionally
scoped to five files and excludes the GGML submodule/backend internals; it is not
complete transitive dependency tracking. Four new metadata baselines adopted no
weights. Live10/10 unchanged, watcher7unit tests passed. Host runtime remains
unchanged; the latest full79/79 and API1047/0 results are reused from unchanged
runtime/tools at PR58 rather than represented as a new rendering test.

## Follow-up s077

The pinned GGML CPU dependency now builds statically for OpenOrbis after one
optional-header guard. A native2D-convolution/GroupNorm probe links; equivalent
host graphs pass2048checks and reject a deliberately changed kernel. Native
execution and full rendering remain pending. See GGML-ORBIS-PROBE.md.
