# Valoración de rumbo tras la validación PS4 de 1.47

2026-11-22 America/Hermosillo. Valoración del informe externo «Auditoría de
rumbo — Garlic LLM». Orientación de trabajo; no reemplaza el backlog ni autoriza
despliegues o levantamiento de Gates. El propietario pidió conservarla en commit.

## Decisión estratégica

Mantener Qwen3.5-9B como base de trabajo y desarrollar especialización bajo
demanda. La inversión técnica existente justifica probar esta vía antes de
cambiar de modelo; todavía falta demostrar una mejora útil con un especialista.
Conservar LoRA, RAG y herramientas como capacidades distintas. Una biblioteca
de adaptadores es evolución de P1 LoRA Hot-Swap, no otra iniciativa ni un MoE
con selección de expertos por token.

## Correcciones al diagnóstico externo

El informe parte de fuentes públicas y no incorpora toda la evidencia local.
En 1.47 ya se contrastaron vocabulario fuente/runtime y query/compuerta de q_proj,
se importó un adaptador PEFT real y se comprobaron sus factores con consumidor C.
En PS4 se midieron reserva de arena16MiB, staging, activación, ambos kernels y
liberación: 32 casos, 458752 valores, diferencia máxima registrada0 contraCPU.
Ver [evidencia y límites](../PS4-LORA-VALIDATION.md).

Esto no cierra compatibilidad general (especialmente DeltaNet), generación
completa, interacción LoRA/MTP, tres adaptadores, ciclos prolongados, aislamiento
de estado o mejora de calidad. La arena16MiB funcionó en validación; el default
de64MiB sigue sin caber en el perfil9B+voz observado.

Maya y Strata aportan ideas de residencia, no evidencia de viabilidad equivalente
en PS4. Sus documentos describen recursos de host adicionales importantes:
Maya-XS alrededor de56–64GB de RAM+VRAM; Strata SQ-64 desde64GiB de RAM además
deGPU. Son configuraciones y mediciones de sus autores, no resultados nuestros.
[Maya](https://github.com/mw00/project-maya/blob/main/docs/MODELS.md),
[Strata0.2.18](https://www.stratat.com/en/releases/v0.2.18).

Los recuentos de Hugging Face son metadatos cambiantes, no un inventario de
adaptadores compatibles. No adoptar1121/90 como cifras certificadas o congeladas;
comprobar archivos, checkpoint, módulos y licencia por revisión concreta. La
página consultada también mostraba derivadosGGUF. Sustituir referencias de
favicon/«+1» del informe por enlaces precisos, revisión y fecha de consulta.
[Listado consultado](https://huggingface.co/models?other=base_model:adapter:Qwen/Qwen3.5-9B).

## Secuencia recomendada

1. Definir un perfil operativo de memoria de producción. Separar presupuesto
   permitido, reserva efectiva y memoria de trabajo; conservar voz y sus Gates.
2. Probar generación completa base→adaptador→base con un candidato. Comprobar
   restauración y estado, primero sin especulación; después validar LoRA×MTP
   expresamente. El probe numérico no sustituye esta prueba.
3. Hacer un censo pequeño orientado a tareas sobre Qwen3.5-9B: checkpoint exacto,
   módulos, rank fusionado, licencia, duplicados, tamaño convertido y reserva real.
   Comparar contra tareas retenidas y registrar también regresiones y costes.
4. Ampliar a tres adaptadores y ciclos repetidos: medir carga/descarga, estado
   recurrente, KV, memoria, latencia y recuperación. Reutilizar mecanismos y tests
   de registry/refcount existentes; no reconstruir lo ya implementado.
5. Introducir catálogo/router cuando exista mejora medible. Conservar abstención
   y fallback al base; no inferir utilidad del número de especialistas disponibles.

Usar entregables y Gates verificables en lugar de adoptar las duraciones del
informe como compromisos. Mantener el backlog existente y las cuarentenas de PS4.
Ningún cambio de producción o ensayo adicional se ejecuta por guardar esta nota.

## Aprendizaje conservado

Separar mecanismo demostrado, perfil operativo y utilidad del adaptador. La
documentación y el harness existentes contienen la evidencia; no hace falta una
skill nueva. Próximo ajuste útil: medir memoria de producción y generación
completa antes de ampliar catálogo o comparar familias de modelos.
