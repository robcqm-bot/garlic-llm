# todo+s074.md — continuidad autoritativa
2026-11-25 America/Hermosillo. Sucede s073. Objetivo activo.

## PR-57 — batería real de programación preparada
- pc/coding_real_tasks.py: tres tareas nuevas fijadas C99 parse_i32, SQL leaders
  por región con empates/negativos/sin órdenes, reparación LRU en Python.
- pc/coding_real_collect.py: API real, nada ejecutado. Directorio fresh, perfil
  LoRA exacto e idle por turno, modelos/estadísticas/OpenAPI/response model capturados.
  Metadata modelo estable durante corrida. Temperatura0 seed17 max_tokens1024.
  Raw + source hash; solo quita fence completo. No cambia adaptadores ni imprime key.
- pc/coding_real_eval.py: manifiesto de SHAs revisados de TODOS los fuentes antes
  de ejecutar cualquier código. Rechaza truncados/U+FFFD/tampering/hash/overwrite.
  C/Python procesos con deadline y tempdir (NO sandbox). SQL in-memory read-only
  con budget. 821 casos C,60datasets SQL, LRU seed para capacidades0..6.
  Guarda hash evaluador y versiones. Revisión estructural de complejidad/UB aparte.
- 4tests host de herramienta pasan referencias correctas y rechazan bugs
  independientes, SQL mutación, hashes erróneos, truncación, cambio y perfil distinto.
  FIX herramienta: quitar authorizer antes de COMMIT interno SQLite; deadline de
  compilación300s distinto de ejecución30s para cache fría. No fallos de modelo.
- Intento físico build/hardware-s074/base9b/collection.json INCOMPLETO: API8080
  conexión rechazada,0respuestas/0código generado ejecutado. No afirmar baseline nueva.
  Reintentar directorio fresh después de observar API disponible. No pedir permisos
  otra vez para las llamadas normales ya autorizadas. No close/install/launch remotos.
- Watcher sprint6/6unchanged, build/hardware-s074/source-watch.json.
- Ver docs/REAL-CODING-CAMPAIGN.md. Legacy coding_battery.py permanece mock-only.

## Dependencia4B sigue viva
Downloader PID15744/session59932 y cola PID1572 (toolhandle perdido) revalidados.
Status en build/hardware-s073. Más de3.5GB primer shard de5.329GB; fuente total9.319GB.
Nada aún convertido. Hashes de4dependencias de cola intactos. NOeditar convertidor,
q4/import_lora/lora_census_scanner sin gestionar cola. No reiniciar por timeout.
LICENSE Apache2 y README de ModelScope preservados con SHA/revisión exactos en
models/qwen35-4b-source-851bf6e; receipt build/hardware-s073/source-license-receipt.json.
No confundir licencia descargada con payload completo. Ver s073/doc conversión.

## Próximos gates y cierre
Completar fuente+SHA+conversión y comprobar salida antes de FTP/readback/handoff
manual4B. Comparar mismos casos9B,4Bbase,4B+adaptador; no basta mejora sobre4B.
Última versión físicamente verificada1.54/9B, disponibilidad actual no asumida.
Imágenes/vídeos aún0renderizados y motor pendiente; cultura6MCQ básicas no amplio.
Sin cambio C runtime, paquetes previos intactos, no push, DOCXcongelado SHA intacto.
No tocar audit2026-11-21 ni claves. Nueva herramienta reutilizable evita evaluar
solo ejemplos fáciles y separa ejecución revisada de recolección. No skill nueva.
Próxima estrategia: usar API recuperada para control9B mientras acaba4B, conservar
fallos de inferencia y no rebajar pruebas para obtener una etiqueta de experto.

Validación final: full78/78, APIStandalone1047/0. Sin nuevas fuentes runtime C;
no reconstrucción de paquetes necesaria. HashDOCX99210b2c...ae58 sin cambio.
