# todo+s008.md — continuidad Garlic LLM

Sesión2026-11-18, histórico. Predecesor: `todo+s007.md`.
Sucesor autoritativo: **`todo+s009.md`**.
Repo: `G:\Dev\Projects\GarlicLLM\garlic-llm`. Ignorar CONTINUA_AQUI.md.

## C. Completado

- 450 peticiones benchmark1.23, cero errores API: fijo/normal/adaptativo v1,
  30 por carga/modo. Evidencia y límites en docs/bench/README.md.
- Perfil adaptativo v1 NO supera Gate; consola restaurada fijo K2/theta0.5,
  health200. No avanzar a PR-07 ni promover el perfil.
- Tres probes adicionales del fijo restaurado también devolvieron `3` como
  primer token; variación de prefill no exclusiva de adaptación. Autotune por
  arranque es hipótesis, sin demostrar.
- Fixture1.24 permite seleccionar normal/fixed/adaptive al inicio de cada
  request API, después de reset y antes de prefill. Sin archivo se conserva
  el comportamiento de arranque. El siguiente reset restaura la política.
- Parser portable estricto y lectura consola acotada cap+1. Configuración
  diagnóstica separada de producción.503 ante configuración inválida o head
  no disponible; no nuevo endpoint HTTP. Token prefill registrado en log.
- Orquestador pc/bench_modes.py: orden rotatorio dentro del mismo lanzamiento,
  checkpoints, contadores que confirman modo, FTP rename/readback, restauración
  finally y originales guardados en reporte para recuperación.
- Host8/8 PASS,614 checks; selftest bench_modes PASS, incluidos binario viejo,
  caída de red, fallo rename y fallo restauración. ELF enlazado3857944bytes.
- Revisión independiente suplementaria: TOCTOU stat/read_all confirmado y
  corregido con lectura acotada; contadores documentados como intentos;
  complete=false ante restauración fallida. No sustituye auditoría contractual.
- En PS4 real se verificó rename sobre destino existente/readback usando
  archivos de prueba propios, después borrados. No se activó fixture todavía.
- PKG completo1.23 preservado por rename en build/releases/Garlic-LLM-1.23-full.pkg,
  hash e6959f4908f6e32202576261ef340d30beb68a57a730859109fba95a71ab522c.

## D. Límites y lecciones

Medir dentro de un mismo lanzamiento antes de atribuir variación al controlador.
Max_tokens1 aísla prefill. Normal puede usar batching diferente al head activo.
Los contadores diagnósticos cuentan intentos aplicados, incluso prefill fallido.
No confundir fixtures leídas por request con configuración productiva de arranque.
El contador confirma aplicación;1.23 ignora los archivos y debe causar aborto.
Finalmente no corre si muere el proceso/PC; restaurar desde originales del reporte.

LoRA sigue bloqueado en hardware: falta arena64MiB con9B+voz; no probado adaptador.
Equivalencia distribucional y térmica no demostradas. Auditor contractual externo
sin cuota: pendiente; no consumir claves ni afirmar aprobación contractual.

## E. Estado por archivo

chat/spec_bench.* parser portable; main.c fixture acotada; engine.h/engine_spec.inc
aplicación en frontera de generación; api_run.inc contador y log prefill;
pc/bench_modes.py orquestador; tests/spec_bench_test.c y api_run_test.c regresiones;
OpenAPI y docs/bench/same-launch.md contrato. build_chat.py versión9B1.24.
Modelos preservados en models/ ignorado,5617502360bytes, manifest/hashes locales.

## G. Pendiente

**Actualización final:** USB conectado en PC como D: PS4-JB/exFAT. Lectura local
completa terminó con SHA256 idéntico al origen:
7cd3b5391d4d4b5feca77cd0f5b34b28780cee2465898b377dccf2899dedde49.
Renombrado a `D:\Garlic-LLM-1.24-PR06-full.pkg` (5662703616bytes), con archivo
.sha256 e INSTALAR-GARLIC-1.24.txt escritos y sincronizados. Ya no falta verificar
ni copiar; pendiente propietario expulsa USB, instala en PS4 sobre app existente
y abre Garlic. No desinstalar primero. No ejecutado aún el diagnóstico1.24.
Los puntos de transferencia siguientes son histórico del incidente resuelto.

