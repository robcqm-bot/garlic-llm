# Continuidad s120 — Auditoría externa (Claude Opus): sanitizers en Linux, fuzzing de parsers, CI reparado

Fecha: 2026-11-29/30
Commit base: `b397dab` (`main`). **Cambios sin commitear**: esta sesión no tuvo shell en la máquina del
propietario; los archivos se escribieron directo en el árbol de trabajo. Commit pendiente (ver §Commit).

## Resumen (Medido salvo donde se indica)

- La suite de host **nunca había corrido con ASan/UBSan**: `tests/run.py` los apaga en Windows (zig cc no los
  tiene) y el CI de GitHub (Ubuntu, que sí los activa) no se ha ejecutado. Corrida en Linux (Ubuntu 24.04, gcc 13 y
  clang 18, ASan+UBSan), réplica del runner `ubuntu-latest`: **7 checks rojos** en el árbol `b397dab`.
- Fuzzing (libFuzzer+ASan+UBSan) de los 11 parsers que leen bytes no confiables: **~80 M ejecuciones**,
  **1 defecto real** (WORM).
- Estado final, mismo entorno: **103/103 PASS, 2 SKIP explícitos** (prerrequisito ausente, nunca reportado PASS);
  51/51 tests C limpios bajo ASan+UBSan con gcc **y** clang.

## Hallazgos

| ID | Prio | Estado | Hallazgo | Evidencia |
|---|---|---|---|---|
| S120-01 | P1 (proceso) | fixed | El CI de Linux nunca pudo pasar: 7 rojos (`lora_test` y `engine_gpu_pending_test` por LeakSanitizer; `jaguar_microbench_test` no compila con `-std=c99` en glibc; `coding_real_test`/`coding_battery` exigen `zig.exe`; `knowledge_rag_test`/`rag_structure_test` importan `fitz` sin instalarlo) | `tests/run.py`, `.github/workflows/tests.yml` |
| S120-02 | P2 (seguridad) | fixed + regresión | `worm_deserialize` valida el identificador **antes** de comprobar que cabe: lectura fuera del búfer de hasta 47 B (principal) / 31 B (kind). Alcanzable: `POST /v1/audit/worm {"action":"reload"}` lee `/data/...`, que el FTP de GoldHEN deja escribir sin autenticación | `chat/worm_archive.c:420,429` (antes); hallado por fuzz `T_WORM` |
| S120-03 | P2 (test) | fixed | `jaguar_microbench_test` hace `free(data)` justo después de `tok_load`, pero el tokenizer guarda punteros a ese búfer (`tokenizer.h`: "data stays alive while used") → use-after-free. En Windows pasa por suerte; en Linux = SEGV | `tests/jaguar_microbench_test.c:65,81` (antes) |
| S120-04 | P3 (test) | fixed | El tokenizer sintético de respaldo nunca cargó: `p[4] = (uint8_t)260` escribe 4. Y sus merges producían `'x'` en vez de la concatenación | mismo archivo |
| S120-05 | P3 (robustez) | fixed | `tok_load` aceptaba merges cuyo resultado no es la concatenación de sus mitades; con eso `bpe_long` entra en **bucle infinito**. El asset real es confiable, pero el costo del chequeo es una pasada al cargar | `chat/tokenizer.c` (nuevo bloque tras el byte-map). **Verificado contra el `tokenizer.bin` real: carga OK (248070 vocab / 247587 merges)** |

### Lo que se revisó y no dio hallazgo

Fuzz de 240 s por objetivo, sin fallos: `api_http_parse`+`api_auth_ok`+`api_key_parse` (1.45 M ejec.),
`api_chat_parse`+`api_message`+`api_tool_type_supported` (1.94 M), `api_extract_tool_calls`+
`api_json_completion_tools` (1.31 M), `json_parse`+`json_str_sb` (3.45 M), `lora_manifest_parse` (2.62 M),
`expert_catalog_load_json` (5.37 M), `fw_load`+`fw_redact` (5.75 M), `tok_load`+`tok_encode` (19.1 M),
`kv_manifest_parse`+`kv_journal_record_decode` (10.8 M), `mem_deserialize` (2.88 M). Los hallazgos API-01/03/05
de la auditoría de 1.41 siguen corregidos en HEAD (`api_ids_put`/`api_ids_text`, `content.oom → -2`, `ci_eq`).
Advertencias `-Wall -Wextra -Wshadow -Wformat=2` del núcleo portable: 5, todas benignas (sin cambios).

