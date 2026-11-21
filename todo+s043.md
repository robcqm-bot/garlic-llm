# todo+s043.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s042. Privado.

## C. Completado
P0-02, desconexiones tras tomar chat: sondeo portable de interfaz
api_client_gone(fd), implementado por peek no bloqueante en api.c y compartido
con cancelación en cola. No modifica done, memoria ni propiedad del socket.
api_run.inc sondea al entrar, antes/después del prefill síncrono, entre tokens,
antes de nuevos pasos y antes de responder. Resultado positivo queda latched:
un error consumido no puede perderse por un siguiente EOF. Sin streaming se
detecta reset sin esperar a enviar la respuesta completa. Se evita ese envío
si la conexión está perdida. Error en último evento SSE impide emitir DONE.
Fallos de envío al final también se clasifican como desconectados.
api_client_disconnected cuenta detecciones; api_finish_disconnected clasifica
decode/respuesta en vez de stop/length. Las salidas antes de decode no inventan
un finish de decode. Limpieza de UI/referencias intacta, api_done sólo por caller.
Reproducción anterior: reset simulado durante prefill no streaming seguía
decodificando y emitía HTTP200 (4 fallos, normal/especulativo). Corregido.
Regresiones: 293 checks API run; 199 servidor. Reset antes de entrada, durante
prefill y decode, streaming/no streaming, normal/especulativo, error de un solo
sondeo, envío final fallido, limpieza y métricas. TCP reset/half-close reales
contrastan sondeo del servidor; motor simulado en test de ejecución.
Baseline/final 18/18 PASS; remote-update baseline PASS (mocks), revisión
independiente sin bloqueantes. OpenAPI válido, diff --check PASS.
Build app 1.38 ELF/oelf/eboot/PKG PASS con OpenAPI actualizado incluido.

## D. Límites
Prefill y pasos GPU son síncronos: reset dentro de engine_run se observa al
retornar, sin interrumpir trabajo GPU en curso. No se modifica engine_run ni
se promete latencia de cancelación GPU. EOF preserva half-close válido; datos
entrantes pendientes pueden ocultar error hasta que se vuelva observable.
Contadores de tokens reflejan producción, no entrega reconocida por TCP.
Error antes de entrar deja conversación intacta; tras comenzar se usa limpieza
normal. No liberar descriptor/job mientras api_job o GPU lo usen.
Sin contacto consola, payloads, publicación o despliegue. Sólo loopback/mocks.
/health cerrado, LoRA aparcado (sólo se comprueba limpieza de referencias ya
existente). Hardware y cuarentena remota vigentes.

## E. Artefactos
chat/api.c/.h, chat/api_run.inc, tests/api_run_test.c,
tests/api_server_test.c, build_chat.py, README.md, chat/assets/openapi.json,
docs/API-TRANSPORT.md, docs/design/2026-11-20-backlog-addendum.md.
build/disconnect-s043-repro.log, build/tests-s043-baseline.log,
build/tests-s043-final.log, build/build-s043-local.log;
../ps4-remote-update/tests-s043-baseline.log.
PKG build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg: 41156608 bytes;
SHA256 97bf79f6ea570763865849f46a2569ea371f04beb7b1c33bee77e36141fbcc41.
USB D ausente, sin sync; fixture de clave local eliminada por test.

## G. Siguiente
Desconexiones del alcance actual cerradas con límites anteriores. Continuar
P0-01: registrar tiempo de prefill en telemetría API, que hoy mide decode pero
no expone duración de prefill. Medir llamada completa con reloj monotónico,
separando intentos fallidos/cancelados y sin llamarlo tiempo GPU puro.
Pruebas con reloj/motor simulados, build local. No temperatura inventada ni
reapertura de /health, LoRA o pruebas de consola.

## H. Cierre y reanudar
Siguiente s044. Estado/baseline antes de editar.
Aprendizaje en docs/API-TRANSPORT.md: observar cancelación en fronteras seguras,
latchear errores consumibles y separar producción de entrega y desconexión de
finish normal. Evidencia y límite GPU síncrono conservados en documentación.
Fachada y tests existentes ampliados; no nueva skill necesaria. Estrategia:
volver a la métrica prefill ya exigida por P0-01, sin ampliar indefinidamente
el diagnóstico de conexiones ni prometer interrupción no implementada.
