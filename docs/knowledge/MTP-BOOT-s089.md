# MTP 1.60 — perfil numérico reproducible entre arranques

Fecha local: 26 de noviembre de 2026. PR-71 local; continuación de s088/96e7dfe.
Resultado: dos procesos de la app, paridad y velocidad conservadas.
Recibo verificable: docs/validation/native9b-boot-s089.json.

## Causa reproducida

El autotuning SWAR admitía tolerancia numérica y escogía el menor tiempo de tres
repeticiones. Dos registros de inicio cambiaban en 6 de 9 formas de matriz;
dos cambios afectaban la selección de un solo token. Diferentes topologías de
reducción pueden cambiar el redondeo y las decisiones greedy.

En el mismo proceso 1.60, seleccionar únicamente el perfil anterior mediante
normal_prev reprodujo las 16 respuestas completas de 1.58. El perfil fijado
conservó las 16 de 1.59. Los 17 registros de replay, incluido el primer token,
conservan mensajes, sampling y uso, y comparten el boot_tsc del control positivo.
Esto prueba suficiencia causal para las diferencias observadas; no exclusividad
para toda entrada o hardware. Las 51 huellas de cada referencia siguen intactas.

## Corrección

El 9B usa por defecto un perfil fijo, revisión 1, derivado del arranque 1.59 medido:
nueve formas y selecciones para 1–4 tokens, incluyendo prefill y borrador.
MTP conserva la agrupación recuperada y la reducción de un token de normal.
El autotuning sigue midiendo como control diagnóstico, sin elegir la aritmética
de producción del 9B. El control serial conserva el método 1.58 dentro del mismo
binario, perfil y proceso. La ruta 4B mantiene su selección anterior.

chat/engine_swar.inc contiene la política; chat/engine_spec.inc registra por
solicitud el perfil medido, el efectivo y el TSC de inicialización del proceso.
normal_tuned/fixed_tuned permiten control por tiempo; normal_prev/fixed_prev,
replay. Las formas desconocidas tienen fallback geométrico determinista, pero el
gate rechaza cualquier forma sin cubrir. No cambian shaders, pesos o buffers GPU.

## Prueba en la GPU de PS4

Qwen3.5-9B sin LoRA, temperatura 0, seed 17, max 512. Ocho preguntas de desarrollo
en condiciones base/RAG, con entradas y corpus congelados. Los dos procesos tienen
IDs distintos; sus tablas medidas difieren en 6 de 9 formas, pero la política
efectiva es idéntica. En ambos, 18 combinaciones matriciales y los operadores
canónicos tuvieron cero diferencias; los controles negativos difieren.

32/32 entradas completas conservan paridad normal/fixed/fixed_serial y referencia
1.59. Cada modo y proceso produjo 2656 tokens. Ambos modos MTP propusieron 2500
y aceptaron 1406, con contadores iguales por entrada. Todas las respuestas completas
terminaron en stop. No se acredita velocidad por truncar o cambiar contenido.

| Arranque | Normal (s) | MTP fijo (s) | MTP serial (s) | Menos tiempo vs normal |
|---|---:|---:|---:|---:|
| 1 | 248.876 | 217.452 | 289.737 | 12.63% |
| 2 | 249.279 | 217.581 | 289.686 | 12.72% |

Frente a los 217.362 s de MTP fijo 1.59, el candidato difiere +0.041% y +0.101%.
Pasa los umbrales congelados antes de medir: al menos 5% menos tiempo frente a
normal y serial, mediana fixed/normal < 1, y como máximo 5% más tiempo que 1.59
con los mismos tokens. No se ampliaron márgenes ni se seleccionaron mejores intentos.
Son tiempos de respuesta con prefill y cliente, no throughput puro de decode ni
significación estadística.

124 solicitudes GPU: 3 baseline 1.59 y 121 candidato (2 sondeos, 102 pareadas,
17 replay). Cada colección restauró el selector. Postflights: API 1.60 libre,
9B sin LoRA, selector ausente y corpus intacto. No queda campaña activa.

## Validación, evidencia y límites

Host 95/95, API 1047 checks, dispatch 78, parser 48, evaluador de paridad 22,
evaluador entre arranques 9 y recolector 10. Builds OpenOrbis 9B/4B y Engine C99
Wall/Wextra/Werror pasan, con M_PI explícito por usos FFT/ASR preexistentes.
El primer suite 93/94 solo tuvo un enlazado bloqueado por Windows; el binario
alterno y el suite final en directorio nuevo pasaron. Sin dependencias nuevas.

Paquete: /data/pkg/Garlic-LLM-1.60.pkg, 41418752 bytes, SHA-256
14aa1167058450cbf7a4b89439739712eeebbcf104332356e50b9215f4c7eeb6.
Transferencia con lectura completa verificada; instalación y relanzamiento manuales.
Corpus: 646807552 bytes, SHA-256
79bf80899e92a10c718e7eb492d3eed90650ab1bc05fa27e02eb27b7c2b5a087.
Artefactos: build/hardware-s089/launch-1/, launch-2/,
both-launch-evaluation.json, replay-verification.json y final-live-postflight.json.

Dos arranques de app no prueban apagados de consola, otros dispositivos, LoRAs,
política adaptive, muestreo estocástico o 4B en GPU. Las entradas idénticas no
significan respuestas factualmente correctas ni exactitud RAG poblacional.

## Aprendizaje y siguiente ajuste

La topología aritmética debe versionarse: una tolerancia de autotuning no garantiza
la misma respuesta greedy. Se conserva la prueba causal por replay y dos procesos.
pc/mtp_boot_eval.py exige IDs distintos, perfil idéntico, referencia y velocidad;
con un solo proceso devuelve PENDING_SECOND_LAUNCH. Tool probado; sin otra skill.
Siguiente: evaluación por tarea con preguntas reservadas y corpus congelado,
separando recuperación, contexto y generación antes de más corpus o adaptadores.
