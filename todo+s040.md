# todo+s040.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s039. Privado.

## C. Completado
Robustez del pendiente explícito de s039: consultas /health del benchmark en
proceso aislado cancelable, presupuesto monotónico único min(2,request_timeout)
que cuenta arranque y trabajo de red. Al expirar: health_deadline_exceeded,
kill y recolección del proceso; no quedan observadores de fondo.
Clave por stdin, ventana oculta en Windows, respuesta JSON limitada a 4096 bytes.
HTTPError cierra su respuesta. Fallo al crear proceso queda como diagnóstico.
Metadatos health_timeout_scope=observer_process_budget y
health_response_max_bytes=4096 distinguen estos informes v3 de los anteriores.
Semántica health antes/después y tiempos de generación preservados.
Selftest final PASS: goteo real de cabeceras y cuerpo, presupuesto 1.5 s,
expiraciones medidas ~1.516 s y EOF observado. Casos saludables usan 2 s para
incluir arranque Python; 0.5 s provocó falsos fallos de compatibilidad en Windows.
Se conserva diagnóstico de regresión por caso en vez de ocultar fallos.
Revisión independiente y segunda revisión tras ajustar pruebas: sin bloqueantes.
Baseline Garlic 18/18 PASS y remote-update PASS con mocks. py_compile y
diff --check PASS. Compilación local completa ELF/oelf/eboot/PKG 1.35 PASS.
Suite final Garlic: 18/18 PASS, incluidas ambas regresiones de goteo.

## D. Decisiones y límites
Proceso cancelable elegido para abarcar DNS y lectura de cabeceras/cuerpo sin
hilos abandonados. Coste de arrancar Python queda fuera de generación medida.
Creación/recolección y planificación del SO pueden añadir sobrecoste: no es
garantía de tiempo real. El timeout de stats/modelos no cambia.
Sin cambios de app o versión de PKG. Sin consola, payloads, instalación,
publicación ni red externa; pruebas loopback solamente. LoRA aparcado y gates
de hardware/cuarentena remota vigentes.

## E. Artefactos
pc/bench.py, README.md, docs/API-TRANSPORT.md.
build/tests-s040-baseline.log, build/tests-s040-final.log,
build/bench-s040-final.log, build/build-s040-local.log,
build/bench-health-s040/report.json (mock, no rendimiento PS4).
Logs debug/first conservan fallos previos; no representan validación final.
../ps4-remote-update/tests-s040-baseline.log.
PKG build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg: 41156608 bytes;
SHA256 cadeb7e1a9a35cfd279521a7e5cf2434160a17ddc979606f65122af45f80a320.
USB D ausente; sin sync.

## G. Siguiente
Observación /health y robustez de su cliente completadas. Volver al siguiente
P0 de aplicación en el backlog autoritativo, con alcance y gate local concretos;
no extender salud indefinidamente ni retomar LoRA. Gates hardware pendientes.

## H. Reanudar y cierre de sprint
Siguiente s041. Leer continuidad, comprobar baseline y estado antes de editar.
Aprendizaje incorporado a docs/API-TRANSPORT.md: presupuesto incluye arranque,
casos saludables necesitan presupuesto representativo; comprobar EOF y no
inferir cierre a partir de envíos TCP. Evidencia y límites registrados.
Tool existente mejorado con cancelación y regresiones; ninguna skill adicional.
Estrategia: volver al producto tras cerrar este entregable, con entregables
locales pequeños y regresiones automatizadas.

