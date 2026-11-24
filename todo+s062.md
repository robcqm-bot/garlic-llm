# todo+s062.md — continuidad autoritativa
2026-11-24 America/Hermosillo. Sucede s061. EN CURSO; avance autónomo autorizado hasta agotar tokens.

## PR-45 — preflight FS nativo y runner reproducible
- Core C99 inyectable kv_fs_probe + backend kv_fs_posix: scratch exclusivo, write/fsync de dos archivos, rename sobre existente, fsync dir, verificación exacta y ausencia del temporal. Cleanup solo de nombres propios; fallo primario y cleanup separados. No habilita KvFsCaps ni persistencia KV.
- Flag opt-in exacto /data/garlic_kv_fs_probe.txt = 1 (un byte) al boot, scratch /data/garlic-kv-fs-probe, reporte JSON en log habitual. Desactivado por defecto; no se ha escrito el flag en consola.
- pc/collect_kv_fs_probe.py recoge y valida recibos sin guardar log crudo/host/credenciales. Atomicidad y durabilidad siempre false; §5.6 sigue PENDING_HARDWARE. Guía docs/KV-FS-PREFLIGHT.md.
- Medido_Host Windows: backend C rename rechaza reemplazo (step=6 errno=17), cleanup=0. docs/validation/kv-fs-preflight-windows.json. No extrapolar a todos los backends Windows ni a PS4.
- tests/run.py acepta --build-dir y ejecuta C con cwd=ROOT. Resuelve lock de binario por carpeta nueva y ejecución desde directorio padre.
- Regresión: 66/66 previa; 69/69 tras nuevos módulos y recolector, ejecutada desde G:/Dev/Projects/GarlicLLM. Test adicional de conservación de archivo ajeno: 38/0 standalone; core 206/0; recolector 3 tests OK; auditor de paquete 8 tests OK. main.c y dos módulos nuevos C99 Wall/Wextra/Werror OpenOrbis PASS.
- Build local 9B 1.54: 41,353,216 B SHA256 a6a216d552a364e13b4ded8dd607781d02bae458e9e5c9415291c0a22084f548.
- Build local 4B 1.19: 41,156,608 B SHA256 470418afb7eeff9c11d144502e180664e58478c797982c0acdd04524761f6c2b.
- No subidos; PS4 sigue ejecutando 1.53. Ledger local build/hardware-s062/dispatch-ledger.json. CLOSE/INSTALL/LAUNCH/CLEAN/9090 siguen en cuarentena; sin push.
- s061 reconciliado desde recibos JSON con UTF-8 explícito (el texto anterior tenía mojibake y estado obsoleto).

## Próximo trabajo
- Medir calidad 3/3 y 12 saltos en PS4 1.53 default, sin bench-mode override. El gate funcional 1.53 ya pasó en s061; ampliar evidencia a los tres especialistas sin cambiar el motor.
- Medición física del preflight FS necesita instalación/arranque manual del candidato; no bloquear trabajo host por ello. Tras syscall preflight aceptado, diseñar observador concurrente y durabilidad; nunca inferirlos de un solo reread.

## Aprendizaje / tools / estrategia
Consolidado en guía y recibo el límite de syscall vs atomicidad/durabilidad. Herramientas reutilizables nuevas verificadas; runner evita el workaround manual repetido del lock. No hace falta skill nueva. Próximo ajuste útil: estimación offline sobre pesos locales para cuantización, con evidencia incremental q4→q3 separada de calidad contra BF16 y rendimiento GCN.
