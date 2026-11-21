# todo+s051.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s050. Privado.

## C. Completado
Exportador pc/package_api_audit.py deriva versión/título/titleID de la rama
predeterminada sin --4b de build_chat.py por AST, sin importarlo ni ejecutarlo.
Si cambia el patrón o deja de ser literal, rechaza exportar. Manifestformat2
incluye build.version/title/title_id/variant/source/source_sha256; README usa
misma versión y conteo real de suites. build_chat.py participa en freeze y
dirty_whitelist, pero su fuente no se incluye en el ZIP.
La whitelist y runner exportado ahora incluyen api_message_oom_test.c:
7suitesC+1Python. Carpeta default genérica build/external-audit, sin etiqueta s048.
8pruebas del exportadorPASS: selección default frente4B, no ejecución, metadatos
inválidos/dinámicos, hashesZIP/manifiesto/sidecar, originalSHA, README, verificador
con archivo alterado y cambio del build durante export; mantiene ZIP previo.
Revisión independiente sin bloqueantes; diff --checkPASS.
Baseline22/22PASS y remote-updatePASS con mocks. Corrida final21/22: bench.py
falló por deadlines health en loopback; código bench intacto. Repetición aislada
bench --selftestPASS. Conservar ambos logs, no atribuir causa no medida.
Código/docs/tests commiteados en d3c43c7 antes de exportar el snapshot final.
Paquete real extraído a directorio temporal fuera del checkout: verify_manifest
PASS,8/8suitesPASS, supervisor soak2sPASS con119peticiones/0fallos/1reinicio.
Verificador de hashes repetido tras ejecutar tests:PASS. No consultas a consola.

## D. Decisiones y límites
La versión identifica configuración fuente default1.43, no lee SFO ni afirma
medir un PKG instalado. Rama4B no es el objetivo de este paquete de auditoría.
Hash de build_chat.py permite contrastar la fuente local sin exportar herramientas
de build/despliegue. Spec histórico conserva etiquetas anteriores, explicado
por README/docs. Tests de host, inyección y loopback; sin evidenciaGPU/PS4.
No se recompiló ELF/PKG: sólo cambiaron exportador, sus tests y documentación.
No despliegue, publicación ni envío externo. USB ausente; sin sync.

## E. Artefactos y evidencia
build/audit-export-s051/package/garlic-api-audit.zip:
131671bytes, SHA2564399cb4c515c2fdec8dd59727c76aa75ca3e7537b621f4cb997dcae1b0dd207c.
41entradas ZIP:40archivos manifestados+MANIFEST.json.
MANIFEST.json externo idéntico al interno; sidecar SHA256 comprobado.
Snapshot HEADd3c43c732d0ab07e0846b843d3828be41c51ef1e,dirty_whitelist=false,
product_version=1.43.
Build sourceSHA2564f91613338bd6c04da11a8d97921b99097be3a0e829665d886784c4d08dda4c2.
Logs bajo build/audit-export-s051/: tests-baseline.log,tests-final.log,
bench-recheck.log,exporter-tests.log,package-validation.log,manifest.log,
exported-tests.log,exported-soak.log y validation-receipt.json.
validate_package.py es comprobación local auxiliar, no parte del ZIP.
Extracción temporal fuera del repo eliminada al cerrar; sin claves remanentes.
Fuentes pc/package_api_audit.py,tests/package_api_audit_test.py y docs/API-TRANSPORT.md.

## G. Siguiente
Exportador actualizado y paquete verificado; no quedan cambios pendientes de
este alcance. Si se entrega manualmente, usar ZIP y sidecar exactos de §E.
El commit posterior de continuidad no cambia las fuentes exportadas: el baseline
correcto del ZIP sigue siendo d3c43c7, no el HEAD de documentación posterior.
Elegir siguiente pendiente autorizado del backlog; Gates hardware siguen vigentes.

## H. Cierre y reanudar
Siguiente s052. Leer continuidad y estado real antes de editar.
Aprendizaje conservado en docs/API-TRANSPORT.md: leer metadatos sin ejecutar el
builder, congelar también su fuente y validar el paquete fuera del checkout.
Tool existente actualizado, no nueva skill. Próximo ajuste útil: mantener este
chequeo de ZIP/manifiesto/extracción antes de compartir cada nuevo snapshot;
no repetir suites ajenas que ya pasaron salvo cambio/fallo que lo justifique.
