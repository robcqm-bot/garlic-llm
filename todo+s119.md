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

1. **Usuario**: prueba diferencial del mouse (cuando el worker termine) → diagnóstico
   final según log.
2. **Al terminar el worker**: leer `garlic-report.md` nuevo y `status.json finished=true`;
   consolidar hallazgos de los 206 tasks nuevos (H 44/183, J 0/53 y pool crecido).
3. **Usuario**: sideload APK garlic-chat (release `s002` firmado preferible — permite
   updates futuros sin reinstalar) y pruebas contra 1.75.
4. v2 garlic-chat: Perfil Proxy TLS con cert pinning.
