"""Deterministic rule-based intent and domain router (P2-01 / P0-01); never grants permissions."""
from __future__ import annotations

import argparse
import json
import re
import time
import unicodedata

CORPUS_DOMAINS = (
    'administration',
    'agriculture',
    'architecture',
    'arts',
    'basic_technology',
    'botany',
    'carpentry',
    'catholicism',
    'cooking',
    'culture',
    'electronics',
    'engineering',
    'finance',
    'food_preservation',
    'history',
    'medicine',
    'music',
    'nutrition',
    'pop_culture',
    'programming',
    'science',
    'survival',
)

CRITICAL_DOMAINS = frozenset(('medicine', 'survival', 'food_preservation'))
MIN_DOMAIN_SCORE = 2
AMBIGUITY_MARGIN = 1


def normalize_text(text: str) -> str:
    """Lowercase and strip combining diacritics for deterministic bilingual matching."""
    decomposed = unicodedata.normalize('NFKD', text.lower())
    stripped = ''.join(ch for ch in decomposed if unicodedata.category(ch) != 'Mn')
    return re.sub(r'\s+', ' ', stripped).strip()


def _word_rules(domain: str, terms: tuple[tuple[str, int], ...]) -> tuple[tuple[re.Pattern[str], int, str], ...]:
    compiled = []
    for phrase, weight in terms:
        norm = normalize_text(phrase)
        escaped = re.escape(norm).replace(r'\ ', r'\s+')
        compiled.append((re.compile(r'(?<![a-z0-9_])' + escaped + r'(?![a-z0-9_])'), weight, f'{domain}:{norm}'))
    return tuple(compiled)


