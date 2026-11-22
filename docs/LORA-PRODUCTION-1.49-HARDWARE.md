# LoRA producción 1.49 — hardware (s059)

2026-11-22 America/Hermosillo. Complemento de `docs/validation/lora-production-1.49-host.json` (que queda como **snapshot histórico pre-instalación**; su estado manual-pending queda superado). Receipt estructurado: `docs/validation/lora-production-1.49-hardware.json`.

## Qué se ejecutó

El driver opt-in `pc/validate_lora_generation.py` corrió **una vez, en exclusiva**, contra la 1.49 **instalada manualmente** en la consola. Resultado real observado: `exit 0; complete=true; cycles=2; restoration=verified; cleanup_pending=[]`. El paquete instalado es el paquete final exacto (SHA256 `306fd694...812e20`); el driver lo verificó antes de cualquier mutación (hash de `/user/app/PSAI00001/app.pkg` por FTP, OpenAPI servida 1.49, 1.48 rechazado explícitamente por su bug de vida GPU).

Procedencia verificada localmente (los hashes del informe coinciden con los archivos):

| Artefacto | Ruta | SHA256 |
|---|---|---|
| Informe raw (no copiado) | `build/hardware-s059/generation-real-149.json` | `118b08c3...db389f0` |
| Postflight readonly | `build/hardware-s059/generation-postflight.json` | `03754aaf...2ead5c` |
| Script driver | `pc/validate_lora_generation.py` | `7c8f4810...36473` |
| Receipt entrada (s056) | `build/peft-validation-s056/real/validation.json` | `f8c55bb2...740cc` |
| Par binario | `build/peft-validation-s056/real/pair/chart-qa-real.lora.bin` (13107360 B) | `0ce360a4...a6fcd` |
| Par manifest | `build/peft-validation-s056/real/pair/chart-qa-real.lora.json` (826 B) | `5c7ec095...2c71a` |

## Las seis fases (2 ciclos × base→adaptador→base)

Prompts con `temperature=0, seed=17, max_tokens=64`, parada natural exigida. `chart-qa-real` reservó 13107456 B en la arena de producción de 16 MiB.

| Ciclo | Fase | Respuesta | tokens p/c/t | wall s | deltas LoRA | arena |
|---|---|---|---|---|---|---|
| 1 | base_before | "5" | 26/1/27 | 0.595 | 0 dispatches | used 0 |
| 1 | adapter | "5" | 26/1/27 | 0.599 | prefill 32, decode 16, normal_req 1 | active, used 13107456 |
| 1 | base_after | "5" | 26/1/27 | 0.496 | 0 dispatches | used 0 |
| 2 | base_before | "A clear daytime sky is typically a bright, pale blue." | 25/12/37 | 1.018 | 0 dispatches | used 0 |
| 2 | adapter | "A clear daytime sky is typically a bright blue." | 25/10/35 | 1.216 | prefill 32, decode 160, normal_req 1 | active, used 13107456 |
| 2 | base_after | idéntica a base_before (choices+usage) | 25/12/37 | 0.966 | 0 dispatches | used 0 |

Todas las fases: `bench_mode_normal=1`, `api_prefill_attempts=1`, `api_finish_stop=1`, cero contadores especulativos. `refs=0` en toda entrada (sin fuga de referencias). `base_restored=true` en ambos ciclos; `adapter_text_differs` se **registra, nunca se exige** (texto idéntico en ciclo 1 es legítimo).

## Negativa especulativa (ciclo 1)

Con el adaptador activo y modo `fixed`, la petición fue **rechazada antes de generar**: HTTP 503, código `lora_spec_unvalidated`, mensaje *"LoRA requires normal decoding until speculative integration is validated."*, deltas **todos 0** (ni un intento de prefill, sin cambio de registro) y registro intacto. Esto confirma la puerta de rechazo de 1.49; **no valida LoRA×MTP**, que sigue abierta.

## Restauración y limpieza

Según contrato del driver (verificado en fuente): espera a API idle; desactiva solo su adaptador; borra solo archivos propios tras byte-compare + readback; restaura el archivo de modo solo si el contenido actual es uno que esta corrida escribió; temporales al final; chequeo final de registro. Estado final: `restoration=verified`, `cleanup_pending=[]`. Postflight readonly: API idle, registro vacío (`used 0`, budget 16 MiB), archivos de arranque ausentes. `arena_high_water` retiene 13107456 (semántica de marca, no reserva residual).

## Gates

**Cerrados:** reserva real de producción 1.49 (16 MiB, `policy_budget == budget`); base→adaptador→base completo en hardware real (2 prompts / 6 respuestas, restauración verificada); negativa especulativa observada en hardware.

**Abiertos:** calidad heldout del adaptador; 100 ciclos PS4; LoRA×MTP (1.49 lo rechaza por diseño; **no validado**); UI/voz con LoRA activo; performance; perfil 4B 64 MiB sin medir (archivo de perfil del propietario ausente, observado solo lectura).

## Límites

- Los counters son **dispatches planeados**, no prueba directa de completado GPU; no hubo instrumentación GPU en esta corrida.
- Los `wall_seconds` son tiempos por petición en corrida exclusiva de un solo flujo; **no son benchmark** ni A/B ni térmico.
- `lora_activated` permaneció 0 en las fases adaptador; el driver exige evidencia de dispatch en su lugar, y aquí no se interpreta.
- Corrida única con registro vacío; sin concurrencia ni coexistencia con adaptadores del propietario.
- Sin claves, nombres de máquina, rutas Windows, logs raw ni configs raw en esta documentación; el informe raw se referencia por hash.

## Aprendizaje reutilizable y siguiente paso

La limpieza con **propiedad probada** (intento de escritura registrado antes del rename; borrado solo tras byte-compare + readback; chequeo final del registro) cerró el ciclo en hardware sin ítems pendientes. Es un patrón reutilizable para futuros fixtures de consola, **sin crear skill nueva**.

Siguiente paso acotado: extender el **mismo** driver opt-in con una batería heldout o un modo de 100 ciclos para una única corrida exclusiva posterior, y luego revisión independiente. Implementador: GLM Starter; revisión independiente de Codex completada: fases y hashes cotejados, dos campos de contador cero omitidos restituidos y 26 comprobaciones del informe/postflight superadas.
