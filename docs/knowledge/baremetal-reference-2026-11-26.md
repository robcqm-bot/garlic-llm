# Referencia bare metal aportada por el propietario

Revisión de lectura, 26 de noviembre de 2026. Repositorio:
[alesha-pro/llm.asm, fase 02](https://github.com/alesha-pro/llm.asm/tree/48feccbfd57cb669440f31ff64958d95bb8b848e/02-baremetal-os).
Se consultaron README, boot.asm y drivers.asm; revisión fijada a
`48feccbfd57cb669440f31ff64958d95bb8b848e`. Copias y hashes locales en
`build/hardware-s084/baremetal-reference/provenance.json`. No se ejecutó el código,
no se instalaron dependencias y no se cambió el runtime de la PS4.

## Qué aporta

El autor documenta un entorno mínimo en ensamblador para Qwen3-0.6B, compartiendo
el motor con su versión alojada y verificando paridad de tokens. Publica un kernel
de aproximadamente 24 KB, inferencia por CPU y pruebas en QEMU/KVM y Proxmox.
Sus cifras de velocidad, paridad y arranque son resultados del autor, no pruebas
reproducidas por Garlic. El tamaño del ELF no incluye los pesos, el KV-cache ni
toda la memoria de ejecución.

Es un precedente concreto del diseño de un runtime de inferencia con una plataforma
mínima debajo. Es reutilizable como método: separar motor y plataforma, mantener
una referencia funcional y probar paridad antes de medir rendimiento.

## Diferencias que impiden un port directo a nuestra PS4

- El arranque comprueba AVX2 y FMA, además de AVX/XSAVE/F16C. Jaguar no dispone de
  AVX2/FMA; habría que sustituir el camino de cómputo CPU. Véanse
  [boot.asm](https://github.com/alesha-pro/llm.asm/blob/48feccbfd57cb669440f31ff64958d95bb8b848e/02-baremetal-os/boot.asm)
  y la [tabla de instrucciones de AMD, GDC2024](https://gpuopen.com/download/GDC2024_AMD_Ryzen_Processor_Software_Optimization.pdf).
- Usa Multiboot y controladores de PC para COM1, VGA, PS/2 y temporización.
  [drivers.asm](https://github.com/alesha-pro/llm.asm/blob/48feccbfd57cb669440f31ff64958d95bb8b848e/02-baremetal-os/drivers.asm)
  no proporciona la integración de GPU GCN, vídeo, almacenamiento y red que Garlic
  necesitaría en PS4.
- El mapa inicial de identidad cubre 0–4 GiB; no demuestra acceso al conjunto de
  memoria que querríamos aprovechar en la consola.
- Qwen3-0.6B y nuestro Qwen3.5-9B no son el mismo modelo ni una carga comparable.
  No trasladar sus tok/s al 9B de PS4.

## Hipótesis y prueba útil futura

Nuestra ventaja sería reutilizar el motor y los shaders GCN de Garlic; el trabajo
pendiente sería operar el hardware sin depender de los servicios actuales de
Orbis. La primera prueba relevante sería una transferencia controlada a un entorno
mínimo, un cálculo GCN de resultado conocido y una medición real del mapa de memoria
utilizable, antes de intentar el modelo completo.

La recuperación de dos GB completos sigue siendo hipótesis: este repositorio no
la mide en PS4. Tampoco establece arranque autónomo de Garlic desde encendido.
Esta lectura no modifica la prioridad vigente de terminar la comparación RAG.
