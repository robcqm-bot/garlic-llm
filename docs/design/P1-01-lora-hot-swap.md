# PR-03 — P1-01 LoRA Hot-Swap (parte 1): compatibilidad, manifest, loader y registry — diseño para aprobación

Estado: **propuesta, pendiente de aprobación del propietario** · 2026-11-17 · Backlog v1.0 (P1-01, PR-03/04)
Parte de la sesión s003. El hot-swap activo (activación atómica en frontera de generación, refcount, descarga diferida) es **PR-04**; este PR entrega la mitad que responde a la pregunta del propietario: **qué LoRAs son compatibles y cómo se lo verifica al motor sin fe**.

Actualización s056: este diseño conserva las estimaciones históricas. El contrato
implementado de vocabulario fuente/runtime y q_proj con compuerta, con ocho capas
full-attention reales y validación C en host, está en
[PEFT 1.46](../PEFT-REAL-VALIDATION-1.46.md). No extrapolarlo a validación GPU/PS4.

---

## 1. La respuesta directa: qué LoRAs son compatibles con Garlic hoy

Garlic carga **Qwen/Qwen3.5-9B** (el variant **Gated DeltaNet**, no un transformer estándar) re-quantizado a los formatos propios q4s/q3i con **lm_head recortado** y embbedings en disco. Un adaptador LoRA es compatible si y solo si cumple **las seis condiciones** de la §3. En concreto:

| Condición | Por qué |
|---|---|
| 1. Entrenado sobre `Qwen/Qwen3.5-9B` exacto | La arquitectura DeltaNet y los nombres de módulos difieren de Qwen3/Qwen2.5 y de otros tamaños de Qwen3.5; un LoRA de otro base es inaplicable bit a bit |
| 2. Targets ⊆ módulos que Garlic materializa | LoRA sobre `lm_head`, embeddings, normas o los escalares DeltaNet (`A`, `dt_bias`) se **rechaza en v1** (lm_head está recortado por frecuencia y los escalares no son matrices) |
| 3. Formato PEFT/safetensors, fp16 o bf16, A·B separados | Es lo que `pc/import_lora.py` sabe leer y convertir |
| 4. Rank ≤ 64 y tamaño total ≤ presupuesto de memoria del motor (§6) | El presupuesto de Garlic es escaso y medido en hardware (pendiente: cifra Medida) |
| 5. `config.json` del base coincide con la huella del modelo cargado (§4) | Detecta el caso "mismo nombre, otra config" (P3.5 del backlog) |
| 6. Tokenizer/plantilla declarados en el manifest | No bloquea: se admite con **aviso** (riesgo de calidad documentado, no de seguridad) |

**Nota honesta sobre el ecosistema:** los LoRA públicos para el variant DeltaNet de Qwen3.5-9B son hoy raros; lo esperable es que los primeros adaptadores compatibles se entren a medida. Por eso el PR incluye el importador (§5), no solo el validador.

## 2. Alcance de PR-03 (y lo que queda para PR-04)

| En PR-03 | En PR-04 (después) |
|---|---|
| Formato de adaptador + manifest (§4) | Activación atómica en frontera de generación |
| `pc/import_lora.py`: PEFT → formato Garlic + validación completa | Refcount, descarga diferida, 100 ciclos, aislamiento entre sesiones |
| `chat/lora.c`: registro, staging con reserva de memoria, verificación de compatibilidad contra el modelo cargado | Aplicación del delta en el camino de mat-vec (kernel) y fallback al base |
| Estados del registry: `absent → loading → ready` (`active`, `retiring`, `failed` llegan con PR-04) | Telemetría de overhead (tok/s con y sin LoRA) |
| Métricas en `/v1/stats` (`lora_loaded`, `lora_refused`) con motivo del rechazo | |

## 3. Mapeo de targets (la tabla que el validador aplica)

Del conversor (`pc/convert_9b_q4s.py`) y del layout HF: cada capa tiene un mixer distinto según su tipo (`full_attention` o DeltaNet), y el MLP es común:

| Target PEFT (HF) | Matriz Garlic | Nota |
|---|---|---|
| `mlp.gate_proj` / `mlp.up_proj` | **bloques de `wgu`** (fusionada, 2×inter: gate filas [0, inter), up filas [inter, 2×inter)) | Verificado contra `chat/engine.c` (orden real: wgu, wdown) — gate y up no existen como matrices separadas |
| `mlp.down_proj` | `wdown` de cada capa | Completa |
| `self_attn.o_proj` (capas full_attention) | `wo` | Solo las capas full-attention (6 de 32, según `full_mask`) |
| `self_attn.q_proj` / `k_proj` / `v_proj` | **bloques de `wqkv`** (q\|k\|v\|output-gate en Qwen3.5: el gate va tras v) | Cada miembro toma su bloque de filas, en cualquier combinación |
| `linear_attn.in_proj*` (DeltaNet) | **`w_in` entera** (los miembros in_proj_* se apilan en block-diagonal: rank = miembros × r) | Deben venir como el conjunto completo |
| `linear_attn.out_proj` | `wout` | Solo las capas DeltaNet (26 de 32) |
| `lm_head`, `embed_tokens`, normas, `conv1d`, `A`, `dt_bias` | — | **Rechazado v1** con motivo explícito |

