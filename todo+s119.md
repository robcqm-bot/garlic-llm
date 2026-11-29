# Continuidad s119 — 1.75 instalado y verificado, beacon de mouse disparado, worker nocturno reanudado; garlic-chat s002 release firmado

Fecha: 2026-11-29
Commit base: `b397dab` (`main`; sin cambios de código en garlic-llm esta sesión — commit hermano `d5c4c59` en garlic-chat)

## 1.75 en la consola (`Medido`)

- El usuario instaló **1.75** y está corriendo: `GET /` → `info.version = 1.75`,
  `/health` → `{"status":"ok","api_job_state":"idle"}`.
- Log fresco (`/data/ps4ai_log.txt`, vía FTP) del arranque actual:
  - t=1.44: `native input: module load keyboard 0x0, mouse 0x0` + módulos `0x98/0x99`.
  - t=47.5: `native keyboard: opened 17433856`, `native mouse: opened 722176`.
  - t=96.2: **`native mouse: opened but no live samples for 15s (device silent/disconnected)`**
    — el beacon nuevo de 1.75 funcionó y delata el caso "device gris bajo handle".
    **Cautela**: si nadie tocó el mouse desde el arranque, el beacon también se dispara
    (leer 0 muestras incluye "nadie lo movió"). Falta la prueba diferencial.

## Diagnóstico mouse — estado y siguiente paso (pendiente del usuario)

- Handle abierto, 0 muestras en 15 s. Prueba diferencial pendiente:
  1. Mover el mouse / clics normales ~10 s → releer log: si siguen 0 muestras, el
     servicio o el hardware están grises (reinicio completo de consola / otro puerto USB).
  2. Hold clic central ~1 s → si hay muestras y `ps_button: clean exit` no aparece,
     inspeccionar `input_map_mouse` (bit `mouse_buttons & 4`).
- **No probar el exit mientras corre el worker nocturno** (mataría la sesión; tiene
  checkpoint, pero evita romperla).

## Worker nocturno reanudado (`Medido`)

- `run_overnight.py` relanzado (pid vivo, log `resume-s119-stdout.log`). El pool
  regenerado creció **604 → 618 tareas** (docs nuevos desde s107); reanudó desde
  `garlic-results.jsonl` sin reejecutar nada: 412 → 435+ durante la sesión,
  `failed_attempts=0`, ~33 s/tarea, ETA ~1.7 h. `status.json` es el indicador vivo.

## Suite host (`Medido`)

- `tests/run.py`: primera pasada **104/105** y segunda **103/105**; los dos fallos son
  ambientales, verificados verdes aislados:
  - `api_run_test.c`: `Permission denied` escribiendo `build\api_run_test.exe` (lock
    Windows preexistente, documentado desde s060). Workaround aplicado: binario alterno
    `build/hardware-s119/api_run_test_s119.exe` → **1064 checks, 0 failed**.
  - `tests/sampling_campaign_test.py`: selftest `timeout=60` reventó bajo carga
    concurrente (gradle R8 + worker). Aislado: **47 tests OK** (76 s — rozando los
    timeouts; no es un fallo de código, pero margen estrecho si la máquina está ocupada).
    **Fix aplicado (autorizado por el usuario)**: `timeout=60 → 120` en los dos
    `run_cli` de [tests/sampling_campaign_test.py](tests/sampling_campaign_test.py);
    reverificado 47 OK en 78.7 s.

## garlic-chat s002 (commit `d5c4c59`, repo hermano)

