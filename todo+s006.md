# todo+s006.md — Continuidad Garlic LLM

Sesión: 2026-11-17. **Histórico; sucesor vigente: `todo+s007.md`**. Predecesor: `todo+s005.md`.
Por indicación del propietario, omitir `CONTINUA_AQUI.md`: es histórico.
Copia de trabajo: `G:\Dev\Projects\GarlicLLM\garlic-llm`.

## C. Completado

- Análisis del estado local: HEAD inicial `c07830f`, árbol limpio.
- Suite ejecutada: 5/5 PASS, 450 checks; bench e import_lora selftests PASS.
  La suite requirió salir del sandbox por AccessDenied de Zig; pasó después.
- Backlog §4 y código real revisados para PR-06.
- Diseño aprobado e implementado: `docs/design/P1-02-spec-controlador.md`.

## D. Hallazgos y decisiones propuestas

- El draft del próximo bloque se prepara en el ciclo anterior: decidir K antes
  de prepararlo y atribuir su coste al bloque que consume esas propuestas.
- Las fotos PR-05 no contienen K por ciclo ni costes causales por K; hace falta
  una observación directa del motor, conservando la telemetría existente.
- El backlog exige latencia inter-token y equivalencia distribucional; los
  tiempos por bloque de PR-05 y tests de mocks no cierran esos Gates.

## E. Estado por componente

Diseño aprobado por el propietario; implementación PR-06 integrada, con Gates
pendientes. PR-00..05 mantienen los Gates documentados en s005.

## F. Pendiente

Auditoría contractual externa, calibración y Gates de PS4 pendientes. Se conservan
sincronización canónica, Gates PR-04/05, auditoría acumulada de integración y CI.
PKG/eboot ya regenerados en esta máquina: sí existe toolchain/dotnet/dotnet.exe.
No se realizó push, despliegue ni llamada a API externa de auditoría.

## G. Checklist de reanudación

1. Leer este documento y el diseño PR-06.
2. Suite actual esperada: 6/6 PASS, 544 checks. Diseño aprobado; implementación lista.
3. Ejecutar auditoría contractual externa y confirmar cada hallazgo.
4. Calibrar y validar en PS4 según docs/PR06-validacion.md. No cerrar PR-06 ni
   continuar PR-07 hasta resolver los Gates correspondientes.

## H. Prompt

Continuar PR-06 desde s006 y docs/PR06-validacion.md. Diseño aprobado e
implementación experimental integrada, 6/6 suites verdes y PKG 9B generado.
No usar el archivo histórico CONTINUA_AQUI. Mantener modo fijo predeterminado;
adaptación opt-in con configuración estricta. Faltan auditoría contractual y
Gates PS4. No declarar mejoras de rendimiento ni equivalencia distribucional
verificadas sin evidencia real. No repetir bloques tras fallo GPU sin rollback.

## I. Implementación y validación final s006

- `chat/spec_control.h/.c`: parser estricto, ventanas acotadas, aceptación y
  coste ponderados por tokens, permanencia, prueba K+1 y reversión. La pérdida
  frente a referencia normal baja K y activa fallback al llegar a k_min.
- `engine_spec.inc`: decisión antes de producir el próximo draft; K y coste
  guardados con el productor (incluye staging/copias). Warmup normal con head,
  reset de política por generación y resync después de fallback.
- Modo fijo predeterminado; adaptativo requiere archivo completo válido. No se
  cambiaron sampler, theta ni kernels. El formato garlic_spec.txt se conserva.
- `SpecFigures` ahora es header compartido por motor y mocks; figuras K,
  decisiones y costes causales por ciclo. `api_token_gap_seconds` mide emisión
  por ID de token en servidor (incluye envío y ráfagas, no tiempo GPU puro).
