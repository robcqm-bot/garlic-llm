# Spec de caza de bugs — Garlic LLM API

## Encargo

Actúa como auditor externo de corrección y concurrencia. Busca defectos
reproducibles en la API y su telemetría, y entrega reproducciones mínimas y
parches aislados para revisión. Prioriza pérdida de estado, uso de memoria
liberada, reutilización de descriptores, autenticación, bloqueo y falsos positivos
de las pruebas. No se pide ampliar funciones ni optimizar tokens/s.

Baseline de producto: Garlic 1.40, commit `1c7f19b`. El paquete de revisión puede
incluir cambios posteriores del harness de estabilidad. Antes de empezar registra
HEAD, diff y SHA256 de los archivos realmente recibidos. No supongas que las
líneas o resultados de otra copia describen tu snapshot.

## Restricciones obligatorias

- Sólo análisis offline y ejecución de pruebas host con sockets en loopback.
- No contactar con ninguna consola, escanear la LAN, enviar payloads, usar FTP,
  desplegar, instalar, lanzar/cerrar aplicaciones ni provocar caídas reales.
- No ejecutar comandos de despliegue aunque su nombre diga probe/status.
- `/health` está cerrado como línea de desarrollo. No cambiar su contrato,
  cliente, timeout ni infraestructura. Puede conservarse su regresión existente.
- LoRA y selección/entrenamiento de modelos están aparcados. No cargar pesos,
  evaluar adaptadores o ampliar esa capacidad. Sí comprobar que la limpieza de
  referencias existente no se rompe al terminar una generación.
- No modificar SDK, permisos, configuración global ni dependencias.
- No publicar, hacer push ni enviar archivos a terceros. El propietario decide
  qué comparte. No incluir modelos, claves, logs originales, historial Git,
  continuidad privada o información de la máquina del propietario.
- Trabajar en copia aislada. El informe y los parches se revisan antes de integrar.

## Fuentes a recibir

Usar una exportación seleccionada de estos archivos, sin directorios privados:

- `chat/api.c`, `api.h`, `api_proto.c/.h`, `api_transport.c/.h`.
- `chat/api_run.inc`, `api_memory.c/.h`, `telemetry.c/.h`.
- Fragmentos relevantes de `chat/main.c`: inicialización/locks de telemetría,
  adaptadores SDK, bucle `api_take → api_job → api_done` y limpieza de generación.
- `tests/api_server_test.c`, `api_test_orbis.h`, `api_run_test.c`,
  `api_memory_test.c`, `api_transport_test.c`, `telemetry_test.c`, `tests/run.py`.
- Si se incluyen: `tests/api_soak.inc` y `tests/api_soak.py`.
- `chat/assets/openapi.json`, `docs/API-TRANSPORT.md` y este spec.
- Para compilar, proporcionar los headers/stubs y fuentes auxiliares necesarios
  que ya usa el runner. Solicitar faltantes; no sustituir silenciosamente el
  código auditado por una reimplementación que siempre pase.

No se necesita ningún modelo, binario de consola, dump o credencial real.
Las claves de fixtures son datos ficticios locales, nunca claves del propietario.

Actualización de producto 1.41: se reprodujo y corrigió el envío de JSON parcial
cuando fallan los constructores de completion no streaming y de `api_error`.
Ahora comprueban `Sb.oom` y usan un error HTTP500 estático sin nuevas asignaciones.
Si se audita el snapshot1.40 original, ese hallazgo sigue siendo válido para esa
versión; contrastarlo con la regresión actual antes de integrarlo otra vez.
Actualización1.42: también se reprodujeron y corrigieron OOM de acumulación
text/pend y constructores SSE de role/text/finish/error. El framing no usa un
segundo buffer; distingue fallo local de transporte y emite error SSE estático
sin DONE cuando ya salieron las cabeceras. Verificar regresiones del snapshot
antes de duplicar el hallazgo. No significa que toda ruta HTTP o todo fallo de
asignación de la aplicación esté auditado: conservar el resto de hipótesis.

## Arquitectura e invariantes

1. Hay un pool acotado de workers HTTP y una única plaza de trabajo de modelo.
   `api_mu` serializa publicación, toma y cancelación de la cola.
2. El worker es dueño de la asignación de `ApiJob`, su cuerpo y el cierre del
   socket. El hilo principal escribe la respuesta de un trabajo tomado y llama
   a `api_done` sólo al terminar de usarlo. No liberar antes para cancelar.