- Build release firmado con keystore propia **fuera del repo**
  (`garlic-chat-buildenv\keystore\`: `garlic-chat-release.jks` RSA-4096 +
  `keystore.properties` condicional). APK release 22.8 MB (−34 % vs debug), firma
  verificada con apksigner (cert SHA-256 `bb8b73cc...55fe6`), copia estable
  `garlic-chat-debug-s001.apk` / `garlic-chat-release-s002.apk` en buildenv.
- Skill [[garlic-chat-buildenv]] actualizada (layout keystore, receta release+apksigner,
  trampas 7-8: `java.util.Properties` en .kts, JAVA_HOME para apksigner).

## Pendiente (en orden)

1. **Usuario**: prueba diferencial del mouse (consola idle desde el cierre del worker) →
   diagnóstico final según log.
2. **Usuario**: sideload APK garlic-chat (release `s006`, misma firma que s002-s005) y
   pruebas contra 1.75: chat (markdown, razonamiento, stop, tokens, 503), panel Expertos
   (ahora con banco poblado), RAG (buscar y adjuntar), Proxy TLS (opcional).

## Cierre del worker nocturno (`Medido`, 2026-11-29 23:26 UTC)

- **619/619 tareas, 0 pendientes, finished=true** (pool creció 604→618→619 con docs
  nuevos; `total_cloud_tokens_offloaded` 1,187,717 en la sesión; ~62 s/tarea promedio).
- **5 fallos transitorios de red, todos reintentados con éxito**: `hdridx-lora` y
  `harden-pyrun` (10054 conexión cerrada), `harden-quant_budget` (10060 timeout),
  `harden-ru_stress` y `harden-sha256` (10061 rechazada). Patrón cerrada→timeout→
  rechazada→recuperada **sin reinicio de la app** (uptime del proceso 118+ min en
  /v1/stats al revisar): capricho del enlace ICS/PC↔PS4, no crash. El reintento final
  (relanzar `run_overnight.py`) cerró el pool completo.
- Informe por bloques en `build/overnight-s107/reports/*.md` + índice
  `garlic-report.md` (A contratos HTTP, B drafts de tests, C riesgos, D drafts
  P2/P3, E índice de headers, F auditoría de pc/, G cobertura de tests, H KB de
  docs, I deep-dives P3, J endurecimiento de chat/*.c).

## Banco de expertos repoblado en consola (`Medido` E2E)

- Catálogo vacío detectado por el panel (s004) → repoblado con el banco validado
  del PR-30: **3 especialistas hw_validated** (`qwen35-9b-terse` 0.16 MiB
  +16.67% qbps, `chaincheck-judge` 6.25 MiB, `chart-qa-real` 12.5 MiB; arena 16 MiB).
  Pares desde `build/hardware-s060/candidates/pair/` (sha256 de bins **idénticos**
  a los del catálogo `expert-catalog-3spec-149.json` reutilizado sin regenerar).
- Vía FTP: 6 archivos de par **planos en `/data/`** (`/data/<nombre>.lora.{json,bin}`,
  como la API key) + catálogo renombrado a **`/data/garlic_experts.json`**
  (trampa: el FTP sube con el nombre que le des; el rename crudo
  `RNFR/RNTO` con paths absolutos funciona — el delete da 550).
- `POST /v1/experts/reload` → `loaded: 3, rejected: 0` (el reload solo reconstruye
  metadatos y sincroniza flags; **ni staging ni activación** — verificado en
  `api_experts_reload`).
- **Activación E2E verificada**: `POST /v1/lora/activate {name:"qwen35-9b-terse"}`
  → `{"ok":true,"active":"qwen35-9b-terse"}`, staging bajo demanda (registry
  `active`, arena used 0.16 MiB, high water 0.16 MiB) — **sin reinicio de app**.
  Desactivado limpio (`active: null`) y consola `idle` para la prueba del mouse.

## garlic-chat s002-s006 (commits `d5c4c59`, `4566f7a`, `97d66c5`, `7154f60`, `bf2b2de`)

- s002 release firmado (keystore fuera del repo), s003 Perfil Proxy TLS con cert
  pinning (E2E TLSv1.3 contra la PS4), s004 panel expertos/LoRA con simulador de
  routing (`explicitNulls=false`: el server da 400 con null), s005 markdown propio
  (34/34 tests), s006 RAG BM25 con adjuntar-al-mensaje (**38/38 tests**). APKs con
  la misma firma → sideload acumulativo sin desinstalar. Detalles en
  `garlic-chat/todo+s00{2..6}.md`.
