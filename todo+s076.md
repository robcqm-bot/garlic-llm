# todo+s076.md — continuidad autoritativa
2026-11-25 America/Hermosillo. Sucede s075. Objetivo autónomo activo.

## PR-59 — viabilidad visual nativa y seguimiento ampliado
- Investigación con fuentes primarias de stable-diffusion.cpp, SD1.5, Tiny-SD,
  SD-Turbo y Wan2.1. No se eligió ni instaló backend compañero/cloud; la dirección
  del producto sigue Orbis nativo. Cero imágenes/vídeos generados.
- Motor commit79dc7ca9074d79419a46380cdb95a4524db9b74c,
  tree4c6cc59dff36eb8f002a0a38f97be4089ab1bb5f.17 archivos fuente/config/card
  acotados y verificados Gitblob; evidencia en build/hardware-s076/source-files.json.
- U-Net upstream contiene rutas Tiny explícitas. CMake requiere C++17 y GGML;
  API sd_generate_image/video no está implementada en Garlic. No drop-in de LoRA.
- Probe OpenOrbis C++17 con vector/mutex/thread/filesystem y cabecera real falla
  por declaraciones POSIX/locale con macros iniciales; mismo probe con _GNU_SOURCE
  compila -Wall -Wextra -Werror a btver2/FreeBSD. NO enlazado ni corrido en PS4.
  No atribuir la primera falla a falta absoluta de C++17 del SDK.
- Suma serializada encoder+UNet+VAE: SD1.5 FP16safe2,132,605,510B;
  Tiny .bin1,060,519,363B (no cargado); Turbo FP16safe2,580,060,470B.
  No son picos RAM ni prueba de coexistencia con Qwen. Buffer ilustrativo dense
  attention2x8x4096x4096 FP32=1GiB, no peak medido ni mínimo para tiled attention.
- Tiny reduce capas y no admite arbitrariamente LoRAs SD1.5 completos; Turbo es
  lineageSD2.1/context1024 vs768. No skip/prune silencioso para aparentar compat.
- Wan2.1 upstream reporta8.19GB VRAM para ejemplo1.3B sin optimizaciones; no cabe
  en4512MiB directos tal cual. Esto NO prueba imposibilidad de toda ruta cuantizada.
- Ver docs/VISUAL-BACKEND-FEASIBILITY.md y validation/visual-backend-preflight.json.
  Gates: dependencias/enlace; operadores2D/norm/atención/VAE con referencia y memoria;
  ownership/mode switch; imagen nativa verificable; luego calidad LoRA y video real.
- Watcher ahora10fuentes:6previas+3backbonesvisuales+5archivos motor. Scope motor
  excluye submóduloGGML/backend; no fingir seguimiento transitivo completo.
  Live10/10unchanged y7tests watcher. No runtime/tool cambiado, full79/79 yAPI1047/0
  dePR58 reutilizados y etiquetados como tales, no presentados como nueva inferencia.

## Dependencia4B: avance real
Primer shard5,329,398,688B completo, SHA26a93f066e1916adb13453dae5a0c707c0fbc71299ed98779571a907b8e74c61
verificado por lectura completa incremental del downloader. Segundo empezó,
3,990,429,408B esperados. Total9,319,828,096B. No salida4B convertida aún.
DownloaderPID15744/session59932 y colaPID1572 revalidados vivos. Status/logs en
build/hardware-s073; toolhandle cola perdido. No reiniciar por timeout/observación.
No editar4dependencias capturadas por cola sin gestionarla. Conversor rehará
verificación completa antes de crear salida. Ver s073 para hashes/comando.
PS4API8080 yFTP2121 timeout en probe s076; no instalación/arranque remoto permitido.

## Próximo y cierre
Prioridad siguiente: completar conversión4B y control9B coding/conocimiento cuando
servicio vuelva. Baterías ya preparadas; no más infraestructura de evaluación
antes de intentar medir. Comparar mismoscasos9B/4Bbase/4BLoRA. No declarar experto.
Visual sigue en alcance, pendiente de port real; no sustituir vídeo por storyboard.
Conservados hashes, diferencias de arquitectura y límites memoria. Mejorado tool
existente mediante registro, sin nueva skill ni dependencia. Próximo ajuste útil:
probar enlace mínimo GGML con referencias antes de portar motor completo.
No push, runtime nativo/paquetes sin cambios, DOCXcongelado intacto; no tocar
privatekeys ni docs/audit-2026-11-21/. Cuarentenas CLOSE/INSTALL/LAUNCH/CLEAN y9090.
