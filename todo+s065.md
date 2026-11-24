# todo+s065.md — continuidad autoritativa
2026-11-24 America/Hermosillo. Sucede s064. Objetivo autónomo hasta agotamiento de tokens sigue activo.

## PR-48 — códecs SWAR offline
- pc/swar_weights.py extrae packing/decoding q4s/q3s y emulación entera q3s del convertidor. Sin cargar metadatos, pesos o red al importar. Endianness explícito little; validaciones de tiles, rangos y fp16.
- Convertidor conserva aliases; --check usa decoder/zero-point correctos para gate/up q3s default y cierra archivos. q3i opcional no soportado por --check falla explícito antes de fetch, sin asumir q4s. Driver completo no ejecutado por falta de fuentes/metadatos originales; ninguna conversión ni descarga realizada.
- Oráculo escalar independiente, hashes de rutinas previas0aebadc, patrones asimétricos, escalas negativas/entrada big-endian, extremos enteros y control negativo init, corrupción1bitcol30; 5tests PASS tras último cambio. Check() real ejecutado en fixtures offline y archivos cerrados en éxito/rechazo.
- 3tiles q3s reales wgu de capas0/12/30: roundtripbyteexact y productos enteros no escalados exactos. docs/validation/q3s-local-layout-verification.json. No mide dispatchGPU, acumulaciónfloat final, velocidad ni calidad.
- SHA256 completo del modelo local4641752088B coincide con manifest recuperado: 3c06c19a93a00648c8032fa751324d6964ca84e4a19e08dcc62895391fef4bed.
- Sampler q4s ahora comparte decoder. Recibo15tiles posterior idéntico al previo salvoUTC (build/hardware-s065/quant-samples-after-refactor.json). Testsampler2PASS.
- Regresión72/72 (build/host-s065-regression.log), más testSWAR5/5 aislado tras cambios finales de check/handles; sin cambios C/runtime desde PR-45. Convertidor legacy normalizadoCRLF->LF al extraer; revisión semántica con --ignore-space-at-eol.
- Documentación docs/SWAR-WEIGHT-CODECS.md. Builds1.54/4B1.19 y hashes s062 siguen vigentes y locales; PS4 última medición1.53idle/arena0/FTPclean (s064). Sin push, audit2026-11-21intacta, cuarentena remota intacta.

## Pendientes que no se deben promover
FS syscall probe1.54 todavía requiere instalación/arranque manual; no se escribió flag en consola. Atomicidad/durabilidad§5.6, ejecución4B,USB/PS,sensores y otros gates físicos s060 siguen pendientes. Conversión adicionalwdown y rendimiento/calidad mixta pendientes; ahorro correcto6MiB/capa, no18.

## Cierre / aprendizaje / próximo ajuste
Consolidado: el códec debe poder probarse sin dependencias de orquestación/red; separar igualdad de bytes, productos enteros y GPU real. Herramienta compartida sustituye duplicación; no hace falta skill nueva. Próximo ajuste útil: validar candidato1.54 físicamente cuando sea posible y priorizar sus resultados antes de integrar backend KV. Mientras tanto, elegir trabajo host desde el backlog que no dependa de caps FS no medidas; mantener checkpoints pequeños y no producir nuevas versiones sin necesidad.
