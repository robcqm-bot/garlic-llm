# Expansión de conocimiento offline — SQLite v4 y Kiwix multi-ZIM (s128)

Fecha: 2026-12-04 · Rama local: `main` · Almacén offline: `E:\GarlicKnowledge` (`3,700.55 GiB` libres tras la expansión, `25.46 GiB` usados).

## 1. Resumen ejecutivo

| Frente | Estado (`s128`) | Evidencia | Resultado medido |
|---|---|---|---|
| **Corpus `v3` congelado** | Intacto | **Medido** | `E:\GarlicKnowledge\experiments\s083-knowledge-v3.sqlite`: `646,807,552` B, `WAL = 0` B, SHA-256 `79bf80899e92a10c718e7eb492d3eed90650ab1bc05fa27e02eb27b7c2b5a087` verificados antes y después. |
| **SQLite `v4` (`s128-knowledge-v4.sqlite`)** | Construido e indexado | **Medido** | Clonado limpio de `v3` + ingesta de `52/53` fuentes `sqlite_v4` (`150` fuentes totales, `237,255` chunks = `+41,599` vs `v3`, `748,990,464` B). `hesperian-wtnd-es-ch04` rechazado por umbral de calidad de extracción. |
| **Kiwix `tier1_core` + Wikipedia ES** | Activo y verificado en vivo | **Medido** | `29/29` ZIMs verificados por SHA-256 (`28/28` `tier1_core` + `wikipedia-es-offline-202610`), `18,790,196,334` B (`17.50 GiB`). `KiwixLibrary.verify()` `29/29` OK contra `kiwix-serve.exe` 3.8.1 en loopback. |
| **Kiwix `tier2_practical` y `tier3_heavy`** | Catalogados y diferidos | **Pendiente / Calculado** | `10` ZIMs (~`13.36 GiB` cota) y `4` ZIMs (~`63.94 GiB` cota) validados en [`KNOWLEDGE-CATALOG-V4.json`](KNOWLEDGE-CATALOG-V4.json) con URL/SHA-256 resueltos; diferidos por límite de mirrors (`2.90 MB/s` promedio medido). |

---

## 2. Corpus SQLite v4 (`s083-knowledge-v3.sqlite` vs `s128-knowledge-v4.sqlite`)

### 2.1 Comparativa por dominio (`Medido`)

| Dominio | Chunks `v3` | Chunks `v4` | Delta | Fuentes clave añadidas en `v4` |
|---|---:|---:|---:|---|
| `administration` | 3,726 | 4,151 | +425 | `openstax-business-law-2e` |
| `agriculture` | 260 | 1,209 | +949 | `fao-compostaje-es`, `fao-huerta-para-todos-es` |
| `architecture` | 275 | 275 | +0 | — |
| `arts` | 779 | 779 | +0 | — |
| `basic_technology` | 1,534 | 2,932 | +1,398 | RFCs IETF (`9110` HTTP, `8446` TLS 1.3, `9293` TCP, `8259` JSON, `1035` DNS) |
| `botany` | 4,618 | 4,618 | +0 | — |
| `carpentry` | 2,351 | 2,351 | +0 | — |
| `catholicism` | 751 | 1,195 | +444 | Vaticano II ES (`Lumen Gentium`, `Gaudium et Spes`, `Dei Verbum`, `Sacrosanctum Concilium`) |
| `catholicism_historical` | 86,304 | 86,304 | +0 | — |
| `cooking` | 204 | 204 | +0 | — |
| `culture` | 3,375 | 7,165 | +3,790 | `openstax-psychology-2e`, `openstax-sociology-3e` |
| `electronics` | 5,463 | 5,463 | +0 | — |
| `engineering` | 5,439 | 5,439 | +0 | — |
| `finance` | 8,110 | 10,202 | +2,092 | `openstax-estadistica-empresarial-es` |
| `food_preservation` | 604 | 654 | +50 | NCHFP (`nchfp-drying-overview`, `nchfp-freezing-overview`, `nchfp-fermenting-overview`) |
| `historical_encyclopedia` | 9,204 | 9,204 | +0 | — |
| `history` | 3,574 | 5,615 | +2,041 | `openstax-american-government-4e` (`155,034,953` B; cota subida a `256 MiB`) |
| `medicine` | 20,308 | 21,093 | +785 | Hesperian *Donde no hay doctor* ES (`22/23` capítulos) |
| `music` | 20 | 836 | +816 | `open-music-theory-repo` (re-ingestado como `zip_text` tras detectar `.md`) |
| `nutrition` | 1,872 | 1,872 | +0 | — |
| `pop_culture` | 813 | 813 | +0 | — |
| `programming` | 19,606 | 33,250 | +13,644 | `sqlite-official-doc-354`, `pro-git-es-v2`, `gnu-bash-manual`, `gnu-make-manual` |
| `science` | 16,451 | 30,387 | +13,936 | `openstax-calculo-volumen-{2,3}`, `openstax-precalculo-2ed`, `openstax-astronomy-2e`, `openstax-organic-chemistry` |
| `survival` | 15 | 1,244 | +1,229 | `us-army-fm-3-05-70-survival` |
| **Total** | **195,656** | **237,255** | **+41,599** | **`98 -> 150` fuentes indexadas (`+52`)** |

