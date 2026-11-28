# P1-03 — KV Cache jerárquico: identidad, bloques inmutables y publicación atómica (PR-07, etapas host)

Autor: GLM Starter · Revisor: Codex · Fecha: 2026-11-22 (rev. 3: registro canónico de compatibilidad fuera de la cabecera, `body_len` por formato con fallo cerrado, suciedad solo en escritura solapada real; la rev. 2 corregía la revisión del despacho `kv-contract`) · Estado: **DISEÑO/TRAZABILIDAD — todo criterio 5.6 queda PENDING hasta evidencia**
Alcance: contrato portable para host (identidad + cabecera inmutable + registro con refs + journal/manifests versionados + puntero atómico). **Primera etapa hacia los objetivos COMPLETOS del DOCX §5, no un reemplazo ni un éxito reducido.** Sin ediciones de runtime ni código/tests en este PR; `P2-08` (DOCX **§5.5**; PR-17 en §7) depende de P1-03 y conserva alcance propio: aquí no se implementa rebobinado de UI. La rev. 1 citaba «§7.3», sección que no existe en el DOCX.

## 0. Verificación previa y fuentes

El censo marca P1-03 pendiente y sin módulo KV jerárquico en `chat/` (`build/hardware-s058/BACKLOG-CENSUS.md:16,27,57`); este contrato es su primer diseño trackeado. Sobre el despacho previo no se afirma nada: un log sin salida visible no prueba nada. Fuentes verificadas leyendo el DOCX por zip/XML (`word/document.xml`) y el motor sin editar:

| Fuente | Ref local | Límite conocido |
|---|---|---|
| DOCX §5.1–5.6, §5.5 (P2-08), §7 (PR-17), Anexo D, DoD 10 | `../Garlic_LLM_Backlog_y_Especificaciones_v1_0.docx` | Especificación por revisión estática; no afirma ejecución en PS4 |
| Corrección de snapshot completo | `docs/design/2026-11-20-backlog-addendum.md:30-33` | El guardado actual de estado recurrente NO es snapshot de sesión |
| Préstamo `kv_hi` | `chat/engine.h:180-192,295-299`; `chat/engine.c:611-618,1243-1245`; `chat/voice_tts.inc:86-92,98-99,116-119,136-141` | Solo lectura |
| `gpu_pending` | `chat/engine.h:202-207`; `chat/engine.c:1061-1093,1232-1236` | Solo lectura |
| Estado recurrente + carry | `chat/engine.c:1197-1230`; `chat/main.c:575-583,674-677` | Solo lectura; el rewind existente guarda estado DeltaNet/conv + carry y reconstruye el KV releyendo tokens |
| Formatos KV reales (denso fp16, V int8+escala, TQ4) y tamaños fp32 recurrentes | `chat/engine.c:388-389,395-459,1197-1223` | Solo lectura; las fórmulas concretas ejemplifican descriptores de layout, pero el registro fiable (§3) manda |
| Identidad de adaptador | `chat/lora.h:61,78-85,107`; `chat/lora.c:293-296` | El manifest es una afirmación; el staging verifica el `.bin` |
| SHA-256 portátil | `chat/sha256.h:1-25` (vectores fijados en `tests/lora_test.c`) | Primitiva existente, probada en host |

## 1. Abstracción L0/L1/L2/L3 (sin suponer el reparto físico)

Cada nivel es un **backend registrado con capacidades declaradas**, no una suposición de mapa de memoria: L0 = memoria de GPU activa, L1 = RAM/almacenamiento intermedio, L2 = almacenamiento local versionado, L3 = archivo opcional fuera de la ruta crítica (DOCX §5.1). El runtime PS4 actual no mide el reparto físico RAM vs GDDR5 accesible desde el proceso homebrew ni presupuestos por nivel: **no se fijan tamaños de página, presupuestos ni KB/token sin medir** (DOCX §5.4; addendum:34-40). El contrato exige por backend: `probe()` (direccionabilidad, límite observable; el backend FS además declara las capacidades de §7), `alloc/free`, `read/write` bloque completo, `flush/sync`; y prohíbe asumir que toda memoria es directamente direccionable por GPU. Los planos L0↔L1↔L2 usan la misma unidad de bloque; L3 solo exporta.

## 2. Cabecera de bloque inmutable, tamaño fijo, sin estado de publicación

`KvBlockHeader` **empaquetada little-endian, sin padding de alineación, `header_size = 382` bytes**, offsets exactos:

