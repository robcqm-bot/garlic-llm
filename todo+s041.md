# todo+s041.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s040. Privado.

## C. Completado
Siguiente P0 real: P0-02, autenticación por defecto, pendiente explícito de
s002 §G aunque PR-01 figurara cerrado. Backlog DOCX exige autenticación por
defecto; instrucción actual autoriza avanzar al siguiente P0 de aplicación.
App 1.36 exige /data/garlic_api_key.txt válido antes de crear workers/listener.
Archivo ausente/inaccesible/vacío/ilegible/inválido no activa modo abierto.
Lectura acotada 1025 bytes para detectar archivo >1024; parser portable valida
1–248 bytes ASCII visibles tras trim final CR/LF/espacios. No NUL ni espacios
internos ni controles; máximo ajustado al header completo Bearer de 255 bytes.
Clave estática inmutable tras setup; sin allocation ni truncamiento de clave.
api_auth_ok rechaza también NULL/vacío. Fallo de setup permite corregir y
reintentar. OpenAPI hereda autenticación requerida, ejemplos README/clientes
incluyen clave. Sin cambios de /health ni LoRA.
Baseline/final 18/18 suites PASS. Tests protocolo 102 checks y servidor 108:
configuración inválida sin listener/workers, recuperación, clave inmutable,
HTTP401 sin credenciales, límites y NUL. Fixture local eliminada al terminar.
Revisión independiente sin bloqueantes de código; ejemplos sin clave señalados
y corregidos. OpenAPI válido, diff --check PASS. Build 1.36 ELF/oelf/eboot/PKG PASS.
Remote-update baseline PASS con mocks; usb-kbm sin cambios.

## D. Límites y decisiones
Cambio intencional: instalaciones sin archivo de clave ya no pueden activar API.
No archivo generado ni clave instalada en consola. Claves existentes válidas
permanecen compatibles; se recomienda secreto aleatorio, sin prometer entropía
por validación de formato. Cambiar clave cargada requiere reiniciar app.
OPTIONS conserva sólo preflight sin acceso al modelo. No nuevo egress.
Pruebas host no prueban filesystem/permisos/sockets reales PS4. Sin contacto
consola, payloads, publicación o despliegue. LoRA aparcado; /health cerrado.

## E. Artefactos
chat/api.c, chat/api_proto.c/.h, tests/api_proto_test.c,
tests/api_server_test.c, build_chat.py, chat/assets/openapi.json, README.md,
pc/bench.py (sólo instrucciones/help de clave), docs/API-TRANSPORT.md,
docs/design/2026-11-20-backlog-addendum.md.
build/tests-s041-baseline.log, build/tests-s041-final.log,
build/build-s041-local.log; ../ps4-remote-update/tests-s041-baseline.log.
PKG build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg: 41156608 bytes;
SHA256 9fac4b3a4800826cfd2da092fad24450e599fe2daad8171ab9ad318e21045d78.
USB D ausente, sin sync.

## G. Siguiente
P0-02: revisar manejo de desconexión de clientes con trabajo ya admitido/encolado,
con regresión sobre api.c real en loopback; evitar inferencia abandonada y no
romper propiedad del socket ni liberar trabajo aún usado. Primero comprobar
comportamiento y definir cancelación segura, sin asumir bug no reproducido.
No ampliar /health ni retomar LoRA. Hardware permanece fuera de alcance.

## H. Cierre y reanudar
Siguiente s042. Baseline y estado antes de editar.
Aprendizaje en docs/API-TRANSPORT.md: rechazo de ausencia de credencial debe
existir en setup y decisión portable; límite de clave debe caber en header real.
Evidencia: tests de máximo válido, NUL y recuperación sin servidor abierto.
No nueva skill/tool necesaria; se reutilizan parser y fachada host existentes.
Mejora estratégica aplicada: tabla de estado P0 en addendum existente para no
confundir PR histórico cerrado con requisito pendiente y no repetir salud.
