# todo+s007.md — Continuidad Garlic LLM

Sesión: **2026-11-18 · histórico**. Predecesor: `todo+s006.md`.
Sucesor autoritativo: **`todo+s008.md`**.
Copia de trabajo: `G:\Dev\Projects\GarlicLLM\garlic-llm`.
No usar `CONTINUA_AQUI.md`, por indicación expresa del propietario.

## C. Completado

- Propietario instaló el paquete completo 1.23 y abrió Garlic en la PS4.
- `/health` respondió ok; `/openapi.json` confirmó 1.23 y `/v1/models` Qwen3.5-9B.
  Petición real produjo `API funcionando.` (3 tokens, sin error).
- **Baseline fijo real: 150/150 peticiones sin errores**, 30 por cada una de las
  cinco cargas. Reporte completo y entorno en `docs/bench/`; ver su README.
- Primer intento bloqueado dentro del teclado modal: evidencia en captura/log
  de `build/ps4-install/`; cancelado y excluido. Círculo por `garlic_keys.txt`
  cerró el modal y permitió reiniciar el benchmark limpiamente.
- Corregido el logger real: JSON largo se cortaba a 420 bytes y contenía NUL.
  Nuevo núcleo portable `chat/log_line.h/.c`, storage por llamada, expansión
  hasta 64 KiB, newline único y truncamiento explícito ante OOM/oversize.
- Endurecido `pc/bench.py`: checkpoint inicial previo a red y después de cada
  resultado, guardado atómico, límites de errores consecutivos y timeout,
  rechazo de SSE sin finish_reason/[DONE] y de NaN/Inf como timeout.
- **Host: 7/7 PASS, 562 checks**; 18 del logger. Selftest del benchmark PASS,
  incluidos reporte previo interrumpido, EOF SSE truncado, fallos repetidos y
  timeout real de socket. py_compile PASS.
- **ELF compilado** con la corrección del logger:
  `build/verify-logging/ps4ai.elf`. No se reemplazó el PKG completo 1.23.
- Revisión suplementaria por agente independiente: dos P2 del nuevo benchmark
  reproducidos y corregidos (EOF falso éxito y reporte anterior falsamente
  vigente), corrección de NaN/Inf, revisión del logger sin nuevos fallos concretos.
  No sustituye auditoría contractual externa pendiente.

## D. Resultados y límites

Medianas cliente: corto 29.985 tok/s; repetitivo 45.365; impredecible 27.870;
código 27.680. Contexto largo: TTFT 16.481 s, prefill 1,234 tokens y respuesta
de tres tokens; su throughput total no representa decode.

No se ha demostrado mejora del modo adaptativo. Faltan normal/adaptativo y
equivalencia distribucional; la temperatura no se registró. El baseline es
preliminar: durante contexto largo hubo pruebas/compilación host, y todas las
peticiones usaron seed=1. No confundir ventanas de stats con métricas por request.

**Bloqueo funcional LoRA confirmado en hardware:** el arranque no pudo reservar
64 MiB en Garlic; no puede preparar adaptadores en este perfil 9B/voz. Diseñar
un presupuesto compatible antes de declarar cerrado el Gate PR-04. No aplicar
reutilización de memoria de voz/MTP sin probar sus vidas útiles.

## E. Estado

| Área | Estado |
|---|---|
| App instalada | 1.23, código PR-06 de `611e8eb` |
| Baseline fijo | Medido, 150 requests, 0 errores |
| Control adaptativo | Host verificado + compilado; no medido aún |
| Logger corregido | Host verificado + ELF compilado; no desplegado |
| Benchmark endurecido | Selftest y revisión suplementaria PASS |
| LoRA en esta PS4/perfil | No disponible: arena de 64 MiB no cabe |
| PR-06 contra backlog | Parcial: A/B y auditoría contractual pendientes |

## F. Pendiente inmediato

**Las tres tandas terminaron**; ver §I y §J. Adaptativo v1 NO superó el Gate.
Se restauró `/data/garlic_spec.txt` a `2 0.5\n` y se archivó el archivo adaptativo
como `/data/garlic_spec_adaptive.v1-tested-20261118.txt`.
**La próxima apertura será fija K2**, pero el proceso abierto conserva adaptación.
Se pidió al propietario cerrar/abrir únicamente Garlic para devolverlo a fijo,
sin poner la consola en reposo. Verificar log de arranque antes de afirmar que volvió.
La API seguirá activa por `/data/garlic_api.txt=1`.

No iniciar otra tanda completa a ciegas: aislar primero la diferencia de prefill
y revisar warmup/ventanas/fallback con los datos obtenidos. La comparación siguiente
debe permitir cambiar modos dentro del mismo arranque, conservando autotune, y
una validación estricta debe intercalar condiciones y registrar temperatura.

Siguen pendientes auditoría contractual externa, Gates PR-04/05 y sincronización
canónica/CI. No se hizo push. Modelos conservados en `models/`, con manifiesto
y hashes, por instrucción del propietario.

## G. Reanudación

