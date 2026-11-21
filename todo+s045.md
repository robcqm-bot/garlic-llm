# todo+s045.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s044. Privado.

## C. Completado
P0-01 memoria API en app 1.40. /v1/stats añade memory.direct_pool_total
(sceKernelGetDirectMemorySize) y memory.flexible_pool_available
(sceKernelAvailableFlexibleMemorySize), cada uno con source/status/bytes/error_code.
Módulo portable api_memory.c/.h con callbacks inyectables; adaptación SDK en
main.c. Consultas por petición, locales y fuera de tel_mu; métricas anteriores
preservadas, sin leer campos mutables del motor ni consumir espacios del registro.
Errores SDK conservan código firmado y bytes=null; unavailable sin callback;
invalid_value para >INT64_MAX o capacidad directa cero. Flexible cero es válido.
Consulta fallida no invalida la otra ni provoca falso cero o HTTP500.
Pruebas memoria: 120 checks PASS (éxito, ambos errores, fallo independiente,
ceros/rangos inválidos, callbacks ausentes, JSON/ts/metrics y mutex).
Servidor real en loopback con proveedor simulado: 204 checks PASS, incluyendo
respuesta autenticada /v1/stats con los nuevos campos.
Baseline Garlic 18/18 PASS; final 19/19 PASS; remote-update baseline PASS con
mocks. Revisión independiente sin bloqueantes; comentario sobre alcance del
mutex corregido. OpenAPI válido, diff --check PASS.
Build local 1.40 ELF/oelf/eboot/PKG PASS.

## D. Evidencia SDK y límites
SDK local: toolchain/OpenOrbis/PS4Toolchain/include/orbis/libkernel.h,
SHA256 3c9de7af9d0ec7227540fc2defbc5c08e3bcd7693caa6ff8088a125f7b35a4cf.
Declara sceKernelGetDirectMemorySize() -> size_t. Flexible available declara
size_t donde el patrón existente main.c/engine.c pasa size_t* mediante cast;
se reutiliza ese adaptador, con comprobación del resultado. SDK no modificado.
No se usa AvailableDirectMemorySize: prototipo local ambiguo, sin otra fuente
local confirmatoria. No inventar memoria directa libre a partir del total.
Lecturas son pools del SDK, no RAM total/libre del sistema ni GPU libre. Total
directo es capacidad; flexible available es disponibilidad reportada de ese pool.
Consultas secuenciales no atómicas entre sí ni con ts de métricas. Sin histórico,
picos, reserva, allocation probe ni lectura de arenas del motor desde workers.
Los snapshots stats_after del benchmark conservan memory automáticamente.
Pruebas host/compilación no verifican ABI/semántica o valores nuevos en consola.
Sin consola, payloads, publicación ni despliegue. Sólo mocks/loopback.
/health cerrado y LoRA aparcado; gates hardware/cuarentena remota vigentes.

## E. Artefactos
chat/api_memory.c/.h, chat/main.c, chat/api.h, tests/api_memory_test.c,
tests/api_server_test.c, tests/run.py, build_chat.py, README.md,
chat/assets/openapi.json, docs/API-TRANSPORT.md y addendum del backlog.
build/tests-s045-baseline.log, build/tests-s045-final.log,
build/build-s045-local.log; ../ps4-remote-update/tests-s045-baseline.log.
PKG build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg: 41222144 bytes;
SHA256 abde4e0e6f6b48795c60d1a92a9a78a06c8062efbd52dce3c7098c8b1b140837.
Fixture local de clave eliminada. USB D ausente; sin sync.

## G. Siguiente
Telemetría de pools solicitada completada con límites anteriores. Resta P0-01
de estabilidad prolongada: definir ensayo acotado con servidor/proveedor SDK
simulados y evidencia de errores/recuperación, antes de cualquier baseline real.
Hardware de memoria/temperatura/estabilidad permanece sin validar. No inferir
temperaturas de nombres o APIs inciertas. No reabrir /health, LoRA ni conexiones.

## H. Cierre y reanudar
Siguiente s046. Leer continuidad, estado y baseline antes de tocar código.
Aprendizaje reconciliado en docs/API-TRANSPORT.md: capacidad no es disponible;
error no es cero; separar snapshots de distribuciones y no sondear asignando.
Evidencia SDK local, hash y límites de ABI preservados; fachada y regresiones
reutilizables. No nueva skill necesaria. Estrategia: mantener datos identificados
por fuente/unidad/estado y consultar fuera de locks de métricas.

