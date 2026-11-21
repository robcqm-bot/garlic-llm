# todo+s048.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s047. Privado.

## C. Completado
P0-02 OOM en acumulación text/pend y eventos SSE: reproducción previa160fallos
en943checks. Se ignoraban flagsOOM, podían perderse bytes/emitirse JSON parcial
y terminar conDONE, o confundirse error local con desconexión.
Corregido en1.42: parar decode tras fallo de buffer, validar todo Sb antes del
primer byte de evento y separar resultado localOOM(-2) de transporte(-1).
Framing SSE sin buffer adicional: prefijo/JSON/delimitador comparten un único
deadline absoluto via api_send_sse/api_transport_sse. No ampliar20s a60s.
Con cabeceras SSE emitidas, OOM termina con un error estático out_of_memory,
sin otro HTTP500 niDONE. Sin streaming usa fallbackHTTP500 existente. Sólo un
fallo real de transporte de ese error cuenta desconexión; OOM local cuenta error.
Limpieza y propiedad hasta api_done intactas. No cambios de kernels/sampling.
Tests875checksPASS: parciales/nulos, role/text/finish/error, buffers text/pend,
UTF8 en dos tokens, freno de nuevos pasos, error de envío y recuperaciónUnicode.
Transporte51checksPASS: deadline compartido, expiración entre fragmentos yEAGAIN.
Revisión independiente sin bloqueantes; nota sobre presupuesto de evento aplicada
y revisada otra vez. Baseline20/20PASS, final ampliada21/21PASS. Remote-update
baselinePASS con mocks. diff --checkPASS. Build1.42ELF/oelf/eboot/PKGPASS.

Petición paralela del propietario: paquete para auditor externo preparado por
otro agente, revisado localmente y validado descomprimido fuera del checkout.
Whitelist de fuentes/tests, specs, LICENSE, README_AUDITOR, extractos main y
MANIFEST con hashesoriginal/exportado, transformaciones yHEADbase/dirty.
Sin modelos, claves reales, logs originales, historial, SDK ni binarios privados.
Helper pc/package_api_audit.py y5grupos de regresión integrados en runner.
ZIP40entradas,7/7suites exportadasPASS; soak exportado2s122peticiones0fallos y
recuperación correcta. Privacidad y manifiesto verificados. Nada enviado/subido.

## D. Límites
Pruebas por inyección en contrato de buffers, no agotamiento físico de heap/GPU.
No se declara toda la app auditada anteOOM. Rutas HTTP de api.c y otros builders
requieren casos propios; no extender el resultado a controljobs/LoRA.
SSE parcialmente transmitido por fallo de red no puede reconstruirse; se cierra
por la ruta normal sin intentar otro evento/DONE. Errores locales previos al
envío no transmiten fragmentos JSON. Tokens siguen siendo producción, no ACK.
Sin consola, payloads, publicación ni despliegue. /health cerrado yLoRAaparcado.
ZIP es snapshot de trabajo1.42 sobreHEADbase1ad23c0+dirty_whitelist=true:
hashes exactos identifican contenido, no fingir export desdecommit limpio.
El README generado del helper menciona1.42; revisar etiqueta al exportar una
versión futura (o derivarla automáticamente) para no introducir metadatos viejos.

## E. Artefactos
chat/api_run.inc, api.c/.h, api_transport.c/.h, build_chat.py,
tests/api_run_test.c, api_transport_test.c, run.py,
pc/package_api_audit.py, tests/package_api_audit_test.py,
docs/API-TRANSPORT.md, docs/design/api-bug-hunt-spec.md.
build/buffer-sse-oom-s048-repro.log, tests-s048-baseline.log,
tests-s048-reviewed-final.log, build-s048-local.log (todos bajo build/).
build/external-audit-s048/garlic-api-audit.zip:126414bytes;
SHA256f623b218347fdc9bec25dad884ba204955b3a90ec4c045c4f0b862f592a27a36.
Sidecars MANIFEST.json ygarlic-api-audit.zip.sha256. Validación extraída en
build/external-audit-s048/validation; logs audit-package-s048-validation.log
y audit-package-s048-soak.log fuera delZIP. No enviar logs privados con paquete.
PKG build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg:41222144bytes;
SHA256a64d2b3ec8eb7a6e9aa5c249b46ea25e7b7c8579e996859256d185bbd1a25999.
USB D ausente; sin sync. Fixtures locales de clave eliminadas al terminar.

## G. Siguiente
Al recibir auditoría externa, contrastar snapshot y reproducción antes de aplicar
parches. P0-02 siguiente candidato: OOM en constructores HTTP de api.c (errores y
lista de modelos), sin ampliar /health ni LoRA. Reproducir primero; conservar
autenticación, status y framing ante fallo. Hardware sigue fuera de alcance.

## H. Cierre y reanudar
Siguiente s049. Estado/baseline antes de editar.
Aprendizaje en docs/API-TRANSPORT.md: distinguir fallo local/transporte y conservar
deadline de operación al fraccionar envíos; fallback SSE no puede ser HTTP500.
Tool de exportación añadido con whitelist/hash/validación y tests existentes
ampliados; no nueva skill. Estrategia: reproducir una familia acotada y entregar
al auditor snapshot mínimo verificable, sin exponer checkout privado completo.