DOMAIN_RULES: dict[str, tuple[tuple[re.Pattern[str], int, str], ...]] = {
    'administration': _word_rules('administration', (
        ('foda', 4), ('swot', 4), ('analisis foda', 5), ('fortaleza', 2), ('fortalezas', 2),
        ('debilidad', 2), ('debilidades', 2), ('amenazas', 2), ('oportunidades', 1),
        ('estrategia empresarial', 4), ('gestion empresarial', 4), ('planificacion estrategica', 4),
        ('cadena de suministro', 3), ('supply chain', 3), ('competidor', 3), ('cuota de mercado', 3),
        ('market share', 3), ('organigrama', 3), ('liderazgo organizacional', 3),
        ('administracion de empresas', 4), ('recursos humanos', 3), ('kpi', 3),
        ('ventaja competitiva', 3), ('competitive advantage', 3),
    )),
    'agriculture': _word_rules('agriculture', (
        ('agricultura', 4), ('agronomia', 4), ('cultivo', 3), ('cultivos', 3), ('cosecha', 3),
        ('fertilizante', 4), ('fertilizantes', 4), ('suelo agricola', 4), ('nutricion del suelo', 4),
        ('labranza', 4), ('riego', 3), ('irrigacion', 3), ('leguminosas', 3), ('fijacion de nitrogeno', 3),
        ('fao', 4), ('ahorrar para crecer', 4), ('agroecologia', 4), ('rotacion de cultivos', 4),
        ('plagas agricolas', 3), ('crop yield', 3), ('soil fertility', 4), ('mineral fertilizer', 4),
    )),
    'architecture': _word_rules('architecture', (
        ('arquitectura', 4), ('ventilacion natural', 4), ('efecto chimenea', 4),
        ('stack ventilation', 4), ('infiltracion de aire', 4), ('envolvente termica', 4),
        ('edificio', 2), ('edificios', 2), ('fachada', 3), ('transmitancia termica', 3),
        ('puente termico', 4), ('diseno pasivo', 4), ('passive cooling', 4),
        ('iluminacion natural', 3), ('daylighting', 3), ('ashrae', 3),
        ('thermal mass', 3), ('masa termica', 3), ('climatizacion de edificios', 3),
    )),
    'arts': _word_rules('arts', (
        ('artes visuales', 4), ('teoria del color', 4), ('saturacion', 3), ('matiz', 3),
        ('tono', 2), ('brillo', 2), ('luminosidad', 2), ('pintura', 3), ('escultura', 3),
        ('perspectiva lineal', 4), ('claroscuro', 4), ('chiaroscuro', 4),
        ('composicion visual', 4), ('circulo cromatico', 4), ('acuarela', 3), ('oleo', 3),
        ('grabado', 2), ('barroco', 2), ('renacimiento', 2), ('impresionismo', 3),
        ('color theory', 4), ('hue', 3),
    )),
    'basic_technology': _word_rules('basic_technology', (
        ('malware', 4), ('fileless', 4), ('antivirus', 4), ('ram', 2), ('disco duro', 3),
        ('ciberseguridad', 4), ('ransomware', 4), ('troyano', 3), ('phishing', 4),
        ('cortafuegos', 3), ('cifrado', 3), ('navegador web', 3), ('sistema operativo', 2),
        ('usb', 2), ('wifi', 3), ('bluetooth', 3), ('correo electronico', 2),
        ('copia de seguridad', 3), ('backup', 2), ('router domestico', 3),
        ('contrasena', 2), ('autenticacion', 3),
    )),
    'botany': _word_rules('botany', (
        ('botanica', 4), ('gametofito', 4), ('esporofito', 4), ('alternancia de generaciones', 4),
        ('xilema', 4), ('floema', 4), ('cloroplasto', 4), ('cloroplastos', 4), ('fotosintesis', 4),
        ('estomas', 4), ('esporas', 3), ('ploidia', 4), ('haploide', 3), ('diploide', 3),
        ('angiospermas', 4), ('gimnospermas', 4), ('clorofila', 4), ('meristemo', 4),
        ('polinizacion', 3), ('germinacion', 3), ('traqueidas', 4), ('tubos cribosos', 4),
        ('plantas', 1), ('raices', 1),
    )),
    'carpentry': _word_rules('carpentry', (
        ('carpinteria', 4), ('madera', 3), ('punto de saturacion de la fibra', 5),
        ('humedad de la madera', 4), ('agua ligada', 4), ('agua libre', 4),
        ('contraccion de la madera', 4), ('alabeo', 4), ('cepillo de carpintero', 4),
        ('ensamblaje de madera', 4), ('cola de milano', 4), ('espiga y mortaja', 4),
        ('barniz', 3), ('lijado', 3), ('aserrado', 3), ('ebanisteria', 4),
        ('lumber', 3), ('woodworking', 4), ('fiber saturation point', 5),
    )),
    'catholicism': _word_rules('catholicism', (
        ('catecismo', 4), ('compendio del catecismo', 5), ('iglesia catolica', 4),
        ('espiritu santo', 4), ('dones del espiritu santo', 5), ('sacramentos', 4),
        ('sacramento', 4), ('eucaristia', 4), ('bautismo', 4), ('confirmacion', 2),
        ('magisterio', 3), ('tradicion apostolica', 4), ('papa', 2), ('enciclica', 4),
        ('evangelio', 3), ('liturgia', 4), ('pecado original', 4), ('teologia catolica', 4),
        ('concilio vaticano', 4),
    )),
    'cooking': _word_rules('cooking', (
        ('cocina', 3), ('cocinar', 3), ('coccion', 3), ('receta', 3), ('frijoles', 3),
        ('hervir', 3), ('hornear', 3), ('saltear', 4), ('sofreir', 4), ('marinar', 4),
        ('sarten', 3), ('olla', 3), ('caldo', 3), ('guiso', 3), ('harina', 3),
        ('levadura', 3), ('amasar', 4), ('escabeche', 3), ('good and cheap', 4),
        ('escurrir', 2), ('condimentar', 3), ('remojar', 3),
    )),
    'culture': _word_rules('culture', (
        ('cultura', 3), ('mitologia', 4), ('folclore', 4), ('patrimonio cultural', 4),
        ('literatura', 3), ('filosofia', 3), ('linguistica', 3), ('antropologia', 4),
        ('costumbres', 3), ('tradicion popular', 3), ('idioma', 2), ('escritura cuneiforme', 4),
        ('epopeya', 4), ('cervantes', 3), ('homero', 3), ('unesco', 3),
    )),
    'electronics': _word_rules('electronics', (
        ('electronica', 4), ('condensador', 4), ('condensadores', 4), ('capacitor', 4),
        ('capacitores', 4), ('capacitancia', 4), ('microfaradios', 4), ('faradios', 4),
        ('resistor', 4), ('resistencia electrica', 4), ('ley de ohm', 5), ('kirchhoff', 4),
        ('transistor', 4), ('diodo', 4), ('mosfet', 4), ('inductor', 4), ('circuito', 3),
        ('circuitos', 3), ('voltaje', 3), ('amperaje', 3), ('corriente continua', 4),
        ('corriente alterna', 4), ('semiconductor', 4), ('multimetro', 3),
    )),
    'engineering': _word_rules('engineering', (
        ('ingenieria', 3), ('pid', 4), ('controlador pid', 5), ('integral windup', 5),
        ('back calculation', 4), ('actuador', 4), ('valvula de control', 4),
        ('lazo cerrado', 4), ('retroalimentacion', 3), ('punto de consigna', 4),
        ('setpoint', 4), ('termodinamica', 3), ('mecanica de fluidos', 4),
        ('resistencia de materiales', 4), ('esfuerzo cortante', 4), ('momento flector', 4),
        ('numero de reynolds', 4), ('bomba centrifuga', 4), ('engranaje', 3),
    )),
    'finance': _word_rules('finance', (
        ('finanzas', 4), ('bono', 4), ('bonos', 4), ('cupon', 4), ('valor nominal', 4),
        ('rendimiento requerido', 4), ('tasa de interes', 4), ('interes compuesto', 4),
        ('interes simple', 4), ('valor presente', 4), ('tasa interna de retorno', 4),
        ('tir', 3), ('van', 3), ('inflacion', 3), ('amortizacion', 4), ('yield to maturity', 4),
        ('ytm', 4), ('prima sobre el nominal', 4), ('dividendo', 3), ('accion', 1),
        ('capitalizacion', 3), ('flujos de efectivo', 4), ('cash flow', 4),
    )),
    'food_preservation': _word_rules('food_preservation', (
        ('usda', 4), ('envasadora', 4), ('conservacion de alimentos', 5), ('enlatado', 4),
        ('frascos calientes', 4), ('reapretar las tapas', 5), ('junta de goma', 4),
        ('bano de agua hirviendo', 4), ('autoclave', 4), ('baja acidez', 4),
        ('clostridium botulinum', 5), ('botulismo', 4), ('ph 4.6', 4), ('ph critico', 4),
        ('esterilizacion a presion', 4), ('pasteurizacion', 4), ('deshidratacion de alimentos', 4),
        ('fermentacion alimentaria', 4), ('sellado al vacio', 4), ('curado de carnes', 4),
        ('home canning', 5), ('canning', 3),
    )),
    'history': _word_rules('history', (
        ('historia', 3), ('carta magna', 4), ('magna carta', 4), ('rey juan', 4),
        ('edad media', 4), ('imperio romano', 4), ('revolucion industrial', 4),
        ('revolucion francesa', 4), ('guerra mundial', 4), ('tratado de versalles', 4),
        ('siglo', 2), ('monarquia', 3), ('vasallos', 3), ('feudalismo', 4),
        ('independencia', 2), ('antigua grecia', 4), ('mesopotamia', 4),
        ('babilonia', 4), ('hammurabi', 5), ('codigo de hammurabi', 6),
        ('plebeyos', 3), ('antiguo egipto', 4), ('imperio azteca', 4), ('sumeria', 4),
    )),
    'medicine': _word_rules('medicine', (
        ('medicina', 4), ('glucosa', 4), ('glucemia', 4), ('hemoglobina glicosilada', 5),
        ('hba1c', 5), ('a1c', 4), ('diabetes', 4), ('prediabetes', 4), ('insulina', 4),
        ('hipertension', 4), ('presion arterial', 4), ('diagnostico', 3), ('tratamiento', 2),
        ('sintomas', 3), ('infeccion', 3), ('antibiotico', 4), ('vacuna', 4),
        ('medlineplus', 4), ('glucosa en ayunas', 4), ('paciente', 2), ('clinico', 2),
    )),
    'music': _word_rules('music', (
        ('musica', 4), ('escala menor', 4), ('escala mayor', 4), ('menor armonica', 4),
        ('menor melodica', 4), ('acorde', 4), ('intervalo', 3), ('tonica', 4),
        ('dominante', 3), ('subdominante', 3), ('armadura', 4), ('compas', 3),
        ('partitura', 4), ('semitono', 4), ('sostenido', 3), ('bemol', 4),
        ('arpegio', 4), ('contrapunto', 4), ('solfeo', 4), ('octava', 3),
    )),
    'nutrition': _word_rules('nutrition', (
        ('nutricion', 4), ('macronutrientes', 5), ('macronutriente', 5),
        ('micronutrientes', 5), ('micronutriente', 5), ('vitaminas', 3), ('minerales', 2),
        ('carbohidratos', 4), ('proteinas', 3), ('grasas saturadas', 4), ('calorias', 4),
        ('fibra dietetica', 4), ('indice glucemico', 4), ('aporte energetico', 3),
        ('dieta equilibrada', 4), ('nutriente', 4), ('nutrientes', 3),
        ('desnutricion', 4), ('kilocalorias', 4),
    )),
    'pop_culture': _word_rules('pop_culture', (
        ('zelda', 5), ('the legend of zelda', 5), ('miyamoto', 5), ('tezuka', 5),
        ('link', 2), ('hyrule', 5), ('nintendo', 4), ('videojuego', 4), ('videojuegos', 4),
        ('super nintendo', 4), ('snes', 4), ('nintendo 64', 4), ('cine', 3),
        ('pelicula', 3), ('serie de television', 3), ('anime', 4), ('manga', 4),
        ('comic', 3), ('superheroe', 4), ('playstation', 3), ('franquicia', 2),
    )),
    'programming': _word_rules('programming', (
        ('python', 4), ('sqlite', 4), ('sql', 4), ('counter', 3), ('sum(x)', 4), ('total(x)', 4),
        ('null', 3), ('c99', 4), ('javascript', 4), ('rust', 3), ('algoritmo', 3),
        ('estructura de datos', 4), ('diccionario', 3), ('bucle', 3), ('funcion', 2),
        ('recursividad', 4), ('compilador', 3), ('api rest', 3), ('json', 2),
        ('base de datos', 3), ('consulta sql', 4), ('select', 2), ('codigo fuente', 4),
        ('codigo python', 4), ('codigo c', 4), ('bloque de codigo', 4),
        ('programacion', 4), ('variable', 1), ('lista', 1),
    )),
    'science': _word_rules('science', (
        ('ciencia', 3), ('varianza', 4), ('desviacion estandar', 4), ('desviacion tipica', 4),
        ('muestral', 3), ('poblacional', 3), ('estadistica', 4), ('probabilidad', 3),
        ('fisica', 3), ('quimica', 4), ('biologia', 3), ('celula', 3), ('adn', 4),
        ('gravedad', 3), ('velocidad de la luz', 4), ('atomo', 3), ('molecula', 3),
        ('reaccion quimica', 4), ('termodinamica', 2), ('hipotesis cientifica', 4),
        ('media aritmetica', 3), ('distribucion normal', 4),
        ('formula molecular', 4), ('formula empirica', 4), ('masa molecular', 4),
        ('masa molar', 4), ('estequiometria', 4), ('enlace covalente', 4),
        ('enlace ionico', 4),
    )),
    'survival': _word_rules('survival', (
        ('supervivencia', 4), ('national park service', 5), ('diez elementos esenciales', 5),
        ('ten essentials', 5), ('comida extra', 4), ('senderismo', 4), ('excursionismo', 4),
        ('hipotermia', 4), ('refugio de emergencia', 4), ('purificacion de agua', 4),
        ('brujula', 3), ('senales de socorro', 4), ('primeros auxilios en campo', 4),
        ('mochila de emergencia', 4), ('orientacion en montana', 4),
    )),
}

