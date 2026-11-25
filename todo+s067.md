# todo+s067.md — continuidad autoritativa
2026-11-24 America/Hermosillo. Sucede s066. Objetivo autónomo vigente.

## PR-50 — journal real e historia inmutable
- PS4 permanece en1.54, validación física de s066 vigente. Sin nuevas subidas,
  instalaciones ni cambios de configuración. No usar puertos/payloads en cuarentena.
- KvFsOps admite par opt-in read_range/max_block_bytes; hash incremental <=16KiB,
  short reads y EOF exacto incluido cap. Legacy preserva64KiB. Caps incoherentes,
  overflow SHA, lectura inválida, corrupción/truncamiento/bytes extra se rechazan.
- Manifiesto32->64 y TimeTravel8->64. Pruebas42/64 referencias y rechazo65. Una
  referencia journal usa archivo8,651,294B (header382+cuerpoTQ8,650,912); restantes
  fixtures pequeños. No equivale a capturar/restaurar estado nativo completo.
- Control rojo detectó13 fallos sobre implementación previa: IDs sobrescribían
  historia publicada y manifest/current.tmp corruptos podían promoverse. Corregido
  con precheck, rechazo de alias internos, reutilización idéntica+sync y readback
  de metadatos. No se reescriben bloques reutilizados.
- Matriz final47,202checks/0: lecturas997B, errores y crash en fronteras mutantes,
  old-or-new completo en FS simulado con rename atómico; no prueba power-loss.
  Journal327/0 y APIstandalone1,047/0. Suite completa se registra en ledger.
- OpenOrbis C99 Wall/Wextra/Werror journal+TT, link/package9B+4B PASS tras último
  cambio. Copias en build/hardware-s067; candidatos originales de s066 restaurados
  en build/chat con SHA exacto. Ninguna librería nueva desplegada.
- docs/KV-JOURNAL-STREAMING.md consolida contrato, fallos, evidencia y límites.

## Próximo trabajo
1. Journal.log sigue limitado64KiB. Diseñar lectura incremental/compactación con
   límites explícitos para sesiones largas, sin confundir cap de bloques y log.
2. Captura/restore typed atención completa+recurrente+carry+sampler: identidades,
   posición, padding/tail sin fuga, y lease de operación. engine_state_copy solo
   recurrente/carry no basta. Mantener GpuPending fail-closed.
3. Coherencia GPU y equivalencia de continuación medidas. KvFsCaps nativos aún no
   aprobados por concurrencia/power-loss; no activar persistencia por preflight.
4. 4B/USB/PS/sensores y gates completos §5.6 pendientes según s060/s066.

## Cierre / aprendizaje / herramientas
Conservado el patrón de prueba de tamaño real y la inmutabilidad de IDs con
controles de corrupción. Runner integra matriz con O2 para no recortar payload o
fronteras por duración. No hace falta skill nueva. Siguiente estrategia: conectar
estado completo con contratos tipados, conservando separados capacidad y prueba
de continuación. DOCX congelado intacto; sin push; audit2026-11-21 no tocar.
