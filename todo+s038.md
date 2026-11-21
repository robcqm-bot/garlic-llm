# todo+s038.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s037. Privado.

## C. Completado
Por instrucción expresa del propietario se aparca LoRA y se retoma desarrollo
de la aplicación. Entregable de observabilidad (primer paso de la secuencia
docs/design/2026-11-20-backlog-addendum.md): /health conserva status=ok y añade
api_job_state=idle/queued/running. Snapshot bajo api_mu, envío fuera del mutex.
Pruebas sobre servidor real con fachada host: ciclo completo de estados y
running preservado al apagar/encender API con trabajo vivo. 64 checks PASS.
Baseline y validación final Garlic: 17/17 suites PASS. Remote-update baseline
PASS con mocks y comandos en cuarentena rechazados antes de red. OpenAPI JSON
válido, diff --check PASS. Revisión independiente de código sin bloqueantes.
Versión app 1.35, compilación local ELF/oelf/eboot/PKG completada.

## D. Decisiones y límites
Estado de trabajos API solamente, incluida cualquier operación que use su cola;
running incluye preparación y respuesta, no sólo inferencia. UI local fuera de
esa cola. idle no garantiza disponibilidad del modelo/GPU ni reserva el motor.
HTTP 200 sigue significando servidor vivo. Sin cambios de inferencia.
Sin contacto con consola, payloads, instalación, publicación ni llamadas externas.
Loopback de pruebas únicamente. Gates hardware y cuarentena remota vigentes.
LoRA y evaluación de modelos quedan aparcados; no continuar s037 §G.

## E. Artefactos
chat/api.c, tests/api_server_test.c, chat/assets/openapi.json, README.md,
docs/API-TRANSPORT.md y build_chat.py.
build/tests-s038-baseline.log, build/tests-s038-final.log,
build/build-s038-local.log; ../ps4-remote-update/tests-s038-baseline.log.
build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg: 41156608 bytes;
SHA256 1ab0eec2010f3fcd912886514759720b7a5925f780b455f81edf9d0c4d394777.
USB D ausente; sin sync.

## G. Siguiente
Continuar observabilidad P0 de la app: registrar snapshot /health en informes
pc/bench.py, tolerando servidores anteriores y ausencia del endpoint. No tratar
idle como permiso/reserva, no reintentar generación automáticamente. Pruebas
con servidor simulado local. Mantener aparte los gates de hardware bloqueados.

## H. Reanudar y cierre de sprint
Siguiente s039. Leer esta continuidad, verificar estado y baseline antes de editar.
Aprendizaje conservado en docs/API-TRANSPORT.md con evidencia y límites:
salud HTTP, cola API y disponibilidad global son observaciones distintas.
No nueva skill/tool: extensión pequeña de servidor y test existentes suficiente.
Estrategia siguiente: entregables de aplicación acotados, con prueba host y build,
sin prolongar investigación de adaptadores ni diagnóstico sin artefactos.
