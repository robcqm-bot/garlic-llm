# Recuperación (F4): rollback de PKG y respaldo de /data

## Rollback de versión
`python build_chat.py --upload` sube el PKG nuevo a `/data/pkg/` y mueve los anteriores de la misma app a
`/data/pkg/previous/` (probado en la consola real: 17 paquetes movidos, solo queda el vigente).
Para volver atrás: instalar desde la consola el `Garlic-LLM-<v>.pkg` de `/data/pkg/previous/` (la instalación la hace el
propietario) y correr `python pc/console_regression.py --expect-version <v>`.

## Respaldo y restauración de /data
`PS4_IP=<consola> python pc/backup_data.py backup | verify --from DIR | restore --from DIR [--remote-dir D]`
- Guarda LoRA (`*.lora.bin/json`), `garlic_experts.json`, `garlic_*` (config/estado) y la clave API (copiada, nunca
  impresa) en `..\backups\data-<fecha>\` (fuera del repo; el script se niega a escribir dentro) con `manifest.json` (sha256).
- No guarda pesos de modelo (reconstruibles, hashes en `models/SHA256SUMS` y `docs/MODEL-PIPELINE.md`) ni logs.
- Probado (Medido, 2026-12-01): respaldo de 19 archivos / 22.9 MB, `verify` OK, `restore` a un directorio temporal de la
  consola con re-descarga y comparación sha256 OK (el directorio se borró después).
- En Git Bash, pasar `--remote-dir /data/...` con `MSYS_NO_PATHCONV=1` (si no, la ruta se convierte a `C:/Program Files/Git/...`).

## Pendiente (F4.1)
Watchdog del motor (paso que no completa / GPU `pending`): toca el motor de GPU; requiere diseño y medición en consola
antes de implementar. No hecho.
