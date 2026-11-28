# Reconciliación del backlog y las propuestas compartidas

Revisión local de 2026-11-20. Complementa el backlog DOCX existente.
La revisión del enlace pudo leer las propuestas y correcciones pegadas por
el usuario. Las respuestas del asistente y los documentos adjuntos no
aparecieron en la vista accesible. Su contenido queda sin verificar.

## Catálogo vigente

El DOCX local contiene 31 líneas, P0=3, P1=6, P2=10 y P3=12.
Kernel Fusion ya aparece como P3-11 y generación de contenido para juegos
como P3-12. Copiloto de Pantalla es P3-10 con gate de captura.
Las observaciones sobre 29 líneas y dos propuestas perdidas pertenecen
a una revisión anterior. Conservar los IDs actuales y su trazabilidad.

## Correcciones aplicables

- La unidad óptica integrada es de sólo lectura. El gate D6 del DOCX
  debe interpretarse exclusivamente como lectura de medios escritos
  externamente. Descartar grabación BD-R mediante la unidad integrada.
  La lectura de archivos y verificación de manifiestos requieren prueba.
  [Especificaciones de Sony](https://www.playstation.com/en-us/ps4/tech-specs/).
- MoE mantiene 1.11 GB/token como estimación de pesos de expertos.
  Con 500 MB/s sostenidos y 60% del intervalo asignado a I/O,
  h >= 1 - 500*0.6/(1110*T) da aproximadamente 93.2%, 86.5% y 73.0%
  para 4, 2 y 1 tokens/s. Banda sostenida y reparto temporal son hipótesis.
  La cifra de 17.7 GB por prefill exige fijar modelo, conjunto de expertos
  visitados, batching y reutilización. El número de tokens por sí solo
  no determina bytes leídos. Medir prefill y decode por separado.
- Un snapshot de Qwen3.5 debe incluir KV de atención completa, estado
  recurrente DeltaNet/conv, carry MTP, posición, RNG, configuración y LoRA.
  El guardado actual de estado recurrente para pensar no es un snapshot
  completo de sesión. Medir el tamaño antes de asignar ramas residentes.
- La corrida 9B+voz dejó sin arena LoRA de 64 MiB. Un guardián CPU
  de 1.5B necesita unos 750 MB sólo de pesos Q4 más metadatos y trabajo.
  Su memoria y accesos compiten con recursos del sistema. Requiere otro
  presupuesto o alternancia de modelos.
- El ARM auxiliar, DMA, DSP y vídeo dedicado requieren una API accesible
  y pruebas desde el proceso homebrew. Los objetivos de coste cero,
  ausencia de stalls y mejora de kernels de 15–25% carecen de medición.
  El agente en standby conserva su gate de ejecución propia.
- Háptica y color deben expresar estados observables. Confianza factual
  necesita un mecanismo de evaluación antes de representarse con color.

## Referencias nuevas

InferSSD demuestra streaming de expertos en un motor basado en llama.cpp
y publica hardware y metodología propios. Evaluar sus decisiones de
caché y agrupación mediante trazas, con banda y memoria de nuestra consola.
[Repositorio y mediciones](https://github.com/wici-ai/inferssd).

Linger sirve como referencia de sesiones y herramientas del agente.
Su integración requeriría adaptar el harness a los límites y APIs locales.
[Repositorio](https://github.com/simplexai-labs/linger).

NanoQuant tiene publicación y código verificables. La cifra de 5.75 GB
para 70B y la GPU de 8 GB corresponden al experimento publicado. Nuestro
presupuesto de aplicación observado es menor y requiere KV/estado y
buffers adicionales. Sus kernels CUDA exigen una implementación GCN
validada y evaluación de calidad antes de plantear un port.
[Samsung Research](https://research.samsung.com/blog/NanoQuant-Efficient-Sub-1-Bit-Quantization-of-Large-Language-Models),
[código](https://github.com/SamsungLabs/NanoQuant).

Las cifras del anuncio QVAC y las anécdotas sobre modelos y equipos del
chat quedan pendientes de contraste específico. No asignarles estimaciones
de velocidad para PS4.

## Secuencia de ejecución

1. Cerrar estabilidad de entrada, servicio PS independiente y observabilidad.
2. Preservar P0 de benchmark y controles de herramientas. Registrar calidad,
   errores y tiempo de tarea junto con tokens/s.
3. LoRA, adaptación y KV jerárquico conservan los IDs P1 existentes.
   La política adaptativa mantiene Gates distribucionales y térmicos.
4. Registrar térmica desde una API verificada antes de diseñar un gobernador.
   Efectos hápticos discretos quedan condicionados a pruebas de dispositivo.
5. MoE, NanoQuant, standby, captura y audio especializado siguen como
   experimentos con presupuesto y criterios de salida medibles.

## Estado P0 tras s041 (validación local)

| ID | Entregado | Pendiente / límite |
|---|---|---|
| P0-01 | Harness y telemetría; cola API cerrada en s038–s040. s044 mide prefill por resultado. s045 expone pools SDK de memoria con estado/error y pruebas host | Baseline físico de memoria, temperatura y estabilidad requiere hardware; no reabrir `/health` sin una regresión concreta. |
| P0-02 | Parser, límites y autenticación; s041 cierra acceso abierto sin clave. s042 cancela chats en cola; s043 sondea trabajos activos antes/después de prefill y entre pasos, también sin streaming | El trabajo GPU en curso termina antes de observar cancelación. EOF no distingue abandono de cierre parcial. SSRF de futuras herramientas requiere revisión al incorporar su consumidor. |
| P0-03 | Motor determinista de políticas, redacción y formato de auditoría (s003) | Integración y métricas al primer consumidor de egress; no afirmar protección de una capacidad todavía inexistente. |

La etiqueta histórica «PR cerrado» no elimina condiciones pendientes explícitas.
Para elegir sprint, contrastar el backlog con esas condiciones y con el código;
separar entregables locales terminados de gates que requieren consola.

## Evaluación bare-metal / `llm.asm` y recuperación de RAM en PS4 (s104)

Contraste técnico frente a la referencia [alesha-pro/llm.asm](https://github.com/alesha-pro/llm.asm)
(kernel Multiboot bare-metal x86-64 de ~24 KB y prototipo de hipervisor AMD SVM Ring -1
con `MiniCPM5-2B` en CPU AVX2):

1. **Arquitectura de cómputo (Calculado / Arquitectura)**:
   - La CPU AMD Jaguar de PS4 implementa AVX 128-bit **sin AVX2 ni FMA**, con ancho
     de lectura de caché/memoria compartido muy por debajo de EPYC/Xeon AVX2.
   - Ejecutar inferencia solo en CPU Jaguar sobre modelos `4B`/`9B` queda en órdenes
     de ~1–2 tok/s (`Calculado`), muy por debajo de la GPU GCN (18 CUs sobre
     `libSceGnmDriver` en Orbis OS).
   - Un hipervisor Ring -1 tipo AMD SVM sobre `.pkg` en Orbis OS **no es viable**
     ni desbloquea la RAM reservada por el kernel/Shell/VRAM sin reemplazar el SO
     anfitrión.
2. **Ubicación en backlog**:
   - **P3 (rama exploratoria fuera de `.pkg` — PS4 Linux headless `kexec` + `amdgpu`)**:
     única vía arquitectónica para recuperar ~2–2.5 GB de GDDR5 reservados por
     Orbis/Shell/UI (~6.5–7.0 GB útiles totales) manteniendo la GPU GCN mediante
     `amdgpu` headless sin entorno de escritorio. Requiere kernel PS4 Linux
     compatible con la placa/southbridge y portar el runtime de `libSceGnmDriver` a
     Vulkan/ROCm/OpenCL (`Pendiente`, sin asignación de sprint).
   - **P2-09 / P3-11 (micro-kernels CPU sin sobrecarga y localidad TLB)**: las técnicas
     de zero-overhead, ausencia de asignaciones dinámicas y localidad de caché de
     `llm.asm` sí aplican a los caminos CPU-only sobre Jaguar (`bpe_long` en
     `chat/tokenizer.c` y el Auditor Asimétrico CPU `P2-09` en `chat/cpu_auditor.c`),
     manteniendo `libSceGnmDriver` como motor obligatorio para generación `9B` en
     Orbis OS.

## Evaluación de modelos con recursión en profundidad / Recursive-Self-Improving-Loopers (s105)

Revisión técnica de [eelbaz/Recursive-Self-Improving-Loopers](https://github.com/eelbaz/Recursive-Self-Improving-Loopers)
(arquitectura de *Looped MoE Transformers*, *Banach Fixed-Point Alignment* y edición
selectiva de pesos de control `rse_looper`/`SelfWrite` en PC):

1. **Mérito e hipótesis aplicable (`Hipótesis`)**:
   - Reutilizar pesos ya residentes en GDDR5 haciendo varias pasadas de capas ataca
     el techo de memoria de PS4 (~4.5 GB útiles para pesos/estado en Orbis OS). Si
     madura un modelo abierto *looped* de 2B–4B con calidad competitiva frente a 9B,
     encajaría en el presupuesto de memoria de consola.
   - El ajuste selectivo de pocos tensores de control (routers, compuertas,
     proyecciones de atención) sobre base cuantizada es conceptualmente afín a la
     infraestructura LoRA entrenada en PC.
2. **Límites verificados (`Calculado / Arquitectura`)**:
   - No es aplicable directamente sobre `Qwen3.5-9B`, que no está entrenado ni
     alineado con punto fijo de Banach para recursión de capas.
   - El bucle de autoedición/entrenamiento (`SelfWrite`) requiere gradientes y
     optimizador en PC, no viable en `chat/engine.c`.
   - Multiplicar pasadas de capas 2–3× por token penaliza de forma proporcional los
     tok/s en GPU GCN (~15 tok/s → ~5–7 tok/s), y las cifras reportadas en demos
     experimentales requieren evaluación independiente fuera de sobreajuste.
3. **Ubicación en backlog**:
   - **`P3` (investigación de modelos futuros 2B–4B *looped* / adaptadores selectivos
     entrenados en PC)**; excluido de `P1`/`P2`.
