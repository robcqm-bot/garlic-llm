# Biblioteca local para el 9B de PS4

El cliente `pc/rag_assistant.py` combina SQLite FTS5 y Wikipedia offline mediante
Kiwix. La expansión bilingüe de consultas y la respuesta se ejecutan en
Qwen3.5-9B de la PS4, sin modelos alojados ni LoRAs. El PC lee archivos, busca
en índices y transmite fragmentos originales; no genera embeddings ni afirma
que esas operaciones de disco estén aceleradas por la GPU.

Esta integración pertenece al cliente de PC. No añade todavía una pantalla ni
una ruta RAG a la aplicación nativa de PS4.

## Fragmentos y revisión numérica de s083

El índice nuevo `library-v3-final.sqlite` conserva secciones y separa tablas o
figuras numéricas de la prosa. Los encabezados se guardan como metadatos y se
incluyen en la búsqueda y en el contexto; las tablas conservan su rótulo, sin
dar por verificada la interpretación de sus columnas. Se empaquetan párrafos
completos y se evita el solapamiento que empezaba a mitad de una palabra.
Wikipedia offline conserva también sus encabezados HTML y límites de tablas.
Los índices v1/v2 y las primeras respuestas permanecen intactos.

La detección de estructura PDF es heurística por geometría, tamaño de fuente y
densidad numérica. No equivale a OCR ni demuestra lectura perfecta de fórmulas,
gráficas, tablas o columnas. La documentación ZIP conserva su indentación.

```powershell
python pc/rag_assistant.py --index E:/GarlicKnowledge/index/library-v3-final.sqlite --kiwix-config docs/knowledge/kiwix-wikipedia-es-v1.json --domain carpentry --question "¿Cómo afecta la humedad a las dimensiones de la madera?" --rerank --verify-numbers --key-file build/hardware-s057/api-key.txt --out build/mi-consulta-v3-nueva.json
```

`--verify-numbers` solicita al 9B de PS4 una propuesta de respaldo para cada
afirmación que contiene cifras. Después se comprueban las citas literales
(o con diferencias solo de espacios), la presencia de las cifras en el pasaje
y las operaciones aritméticas mediante `Decimal`. La calculadora admite solo
operaciones acotadas sobre números: no ejecuta código generado, funciones,
atributos ni nombres. Un resultado truncado, incompleto o sin respaldo queda
marcado, nunca aprobado por omisión.

El resultado está en `numeric_audit`, separado de la respuesta original. No se
reescribe ni oculta una respuesta incorrecta. `mechanically_checked` significa
que pasaron esas comprobaciones mecánicas; no prueba que la fórmula, las
unidades o la interpretación semántica sean correctas. Los números escritos
con palabras, las notas musicales y las afirmaciones no numéricas necesitan
otra revisión. El límite actual es de ocho fragmentos de afirmación; superar
el presupuesto deja un estado explícito de revisión pendiente.

El selector GPU puede devolver una lista vacía cuando ningún pasaje es útil;
no se fuerza a insertar documentos irrelevantes. La respuesta usa el mismo
prompt breve y presupuesto en base y RAG. El protocolo de repetición está en
`knowledge-pair-protocol-v2.json`, con criterios separados en
`knowledge-assessment-v2.json`; estos criterios no se introducen en el corpus
ni se envían al modelo evaluado. La comparación histórica con s082 cambia
varios componentes, por lo que no permite atribuir diferencias solo al
fragmentado. La comparación principal será el par nuevo bajo iguales ajustes.

## Consulta

Con Garlic LLM 9B abierto y API activa, y Kiwix escuchando solo en loopback:

```powershell
python pc/rag_assistant.py --index E:/GarlicKnowledge/index/library-v2.sqlite --kiwix-config docs/knowledge/kiwix-wikipedia-es-v1.json --domain botany --question "¿Qué función cumplen los cloroplastos?" --key-file build/hardware-s057/api-key.txt --out build/mi-consulta-nueva.json
```

El JSON conserva la respuesta, el estado de terminación, los fragmentos
originales enviados, sus metadatos y el mapa de citas cortas `[S1]` a claves
estables. La validez de un identificador no demuestra por sí sola que la cita
respalde la afirmación. Una respuesta truncada queda marcada como incompleta.
`--no-rag` permite la condición base con el mismo prompt y presupuesto.

`--rerank` añade una etapa experimental: el 9B de PS4 selecciona hasta cuatro
fragmentos de un conjunto de hasta ocho candidatos antes de responder. Solo puede
devolver números de fragmentos existentes; una selección inválida se rechaza y
se registra. No genera ni reemplaza el texto de las fuentes. Añade una llamada
y latencia, y se evalúa aparte del primer piloto congelado; no está activado
por defecto ni se presupone que mejore la calidad.

Los dominios `medicine`, `survival` y `food_preservation` excluyen Wikipedia y
fuentes de nivel superior a 2. Las fuentes históricas se excluyen por defecto;
`--historical` es una selección explícita para estudiar su época. Especificar
el dominio es necesario para aplicar la política de ese ámbito.

Kiwix autorizado: 3.8.1, `http://127.0.0.1:18080`. Usa rutas nativas de Windows
al arrancarlo; las rutas con `/` fallaron con esta distribución:

```powershell
& 'E:\GarlicKnowledge\tools\kiwix-tools-3.8.1\kiwix-serve.exe' --address=127.0.0.1 --port=18080 --threads=2 --blockexternal 'E:\GarlicKnowledge\sources\wikipedia-es-offline-202610\artifact.zim'
```

No arrancar otra instancia si ese puerto ya está en uso. El cliente comprueba
el UUID y el identificador de libro antes de leer artículos, rechaza enlaces
externos/redirecciones y limita las respuestas. La configuración conserva la
huella del ZIM verificada durante la descarga; no vuelve a calcular 13.3 GB
en cada consulta. Las citas apuntan a Wikipedia y conservan la edición offline.

## Extracción y versiones

`library-v2.sqlite`: 98 fuentes, 158,583 fragmentos, 24 dominios. De ellos,
75,099 fragmentos son no históricos; el resto permanece separado para consulta
histórica explícita. Wikipedia utiliza su índice ZIM ya construido, sin copiar
millones de artículos a SQLite.

La política `v2-pdf-text-blocks` extrae bloques de texto PDF en orden de lectura,
evitando el relleno horizontal de `get_text(sort=True)`. En 15 páginas de tres
PDF, ambos métodos conservaron el mismo multiconjunto de caracteres no blancos;
el método anterior también fusionaba algunas palabras. Esto no prueba lectura
perfecta de tablas, fórmulas, columnas ni páginas escaneadas. No se añadió OCR.
Los ZIP de documentación conservan su extracción e indentación.

La ingesta verifica los hashes originales y rechaza mezclar políticas de
extracción en un índice existente. El índice v1 y el snapshot del ensayo de
programación permanecen intactos. Los corpus, binarios y claves no se guardan
en Git. Licencias, procedencia, versiones y restricciones están en
`sources-v1.json` y en los recibos locales de cada descarga.

## Evidencia y límites

El primer par controlado de programación dio base 0/3 y RAG 1/3: SQL pasó sus
60 conjuntos de datos; C quedó truncado y nunca se ejecutó; Python falló.
Repetir con orden inverso produjo código idéntico y el mismo resultado. Son
tres problemas únicos, no seis ni una certificación de experto.

`knowledge-pair-protocol-v1.json` define ocho preguntas nuevas. El recolector
alterna base/RAG por pregunta, conserva el mismo prompt y límite de 512 tokens,
congela la huella del índice y guarda los resultados sin calificarse a sí mismo.
La latencia RAG incluye la expansión de consulta en PS4. La corrección de una
respuesta y el respaldo de sus citas deben evaluarse por separado.

El piloto previo de enriquecimiento local produjo solo 2/8 respuestas con citas
literales estrictas válidas (6/8 si se normalizaban espacios, diagnóstico
separado). Ningún resumen generado se promovió a fuente. Se priorizan textos
originales y consultas bajo demanda antes de procesar toda la biblioteca.

Siguen pendientes fuentes militares descargables autorizadas y cobertura
musical más extensa. Un HTTP 403 o un PDF sin texto no se considera ingesta
correcta. Los LoRAs, la persistencia avanzada y las integraciones con otros
modelos siguen pausados por instrucción del propietario.


El informe de s082 está en `../validation/native9b-rag-s082.json`. El ensayo
amplio no demostró mejora general: siete respuestas RAG completas frente a ocho
base, con aproximadamente 3.884 veces la latencia total. El informe conserva la
revisión por caso y las afirmaciones adicionales erróneas, sin resumir respuestas
abiertas y parcialmente correctas en una cifra engañosa de exactitud.

Tras ese ensayo se añadieron etiquetas explícitas de edición y carácter histórico
al contexto. Un smoke posterior de cloroplastos produjo una respuesta completa y
respaldada por Wikipedia offline y OpenStax; no se suma al piloto ni demuestra una
mejora general. La selección GPU corrigió la definición de madera, pero confundió
una tabla de humedad verde con rangos de saturación: sigue siendo experimental.


## Resultado de la repetición s084

La comparación nativa ya terminó. Véase [RAG-RESULTS-s084.md](RAG-RESULTS-s084.md):
3/8 respuestas correctas sin RAG y 4/8 con RAG bajo los criterios del piloto; otras
respuestas requieren verificación y no se cuentan como correctas. Las 16 generaciones
terminaron sin truncarse. RAG costó 6.23 veces el tiempo total. Son ocho preguntas de
desarrollo previamente utilizadas, no una estimación de exactitud general.

El auditor mostró alertas sobre respuestas respaldadas y dejó fuera errores no
numéricos. Se corrigió un falso pase mecánico en frases con varias cifras; el
reprocesamiento no cambió los 16 estados registrados ni generó respuestas nuevas.
RAG y revisión numérica permanecen experimentales. Lastbook está revisado como
candidato selectivo, sin importar su corpus mientras falte validar los paquetes.

## Evaluación reservada `s090` (20 verificables + 2 controles)