| off | bytes | campo |
|---|---|---|
| 0 | 4 | `magic` = "GVKB" |
| 4 | 2 | `format_version` u16 (= 1) |
| 6 | 1 | `kv_dtype` u8 (0=f16, 1=bf16, 2=tq4, …) |
| 7 | 1 | `layer_kind` u8 (0=atención plena, 1=DeltaNet, 2=conv) |
| 8 | 4 | `layer` u32 |
| 12 | 2/2/2/2 | `n_layers`, `n_heads`, `n_kv`, `head_dim` u16 |
| 20 | 8 | `full_mask` u64 (bit i = capa i de atención plena: layout íntegro) |
| 28 | 4/4/4 | `pos_first`, `pos_last`, `valid_len` u32 |
| 40 | 8 | `body_len` u64 |
| 48 | 8 | `rope_theta` f64 (IEEE-754 LE) |
| 56 | 1/1 | `rope_kind`, `kv_format` u8 (0=k/v planos, 1=tabla TQ, …) |
| 58 | 4 | `flags` u32 (reservado: debe ser 0) |
| 62 | 32 | `weights_sha256` |
| 94 | 32 | `tokenizer_sha256` (del artefacto de tokenización completo) |
| 126 | 32 | `template_sha256` (bytes íntegros de la plantilla) |
| 158 | 32 | `rope_scaling_sha256` (configuración íntegra de scaling) |
| 190 | 32 | `adapter_bin_sha256` (0^32 = base sin adaptador) |
| 222 | 32 | `adapter_plan_sha256` (0^32 = base sin adaptador) |
| 254 | 32 | `identity_sha256` (§3: digest del registro canónico de compatibilidad; se recalcula desde el registro fiable del runtime, **no** desde la cabecera) |
| 286 | 32 | `prefix_id_sha256` (§3) |
| 318 | 32 | `body_sha256` (cubre exactamente los `body_len` bytes del cuerpo) |
| 350 | 32 | `header_sha256` (cubre los bytes [0,350) tal cual) |
| **382** | | fin (`header_size = 382`) |

- **La cabecera es inmutable una vez sellada y no lleva estado de publicación**: los flags `INCOMPLETE/COMMITTED` de la rev. 1 desaparecen (contradecían la inmutabilidad); la publicación vive en manifest + puntero (§7). `flags` reservado = 0; ≠0 → rechazo. Campo futuro = `format_version` nuevo añadiendo al final; versión desconocida → rechazo. La rev. 1 mutaba la cabecera para promoverla: eliminado.
- **dtype presente y explícito** (`kv_dtype` + `kv_format`); desconocidos → rechazo. **Checksums: solo SHA-256** (primitiva existente, `chat/sha256.h:1-25`), ambos obligatorios y sin umbral opcional (la rev. 1 duplicaba CRC32 con un umbral inconsistente y un typo `body_crc32 u64`).
- **Validación del lector, en u64 y con chequeo previo de orden/producto** (nada de aritmética u32 que envuelva): magic/versión/dtype/formato exactos; `header_sha256`; `layer < n_layers`; `pos_first ≤ pos_last`; `span = (u64)pos_last − pos_first + 1` (≤ 2^32: cabe en u64 sin desbordar; la rev. 1 computaba `pos_last−first+1` en u32); `valid_len ≤ span`.
- **Cotejo contra el registro canónico fiable (§3)**: los campos de la cabecera que duplican contenido del registro (`n_layers`, `n_heads`, `n_kv`, `head_dim`, `full_mask`, `layer_kind`, `kv_dtype`, `kv_format`, `rope_theta`, `rope_kind` y los digests de pesos/tokenizer/plantilla/scaling/adaptador) se validan **contra el registro**, no contra sí mismos. Un `identity_sha256` **copiado** de otro bloque con checksums recalculados no prueba nada: si `n_kv`/`head_dim`/`layer_kind`/`kv_format` u otro campo duplicado es incompatible con el registro → rechazo, aunque `header_sha256`/`body_sha256` verifiquen y el digest esperado esté copiado (H1). `identity_sha256` se recalcula desde el registro fiable y se exige igualdad; `prefix_id_sha256` se verifica contra su cadena (§3).
- **`body_len == longitud esperada` según el descriptor de layout del registro, por familia** (producto/suma chequeados en u64, relaciones internas del descriptor overflow-safe): (i) atención plena **densa plana** fp16/bf16: `2·n_kv·head_dim·bytes(kv_dtype)·valid_len`; (ii) **V int8 + escala fp32 por (posición, cabeza)** (`chat/engine.c:434-443`): por posición k denso fp16 `n_kv·head_dim·2` + v `n_kv·(head_dim + 4)` — la fórmula densa **no** aplica; (iii) **TQ4/tabla** (`chat/engine.c:395-418`): por bloque de 8192 posiciones y lado `n_kv·8192·(head_dim/2 + 4)` (datos empaquetados a nibbles + escala fp32 por cabeza y posición), tamaño del cuerpo fijado por el descriptor, más los metadatos de la tabla de cuantización (40 palabras = 160 bytes, `tq_tab`); (iv) **recurrentes/conv/carry**, tamaños exactos del registro en fp32: estado conv `conv_n·12` (3 fp32 por ranura), estado DeltaNet `state_bytes = n_vh·dk·dv·4`, carry MTP `hidden·4`; serialización alineada a 256 por parte (`chat/engine.c:1197-1223`). Un `kv_dtype`/`kv_format`/layout **desconocido o sin descriptor verificado → fallo cerrado** (rechazo); jamás se aproxima un formato no soportado con la fórmula densa ni se declara compatibilidad TQ por aplicar otra fórmula. `body_len ≤ cap` y `header_size + body_len ≤ cap` declarados por el backend. Cualquier fallo → bloque rechazado, jamás reparado silenciosamente.
- **Alcance de la validación de longitud**: PR-07a1 valida la longitud del payload opaco **contra el layout del descriptor fiable** (relaciones aritméticas declaradas); no inventa el formato físico de PS4 ni sustituye el soporte completo TQ/runtime: la prueba del códec de metadatos (§3/§12) no es prueba de layout GPU, y el soporte TQ/runtime completo sigue siendo evidencia §5.6 PENDING (§10/§11), no un éxito solo-fp16.
- **Ciclo de vida del archivo**: escribir `blocks/<tmp>` → fsync → rename al nombre final `hex(sha256(cabecera con `header_sha256` a cero ‖ cuerpo))` → fsync dir; solo entonces el bloque existe, sellado y content-addressed. Mutar = archivo nuevo.
- **`format_version` = 1 sigue sin publicar** (ningún artefacto desplegado lo usa): el diseño puede ajustarse aún; en esta rev. la cabecera **no cambia** — suma de offsets verificada a mano: 382 bytes exactos, `header_sha256` cubre [0,350).

