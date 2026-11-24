# todo+s061.md — continuidad autoritativa
2026-11-24 America/Hermosillo. Sucede s060; sus contratos y evidencia siguen vigentes.

## Estado medido (PR-44, 6507594)
- PS4 ejecuta 1.53: OpenAPI 1.53, 15 rutas; instalada/abierta por propietario.
- Transporte FTP verificado: /data/pkg/Garlic-LLM.pkg, 41,353,216 bytes, SHA-256 d212b079bb7563c56bbb0f36fa84b6e14eec73e33960954f196777dfe95de802. Recibo build/hardware-s060/upload-153-2026-11-24.json.
- Gate caliente PASS: docs/validation/validate-153-hardware-2026-11-24.json. LoRA+MTP default, kill-switch/recovery, Sidecar 200/reload durante GPU, 401/403 negativos y firewall inválido 400 con política preservada.
- Postflight limpio: idle, arena usada 0, sin pares LoRA sobrantes, archivos de configuración restaurados. Cinco muestras flex de 30,408,704 B, deriva 0.
- Recibo frío conservado como validate-153-hardware-2026-11-24-cold.json: ok=false por rampa 34,603,008 -> 30,408,704 B, todos los gates funcionales PASS. No se oculta el fallo ni se afirma estabilidad en frío.
- Regresión inicial 64/66; api_run_test.exe bloqueado por Windows, standalone api_run_test_s061.exe 1047 checks/0 failed. Segundo fallo: mock Neural Desktop obsoleto tras PR-43; corregido a memory-query/event-emit, 2 tests PASS. No se ejecutó rerun monolítico 66/66 en s061.
- PRIVACY_HITS=0 en ambos recibos sanitizados. Sin push; docs/audit-2026-11-21/ intacta.

## Siguiente sprint
Probe FS previo a §5.6: FTP no mide fsync ni atomicidad. Preparar probe aislado que distinga aceptación de syscalls, observación de reemplazo y durabilidad real. Siguen pendientes 4B 1.18, USB-KBM/PS, q3s, sensores y otros gates de s060. CLOSE/INSTALL/LAUNCH/CLEAN y 9090 siguen en cuarentena.

## Aprendizaje y mejora
Conservar transporte, instalación, gate frío y gate caliente por separado. No hace falta otra build para el fix host del mock. Reconciliar esta continuidad con UTF-8 explícito: una edición anterior conservó estado obsoleto por mojibake y reemplazos de texto no coincidentes; el recibo JSON es la evidencia primaria.
