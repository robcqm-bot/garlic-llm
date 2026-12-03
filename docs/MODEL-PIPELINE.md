# Ruta del modelo 9B (Qwen3.5-9B) — pasos, entradas/salidas y huecos conocidos

Rutas relativas a `garlic-llm/`. Hashes: `pc/model_manifest.json` (`python pc/model_pipeline.py record|verify`) y
`models/SHA256SUMS`. Estado de F3: **parcial** — ver "Huecos".

## Pasos (en orden)
Estado en vivo de cada paso (READY/BLOCKED/CLOUD/DOWNLOAD): `python pc/model_pipeline.py steps`.

| # | Paso | Comando | Salida |
|---|---|---|---|
| 0 | Fuente HF `Qwen/Qwen3.5-9B` | (la descargan los pasos 1 y 2) | — |
| 1 | Mezcla en Modal (nube de pago) | `cd pc; python -m modal run modal_qwen35_9b.py::convert` | volumen `garlic-hf-cache`: `qwen3.5-9b-mix.bin/.json`; copiar a `models/` |
| 2 | Cuantización q4s | `cd pc; python convert_9b_q4s.py` (opcional antes `--fetch`; luego `--check`) | `models/qwen3.5-9b-q4s.bin`, `models/qwen3.5-9b-q4s.json`, `chat/assets_9b/model.idx` |
| 2b | MTP | `python convert_9b_q4s.py --mtp` | `models/qwen3.5-9b-mtp.bin`, `chat/assets_9b/mtp.idx` |
| 3 | Kernels | `cd pc; python export_kernels_9b.py` | `chat/assets_9b/kernels.bin` (desde `shaders/chat_lab.cl`) |
| 4 | Voz/ASR (no cambian con el 9B) | `convert_chatterbox_t3.py --assets`, `export_s3g_assets.py`, `export_ru_voice.py`, `convert_parakeet.py` | `t3.idx`, `tts_tok.bin`, `s3g*.idx/bin`, `asr.idx`, `asr_vocab.bin` en `chat/assets/` |
| 5 | Paridad/error | `pc/mtp_parity_eval.py` (evalúa sondas capturadas en la PS4, no pesos); `pc/quant_error_eval.py` (sintético, offline) | JSON de veredicto |
| 6 | Paquete | `python build_chat.py [--full] [--upload]` | PKG; copia `chat/assets` y encima `chat/assets_9b` |

`--full` incrusta `qwen3.5-9b-q4s.bin`, `-mtp.bin`, `parakeet-v3-q4i.bin`, `chatterbox-t3.bin`, `chatterbox-s3gen-mf.bin`;
sin él, los pesos quedan en `/data` de la PS4 y `model.idx` los referencia.

## Qué está pinneado hoy (Medido)
- 5 pesos en `models/SHA256SUMS` (recuperados del paquete 1.19 el 2026-11-17) y 24 assets de `chat/assets*` en
  `pc/model_manifest.json`. `verify` pasa con el árbol actual.

## Huecos (sin cerrar; no asumir)
1. ~~Revisión de HF sin fijar~~ **Cerrado 2026-12-01**: `c202236235762e1c871ad0ccb60c8ee5ba337b9a` (modificada 2026-03-02) fijada en
   `pc/modal_qwen35_9b.py` y `pc/convert_9b_q4s.py`; `pc/hf_pin_qwen35_9b.json` guarda tamaño y sha256 de cada archivo (15, 19 GB).
   Supuesto: es la misma revisión que se usó en noviembre (no consta; HF no la había cambiado desde marzo). Los safetensors siguen sin estar en `models/`.
2. El paso 1 depende de Modal (de pago); no hay `mix.bin/json` local ni hash.
3. `pc/vocab_order.npy` (usado por `convert_9b_q4s.py --keep`, 248 086 ids "más frecuente primero") no tiene script generador ni
   corpus conocido: se trata como **entrada versionada** (hash en `pc/model_manifest.json`), no regenerable hoy.
4. ~~tokenizer.bin sin comando~~ **Cerrado 2026-12-01 (Medido)**: `export_chat.export_tokenizer()` sobre el `tokenizer.json` de la revisión
   fijada (sha256 `5f9e4d49…81cb42`, el mismo que publica HF y está en el pin) reproduce `chat/assets/tokenizer.bin` byte a byte
   (5 559 675 B, 248 070 tokens, 247 587 merges). Comando: descargar ese `tokenizer.json` a una carpeta `D` y correr
   `export_chat.OUT = D; export_chat.export_tokenizer(D)` (importando `pc/export_chat.py`).
5. ~~No hay orquestador~~ **Cerrado 2026-12-02**: `python pc/model_pipeline.py steps [--hf-dir D]` lista cada paso con su estado
   (READY / BLOCKED: falta X / CLOUD de pago / DOWNLOAD de red) y `repro <id|all-local> [--hf-dir D]` regenera en un directorio
   temporal (nunca en `chat/assets*`) los pasos con función de repro y compara sha256 con `pc/model_manifest.json`.
   Medido (`repro all-local`): `chat/assets_9b/kernels.bin` SAME y `chat/assets/kernels.bin` SAME; `tokenizer` omitido
   (falta `models/Qwen3.5-9B/tokenizer.json`). Los pasos nube/descarga/manuales solo se listan, no se ejecutan.
   La aceptación "reconstruir desde cero con sha256 idénticos" **sigue sin demostrarse**; requiere descargar ~19 GB de HF y ejecutar Modal.