## 3. Identidad de dos niveles (hash canónico completo, sin truncamientos)

- **Nivel 1 — registro canónico de compatibilidad del modelo completo** (`identity_sha256`): **un solo valor por modelo+configuración+adaptador, compartido por todos los bloques y manifests de ese snapshot**; no es «por prefijo» con campos del bloque corriente. La rev. 2 lo definía con `layer_kind`/`kv_dtype`/`kv_format` del bloque actual: ambiguo, porque esos campos difieren entre los bloques de atención plena, recurrentes y conv del **mismo** snapshot. Se sustituye por un **registro canónico** serializado por el runtime de confianza (la misma ancla que verifica el staging del adaptador) y suministrado **fuera de la cabecera**: concatenación en orden fijo, cada campo prefijado por longitud (u32 LE + bytes), dominio separado — `identity_sha256 = sha256("GVKB-COMPAT-1" ‖ u64 LE len(registro) ‖ registro)`. Contenido exacto, en orden: (1) `format_version` u16 LE; (2) id crudo del modelo (UTF-8) + `weights_sha256`; (3) id crudo del artefacto de tokenización + `tokenizer_sha256` (artefacto real, no un id); (4) `template_sha256`; (5) RoPE completo: `rope_theta` f64 LE + `rope_kind` + `rope_scaling_sha256` de **todos** los campos de scaling que el config defina; (6) `n_layers` u32 LE + `full_mask` u64 LE; (7) **por capa, en orden 0..n_layers−1**: índice u32 + `layer_kind` u8 + descriptor de payload de su familia (dims propias, `kv_dtype`, `kv_format`, id de layout; para recurrentes: `conv_n`, `state_bytes` y dims fp32 del carry); (8) configuración íntegra del runtime que afecta al KV (`max_seq`, reparto ATTN_SPLIT/`tq`/`tq16`/`tq_split`/`lend_ctx`/`kv_split`, formato KV global); (9) **aplicación del adaptador**: `adapter_bin_sha256` del `.bin` **verificado en staging** (`chat/lora.c:293-296`), `adapter_plan_sha256` del plan congelado (slots `tidx/off/y0/y1/rank/d_in` por capa = parámetros aplicados, `chat/lora.h:78-85`) e ids crudos del artefacto. El campo `sha256` del manifest (`chat/lora.h:61`) es una afirmación, no evidencia: se liga el digest verificado. **`identity_sha256` solo se recalcula desde este registro**: la cabecera por sí sola no contiene el material completo (la afirmación de la rev. 2 «recalculable desde la cabecera» se retira); el registro queda identificado por su propio digest y la cabecera lo referencia. Sin truncamientos (el `template_hash[17]` y la pareja `rope_theta+kind` de la rev. 1 siguen eliminados).
- **Los metadatos de tipo por bloque no cambian la identidad**: `layer_kind`/`kv_dtype`/`kv_format` de una cabecera son metadatos de su capa, validados **contra el descriptor de esa capa en el registro fiable** (§2); jamás alimentan una variante de `identity_sha256` ni alteran el significado de `identity_sha256`/`prefix_id_sha256`. Desacuerdo con el registro → bloque rechazado, no reetiquetado.
- **Nivel 2 — identidad de prefijo / cadena de estados padre** (`prefix_id_sha256`): `sha256(identity_sha256 ‖ parent_prefix_id_sha256 ‖ sha256(token_ids u32 LE ‖ posiciones u32 LE))`, padre `0^32` en la raíz. Liga los **token IDs y posiciones exactos** del segmento, no solo modelo/config+rango: prompts o ramas distintas producen `prefix_id` distintos; dos bloques comparten prefijo solo si su cadena completa coincide.
- **Sin reetiquetado base/adaptado**: un bloque se sirve solo bajo la identidad exacta con la que se escribió. La rev. 1 permitía compartir un prefijo «base» entre generaciones con el mismo adaptador: **eliminado**. Reutilizar KV entre identidades base/adaptadas exigiría un esquema separado de dependencias por capa **demostrado** (qué capas quedan base con cada adaptador): fuera de alcance aquí y no se asume. Cambio de cualquier componente → prefijo inválido automáticamente (5.6.2).
- **Principal/ACL**: el principal (usuario/sesión) lo aporta el **llamador de confianza** (aplicación anfitriona autenticada) como parámetro de la API del registro; nunca se deduce de metadatos editables por el usuario ni del contenido del prompt (§8).

## 4. Separación de estado y reutilización honesta de `engine_state_copy`