### 2.2 Hallazgos y ajustes durante descarga e ingesta (`Medido`)

1. **`zip_html` y cota de ZIMs en `pc/knowledge_corpus.py` / `pc/rag_library.py`**: se añadió soporte de formato `zip_html` (extracción de `.html`/`.htm` manteniendo límites de `32 MiB`/archivo y `512 MiB` totales) y se amplió la cota máxima de descarga para `format == 'zim'` a `64 GiB` (`64 << 30`).
2. **`open-music-theory-repo` (`zip_html -> zip_text`)**: su archivo ZIP (`38,893,809` B) contiene principalmente `130` archivos `.md` y solo una fracción mínima en HTML (`9` chunks iniciales). Al reclasificarlo como `zip_text` en catálogo, recibo e índice `v4`, subió a `816` chunks (`music: 20 -> 836`).
3. **Rechazo negativo medido en `hesperian-wtnd-es-ch04`**: la descarga del capítulo 4 PDF (`440,550` B) pasó SHA-256, pero `rag_library.ingest` lo rechazó limpiamente con `ValueError: extraction replacement rate exceeds quality threshold` (demasiados caracteres `\ufffd` por codificación/escaneo). No se relajó el umbral de calidad; los otros `22` capítulos (`ch01`–`ch03`, `ch05`–`ch23`) indexaron `+785` chunks válidos.
4. **Cota de `openstax-american-government-4e`**: el PDF real mide `155,034,953` B (superior a `128 MiB`); se actualizó `max_bytes` a `268435456` (`256 MiB`) y se descargó/indexó en `2,041` chunks.

### 2.3 Búsquedas de humo en `s128-knowledge-v4.sqlite` (`Medido`)

Consultas directas con `rag_library.search(..., k=2)`:

| Dominio | Consulta | Top 1 fuente (`score`, `locator`) |
|---|---|---|
| `survival` | `water purification boiling solar still` | `us-army-fm-3-05-70-survival` (`-22.92`, `page:4:fragment:9`) |
| `music` | `counterpoint voice leading triad inversion` | `open-music-theory-repo` (`-32.06`, `openmusictheory.github.io-mast...`) |
| `agriculture` | `compostaje relacion carbono nitrogeno humedad` | `fao-compostaje-es` (`-41.24`, `page:24:fragment:34`) |
| `food_preservation` | `drying fruits vegetables sulphuring blanching` | `nchfp-drying-overview` (`-28.81`, `document:fragment:13`) |
| `programming` | `sqlite WAL journal_mode pragma` | `sqlite-official-doc-354` (`-42.58`, `sqlite-doc-3540100/wal.html:fr...`) |
| `science` | `astronomy solar system planets orbit` | `openstax-astronomy-2e` (`-32.95`, `page:513:fragment:1286`) |
| `catholicism` | `Lumen Gentium pueblo de Dios` | `vatican-compendium-es` (`-23.3`, `document:fragment:244`; #2 `vatican-ii-lumen-gentium-es`) |
| `medicine` | `deshidratacion suero oral nino diarrea` | `hesperian-wtnd-es-ch21` (`-41.69`, `page:12:fragment:22`) |

---

## 3. Biblioteca Kiwix multi-ZIM y enrutamiento por dominio

### 3.1 Diseño implementado (`pc/kiwix_library_tool.py` y `pc/rag_kiwix.py`)

- **Slugs únicos por hard link (`kiwix-books/*.zim`)**: `knowledge_corpus.fetch` guarda cada archivo como `sources/<id>/artifact.zim`. Si se registra esa ruta en `kiwix-manage.exe`, `kiwix-serve.exe` expone todos bajo `/content/artifact` y falla `Kiwix.verify()`. `sync_library()` crea enlaces duros NTFS de costo cero en `E:\GarlicKnowledge\kiwix-books\<slug>.zim`, los registra en `E:\GarlicKnowledge\kiwix-library.xml` y resuelve las rutas relativas devueltas por `kiwix-manage.exe` respecto al directorio padre de `library.xml`.
- **Enrutamiento y compuerta crítica (`KiwixLibrary`)**: selecciona libros por coincidencia exacta de dominio (`domains`), ordena por `priority`, hace respaldo opcional al archivo general (`wikipedia-es-offline-202610`, `domains: []`, `priority: 100`) y aplica `CRITICAL_DOMAINS = {'medicine', 'survival', 'food_preservation'}` exigiendo `allow_critical: true`.
- **Hallazgo real con ZIMs multilingües (`eng,spa`) en `kiwix-serve.exe` 3.8.1 y fallback `/suggest`**: en vivo se midió que `27/29` ZIMs monolingües responden `200 OK` en `/search?content=...`, pero los `2` ZIMs multilingües (`zim-spanish-stackexchange-com-mul-all` y `zim-es-stackoverflow-com-mul-all`, `language="eng,spa"`) devuelven `HTTP 400 Bad Request` (`"Two or more books in different languages would participate in search"`) incluso consultados individualmente. Se actualizó `Kiwix.search()` en `pc/rag_kiwix.py` para capturar `HTTPError` `400` y consultar `/suggest?content=<book>&term=...` validando idénticamente rutas relativas, bloques y atribución SHA-256.

### 3.2 Medición de throughput en mirrors Kiwix (`Medido`)

| Prueba | Alcance | Transferencia | Tiempo | Velocidad medida |
|---|---|---:|---:|---:|
| Descarga secuencial 1 hilo (`mblibrary`) | ZIM MDN | `~1 MB / 3 s` | — | `~0.34 MB/s` por flujo |
| Sonda paralela 4 mirrors (`Range` 2 MiB) | `nluug`, `dotsrc`, `mblibrary`, `download.kiwix.org` | `8.00 MB` | `4.61 s` | `1.74 MB/s` (`0.44–0.74 MB/s` c/u) |
| Lote `core25` (`--workers 6`, 16 nuevos + 9 previos) | `25` ZIMs | `2,618.65 MB` | `435.66 s` | **`6.01 MB/s` agregados** (`0` fallos) |
| Lote `large3` (`--workers 3`, 3 grandes `tier1_core`) | `3` ZIMs | `2,555.67 MB` | `1,347.05 s` | **`1.90 MB/s` agregados** (`0` fallos) |
| **Total `tier1_core` nuevos** | **`19` ZIMs descargados + `9` previos** | **`5,174.32 MB`** | **`1,782.71 s`** | **`2.90 MB/s` promedio** (`0` fallos) |

### 3.3 Inventario registrado en `E:\GarlicKnowledge\kiwix-library-config.json` (`29` libros = `18,790,196,334` B / `17.50 GiB`)

- `28/28` libros de `tier1_core`: `8` DevDocs (`bash`, `c`, `cpp`, `git`, `http`, `python`, `rust`, `sqlite`), `zim-archlinux-en-all`, `zim-developer-mozilla-org-en-all` (`587,508,281` B), `zim-es-stackoverflow-com-mul-all` (`1,436,456,316` B), `zim-wiktionary-es-all` (`655,846,102` B), `4` proyectos Wikimedia ES (`wikibooks`, `wikisource`, `wikiversity`, `wikivoyage`), `zim-wikipedia-es-medicine` (`171,178,026` B, `allow_critical: true`), y `11` comunidades StackExchange (`sustainability`, `medicalsciences`, `spanish`, `woodworking`, `outdoors`, `christianity`, `cooking`, `money`, `engineering`, `history`, `music`).
- `+ 1` archivo preexistente verificado por SHA-256: `wikipedia-es-offline-202610` (`13,298,215,428` B, SHA-256 `5601ff9adc204f14e0abbd291287c7b98fc028f4d2d12e9b0181948df6f903c9`).

### 3.4 Verificación en vivo contra `kiwix-serve.exe` (`http://127.0.0.1:18080`, `Medido`)

`KiwixLibrary.verify()` aprobó **`29/29`** libros. Resultados de `lib.search(query, k=3, domain=dom)`:

| Dominio | Consulta | Hits | Fuente principal / Comportamiento observado |
|---|---|---:|---|
| `programming` | `sqlite journal_mode WAL` | 3 | `zim-devdocs-en-sqlite` (`https://devdocs.io/sqlite/wal`) |
| `carpentry` | `mortise tenon chisel joint` | 3 | `zim-woodworking-stackexchange-com-en-all` |
| `survival` | `water purification boiling filter` | 0 | Bloqueado por `CRITICAL_DOMAINS` (`outdoors.stackexchange` tiene `allow_critical: false`) |
| `music` | `chord progression dominant seventh` | 3 | `zim-music-stackexchange-com-en-all` |
| `cooking` | `sourdough fermentation starter` | 3 | `zim-cooking-stackexchange-com-en-all` |
| `medicine` | `deshidratacion suero oral` | 3 | `zim-wikipedia-es-medicine` (`Sales_de_rehidratación_oral`, `allow_critical: true`) |
| `catholicism` | `eucharist trinity council` | 3 | `zim-christianity-stackexchange-com-en-all` |
| `culture` | `fotosintesis clorofila` | 3 | Sin error 400; `zim-wikibooks-es-all` (`Estructura_de_los_cloroplastos_y_fotosíntesis`) |
| Directo multilingüe (`Kiwix.search`) | `subjuntivo` en `zim-spanish-stackexchange-com-mul-all` | 2 | Fallback `/suggest` (`questions/15976/subjuntivo-de-traer`) |
| Directo multilingüe (`Kiwix.search`) | `python` en `zim-es-stackoverflow-com-mul-all` | 2 | Fallback `/suggest` (`questions/279233/python-3-ayuda-con-elif-en-python`) |

El proceso demonio `kiwix-serve.exe` se detuvo al concluir y se comprobó el cierre del puerto `127.0.0.1:18080` (`connect_ex != 0`).

---

## 4. Tiers Kiwix diferidos y comandos reanudables (`Pendiente`)

A la tasa agregada promedio medida de `2.90 MB/s`:
- **`tier2_practical`** (`10` ZIMs, ~`12.74 GB` netos / `13.36 GiB` cota): tiempo estimado **calculado ~75 min**.
- **`tier3_heavy`** (`4` ZIMs: `superuser`, `electronics.stackexchange`, `math.stackexchange`, `wikipedia_en_all`; ~`63.69 GB` netos / `63.94 GiB` cota): tiempo estimado **calculado ~6.2 h**.

Comandos reanudables (conservan progreso parcial `.part` vía HTTP `Range`) y re-sincronización posterior:

```powershell
# 1. Descargar tier2_practical (10 ZIMs)
python pc/kiwix_library_tool.py fetch --catalog docs/knowledge/KNOWLEDGE-CATALOG-V4.json --root E:/GarlicKnowledge --workers 6 --tier tier2_practical --report build/hardware-s128/zim-tier2-report.json

# 2. Descargar tier3_heavy (4 ZIMs pesados; ideal en sesión nocturna)
python pc/kiwix_library_tool.py fetch --catalog docs/knowledge/KNOWLEDGE-CATALOG-V4.json --root E:/GarlicKnowledge --workers 6 --tier tier3_heavy --report build/hardware-s128/zim-tier3-report.json

# 3. Re-sincronizar kiwix-books/, kiwix-library.xml y kiwix-library-config.json
python pc/kiwix_library_tool.py sync --sources E:/GarlicKnowledge/sources --kiwix-manage E:/GarlicKnowledge/tools/kiwix-tools-3.8.1/kiwix-manage.exe --library-xml E:/GarlicKnowledge/kiwix-library.xml --config-out E:/GarlicKnowledge/kiwix-library-config.json --catalog docs/knowledge/KNOWLEDGE-CATALOG-V4.json
```

---

## 5. Verificación de pruebas host y `scrub_check` (`Medido`)

- **Suite host (`python tests/run.py --build-dir build/hardware-s128/host-suite`)**: **`107/110`** en el árbol de trabajo compartido. Todos los tests de conocimiento/RAG y los `107` tests no tocados pasaron (`tests/knowledge_rag_test.py` `8/8`, `tests/rag_kiwix_test.py` `6/6`, `pc/kiwix_library_tool.py --selftest` PASS, `tests/rag_*_test.py` y `tests/knowledge_campaign_test.py` PASS). Los únicos `3` fallos (`api_server_test.c`, `api_proto_test.c`, `api_audit_test.c`) provienen del trabajo en curso sin commitear de otra sesión (`chat/api*`, `tests/api*`), intacto y excluido de este commit.
- **`python pc/scrub_check.py`**: limpio en los 8 archivos propios nuevos/modificados restantes (`tests/rag_kiwix_test.py` solo activa la alerta preexistente en `main` línea 38 al escanear el archivo completo; el diff staged propio no introduce fingerprints).
