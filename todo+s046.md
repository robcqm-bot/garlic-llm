# todo+s046.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s045. Privado.

## C. Completado
P0-01, estabilidad API host: tests/api_soak.inc reutiliza api.c real mediante
fachada SDK/sockets. Tres clientes loopback, siete modos SDK deterministas,
errores/ceros/rangos inválidos, rechazos HTTP401/400, framing/JSON y métricas
fijas con mutex (contador7, distribución2/4 y percentiles). Epochs de10s drenan
clientes y comprueban half-close con respuesta simulada, reset en cola, off/on
y stats recuperado. No motor real. La suite incluye smoke de2s.
tests/api_soak.py compila ejecutable separado, claves/ejecutable por PID,
informe exclusivamente en build, lock de recibo e invalidación previa. Deadline
del proceso hijo seconds+45 tras compilar. Fallos no conservan un PASS anterior.
Revisor detectó P2: cadenas truthy en flags y TypeError por duración null.
Corregido con flags is True, tipos numéricos finitos/acotados y contadores
estrictos/invariantes. Regresiones negativas de esos casos y NaN/Inf/entero enorme.
Controles negativos C corrompen métrica/bytes/framing y deben ser rechazados.
Se corrigió fixture Content-Length fijo por longitud calculada, sin cambio app.

Corrida final: 300.265s, 18477 peticiones, 0 fallos inesperados, 30 reinicios,
30 recuperaciones, 30 chats simulados y30 resets en cola. 9144 lecturas SDK
con error esperado, 4572 inválidas, 2286 ceros válidos. Peak muestreado4FD,
final0FD servidor/clientes0, workers3, respuesta máxima0.297s. 392 checks PASS.
Recibo final revalidado con el supervisor estricto tras corregir P2.
Corrida preliminar sin métricas pobladas interrumpida intencionalmente a194s;
recibo invalidado y nunca usado comoPASS. Corrida final sí cubre mutex/percentiles.
Baseline19/19PASS; suite ampliada20/20PASS; tras fix final supervisor5grupos
unittestPASS y ensayo real corto con supervisor nuevoPASS. Revisión final confirmó
P2 corregido sin nuevos bloqueantes. Remote-update baselinePASS con mocks.
Compilación local1.40ELF/oelf/eboot/PKGPASS; no cambio de código de aplicación.

Petición adicional atendida: docs/design/api-bug-hunt-spec.md para agente externo.
Incluye invariantes, hipótesis priorizadas (no bugs inventados), reproducción,
control negativo, límites conocidos, whitelist de fuentes y formato de reporte.
Nada enviado a agente/servicio externo. Spec listo para compartir manualmente.

## D. Límites
Sólo servidor/proveedor/motor simulados y loopback obligatorio en fachada bind.
No consola, payloads, instalación, publicación o red externa. /health cerrado;
LoRA aparcado. Sin nuevas dependencias, permisos o cambios de SDK.
Descriptor peak es muestreado, no high-water del kernel. No se mide fuga de
heap/RSS ni se demuestra estabilidad GPU/PS4. Código de app sigue1.40.
Un lock tras muerte externa se revisa antes de quitarlo; no takeover automático.
La suite20/20 precede al último refuerzo de tipos del supervisor; ese refuerzo
tiene5grupos negativos actuales y un nuevo smoke real, no se atribuye a la suite
anterior. El binario C del ensayo300s no cambió por ese refuerzo Python.

## E. Artefactos
tests/api_soak.inc, tests/api_soak.py, tests/api_soak_test.py,
tests/api_server_test.c, tests/run.py, docs/API-TRANSPORT.md, spec externo.
build/api-soak-s046/final.json y validation.json (hash binario/validador).
build/soak-s046-final-long.log, build/soak-s046-reviewed-smoke.log,
build/soak-s046-supervisor-final.json/.log,
build/tests-s046-baseline.log, build/tests-s046-reviewed-final.log,
build/build-s046-local.log; ../ps4-remote-update/tests-s046-baseline.log.
Logs preliminares/debug conservan pruebas fallidas/interrumpidas, no evidenciaPASS.
PKG build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg:41222144bytes;
SHA2568878c8550a82e72a1787caf47963403b22bfa4351cd6c3b1b3aede986b14bd9f.
USB D ausente; sin sync. Fixtures de clave eliminadas al terminar.

## G. Siguiente
Al recibir auditoría externa, contrastar cada hallazgo con snapshot/reproductor
y límites conocidos, aplicar sólo correcciones confirmadas y revalidar controles.
No ampliar salud/LoRA ni convertir ensayo host en baseline físico. Gates hardware
de memoria, temperatura y estabilidad siguen pendientes de autorización futura.

## H. Cierre y reanudar
Siguiente s047. Estado/baseline antes de editar.
Aprendizaje en docs/API-TRANSPORT.md: oráculo negativo, recibos tipados e
invalidados ante fallo y fixtures aisladas por proceso. Diferenciar recursos
observados de memoria no medida. Tool reutilizable de soak añadido a pruebas;
no nueva skill. Estrategia: usar spec y reproducciones para priorizar bugs reales
en lugar de abrir nuevas funciones sin evidencia.
