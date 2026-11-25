# Biblioteca local para el 9B de PS4

El cliente `pc/rag_assistant.py` combina SQLite FTS5 y Wikipedia offline mediante
Kiwix. La expansión bilingüe de consultas y la respuesta se ejecutan en
Qwen3.5-9B de la PS4, sin modelos alojados ni LoRAs. El PC lee archivos, busca
en índices y transmite fragmentos originales; no genera embeddings ni afirma
que esas operaciones de disco estén aceleradas por la GPU.

Esta integración pertenece al cliente de PC. No añade todavía una pantalla ni
una ruta RAG a la aplicación nativa de PS4.

## Consulta

Con Garlic LLM 9B abierto y API activa, y Kiwix escuchando solo en loopback:

```powershell
python pc/rag_assistant.py --index E:/GarlicKnowledge/index/library-v2.sqlite --kiwix-config docs/knowledge/kiwix-wikipedia-es-v1.json --domain botany --question "¿Qué función cumplen los cloroplastos?" --key-file build/hardware-s057/api-key.txt --out build/mi-consulta-nueva.json
```

El JSON conserva la respuesta, el estado de terminación, los fragmentos
originales enviados, sus metadatos y el mapa de citas cortas `[S1]` a claves
estables. La validez de un identificador no demuestra por sí sola que la cita
respalde la afirmación. Una respuesta truncada queda marcada como incompleta.
`--no-rag` permite la condición base con el mismo prompt y presupuesto.

`--rerank` añade una etapa experimental: el 9B de PS4 selecciona hasta cuatro
fragmentos de un conjunto de hasta ocho candidatos antes de responder. Solo puede
devolver números de fragmentos existentes; una selección inválida se rechaza y
se registra. No genera ni reemplaza el texto de las fuentes. Añade una llamada
y latencia, y se evalúa aparte del primer piloto congelado; no está activado
por defecto ni se presupone que mejore la calidad.

Los dominios `medicine`, `survival` y `food_preservation` excluyen Wikipedia y
fuentes de nivel superior a 2. Las fuentes históricas se excluyen por defecto;
`--historical` es una selección explícita para estudiar su época. Especificar
el dominio es necesario para aplicar la política de ese ámbito.

Kiwix autorizado: 3.8.1, `http://127.0.0.1:18080`. Usa rutas nativas de Windows
al arrancarlo; las rutas con `/` fallaron con esta distribución:

```powershell
& 'E:\GarlicKnowledge\tools\kiwix-tools-3.8.1\kiwix-serve.exe' --address=127.0.0.1 --port=18080 --threads=2 --blockexternal 'E:\GarlicKnowledge\sources\wikipedia-es-offline-202610\artifact.zim'
```

No arrancar otra instancia si ese puerto ya está en uso. El cliente comprueba
el UUID y el identificador de libro antes de leer artículos, rechaza enlaces
externos/redirecciones y limita las respuestas. La configuración conserva la
huella del ZIM verificada durante la descarga; no vuelve a calcular 13.3 GB
en cada consulta. Las citas apuntan a Wikipedia y conservan la edición offline.

## Extracción y versiones

`library-v2.sqlite`: 98 fuentes, 158,583 fragmentos, 24 dominios. De ellos,
75,099 fragmentos son no históricos; el resto permanece separado para consulta
histórica explícita. Wikipedia utiliza su índice ZIM ya construido, sin copiar
millones de artículos a SQLite.

La política `v2-pdf-text-blocks` extrae bloques de texto PDF en orden de lectura,
evitando el relleno horizontal de `get_text(sort=True)`. En 15 páginas de tres
PDF, ambos métodos conservaron el mismo multiconjunto de caracteres no blancos;
el método anterior también fusionaba algunas palabras. Esto no prueba lectura
perfecta de tablas, fórmulas, columnas ni páginas escaneadas. No se añadió OCR.
Los ZIP de documentación conservan su extracción e indentación.

La ingesta verifica los hashes originales y rechaza mezclar políticas de
extracción en un índice existente. El índice v1 y el snapshot del ensayo de
programación permanecen intactos. Los corpus, binarios y claves no se guardan
en Git. Licencias, procedencia, versiones y restricciones están en
`sources-v1.json` y en los recibos locales de cada descarga.

## Evidencia y límites

El primer par controlado de programación dio base 0/3 y RAG 1/3: SQL pasó sus
60 conjuntos de datos; C quedó truncado y nunca se ejecutó; Python falló.
Repetir con orden inverso produjo código idéntico y el mismo resultado. Son
tres problemas únicos, no seis ni una certificación de experto.

`knowledge-pair-protocol-v1.json` define ocho preguntas nuevas. El recolector
alterna base/RAG por pregunta, conserva el mismo prompt y límite de 512 tokens,
congela la huella del índice y guarda los resultados sin calificarse a sí mismo.
La latencia RAG incluye la expansión de consulta en PS4. La corrección de una
respuesta y el respaldo de sus citas deben evaluarse por separado.

El piloto previo de enriquecimiento local produjo solo 2/8 respuestas con citas
literales estrictas válidas (6/8 si se normalizaban espacios, diagnóstico
separado). Ningún resumen generado se promovió a fuente. Se priorizan textos
originales y consultas bajo demanda antes de procesar toda la biblioteca.

Siguen pendientes fuentes militares descargables autorizadas y cobertura
musical más extensa. Un HTTP 403 o un PDF sin texto no se considera ingesta
correcta. Los LoRAs, la persistencia avanzada y las integraciones con otros
modelos siguen pausados por instrucción del propietario.


El informe de s082 está en `../validation/native9b-rag-s082.json`. El ensayo
amplio no demostró mejora general: siete respuestas RAG completas frente a ocho
base, con aproximadamente 3.884 veces la latencia total. El informe conserva la
revisión por caso y las afirmaciones adicionales erróneas, sin resumir respuestas
abiertas y parcialmente correctas en una cifra engañosa de exactitud.

Tras ese ensayo se añadieron etiquetas explícitas de edición y carácter histórico
al contexto. Un smoke posterior de cloroplastos produjo una respuesta completa y
respaldada por Wikipedia offline y OpenStax; no se suma al piloto ni demuestra una
mejora general. La selección GPU corrigió la definición de madera, pero confundió
una tabla de humedad verde con rangos de saturación: sigue siendo experimental.
