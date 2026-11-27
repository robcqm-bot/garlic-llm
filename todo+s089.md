# s089 — perfil9B1.60 reproducible, paridad y velocidad validadas

Fecha local26 de noviembre de2026. Predecesor:s088/96e7dfe. PR-71 local.
Informes: docs/knowledge/MTP-BOOT-s089.md y docs/validation/native9b-boot-s089.json.
Estado: VALIDATED_1_60_PROFILE_REPLAY_AND_TWO_APP_LAUNCHES.

## Completado

- Autotuning:6/9formas cambiaban entre registros y dos variantesn=1.1.60fija
  perfil numérico9B incluyendo prefill/normal/borrador. Mantiene MTPbatched.
  Controles timed/prev y recibo por solicitud con perfil efectivo/medido/boot_tsc.
- Baseline1.59:3solicitudesGPU conservan referenciafinanzas/música.
- Primer proceso130038370153669:16/16entradas completas y51registros iguales a1.59.
  Normal248.876s/fixed217.452s/serial289.737s;12.63%menos tiempo vsnormal.
- Replay perfil anterior en el MISMO proceso:16/16respuestas completas1.58 y
 17/17registros reproducidos. Variar solo perfil es suficiente para explicar
  las16diferencias observadas. No afirmar exclusividad global.
- Usuario relanzó app sin reinstalar. Segundo proceso132036160063717:
 16/16entradas y51registros iguales a1.59. Normal249.279s/fixed217.581s/
 serial289.686s;12.72%menos tiempo vsnormal. Tabla timed cambia6/9formas entre
 procesos, efectivaidéntica.18sondeos matriciales/operadores canónicos0diff por proceso.
- 32/32entradas completas de dos procesos con respuestas/tokens/borradores iguales.
 2656tokenspor modo y proceso,2500propuestos/1406aceptados, contadores iguales.
- Booteval PASS: umbrales predeclarados5%vsnormal/serial y<=5%extra vs1.59.
 Tiemposfixed vs217.362s de1.59:+0.041%/+0.101%. No aflojar márgenes.
-124solicitudesGPU (3baseline+121candidato). Todos selectores restaurados;
 API1.60idle/9B/LoRA=None, selector ausente, corpusSHAintacto. No campaña activa.
- Paquete/data/pkg/Garlic-LLM-1.60.pkg,41418752bytes,
 SHA14aa1167058450cbf7a4b89439739712eeebbcf104332356e50b9215f4c7eeb6,
 staging y lectura completa final verificados. Instalada y abierta por usuario.
- Hostpre93/94: solo bloqueoWindowsapi_run_test.exe; standalone1047PASS.
 Final95/95 en directorio nuevo;API1047,dispatch78,parser48,paridadeval22,
 booteval9,recolector10. StrictEngineC99+M_PIcompat9B/4B y builds9B/4BPASS.

## Artefactos

build/hardware-s089/gate-plan.json congelado antes deGPU1.60;launch-1/ ylaunch-2/;
both-launch-evaluation.json,replay-verification.json,final-live-postflight.json.
Boot evaluator pc/mtp_boot_eval.py rechaza reutilizar proceso y devuelve
PENDING_SECOND_LAUNCH con uno. Hashes de51registros de cada referencia1.58/1.59 intactos.

## Límites y siguiente trabajo

Prueba de dos arranques de app, no apagado físico ni matriz de dispositivos.
Ocho preguntas de desarrollo base/RAG, no conjunto reservado ni32respuestas correctas.
Sin claims de LoRA,adaptive,estocástico o4BGPU. Tiempos incluyen prefill/cliente.
Retomar evals por tarea con conjunto reservado y corpus congelado; separar errores
 de recuperación/contexto/generación antes de más corpus o adaptadores. Backlogv1.1
 conserva31IDs/26propuestas y prioridades aprobadas.

## Restricciones y cierre

CorpusSHA79bf80899e92a10c718e7eb492d3eed90650ab1bc05fa27e02eb27b7c2b5a087,
646807552bytes, intacto. LoRAs/persistencia avanzada siguen pausados. No dependencias,
CLOSE/INSTALL/LAUNCH/CLEAN remotos,9090,build--upload ni push. No tocar
 docs/audit-2026-11-21/ ni claves. Commit local solamente.
Aprendizaje: versionar topología aritmética; replay causal y procesos independientes
antes de declarar determinismo. Tool entrearranques añadido/probado; sin nueva skill.
