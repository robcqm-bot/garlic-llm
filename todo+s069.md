# todo+s069.md — continuidad autoritativa
2026-11-24 America/Hermosillo. Sucede s068.

## Dirección vigente del propietario
Priorizar expertos en programación, creación de imágenes/vídeos y cultura general.
No continuar ampliando KV como prioridad principal; conservar backlog completo.
No pedir autorizaciones repetidas. No bajar pesos/deps grandes sin preflight y
permisos requeridos por skill. No push. Cuarentenas de despliegue siguen vigentes.

## PR-52 — transferencia tipada cerrada antes del cambio de foco
- kvcache_transfer: K strided->compact, V-int8+scales, TQ tabla+códigos+scales con
  tail0, recurrente/carry align256 con padding0. Restore valida toda forma, hash,
  table/padding y aliases antes de mutar; borra atención fuera de prefix válido.
- engine_kv_transfer_view: geometría real Qwen3.5, split fp16/int8, TQ8K y halves,
  conv/state/carry explícito; bounds del allocation y GpuPending fail-closed.
  Solo construye vistas: ningún byte GPU leído, ningún guard nativo aprobado.
- Test2056/0 con oráculos independientes, cuerpoTQ8,650,912B, colas envenenadas y
  mapping de Engine simulado. StrictC99/OpenOrbis ambos modelos y paquetesPASS;
  originales1.54/4B1.19 restaurados. Suite completa y API se registran enledger.
- Docs/KV-TYPED-TRANSFER.md: aprendizaje crítico MTP posee cacheKV +pbase/drafted/
  estado del controlador además de carry. Checkpoint completo debe incluirlos o
  reconstruir con equivalencia medida. No desactivarMTP silenciosamente.
- No nueva app desplegada: PS4 permanece1.54 funcional validada en s066.

## Trabajo de expertos ya iniciado (s070)
- Reporte metadata-only en build/hardware-s070/focused-preflight.json; sin pesos.
- blackshell69/Qwen3.5-9B-distilled-coding-agentic: configuración declara ruta local
  como base, estimación177,209,840B, rankfused96>64, supera16MiB/64MiBimport cap.
- deanoshuang/qwen3.5-9b-agent-sft{-v5ep2}-lora:291,242,752B calculados y ranks
  fused96/128>64; no compatibles con arena9Bactual sin cambio verificable.
- nynxz/Qwen3.5-9B tiene LoRAs ComfyUI rewriter de prompts de vídeo, sin config
  PEFTroot; no asumir importable ni que genera vídeos por sí mismo.
- Censo previo docs/validation/lora-census-v2-2026-11-23.json tiene keys repo y
  evaluation.estimated_bin_bytes; filtrar programación antes de elegir candidatos.
- Continuar búsqueda dirigida/presupuesto, usar base9B para baseline ejecutable
  de coding y cultura general. Imágenes/vídeos: diseño de integración de motor
  específico vía sidecar, sin afirmar generación PS4 por adaptador textual.

## Cierre / mejora
Conservado layout real, privacidad de tails y estadoMTPfaltante con referencias.
Un codec portable se reutiliza para familias; no se crea skill adicional. Próximo
ajuste estratégico: demostrar utilidad en las tres áreas pedidas con métricas y
casos reales, sin confundir compatibilidad/etiquetas con ganancia de calidad.