El importador traduce nombres HF → `(matriz, filas)` y verifica con el índice de safetensors que el nombre existe en el base declarado.

## 4. Formato del adaptador y manifest

- **`<nombre>.lora.bin`** (formato versión 2): `LORA` + u32 versión + u32 ntargets + u32 nlayers; por target: nombre (24 bytes), row0, row1, rank (un conjunto fusionado cuenta miembros × r), nblocks, y nblocks × (u32 capa, A rank×d_in fp16, B d_out×rank fp16). **B de los conjuntos fusionados va en block-diagonal** (cada miembro en su bloque de columnas): concatenar los B en crudo acoplaría los deltas — hallazgo de la auditoría de s003.
- **`<nombre>.lora.json`** (manifest, al lado): `base` (`"Qwen/Qwen3.5-9B"` + `revision`), `fingerprint` (huella del modelo, §4-bis), `targets` (lista con matriz/filas/rank/alpha), `tokenizer`, `chat_template`, `size_bytes`, `sha256` del `.bin`.
- **§4-bis Huella del modelo:** el manifest lleva la huella de `model.idx` (arch `PMQ5`, layers 32, hidden 4096, inter 12288, heads 16/4, head_dim 256, vocab 248070, rope_dim, dims DeltaNet). El motor la compara campo a campo contra el modelo cargado: **cualquier diferencia = rechazo antes de tocar memoria**. Es la respuesta a "mismo nombre de modelo no garantiza mismos tensores" (riesgo declarado en el backlog §3.5).

## 5. `pc/import_lora.py` (PC, sin dependencias nuevas: numpy + lector de safetensors propio mínimo)

1. Lee el manifest de PEFT (`adapter_config.json` + `adapter_model.safetensors`).
2. Verifica `base_model_name_or_path` y el `config.json` del base contra la huella Garlic.
3. Mapea targets (§3); rechaza los no soportados con lista de motivos.
4. Verifica formas (d_in/d_out por matriz contra la huella) y rank ≤ 64.
5. Reordena bloques de filas para `wqkv`/`w_in`, aplica escala `alpha/rank` ya multiplicada en B (el motor no re-escala: menos trabajo en consola).
6. Escribe `.lora.bin` + `.lora.json` con sha256.
7. `--check <adapter> <nombre>`: re-convierte en memoria y compara byte a byte contra el par ya convertido (implementado en s003).

## 6. Presupuesto de memoria (Calculado, con dims reales del `model.idx`)

LoRA params = Σ r·(d_in+d_out) por target; fp16 = 2 bytes. Rank 16:
- MLP completo por capa (gate+up+down): ≈ 1.5 MiB → **32 capas ≈ 48 MiB**
- wqkv (filas q|k|v ≈ 7168 de salida) + wo por capa full_attention: ≈ 0.5 MiB × ~nº de capas full_attention (`full_mask`, 6 de 32 según el mask del índice) ≈ 3 MiB
- DeltaNet w_in + wout por capa DeltaNet (26 de 32): ≈ 0.8 MiB × 26 ≈ 21 MiB
- **Peor caso todo-a-todo rank 16: ≈ 72 MiB; rank 8: ≈ 36 MiB; rank 32: ≈ 144 MiB**

El loader **se reserva el presupuesto antes del commit** (regla del backlog) contra la memoria Garlic libre que reporte el motor, con un límite configurable; la cifra real de "libre" será **Medida en hardware** en PR-04/05. Mientras tanto el importador estampa `size_bytes` y el motor rechaza por tamaño declarado > límite.

## 7. Criterios de aceptación de PR-03

1. Un manifest con huella que no coincide con el modelo cargado → rechazo **antes** de reservar memoria, con motivo en `/v1/stats` y log (test).
2. Targets no soportados (lm_head, normas, escalares DeltaNet) → rechazo con motivo explícito, sin reserva (test).
3. Rank > 64 o tamaño > límite → rechazo (test).
4. Un adaptador válido pasa a `ready` con su memoria reservada y contabilizada; `lora_loaded` sube (test del registry con memoria simulada).
5. Corrupción: `.bin` truncado o sha256 incorrecto → rechazo en staging sin estado parcial (test).
6. `import_lora.py --check` detecta un adaptador alterado (test con un fixture mínimo sintético, sin HF en el bucle de tests).
7. La suite sube a 5/5 en `tests/run.py` (nuevo `lora_test.c` con registry + validador simulando la huella); `import_lora.py --selftest` con fixture sintético.
8. `build_chat.py` verde (lora.c compila en el PKG).

## 8. No-goals de este PR

Activación atómica y hot-swap (PR-04), descarga diferida/refcount, kernel de delta en el camino de mat-vec, aislamiento por sesión (llega con PR-04+P2-06), entrenamiento, merge de pesos, UI en consola (el adaptador se instala copiando los dos archivos a `/data`, como la clave de la API).
