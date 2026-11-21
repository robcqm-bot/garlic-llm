# todo+s056.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s055. Privado.

## C. Completado
Contratos host resueltos y candidato PEFT original de s055 validado sin editarlo.
pc/import_lora.py acepta --model-index en convert/check: compara FP_KEYS reales
con índice PMQ5, usa embedding.source_vocab para config HF y conserva vocab
runtime en manifest/C. Sin índice, la comparación estricta previa sigue vigente;
source_vocab declarado manualmente en fingerprint no habilita una excepción.
Verifica layout/flags/registro ids, formatos/tamaños embedding/head, padding128,
formas por capa y DeltaNet lógico/padded. Contrato concreto q4s/CPU-embed, no
validación universal de índices ni del contenido del mapa ids.
q_proj B[heads,2,head_dim,r] se dispersa a query y gate físico q|k|v|gate,
compartiendo A y columnas, sin duplicar rank. Fused qkv48/wo16, alpha/r2 en B.
C lora_activate admite prefijo legacy o proyección gated completa PMQ5 con
geometría exacta/aritmética64bits; rechaza gates parciales y vistas discordantes.
Formato.bin sigue v2; pair gated nuevo requiere consumidor1.46 (1.45 lo rechaza).
build_chat.py version1.46. Build local ELF/oelf/eboot/PKG PASS, sin subir/instalar.

tests/validate_real_peft.py opt-in reproducible, sin red/dependencias nuevas:
hashes originales antes/después, convert/check, compilación consumidorC que lee
idx por separado, factores esperados desde F32original sin mapper del importador,
staging/activate/math, 2vectores (ones/periodic signed) y negativos.
7tests de integración importer PASS registrados vía selftest en runner existente;
fixture q gated de2cabezas con salidas distintas/inputnocte; negativos índice,
source/runtime, partialgate, geometría, q_proj recortado y compatlegacy.
Revisión independiente de solo lectura sin bloqueantes; reejecutó7tests y
reconstruyó16bloques/6553600coeficientes exactos de forma independiente.

## D. Evidencia y límites
Medido: mismo adaptador manifesta revision053d68f4080a2473d169dba86e58bfc4f5a79370,
sha a9bbed92a9377996a9852da8ddc1d3c3805ac798d69d7d995ea8a757ae9ce73d.
Mismos pesos/índice/baseconfig originales con hashes revalidados. Sin downloads.
Fuente vocab248320/runtime248070/headfísico248192. Proyección DeltaNet lógica12352
se almacena padded12416, no confundir físico/lógico. 8capas full. Ningún tensor
ni gate eliminado. Pair13107360bytes, sha0ce360a4c8dae63c6d92a05297b424d441e9d32aa4fc1f46c0d0b9a402ea6fcd.
Manifest sha5c7ec0950d9ce821a88ab74ac97d5a7afcb44230304d93473e6fd8d5e9a2c71a.
convert/check y Cstage/activate PASS. 16bloques/6553600FP16coeficientes exactos
incluyendo zeros padded. 229376valores CvsNumPy en2vectores; máximo abs3.49246e-10,
L2rel1.1473e-7/1.8192e-7. Error separado FP16vsF32original L2rel0.02686%/0.02353%
de esos deltas, no del modelo. Gate32768salidas nozero/vector. Negativos: vocab
incorrecto rechazado antes de reservar; gate omitido y queryheads intercambiados
(sha/forma válidos) aceptados estructuralmente pero oráculo rechaza8capas cadauno.
Runner baseline/final26/27PASS por exe canónico api_run lock/Permission denied;
mismos fuentes/flags en salidaalternativa:987checks/0fallos, baseline y final.
No afirmar runner27/27. lora153checks/0; tokenizer37113; api_server440, soak2s
121requests/0fallos. Remote-updatePASS con mocks. warning signed/unsigned
preexistente lora.c:82 en compilar alternativo, sin cambio de alcance.
PS4 no contactada: sin FTP/payload/upload/install/launch/close/clean. Gates intactos.
Solo referenciaCPU: no HFforward/calidad/tokenizer/template/trainingrevision
probados, no equivalenciaGPU/arenaPS4Medida. Arena64MiB sigue Gate; que el pair
sea12.5MiB no demuestra que el perfil9B+voz pueda reservar el arena.
USB D:/GarlicLLM/garlic-llm ausente: sin sync ni recreación. Sin publicación.

## E. Artefactos
docs/PEFT-REAL-VALIDATION-1.46.md y docs/validation/peft-real-1.46.json: resultados,
contratos, reproducción, hashes fuentes/artefactos y límites.
build/peft-validation-s056/: tests-final.log, build-local.log, real-final.log,
api_run_{baseline,final}.exe, lora_test.exe y conversión directa chart-qa-real.
real/: pair/, negative/, consumer.exe, consumer-{0,1}.json, negative-*.json/log,
import.log, check.log, compile.log y validation.json completo. Todo ignorado.
Originales s055 intactos; informe1.45 conserva resultado negativo con link al nuevo.
PKG build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg 41222144bytes,
SHA25647efd2334ddf8c65691ab01b7fc50a27d2831772310e59e1c063a3f30218ef53.
ELF/oelf/eboot hashes en receipt. PaqueteAPI de auditoría1.45 previo no regenerado;
no compartirlo como1.46. Nuevo ZIP solo si se solicita nueva exportación.

## G. Siguiente
Contratos y validación host pedidos cerrados. Próximo Gate técnico: comparar
kernel con oráculo host y medir arena disponible, solo cuando GatesPS4 permitan.
No desplegar el pair por estar validado en CPU; no seleccionar este chartQA como
LoRAcoding ni inferir calidad. Mantener modelo/adapter originales y hash exacto.
Si continúa trabajo host, conservar pruebas exactas de factores y mutantes, y no
ampliar soporte DeltaNet/otros formatos/revisiones a partir de este único candidato.

## H. Cierre y reanudar
Siguiente s057. Leer continuidad/nota1.46/receipt y estado real antes de modificar.
Aprendizaje reconciliado en nota1.46 y enlaces de docs existentes: distinguir
dimensiones lógicas fuente, físicas padded y runtime, con doble oráculo factores
y Cmath. Mejorado importador existente y añadido validador opt-in reutilizable
en vez de otro one-shot ignorado. No skill nueva. Ajuste siguiente: validar kernel
contra los mismos factores cuando exista un entorno autorizado; la GPU no hereda
el PASS del consumidor CPU. Ninguna automatización de cierre.