## Cambios (7 archivos)

- `chat/worm_archive.c` — límites antes que contenido (S120-02).
- `chat/tokenizer.c` — validación de merges en `tok_load` (S120-05).
- `tests/worm_archive_test.c` — `test_truncated_identifier`: búfer heap de tamaño exacto; **falla con ASan en el
  código viejo, pasa con el nuevo** (Medido ambos).
- `tests/jaguar_microbench_test.c` — dueño explícito del búfer, fixture sintético correcto, `-std=c11`.
- `tests/run.py` — `jaguar` en c11; `NO_LEAK_CHECK` para los 2 tests que retienen memoria a propósito (ASan/UBSan
  siguen activos); `PREREQS` → **SKIP con motivo** (no PASS) si falta `zig.exe` o `fitz`; `ENVIRON` importado
  aparte porque `api_soak_test` sustituye `run.os` por un stub.
- `.github/workflows/tests.yml` — `setup-python 3.12` + `pip install numpy pymupdf`, timeout 20 min. **No escrito**: el
  puente remoto protege `.github/`. Aplicar a mano: `git apply --include=.github/* ..\s120-auditoria.patch`.
- `tests/fuzz/fuzz_parsers.c` (nuevo) — los 11 arneses; receta de compilación en la cabecera.

Finales de línea CRLF preservados. Parche unificado completo: `s120-auditoria.patch` (entregado junto a este doc).

## Commit (pendiente del propietario)

```
cd G:\Dev\Projects\GarlicLLM\garlic-llm
python tests/run.py
git apply --include=.github/* ..\s120-auditoria.patch
git add chat/worm_archive.c chat/tokenizer.c tests/worm_archive_test.c tests/jaguar_microbench_test.c tests/run.py .github/workflows/tests.yml tests/fuzz/fuzz_parsers.c todo+s120.md
git commit -m "s120: audit fixes (WORM bounds, tok_load merge check, jaguar UAF), Linux CI green, parser fuzz harness"
```

Esperado en Windows: todo PASS como antes (los SKIP solo aparecen sin `zig.exe`/`fitz`). Luego `git push` para que
el CI corra por primera vez — debe salir verde (Calculado: réplica local del runner).

## Riesgos operativos (solo el propietario los cierra)

1. **Rotar la clave OpenAI** — pendiente desde s003 (2026-11-17) según `CONTINUA_AQUI.md`. No la leí.
2. **FTP de GoldHEN anónimo = la API key no protege nada mientras esté encendido**: cualquiera en la LAN lee
   `/data/garlic_api_key.txt` y escribe en `/data` (LoRA, catálogo de expertos, WORM, RAG). Apagar el FTP salvo
   durante despliegues.
3. **Keystore de garlic-chat** (`garlic-chat-buildenv\keystore\`): si se pierde, no hay actualizaciones con la misma
   firma. Respaldo cifrado fuera del USB.

## Limpieza recomendada (no ejecutada: sin shell en tu equipo, no muevo ni borro nada)

| Qué | Acción sugerida |
|---|---|
| 119 `todo+sNNN.md` en la raíz del repo | `git mv` a `docs/sesiones/` (la raíz queda legible; nada se pierde) |
| `garlic-chat-buildenv\garlic-chat-*-s001..s005.apk` (~130 MB) | borrar; conservar `s006` (misma firma) |
| `auditoria_api\{copia,snap,duplicados,parcheado}`, `auditoria_pr04..06`, `auditoria_integracion` | comprimir a `archivo\auditorias-2026-11.zip` |
| `build-tmp-s119\` | borrar (temporales de sesión) |
| `CONTINUA_AQUI.md` | **desactualizado** (dice s003 / PR-04 pendiente): la próxima instancia que lo lea arranca con contexto falso. Reescribir apuntando a `todo+s120.md` o archivarlo |

## Pendiente (en orden)

1. Propietario: correr la suite, commitear (§Commit), push → primer CI verde.
2. Propietario: riesgos 1-3.
3. Los pendientes de s119 siguen vigentes (prueba diferencial del mouse; sideload garlic-chat s006).
4. Siguiente auditoría útil: fuzz de `drag_open` (packs RAG desde `/data`), `api_transport_read` con E/S simulada
   y `sidecar_handle`; correr `tests/fuzz` en CI nocturno con `-max_total_time=600`.