Tres familias, serializadas por separado y referenciadas por el manifest: (a) **KV de atención** (bloques §2); (b) **estado recurrente** (DeltaNet/conv por capa no plena + carry MTP, `chat/engine.c:1197-1230`); (c) **estado del sampler** (RNG/seed, temperatura, posición, decisiones de muestreo relevantes — DOCX §5.2/§5.5). `engine_state_copy` se reutiliza **solo donde es verdad**: copia estados recurrentes + carry (`chat/engine.c:1207-1230`), no el KV de atención plena ni el estado del sampler; el rewind existente lo confirma: guarda el estado recurrente y reconstruye el KV releyendo los tokens desde `think_pos0` (`chat/main.c:575-583,674-677`). Este contrato no afirma que sea snapshot completo (addendum:30-33). El snapshot de sesión para P2-08 = refs a (a)+(b)+(c) + posición + identidad §3; sin exactitud bit a bit hasta demostrarla (DOCX §5.5).

## 5. Captura bajo lease de congelación; préstamo `kv_hi` honesto

- **Lease exclusivo en frontera de token**: toda captura (snapshot/evicción/free de bloques que una generación pueda usar) lo exige para **toda** la operación, en orden: (1) acquire exclusivo — desde ese momento ningún submit nuevo, ni mutación COW, ni append de tokens puede empezar; (2) verificar quiescencia (`gpu_pending == 0`); (3) pin de bloques + snapshot de modelo/sampler; (4) copiar; (5) release. Leer `gpu_pending` una vez sin lease **no basta**: `engine_run` solo se niega *mientras* `gpu_pending` está puesto (`chat/engine.c:1232-1236`); un submit posterior al chequeo invalidaría la copia. En esta etapa host el lease es disciplina del registro (mutex/flag host); su integración con el motor es etapa posterior.
- **`gpu_pending` no admite recuperación automática**: se limpia solo cuando `submit_wait` observa el label (`chat/engine.c:1093`); un submit negado tras armarse o un timeout lo dejan puesto (`chat/engine.h:202-207`) y entonces snapshot/evict/free se **niegan sin reintento automático**: la resolución exige el procedimiento explícito del dueño del motor (fuera de alcance de este contrato).
- **Préstamo `kv_hi` — comportamiento real**: `engine_kv_lend` (`chat/engine.c:611-616`) entrega `kv_hi` y baja `ctx_limit` a `lend_ctx`; `engine_kv_return` (`chat/engine.c:618`) **solo restaura `ctx_limit`: no invalida contenido automáticamente**. La rev. 1 afirmaba que los bloques prestados «quedan inválidos al volver»: falso. El contenido se vuelve obsoleto solo por escrituras solapadas reales: `s3g_load` escribe los pesos de S3Gen sobre `kv_hi` (`chat/voice_tts.inc:116-119`) y un contexto que crece más allá de `lend_ctx` lo sobrescribe (`chat/engine.c:1243-1245`, donde el motor ya notifica así: limpia `s3.loaded`). Los rangos solapados dependen del layout (`chat/engine.h:180-192`, `chat/voice_tts.inc:86-92`): sin TQ, `kv_hi` es la mitad alta del contexto (posiciones ≥ `lend_ctx`); con TQ 16K contiene las posiciones 8192..16383 y prestar acorta a 8K; con TQ 8K es memoria sobrante fuera del contexto. Además `kv_hi` puede retener pesos de S3Gen entre modos voz (`chat/voice_tts.inc:136-137`): **el contrato no afirma que contenga KV del LM cuantizado**.
- **Consecuencia — la devolución por sí sola no marca nada sucio**: `engine_kv_return` **no cambia ninguna validez** (ni limpia ni sucia); solo restaura `ctx_limit`. El registro lleva **rangos prestados trackeados** por `(tq, tq_split, lend_ctx, kv_split)`; la notificación de suciedad ocurre **en la escritura/reutilización solapada real**, nunca en la devolución: cuando una escritura posterior solapa un rango prestado retenido, el registro marca sucios exactamente los rangos solapados de la tabla de rangos; si la escritura **no puede demostrar** que evita un rango retenido, ese rango se invalida **de forma conservadora**; y no se libera ni se declara limpio ningún rango sin prueba — nada de liberación no verificada. Los solapamientos reales conocidos: `s3g_load` escribe los pesos de S3Gen sobre `kv_hi` (`chat/voice_tts.inc:116-120`) y un contexto que crece más allá de `lend_ctx` lo sobrescribe (`chat/engine.c:1243-1245`, donde el motor ya notifica así: limpia `s3.loaded`). Sin suposiciones sobre el contenido de `kv_hi` (puede retener pesos de S3Gen entre modos voz, `chat/voice_tts.inc:136-141`): el contrato no afirma que contenga KV del LM cuantizado. `engine_state_copy` = recurrente + carry solamente: sigue siendo correcto (§4).

## 6. Propiedad: pins de generación vivos + refs duraderas de snapshot

