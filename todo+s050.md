# todo+s050.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s049. Privado.

## C. Completado
Cerrados los tres cambios que s049 dejó pendientes: build_chat.py1.43,
chat/api.c y tests/api_server_test.c. Revisados contra HEAD414c58c, sin cambios
adicionales necesarios en implementación ni pruebas.
reply_json_error detecta Sb parcial/nulo y usa un cuerpo estático OOM con
cabecera en stack; conserva el status HTTP original y un solo api_rejected.
/models y /v1/models responden500 al fallar su JSON, nunca200 incompleto.
Se conservan auth, framing, liberación de Sb y propiedad worker/socket/job.
Pruebas por sockets reales loopback: buffers parciales/nulos,400/401/404/503,
ambos aliases de modelos500, contador único y recuperación posterior200.
Control negativo nuevo y aislado: tests actuales sobre api.c deHEAD414c58c
(sin arreglo) => exit1,339checks/40fallos. Mismo harness con arreglo =>
339checks/0fallos. No se alteró el checkout para reproducir el código anterior.
Baseline actual completa22/22PASS, incluye api_run975 y decoderOOM19checks.
Remote-updatePASS con mocks; no se modificaron repos hermanos.
Revisión independiente sólo lectura: sin bloqueantes ni pruebas adicionales
necesarias. diff --checkPASS. Build actual1.43 ELF/oelf/eboot/PKGPASS.
Documentado el contrato HTTP/OOM1.43 en docs/API-TRANSPORT.md.

## D. Decisiones y límites
Medido en host con inyección de contrato Sb y sockets loopback. No agotamiento
físico de heap, estabilidadGPU ni ejecuciónPS4. Sin despliegue ni publicación.
1.43 recoge ahora tanto las correcciones de auditoría de s049 como los fallos
HTTP de este cierre. No se amplía /health ni LoRA.
USB D:/GarlicLLM/garlic-llm ausente: sin sync.
El exportador de auditoría aún etiqueta1.42; no se generó otro paquete aquí.
Actualizar ese metadato antes de una nueva exportación, pendiente ya conocido.

## E. Artefactos y evidencia
build/close-http-oom-s050/tests-baseline.log:22/22PASS.
build/close-http-oom-s050/negative-control.log:339checks,40failed,exit1.
build/close-http-oom-s050/api-before.c y server-before.c:control aislado,
fuente api.c extraído deHEAD414c58c; ejecutable local sin consola.
build/close-http-oom-s050/build-local.log:build1.43PASS.
PKG build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg:
41222144bytes, SHA2565d6517e47a9eef0d276acdfdc7f51a3b025dc5417454c27ad3da279dcec155d8.
Código build_chat.py,chat/api.c,tests/api_server_test.c;
docs/API-TRANSPORT.md y este documento. Fixtures de clave eliminadas por tests.

## G. Siguiente
Trabajo HTTP/OOM pendiente de s049 cerrado. Para próximo sprint, elegir el
siguiente pendiente autorizado leyendo continuidad/backlog; Gates de hardware
siguen pendientes. Si se exporta auditoría nueva, derivar versión real del build
o corregirla explícitamente y verificar manifiesto. No enviar ZIP/PKG sin orden.

## H. Cierre y reanudar
Siguiente s051. Confirmar estado y hashes antes de atribuir resultados al fuente.
Conservado aprendizaje en docs/API-TRANSPORT.md: un fallo del serializador no
debe cambiar el rechazo de autenticación ni publicar éxito con JSON parcial;
el fallback debe contar una vez y no volver a asignar.
No nueva skill/tool: el harness existente cubre el contrato y el control negativo
prueba que detecta el defecto. Estrategia siguiente: continuar usando directorios
de evidencia por sprint; corregir versión del exportador cuando se vuelva a usar.
