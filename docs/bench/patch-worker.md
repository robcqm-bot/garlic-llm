# Worker de parches: fase simulada

`pc/patch_worker.py` separa propuesta, revisión y aplicación. Solo acepta una API
HTTP en la dirección literal 127.0.0.1; esta versión no puede conectar con PS4.
No usa proxies del entorno ni sigue redirecciones. No descarga archivos, ejecuta
comandos del modelo, lanza pruebas ni hace commits automáticamente.

## Tarea y propuesta

El orquestador escribe un JSON como este, con rutas relativas explícitas:

```json
{
  "task": "Implementa la función y sus pruebas según los criterios adjuntos.",
  "allowed_paths": ["pc/example.py", "tests/example_test.py"],
  "context_paths": ["pc/existing.py"]
}
```

Solo context_paths se envía como contenido. Para editar un archivo existente,
incluirlo también en context_paths. No se recorre el repositorio para enviar
contexto implícito. Máximo 16 entradas entre las dos listas, 12.000 bytes de prompt
de tarea y archivos y 64 KiB por archivo/patch/respuesta. El contrato admite solo
adiciones y ediciones de texto, sin borrados, cambios de modo ni renombres.

```text
python pc/patch_worker.py propose --repo RUTA_REPO --task task.json --endpoint http://127.0.0.1:PUERTO --bundle build/worker/proposal-001
python pc/patch_worker.py check --bundle build/worker/proposal-001
```

El directorio debe ser nuevo. Contiene request.json, response.json,
proposal.patch y manifest.json. El manifiesto fija HEAD, hashes de archivos de
entrada y destinos (incluidos los ausentes), hash del patch, hash de la respuesta,
modelo reportado y usage si los devuelve la API. Los metadatos del modelo son
declaraciones del servidor, no prueba criptográfica de sus pesos.

Una respuesta truncada, inválida o un patch que no pasa git apply --check no
produce un manifiesto aceptado. Request/response pueden quedar para diagnóstico.
No reintentar automáticamente: conservar cada intento en su propio directorio.

## Revisión e integración

El orquestador revisa el patch completo, su alcance, la implementación y sus tests.
Después puede proporcionar el SHA256 exacto revisado:

```text
python pc/patch_worker.py apply --bundle build/worker/proposal-001 --approved-sha256 HASH_REVISADO
```

El helper vuelve a verificar hashes, HEAD, destinos y sintaxis, y aplica únicamente
ese patch. No modifica el índice ni crea commit. Escribe integration.json con
hashes del postestado. No marca pruebas como ejecutadas. El límite de contexto
no se aplica a esos hashes de salida, pues CRLF o las adiciones pueden aumentar
el tamaño del archivo.

El hash vincula una aprobación a bytes concretos; no demuestra por sí solo que
alguien revisó el código. No usar apply como sustituto de esa revisión. No es un
sandbox para código generado: ejecutar sus pruebas puede tener efectos arbitrarios.
Revisarlas primero y correrlas en una copia temporal aislada según la tarea.
Mantener un solo escritor sobre los archivos afectados durante check/apply.
Ante un fallo de disco o del recibo posterior a apply, inspeccionar el diff y el
estado real antes de repetir: el código puede haberse aplicado.

Finalmente, el orquestador añade controles independientes, ejecuta las suites
pertinentes, integra solo lo aprobado y registra commit/evidencia. Una propuesta
no queda aprobada porque sus propias pruebas pasen.

## Validación de esta fase

`python tests/patch_worker_test.py` usa ThreadingHTTPServer exclusivamente en
loopback y repositorios Git temporales. La respuesta es una fixture programada,
no generación por un modelo real. Se verifica propuesta sin mutación, check,
aprobación por hash, aplicación de código+tests y ejecución de esos tests revisados.
Incluye CLI, rechazo remoto/redirección, cambios concurrentes, alteración de patch
y respuesta, rutas inválidas, modos/borrados, contenido de hunk que parece cabecera
y recibo cuando el resultado supera el límite del contexto. Está integrado en
`python tests/run.py`. No se midió calidad de un modelo en PS4.

## Aprendizaje reutilizable

El parsing manual de cabeceras debe distinguirlas del contenido de hunks y
contrastarse con el parser real de Git. Separar límites de lectura del contexto
de la verificación de los resultados: una aplicación puede terminar correctamente
y fallar después al registrar evidencia. Los hashes no sustituyen la auditoría
semántica ni un entorno de ejecución aislado.