- Dos clases de refs por bloque en el registro: **pins vivos** (volátiles: generación en curso) y **refs duraderas** (cada manifest publicado fija todas las refs de sus bloques). **Etiquetado correcto**: un pin de **lectura** de generación es **compartible** — varias generaciones pueden leer a la vez el mismo bloque publicado/inmutable; la **exclusividad solo aplica a los bloques privados que una generación escribe**. Lo que protege al escritor no es el pin sino la **inmutabilidad + COW**: los bloques compartidos o publicados jamás se escriben in situ (más abajo). Una ref —viva o duradera— significa «en uso», **no es propiedad exclusiva automática**. Un bloque se libera solo cuando ambas clases llegan a 0 (patrón del plan LoRA: lo capturado queda congelado con refcount y se libera en `refs==0`, `chat/lora.h:78-85,107`).
- **Exclusivo/compartido**: bloque privado (cola de una generación) o COW compartido (prefijo). Tokens nuevos escriben bloques privados nuevos; **COW no elimina el coste incremental por token** (DOCX §5.4): una rama cuesta sus bloques exclusivos desde la bifurcación, medido, no constante.
- **COW con cola parcial** (sin definir en la rev. 1): si la bifurcación cae dentro de un bloque compartido (`pos_first ≤ f ≤ pos_last`), la rama obtiene copia privada de la porción utilizable [pos_first, f) con `valid_len' = f − pos_first` y `prefix_id` nuevo encadenado del padre (§3); la cola compartida [f, pos_last] no se arrastra. Los bloques compartidos o publicados **nunca se escriben in situ**.
- Evicción configurable por refs/LRU/coste (DOCX §5.3) solo sobre bloques sin pins vivos; los pinned sobreviven. Sin presupuestos fijados sin medir (§1).

## 7. Publicación y recuperación: manifests versionados inmutables + puntero atómico

La rev. 1 hacía del rename del manifest el punto de publicación y afirmaba «tras todo corte el manifest anterior queda válido e intacto y el nuevo queda INCOMPLETE»: **falso tras el borde swap-sin-COMMIT**. Esquema corregido:

- **Manifests inmutables y versionados**: `manifests/S-<seq>-<sha256>.json` — refs a bloques, identidad §3, sampler, posición, principal, manifest padre; se escribe una vez (fsync archivo + fsync dir) y jamás se reescribe.
- **Puntero `current`**: archivo pequeño cuyo contenido es el id del manifest vigente. Publicar = escribir `current.tmp` + fsync + **rename atómico sobre `current`** + fsync dir. **El rename del puntero es el punto de linealización**: antes, el vigente es el anterior; después, el nuevo.
- **Journal** (append-only, fsync por registro; cada registro: longitud + tipo BEGIN/COMMIT + manifest id + sha256 propio): registra bordes para la recuperación; **no es el mecanismo de publicación**.
- Orden para un snapshot S: `BEGIN{S}` → escribir/verificar cada bloque (digest al releer; solo verificados entran al manifest) → escribir manifest de S + fsync archivo+dir → **swap del puntero (linealización)** → `COMMIT{S}`.
- **Recuperación idempotente**: (1) leer `current` y verificar su manifest y refs; si falla → parar con error: **sin fallback silencioso ni mezcla de refs**; los manifests anteriores permanecen en disco, alcanzables solo por acción explícita del operador. (2) Reproducir el journal hasta el último registro íntegro (registro roto o truncado al final: no se reproduce ni es fatal; repetir el replay no cambia nada). (3) `BEGIN{S}` sin `COMMIT{S}`: si `current` ya apunta al manifest de S → el corte fue entre swap y COMMIT: **S está publicado y completo, se acepta** y se completa el journal; si no → S nunca llegó a `current`: rollback = no deshacer escrituras (bloques inmutables, `current` intacto); manifest y bloques de S quedan huérfanos. Un snapshot publicado-completo **jamás se reetiqueta incompleto**.
- **GC de huérfanos**: solo archivos sin refs desde ningún manifest alcanzable (`current` + ancestros retenidos), sin pins vivos y en quiescencia bajo lease (§5). Los ancestros y sus bloques siguen alcanzables hasta que la política los reclame; cada restauración usa exactamente las refs de **un** manifest.
- **Requisitos del backend FS** (declarados, no asumidos): (i) reemplazo atómico dentro de un directorio (rename sobre existente), (ii) fsync de contenido de archivo, (iii) fsync de entrada de directorio. **La durabilidad de la FS de PS4 o de Windows NO se afirma sin backend medido**: PR-07a3 implementa la abstracción con probe; el gate de PS4 (§10) exige probe medido antes de ejecutarse.
- La recuperación jamás libera buffers en vuelo: si `gpu_pending` sigue puesto al reanudar, se cumple §5 antes de cualquier free.

## 8. Namespaces con autorización (principal de llamador confiable)

Ruta/clave lógica: `principal / session / identity(§3)` — el `principal` **no se toma de metadatos editables** (rev. 1: «user») sino del llamador de confianza, parámetro autenticado de la API del registro; un principal no autenticado o inconsistente con la sesión → rechazo. El aislamiento es **de acceso, no cosmético**: recuperar, listar o borrar fuera del propio namespace requiere autorización explícita (5.6.7); ocultar en UI no cumple. Retención/borrado por principal (DOCX §5.2). Las pruebas (H2) usan casos de rechazo, no de ocultación, y verifican que un principal suplantado desde metadatos no obtiene bytes.

## 9. Matriz de pruebas host (portable, sin GPU real)

