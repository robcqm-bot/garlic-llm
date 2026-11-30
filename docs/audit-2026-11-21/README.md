# Auditoría externa — 2026-11-21 (paquete s048)

Copia de los entregables de la auditoría AutoClaw sobre el snapshot `a92b4818`
(paquete `build/external-audit-s048`). El informe original se conserva; este
directorio es una copia de trabajo para revisión, **sin commit**.

## Contenido

- `findings.md` — informe completo: hallazgos GL-01…GL-06 con evidencia
  `archivo:línea`, mediciones, disposición del proyecto (s052) y límites.
- `patches/` — un parche por causa raíz:
  - `0001` tokenizer (pre-token >512) — superseded por `00aa2d8`; regenerado con
    el fallback OOM corregido (el original crasheaba: 0xC0000005).
  - `0002`/`0003`/`0004` — superseded por `00aa2d8` (referencia).
  - `0005` bench `/health` dos fases — **aplicado en el árbol, sin commitear**;
    verificado con `git apply --check` forward/reverse y selftest con/sin carga.
- `repro/` — `repro_tok512.c` (pérdida de cola) y `repro_tok512_oom.c`
  (regresión del fallback OOM del parche original).

## Reproducir

```text
gcc -std=c99 -Wall -Wextra -I <repo>/chat -I . repro_tok512.c -o repro.exe
#   antes: bytes=600 ids=512 lost=88 (FAIL)  |  con 0001 corregido: ids=600 (PASS)
gcc -std=c99 -Wall -Wextra -I <repo>/chat -I . repro_tok512_oom.c -o repro_oom.exe
#   parche original: crash 0xC0000005  |  parche corregido: 512 ids, exit 0
```

El detalle de comandos, exit codes y mediciones está en `findings.md` §8.
