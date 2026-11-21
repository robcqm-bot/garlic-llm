# todo+s047.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s046. Privado.

## C. Completado
Desarrollo retomado sin esperar auditoría externa: caso concreto de P0-02 del
spec, respuestas no streaming ante OOM de construcción. Confirmado por fallo
inyectado: api_run.inc comprobaba p!=NULL pero ignoraba Sb.oom y podía enviar
JSON parcial/HTTP200 o cabecera incompleta; métricas lo clasificaban como normal.
Reproducción previa:28fallos en411checks (normal y especulativo), guardada.
Corregido: validar cuerpo y cabecera completos antes del primer envío tanto en
completion sin streaming como api_error. FallbackHTTP500 con code out_of_memory,
JSON estático/cabecera stack, sin otra asignación Sb ni logging síncrono.
OOM completion cuenta api_finish_error; sólo fallo de transporte del fallback
se clasifica como desconexión. Limpieza normal y siguiente petición preservadas.
Pruebas ampliadas465checksPASS: buffers parciales no nulos y buffers nulos,
JSON/cabeceras de error, HTTP500 inicial, Content-Length exacto, JSON parseable,
injection efectivamente activada, métricas/limpieza, fallo de envío y recuperación.
Baseline/final20/20suitesPASS, remote-update baselinePASS con mocks. Revisión
independiente sin bloqueantes. Tras quitar logging del fallback, regresión465
repetidaPASS y build completo regenerado. diff --checkPASS.
Garlic1.41ELF/oelf/eboot/PKG compilado localmente. Spec externo actualizado con
versión afectada/corregida para no confundir hallazgos de1.40 con snapshot nuevo.

## D. Alcance y límites
Se corrigen constructores de completion sin streaming y api_error del motor API.
No se declara resuelta toda la familiaOOM: acumulación de texto y eventos SSE
requieren sus propias reproducciones. Ni rutas HTTP de api.c ni controljobs
se han ampliado en este sprint. No cambios de sampling o kernels.
Inyección host en frontera del constructor reproduce contrato de Sb parcial/oom;
no se ha agotado memoria real ni probado fallo físico GPU.
Sin consola, payloads, publicación o despliegue. Sólo pruebas locales/mocks.
/health cerrado, LoRA aparcado, gates hardware/cuarentena remota vigentes.

## E. Artefactos
chat/api_run.inc, tests/api_run_test.c, build_chat.py,
docs/API-TRANSPORT.md, docs/design/api-bug-hunt-spec.md.
build/response-oom-s047-repro.log, build/tests-s047-baseline.log,
build/tests-s047-final.log, build/build-s047-local.log;
../ps4-remote-update/tests-s047-baseline.log.
PKG build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg:41222144bytes;
SHA256 c99f8ac3664963665a9f81debdda8bfc89178dafac79babbb6ba0b11746f85ca.
USB D ausente; sin sync. Fixture local de clave eliminada por pruebas.

## G. Siguiente
Continuar P0-02 con OOM en acumulación text/pend y serialización/framing SSE:
reproducir primero, impedir truncamientos exitosos y distinguir error local de
desconexión. En SSE ya iniciado no enviar otro HTTP500 ni DONE tras error.
Mantener limpieza/propiedad hasta api_done, sin cambios de kernels/LoRA/salud.
Si llega auditoría externa, contrastar snapshot antes de duplicar esta corrección.

## H. Cierre y reanudar
Siguiente s048. Estado y baseline antes de editar.
Aprendizaje en docs/API-TRANSPORT.md: buffer asignado no implica mensaje completo;
comprobar flag stickyOOM y prever fallback que no dependa del heap que falló.
Probar buffer parcial además de NULL. Evidencia y límites documentados.
Fachada de pruebas existente ampliada; no nueva skill necesaria. Estrategia:
cerrar una causa raíz reproducida por sprint y trasladar hipótesis restantes
al siguiente caso, sin ampliar indefinidamente infraestructura o hardware.