- Telemetría ampliada a 40 métricas; OpenAPI actualizado. Benchmark v2 separa
  inter_event de token, guarda offsets, texto, seed=1, deltas de contadores y
  foto de stats con advertencia sobre ventana acumulada de 512 muestras.
- **Verificado: 6/6 PASS, 544 checks**: 84 controlador/parser, 89 protocolo,
  143 api_run, 21 telemetría, 71 firewall y 136 LoRA.
- bench.py e import_lora.py selftests PASS; py_compile y OpenAPI JSON válidos.
- **Build completo 9B PASS**: ELF, oelf, eboot y PKG regenerados. PKG sin modelos:
  `build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg`, 41,156,608 bytes.
- Runbook: `docs/PR06-validacion.md`, con configuración experimental no calibrada.
- Revisión suplementaria por agente distinto: 2 P2 confirmados y corregidos
  (draft obsoleto tras apagado manual; aceptación alta ocultaba pérdida frente
  a normal, con prueba de regresión). P3 de OpenAPI también corregido.
  No sustituye al auditor contractual gpt-6-luna; auditoría externa pendiente.
- Paquete preparado: `G:\Dev\Projects\GarlicLLM\auditoria_pr06\paquete_pr06.md`
  (~129 KB con líneas). No se consumieron tokens de la clave externa.
- Estado PR-06 contra backlog: **parcial**. Núcleo verificado, integración
  compilada; rendimiento, equivalencia distribucional y escenarios de consola
  siguen pendientes. La referencia normal local incluye mantenimiento del head;
  el A/B con spec apagado es la evidencia decisiva.
- Lecciones: compartir structs con mocks evita desfasarlos; tests de saturación
  deben usar la constante de capacidad. Preservar CRLF de blobs heredados y
  comprobar whitespace con cr-at-eol, sin modificar configuración Git global.

## J. Preparación de despliegue (2026-11-18)

- Implementación guardada en commit local `611e8eb`; sin push.
- Propietario autorizó instalar en PS4, IP `192.168.137.2`, FTP GoldHEN 2121.
  App ejecutada: 1.19; API 8080 no disponible en esa versión.
- Los modelos estaban dentro de `/app0/models`, sin copia en `/data`. No instalar
  encima un PKG pequeño: se preparó un PKG completo para conservarlos.
- Recuperados los cinco modelos originales a `models/`: **5,617,502,360 bytes**.
  Se conservan para el futuro por instrucción expresa del propietario.
  `models/README.md`, `models/manifest.json` y `models/SHA256SUMS` disponibles;
  todo el directorio permanece gitignored.
- Build `python build_chat.py --full` PASS, versión **1.23**, **5,662,703,616 bytes**.
- `/data/garlic_api.txt` configurado a `1` y releído por FTP: API al arrancar la
  versión nueva. No se habilitó adaptación: se medirá primero el modo fijo.
- No hay instalador remoto HTTP disponible. El menú indicado inicialmente por
  el agente no existe; se corrigió la instrucción. Se usará Package Installer
  desde USB, con intervención física del propietario.
- USB conectada a PC por el propietario: `D:\`, etiqueta `PS4-JB`, exFAT.
  Se conserva `Garlic-LLM-1.19.pkg`; el nuevo paquete usa nombre distinto.
- La instalación y el arranque en consola siguen pendientes; copiar el paquete
  a USB no significa que ya esté instalado. Evidencia local en `build/ps4-install/`.
- **USB terminada y verificada por lectura de vuelta**:
  `D:\Garlic-LLM-1.23-PR06-full.pkg`, 5,662,703,616 bytes.
  SHA-256: `e6959f4908f6e32202576261ef340d30beb68a57a730859109fba95a71ab522c`.
  También se guardaron el `.sha256` y `D:\INSTALAR-GARLIC-1.23.txt`.
  El siguiente paso es físico: conectar USB a PS4, cerrar 1.19, instalar 1.23
  sobre la app existente y abrirla. Después comprobar /health y benchmark fijo.
