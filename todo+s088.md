# s088 — MTP 1.59: paridad y recuperación de velocidad en el mismo arranque

Fecha local: 26 de noviembre de 2026. Predecesor: s087/46de9cd. PR-70 local.
Informes: docs/knowledge/MTP-PERFORMANCE-s088.md,
docs/validation/native9b-mtp-s088.json.

## Completado

- 1.59 agrupa hasta cuatro filas SWAR usando waves/split de normal para un token;
  mantiene operaciones compartidas 1.58. Sin cambios de shader, pesos o corpus.
- Control fixed_serial conserva 1.58 dentro del mismo binario y arranque.
- Usuario instaló 1.59; API/9B/LoRA=None/idle verificados antes del gate.
- Paquete 41418752 bytes, SHA48b245d0ac59305ebd24ceff7f1e9ac04b699bf6544312036a21abfe862395e6;
  FTP /data/pkg/Garlic-LLM-1.59.pkg con lectura completa verificada.
- Sondeo 18 combinaciones: cero diferencias matriciales canónicas, 807137 legacy.
  Operadores canónicos cero diferencias; control DeltaNet difiere 1038 salidas por
  caso, estado idéntico. Conv/residual sin discrepancias en este sondeo.
- Gate completo PASS: 16/16 entradas base/RAG con respuestas iguales en normal,
  fixed y fixed_serial; 2656 tokens por modo; 2500 propuestos/1406 aceptados,
  contadores idénticos entre ambos modos MTP por entrada.
- Wall normal247.954s/fixed217.362s/serial289.484s: 12.34% menos tiempo frente a
  normal y24.91% frente a serial; mediana fixed/normal0.8136. Umbral previo5%PASS.
  Incluye prefill/cliente; no es throughput puro ni significación estadística.
- Host94/94, API1047checks, parser40checks, dispatch33checks, evaluador21tests,
  recolector8tests; OpenOrbis9B/4B PASS. EngineC99 Wall/Wextra/Werror9B/4B PASS
  con compatibilidad M_PI explícita por usos preexistentes FFT/ASR.

- Repetición PASS: música/finanzas tres veces por modo con mensajes, sampling,
  respuestas, uso y borradores idénticos. 70 solicitudes GPU en total.
- Selector restaurado a ausencia tras cada colección. Postflight1.59 idle/9B,
  LoRA=None, corpus SHA intacto. Gate físico cerrado dentro del alcance declarado.

## Backlog autorizado

El propietario pidió cambiar prioridades y aclaró que todo se desarrollará.
Revisión v1.1 en la raíz del workspace: conserva31IDs,26propuestas y88párrafos
 de especificación. Original v1.0 intacto;12páginas revisadas visualmente.
Recibo docs/validation/backlog-revision-s088.json; prioridades y límites en
 docs/knowledge/BACKLOG-PRIORITIES-s088.md.
Orden: P0transversal, cerrarMTP, evals por tarea/base+BM25/routerreglas,
 herramientas/Sidecar, redes pequeñas/adaptadores validados, memoria avanzada.
Resto de líneas conservado según dependencias. 9B referencia; generalista menor
es comparación pendiente, no sustitución ni co-residencia aprobada por evidencia.

## Límites y siguiente trabajo

Las16respuestas completas normales difieren respecto al arranque1.58 con iguales
entradas; solo el control primer token coincide. Observación entre versiones y
arranques, causa no aislada; autotuning es hipótesis. No prometer determinismo
entre arranques ni calidad poblacional, LoRAs, sampling estocástico, adaptive o4B.
Las8preguntas son de desarrollo: paridad no significa16respuestas correctas.
Siguiente: registrar/contrastar topologías de autotuning entre arranques y preparar
conjunto reservado por tarea para RAG/router/herramientas. No ampliar corpus.

## Restricciones y cierre

Corpus79bf80899e92a10c718e7eb492d3eed90650ab1bc05fa27e02eb27b7c2b5a087
congelado; LoRAs/persistencia avanzada/multimodelos pausados. No dependencias
nuevas, CLOSE/INSTALL/LAUNCH/CLEAN remotos,9090,build--upload ni push.
No tocar docs/audit-2026-11-21/ ni claves. Commit local solamente.
Aprendizaje: fijar reducción de normal permite probar batching; verificar producto,
operadores, respuestas, tokens y borradores antes de acreditar aceleración.
Evaluador existente ampliado, sin nueva skill ni automatización necesaria.