Con `API 1.60` (`Qwen3.5-9B`, `fixed`, sin LoRA) y corpus congelado (`s083-knowledge-v3.sqlite`
+ Wikipedia offline 2026-10), la campaña reservada dio `base` **9/20**, `rag` **15/20**
(`10/20` con soporte documental completo verificado, 7 mejoras pareadas y 1 regresión),
`oracle` diagnóstico **19/20** y controles sin datos **2/2** en los tres brazos. El cuello de
botella dominante fue la pérdida de evidencia en la fusión RRF top-8 (`6/20` casos presentes en
`raw`), seguida de fallos de generación con evidencia (`3/20`). Ver
[RAG-HOLDOUT-s090.md](RAG-HOLDOUT-s090.md) y
[native9b-holdout-s090.json](../validation/native9b-holdout-s090.json).

## Router determinista por reglas `s091`

Siguiendo la prioridad `P2-01 / P0-01` antes de evaluar MLP, `pc/rag_router.py` clasifica consultas
en texto libre entre `hybrid_rag`, `tool_advisory`, `abstain_missing_data` y `base_fallback` sin
otorgar permisos ni llamar al modelo. En el conjunto reservado de 48 casos (`router-heldout-s091.json`)
obtuvo **47/48 (97.92%)**, `0` permisos otorgados y mediana `1,882 µs` (el único fallo, `abs-glucose`, evidenció falta de pretérito `"no te envié"`). Ver [RAG-ROUTER-s091.md](RAG-ROUTER-s091.md) y
[router-rules-s091.json](../validation/router-rules-s091.json).

## Herramientas con firewall, puente Sidecar y deduplicación RRF `s092`

Se implementaron herramientas deterministas con política fail-closed (`pc/rag_tools.py`: `calculator`, `python_sandbox` AST sin `exec`/`eval` y `console_telemetry`), `SidecarToolBridge` en `pc/sidecar_sdk.py`, integración opt-in en `pc/rag_assistant.py` (`--firewall-policy`, `--dedup-batches` bajo presupuesto UTF-8 de 14,500 B) y diagnóstico de replay RRF (`pc/rag_fusion_diag.py`). En host (**`Medido`**): `rag_tools --selftest` (`8/8`), replay post-hoc sobre `s090` de **14/20 → 16/20** (`+counter-zero`, `+swot-boundaries`, `0` regresiones) y suite completa **99/99** ([host-final.log](../../build/hardware-s092/host-final.log)). La validación viva en PS4 quedó **`Pendiente`** por rechazo de conexión (`WinError 10061` en `:8080`). Ver [RAG-TOOLS-s092.md](RAG-TOOLS-s092.md) y [firewall-tools-s092.json](../validation/firewall-tools-s092.json).

## Fusión RRF con reparación de kerning PDF y cobertura IDF `s093`

Para atacar las pérdidas restantes de `fusion_pool_loss` (`s090`), se añadió `lexical_rerank=True` (`--lexical-fusion` opt-in en `pc/rag_assistant.py` y `pc/rag_fusion_diag.py`): deduplicación por `frozenset`, atenuación de falsos cognados por baja especificidad, reparación determinista de *kerning* PDF (`H ow` → `How`), cobertura IDF y descenso estructural de índices/portadas. En host (**`Medido`**): replay post-hoc `s090` sube de **14/20 → 16/20 (`s092`) → 19/20** (`0` regresiones; único faltante `stack-ventilation` fuera de `raw`), nuevo conjunto reservado de 16 dominios (`tests/data/fusion-heldout-s093.json`) sube de **13/16 → 15/16** (`elec-capacitor-phase` documentado como fallo restante) y suite completa **99/99** ([host-final.log](../../build/hardware-s093/host-final.log)). Ver [RAG-FUSION-s093.md](RAG-FUSION-s093.md) y [fusion-lexical-s093.json](../validation/fusion-lexical-s093.json).

## Validación viva en PS4 de herramientas y fusión léxica `s094`

Sobre PS4 viva (`API 1.60`, `Qwen3.5-9B`, `boot_tsc=132036160063717`, modo `fixed` verificado y restaurado), la campaña [rag_live_s094.py](../../pc/rag_live_s094.py) (**`Medido (PS4 hardware)`**, `25` llamadas GPU + `1` re-prueba) confirmó: `5/5` casos recuperables de `s090` llegaron a `provided` con respuestas completas y citas válidas; `variance-denominator` pasó de fallo en `s090` a exacto (`4` y `8/3`) con `tool:calculator` permitido frente a alucinación aritmética en el control `default_deny`; `python_sandbox` evaluó `Counter` sin citas inventadas; y la corrección del esquema real de `/v1/stats` en `console_telemetry` eliminó `[S1]` fabricada. Suite host: **99/99** ([host-final.log](../../build/hardware-s094/host-final.log)). Ver [RAG-LIVE-s094.md](RAG-LIVE-s094.md) y [native9b-live-tools-fusion-s094.json](../validation/native9b-live-tools-fusion-s094.json).

## Refinamiento de fusión RRF, abstención en pretérito y unidades `s095`

