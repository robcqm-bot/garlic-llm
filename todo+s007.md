# todo+s007.md — Continuidad Garlic LLM

Sesión: **2026-11-18 · autoritativo**. Predecesor: `todo+s006.md`.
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

Se escribió y releyó `/data/garlic_spec.txt` con `0 0.5\n`: **la próxima apertura
usará decode normal**, pero el proceso que sigue abierto permanece en K fijo 2.
La versión instalada lee esa configuración sólo al iniciar. Se pidió al
propietario cerrar/abrir Garlic para continuar la comparación, sin abrir el teclado.
La API seguirá activa por `/data/garlic_api.txt=1`.

Tras confirmar nuevo arranque en modo K=0: benchmark normal con 30 ejecuciones
por escenario. Luego configurar adaptación, reiniciar y medir; una corrida
estricta final debe intercalar condiciones y evitar carga de host ajena al bench.
No dejar todos los ensayos como si fueran normal si no se verificó el log de arranque.

Siguen pendientes auditoría contractual externa, Gates PR-04/05 y sincronización
canónica/CI. No se hizo push. Modelos conservados en `models/`, con manifiesto
y hashes, por instrucción del propietario.

## G. Reanudación

1. Leer este documento y docs/bench/README.md.
2. Comprobar si el propietario ya reinició Garlic: consultar log por FTP antes
   de etiquetar una tanda como normal (K=0).
3. Ejecutar benchmark normal, luego adaptativo, y verificar datos completos.
4. No cerrar PR-06 ni saltar a PR-07 mientras falten Gates correspondientes.
5. El trabajo de periféricos quedó detenido por instrucción del propietario;
   no se instaló ningún servicio USB ni plugin de control.

## H. Prompt

Continuar Garlic desde s007. 1.23 instalada y API operativa; baseline fijo de
150 requests guardado. Configuración de próximo arranque ya preparada para K=0;
esperar/confirmar reinicio real antes de medir normal. Fuente incluye logger
corregido y benchmark robusto; ambos revisados y comprobados en host, logger
también compilado a ELF pero no desplegado. LoRA no cabe con su reserva actual.
Medir antes de afirmar mejoras; no retomar periféricos salvo nueva instrucción.