1. PKG completo1.24 generado5662703616bytes, hash
   7cd3b5391d4d4b5feca77cd0f5b34b28780cee2465898b377dccf2899dedde49.
   Transferencia FTP completada a /mnt/usb0/Garlic-LLM-1.24-PR06-full.pkg.part,
   SIZE remoto igual al origen. Readback SHA256 interrumpido cerca43% con451:
   usb0 quedó vacío/no montado; API health200 sigue activo. NO verificado,
   NO renombrado a.pkg ni instalado. Se pidió conectar USB a PC para verificar
   localmente y finalizar. No repetir transferencia completa sin inspeccionar.
   Propietario confirmó desconexión accidental y reconectó en PS4. usb0 reapareció
   con el.part y SIZE correcto. Segundo readback resultó muy lento; se detuvo
   sólo el proceso lector verify124.py y se pidió mover USB a PC. No se renombró
   ni instaló; esperar volumen Windows y verificar hash local antes de finalizar.
2. Propietario instala y abre1.24. No sobrescribir con PKG pequeño: modelos app0.
3. Ejecutar prefills intercalados, luego greedy completo, evaluar diferencias.
4. Rediseñar/calibrar política y repetir matriz y Gates; PR-06 sigue parcial.
5. No retomar puente USB teclado/mouse, por instrucción de centrarse en Garlic.

## H. Reanudar

**Pruebas1.24 terminadas:** propietario instaló y abrió1.24; health/OpenAPI
verificados.54 peticiones intercaladas dentro del mismo arranque, cero errores:
9 prefills max_tokens1 (token16, texto1 en todos),18 greedy completas
(contexto largo/repetitivo,3 por modo/carga) y27 de corto/impredecible/código.
Textos greedy idénticos entre modos y rondas:100 y cuenta1..60 respectivamente.
Esto no acredita corrección: la respuesta correcta de repeticiones era120.
No hay divergencia fijo/adaptativo en este arranque; causa entre arranques sigue
sin demostrar (autotune hipótesis). No prueba equivalencia distribucional.

Medianas cliente tok/s normal/fijo/adaptativo: corto20.26/30.62/29.14;
repetitivo24.13/45.57/46.41; impredecible23.60/27.91/26.49;
código20.32/28.23/28.13. Contexto largo TTFT15.665/16.259/16.258s;
respuesta3tokens, no interpretar throughput total como decode.
Sólo3 muestras por modo/carga: diagnóstico, no Gate de rendimiento.
Adaptativo no demuestra mejora requerida; impredecible~-5.09% frente a fijo.
En repetitivo9up/7revert. Esta muestra1.24 tuvo cero fallback; no confundir con
28/30 del arranque anterior1.23 ni atribuir causalidad sin controlar costes.

Reportes `docs/bench/2026-11-18-same-launch-*-1.24.json` y resumen
`2026-11-18-same-launch-1.24-summary.json`. Log crudo ignorado:
`build/ps4-install/same-launch-1.24-log.txt`. Sin nuevas modificaciones de código.
Fixtures restauradas ausentes, config productiva2 0.5 y health200 verificados.
No se necesita reiniciar app: el próximo reset restaura modo fijo. PR-06 parcial;
siguiente trabajo calibrar/rediseñar política, después repetir Gates completos.

PS4 192.168.137.2, FTP anónimo2121, API8080;9090 es BinLoader, nunca HTTP.
No poner en reposo. Sólo cerrar/abrir app si lo requiere una instalación.
Git requiere -c safe.directory=G:/Dev/Projects/GarlicLLM/garlic-llm.
Zig0.13/OpenOrbis/.NET locales. No push autorizado; sólo commit local.
Conservar modelos/paquetes. Documento vigente s008; previos históricos.