Cerrando los límites de `s091`–`s094`, se añadió `exact_words()` en `pc/rag_fusion_diag.py` (atenuación 2 niveles para evitar falsos prefijos interlingües), pretéritos en `_ABSENCE_PATTERNS` (`pc/rag_router.py`) y sufijos `_requests_count` en `run_console_telemetry()` (`pc/rag_tools.py`). En host (**`Medido`**) sobre el conjunto inédito [router-fusion-heldout-s095.json](../../tests/data/router-fusion-heldout-s095.json): fusión **`12/12`**, router **`21/24`** (`6/6` pretéritos, `0` permisos, `3` brechas documentadas), replays post-hoc **`48/48`** (`s091`), **`16/16`** (`s093`), **`19/20`** (`s090`) y suite **99/99** ([host-final.log](../../build/hardware-s095/host-final.log)). Ver [RAG-REFINEMENT-s095.md](RAG-REFINEMENT-s095.md) y [router-fusion-refinement-s095.json](../validation/router-fusion-refinement-s095.json).

## Paridad C/Python de Firewall y Sidecar completo `s096`

Se alinea [rag_tools.py](../../pc/rag_tools.py) con [firewall.h](../../chat/firewall.h) (`redact <literal>`, comodines `*` infijos y rechazo de múltiples `*`), se completa `SidecarToolBridge` en [sidecar_sdk.py](../../pc/sidecar_sdk.py) (`ping`, `completion`, `reload`, cuota `max_tokens_per_req`, tasa por minuto y reglas `sidecar <app_id>`) y se corrige el orden inverso de telemetría y umbral de ambigüedad en [rag_router.py](../../pc/rag_router.py). En host (**`Medido`**): replays post-hoc del router **`48/48`** (`s091`) y **`24/24`** (`s095`, `0` regresiones) y suite **99/99** ([host-final.log](../../build/hardware-s096/host-final.log)); `/v1/sidecar` vivo en PS4 queda **`Pendiente`**. Ver [SIDECAR-PARITY-s096.md](SIDECAR-PARITY-s096.md) y [sidecar-firewall-parity-s096.json](../validation/sidecar-firewall-parity-s096.json).

## Validación viva de Sidecar IPC y SDK Selftest en PS4 s097

Se ejecuta la validación de hardware vivo en PlayStation 4 (192.168.137.2:8080) con autenticación Bearer confirmada (/data/garlic_api_key.txt). Se prueban en hardware real la recarga en caliente de políticas en /v1/sidecar/reload, las operaciones IPC (ping, capabilities, memory-query) y los controles negativos de seguridad (rechazo 401 para credenciales inválidas y 403 para principals no autorizados), con posterior restauración limpia de las políticas fail-closed. En host, se agrega --selftest determinista en [sidecar_sdk.py](../../pc/sidecar_sdk.py) y se valida la suite completa **99/99** ([build/hardware-s097/host-suite-v2](../../build/hardware-s097/host-suite-v2)). Ver [SIDECAR-LIVE-s097.md](SIDECAR-LIVE-s097.md) y [sidecar-live-ps4-s097.json](../validation/sidecar-live-ps4-s097.json).

## Portes de estabilidad upstream, Agent API con Firewall y Referencias P3 s098

