# todo+s044.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s043. Privado.

## C. Completado
P0-01: medición de prefill en telemetría API de app 1.39. Se registra
api_prefill_attempts sólo al llamar engine_run; timer monotónico rodea únicamente
esa llamada, excluyendo sondeo posterior y decode. Una distribución por retorno:
api_prefill_seconds (éxito sin desconexión observada), api_prefill_failed_seconds
(error motor), api_prefill_cancel_seconds (éxito motor con desconexión al retorno).
Error motor prevalece ante fallo+reset simultáneos; api_client_disconnected
conserva el segundo hecho. Sin llamada no hay intento/muestra. Un fallo/reset
posterior en decode no reclasifica el prefill completado.
Registro ampliado 40 a 48 nombres: inventario existente de 37 +4 nuevos necesita
41. Nombres nuevos caben completos en el límite de 27 bytes, sin truncamiento.
Tests ejecución 371 checks PASS (normal/especulativo): duración exacta 2.25 s
con reloj/motor falsos, tres resultados, simultaneidad, sin llamada y fallo/reset
posterior. Telemetría 26 checks PASS, incluida conservación de los 4 nombres
con 37 métricas preexistentes. Revisión independiente sin bloqueantes.
Baseline Garlic 18/18 PASS; remote-update baseline PASS con mocks.
OpenAPI JSON válido y diff --check PASS. Build local ELF/oelf/eboot/PKG PASS.
Suite final completa Garlic: 18/18 PASS.

## D. Semántica y límites
Tiempo de llamada completo: CPU/I/O/esperas GPU/sampling, no tiempo GPU puro.
Un sample cancelado no significa interrumpir GPU: se observa reset al retorno.
Cuando no hay llamada pendiente, suma de counts de tres distribuciones equivale
a intentos. Durante llamada, stats puede ver intento todavía sin muestra.
Las distribuciones ofrecen resumen de sesión y percentiles de ventana reciente;
no convertir un mean acumulado en tiempo exacto de una petición individual.
Limpieza de estado y propiedad de job/socket intactas. Aumento de registro es
memoria CPU estática, no arena de pesos GPU. Sin cambios de kernels.
Sin consola, payloads, publicaciones ni despliegue. Sólo mocks/loopback.
/health cerrado y LoRA aparcado; gates hardware/cuarentena remota vigentes.

## E. Artefactos
chat/api_run.inc, chat/telemetry.h, tests/api_run_test.c,
tests/telemetry_test.c, build_chat.py, README.md, chat/assets/openapi.json,
docs/API-TRANSPORT.md y docs/design/2026-11-20-backlog-addendum.md.
build/tests-s044-baseline.log, build/tests-s044-final.log,
build/build-s044-local.log; ../ps4-remote-update/tests-s044-baseline.log.
PKG build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg: 41156608 bytes;
SHA256 777e05261a7e5321abca15d28e892a3d8d0f4d0844a41f31260297af0c01683d.
USB D ausente, sin sync. Fixture local de clave eliminada por tests.

## G. Siguiente
Prefill solicitado completado; conservar sus categorías y límites. Reconciliar
restante P0-01 de memoria/estabilidad con fuentes SDK locales antes de elegir
otra métrica; temperaturas requieren API verificada, sin inventar datos.
No reabrir /health, conexiones ya cerradas o LoRA. Pruebas físicas sólo con
autorización posterior; el baseline hardware completo permanece pendiente.

## H. Cierre y reanudar
Siguiente s045. Estado y baseline antes de editar.
Aprendizaje en docs/API-TRANSPORT.md: definir unidad/intento y precedencia de
resultados, excluir chequeos del timer y dimensionar capacidad/nombres antes de
añadir métricas. Evidencia de exactitud y headroom en tests, límites declarados.
Tool existente ampliado con regresiones; no nueva skill necesaria. Estrategia:
verificar conservación intento/resultado y capacidad total, evitando que errores
o cancelaciones contaminen distribuciones de éxito.
