# P3-13 — Capas centrales en bucle, F0 en consola sin entrenar

Estado: **cerrada** (2026-12-06): F0, F0b y F0c medidas en consola, ninguna mejora T=1; puerta a F1 no superada, detrás de `GARLIC_EXPERIMENTAL_LOOP`; build `python build_chat.py --experimental LOOP`. Línea nueva de investigación, fuera del backlog v1.1.
Referencia externa: adaptador "Looped-Qwen4-35B-A3B" (repite las capas 12–27 de 40, T=2–3, con conectores entrenados;
benchmarks autoinformados con muestras pequeñas). Aquí solo se toma la idea, no el código ni los pesos.

## Pregunta de F0
¿Repetir un bloque de capas centrales del Qwen3.5-9B **sin entrenar nada** cambia la calidad en tareas verificables?
Lo esperable es que empeore: si empeora, F1 (entrenar conectores, requiere GPU de pago) es la única vía y se decide con
ese dato; si no empeora o mejora en alguna tarea, la línea gana prioridad.

## Diseño (mínimo, detrás de `GARLIC_EXPERIMENTAL_LOOP`, apagado por defecto)
- **Qué se repite**: capas `a..b` del 9B (32 capas, atención completa en 3, 7, …, 31). Propuesta inicial `12..23`
  (12 capas = 3 bloques de 3 DeltaNet + 1 atención, ~37 % del modelo, análogo al 40 % de la referencia).
  Tras la capa `b` en la pasada `p < T`, el flujo residual `x` vuelve a la capa `a` con la pasada `p+1`.
- **Estado por pasada** (sin esto el bucle no es fiel): cada capa en bucle necesita su propio estado por pasada —
  DeltaNet: conv + estado recurrente (`conv_n*12` B + 2 MiB); atención: su caché KV TurboQuant (~8.3 MiB por capa a 8K).
  Por pasada extra: 3×8.3 + 9×2.1 ≈ **44 MiB**; T=3 ≈ **88 MiB**.
- **De dónde sale la memoria**: del bloque `kv_hi` (posiciones 8192–16383, ~96 MiB, ya "prestable"). En modo bucle el
  contexto queda en 8192 (`ctx_limit`). No se toca la memoria de pesos.
- **Por petición**: campo `"loop": {"start": a, "end": b, "passes": T}` (T 1..3) en `/v1/chat/completions`; sin el
  flag compilado → 400. Con bucle: sin decodificación especulativa (el MTP asume el modelo sin bucle) y sin reutilizar
  prefijos (la clave de la caché de prompt incluye la configuración del bucle).
- **Rutas afectadas**: `step()` en `chat/engine.c` y `prefill()` en `chat/engine_prefill.inc` (bucle de capas con salto),
  asignación de estados en el arranque, `api_proto.c` (campo), `api_run.inc` (desactiva spec y caché de prefijo).
  No hay kernels nuevos.

## Evaluación (misma sesión de la app, intercalando T=1/2/3, greedy, seed fija)
- Razonamiento verificable: ~100 preguntas de GSM8K (test, licencia MIT) con respuesta numérica.
- Regresión de comportamiento: holdout RAG `tests/data/rag-heldout-s126.json` (16 + 2 abstenciones + 2 OOD).
- Coste: tok/s y TTFT por T; memoria usada en el arranque.
- Puerta F0 → F1: T=2 o T=3 no peor que T=1 en GSM8K (diferencia dentro del ruido o a favor) y sin caída en RAG/abstención.

## Riesgos
- Cambia el bucle de capas del motor (arquitectura): por eso flag apagado y build experimental aparte.
- Sin entrenamiento, lo más probable es degradación: es el dato que F0 busca, no un fallo.
- Regresión obligatoria antes y después; el build con el flag no se publica como versión normal.

## Diferencias con la referencia (leído 2026-12-06 en la ficha de Looped-Qwen4-35B-A3B; autoinformado, sin verificar)
| | Referencia (Qwen4-35B-A3B) | F0 (Qwen3.5-9B) |
|---|---|---|
| Bloque | capas 12–27 de 40 (40 %), T=1..3 | capas 12–23 de 32 (37 %), T=1..3 |
| Entre pasadas | conectores entrenados (~26 M parámetros, base congelada): entrada al bucle con puertas, `mixed = a + g·(ŝ − a)` más un término de rango 128, y mezcladores entre pasadas en 4 capas del bloque | ninguno: la salida de la capa 23 entra tal cual en la capa 12 |
| Flujo residual | HyperConnections, 4 corrientes residuales | una sola corriente |
| Estado por pasada | no lo documentan | propio por pasada (caché KV y estado DeltaNet) |
| Ganancia que reportan | NLL de validación 0.162 → 0.155 (T=2) → 0.154 (T=3); 8 suites, 681 problemas, +5.7 pp con T=3, n por suite 30–164 | lo que mida F0 |
| Sin conector | "solo anclaje" con T=2: misma NLL que T=1 (sin ganancia); repetición cruda: no la reportan | es lo que mide F0 |