Se portaron de upstream (leonardo-alegria/garlic-llm) los locks de libc previos a scePthreadCreate (24e0d53) en [chat/main.c](../../chat/main.c), pe_long con ventanas de 4096 bytes (6cfc1ad) en [chat/tokenizer.c](../../chat/tokenizer.c) y dimensionamiento HTTP 1× exacto (1620b87) en [chat/api_transport.c](../../chat/api_transport.c). Además se incorporaron 
easoning_content, stream_options.include_usage, parseo 	ools/	ool_choice, extractor XML/JSON de Qwen3.5, filtro w_filter_tool_calls y caché LRU de prefijos de 2 ranuras en [chat/api_proto.c](../../chat/api_proto.c) y [chat/firewall.c](../../chat/firewall.c), junto con referencias GPL-3.0 para P3 (PR #24 MoE, PR #21 clúster y PR #25 32K). Ver [UPSTREAM-PR-REFERENCES-s098.md](UPSTREAM-PR-REFERENCES-s098.md).

## Cierre Paquete B en pi_run.inc y Portes Comunitarios s099

Se cablearon extremo a extremo en [chat/api_run.inc](../../chat/api_run.inc) y [chat/main.c](../../chat/main.c) la reutilización append-only de prefijo vivo keepctx (segura para DeltaNet), separación de 
easoning_content (THINK/THINK_END y <think>), stream_options.include_usage y 	ool_calls filtradas por [chat/firewall.c](../../chat/firewall.c) (w_filter_tool_calls). Además se portaron mejoras únicas de forks comunitarios: validación nyOf/arreglos de tipos en esquemas (psychoastronaut), rechazo de alias ..////\ en pi_http_parse (Luckydynasty) y herramienta web_search DuckDuckGo sin clave gateada por firewall (germanf) en [pc/rag_tools.py](../../pc/rag_tools.py). Verificado en host con **99/99** pruebas (pi_run_test 1061 checks, pi_proto_test 154 checks).

## Validación viva en PS4 `1.61` de `s098` + `s099` (`s100`)

Sobre hardware real (`192.168.137.2:8080`, `Garlic-LLM-1.61.pkg`, `Qwen3.5-9B`) se verificaron en vivo (**`Medido`**): rechazo `HTTP 400` de alias `//` y `..`, rechazo `400`/aceptación `200` de esquemas `tools` con `anyOf`, tokenización `bpe_long` de `700` bytes (`prompt_tokens=105`), `stream_options.include_usage` antes de `[DONE]`, y `tool_calls` filtradas por `/data/garlic_firewall.txt` (`finish_reason: "tool_calls"` con `calculator`). En `keepctx` multi-turno se midió `cache_hits_delta=0` en `Qwen3.5-9B` porque Turno 1 inserta un bloque `<think>\n\n</think>\n\n` vacío ausente en el historial de Turno 2 (hallazgo reproducible documentado en [todo+s100.md](../../todo+s100.md) y [live-ps4-1.61-s100.json](../validation/live-ps4-1.61-s100.json)).

## Fix `keepctx` Qwen3.5 e Integración `P2-06` Modo Sofá (`/v1/sofa`) `s101`

Se alineó `api_prompt()` en [chat/api_run.inc](../../chat/api_run.inc) para insertar el bloque vacío `THINK + "\n\n" + THINK_END + "\n\n"` en mensajes históricos `assistant` cuando `eng.qwen35 != 0`, habilitando hits reales de prefijo KV/DeltaNet en `Qwen3.5-9B` (`api_run_test`: **`1,064/1,064`** checks). Además se integró **`P2-06` (Modo Sofá Multiusuario)** bajo `sofa_mu` en [chat/main.c](../../chat/main.c) y [chat/api.c](../../chat/api.c) (`GET/POST /v1/sofa`, gate Experimento D5 preservado), validado en host (**`99/99`** pruebas) y compilado en `Garlic-LLM-1.62.pkg`.

## Validación viva en PS4 `1.62` de `keepctx` `Qwen3.5` y `P2-06` Modo Sofá (`s102`)

Sobre hardware real (`192.168.137.2:8080`, `Garlic-LLM-1.62.pkg`, `Qwen3.5-9B`) se confirmó (**`Medido`**):
- **`keepctx` con hit real**: Turno 1 (`start=0`, `29` tokens totales) seguido de Turno 2 (`start=29` verificado en `/data/ps4ai_log.txt`, `55` prompt tokens, `api_prompt_cache_hits` delta `= 1`) recordando `"GARLIC-162"` sin `engine_reset`.
- **`P2-06` `/v1/sofa`**: arranque limpio (`pads=4, D5_private_audio=0`), `bind`/`focus` (`200`), aislamiento estricto entre mandos (`403` cruzado vs `200` propietario) y rechazo fail-closed de audio privado (`403 err_audio_gate`). Ver [todo+s102.md](../../todo+s102.md) y [live-ps4-1.62-s102.json](../validation/live-ps4-1.62-s102.json).

## Integración `P2-07` Background Scheduler y Créditos Térmicos (`/v1/scheduler`) `s103`

Se integró `BgSched` bajo `sched_mu` en [chat/main.c](../../chat/main.c), [chat/api.h](../../chat/api.h) y [chat/api.c](../../chat/api.c) (`GET/POST /v1/scheduler` para `submit`, `tick`, `complete`, `cancel` solo con consola encendida, respetando `api_busy` y presupuesto térmico), validado en host (**`99/99`** pruebas, `bg_sched_test` `290` checks) y compilado en `Garlic-LLM-1.63.pkg`. Ver [todo+s103.md](../../todo+s103.md).

## Subida `1.63`, Nota `llm.asm` en Backlog e Integración `P2-09` Auditor CPU (`/v1/auditor`) `s104`

Se subió `Garlic-LLM-1.63.pkg` al servidor FTP de la PS4 (`/data/pkg/Garlic-LLM-1.63.pkg`, `41,418,752` bytes verificados; prueba viva en `:8080` **`Pendiente`** al no estar lanzada la app). Se documentó en [2026-11-20-backlog-addendum.md](../design/2026-11-20-backlog-addendum.md) la evaluación de `alesha-pro/llm.asm` (`P3` PS4 Linux headless `kexec`+`amdgpu` para ~2–2.5 GB extra y `P2-09`/`P3-11` micro-kernels CPU sin AVX2 en Jaguar). Además se integró **`P2-09` Auditor Asimétrico CPU** (`CpuAuditor` bajo `aud_mu`) con `GET/POST /v1/auditor` (`check_critical`, `enqueue`, `drain`, `add_pattern`), validado en host (**`99/99`** pruebas, `cpu_auditor_test` `116` checks) y compilado en `Garlic-LLM-1.64.pkg` (`41,418,752` bytes). Ver [todo+s104.md](../../todo+s104.md).

## Worker de ahorro de tokens `pc/garlic_worker.py`, prueba live `1.63` (`/v1/scheduler`) y subida `1.64` `s105`

Se implementó [pc/garlic_worker.py](../../pc/garlic_worker.py) (`summarize`, `extract`, `draft-tests`, `batch`, `--selftest` integrado en [tests/run.py](../../tests/run.py)) para delegar tareas de compresión/triaje/extracción al `9B` de PS4 con recorte determinista, `keepctx` y backoff ante `503 busy`. Se subió `/data/pkg/Garlic-LLM-1.64.pkg` (`41,418,752` bytes verificados por FTP), se documentó `eelbaz/Recursive-Self-Improving-Loopers` bajo `P3` en [2026-11-20-backlog-addendum.md](../design/2026-11-20-backlog-addendum.md) y se validó en vivo `P2-07` `/v1/scheduler` sobre `1.63` ([live-ps4-1.63-s105.json](../validation/live-ps4-1.63-s105.json)); suite host **`100/100`** pruebas superadas. Ver [todo+s105.md](../../todo+s105.md).

## Validación viva `1.64` (`/v1/auditor` + `garlic_worker.py` GPU) e integración `P2-01`/`P2-02` `/v1/memory` `s106`

Sobre PS4 viva (`Garlic-LLM-1.64.pkg`, `192.168.137.2:8080`, [live-ps4-1.64-s106.json](../validation/live-ps4-1.64-s106.json)) se confirmó **`Medido`**: `P2-09 /v1/auditor` en `2–12 µs` en CPU Jaguar (`check_critical` fail-closed `200`/`403`, `add_pattern`, `enqueue`, `drain`, `p95_cpu_us=12`) y `pc/garlic_worker.py` en GPU `Qwen3.5-9B` (`summarize` a `19.98 tok/s` / `222` tokens descargados y `extract` JSON estricto a `16.0 tok/s` / `188` tokens descargados). Además se integró **`P2-01`/`P2-02` Memoria Persistente Aislada y RAG Híbrido** (`MemStore` bajo `mem_mu` con `/data/garlic_memory.gmdb`, `GET/POST /v1/memory`) en [chat/main.c](../../chat/main.c), [chat/api.h](../../chat/api.h) y [chat/api.c](../../chat/api.c); suite host **`100/100`** (`memory_rag_test` `369` checks) y PKG `Garlic-LLM-1.65.pkg` compilado (`41,418,752` bytes). Ver [todo+s106.md](../../todo+s106.md).

## Reanudación autónoma en PS4 + integración `P3-03` WORM (`/v1/audit/worm`) y `P1-04` Thermal (`/v1/thermal`) `s107`

Se parchó `build/overnight-s107/run_overnight.py` con espera/reintento `wait_for_ps4_health()` y prioridad a `D_p2_p3_code_drafts` + `I_p3_architecture_deepdives`, reanudando en paralelo en `PID 9392` (`81/597`, `178,702` tokens descargados). En paralelo se integraron **`P3-03` WORM Audit Archive** (`GET/POST /v1/audit/worm`, cadena hash HMAC-SHA256) y **`P1-04` Hysteresis Thermal Governor** (`GET/POST /v1/thermal`) en [chat/main.c](../../chat/main.c), [chat/api.h](../../chat/api.h) y [chat/api.c](../../chat/api.c); suite host **`100/100`** (`worm_archive_test` `73` checks, `thermal_gov_test` `175` checks) y PKG `Garlic-LLM-1.66.pkg` compilado (`41,418,752` bytes). Ver [todo+s107.md](../../todo+s107.md).

## Integración `P2-03` Tool Runtime (`/v1/tools`) y `P1-05` DS4 Feedback (`/v1/ds4`) `s108`

Se integraron **`P2-03` Tool Runtime** (`ToolRuntime` bajo `tool_mu` enlazado a `&firewall`, `GET/POST /v1/tools` con `echo` y `console_info` sujeta a confirmación) y **`P1-05` DS4 Semantic Feedback** (`Ds4Feedback` bajo `ds4_mu` con sink virtual `virtual_pending_exp_c`, `GET/POST /v1/ds4`) en [chat/main.c](../../chat/main.c), [chat/api.h](../../chat/api.h) y [chat/api.c](../../chat/api.c); suite host **`100/100`** (`tool_runtime_test` `325` checks, `ds4_feedback_test` `173` checks) y PKG `Garlic-LLM-1.67.pkg` compilado (`41,484,288` bytes). Ver [todo+s108.md](../../todo+s108.md).

## Integración `P2-05` Capability Router (`/v1/router`) y `P2-08` Time Travel (`/v1/time-travel`) `s109`

Se integraron **`P2-05` Adaptive Capability & LoRA Router** (`CapabilityRouter` bajo `router_mu`, `GET/POST /v1/router` para `register`, `set_enabled` y `route`) y **`P2-08` Time Travel KV Snapshots** (`KvReg` + `TtStore` bajo `tt_mu`, `GET/POST /v1/time-travel` para `create`, `list`, `restore` y `delete`) en [chat/main.c](../../chat/main.c), [chat/api.h](../../chat/api.h) y [chat/api.c](../../chat/api.c); suite host **`100/100`** (`capability_router_test` `31` checks, `time_travel_test` `57` checks) y PKG `Garlic-LLM-1.68.pkg` compilado (`41,484,288` bytes). Ver [todo+s109.md](../../todo+s109.md).

## Integración `P2-10` Duplex Voice, `P3-01` MoE Cache y `P3-07` Cluster `s110`

Se integraron **`P2-10` Duplex Voice** (`DuplexController` bajo `duplex_mu` con gate D5 fail-closed, `GET/POST /v1/voice/duplex`), **`P3-01` MoE Streaming Expert Cache** (`MoeCache` bajo `moe_mu`, `GET/POST /v1/moe`) y **`P3-07` Heterogeneous Cluster Planner** (`ClusterCoord` bajo `cluster_mu`, `GET/POST /v1/cluster`) en [chat/main.c](../../chat/main.c), [chat/api.h](../../chat/api.h) y [chat/api.c](../../chat/api.c); suite host **`100/100`** (`duplex_voice_test` `94` checks, `moe_cache_test` `45` checks, `cluster_coord_test` `30` checks) y PKG `Garlic-LLM-1.69.pkg` compilado (`41,484,288` bytes). Ver [todo+s110.md](../../todo+s110.md).

## Estrategia de System Prompts y Comparativa Anthropic `s111`

Se clonó `asgeirtj/system_prompts_leaks` en `../references/system_prompts_leaks` y se midió la estructura de `799` archivos en `Anthropic/` frente a `Claude Fable 5.2` (`453,640 B`) para destilar reglas aptas al `Qwen3.5-9B` de PS4 (`16K` KV, `API_MAX_TEXT = 15,000 B`, `keepctx`): tres perfiles compactos (`garlic_chat_tv`, `garlic_agent_tools`, `garlic_worker_rag`) en [PROMPT-ENGINEERING-STRATEGY-s111.md](PROMPT-ENGINEERING-STRATEGY-s111.md) y [todo+s111.md](../../todo+s111.md).

## Perfiles de prompt, subida 1.69 e integración P3-12 GameGen + P3-02 GameplayIndex `s112`

- **Subida PS4 (`Medido`)**: respaldo `build/chat/Garlic-LLM-1.69.pkg` y transferencia FTP completa a `/data/pkg/Garlic-LLM-1.69.pkg` (`41,484,288` B, `sha256: aa3ab4cd46512f7ae93d03315761fd4704dd56927b57bcdf14cceba2d460bc8d`).
- **Perfiles `s111` cableados**: `pc/garlic_worker.py` expone `PROMPT_PROFILES`, `resolve_system_prompt()` y `--profile` (`auto`, `worker_rag`, `agent_tools`, `chat_tv`), verificados con `--selftest`; `chat/main.c` (`system_ids()`) añade `GARLIC_TV_PROMPT_RULES`.
- **Integración HTTP P3-12 + P3-02**: cableados `GET/POST /v1/game-gen` (`game_gen.h`) y `GET/POST /v1/gameplay` (`gameplay_index.h`, `ExpD_capture_gate=0` fail-closed) en `chat/api.h`, `chat/api.c`, `chat/main.c` y `tests/api_server_test.c`.
- **Validación host y PKG `1.70` (`Medido`)**: `python tests/run.py --build-dir build/hardware-s112/host-suite` aprobó **`100/100 tests passed`** (`game_gen_test.c` `44`, `gameplay_index_test.c` `26`, `api_server_test.c` `563`, `pc/garlic_worker.py` `SELFTEST PASS`); `python build_chat.py` generó `1.70` (`41,484,288` B, `sha256: de93cdb014c3f0d60968dc92279259864e27774e1e3d5c5be12b83d2d04b4018`). Detalle en [todo+s112.md](../../todo+s112.md).
- **Verificación en hardware PS4 `1.70` (`Medido`)**: subida FTP a `/data/pkg/Garlic-LLM-1.70.pkg` (`41,484,288` B) y suite viva en `192.168.137.2:8080` aprobada (`GET /health`, `/v1/voice/duplex`, `/v1/moe`, `/v1/cluster`, `/v1/game-gen`, `/v1/gameplay` -> `200`; `POST /v1/game-gen` unreg -> `403`, invalid -> `400`; `POST /v1/gameplay` `ingest_live` -> `403`, `record_offline`->`query`->`delete` -> `200`; `worker_rag` `13.66 tok/s`, `chat_tv` `11.98 tok/s` en `build/hardware-s112/hw-verify-1.70.json`).

## RAG Nativo en Disco PS4 (Lastbook `.grag` v1) y Paridad OpenAPI `1.71` `s113`

- **Lastbook nativo en PS4**: clonado `Immortal-Protocols/lastbook` (`MIT`) en `../references/lastbook` y empaquetado con [pc/build_rag_pack.py](../../pc/build_rag_pack.py) en [lastbook.grag](../../chat/assets/rag/lastbook.grag) (**`219` chunks**, **`192,206` B**, `sha256: 2f26a3fca149cb0c823ed221f68b54ff21941dae0af2cf43aa3f5cfbdac14b8f`).
- **Motor C99 + HTTP `/v1/rag`**: [chat/disk_rag.h](../../chat/disk_rag.h) y [chat/disk_rag.c](../../chat/disk_rag.c) verifican SHA-256 al abrir y ejecutan BM25 sin `malloc` por consulta (`GET/POST /v1/rag` cableados en `chat/api.c` + `chat/main.c`).
- **Contrato OpenAPI `1.71` y verificación (`Medido`)**: [openapi.json](../../chat/assets/openapi.json) actualizado con las rutas `1.68`–`1.71` y cubierto por [tests/openapi_contract_test.py](../../tests/openapi_contract_test.py); `python tests/run.py --build-dir build/hardware-s113/host-suite` aprobó **`103/103 tests passed`** (`disk_rag_test.c` `29 checks, 0 failed`) y `python build_chat.py` generó `1.71` (`41,746,432` B, `assets/rag/lastbook.grag` incluido). Detalle en [todo+s113.md](../../todo+s113.md).

## Optimización CPU Jaguar, Simulador MoE/Cluster y Worker v2 `s114`

- **Optimización CPU (`Medido`, bit-exacta)**: [chat/tokenizer.c](../../chat/tokenizer.c) añade caché `pair_rank`/`pair_merged` en `bpe()`, nodo AoS `BpeNode` en `bpe_heap()` y contracciones directas en `pretoken()`; [chat/cpu_auditor.c](../../chat/cpu_auditor.c) añade máscara ASCII de 256 bits (`present[4]`) y búsqueda por `memchr`. Verificados `tokenizer_test.c` (`39,614` checks), `cpu_auditor_test.c` (`116` checks) y [jaguar_microbench_test.c](../../tests/jaguar_microbench_test.c) (`2,227` checks; con `-O2`: `3.62 us/call` en `tok_bench`, `3.54 us/call` en `aud_bench`).
- **Herramientas PC y worker v2**: creados/actualizados [pc/moe_cluster_sim.py](../../pc/moe_cluster_sim.py) (`SELFTEST PASS`) y [pc/garlic_worker.py](../../pc/garlic_worker.py) v2 (`rag`, `--rag-query`, `--audit` con `/v1/auditor`). Suite completa `python tests/run.py --build-dir build/hardware-s114/host-suite` aprobó **`105/105 tests passed`** y PKG `1.71` recompiló (`41,746,432` B). Detalle en [todo+s114.md](../../todo+s114.md).

## Verificación PS4 `1.71`, Botón PS Nativo en Teclado/Mouse (`1.72`) `s115`

- **Verificación hardware `1.71` (`Medido`)**: `/v1/rag` nativo (`219` docs Lastbook, `192,206` B) respondió `200` (`water-boil`, `hurt-bleeding`, `emergency`), rechazó `403` traversal, `/v1/auditor` bloqueó inyección en `14 us` y `pc/garlic_worker.py` v2 completó RAG + auditoría (`6.92 tok/s`) en `build/hardware-s115/hw-verify-1.71.json`.
- **Botón PS nativo sin mando**: [chat/ps_client.c](../../chat/ps_client.c) llama a `sceSystemServiceNavigateToGoHome()` en flanco ascendente de `Win` / `Pause` / `Clic central` cuando no hay daemon `/data/garlic_ps.running`; **`105/105`** tests host OK y `Garlic-LLM-1.72.pkg` (`41,746,432` B, `sha256: 3a31c64c28ffcbbc86615b83230a7e798dc40f1d69fce4bf286f0106e60c64a5`) subido a `/data/pkg/Garlic-LLM-1.72.pkg`. Detalle en [todo+s115.md](../../todo+s115.md).

## Hallazgo Negativo `2-4` Frases y Prioridad a Calidad Total (`1.73`) `s116`

- **Experimento negativo registrado (`Medido` en hardware real)**: acotar `Qwen3.5-9B` a `2-4 crisp sentences` en [chat/main.c](../../chat/main.c) (`GARLIC_TV_PROMPT_RULES`) degradó la utilidad y profundidad de respuestas interactivas en TV; queda documentado como regla evitar límites artificiales de longitud en el chat interactivo (manteniendo brevedad solo en perfiles automáticos de worker/extractores).
- **Corrección y subida `1.73` (`Medido`)**: actualizado `GARLIC_TV_PROMPT_RULES` y `PROMPT_PROFILES["chat_tv"]` para priorizar precisión y explicaciones completas; **`105/105 tests passed`** y `Garlic-LLM-1.73.pkg` (`41,746,432` B, `sha256: 3d22e7a34ba55b695a9475a8ce2a984c885fa9e32926d3b5bc4896ebcdd224ec`) subido por FTP a `/data/pkg/Garlic-LLM-1.73.pkg`. Detalle en [todo+s116.md](../../todo+s116.md).

## Fix Salida Limpia a Home PS4 (`sceSystemServiceLoadExec("exit")`) `1.74` `s117`

- **Hallazgo negativo (`Medido` en `/data/ps4ai_log.txt` `t=108.167s`)**: `sceSystemServiceNavigateToGoHome()` en `BigApp` (`APP_TYPE=1`) congeló la consola y disparó pantalla azul de error de aplicación antes de recuperarse (`t=191.030s`).
- **Fix seguro y subida `1.74` (`Medido`)**: [chat/ps_client.c](../../chat/ps_client.c) reemplazó `NavigateToGoHome` por **`sceSystemServiceLoadExec("exit", NULL)`** tras pulsación sostenida de `0.6 s` (`Win` / `Pause` / `Clic central`); **`105/105 tests passed`** y `Garlic-LLM-1.74.pkg` (`41,746,432` B, `sha256: eabbcc82cf3f4451ed2ebe5658c764a6cb9709d101e3567baf50bca94f93c3f7`) subido por FTP a `/data/pkg/Garlic-LLM-1.74.pkg`. Detalle en [todo+s117.md](../../todo+s117.md).
