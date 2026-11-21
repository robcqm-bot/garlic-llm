# todo+s015.md — continuidad autoritativa

2026-11-20 (America/Hermosillo). Sucede a s014. Nota privada.

## C. Completado

- Medido en PS4: OpenAPI 1.28 y /health HTTP 200 antes del cambio manual.
- Tras el arranque manual de 1.29, el usuario reprodujo el aviso de red.
  El FTP siguió accesible y el log del arranque y reintentos registra
  `nonblocking/reuse setup failed`. Las tres comprobaciones que podían
  llegar ahí compartían mensaje. La llamada concreta sigue sin confirmar.
- 1.31 restaura SO_REUSEADDR como opcional y acepta lectura no nula de
  SO_NBIO con longitud de cuatro bytes. Sigue exigiendo activar y verificar
  el modo no bloqueante. Registra set/get, retorno, errno y, para get,
  tamaño y valor. Verificación en hardware pendiente.

## D. Límites

Sin instalación remota ni cambios en la consola. El gate de HTTP y la
cuarentena de operaciones AppMgr siguen vigentes.

## E. Artefactos

- `build/releases/Garlic-LLM-1.31-api-start.pkg` (41156608 B).
  SHA256 b93317517e98acdc92cad986291503f6458570cb4ff5193f45a8aac2528b256c.
- Log original privado en `build/api-start-1.29-hardware.log`.

## G. Siguiente

Instalar 1.31 manualmente. Confirmar versión tras activar la API y probar
/health durante una generación. Si falla, recuperar el log por FTP para
aislar set/get o bind/listen. 1.31 incluye el protocolo PR06 de 1.30.

## H. Reanudar

Leer s014 para PR06 y s013 para P1. Siguiente nota s016.
