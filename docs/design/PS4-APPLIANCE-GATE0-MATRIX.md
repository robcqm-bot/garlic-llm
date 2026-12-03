# Gate 0 — Matriz de compatibilidad PS4 × firmware × Linux headless (`kexec`)

Documento de ejecución del **Gate 0** definido en [rfc-ps4-inference-appliance.md](rfc-ps4-inference-appliance.md) (`P1-07`, 2026-12-03).

> **Regla de evidencia**: este documento clasifica únicamente compatibilidad documentada para entrada `kexec` / payloads públicos y arquitectura de *southbridge*. La velocidad y el margen exacto de memoria utilizable en Linux siguen sin medirse en consola (`Pendiente` de Gate 1 y Gate 2).

## 1. Matriz de hardware (Modelos × Southbridge × Árbol de kernel Linux)

| Familia de consola | Códigos de modelo | Southbridge | Rama / árbol Linux requerido | Red / BT relevante | Notas para uso *headless* |
|---|---|---|---|---|---|
| PS4 Fat (lanzamiento / revisión 1) | `CUH-10xx`, `CUH-11xx` | **Aeolia** | `aeolia-belize` (p. ej. `5.15`, `6.x`, `7.0.x`) | Ethernet Aeolia + Marvell SD8797 | Soporte más maduro en árboles PS4 Linux; Ethernet cableado funcional con parches Aeolia |
| PS4 Fat (revisión 2) / Slim temprana | `CUH-12xx`, `CUH-20xx`, `CUH-21xx` | **Belize** | `aeolia-belize` | Ethernet Belize + Marvell/Torus | Comparte familia de parches con Aeolia; requiere `bzImage` actualizado para PCIe/Ethernet |
| PS4 Slim tardía | `CUH-22xx` | **Baikal** / `Baikal-B1` | `baikal` (`_baikal` `bzImage` específico) | Ethernet Baikal + MediaTek MT7668 | Requiere árbol Baikal dedicado; un kernel Aeolia/Belize falla al inicializar periféricos/pantalla |
| PS4 Pro temprana | `CUH-70xx` | **Belize** | `aeolia-belize` | Ethernet Belize | 8 GiB GDDR5 + 1 GiB DDR3 adicional para sistema (dependiendo de parches GPU/VRAM) |
| PS4 Pro revisada | `CUH-71xx`, `CUH-72xx` | **Baikal** | `baikal` (`_baikal` `bzImage` específico) | Ethernet Baikal + MT7668 | Requiere kernel Baikal dedicado |

*(Nota: la consola del proyecto es una PS4 Base/Slim en `fw 13.508.001`; no se ha registrado su código `CUH-xxxx` exacto en el repo, por lo que su southbridge puede ser Aeolia, Belize o Baikal según revisión física de placa.)*

## 2. Matriz por versión de firmware (`kexec` / payload Linux público)

| Firmware PS4 | Vector de entrada / payload público | Soporte `kexec` / Linux *headless* | Estado |
|---|---|---|---|
| `5.05`, `6.72`, `9.00` | WebKit + kernel exploit maduro (`BinLoader` / GoldHEN) | **yes** — payloads `ps4-linux` históricos y modernos probados en Aeolia/Belize/Baikal | Maduro |
| `11.00` | PPPwn + loaders `ps4-linux` (`ArabPixel/ps4-linux-payloads`) | **yes** — ampliamente soportado por la comunidad con `bzImage` acorde a southbridge | Maduro |
| `12.02` | Payloads portados en colecciones comunitarias | **yes** / comunitario según loader | Soportado |
| `12.50` / `12.52` | PSFree / BinLoader + payloads `kexec` portados | **yes** (dependiente del southbridge correcto) | Soportado |
| `13.00` | WebKit / entradas públicas recientes + `kexec` | **experimental / yes** en colecciones actualizadas (`13.00` reportado en loaders AIO) | Experimental |
| `13.02` | Entradas iniciales WebKit / parches de pantalla negra | **experimental** (requiere payload específico y varía según modelo/southbridge) | Experimental |
| **`13.50` (`13.508.001`, consola del proyecto)** | **Sin payload público `kexec` estable ni cadena kernel abierta** | **no public kexec** (sin exploit kernel público automatizado para lanzar Linux hoy) | **Bloqueado (NO-GO)** |

## 3. Veredicto Gate 0 para el proyecto

- **Consola actual del proyecto (`PS4 Base/Slim`, `fw 13.508.001`)**: **`NO-GO` para Gate 1 hoy**.
  - Sin cadena `kexec` pública estable en `13.50`, no es posible arrancar un kernel Linux mínimo desde esta consola sin infraestructura o vulnerabilidad de kernel no pública.
  - Garlic LLM debe permanecer sobre **Orbis OS + GoldHEN** como ruta soportada (mientras se respetan todas las restricciones operativas vigentes: **nunca** enviar ELFs al puerto `9090` ni operar payloads fuera de cuarentena).
- **Criterio exacto de reapertura hacia Gate 1**:
  1. Disponer de una consola secundaria en firmware **`<= 13.00`** (preferentemente `9.00` o `11.00`) con `CUH-xxxx` y southbridge identificados, **o**
  2. Publicación comunitaria verificada y estable de cadena `kexec` para **`13.50`** con confirmación en la revisión de placa correspondiente.
- **Mientras tanto en Orbis OS**: cualquier ganancia de capacidad sigue viniendo de optimizaciones dentro del presupuesto `4,512 MiB` (p. ej. offload de voz T3 `+320 MiB`, ajuste de KV `+120 MiB`, streaming/desactivación LoRA).

## 4. Referencias técnicas

- Parches Radeon/Liverpool de fail0verflow: https://github.com/fail0verflow/ps4-radeon-patches
- Payloads Linux PS4 (`kexec` loaders): https://github.com/ArabPixel/ps4-linux-payloads
- Notas de hardware y southbridges (postmarketOS): https://wiki.postmarketos.org/wiki/Sony_Playstation_4_(sony-ps4)
- RFC del proyecto: [rfc-ps4-inference-appliance.md](rfc-ps4-inference-appliance.md)
