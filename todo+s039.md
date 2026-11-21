# todo+s039.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s038. Privado.

## C. Completado
Siguiente pendiente de s038: pc/bench.py informe v3 con health_before y
health_after en cada ejecución, incluidas filas con error de generación.
Observaciones con observed_at (Unix, inicio de consulta), status, api_job_state
y error diagnóstico; clave de API propagada, texto de excepciones health omitido.
Consultas fuera de cronómetro y ventana de stats. Timeout socket min(2 s,
request_timeout). No gating, reserva, polling ni reintentos de generación.
Compatibilidad con health antiguo sin estado y endpoint ausente/inválido.
Selftest loopback cubre idle/queued/running, legacy, HTTP404/503, JSON inválido,
objeto inválido, estado desconocido, persistencia JSON y un POST por ejecución.
Timeout simulado verifica propagación y ausencia de texto privado; filas de
generación fallida conservan ambas observaciones. Selftest añadido al runner.
Baseline 17/17 PASS; final 18/18 PASS. Remote-update baseline PASS (mocks).
bench --selftest, py_compile, diff --check PASS. Revisión independiente sin
bloqueantes. Build local completo ELF/oelf/eboot/PKG de app 1.35 PASS.

## D. Decisiones y límites
Health no mide disponibilidad GPU/modelo ni UI; idle no autoriza inferencia.
Fallo health no convierte generación exitosa en error ni altera su resumen.
Snapshots en los bordes, sin observación durante la generación. Servidores
antiguos: status=ok y api_job_state=null; ausencia/error identificados aparte.
Timeout de socket no garantiza plazo total contra goteo de bytes. Stats/models
conservan sus timeouts existentes. No cambios en app ni versión de paquete.
Sólo localhost y pruebas offline: sin consola, payloads, despliegue o publicación.
LoRA aparcado y gates de hardware/cuarentena remota vigentes.

## E. Artefactos
pc/bench.py, tests/run.py, README.md, docs/API-TRANSPORT.md.
build/tests-s039-baseline.log, build/tests-s039-final.log,
build/bench-s039-baseline.log, build/bench-s039-final.log,
build/build-s039-local.log, build/bench-health-s039/report.json (mock, no PS4).
../ps4-remote-update/tests-s039-baseline.log.
PKG build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg: 41156608 bytes;
SHA256 e5b18c7f986bb59d45ac3c775fc5460b45aeb92196ece2817c02ff9d0a7aa8da.
USB D ausente; sin sync.

## G. Siguiente
Entregable solicitado completo. Continuar el siguiente P0 local del backlog,
manteniendo evidencia host separada de gates de consola; no volver a LoRA.
Si se prioriza robustez del cliente, definir plazo total de observaciones health
y probar goteo real antes de afirmar duración máxima de cada consulta.

## H. Reanudar y cierre de sprint
Siguiente s040. Leer esta continuidad y validar baseline antes de editar.
Aprendizaje reconciliado en docs/API-TRANSPORT.md: observación diagnóstica debe
preservar el resultado primario y quedar fuera de su tiempo medido; timeout de
socket no equivale a deadline total. Evidencia: casos loopback y límite explícito.
Mejora del tool existente: selftest benchmark ahora corre en la suite habitual.
No nueva skill necesaria. Estrategia: reutilizar fixtures locales y cerrar cada
entregable pequeño con regresiones automáticas, sin abrir trabajo de hardware.