Consecuencia: F0 no reproduce el método de la referencia, que no afirma que repetir capas sin conector funcione. Lo que F0
responde es cuánto tolera el 9B la repetición cruda. Con puertas a cero, el conector de la referencia arranca como
identidad (el bucle no cambia nada) y aprende a mezclar poco a poco; la repetición cruda sustituye el flujo residual
entero, con un desplazamiento de distribución que el modelo nunca vio.

Variante barata y más fiel, sin entrenar (F0b, aprobada e implementada en `ebc92fd`): mezcla con un escalar fijo, `x ← x + α·(h − x)`, con
α en {0.25, 0.5}. Es el análogo sin entrenar de la puerta de la referencia (α=1 equivale a F0, α=0 a T=1). Coste:
un kernel de mezcla por pasada y un campo `alpha` en la petición.

## Resultado F0 (consola, 2026-12-06, build LOOP-EXP sobre 1.80)
Regresión del build experimental con el bucle sin usar: 13/13 PASS (44.77 tok/s, TTFT 16.437 s). GSM8K test, primeras
100 preguntas, T intercalado por pregunta, greedy, `max_tokens` 512, bloque 12..23 (`pc/loop_eval.py`):

| T | Aciertos | Wilson 95 % | tok/s (mediana, cliente) | Latencia mediana |
|---|---|---|---|---|
| 1 | 90/100 | 0.826–0.945 | 20.70 | 8.9 s |
| 2 | 72/100 | 0.625–0.799 | 16.51 | 13.5 s |
| 3 | 35/100 | 0.264–0.447 | 13.55 | 18.6 s |

Pareado frente a T=1 (McNemar exacto): T=2 gana 2 y pierde 20 (p = 0.0001); T=3 gana 1 y pierde 56 (p < 0.0001).
Auditoría manual de fallos: errores de razonamiento reales (aritmética y lectura del enunciado) y respuestas que
divagan hasta `max_tokens`; la extracción del número es correcta. **Puerta F0 → F1: no superada** con repetición
cruda; siguiente paso F0b (mezcla con α).

## Resultado F0b (consola, 2026-12-06, build LOOP-EXP con `lerp_back`)
Implementación: en cada pasada extra, al salir de la capa `end`, `x = x_in + α·(x − x_in)` (kernel `lerp_back`;
instantánea de `x_in` de 512 KiB en la parte libre de `kv_hi`). Regresión con el bucle sin usar: 12/12 PASS (soak
omitido; 44.20 tok/s, TTFT 16.569 s). Equivalencia en 3 preguntas: α=1 da el mismo texto que F0 en T=2 y T=3 (6/6);
α=0.01 da la misma respuesta que T=1 en 6/6 (texto idéntico en 4; en 2 cambia la redacción a mitad, perturbación del
1 % sobre greedy). Mismas 100 preguntas y parámetros que F0; T=1 de referencia es la de la tanda F0 (no depende de α):

| α | T | Aciertos | Wilson 95 % | Gana / pierde vs T=1 | McNemar p | Latencia mediana |
|---|---|---|---|---|---|---|
| 0.5 | 2 | 91/100 | 0.838–0.952 | 3 / 2 | 1.00 | 12.6 s |
| 0.5 | 3 | 74/100 | 0.646–0.816 | 2 / 18 | 0.0004 | 16.7 s |
| 0.25 | 2 | 93/100 | 0.863–0.966 | 4 / 1 | 0.38 | 12.1 s |
| 0.25 | 3 | 90/100 | 0.826–0.945 | 3 / 3 | 1.00 | 15.2 s |

La mezcla quita el daño de la repetición cruda (T=2: 72 → 91–93), pero ninguna combinación mejora T=1 de forma
significativa y todas cuestan +36–88 % de latencia. **Puerta F0b → F1: no superada.** Lo único con señal es α=0.25,
T=2 (+3, p=0.38); confirmarlo exigiría ~1000 preguntas para detectar +3 puntos, y aun así no compensaría la latencia
sin entrenamiento. P3-13 queda cerrada en F0b salvo que se decida entrenar conectores (F1).