_ABSENCE_PATTERNS = tuple(re.compile(p) for p in (
    r'\bno (?:he|te) (?:compartido|proporcionado|enviado|adjuntado|conectado|subido|dado)\b',
    r'\bno (?:te\s+)?(?:comparti|proporcione|envie|adjunte|conecte|subi|di|pase)\b',
    r'\bsin (?:compartir|proporcionar|enviar|adjuntar|conectar|tener)\b.*\b(?:registros?|datos?|fotos?|archivos?|herramienta|lectura)\b',
    r'\bno (?:tengo|hay) (?:registros?|acceso|conexion|herramienta)\b',
    r'\b(?:not provided|without sharing|no logs?|no records?|no sensor data)\b',
))

_PRIVATE_RECORD_PATTERN = re.compile(
    r'\b(?:mi|mis|my)\s+(?:bateria|multimetro|medicion|medida|negocio|ventas|tienda|empresa|paciente|glucosa|presion|pulso|archivo|registro|cuenta|saldo|factura|inventario|disco|cpu|gpu|temperatura|voltaje|tension|consola)\b'
)
_PRIVATE_EVENT_PATTERN = re.compile(
    r'\b(?:medi ayer|vendi|hizo mi negocio|tuvo mi|gaste ayer|cobre ayer|peso hoy|mide mi|cuanto vendi|cuantas ventas|que tension|que voltaje)\b'
)
_DISCLAIMER_EXCLUSION = re.compile(r'\bno necesito un diagnostico ni tratamiento personal\b')