| # | Caso | Aserción | Etapa |
|---|---|---|---|
| H1 | Identidad obsoleta + forma manipulada | Bloque con cualquier componente §3 distinto (pesos, tokenizer, plantilla, RoPE íntegro, layout, formato KV, adaptador/plan) o cadena tokens/posiciones distinta → no servido. **Manipulación con checksums recalculados**: cabecera con `header_sha256`/`body_sha256` recomputados e `identity_sha256` copiado, pero `n_kv`/`head_dim`/`layer_kind`/`kv_format` incompatibles con el registro fiable → rechazada | a1 |
| H2 | Rechazo entre usuarios | Restaurar namespace ajeno o principal suplantado vía metadatos → error de autorización, sin lectura de bytes de datos | a2 |
| H3 | Corrupción/truncamiento | `body_sha256`/`header_sha256`/`body_len` inconsistente → rechazo; el snapshot vigente sigue válido | a1 |
| H4 | Desborde de campos y layout | `pos_first > pos_last`; `valid_len > span` (u64); `body_len ≠ esperado` según el descriptor del formato (denso, int8+escala, TQ4, recurrente/carry fp32); layout desconocido o sin descriptor verificado → fallo cerrado (la fórmula densa no lo salva); cap excedido; versión/dtype/formato desconocido; `flags ≠ 0` → rechazo | a1 |
| H5 | Presión/evicción | Presupuesto inyectado pequeño: evicción solo de bloques sin pins, sin corrupción ni deadlock; pinned sobreviven | a2 |
| H6 | Refcounts | pins vivos + refs duraderas: liberación única y tardía cuando ambas llegan a 0; doble free imposible | a2 |
| H7 | Corte en cada borde | Tras BEGIN; bloque parcial; manifest escrito sin swap; **tras swap sin COMMIT**; **falta COMMIT final**: o S publicado-verificado aceptado, o `current` = anterior intacto; nunca estado intermedio servido ni reetiquetado | a3 |
| H8 | Quiescencia/lease | `gpu_pending` análogo: snapshot/evict/free se niegan sin auto-reintento; el lease excluye submits/COW concurrentes durante la copia | a2 |
| H9 | Ciclo de publicación | Solo el swap del puntero promueve; replay idempotente; GC solo huérfanos sin refs ni pins y en quiescencia | a3 |
| H10 | Préstamo/devolución | `engine_kv_return` solo no cambia validez; la suciedad se notifica en la escritura/reutilización solapada real contra los rangos trackeados `(tq, tq_split, lend_ctx, kv_split)`; solapamiento no demostrable → invalidación conservadora; sin liberación no verificada; sin suposiciones sobre el contenido de `kv_hi` | a2 |

## 10. Gates de hardware (PS4, todos PENDING)

Restauración produce continuación válida con modelo/tokenizer/configuración/sampler documentados (5.6.1); bytes I/O reales y latencia de promoción/democión (5.6.5); hit-rate y tiempo total recuperación vs recomputación por escenario con umbral tras baseline (5.6.6); memoria pico (KV activo + transferencia + staging + fragmentación, DOCX §5.4); evicción bajo presión sin corrupción ni deadlock (5.6.3). **Prerrequisito: probe medido del backend FS de PS4 (§7)**: sin medir rename atómico y fsync de archivo+dir, no se afirma durabilidad ni se ejecuta el gate. Sin medición de presupuesto ni reparto RAM/GDDR: no se adoptan cifras.

## 11. Trazabilidad §5.6 y DoD 10 (todo PENDING)

| Criterio DOCX §5.6 | Evidencia prevista | Estado |
|---|---|---|
| 1 restauración válida (mismo modelo/tokenizer/config/sampler documentados) | Gate HW §10 + H7/H9 | PENDING |
| 2 invalidación automática | H1 + H4 | PENDING |
| 3 presión sin corrupción ni deadlock | H5/H6 + gate HW | PENDING |
| 4 corte/cancelación: anterior válido o nuevo incompleto | H7 (todos los bordes, incl. post-swap/pre-COMMIT y falta de COMMIT) | PENDING |
| 5 métricas (hit rate, bytes, latencias, restore, pico) | Gate HW §10 | PENDING |
| 6 recuperación < recomputación (umbral tras baseline) | Gate HW §10 | PENDING |
| 7 aislamiento por usuario | H2 | PENDING |

DoD 10: compilación+toolchain documentados y pruebas reproducibles junto al commit (cada etapa PR-07a*), benchmark antes/después en mismo hardware/modelo/prompt (gate §10), pruebas de errores/cancelación/presión/recuperación (§9), privacidad/aislamiento (H2), limitaciones documentadas (§0 y este contrato), sin regresiones bloqueantes. Cada ítem queda PENDING hasta su evidencia; **sin estimación de días ni aceptación anticipada**.

## 12. Etapas siguientes, pequeñas y revisables (el objetivo vigente ya autoriza el trabajo host)

