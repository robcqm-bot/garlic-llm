# s087 — paridad greedy1.58 validada; rendimiento pendiente

Fecha local26 de noviembre de2026. Predecesor:s086/dbef943. PR-69 local.
Informe: docs/knowledge/MTP-PARITY-s087.md.

## Completado
- Usuario instaló1.57; API1.57/9B/LoRA=None verificados.
- Sondeo GPU18combinaciones/6formas:2,732,544valores por ruta. Legacy1541906
  discrepancias; canónico0. Máximo absoluto legacy1.90734863e-6.
- Gate completo51solicitudes:16entradas base/RAG más control primer token,
  normal/fixed/fixed_legacy. Solo2/16respuestas normal/fixed idénticas.
  Propuestos2448,aceptados1426. NOT_VALIDATED. Selector restaurado/verificado.
- Archivos build/hardware-s086/gpu-probe-157.jsonl, gpu-paired-157/,
  gpu-evaluation-157.json. No reinterpretar como calidad poblacional RAG.
- Embeddings locales:32768filas tablaMTP idénticas al principal;0escalas subnormales.
- Candidato1.58 comparte kernels compilados normal/target para conv, DeltaNet,
  RMS/SiLU/sigmoid; separa producto y suma residual. Normal anterior conservado en
  normal_legacy; target1.57 en fixed_157. Main4B sin head compartido.
- fixed_probe añade probe de conv/DeltaNet salida+estado y residual desde entradas
  iguales, con reporte /data/garlic_mtp_ops_probe.jsonl. Limpia estado antes de prefill.
- Paquete1.58 subido/verificado:/data/pkg/Garlic-LLM-1.58.pkg,41418752bytes,
  SHAc5e782bd52a92626ffb3cd5829812bcf22c2a2d36e27f5a4400fc787f170cae2.
- Builds9B/4B PASS, recolector8/evaluador13PASS, parser38checks.
  Suite final94/94: build/hardware-s087/host-final.log. APIstandalone1047checks.
  Engine C99 Wall/Wextra/Werror pasa9B/4B con compatibilidad M_PI explícita;
  sin ella fallan dos usos preexistentes FFT/ASR, conservados sin alterar.

## Gate completado1.58
Usuario instaló1.58; versión/9B/LoRA=None verificados. Sondeo matricial0diferencias
canónicas; legacy608148. Operaciones: DeltaNet antiguo difiere1038salidas/4096,
máximo1.1920929e-7, estado idéntico. Kernels compartidos0diferencias. Conv/residual
sin discrepancias en este sondeo; no se atribuye a ellos causa probada.
Gate corto PASS; gate completo16/16entradas con respuestas normal/fixed idénticas.
Temperatura0,seed17,max512; todos stop; control primer token separado. Propuestos2494,
aceptados1417. Tres repeticiones por modo en música/finanzas idénticas. PASS final.
Legacy difiere16/16; no sustituir referencias antiguas por la salida nueva en silencio.
Datos s087: gpu-math-158.jsonl, gpu-ops-158.jsonl, gpu-short-158/, gpu-paired-158/,
gpu-repeat-158/, gpu-evaluation-158.json, repeatability-158.json, postflight.json.
Informe estable: docs/validation/native9b-mtp-s087.json.
Tiempo16entradas/2664tokens: normal249.640s, fixed289.844s (+16.1%latencia).
No aceleración comprobada. Postflight1.58 idle/9B/LoRA=None/selector ausente restaurado.

## Siguiente trabajo
Recuperar velocidad/agrupación manteniendo aritmética canónica y gates exactos;
usar normal como referencia. No ampliar corpus antes de evaluar RAG de nuevo con
preguntas reservadas. No afirmar paridad estocástica, LoRAs o4B por este gate9B.

## Restricciones
Corpus SHA79bf80899e92a10c718e7eb492d3eed90650ab1bc05fa27e02eb27b7c2b5a087
congelado; nada nuevo admitido. Sin LoRAs/persistencia/multimodelos ni dependencias.
No tocar docs/audit-2026-11-21/ ni claves. No remotos CLOSE/INSTALL/LAUNCH/CLEAN,
no9090/push. El1.57 falla y se conserva;1.58 pasa el alcance greedy declarado.
Aprendizaje guardado: probar operadores y respuestas completas; igualdad de matrices
sola no basta. Tool determinista ampliado; no nueva skill necesaria.
