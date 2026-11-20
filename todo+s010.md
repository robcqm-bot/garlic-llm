# todo+s010.md — continuidad Garlic LLM

**Sucesor autoritativo: todo+s011.md (2026-11-19).**

2026-11-18 (noche), autoritativo. Predecesor s009. Repo:
`G:\Dev\Projects\GarlicLLM\garlic-llm`, HEAD `8dfc535`. Ignorar
CONTINUA_AQUI.md. Proyectos hermanos: `..\ps4-remote-update` (sin git,
decisión pendiente del propietario) y `..\usb-kbm-ps4` (HEAD `8c5ce99`).

## C. Completado

- **Traza de política** (s009 §G.1) commiteada `7de4272`: spec_trace +
  sc_trace_copy + spec_policy_trace + fotografía JSON única
  `type=spec_policy` tras cada petición adaptativa (nunca log síncrono
  en decode), request_id en bench, pc/policy_trace.py, 48 checks.
- **Entrada nativa USB** commiteada `bbc1a29`: input_map portable +
  input_usb (libSceKeyboard/SceMouse dinámicas) + puntero y teclado en
  chat, 291 checks. Doc: docs/native-usb-input.md.
- **Guard de coexistencia** commiteado `8dfc535`: con
  `/data/usb_kbm.running` el backend nativo difiere aperturas (re-check
  ≤1 Hz, log una vez). El 1.24 instalado NO lo lleva; el PKG nuevo sí.
- Suite **10/10 PASS, 958 checks**; bench --selftest PASS; ELF/PKG
  app-only reconstruidos: 41,156,608 bytes,
  sha256 `9348eb902d28ef84c7dd23402aa2742eda97d26271e395f7beb50248e1c4fce1`.
- **Orquestador de actualización sin intervención** en
  `..\ps4-remote-update`: payload one-shot `garlic-deploy.bin`
  (79,441 bytes, sha256 `0d7f11e8...`, manifest en build/) con ops
  PROBE/MIGRATE/VERIFY/CLOSE/INSTALL/LAUNCH y `host/deploy_garlic.py`
  (update completo: probe→close guardado→upload con read-back hash→
  INSTALL con espera BGFT→launch→health). Suite hermana verde: 3 tests
  C + selftest de consola falsa + cross-check de 15 vectores wire
  contra gu_parse real. README.md con uso y guardas.
- **Puente KBM systemwide** en `..\usb-kbm-ps4` commiteado `8c5ce99`:
  servicio opt-in HID boot→DS4 virtual (juegos y menús), probes ELF/raw
  con manifest de fuentes, helper `host/usb_kbm_console.py`
  (send/log/stop/resume/running + selftest integrado a build.sh test).
  Artefactos: build/ps4/USB-KBM.elf, USB-KBM-Probe.elf,
  raw-probe/USB-KBM-Probe.bin.

## D. Evidencia y decisiones

- **Primer contacto hardware del despliegue (2026-11-18 noche)**: la
  mitad FTP quedó validada en la consola real — `/data/garlic_deploy/`
  creado, `request.bin` PROBE byte-perfecto (512, magic, paddings,
  nonce) y `expected.json` coherentes, subidos con read-back. El push a
  BinLoader falló: **9090 quedó abajo** tras un sondeo de alcanzabilidad
  con connect+close vacío (abierto antes del sondeo, rechazando después).
  Causalidad probable, NO reproducida — etiquetar como probable hasta una
  confirmación; regla operativa ya escrita en ambos proyectos: jamás
  sondear 9090 sin enviar un payload. Recuperación: reactivar BinLoader
  en GoldHEN desde la consola; el request.bin ya está en su sitio, el
  probe es un solo comando.
- Nada del despliegue remoto ni del puente ha corrido entero en la PS4. Orden
  de validación en hardware (no cerrar por tests host):
  1) `python host/deploy_garlic.py probe` (primera corrida del payload;
     solo escribe result.json), 2) despliegue del eboot nuevo con
     `update ... --launch` (los 5 modelos ya verificados en /data hacen
     seguro el PKG app-only; el payload lo verifica y aborta si no),
  3) entrada nativa de Garlic (foco/dispositivos), 4) probe KBM solo
     inventario, 5) servicio KBM opt-in según
     `usb-kbm-ps4/docs/USB-KBM-EXPERIMENTAL.md`.
- La traza de política exige medir perturbación en hardware antes de
  comparar con datos 1.24 (docs/bench/policy-trace.md).
- Marcadores acordados Garlic↔puente: `/data/usb_kbm.running` (puente
  vivo) y `/data/usb_kbm.stop` (parada); Garlic nuevo los honra.
- ps4-remote-update NO es repo git (contiene clones de terceros en
  tools/); decisión de versionado pendiente del propietario.

## E. Artefactos y fiabilidad

- garlic-llm: build/chat/IV0000-...pkg (hash arriba) NO instalado; el
  1.24 instalado sigue siendo binario `49d24d7` (sin entrada nativa, sin
  traza, sin guard). No sobrescribir a mano con PKG pequeño: usar el
  orquestador, que exige modelos verificados.
- Suite completa de los tres proyectos verde hoy (958 + 128 C + selftest
  + 15 wire + 676 KBM checks).
- Incidencia s009 vigente: HTTP sin respuesta tras inactividad, sin
  causa raíz; recuperar con L3, no reiniciar consola.

## G. Trabajo siguiente

1. Validación hardware en el orden de §D; con cada Gate cerrado,
   etiquetar Medido en los reportes. Nada se declara soportado antes.
2. Tras `probe` real: decidir si el flujo update necesita ajustes de
   tiempos FTP/BGFT observados.
3. Perturbación de la traza (petición con/sin emisión) antes de usarla
   para diagnóstico de fallback.
4. Pendientes históricos: Gates rendimiento/distribución/térmica,
   auditoría contractual externa (cuota), LoRA sin arena 64 MiB en
   9B+voz.

## H. Reanudar

PS4 192.168.137.2, FTP anónimo 2121, API 8080, BinLoader 9090 (nunca
HTTP para payloads). No reposo. Consola en fijo K2, Garlic 1.24. Zig
0.13/OpenOrbis/.NET locales; `git -c safe.directory=...`; sólo commits
locales, sin push autorizado. **Sync al USB pendiente: D: no estaba
montado al cerrar** — al reconectar el stick PS4-JB, sincronizar
garlic-llm (8dfc535) y actualizar el paquete completo si el propietario
lo pide. Leer este archivo primero.