- **PR-07a1** — parser/serializador de `KvBlockHeader` (offsets §2; cabecera intacta: 382 bytes), serializador/verificador del registro canónico de compatibilidad (§3: dominio `GVKB-COMPAT-1`, orden fijo, sin truncamientos) y validación overflow-safe con fallo cerrado. API esperada (host, sin FS/GPU/dependencias nuevas): `kv_compat_record_build/parse` (campos §3 en orden; produce/consume los bytes canónicos y su `identity_sha256`); `kv_block_header_parse/serialize` (offsets §2; `header_sha256` sobre [0,350)); `kv_block_validate(cabecera, body_len, registro_fiable) → aceptar | rechazar(motivo)`, con motivos distinguibles: esquema/offsets, checksum, cotejo con el registro (campos duplicados, incl. forma manipulada con checksums recalculados), identidad, cadena de prefijo, longitud por formato (denso, int8+escala, TQ4, recurrente/carry fp32; descriptor opaco: relaciones aritméticas declaradas chequeadas en u64, sin inventar formato físico), desborde, formato no soportado. Tests: H1/H3/H4 incl. la forma manipulada con checksums recalculados e identidad copiada. Sin FS, sin journal, sin registro de bloques.
- **PR-07a2** — registro de bloques: refs (pins vivos + duraderas, §6), COW con cola parcial, evicción, autorización por principal de llamador confiable (§8), callbacks de quiescencia/lease (§5), notificación de rangos sucios del préstamo (§5). Tests: H2/H5/H6/H8/H10.
- **PR-07a3** — journal + manifests versionados + puntero atómico + transacciones del backend FS + recuperación idempotente (§7). Tests: H7/H9.
- Después: **PR-07b** — integración real (L0/engine, GPU) y gates de rendimiento (§10).

Cada etapa sigue orientada a los criterios **COMPLETOS §5.6**; ninguna sustituye el éxito ni declara cumplido nada. El objetivo vigente del usuario ya autoriza el trabajo host: entre etapas host no se exige aprobación nueva del usuario; **Codex revisa y dirige** cada una. Sin ediciones de motor y sin código/tests en este PR (solo contrato); sin red/PS4/credenciales/enumerar-matar procesos/git/dependencias nuevas.

---

## Anexo A — Especificación byte-exacta del códec del registro de compatibilidad (PR-07a1.1)

Añadido por PR-07a1.1 (implementación del códec; GLM Starter implementa, Codex revisa). **No modifica §1–§12**: fija a nivel de byte lo que §3 deja a la implementación («cada campo prefijado por longitud (u32 LE + bytes)») y documenta los límites y supuestos de host. Implementación de referencia: `chat/kvcache.h` / `chat/kvcache.c`; vectores congelados: `tests/kvcache_test.c`, generados por `build/hardware-s058/kv-codec-a11/fixture_gen.py` (Python implementa el framing de forma independiente y el códec C debe reproducirlo byte a byte).

**Alcance a1.1: SOLO framing/build/parse/digest del registro de compatibilidad** (`kv_compat_record_build/parse`, dominio `GVKB-COMPAT-1`). No está aquí (etapas posteriores, no asumir): cabecera de bloque §2 (`kv_block_header_parse/serialize`) y `kv_block_validate` (a1.2 con descriptores tipados de fuente de confianza), cadena de prefijos §3 nivel 2, registro de bloques/refs/COW (a2), journal/manifests/puntero (a3), integración runtime/GPU (b). El objetivo completo §5.6 y H1–H4 siguen **PENDING**; este anexo no los cierra.

### A.1 Marco de dominio

`identity_sha256 = SHA-256("GVKB-COMPAT-1" || u64LE(L) || registro)`, con `L` = longitud del registro en bytes (u64 LE). El marco no se transmite: el registro es autodelimitante (A.2) y `L` es la longitud que el llamador pasa a parse; la cabecera de bloque (a1.2) referenciará el registro por este digest, no por re-cálculo desde sus propios campos.

### A.2 Estructura: campos planos en orden fijo, cada campo con prefijo u32 LE

El registro es la concatenación de los 9 ítems de §3 **aplanados en 16 + 3·n_layers campos en este orden exacto**; **cada campo** = `u32LE(n) || bytes`, incluidos los escalares de tamaño fijo (el prefijo es parte de la forma canónica: parse exige la longitud exacta). No hay grupos ni prefijos adicionales: el orden fijo + el conteo `n_layers` delimitan la lista de capas.

| # | campo | prefijo n | contenido |
|---|---|---|---|
| 1 | format_version | 2 | u16 LE = 1 |
| 2 | model_id | 1..128 | UTF-8 estricto, sin NUL |
| 3 | weights_sha256 | 32 | bytes crudos del digest |
| 4 | tokenizer_id | 1..128 | UTF-8 estricto, sin NUL |
| 5 | tokenizer_sha256 | 32 | |
| 6 | template_sha256 | 32 | |
| 7 | rope_theta | 8 | f64 IEEE-754 LE; normal estricto positivo |
| 8 | rope_kind | 1 | u8 (material de identidad; el códec no lo interpreta) |
| 9 | rope_scaling_sha256 | 32 | digest íntegro de TODOS los campos de scaling que el config defina |
| 10 | n_layers | 4 | u32 LE, 1..64 |
| 11 | full_mask | 8 | u64 LE; bit i = capa i de atención plena; bits ≥ n_layers = 0 |
| 12 | por capa i = 0..n_layers−1, exactamente n_layers ternas: | | |
| 12a | layer_index | 4 | u32 LE = i (igualdad estricta con la posición) |
| 12b | layer_kind | 1 | u8 (identidad; el códec no lo interpreta en a1.1) |
| 12c | layer_descriptor | 1..1024 | opaco en a1.1: bytes canónicos del descriptor de payload de su familia |
| 13 | runtime_descriptor | 1..1024 | opaco en a1.1: descriptor íntegro de la configuración runtime que afecta al KV |
| 14 | adapter_bin_sha256 | 32 | 0^32 = base sin adaptador |
| 15 | adapter_plan_sha256 | 32 | 0^32 = base sin adaptador |
| 16 | adapter_artifact_id | 0 ó 1..128 | UTF-8 estricto; vacío ⟺ ambos digests = 0^32 |
| 17 | adapter_plan_id | 0 ó 1..128 | ídem |