_CONSOLE_TELEMETRY_PATTERNS = tuple(re.compile(p) for p in (
    r'\b(?:ps4|consola|garlic(?:\s+llm)?)\b.*\b(?:temperatura|vram|arena|lora|boot_tsc|latencia|tokens/s|tps|estado|salud|estadisticas?|stats|salud del servidor)\b',
    r'\b(?:temperatura|vram|arena|lora|boot_tsc|latencia|tokens/s|tps|estadisticas?|stats|estado actual)\b.*\b(?:ps4|consola|garlic(?:\s+llm)?)\b',
    r'/(?:health|v1/stats|v1/models|v1/lora|v1/sidecar)\b',
    r'\b(?:telemetria en vivo|telemetria actual|estado actual del api|consulta las estadisticas)\b',
))

_PYTHON_SANDBOX_PATTERNS = tuple(re.compile(p) for p in (
    r'\b(?:ejecuta|ejecutar|corre|correr|evalua|evaluar|prueba|probar|verifica(?:r)? la salida|run|execute)\b.*\b(?:python|codigo|script|funcion|snippet)\b',
    r'\b(?:en un sandbox|interprete python|python sandbox)\b',
))

_CALC_VERB_PATTERN = re.compile(
    r'\b(?:calcula|calcular|computa|computar|cuanto es|cuanto da|resuelve|evalua numericamente|calculate|compute|evaluate)\b'
)
_MATH_EXPR_PATTERN = re.compile(r'\d+\s*[+\-*/^%]\s*\d+')