3. Un reset/error fatal puede cancelar un chat aún en cola. Tras tomarlo, el
   worker no debe volver a sondearlo ni cerrar su descriptor prematuramente.
4. El motor observa desconexiones al entrar, antes/después de prefill y entre
   pasos de decode, incluso sin streaming. El error positivo se conserva:
   leer un error de socket puede consumirlo.
5. La API no abre listener sin archivo de clave válido. Clave cargada inmutable
   durante el proceso; NULL/vacío no autoriza. La clave máxima cabe en el header
   completo, sin truncamiento. `OPTIONS` sólo hace preflight.
6. `api_prefill_attempts` cuenta llamadas reales al motor. Al retornar, cada
   intento tiene una muestra de éxito, fallo o cancelación. Fallo del motor
   prevalece si coincide con reset. Un fallo posterior de decode no reclasifica
   prefill. Durante una llamada puede existir un intento aún sin muestra.
7. Memoria SDK se publica como snapshot separado de las distribuciones. Error
   produce `bytes: null`, no cero inventado. Cero flexible puede ser válido.
   Consultas fuera del mutex de métricas, sin leer arenas mutables del motor.

## Límites conocidos que no deben reportarse como bugs nuevos

Regresiones ya corregidas en el harness incluido: aislamiento de claves y
ejecutables por PID, mutex para percentiles y validación estricta de flags,
duraciones finitas y contadores del recibo. Las cadenas `"false"` no son flags
válidos. Verificar el snapshot y sus regresiones antes de duplicar esos hallazgos.

- TCP EOF no distingue cierre completo grácil de `shutdown(SHUT_WR)` cuando el
  cliente aún espera leer. Se conserva el half-close. No cancelarlo por defecto.
- Datos entrantes pendientes pueden retrasar la detección de un reset con peek.
  Investigar su impacto si hay una reproducción de bloqueo o recurso retenido;
  no afirmar detección instantánea que TCP no proporciona.
- Prefill y pasos GPU son síncronos. La desconexión se observa al retornar;
  no existe interrupción de un kernel GPU ya enviado. No añadirla a esta auditoría.
- Tokens producidos no equivalen a bytes/tokens cuya recepción confirme TCP.
- Memoria directa total es capacidad de un pool, no memoria libre GPU. Memoria
  flexible disponible no es RAM global del sistema. Las dos consultas y `ts`
  no forman una fotografía atómica ni un histórico de picos.
- El SDK local declara incorrectamente el parámetro de memoria flexible como
  entero; el adaptador sigue un cast ya usado por la app. La ABI física queda
  sin verificar en host. Documentar evidencia, sin validar una ABI sólo porque
  un mock repita el mismo prototipo. No usar otra API de firma incierta para
  fabricar una lectura de memoria directa libre.
- Las pruebas host y el soak no demuestran estabilidad GPU/PS4, ausencia de
  fugas de heap/RSS, ni rendimiento real. El recuento de descriptores no mide heap.

## Hipótesis prioritarias — no son hallazgos confirmados

### A. Propiedad, carreras y cierre de conexiones

Buscar intercalados entre `api_take`, cancelación en cola, `api_done`, off/on,
recuperación del listener y reutilización de slots/FDs. Intentar demostrar:

- trabajo cancelado que llega al motor; doble finalización/liberación/cierre;
- cierre de un descriptor que ya pertenece a otra conexión;
- worker que sondea un socket tomado o libera memoria aún usada;
- `busy` que queda pegado o se libera mientras otro trabajo sigue activo;
- reset observado una vez que luego se pierde por otro sondeo;
- peticiones lentas/desconectadas que retienen indefinidamente una plaza.

Preferir barreras, reloj virtual e inyección por hilo para el intercalado crítico.
Complementar con TCP real: RST con linger, half-close y reconexión. No depender
de un sleep afortunado para declarar reproducida una carrera.

### B. Ejecución y terminación de respuestas

Probar streaming/no streaming y decode normal/especulativo con motor simulado:
reset antes de entrada, durante retorno de prefill, entre pasos, con tokens
especulativos pendientes y durante envío final. Combinar fallo motor + reset.
Verificar ausencia de trabajo adicional tras detectar cancelación, liberación
normal de referencias, restitución de UI/posición y propiedad hasta `api_done`.

Buscar error HTTP/JSON/SSE omitido o mal clasificado: respuesta completa después
de cancelación, `[DONE]` tras fallo del evento final, contadores de stop/length
para desconexión y confusión entre fallo de asignación y fallo de red.

