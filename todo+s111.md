# Continuidad `s111` — Clonación `system_prompts_leaks`, Comparativa Anthropic y Estrategia de Prompts PS4 `9B` (`PR-93`)

- **Predecesor**: `s110` / commit `c80226b` (`PR-92`).
- **Alcance ejecutado**:
  1. **Repositorio de referencia clonado localmente fuera de Git**:
     - `G:\Dev\Projects\GarlicLLM\references\system_prompts_leaks` (`asgeirtj/system_prompts_leaks`, `--depth 1`, `2,267` archivos en disco, `799` bajo `Anthropic/`).
  2. **Medición y comparativa Anthropic (modelos pequeños/rápidos vs flagship + [GarlicLLM.md](file:///c:/Users/RobertoQ/Downloads/GarlicLLM.md))**:
     - Medidos tamaños reales desde `claude-haiku-3` (`737 B / ~184 tok`), `claude-opus-3` (`1,337 B / ~334 tok`), `claude-voice-mode` (`10,994 B / ~2,748 tok`) hasta `claude-haiku-5.5` (`446,384 B / ~111,596 tok`), `claude-opus-5.5` (`477,020 B / ~119,255 tok`) y `GarlicLLM.md` / `Claude Fable 5.2` (`453,640 B / ~113,410 tok`).
  3. **Estrategia y 3 perfiles compactos documentados** ([docs/knowledge/PROMPT-ENGINEERING-STRATEGY-s111.md](docs/knowledge/PROMPT-ENGINEERING-STRATEGY-s111.md)):
     - Definidos los presupuestos (~`150–215` tokens compatibles con `API_MAX_TEXT = 15,000 B`, KV `16K` y `keepctx`) y redactados 3 perfiles listos: `garlic_chat_tv`, `garlic_agent_tools` y `garlic_worker_rag`.

## Evidencia separada

- **`Medido (análisis local de archivos)`**:
  - Conteo real de líneas, caracteres/bytes y estructura H1/H2/tags de los `799` archivos en `references/system_prompts_leaks/Anthropic` y `c:\Users\RobertoQ\Downloads\GarlicLLM.md`.
- **`Medido (cola autónoma PS4 `PID 9392`)`**:
  - Al consultar [build/overnight-s107/status.json](build/overnight-s107/status.json): **`160/597`** tareas completadas (`331,062` tokens descargados) antes de entrar en espera `WinError 10060` en `:8080`.
- **`Pendiente (PS4 live hardware)`**:
  - Sondeo actual de disponibilidad en `:8080` y evaluación A/B live de los perfiles `garlic_agent_tools` / `garlic_worker_rag` en PS4.
