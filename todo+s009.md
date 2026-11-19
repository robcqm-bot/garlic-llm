# todo+s009.md — continuidad Garlic LLM

2026-11-18, autoritativo. Predecesor s008. Repo:
`G:\Dev\Projects\GarlicLLM\garlic-llm`. Ignorar CONTINUA_AQUI.md.

## C. Completado

- Garlic1.24 completo instalado por propietario, cinco modelos preservados.
  Binario fuente49d24d7; paquete/hash en docs/bench/2026-11-18-package-1.24.json.
-54 peticiones previas1.24 dentro del mismo arranque: sin divergencia greedy
  entre normal/fijo/adaptativo en cargas probadas; no equivalencia distribucional.
- Nueva calibración:126 peticiones adicionales, cero errores de benchmark,
  conteos exactos y modo confirmado por petición; restauración verificada.
  108 para holdK1/2/3 y18 pruebas mecanísticas adicionales en impredecible.
  Total1.24 hasta aquí180 peticiones benchmark, cero errores durante las tandas.
- Configs hold cambian sólo límites min/start/max respecto a v1. Warmup2 y
  fallback económico conservados. Sin up/down/revert; fallback sigue posible.
  Cada bloque36 peticiones (3 por modo/carga), perfiles secuenciales; controles
  fixedK2/normal contemporáneos. No térmica. Protocolo registrado antes de medir.
- Repetitivo T0:9/9 tríos fixed/adaptive/normal con texto idéntico.
- Host inicial8/8 PASS,614 checks. No cambios de código ni binario esta sesión.
- Revisión suplementaria independiente confirmó cálculos, deltas, límites K,
  restauración, coincidencia greedy y límites de inferencia. Auditoría contractual
  externa sigue pendiente por cuota agotada; no se consumieron claves/API externas.

## D. Evidencia y decisiones

Mediana cliente frente a fijo del mismo bloque (%):

| Perfil | Corto | Repetitivo | Impredecible | Código |
|---|---:|---:|---:|---:|
| holdK1 | -14.44 | -20.18 | -15.58 | -23.95 |
| holdK2 | -2.24 | -0.28 | -16.40 | -0.22 |
| holdK3 | -3.19 | +2.42 | -16.71 | -3.73 |

Fallback impredecible2/3,3/3,3/3 respectivamente. Ningún perfil justifica
promoción ni mejora>=5% en dos cargas en esta exploración. No ampliar búsqueda
de profundidad para perseguir un resultado favorable.

Pruebas mecanísticas holdK2, cambiando una clave por condición, sólo impredecible:

- Warmup8: adapt26.88 vs fijo28.21 tok/s (-4.71%), fallback1/3.
- Worsen0.99: adapt27.24 vs fijo28.27 (-3.64%), fallback0/3.

El margen0.99 es instrumento diagnóstico, NO propuesta de producción.
Menos fallback coincide con menor pérdida, pero textos T1.3 y trabajo difieren:
NO prueba causalidad, NO demuestra referencia errónea ni cuantifica coste
atribuible al fallback. La referencia normal local no se expone directamente
en los reportes actuales. Antes de corregirla hace falta observabilidad de esa
referencia y de las decisiones/costes asociados, con perturbación medida.

**Estado PR-06 parcial:** mantener fijoK2. No promover perfil v1/hold ni pasar
a PR-07. No está demostrado que ajustar umbrales baste para cumplir el Gate.

## E. Artefactos y fiabilidad

Protocolo: docs/bench/depth-calibration-1.24.md. Configs y reportes:
`docs/bench/2026-11-18-hold-k*-config.txt`, `...hold-k*-1.24.json`.
Resumen verificado: `docs/bench/2026-11-18-depth-calibration-1.24-summary.json`.
Log crudo ignorado: build/ps4-install/depth-calibration-1.24-log.txt.

Antes de medir HTTP dejó de responder (timeouts de preflight, excluidos de las
126 peticiones). FTP y captura solicitada por archivo seguían funcionando;
UI en pantalla de chat, API verde. Se recuperó apagando/encendiendo sólo API
con L3 vía garlic_keys.txt. No reinicio de app/consola. Causa no demostrada;
guardar como incidencia de fiabilidad después de un periodo sin peticiones.
Log previo: build/ps4-install/pre-calibration-1.24-log.txt. No afirmar corregido.

Al terminar: fixtures bench ausentes; garlic_spec.txt =2 0.5, garlic_api.txt =1;
health200/statusok. No queda inyección pendiente ni hace falta reinstalar/reabrir.
Modelos locales ignorados models/:5617502360bytes; conservar todos.

## G. Trabajo siguiente

1. Diseñar observabilidad acotada de referencia normal, costes y motivo de decisión
   antes de modificar fallback. Aprovechar núcleos portables/tests; revisión
   independiente y ELF obligatorios si se toca código. No log síncrono por token.
2. Diferenciar sobrecoste de warmup, selección de K y fallback; repetir controles
   comparables. Ninguna de estas muestras pequeñas constituye Gate.
3. Reproducir y diagnosticar HTTP sin respuesta tras inactividad, sin confundir
   recuperación de API con causa raíz ni suspender la consola.
4. Siguen pendientes Gates de rendimiento/distribución/térmica y auditoría externa.
   LoRA hardware sigue sin arena64MiB en perfil9B+voz. No retomar puente USB KBM.

## H. Reanudar

PS4 192.168.137.2, FTP anónimo2121, API8080;9090 BinLoader, nunca HTTP.
No reposo. K2 estable, Garlic1.24. Zig0.13/OpenOrbis/.NET locales.
Git -c safe.directory=G:/Dev/Projects/GarlicLLM/garlic-llm; sólo commits locales,
sin push autorizado. No sobrescribir instalación con PKG pequeño (modelos app0).
