# Continuidad s117 — Fix Salida Limpia a Home PS4 (`sceSystemServiceLoadExec("exit")`) y Subida PKG 1.74

Fecha: 2026-11-28
Commit base: `8454124` (`main`)

## Diagnostico en Consola y Hallazgo Negativo (`Medido`)

Al inspeccionar `/data/ps4ai_log.txt` por FTP tras el reporte de freeze + pantalla azul al pulsar el boton central del mouse:
- `[garlic  108.167] ps_button: navigating to PS4 Home (keyboard/mouse fallback)`
- La llamada `sceSystemServiceNavigateToGoHome()` en una `BigApp` (`APP_TYPE=1`) congelo momentaneamente la consola y disparo el dialogo de error azul de PS4, recuperandose en el mismo proceso a los ~83 s (`[garlic 191.030]`, protegido de bucle infinito por `blocked=1`).
- **Hallazgo negativo (`Medido`)**: `sceSystemServiceNavigateToGoHome()` NO es seguro como retorno desde una `BigApp` (`APP_TYPE=1`) sin daemon ShellUI; el handshake oficial de salida limpia de una `BigApp` al XMB/Home de PS4 es **`sceSystemServiceLoadExec("exit", NULL)`**.

## Solucion en `1.74`

- Actualizado [chat/ps_client.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/ps_client.c):
  - Cuando no hay daemon externo (`/data/garlic_ps.running`), exige **pulsacion sostenida de `0.6 s`** en **`Win`**, **`Pause/Break`** o **clic central del mouse** (evitando disparos accidentales al mover/pulsar la rueda del scroll) y ejecuta `sceSystemServiceLoadExec("exit", NULL)` con guarda de disparo unico (`exit_sent = 1`).
  - Conserva intacta la ruta UDP `GPS1` (`127.0.0.1:17893`) si existe `/data/garlic_ps.running`.
- Version de [build_chat.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build_chat.py) y [openapi.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/assets/openapi.json) elevada a **`1.74`** (acumula tambien las respuestas completas sin recorte de `1.73`).

## Evidencia y estado

### Medido
- **Suite host completa tras editar `chat/ps_client.c`**: `python tests/run.py --build-dir build/hardware-s117/host-suite` -> **`105/105 tests passed`**.
- **Build y subida FTP `1.74`**: `python build_chat.py` -> `exit 0`, respaldo [Garlic-LLM-1.74.pkg](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/chat/Garlic-LLM-1.74.pkg) (**`41,746,432` bytes**, `sha256: eabbcc82cf3f4451ed2ebe5658c764a6cb9709d101e3567baf50bca94f93c3f7`) y transferencia FTP a **`/data/pkg/Garlic-LLM-1.74.pkg`** (`remote_bytes=41746432`).
- **Worker nocturno pausado con checkpoint**: `412` tareas exitosas de `604` en [garlic-results.jsonl](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/overnight-s107/garlic-results.jsonl) (`814,295` tokens descargados de la nube).

### Pendiente
- Instalar `/data/pkg/Garlic-LLM-1.74.pkg` directo en PS4, verificar que mantener `0.6 s` `Win` / `Pause` / `Clic central` sale limpiamente al Home Screen sin pantalla azul y verificar la mejora cualitativa de respuestas de `1.73`/`1.74`; luego reanudar [run_overnight.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/overnight-s107/run_overnight.py) por las `192` tareas restantes.
