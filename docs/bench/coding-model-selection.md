# Modelo de coding para Garlic: decisión provisional

Evaluación documental/local de 2026-11-21; ninguna llamada a PS4 ni descarga de
pesos/adaptadores. No hay benchmark comparativo de coding real que permita afirmar
que tenemos «el mejor». Las pruebas con API simulada validan el helper, no el modelo.

## Recomendación

Mantener Qwen3.5-9B como baseline del worker cuando se autorice probar el modelo
real. Es el modelo cuyos pesos, conversión y kernels ya están integrados en este
checkout. Ese criterio de compatibilidad no equivale a liderazgo en calidad.
La [ficha oficial](https://huggingface.co/Qwen/Qwen3.5-9B) describe el modelo y sus
artefactos originales; sus resultados no validan nuestra cuantización ni hardware.

Evidencia local: models/manifest.json registra qwen3.5-9b-q4s.bin de4.641.752.088B
y qwen3.5-9b-mtp.bin de212.420.608B. El código carga formatos propios PMQ5/PMDL;
un GGUF o safetensors distinto no se conecta cambiando solo el nombre en la API.
No se ha comprobado en esta sesión qué versión/modelo está vivo en la consola.

## Alternativas contrastadas

| Opción | Valor posible | Situación en esta consola |
|---|---|---|
|Qwen3.5-9B local|baseline integrado|calidad de patches aún sin medir|
|Qwen2.5-Coder-7B-Instruct|especialista de código|sin conversión, kernels y validación local demostrados para este modelo exacto|
|Qwen3-Coder-Next|especialista agentic|80B totales,3B activos;no cabe como modelo residente en el presupuesto actual|
|LoRA coding sobre Qwen3.5-9B|especializar el base sin otro modelo completo|ningún adaptador de coding validado/seleccionado aquí|

Fuentes primarias: [Qwen2.5-Coder-7B-Instruct](https://huggingface.co/Qwen/Qwen2.5-Coder-7B-Instruct),
[Qwen3-Coder-Next](https://huggingface.co/Qwen/Qwen3-Coder-Next).
En Coder-Next,80B a4bits son aproximadamente40GB de pesos antes de escalas/cache:
es un cálculo de capacidad, no una medición. Activar3B no elimina el almacenamiento
del resto. StreamingMoE sería otro port/investigación,fuera de este worker.

## LoRA: criterio de entrada

El importador local exige base Qwen/Qwen3.5-9B compatible,huella arquitectónica,
targets soportados y rank fusionado<=64;el binario del adaptador debe caber en64MiB.
La aplicación intenta reservar una arena de64MiB. La continuidad ya registró
que9B+voz no dejó esa arena disponible:la constante no prueba memoria libre.
Ver pc/import_lora.py y docs/design/P1-01-lora-activacion.md.
No se recomienda instalar un LoRA genérico de otra familia ni afirmar que uno
compatible mejora coding sin evaluarlo. No se ha iniciado entrenamiento.

## Cómo decidir con evidencia

Primero construir una batería retenida de tareas pequeñas y reales:C portable,
parser,Python y correcciones con regresión. Mantener iguales el contexto,herramienta,
presupuesto de salida y número de intentos. Medir patch válido,pruebas ocultas
aprobadas,regresiones,tiempo total de revisión y memoria;tokens/s por sí solo
no elige al mejor implementador. Probar instrucciones/few-shot antes de entrenar.
Comparar baseline y LoRA candidato con tareas no utilizadas para entrenarlo.
Descartar candidatos que no pasen compatibilidad o memoria antes de gastar
tiempo en benchmarking. Hasta tener esos resultados,baseline integrado sí;
«mejor modelo» o «LoRA mejorado» siguen sin demostrar.

## Referencia nueva: adaptación al harness

La [ficha del autor](https://huggingface.co/harness-hub/Qwen3.8-27B-opencode-adapted)
reporta35.3%→51.0% en SWE-bench Pro hard51:15.7puntos porcentuales,con tareas
ganadas y perdidas. Las medianas13vs48turnos corresponden a tareas resueltas por
ambos;no a toda la batería. La evaluación fija OpenCode,presupuesto y sampling.
Son resultados declarados por los autores,no reproducidos aquí.

El [config del adaptador](https://huggingface.co/harness-hub/Qwen3.8-27B-opencode-adapted/blob/main/adapter_config.json)
declara baseQwen/Qwen3.8-27B,rank32 y alpha64. No es compatible con nuestro
base9B por cambiar el nombre. El GGUF tampoco es el formatoLoRA propio de Garlic.
Un base27B a4bits requiere aproximadamente13.5GB de pesos antes de overhead
(calculado),y el adaptador anunciado~300MB no cabe directamente en la arena64MiB.
No se descargaron pesos ni se intentó importar este adaptador.

La receta útil es especializar y evaluar en el mismo harness. El
[artículo del equipo](https://huggingface.co/blog/harness-hub/harness-adapters)
explica entrenamientoRL por harness y controles contra atajos de recompensa.
Nuestro worker usa patchesJSON,revisión por hash y tests retenidos;es otro contrato
que OpenCode. Una ganancia publicada en él no garantiza transferencia al nuestro.
La [batería local simulada](coding-battery.md) prepara esa medición sin pretender
que el perfilmock_lora_candidate sea un adaptador compatible ya verificado.
