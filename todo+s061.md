# todo+s061.md â€” continuidad autoritativa
2026-11-24 America/Hermosillo. Sucede s060; conservar sus contratos y evidencia. EN CURSO.

## Estado medido
- Ãšltima versiÃ³n validada en PS4: 1.52 (s060, PR-39/41/43). No se afirma instalaciÃ³n de 1.53.
- 1.53 subido por FTP a `/data/pkg/Garlic-LLM.pkg`: 41,353,216 bytes; SHA-256 d212b079bb7563c56bbb0f36fa84b6e14eec73e33960954f196777dfe95de802. Descarga completa posterior idÃ©ntica. Recibo local: `build/hardware-s060/upload-153-2026-11-24.json`.
- FTP disponible tras activaciÃ³n del propietario. API 8080 rechaza conexiÃ³n en comprobaciÃ³n posterior: instalaciÃ³n/arranque PENDING_MANUAL; validaciÃ³n PENDING_HARDWARE.
- Standalone `api_run_test_s061.exe`: 1047 checks, 0 failed.

## Siguiente acciÃ³n
1. InstalaciÃ³n manual desde GoldHEN Package Installer y arranque Garlic; CLOSE/INSTALL/LAUNCH/CLEAN y 9090 siguen en cuarentena.
2. Reproducción: ejecutar `python pc/validate_153_hardware.py --sanitized-out docs/validation/validate-153-hardware-2026-11-24.json` desde la raÃ­z del repo. El validador ya implementa LoRA+MTP default, kill-switch y sidecar reload/200 con restauraciÃ³n de archivos.
3. Solo tras gates medidos, continuar pendientes de s060: 4B 1.18, probe FS previo a Â§5.6, USB-KBM/PS, q3s y experimentos fÃ­sicos. No marcar PASS sin consola.

## Cierre y aprendizaje
La subida verificada no prueba instalaciÃ³n ni arranque: conservar recibo de transporte separado de OpenAPI y gates. El procedimiento existente basta; no se crea skill ni automatizaciÃ³n. PrÃ³ximo ajuste Ãºtil: cerrar los gates 1.53 antes de generar otra versiÃ³n.