## Qué dice la literatura (revisado 2026-12-06; preprints y fichas autoinformadas, sin replicar)
- **Con entrenamiento** (adaptadores tipo Looped-Qwen3.8-27B): bucle de 16 capas centrales (24..39 de 64) con
  ~63 M parámetros entrenados (puerta inicializada a cero, mezclador que ancla cada pasada a la entrada del bloque),
  SFT + RL. Ganancias grandes solo en código (LiveCodeBench +6); en otros benchmarks, mixtas (GPQA y AIME25 bajan). No
  hay ablación de bucle crudo. Es la técnica que vimos en la ficha de Qwen4: el bloque ancho funciona **porque está
  entrenado**.
- **Sin entrenar** (*Training-Free Looped Transformers*, arXiv 2605.23872; Qwen3 0.6B–30B-A3B, Llama, DeepSeek):
  1. **Ventana estrecha**: ~4 capas centradas en ~0.5 de la profundidad; con más de ~4 capas empeora (n=6 ya es
     negativa). La nuestra tenía 12: eso explica F0.
  2. **Euler amortiguado, con profundidad total constante**: `x_{k+1} = x_k + (1/K)·(g(x_k) − x_k)` en *todas* las K
     pasadas, incluida la primera, anclando cada una a su propia entrada. La suma de pasos es 1, como el modelo
     original. F0b hace la primera pasada completa y amortigua solo las extras (profundidad total 1 + α(T−1)), así
     que sigue sobrepasando.
  3. **Caché**: las pasadas del bucle no escriben KV; una pasada extra («stash») la escribe con el estado final
     (caché del mismo tamaño que el base). Sin esa pasada, el resultado es catastrófico.
  4. **Resultado**: +1 a +2.6 pp en tests de conocimiento (MMLU-Pro, GPQA, ARC), el 87 % de las celdas sin pérdida,
     configuración elegida por modelo sobre la misma batería (sesgo de selección). No publican la precisión en
     GSM8K/MATH. Con decodificación completa en bucle, +22 % de tiempo.
- **Por entrada** (*PoLar*, arXiv 2606.06574): saltar o repetir segmentos contiguos elegidos por un predictor de
  ~2 M parámetros. El oráculo muestra mucho margen; el predictor da +4 pp pass@1 en DART-Math (Llama-3B). Un bucle
  fijo para todas las entradas no se evalúa.

Conclusión: con nuestros 100 ítems de GSM8K, un efecto de +1–2 pp no se distingue del ruido (IC ±6 pp). La variante
fiel sin entrenar (F0c) sería: ventana de 4 capas (p. ej. 14..17 = 3 DeltaNet + 1 atención), Euler amortiguado
K=2 desde la primera pasada, y medirla con N ≥ 500 en GSM8K más un test de conocimiento. Coste en el motor: una
instantánea por pasada (no solo en las extras) y α = 1/K en todas; latencia esperada en torno a +12 % con K=2.

## Resultado F0c (consola, 2026-12-06, `"euler": true`, K=2, α=1/2)
Implementación: la instantánea y la mezcla de F0b también corren en la pasada 0 (`engine_loop_begin(..., euler)`), así
que cada pasada es `x ← x + ½·(g(x) − x)` anclada a su propia entrada. El estado por pasada (caché KV y DeltaNet)
sigue siendo propio de cada pasada, como en F0; no se implementó el «stash» del artículo. Las ventanas válidas deben
terminar en una capa de atención: 16..19 (centro 0.55 de la profundidad) y 12..15 (0.42), ambas con 3 DeltaNet + 1
atención. GSM8K test, primeras **500** preguntas, greedy, `max_tokens` 512; T=1 de la misma sesión:

| Config | Aciertos | Wilson 95 % | Gana / pierde vs T=1 | McNemar p | Latencia mediana | Tokens mediana |
|---|---|---|---|---|---|---|
| T=1 | 461/500 | 0.895–0.942 | — | — | 9.0 s | 191 |
| 16..19, K=2 | 461/500 | 0.895–0.942 | 15 / 15 | 1.00 | 11.3 s | 223 |
| 12..15, K=2 | 455/500 | 0.882–0.932 | 10 / 16 | 0.33 | 10.9 s | 209 |

La receta fiel sin entrenar ya no daña (F0: −18 pp), pero tampoco gana: con 500 pares un +2 pp habría dado del orden
de 10 ganadas netas y salen 0 y −6. Cambia el 97–99 % de los textos respecto a T=1 sin mejorar el acierto, y las
respuestas salen un 9–17 % más largas (+21–26 % de latencia). Coincide con el artículo, que no publica precisión en
GSM8K y cuyas ganancias (+1–2.6 pp) son en tests de conocimiento con configuración elegida por modelo.
**P3-13 cerrada**: sin entrenar, el bucle no aporta en el 9B para razonamiento matemático; la única vía con
evidencia de ganancia real es entrenar conectores (F1), fuera del alcance actual.
