# todo+s055.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s054. Privado.

## C. Completado
Validación host de adaptador PEFT real contra fingerprint real de 1.45/HEAD
b4fa016. Propietario no identifica adaptador propio. Búsqueda acotada sin candidato
Qwen local; descargado PEFT público original manifesta/scientific-chart-qa-lora-
qwen3.5-9b, revision 053d68f4080a2473d169dba86e58bfc4f5a79370 (15.7MB),
config base oficial fijado a c202236235762e1c871ad0ccb60c8ee5ba337b9a.
Sin nuevas dependencias/credenciales/código remoto. Originales conservados en build.
Resultado: RECHAZADO, no par importado. Documentación detallada y receipt pequeño
en docs/PEFT-REAL-VALIDATION-1.45.md y docs/validation/peft-real-1.45.json.

## D. Evidencia y límites
Medido: hash completo pesos locales 4641752088bytes coincide manifest,
3c06c19a93a00648c8032fa751324d6964ca84e4a19e08dcc62895391fef4bed.
model.idx real SHA a941bdaf4d031af36f8010aa5e56ab9f9991785401c64519f2f53f5d2d880295,
igual al índice del árbol empaquetado local. 308 registros dentro del archivo;
embedding248320, vocab runtime248070, mask0x88888888 (8capas full), qkv10240,
delta_in12416. No modificar estos valores para hacer coincidir el candidato.
CLI import_lora.py exit1: base config 'vocab_size' is missing or disagrees with
fingerprint 'vocab'. HF248320 vs runtime248070; ningún output, originales intactos.
Segundo bloqueo independiente: q_proj.B real [8192,16] incluye query/gate
intercalados por cabeza; importer solo acepta4096filas y deja gate base.
No es segundo error observado del CLI: éste corta primero en vocab.
64tensoresF32/3932160parámetros, rank16/alpha32, A/B/layers/finite/FP16conescala
comprobados; gateB65536entradas no cero por capa. No descartar filas para pasar.
Revisión independiente reprodujo exit1/sin outputs y contrastó índice/tensores/
receipt/conversor real; sin bloqueantes en la conclusión negativa.
Baseline runner26/27PASS; api_run no puede sobrescribir exe canónico bloqueado.
Mismos fuentes/flags a build/peft-validation-s055/api_run_test.exe:987checks/0fallos.
Remote-update tests PASS con mocks. No cambios de producción ni nuevo build;
versión permanece1.45. Sin ASanWindows/forwardHF/Cstage/delta/GPU/PS4/arenaMedida.
No evidencia de revisión original de pesos de entrenamiento (adapter revision=null)
ni igualdad tokenizer/plantilla/calidad. Búsqueda amplia G:/Dev/Projects reportó
access-denied en varios caches: no afirmar ausencia global de adaptadores.
No redPS4/FTP/payload/close/install/launch/clean. Gates hardware intactos.
USB D:/GarlicLLM/garlic-llm ausente; sin sync ni recreación.

## E. Artefactos
build/peft-validation-s055/: validate.py, validation.json, download-receipt.json,
garlic-fingerprint.json, import.log, gate-diagnostics.json, base_config.json,
adapter/{adapter_config.json,adapter_model.safetensors,config.json,README.md}.
Todos ignorados; receipt commiteado conserva hashes/URLs/revisiones/resultados.
Script one-shot ejecutado optimize0 usa asserts; no usar -O para reproducirlo.
El script sale0 al confirmar rechazo esperado; importer real sale1: no confundir.

## G. Siguiente
Sprint host acotado: definir origen vocab completo vs vocab runtime sin relajar
fingerprint C; diseñar mapping q_proj query/gate y permutación por cabeza, con
oracle independiente C y deltaNumPy. Repetir candidato original solo cuando ambos
contratos estén implementados. No convertir adaptación parcial en validación total.
Luego import/check/Cstage/activate/math con modelo real independiente; consola
solo cuando Gates autoricen, manteniendo hash del binario exacto.

## H. Cierre y reanudar
Siguiente s056. Leer este documento, nota detallada, receipt y estado git.
Aprendizaje conservado: fixtures pequeñas ocultaron vocab recortado y q_proj gated;
usar candidato real fijado como control negativo, con inputs fuera de Git.
No crear skill/tool nuevo por este ensayo puntual. Próximo ajuste útil: extraer
fingerprint reproducible que distinga dimensiones de fuente/runtime y que el
consumidor contraste con el índice, nunca con metadatos del propio adaptador.
