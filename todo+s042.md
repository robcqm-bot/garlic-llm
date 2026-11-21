# todo+s042.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s041. Privado.

## C. Completado
P0-02: manejo de desconexión de chats todavía en cola. Reproducción previa
con reset TCP real: worker no terminaba y api_take devolvía el trabajo abandonado
(2 fallos, build/disconnect-s042-repro.log). Corregido en api.c: peek no bloqueante
con api_mu tanto en espera del worker como justo antes de tomar el trabajo.
Error fatal confirmado desengancha queued, libera busy y publica done. Sólo el
worker libera cuerpo/job y cierra su socket; api_take nunca devuelve cancelados.
Una vez tomado, sólo api_done termina la propiedad; no se cancela desde el worker.
Esperas de sondeo de 50 ms, sin logging bajo el mutex. Sin cambios en control
LoRA, motor de inferencia o /health. Versión app 1.37.
Pruebas servidor real bajo fachada host: 197 checks PASS, incluidos 8 resets
repetidos, recuperación/reutilización, errores BSD/SCE en toma, cierre parcial
válido y propiedad del trabajo tomado tras reset. Baseline 18/18 PASS y
remote-update PASS (mocks). Revisión independiente sin bloqueantes; comentarios
de done/propiedad ajustados según revisión. Build local ELF/oelf/eboot/PKG PASS.
Suite final completa: 18/18 PASS. diff --check PASS.

## D. Límites y decisiones
EOF no prueba abandono: cliente puede cerrar envío y seguir leyendo respuesta.
Se conserva ese caso; cierre completo grácil no es distinguible por TCP de
half-close. Datos entrantes pendientes pueden retrasar detección mediante peek.
No se promete cancelar todo abandono ni una inferencia ya tomada; manejo de
envío y errores en ejecución conserva rutas previas. Control jobs intactos.
MSG_PEEK=0x0002 verificado en header del SDK local, no en consola real.
Mutex serializa comprobación y toma; no liberar job/socket desde el hilo principal.
Sin consola, payloads, instalación, publicaciones ni red externa; sólo loopback.
/health cerrado y LoRA aparcado. Gates hardware y cuarentena remota vigentes.

## E. Artefactos
chat/api.c/.h, tests/api_server_test.c, build_chat.py, README.md,
docs/API-TRANSPORT.md, docs/design/2026-11-20-backlog-addendum.md.
build/disconnect-s042-repro.log, build/tests-s042-baseline.log,
build/tests-s042-final.log, build/build-s042-local.log;
../ps4-remote-update/tests-s042-baseline.log.
PKG build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg: 41156608 bytes;
SHA256 eb567ff46a23ea6d5406108cb3bc93706ce7bca47aff34e90a8cd6a560f02db9.
Fixture clave local eliminada. USB D ausente; sin sync.

## G. Siguiente
P0-02: comprobar desconexiones después de tomar el trabajo, especialmente en
prefill y respuesta no streaming. Primero reproducir con fachada portable y
definir un punto seguro de observación; conservar propiedad hasta api_done.
No prometer cancelación de kernels GPU ni inferir abandono de un simple EOF.
No ampliar /health ni volver a LoRA. Hardware fuera de alcance actual.

## H. Cierre y reanudar
Siguiente s043. Leer continuidad, estado y baseline antes de tocar código.
Aprendizaje reconciliado en docs/API-TRANSPORT.md con evidencia y límites:
FIN/EOF no distingue half-close de abandono; cancelación y claim deben compartir
mutex, conservando un único dueño de memoria/socket. Test negativo reproducido
antes del arreglo y regresiones sobre servidor real en loopback.
Tool/fachada existente ampliada; no hace falta nueva skill. Estrategia siguiente:
separar etapas en cola/tomado/en generación para no extender una cancelación
válida a memoria que ya está usando el motor.