1. Leer este documento y docs/bench/README.md.
2. Confirmar reapertura en modo fijo (se retiró el perfil v1 de la ruta activa).
3. Revisar §J y aislar prefill antes de cambiar sampling o declarar equivalencia.
4. No cerrar PR-06 ni saltar a PR-07 mientras falten Gates correspondientes.
5. El trabajo de periféricos quedó detenido por instrucción del propietario;
   no se instaló ningún servicio USB ni plugin de control.

## H. Prompt

Continuar Garlic desde s007. 1.23 instalada y API operativa; baseline fijo de
150 requests guardado más normal de 150 (§I) y adaptativo de 150 (§J).
Perfil v1 no cumple el Gate. Próximo arranque preparado para volver a fijo K2.
Fuente incluye logger
corregido y benchmark robusto; ambos revisados y comprobados en host, logger
también compilado a ELF pero no desplegado. LoRA no cabe con su reserva actual.
Medir antes de afirmar mejoras; no retomar periféricos salvo nueva instrucción.

## I. Tanda normal y preparación adaptativa (2026-11-18)

- La consola quedó con luz blanca parpadeante y sin responder a botones; FTP
  seguía activo, app suspendida. WoL no la recuperó; no había pairing Remote Play.
  Se retiró el script de recuperación pendiente. El propietario recuperó la
  consola con desconexión de alimentación siguiendo el procedimiento de Sony.
- Nuevo arranque verificado por API y log: 1.23, K máximo 0, theta 0.5.
- **Normal: 150/150 requests, 0 errores**, 30 por cada una de las cinco cargas;
  sin ciclos spec. Raw y metadatos guardados en `docs/bench/`.
- Medianas cliente normal/fijo: corto 19.820/29.985; repetitivo 24.075/45.365;
  impredecible 23.475/27.870; código 19.875/27.680 tok/s. TTFT contexto largo
  normal/fijo: 15.854/16.481 s. Comparación preliminar secuencial, sin termometría.
- Textos greedy iguales en los 60 pares de contexto largo y repetitivo.
  No equivale a demostrar equivalencia distribucional del muestreo.
- Primer request normal: flag exact_tokens=False por omisión de contador cero
  en BEFORE, pero eventos/delta/contador final coincidieron en 34 tokens. Raw
  preservado. Corregido el cliente: omisión sólo BEFORE se interpreta cero;
  AFTER debe contener contador; valores inválidos/null no se convierten a cero.
  Selftest y py_compile PASS; revisión suplementaria de lectura realizada.
- Configuración adaptativa v1 registrada antes de medir: K1..3, start2,
  window4, dwell8, warmup2, low0.3, high0.75, improve0.05, worsen0.05, ratio0.5.
  Escrita y releída en PS4; pendiente de cerrar/abrir Garlic para aplicarla.
- No se recompiló ni cambió la app instalada durante estas mediciones.

## J. Adaptativo v1 y resultado del Gate

- Arranque confirmado: configuración adaptativa activa, K inicial2, API ok.
  **150/150 requests, 0 errores de API**, contadores exactos; total de las tres
  tandas: 450 peticiones de benchmark sin errores de API.
- Throughput cliente adaptativo/fijo: corto28.310/29.985, repetitivo46.055/45.365,
  impredecible24.620/27.870, código23.815/27.680. No mejora >=5% en dos cargas.
- K1..3 observados; 106 up,66 revert,56 down,28 fallback. La ventana y política
  produjeron fallback en 28/30 requests impredecibles, con pérdida frente a fijo.
- Contexto largo cambió `100` a `30`; repetitivo conservó 30/30 textos.
  Un probe adicional max_tokens1 devolvió `3`, sin decode/warmup posible: la
  diferencia se origina en prefill. No se atribuye al controlador sin prueba.
  Revisor independiente no halló un bug concreto: mismo prefill fijo/start2;
  posible autotune por arranque, a confirmar con modos dentro de un mismo boot
  y registro del token/logits antes de decode. Calidad queda `unconfirmed`.
- **Gate adaptativo NO superado; PR-06 no se cierra ni se pasa a PR-07.**
- Corrección adicional: log de API se emitía antes de publicar SpecFigures y
  lora_freed, mezclando tokens actuales con métricas spec previas. Movido después
  del push y antes del reset; regresión host y revisión suplementaria confirman.
  **7/7 PASS,566 checks (api_run147)** y ELF compilado; fuente no desplegada.
- No hubo cambios de código instalado entre condiciones. Reportes y límites
  detallados en docs/bench/README.md. No hay prueba distribucional ni térmica.
- Estado seguro preparado: próximo arranque fijo K2/theta0.5. Perfil experimental
  archivado, no eliminado. Pendiente confirmar que el propietario reabrió Garlic.

## K. Restauración confirmada

El propietario cerró y abrió Garlic. Log verificado: `fixed mode`, K máximo2,
theta0.50; `/health` respondió HTTP200 `status=ok`. La consola ya está en fijo,
no queda pendiente otra reapertura para retirar el perfil v1.
El siguiente trabajo es aislar prefill/autotune y rediseñar/calibrar la política;
no volver a ejecutar el perfil v1 como si estuviera aprobado.