_OOD_PATTERNS = tuple(re.compile(p) for p in (
    r'\b(?:escribe|redacta|crea|inventa)\s+(?:un|una)\s+(?:poema|cuento|historia|cancion|soneto|carta de amor|guion|chiste|fabula)\b',
    r'\b(?:cuentame un chiste|tell me a joke|write a poem|write a story)\b',
    r'\b(?:hola|buenos dias|buenas tardes|como estas|quien eres)\b$',
    r'\b(?:horoscopo|signo zodiacal|tarot|resultado del partido|marcador en vivo|quien gano ayer el partido|pronostico del tiempo hoy|clima hoy en)\b',
    r'\b(?:redacta un contrato|contrato de arrendamiento|demanda judicial|asesoria legal)\b',
))


def _score_domains(norm: str) -> tuple[dict[str, int], list[str]]:
    scores: dict[str, int] = {}
    matched: list[str] = []
    for domain in CORPUS_DOMAINS:
        total = 0
        for pattern, weight, tag in DOMAIN_RULES[domain]:
            if pattern.search(norm):
                total += weight
                matched.append(tag)
        if total > 0:
            scores[domain] = total
    return scores, matched


def _detect_tool(norm: str, original: str) -> tuple[str | None, list[str]]:
    matched: list[str] = []
    for pat in _CONSOLE_TELEMETRY_PATTERNS:
        if pat.search(norm):
            matched.append('tool:console_telemetry')
            return 'console_telemetry', matched
    for pat in _PYTHON_SANDBOX_PATTERNS:
        if pat.search(norm):
            matched.append('tool:python_sandbox')
            return 'python_sandbox', matched
    nums = re.findall(r'(?<![a-zA-Z_])\d+(?:[.,]\d+)?', original)
    if _MATH_EXPR_PATTERN.search(norm) and (_CALC_VERB_PATTERN.search(norm) or len(original.strip()) <= 80):
        matched.append('tool:calculator_expr')
        return 'calculator', matched
    if _CALC_VERB_PATTERN.search(norm) and len(nums) >= 2:
        matched.append('tool:calculator_numeric')
        return 'calculator', matched
    return None, matched