### C. Autenticación, framing y límites

Verificar archivo de clave ausente, inaccesible, vacío, con NUL/controles,
longitudes exactas y sobredimensionadas; corregir archivo y reintentar enable.
Auditar cabeceras repetidas/truncadas, límites exactos de buffers, conflictos de
Content-Length, Transfer-Encoding, bytes extra y recepción parcial. No aceptar
prefijos de una credencial ni abrir modo sin autenticación por error de lectura.
No ampliar aquí un motor de herramientas/SSRF que todavía no tiene consumidor.

### D. Telemetría, memoria y concurrencia

Buscar carrera en scratch de percentiles o mezcla entre snapshots de distintas
instancias. Validar unidades, tamaño/nombres del registro, pérdida silenciosa de
métricas y conservación de intento/resultado de prefill al finalizar llamadas.
Separar latencia de motor de sondeos, logging y decode mediante reloj simulado.

En memoria: un pool falla y el otro responde; ambos fallan; salida inválida tras
SDK rc=0; cero válido; valores extremos y callbacks ausentes. Exigir JSON válido,
`null`/status/código correctos y conservación de las métricas anteriores. Ninguna
lectura debe convertir un error en disponibilidad cero o estimación inventada.

### E. Veracidad del harness prolongado

No dar por correcta una prueba porque dice PASS. Intentar hacer que falle por:
framing truncado, métrica o byte count corrupto, SDK que deja de recuperar,
descriptores no cerrados y workers/clientes retenidos. Comprobar que el oráculo
detecta esos mutantes y que el reporte nunca conserva un PASS anterior.

Auditar aislamiento de ejecutables/fixtures por proceso, escritura concurrente
del mismo informe, proceso hijo colgado, timeout, fallo de compilación, informe
incompleto y fallo al terminar. El supervisor debe terminar/recolectar su hijo
local y marcar la evidencia como incompleta/fallida. No tolerar excepciones que
oculten un fallo desconocido como si fuese uno de los fallos SDK inyectados.

## Ejecución y evidencia mínima

Desde la raíz de la copia aislada:

```text
python tests/run.py
python tests/api_soak.py --seconds 300 --report build/external-audit/soak.json
```

El segundo comando sólo aplica si se recibió el harness. No ejecutar el cliente
de benchmark contra una dirección real ni los helpers de despliegue. No se
requiere compilar PKG para demostrar un bug host. Una corrección de consola
queda implementada-sin-compilar si no se dispone del SDK/toolchain exacto.
Usar sanitizers si el compilador los soporta; no decir que se usaron en Windows
con Zig si no es cierto. No descargar dependencias para saltarse este límite.

Para cada defecto: prueba que falla en el snapshot recibido y pasa con el parche,
comandos exactos, exit codes, frecuencia y condición de parada. Para carreras,
mostrar el intercalado y quién posee cada FD/job en cada paso. Conservar logs
sanitizados de la reproducción, no logs del propietario.

## Entregables y formato de hallazgo

1. `findings.md`: resumen ordenado por gravedad, alcance realmente revisado y
   limitaciones. Separar confirmados, no confirmados, duplicados y límites conocidos.
2. Reproductor/regresión mínima por bug confirmado y, si procede, control negativo.
3. Un parche por causa raíz, sin refactors ajenos, nuevas dependencias o archivos
   privados. No integrar automáticamente ni alterar el historial compartido.
4. Resultado de pruebas y soak, con duración/carga/fallos esperados e inesperados,
   descriptores finales y evidencia de recuperación. No convertir muestras de
   high-water en una garantía de ausencia de fugas.

Cada hallazgo debe contener:

```text
ID / prioridad (P0 crítico, P1 alto, P2 medio, P3 bajo)
Estado: confirmed | unconfirmed | duplicate | known-limit
Snapshot y archivo:línea / función
Precondiciones y trigger exacto
Esperado / observado / impacto concreto
Reproducción mínima y frecuencia
Intercalado/propiedad, si aplica
Causa raíz y parche mínimo
Regresión que falla antes y pasa después
Validación ejecutada y límites
```

No presentar posibilidades como defectos confirmados. Si no hay hallazgos,
entregar cobertura y controles negativos: no inventar bugs para llenar el informe.
No marcar completada la auditoría con placeholders, pruebas no ejecutadas o
resultado real de consola inferido a partir del mock.