El parse exige: (a) cada prefijo de longitud legible dentro del resto (truncado → rechazo); (b) longitud exacta en los escalares de tamaño fijo (≠ → rechazo: no canónico); (c) los límites de A.4; (d) tras el campo 17, resto = 0 (bytes extra → rechazo). El parse valida el framing y la forma canónica COMPLETOS antes de aceptar el digest: `identity_sha256` solo se produce sobre un registro íntegro y canónico.

### A.3 Valores canónicos y rechazos cerrados (fallo cerrado, sin defaults)

- `format_version ≠ 1` → rechazo (versión desconocida; nunca se declara soporte implícito).
- ids crudos: UTF-8 estricto (RFC 3629: sin overlongs, sin sustitutos UTF-16, ≤ U+10FFFF), sin byte NUL, 1..128 bytes. Los cuatro ids (modelo, tokenizer, artefacto y plan del adaptador) son cadenas (puntero, longitud) acotadas; **nada se trata como NUL-terminado**. Un id binario opaco (no UTF-8) requeriría una extensión explícita del contrato: fuera de a1.1.
- `rope_theta`: patrón de bits f64 con signo 0 y exponente 1..0x7FE (normal estricto positivo). +0.0, −0.0, negativos, subnormales, NaN, ±Inf → rechazo. Justificación: el patrón de bits ES la identidad; los subnormales dependen de los modos FTZ/DAZ del host emisor y se excluyen para que la identidad no dependa del host.
- `full_mask`: bit i con i ≥ n_layers puesto → rechazo (la máscara no referencia capas inexistentes). En a1.1 el códec NO cruza `full_mask` contra los `layer_kind` (no interpreta kinds); ese cotejo tipado es de a1.2.
- capas: `layer_index` estrictamente = posición (0,1,2,…): duplicado, desorden, faltante o extra → rechazo; exactamente n_layers ternas.
- descriptores de capa y runtime: no vacíos, ≤ 1024 bytes. En a1.1 son **opacos**: el códec solo enmarca y digiere; NO prueba layout GPU, semántica ni soporte TQ, y no sustituye ningún formato por otro (nada de fp16-solo ni declarar TQ sin descriptor). **Validez del códec ≠ configuración autenticada**: el descriptor lo emite el proveedor de confianza, que conserva la responsabilidad de su contenido.
- adaptador: coherencia cerrada — (bin = 0^32) ⟺ (plan = 0^32) ⟺ (ambos ids vacíos); mezclas → rechazo. Sin reetiquetado base/adaptado: el registro se sirve solo bajo su identidad exacta.
- build: valida TODOS los campos y calcula el tamaño exacto antes de escribir el primer byte; capacidad insuficiente → rechazo **sin escritura parcial ni salida aceptada**. Ningún campo es opcional-implícito: no hay defaults para identidad desconocida.

### A.4 Límites fijos (aritmética chequeada en u64/usize, sin envolvimiento)

| límite | valor |
|---|---|
| KV_COMPAT_MAX_ID | 128 bytes |
| KV_COMPAT_MAX_DESCRIPTOR | 1024 bytes (capa y runtime) |
| KV_COMPAT_MAX_LAYERS | 64 (full_mask es u64: bit i = capa i) |
| KV_COMPAT_MAX_RECORD | 68439 bytes = 6 + 2·(4+128+4+32) + (4+32) + (4+8) + (4+1) + (4+32) + (4+4) + (4+8) + 64·(17+1024) + (4+1024) + 2·(4+32) + 2·(4+128) |

Todas las sumas de tamaños se acumulan en u64 contra estos topes; un prefijo de longitud leído (u32) se coteja contra el resto del buffer antes de avanzar (un prefijo enorme no produce lectura fuera de límites: → truncado). `record_len > KV_COMPAT_MAX_RECORD` → rechazo sin leer ningún byte.

### A.5 Vista no validada y supuestos de host

- El resultado de parse es una **vista préstamo** (spans puntero+longitud sobre el buffer del llamador; los digests y escalares se copian): válida mientras ese buffer no cambie o se libere; sin asignación, sin copia de los bytes apuntados, sin volcado de structs. `runtime_use_approved = 0` SIEMPRE en a1.1: la vista no aprueba uso en runtime y no es una declaración de compatibilidad; solo prueba forma canónica del framing. El uso en runtime exige a1.2 (descriptores tipados de fuente de confianza).
- Supuestos de host documentados: doubles IEEE-754 binary64 (acceso a bits vía union; el valor u64 del patrón de bits es independiente del orden de bytes en memoria); serialización LE por desplazamientos explícitos (sin dependencia del endian del host); `size_t` cubre cualquier u32; sin aritmética de floats en la identidad (solo bits).
- Vectores congelados (fixture A con adaptador, 459 bytes, `identity = daf96b7e…684a6`; fixture B base, 421 bytes, `identity = 894c2295…35e6b`): los bytes completos viven en `tests/kvcache_test.c`; material del fixture en `fixture_gen.py`. Cualquier cambio de framing exige regenerarlos y nueva revisión.
