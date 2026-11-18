# Diagnóstico dentro de un mismo arranque (1.24)

El perfil adaptativo v1 no supera el Gate. Antes de calibrarlo, hay que separar
la variación entre arranques del efecto de la política. El fijo restaurado también
produjo `3` en tres peticiones max_tokens=1; el cambio de primer token no es
exclusivo del modo adaptativo. Autotune sigue siendo una hipótesis sin confirmar.

Fixture de propietario, leída sólo al comenzar cada petición API:

- `/data/garlic_bench_mode.txt`: `normal`, `fixed` o `adaptive`, con blancos
  opcionales, máximo32 bytes. Ausente conserva la configuración de arranque.
- `/data/garlic_bench_adaptive.txt`: configuración completa de11 claves,
  máximo4096 bytes; sólo necesaria para `adaptive`. No habilita adaptación en UI.
- Archivo inválido produce503 `invalid_bench_config`, antes de tomar pantalla
  o referencia LoRA. Head no disponible produce503 `bench_unavailable`.
- El override se aplica tras engine_reset y antes de prefill. El próximo reset
  restaura la política de arranque; no se modifican los archivos de producción.
- `bench_mode_normal`, `bench_mode_fixed`, `bench_mode_adaptive` cuentan intentos
  aplicados, incluso si prefill falla. El log registra el token tras prefill.

Ejecutar con uso exclusivo de la API, Garlic abierto y sin reiniciar durante la
comparación. El orquestador alterna el orden por ronda, verifica contadores,
guarda checkpoints y restaura/verifica ambos archivos en finally. Un apagado
abrupto del PC puede interrumpir finally: el reporte conserva los bytes originales
en hexadecimal para recuperación. Un error de restauración deja complete=false.

```powershell
python pc/bench_modes.py --prefill-only --runs 3 --scenarios long_context --adaptive-config docs/bench/2026-11-18-adaptive-v1-config.txt --out docs/bench/same-launch-prefill.json
```

Primero comprobar igualdad de token fijo/adaptativo bajo el mismo arranque;
normal puede usar otro camino de batching. Luego comparar respuestas greedy
completas y rendimiento con muestras suficientes. No sustituye equivalencia
distribucional, temperatura ni la auditoría contractual pendiente.

La versión1.23 ignora estos archivos; el orquestador debe abortar al faltar el
contador. El PKG1.24 completo conserva los cinco modelos. No instalar un PKG
pequeño sobre la instalación cuyos modelos sólo existen en app0.

## Secuencia de interpretación antes de calibrar

1. Prefill: comparar tres repeticiones T0/max_tokens1 por modo; guardar log de
   tokens prefill y textos. Si fijo/adaptativo divergen dentro del mismo arranque,
   detener calibración y localizar esa divergencia antes de tocar sampling.
2. Greedy completo: repetir contexto largo y carga repetitiva por modo. Igualdad
   de un primer token no prueba igualdad de la secuencia ni distribución.
3. Rendimiento: comparar matriz completa con condiciones intercaladas y mismas
   semillas; no promover una política por una sola ronda corta.

La evidencia v1 localiza dos costes a investigar: en repetitivo hubo74 aumentos
y60 reversiones; en impredecible28/30 peticiones terminaron en fallback. Son
resultados observados del perfil probado, no prueba de la causa. Una ventana
más larga, más warmup o evitar trials repetidos son hipótesis de calibración;
todavía no se selecciona un perfil v2 ni se atribuye mejora a esos cambios.