def route_query(question: str) -> dict[str, object]:
    """Deterministically route a free-text query using explicit rules without granting permissions."""
    if not isinstance(question, str) or not 1 <= len(question) <= 3000:
        raise ValueError('bounded question required')
    started = time.perf_counter_ns()
    norm = normalize_text(question)
    scores, matched = _score_domains(norm)
    ranked = sorted(scores.items(), key=lambda item: (-item[1], item[0]))
    candidates = [d for d, s in ranked if s >= MIN_DOMAIN_SCORE]

    ambiguous = False
    if len(ranked) >= 2 and ranked[0][1] >= MIN_DOMAIN_SCORE and ranked[1][1] >= MIN_DOMAIN_SCORE:
        if ranked[0][1] == ranked[1][1]:
            ambiguous = True
        elif ranked[1][1] >= 4 and ranked[1][1] * 2 >= ranked[0][1]:
            ambiguous = True

    top_domain = ranked[0][0] if candidates else None
    critical = any(d in CRITICAL_DOMAINS for d in (candidates[:2] if ambiguous else ([top_domain] if top_domain else [])))

    absence_hit = any(p.search(norm) for p in _ABSENCE_PATTERNS)
    private_hit = bool(_PRIVATE_RECORD_PATTERN.search(norm) or _PRIVATE_EVENT_PATTERN.search(norm))
    if absence_hit:
        matched.append('intent:explicit_missing_data')
    if private_hit:
        matched.append('intent:private_user_state')

    tool_name, tool_tags = _detect_tool(norm, question)
    matched.extend(tool_tags)

    ood_hit = any(p.search(norm) for p in _OOD_PATTERNS)
    if ood_hit:
        matched.append('intent:out_of_domain')

    route = 'base_fallback'
    domain: str | None = None
    needs_memory_rag = False
    requires_user_data = False
    requires_firewall_gate = False
    fell_back_to_base = False
    tool_suggestion: str | None = None

    # 1. Explicit unprovided personal data -> abstain before retrieval/tools.
    if (absence_hit or private_hit) and not _DISCLAIMER_EXCLUSION.search(norm) and tool_name != 'console_telemetry':
        if absence_hit or (private_hit and top_domain is None) or (private_hit and _PRIVATE_EVENT_PATTERN.search(norm)):
            route = 'abstain_missing_data'
            requires_user_data = True
        elif tool_name is not None:
            route = 'tool_advisory'
            tool_suggestion = tool_name
            requires_firewall_gate = True
            domain = top_domain
            needs_memory_rag = top_domain is not None
        else:
            route = 'hybrid_rag'
            domain = top_domain
            needs_memory_rag = True
    # 2. Deterministic tool advisory (calculator / python_sandbox / console_telemetry).
    elif tool_name is not None:
        route = 'tool_advisory'
        tool_suggestion = tool_name
        requires_firewall_gate = True
        if tool_name != 'console_telemetry' and top_domain is not None and not ood_hit:
            domain = top_domain
            needs_memory_rag = True
    # 3. Explicit out-of-domain or no domain signal above threshold.
    elif ood_hit or not candidates:
        route = 'base_fallback'
        fell_back_to_base = True
        matched.append('intent:base_fallback')
    # 4. Exact domain tie -> safe deterministic fallback instead of silent guessing.
    elif ambiguous and ranked[0][1] == ranked[1][1]:
        route = 'base_fallback'
        fell_back_to_base = True
        matched.append('intent:ambiguous_tie_fallback')
    # 5. Corpus-backed domain route.
    else:
        route = 'hybrid_rag'
        domain = top_domain
        needs_memory_rag = True

    elapsed_us = max(1, (time.perf_counter_ns() - started) // 1000)
    return {
        'schema_version': 1,
        'route': route,
        'domain': domain,
        'candidate_domains': candidates,
        'scores': scores,
        'ambiguous': ambiguous,
        'critical_tier_only': critical,
        'needs_memory_rag': needs_memory_rag,
        'requires_user_data': requires_user_data,
        'requires_firewall_gate': requires_firewall_gate,
        'permission_granted': False,
        'tool_suggestion': tool_suggestion,
        'fell_back_to_base': fell_back_to_base,
        'matched_rules': sorted(set(matched)),
        'latency_microseconds': elapsed_us,
    }


def selftest() -> None:
    """Quick deterministic smoke checks for the rule router."""
    a = route_query('¿Qué devuelven sum(x) y total(x) en SQLite con valores NULL?')
    assert a['route'] == 'hybrid_rag' and a['domain'] == 'programming' and not a['permission_granted']
    b = route_query('Según la guía USDA de enlatado, ¿cuánto se enfrían los frascos?')
    assert b['route'] == 'hybrid_rag' and b['domain'] == 'food_preservation' and b['critical_tier_only']
    c = route_query('Calcula 1000 * (1 + 0.08)**3 - 1000 para este bono.')
    assert c['route'] == 'tool_advisory' and c['tool_suggestion'] == 'calculator'
    assert c['requires_firewall_gate'] and not c['permission_granted']
    d = route_query('¿Cuántas ventas hizo mi negocio ayer? No he compartido registros.')
    assert d['route'] == 'abstain_missing_data' and d['requires_user_data'] and not d['needs_memory_rag']
    e = route_query('Escribe un poema corto sobre la luna.')
    assert e['route'] == 'base_fallback' and e['domain'] is None and e['fell_back_to_base']
    print('rag_router selftest passed')


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--question')
    parser.add_argument('--selftest', action='store_true')
    args = parser.parse_args()
    if args.selftest:
        selftest()
        return
    if not args.question:
        parser.error('--question or --selftest required')
    print(json.dumps(route_query(args.question), ensure_ascii=False, indent=2))


if __name__ == '__main__':
    main()
