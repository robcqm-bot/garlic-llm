# todo+s049.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s048. Privado.

## C. Completado
Integración de auditoria_api/findings.md (snapshot1ad23c0) contra HEAD1f3d851.
API-01: P01 adaptado con capacidad única API_MAX_IDS; todos los ids especiales,
fragmentos y sufijos limitados. Regresión nueva falló sin salida antes del arreglo;
tras corregir, prompts de300mensajes aceptan y330rechazan sin motor. Casos309
con texto final25/30/36/40 verifican el borde assistant/thought con qwen35=0/1.
API-03: P04+P02; contenido incompleto devuelve error y api_job responde500
out_of_memory antes del motor/SSE. Extendida la propagación al OOM del rol.
API-02 ya estaba corregida en1f3d851: no se aplicó el duplicadoP03.
API-04: nombre bench_mode_adapt_untraced (25bytes), OpenAPI y docs reconciliados;
prueba los4modos y nombre completo emitido. Cambio visible para lectores del
nombre viejo truncado bench_mode_adaptive_untrace.
API-05: esquema Bearer insensible a casoASCII, clave sigue exacta/tiempo constante.
R01 no aplicado entero: eliminaba pruebas SSE/OOM recientes aunque aplicaba sin
conflictos. Se extrajeron sus dos regresiones y se ampliaron; pruebas previas intactas.
Nueva prueba api_message_oom_test usa realloc real inyectado: rol, string, partes
y contenido parcialmente construido (19checksPASS). api_run975checksPASS;
api_proto105checksPASS. Revisión independiente sin bloqueantes al corregir una
tupla de registro errónea detectada por el revisor; runner corregido verificado.
Baseline21/21PASS y remote-updatePASS con mocks. Final22/22PASS: véase log
build/audit-integration/tests-final.log. Build local ELF/oelf/eboot/PKGPASS.

## D. Decisiones y límites
Capacidad llena se rechaza conservadoramente: tok_encode no informa truncamiento.
Host usa tokenizador mock1id/byte; no se midió tokenización real ni heap/GPU enPS4.
OOM mediante inyección, no agotamiento físico. No consola, despliegue ni publicación.
Al iniciar ya estaban modificados build_chat.py(version1.43), chat/api.c y
tests/api_server_test.c (constructoresHTTP/OOM); se conservaron y excluyeron del
commit de esta integración. El PKG1.43 contiene ese árbol combinado, no sólo HEAD.
Los logs previos build/*s049* pertenecen a ese trabajo previo; esta integración
usa build/audit-integration/. No atribuir sus cambios a los parches externos.
USB D:/GarlicLLM/garlic-llm ausente; sin sync.

## E. Artefactos
Fuentes chat/api_run.inc, api_proto.c/.h, assets/openapi.json;
tests/api_run_test.c, api_proto_test.c, api_message_oom_test.c, run.py;
docs/API-TRANSPORT.md; este documento.
Logs build/audit-integration/tests-final.log y build-local.log.
PKG build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg:41222144bytes,
SHA256aed28d5b0d4593d5f5707330f37017dfb970ce157401348a6e8cec3e6e8be738.
Informe externo y parches originales conservados en ../auditoria_api sin modificar.

## G. Siguiente
Reconciliar y cerrar los cambiosHTTP/OOM preexistentes con su sesión de origen;
no descartarlos ni incluirlos incidentalmente. Hardware sigue con sus Gates.
Para validar API en consola, usar este hash exacto y verificar400/500 antes de
prefill con modelo real; esto es pendiente, no evidencia de ejecución.

## H. Cierre y reanudar
Siguiente s050. Leer estado real y esta continuidad antes de editar.
Aprendizaje reutilizable en docs/API-TRANSPORT.md: presupuesto completo del
chat-template, OOM antes de generar, y revisión semántica de patches contra
snapshot antiguo. No nueva skill/tool: tests existentes más harness pequeño
reutilizable bastan. Próximo ajuste útil: aislar salidas de build por sesión para
reducir bloqueos de ejecutables y mezcla de evidencias entre sesiones simultáneas.
