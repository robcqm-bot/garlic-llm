# PR-06: protocolo de pantalla categórica, v1

Este es un plan estadístico offline, no una campaña autorizada ni un cierre del
Gate GPU. Antes de recolectar falta un manifiesto de campaña y un recolector que
registre procedencia. No usar el benchmark actual sin adaptarlo: su seed por
defecto es 1. Las 30 corridas del benchmark de rendimiento no alcanzan para este
criterio de equivalencia categórica.

## Hipótesis fijadas antes de los datos

- Escenarios: los cinco de `bench.SCENARIOS`, con prompt, temperatura y presupuesto
  de tokens incluidos íntegramente en el plan JSON. Cualquier cambio obliga a
  registrar otra versión antes del muestreo.
- Brazos: normal, fijo y adaptativo. Se compara fijo-normal y adaptativo-normal.
- Clasificador: producto de finish_reason (stop, length, other) y primer punto
  de código de la respuesta (empty, ASCII letra, ASCII dígito, other). No quitar
  espacios, normalizar ni escoger categorías después de mirar resultados.
- Son 12 categorías excluyentes por respuesta, 5 escenarios y 2 comparaciones:
  M=120 diferencias de proporciones. La unidad es una respuesta, no cada token.
- Margen absoluto por celda: delta=0.05. Error familiar alpha=0.05. Potencia
  conjunta objetivo >=80% cuando todas las diferencias verdaderas son cero.
  No se promete esa potencia para diferencias cercanas al margen.
- Las respuestas deben ser conjuntamente independientes dentro y entre brazos,
  con condiciones idénticas dentro de cada brazo. No parear semillas ni repetir
  seed=1. Política propuesta: sorteo independiente uniforme uint32 con reemplazo
  por petición; una colisión aleatoria no se elimina ni se vuelve a sortear.
  Esto define el experimento sobre semillas; no prueba que el RNG GPU sea correcto.

## Cálculo reproducible

Para n respuestas independientes por brazo y categoría Bernoulli, la diferencia
empírica Dhat satisface P(|Dhat-D|>=r) <= 2 exp(-n r²). La unión sobre M celdas
da r_alpha=sqrt(log(2M/alpha)/n). Se declara cumplida la cota categórica únicamente
si abs(Dhat)+r_alpha < delta para todas las celdas.

Para planificar potencia conjunta a diferencias cero, r_beta usa beta=0.20.
Elegir n con r_alpha+r_beta < delta garantiza probabilidad >=1-beta de cumplir
todas las cotas, bajo los supuestos. El script calcula n=12430, es decir 186450
peticiones. Es conservador y exige evaluar el coste antes de cualquier campaña.
No reducir n ni modificar categorías tras ver resultados; un plan alternativo
debe justificarse y congelarse antes de obtener sus datos.

## Herramienta local

```text
python pc/sampling_protocol.py --selftest
python pc/sampling_protocol.py --plan-out build/sampling-plan.json
python pc/sampling_protocol.py --plan build/sampling-plan.json --counts counts.json --out screen.json
```

El evaluador exige el plan exacto soportado y su SHA256 canónico, los cinco
escenarios, los tres modos, todas las categorías y exactamente n observaciones
por brazo. Rechaza conteos negativos, bool, fraccionarios, incompletos o excesivos.
El JSON de conteos tiene schema_version=1, plan_sha256 y counts, donde counts
anida escenario -> modo -> categoría -> entero. No interpreta archivos remotos.

Siempre publica provenance_verified=false y gpu_gate_closed=false: los agregados
no acreditan independencia, semilla, ausencia de errores, modelo o condiciones.
Una cota no cumplida significa que esta pantalla no demuestra equivalencia;
no significa por sí sola que la distribución sea distinta. Una cota cumplida solo
cubre estas categorías gruesas, nunca la distribución completa de secuencias.

## Antes de una futura colección

Congelar hashes del plan, modelo, tokenizer, kernels y configuración, versión de
app, consola/firmware, orden intercalado y política de semillas. Conservar registros
por request_id: seed, escenario, modo confirmado, texto/finish_reason, errores y
condiciones. Restablecer el contexto de conversación por muestra. No sustituir
errores ni descartar respuestas: si hay fallo, detener la campaña y registrar el
motivo; no cerrar el criterio con una selección de éxitos. Verificar primero
que las respuestas caben sin truncamiento de transporte. Los conteos se derivarán
de esos registros mediante el clasificador congelado, no manualmente tras observar.

La auditoría del sampler, RNG, aceptación/residual y commit de cachés GPU sigue
siendo necesaria. Esta pantalla complementa el oráculo exacto de probabilidades
conocidas y la futura evidencia GPU; no los reemplaza.

## Aprendizaje y mejora del flujo

Calcular tamaño/potencia antes de medir revela experimentos demasiado costosos.
No reutilizar automáticamente un harness de rendimiento para inferencia estadística:
su semilla fija y unidad de observación pueden invalidar el análisis. Los dos
helpers offline de sampling forman parte de `python tests/run.py` para no olvidar
sus verificaciones. No se necesita otra skill para este procedimiento acotado.
