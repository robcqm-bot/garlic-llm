<p align="center"><img src="docs/logo.svg" width="112" alt="Garlic LLM logo: a garlic bulb on a blue square"></p>

# Garlic LLM

**A 9-billion-parameter language model running on a PS4. Offline.**

Garlic LLM is a homebrew app for the PlayStation 4. It runs [Qwen3.5-9B](https://huggingface.co/Qwen) on the console's own GPU, with no PC and no internet while it runs. It also listens, talks, and runs the Python it writes.

> **This is a fork.** The original project is [leonardo-alegria/garlic-llm](https://github.com/leonardo-alegria/garlic-llm) by Leonardo Alegría, and the website, the downloads and the guide are his. This fork keeps the app and builds a local AI server on top of it: an authenticated API with LoRA adapters, retrieval (RAG), persistent memory, a firewall and a plugin channel, plus the PC tools to test, measure, back up and rebuild it. The fork has its own version line (currently **1.80**) and its packages are built from source. Its additions are listed under [What this fork adds](#what-this-fork-adds).

[Original website](https://garlicllm.dev) · [Download (original)](#install) · [Demo video](https://garlicllm.dev/#demo) · [Support the original author](#support)

![Garlic Studio, the fork's PC front end, connected to Garlic LLM on a PS4](docs/brand/studio-chat.png)

## What it does

| Feature | Details |
|---|---|
| **Text chat** | Qwen3.5-9B at 31–39 tokens/s, and up to 43 tokens/s on code. 16K-token context. |
| **Voice conversation** | Speak and it answers aloud (Chatterbox) in Spanish, English, Portuguese, Russian, Italian, French and German. |
| **Dictation** | Hold a button and talk instead of typing (Parakeet TDT 0.6B v3), in 25 European languages. |
| **Python mode** | Ask for a program. It writes MicroPython and the console runs it. |
| **Think mode** | The model reasons before it answers. Off by default; a thought takes about half a minute. |
| **Local API** *(fork)* | OpenAI-compatible chat API on your network, with an API key, streaming, LoRA adapters, RAG, memory and the other services below. |

Everything runs on the console. Nothing is sent anywhere.

Speeds were measured on a base/Slim PS4. On a PS4 Pro, chat runs at up to 45 tokens/s, and a native PS4 Pro mode reaches up to 56 tokens/s; that mode is not in the download yet. In voice mode the chat model runs at about 22 tokens/s, because the voice model takes the memory that speculative decoding uses.

The fork's own reference for version 1.78 (measured from a PC over the API, 30 requests, base/Slim PS4): **44.8 tokens/s** decoding and **16.4 s** to the first token on a long-context prompt. Prompt reading (prefill) costs about 13–15 ms per token. Versions 1.79 and 1.80 measured the same on the real console with `pc/console_regression.py`: 44.6–44.7 tokens/s decoding and 16.4 s to the first token.

## Garlic Studio

Garlic Studio is the fork's front end on the PC: a web app served on loopback that talks to the console's API and to the offline knowledge on the PC (SQLite FTS5 corpus, Kiwix ZIM library, on-console `.grag` packs). The API key stays in its memory and is never sent to the browser.

| Chat & RAG | Offline knowledge |
|---|---|
| ![Chat with retrieval and verifiable citations](docs/brand/studio-chat.png) | ![SQLite FTS5, Kiwix multi-ZIM and on-console .grag sources](docs/brand/studio-knowledge.png) |
| **LoRA experts** | **Console & telemetry** |
| ![LoRA arena, VRAM budget, routing simulator and expert catalogue](docs/brand/studio-experts.png) | ![Decode/prefill speed, MTP acceptance, thermal governor and memory](docs/brand/studio-console.png) |

Run it with Python 3 (standard library only) and open `http://127.0.0.1:8787`:

```
python pc/garlic_web.py --ps4-url http://<console-ip>:8080 --key-file <api-key.txt> --open
```

`--sqlite-index` points it at a knowledge corpus and `--kiwix-*` at a Kiwix library; `--allow-lan-bind` is needed to listen outside loopback. Code: `pc/garlic_web.py` and `pc/web/`; tests: `tests/garlic_web_test.py`.

Screenshots taken with a console on version 1.78; addresses and local paths are placeholders.

## What this fork adds

Status words: **Done** = built in by default and covered by tests; **Partial** = works, with the limit stated; **Off by default** = in the source behind a build flag (see [Experimental subsystems](#experimental-subsystems)).

### Model and inference

| Feature | Status | What it does |
|---|---|---|
| LoRA hot-swap | Done | Load, activate and retire LoRA adapters on the running 9B without restarting (`/v1/lora`). Adapters are checked (SHA-256, shape, rank ≤ 64) before they are staged. |
| Expert library and router | Done | A catalog of adapters ("experts") with a VRAM budget; a router picks one for a prompt and plans the swaps (`/v1/experts`, `/v1/router`). |
| Prompt-prefix reuse | Done | A request that continues the previous conversation only reads the new part of the prompt. *(The next version also discards that cache whenever the console chat or voice used the engine in between.)* |
| Adaptive speculative decoding | Partial | The MTP draft head runs with a fixed draft length. An adaptive controller (opt-in, `/data/garlic_spec_adaptive.txt`) was compared with it on the console in 1.80: 150 requests per mode over five prompt types, and every difference stayed within run-to-run noise (−1.4 % to +0.7 %). Fixed stays the default. |
| Unified KV cache | Partial | Journaled, persistent KV-cache modules with host tests. Since 1.79 they are wired into the app: `/v1/kvcache` can probe, capture, list and evict layer snapshots (measured on the console, SHA-256 verified). Using them to replace prompt reading is still pending evaluation. |
| Thermal governor | Partial | A hysteresis governor with thermal credits (`/v1/thermal`). It observes only. The console's temperature call fails on the firmware tested (12 of 12 attempts on 1.79), so the sampling thread stops after those failures and the governor works from values posted by hand; it has no real reading yet. |
| DualShock 4 feedback | Partial | Light-bar and vibration cues for the model's state (`/v1/ds4`). Since 1.79 it drives the console's pad (light bar and rumble calls accepted on the console); a direct look at the controller's light and vibration is still pending. |

### Knowledge and memory

| Feature | Status | What it does |
|---|---|---|
| On-console RAG | Done | Verified, disk-backed BM25 knowledge packs (`.grag`) queried on the console (`/v1/rag`); the PC tools build the packs. |
| Hybrid RAG pipeline (PC) | Done | `pc/rag_assistant.py`: a router decides whether a question needs retrieval, then fuses and reranks passages and answers with `[S1]`-style citations. Measured on a held-out set: 15 of 16 correct with RAG. |
| Persistent memory | Done | Owner-isolated memory entries you can put, query and delete (`/v1/memory`). |
| Offline knowledge library | Done | Tools to build a versioned offline corpus (Kiwix/ZIM, SQLite catalog) for the RAG packs (`pc/kiwix_library_tool.py`, `pc/knowledge_corpus.py`). |

### Security

| Feature | Status | What it does |
|---|---|---|
| API key | Done | Every request needs `Authorization: Bearer <key>`; constant-time check; no unauthenticated fallback. |
| Hardened HTTP layer | Done | Strict request parsing (no chunked bodies, conflicting lengths or folded headers), size limits, receive deadlines, bounded worker slots, cancellation on disconnect. |
| Semantic firewall | Done | Allow/deny policy by principal and capability, plus redaction of secrets, fail-closed (`/data/garlic_firewall.txt`). |
| Asymmetric auditor | Done | The CPU scans prompts, outputs, URLs and tool inputs before the GPU runs them (`/v1/auditor`). |
| Request provenance | Done *(next version)* | The last 64 requests with IP, User-Agent, method, path and status in `/v1/stats`; rejected and malformed requests also go to the log. |

### Extending it

| Feature | Status | What it does |
|---|---|---|
| Sidecar plugin API | Done | Firewall-gated IPC for CPU-side plugins with per-client permissions, quotas and rate limits (`/v1/sidecar`). Today the console answers `ping`, `capabilities` and `memory-query`. |
| Python SDK | Done | `pc/sidecar_sdk.py`: typed client for the sidecar API ([`docs/SIDECAR-SDK.md`](docs/SIDECAR-SDK.md)). |
| Background scheduler | Done | Queue background jobs that run only within a thermal-credit budget (`/v1/scheduler`). |
| Tool runtime | Done | Firewall-gated deterministic tools with confirmation and call limits (`/v1/tools`). Six tools exist (`echo`, `console_info`, `lora_status`, `thermal_status`, `rag_query`, `memory_query`), and since 1.79 `tools` in a chat request is shown to the model. Running a tool through `/v1/tools` is denied until `/data/garlic_firewall.txt` allows it (example: `docs/garlic_firewall.example.txt`). |

### Operations (PC side)

| Feature | Status | What it does |
|---|---|---|
| Benchmark and observability | Done | `pc/bench.py` (time to first token, tokens/s, inter-token latency) and the figures in `/v1/stats`. |
| Console regression | Done | `pc/console_regression.py` checks a new version on the real console (health, auth, chat, streaming, LoRA, RAG, decode speed and prefill time against a stored baseline, soak). A failure blocks a release. |
| Rollback and backup | Done (watchdog pending) | `build_chat.py --upload` keeps earlier packages in `/data/pkg/previous/`; `pc/backup_data.py` backs up, verifies and restores adapters, configuration and the key. See [`docs/RECOVERY.md`](docs/RECOVERY.md). |
| Reproducible model route | Partial | Hashes of every model input and output, a pinned Hugging Face revision, and `pc/model_pipeline.py steps|repro`, which rebuilds the GPU kernels and the tokenizer byte for byte. A full rebuild of the weights from the source checkpoint has not been demonstrated. See [`docs/MODEL-PIPELINE.md`](docs/MODEL-PIPELINE.md). |
| PC worker | Done | `pc/garlic_worker.py` sends summarizing, extraction and test-drafting jobs to the console from the command line. |
| Diagnostics | Done | `pc/console_diagnostics.py` collects the console's logs and state into one folder. |
| Structural health | Done | The app source is split into modules under 60 KB, and the experimental subsystems are off by default. |

### Experimental subsystems

These are in the source with host tests but **off by default**. A default build leaves their code and their routes out, and the served `/openapi.json` lists only what the build contains. To try one, add `-DGARLIC_EXPERIMENTAL_<NAME>` to `CFLAGS` in `build.py`.

| Flag | Subsystem | Route |
|---|---|---|
| `SOFA` | Multi-user mode: one session per controller | `/v1/sofa` |
| `TIME_TRAVEL` | KV-cache snapshots and timeline rollback | `/v1/time-travel` |
| `DUPLEX` | Full-duplex voice with barge-in (live capture is fail-closed) | `/v1/voice/duplex` |
| `MOE` | Mixture-of-experts streaming cache planner | `/v1/moe` |
| `CLUSTER` | Planner for a LAN cluster of PS4 and PS4 Pro | `/v1/cluster` |
| `GAME_GEN` | Sandboxed game-content generation (dialogue, quests, lore) | `/v1/game-gen` |
| `GAMEPLAY` | Offline gameplay notes index | `/v1/gameplay` |
| `WORM` | Hash-chained, HMAC-signed append-only audit archive | `/v1/audit/worm` |
| `LOOP` | Research: run a block of middle layers 1–3 times without training (`"loop"` field of a chat request; context 8192, no speculative decoding). Built apart with `python build_chat.py --experimental LOOP`; measured with `pc/loop_eval.py` | `/v1/chat/completions` |

The status of every planned item, with the commit or file that backs it, is in [`docs/design/BACKLOG-V1.1-ESTADO.md`](docs/design/BACKLOG-V1.1-ESTADO.md) (Spanish).

## Requirements

- A PS4, PS4 Slim or PS4 Pro running [GoldHEN](https://github.com/GoldHEN/GoldHEN). The original app works on firmware 9.00, 9.04, 11.00, 11.52, 12.02, 12.50 and 14.00.
- About 6 GB of free space, or 12 GB if you copy the package to the console's own disk before installing it.
- To use your voice: any ordinary microphone the console recognises.

Other firmware versions are not tested yet. If you try one with the original app, please [open an issue upstream](https://github.com/leonardo-alegria/garlic-llm/issues) with the result.

## Install

The ready-made package is the original project's:

1. Download the all-in-one package (about 5.7 GB, models inside) from [Hugging Face](https://huggingface.co/garlic-llm/garlic-llm-ps4).
2. Copy the PKG to the console and install it like any other homebrew package (*Settings → Debug Settings → Game → Package Installer*).
3. Open **Garlic LLM** from the home screen. The first screen loads the model; after that it needs no PC and no connection.

**Updating.** Download the new package and install it over the old one. The models are inside, so there is nothing else to copy.

**This fork's version** is not published as a download: [build it from source](#build-from-source). It uses the same model files.

## Controls

**Chat**

| Button | Action |
|---|---|
| ✕ | Type a message |
| □ (hold) | Dictate a message; release to finish |
| ○ | Stop the answer |
| △ | New chat |
| ↑ ↓ or left stick | Scroll |
| L1 | Voice mode |
| R1 | Run the Python program in the last answer |
| R3 or touchpad | Think mode on / off |
| L3 | [API](#api) on / off |
| L2 / R2 | Temperature down / up |

After dictating, choose what to do with the text: ✕ send, △ edit, □ record again, ○ discard.

**Keyboard**

| Button | Action |
|---|---|
| ✕ | Type the selected key |
| □ | Delete (hold to repeat) |
| △ | Space |
| L1 | Shift |
| R1 | Emoji |
| L2 (hold) | Dictate and add the text |
| R2 | Send |
| ○ | Close |

**Voice mode:** hold □ to talk (this also interrupts the answer), △ starts a new chat, ○ leaves voice mode.

The interface follows the console's language: English, Spanish, Portuguese or Russian.

## How it works

A PS4 gives homebrew no compute API and no machine-learning library, so Garlic LLM talks to the GPU directly.

- **Compute kernels.** The model's operations (matrix products over 4-bit weights, attention, normalisation) are OpenCL C kernels compiled by LLVM for the console's GCN architecture. They are in [`shaders/`](shaders/).
- **Hand-written command buffers.** The app dispatches those kernels by writing PM4 packets itself, the low-level commands a graphics driver would normally generate.
- **Speculative decoding.** Qwen3.5's own MTP head drafts up to two tokens ahead, and the full model verifies them in one pass.
- **Custom Q4 and Q3 weights.** The 9B is stored in two formats made for these kernels. Q4 holds 4-bit weights and is used for most matrices and the output head. Q3 holds 3-bit weights (about 3.5 bits each with their scales) and is used for the two largest matrices of each layer, the MLP's gate and up projections. Storing everything in Q4 would take about 384 MiB more, which the console does not have free.
- **4-bit attention cache.** The attention cache is quantized to 4 bits too, which is how a 16K context fits.
- **LoRA on the GPU** *(fork)*. Adapter deltas are applied by their own kernels (`shaders/lora.h`) on top of the quantized weights, in a fixed memory arena, so an adapter can be swapped without reloading the model.
- **GPU-visible memory.** The weights live in "Garlic" memory, the PS4's name for the memory the GPU reads directly. That is where the project's name comes from.
- **The rest is plain C.** The tokenizer, the user interface, the text renderer, the audio path and the API server run on the CPU. Python programs run on an embedded [MicroPython](https://micropython.org).

The app is built with the open-source [OpenOrbis](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) toolchain. The original techniques, measurements and dead ends are written up in a 147-page guide by the original author, [*Nine Billion Parameters on a PS4*](https://ko-fi.com/s/5d8050b149).

## API

Garlic LLM can serve an OpenAI-compatible API on your network, so that your own programs and apps use the model on the console. It is off until you turn it on.

**Set a key first.** Put a secret in `/data/garlic_api_key.txt`: 1–248 visible ASCII characters without spaces (trailing spaces/CR/LF are trimmed; files over 1024 bytes are rejected). Use a random secret, for example 32 random bytes as hex. A missing, unreadable or invalid file keeps the API off. The key is read when the API starts and stays fixed until the app restarts.

**Turn it on.** On the chat screen, press **L3** (click the left stick). The top of the screen then shows where the API listens, for example `API · 192.168.x.x:8080`. L3 again turns it off, and the app remembers the choice. If the screen shows `API · :8080`, the app could not read the console's address: it is in *Settings → Network → View Connection Status*.

**Use it.** Point any OpenAI client at `http://<console-ip>:8080/v1`:

```bash
curl http://<console-ip>:8080/v1/chat/completions \
  -H "Content-Type: application/json" \
  -H "Authorization: Bearer YOUR_API_KEY" \
  -d '{"messages":[{"role":"user","content":"Hello"}],"max_tokens":128}'
```

**Routes** (all need the key, except `OPTIONS` preflight):

| Route | Purpose |
|---|---|
| `POST /v1/chat/completions` | Chat completion; `stream: true` for server-sent events |
| `GET /v1/models`, `GET /models` | The model |
| `GET /health` | `"status":"ok"` and `api_job_state`: `idle`, `queued` or `running` (API jobs only) |
| `GET /v1/stats` | Session figures: tokens, tokens/s, prefill and decode timings by outcome, memory-pool readings, prompt-cache hits, and (next version) the recent-requests log |
| `GET /openapi.json`, `GET /` | The OpenAPI 3.1 description of this build |
| `GET /v1/lora`, `POST /v1/lora/activate`, `POST /v1/lora/deactivate` | LoRA adapters |
| `GET /v1/experts`, `POST /v1/experts/route`, `POST /v1/experts/reload` | Expert catalog and swap planning |
| `GET`/`POST /v1/router` | Execution tier and LoRA policy for a prompt |
| `GET`/`POST /v1/rag` | On-console knowledge packs |
| `GET`/`POST /v1/memory` | Persistent memory |
| `POST /v1/sidecar`, `POST /v1/sidecar/reload` | Plugin channel and its policy reload |
| `GET`/`POST /v1/auditor` | CPU auditor |
| `GET`/`POST /v1/scheduler` | Background jobs |
| `GET`/`POST /v1/thermal` | Thermal governor |
| `GET`/`POST /v1/tools` | Tool runtime |
| `GET`/`POST /v1/ds4` | Controller feedback cues |

The full surface, experimental routes included, is described in [`chat/assets/openapi.json`](chat/assets/openapi.json).

**Behaviour**

- One request runs at a time, and the chat screen is busy while it does: it says that a request is being answered, and ○ stops the reply (the client gets what was written so far, with `finish_reason: "length"`). Requests wait while the keyboard, voice mode or a Python program is open.
- Replies are generated the way the chat generates its own, speculative decoding included. Reasoning is off, and only `n = 1` is supported. `logprobs` and similar parameters are ignored. Tool calls written by the model are extracted, but the `tools` you send are not yet shown to the model.
- A request is a conversation of its own, so the one on the console's screen is cleared.
- A connection reset or fatal receive error cancels a chat still waiting in the queue. Active requests check before and after prefill and between decode steps. In-flight GPU work finishes before cancellation is observed; later work and the response are skipped.
- `/v1/stats` prefill timings: `api_prefill_attempts` counts engine calls; `api_prefill_seconds`, `api_prefill_failed_seconds` and `api_prefill_cancel_seconds` hold durations by outcome. The `memory.*` readings are SDK pool figures, not free system RAM or free GPU memory.

## Build from source

You only need this to change the app. The build scripts are written for Windows.

**Tools**

- Python 3 with `numpy` and `Pillow`.
- The [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) in `toolchain/OpenOrbis/PS4Toolchain/`.
- [Zig](https://ziglang.org) 0.13.x in `toolchain/zig/`. Its bundled clang compiles both the C code and the GCN kernels. (Newer versions, 0.15 and up, inject their own FreeBSD libc headers, which clash with the build's `-fshort-wchar`.)
- The .NET runtime in `toolchain/dotnet/`, for OpenOrbis' package tool (a `dotnet` on the PATH does too).

To keep the tools somewhere else, set the `GARLIC_TOOLCHAIN` environment variable to that folder.

**Build the app**

```bash
python build_chat.py
```

This writes the PKG to `build/chat/`. Options: `--upload` also copies the package to the console over FTP (set `PS4_IP` to the console's address and start GoldHEN's FTP server; earlier packages are moved to `/data/pkg/previous/`), `--full` puts the model files inside the package, `--4b` builds the smaller Qwen3.5-4B app. Any other argument prints the help instead of building.

The app's data files (fonts, tokenizer tables, compiled kernels) are already in `chat/assets*`, so a build does not need the scripts in `pc/`.

**Releasing a version (fork workflow).** Build and upload, install on the console, then run `python pc/console_regression.py --expect-version <v>`; with every check passing, `--record-baseline` stores the new reference in `pc/regression_baselines/`.

**Model files**

A plain build keeps the weights outside the package. The app looks for each of these files first inside its package (`/app0/models`) and then in `/data` on the console:

| File | Size | Contents |
|---|---|---|
| `qwen3.5-9b-q4s.bin` | 4.32 GiB | Qwen3.5-9B |
| `qwen3.5-9b-mtp.bin` | 0.20 GiB | The MTP head for speculative decoding |
| `parakeet-v3-q4i.bin` | 0.33 GiB | Speech to text |
| `chatterbox-t3.bin` | 0.29 GiB | Text to speech, first stage |
| `chatterbox-s3gen-mf.bin` | 0.09 GiB | Text to speech, second stage |

The code can also build a smaller app with Qwen3.5-4B (`--4b`, weights in `qwen3.5-4b-q4i.bin`). It has no speculative decoding and is not released as a package.

Download them from [Hugging Face](https://huggingface.co/garlic-llm/garlic-llm-ps4). `python pc/upload_model.py <file>` copies a file to `/data` on the console. To build the all-in-one package instead, put the files in `models/` and add `--full` to the build command.

The scripts that made them from the original checkpoints are in `pc/`, and each one's header describes its inputs and the file format it writes. The first conversion of the Qwen models (`pc/modal_qwen35*.py`) runs on [Modal](https://modal.com), on machines with 32 to 64 GB of memory. `python pc/model_pipeline.py steps` lists every step and what it needs; `verify` checks the hashes of the files you have.

**Repository layout**

| Path | Contents |
|---|---|
| `chat/` | The app: engine, user interface, tokenizer, voice, Python runner, API server and its services |
| `chat/py/` | MicroPython and its port to the console |
| `shaders/` | The GPU kernels |
| `pc/` | Model converters, NumPy reference implementations, data-file builders, and the fork's tools (regression, bench, backup, RAG, SDK, worker) |
| `tests/` | Host tests for the parts of `chat/` without console calls and for the PC tools; `run.py` runs them all |
| `docs/` | Design notes, validation receipts and measurements |
| `build_chat.py` | Builds the PKG |

**Host tests.** The protocol, security, telemetry and service code runs anywhere, and its tests do too:

```bash
python tests/run.py
```

`pc/bench.py` measures a console from outside (time to the first token, tokens/s, inter-token latency) over the API, once it is on:

```bash
python pc/bench.py --base-url http://<console-ip>:8080 --key YOUR_API_KEY --runs 5 --out report.json
```

Each run records `/health` before and after, failed requests included, in a bounded time budget outside the timed window; `idle` is not a readiness guarantee.

## Troubleshooting

- **"Couldn't start".** A model file is missing or incomplete. Install the package again. With a build from source, check the files in `/data` against the table above (`python pc/model_pipeline.py verify` checks local copies).
- **Dictation hears nothing.** Check that the console sees your microphone, and keep □ held while you speak.
- **A new version misbehaves.** Reinstall the previous package from `/data/pkg/previous/` (see [`docs/RECOVERY.md`](docs/RECOVERY.md)).
- **Anything else.** The app writes a log to `/data/ps4ai_log.txt`; `python pc/console_diagnostics.py --output <folder>` collects it with the console's state. Problems with the original app go to the [original project's issues](https://github.com/leonardo-alegria/garlic-llm/issues); please report there only what also happens with the original app, since this fork's additions are not part of it.

## Questions

**Does it need internet?** No. The model, the voices and the speech recognition run on the console. The API only listens on your local network, and only when you turn it on.

**Does it run on a PS4 Pro?** Yes, at up to 45 tokens/s. The Pro runs Garlic as if it were a base PS4. A native PS4 Pro mode, which uses the Pro's full GPU, reaches up to 56 tokens/s; it is not in the download yet.

**And on a PS5?** No. Garlic LLM is written for the PS4's GPU and system software.

**Can it harm my console?** It is an ordinary homebrew app and contains no exploit. It needs GoldHEN, which you install at your own risk.

**Is this the first AI on a PS4's GPU?** The original author found no earlier public project that runs a language model on the PS4's GPU. If you know of one, please [open an issue upstream](https://github.com/leonardo-alegria/garlic-llm/issues).

## Support

Garlic LLM was created by Leonardo Alegría and is free and open source. If you want to see more of it (more consoles tested, faster kernels), you can help fund his work:

- [PayPal](https://www.paypal.com/donate/?business=leonardoalegria2002%40gmail.com&currency_code=USD)
- [Ko-fi](https://ko-fi.com/leonardoalegria)
- Buy the guide, [*Nine Billion Parameters on a PS4*](https://ko-fi.com/s/5d8050b149) (PDF, pay what you want from 19 USD)

Bug reports and test results from other consoles help just as much.

## Licence and credits

The app's code is licensed under the [GNU General Public License v3.0](LICENSE), as is this fork's. The models and third-party components keep their own licences:

| Component | Author | Licence |
|---|---|---|
| Qwen3.5-9B and Qwen3.5-4B | Alibaba Qwen | Apache-2.0 |
| Chatterbox (text to speech) | Resemble AI | MIT |
| Parakeet TDT 0.6B v3 (speech to text) | NVIDIA | CC-BY-4.0 |
| MicroPython | The MicroPython project | MIT |
| Twemoji | Twitter, Inc. and other contributors | CC-BY-4.0 |
| Fonts: Selawik, Noto, Arimo, Inconsolata, Cascadia Mono | Their authors | SIL OFL 1.1 |
| DejaVu Sans | Its authors | Bitstream Vera licence and public domain |

The complete notices are in [`CREDITS.md`](CREDITS.md) and ship inside the app.

Garlic LLM is built with the [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) and runs on consoles with [GoldHEN](https://github.com/GoldHEN/GoldHEN). Both are third-party projects by their own authors, and Garlic LLM would not exist without them.

## Contact

Garlic LLM was created by [Leonardo Alegría](https://www.linkedin.com/in/leonardoalegria/). Questions, collaborations and press about the original project: [leo@garlicllm.dev](mailto:leo@garlicllm.dev). Bugs and test results of the original app go to [its GitHub issues](https://github.com/leonardo-alegria/garlic-llm/issues).

---

Not affiliated with or endorsed by Sony Interactive Entertainment. PlayStation and PS4 are trademarks of their owners.
