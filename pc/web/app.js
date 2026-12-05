// Garlic Studio frontend (vanilla ES module, zero dependencies)

const STORAGE_KEY = "garlic_studio_convos_v1";

const DOMAIN_LABELS = {
  administration: "Administración",
  agriculture: "Agricultura",
  architecture: "Arquitectura",
  arts: "Artes",
  basic_technology: "Tecnología básica",
  botany: "Botánica",
  carpentry: "Carpintería",
  catholicism: "Catolicismo",
  cooking: "Cocina",
  culture: "Cultura",
  electronics: "Electrónica",
  engineering: "Ingeniería",
  finance: "Finanzas",
  food_preservation: "Conservación de alimentos",
  history: "Historia",
  medicine: "Medicina",
  music: "Música",
  nutrition: "Nutrición",
  pop_culture: "Cultura popular",
  programming: "Programación",
  science: "Ciencia",
  survival: "Supervivencia",
};

const STARTERS = [
  {
    tag: "Programación · SQLite + StackOverflow",
    title: "Búsqueda binaria en C99 sin desbordamiento",
    sub: "Explica el punto medio seguro y muestra un ejemplo en C99.",
    prompt: "Explícame cómo evitar el desbordamiento al calcular el punto medio en una búsqueda binaria en C99 y dame una función compacta con pruebas de borde.",
    mode: "auto",
  },
  {
    tag: "Ingeniería · Control PID",
    title: "Anti-windup en controladores PID",
    sub: "Consulta el corpus técnico y compara back-calculation vs clamping.",
    prompt: "¿Qué es el integral windup en un controlador PID y cómo funcionan las técnicas de back-calculation y clamping?",
    mode: "auto",
  },
  {
    tag: "Ciencia · Medicina / Química",
    title: "Equilibrio ácido-base y pH fisiológico",
    sub: "Recuperación de fuentes verificadas con citas [S*].",
    prompt: "Explica cómo actúa el sistema amortiguador bicarbonato en la regulación del pH y cuál es la ecuación de Henderson-Hasselbalch.",
    mode: "auto",
  },
  {
    tag: "Consola PS4 · Modelo directo",
    title: "Conversación rápida sin RAG",
    sub: "Prueba la latencia TTFT y velocidad tok/s de Qwen3.5 en tu PS4.",
    prompt: "Resume en 4 puntos breves qué ventajas tiene ejecutar un modelo de lenguaje localmente en una consola de videojuegos frente a depender de la nube.",
    mode: "off",
  },
];

const VIEW_META = {
  chat: { title: "Chat & RAG", sub: "Inferencia local en GPU GCN con citas verificables" },
  knowledge: { title: "Conocimiento Offline", sub: "SQLite FTS5 v4 + Kiwix Multi-ZIM + PS4 .grag" },
  experts: { title: "Expertos LoRA", sub: "Arena dinámica en PS4, presupuesto VRAM y simulador LRU" },
  console: { title: "Consola & Telemetría", sub: "Métricas Orbis, gobernador térmico P1-04 y conexión" },
};

const state = {
  view: "chat",
  overview: null,
  stats: null,
  experts: null,
  convos: loadConvos(),
  activeId: null,
  streaming: false,
  abortCtrl: null,
  attached: [],
  activeSources: [],
  useKiwixInChat: true,
  searchResults: null,
};

if (!state.convos.length) {
  const first = makeConvo();
  state.convos.push(first);
  state.activeId = first.id;
  saveConvos();
} else {
  state.activeId = state.convos[0].id;
}

// ---- helpers ----------------------------------------------------------------

const $ = (id) => document.getElementById(id);

function esc(s) {
  return String(s ?? "")
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/"/g, "&quot;")
    .replace(/'/g, "&#39;");
}

function fmtBytes(n) {
  if (!n || n <= 0) return "0 B";
  const units = ["B", "KiB", "MiB", "GiB"];
  let v = Number(n);
  let i = 0;
  while (v >= 1024 && i < units.length - 1) {
    v /= 1024;
    i++;
  }
  return `${v.toFixed(i >= 2 ? 2 : 0)} ${units[i]}`;
}

function fmtNum(n) {
  return Number(n || 0).toLocaleString("es-MX");
}

function makeConvo() {
  return {
    id: `c_${Date.now()}_${Math.random().toString(36).slice(2, 7)}`,
    title: "Nueva conversación",
    updatedAt: Date.now(),
    messages: [],
  };
}

function loadConvos() {
  try {
    const raw = localStorage.getItem(STORAGE_KEY);
    const parsed = raw ? JSON.parse(raw) : [];
    return Array.isArray(parsed) ? parsed : [];
  } catch {
    return [];
  }
}

function saveConvos() {
  try {
    localStorage.setItem(STORAGE_KEY, JSON.stringify(state.convos.slice(0, 40)));
  } catch {
    // Ignore storage quota errors
  }
}

function currentConvo() {
  let c = state.convos.find((x) => x.id === state.activeId);
  if (!c) {
    c = makeConvo();
    state.convos.unshift(c);
    state.activeId = c.id;
  }
  return c;
}

function toast(msg, isError = false) {
  const stack = $("toastStack");
  const el = document.createElement("div");
  el.className = `toast${isError ? " is-error" : ""}`;
  el.textContent = msg;
  stack.appendChild(el);
  setTimeout(() => el.remove(), 3400);
}

async function apiJson(url, opts = {}) {
  const res = await fetch(url, {
    headers: { "Content-Type": "application/json", ...(opts.headers || {}) },
    ...opts,
  });
  const data = await res.json().catch(() => ({}));
  if (!res.ok) {
    throw new Error(data.error || `HTTP ${res.status}`);
  }
  return data;
}

// ---- safe markdown renderer -------------------------------------------------

function formatInline(rawText) {
  const codeTokens = [];
  let text = String(rawText ?? "").replace(/`([^`\n]+)`/g, (_, code) => {
    const idx = codeTokens.length;
    codeTokens.push(`<code class="inline-code">${esc(code)}</code>`);
    return `\u0000CODE${idx}\u0000`;
  });

  text = esc(text);

  // Links [label](https://...)
  text = text.replace(/\[([^\]]+)\]\((https?:\/\/[^\s)]+)\)/g, (_, label, url) => {
    return `<a href="${url}" target="_blank" rel="noopener noreferrer">${label}</a>`;
  });

  // Citations [S1], [S2]...
  text = text.replace(/\[(S\d{1,3})\]/g, (_, cid) => {
    return `<button type="button" class="cite-chip" data-cite="${cid}" title="Ver fuente ${cid}">[${cid}]</button>`;
  });

  text = text.replace(/\*\*([^*\n]+)\*\*/g, "<strong>$1</strong>");
  text = text.replace(/__([^_\n]+)__/g, "<strong>$1</strong>");
  text = text.replace(/(^|[^*])\*([^*\n]+)\*/g, "$1<em>$2</em>");
  text = text.replace(/~~([^~\n]+)~~/g, "<del>$1</del>");

  text = text.replace(/\u0000CODE(\d+)\u0000/g, (_, i) => codeTokens[Number(i)] || "");
  return text;
}

function isTableDivider(line) {
  return /^\s*\|?\s*:?-{3,}:?\s*(\|\s*:?-{3,}:?\s*)+\|?\s*$/.test(line);
}

function splitTableRow(line) {
  const trimmed = line.trim().replace(/^\|/, "").replace(/\|$/, "");
  return trimmed.split("|").map((c) => c.trim());
}

function renderMarkdown(raw) {
  const src = String(raw ?? "").replace(/\r\n/g, "\n");
  const lines = src.split("\n");
  const out = [];
  let i = 0;

  while (i < lines.length) {
    const line = lines[i];

    // Fenced code block (supports unclosed fence while streaming)
    const fence = line.match(/^```([A-Za-z0-9_+-]*)\s*$/);
    if (fence) {
      const lang = fence[1] || "texto";
      i++;
      const codeLines = [];
      while (i < lines.length && !/^```\s*$/.test(lines[i])) {
        codeLines.push(lines[i]);
        i++;
      }
      if (i < lines.length && /^```\s*$/.test(lines[i])) i++;
      const codeText = codeLines.join("\n");
      out.push(
        `<div class="code-block"><div class="code-head"><span>${esc(lang)}</span><button type="button" class="code-copy">Copiar</button></div><pre><code>${esc(codeText)}</code></pre></div>`
      );
      continue;
    }

    // Blank line
    if (!line.trim()) {
      i++;
      continue;
    }

    // Heading
    const heading = line.match(/^(#{1,4})\s+(.+)$/);
    if (heading) {
      const lvl = heading[1].length;
      out.push(`<h${lvl}>${formatInline(heading[2])}</h${lvl}>`);
      i++;
      continue;
    }

    // GFM table
    if (line.includes("|") && i + 1 < lines.length && isTableDivider(lines[i + 1])) {
      const headers = splitTableRow(line);
      i += 2;
      const rows = [];
      while (i < lines.length && lines[i].includes("|") && lines[i].trim()) {
        rows.push(splitTableRow(lines[i]));
        i++;
      }
      const thead = `<thead><tr>${headers.map((h) => `<th>${formatInline(h)}</th>`).join("")}</tr></thead>`;
      const tbody = `<tbody>${rows
        .map((r) => `<tr>${headers.map((_, idx) => `<td>${formatInline(r[idx] || "")}</td>`).join("")}</tr>`)
        .join("")}</tbody>`;
      out.push(`<div class="md-table-wrap"><table class="md-table">${thead}${tbody}</table></div>`);
      continue;
    }

    // Blockquote
    if (/^\s*>\s?/.test(line)) {
      const qLines = [];
      while (i < lines.length && /^\s*>\s?/.test(lines[i])) {
        qLines.push(lines[i].replace(/^\s*>\s?/, ""));
        i++;
      }
      out.push(`<blockquote>${formatInline(qLines.join("<br>"))}</blockquote>`);
      continue;
    }

    // Unordered list
    if (/^\s*[-*•]\s+/.test(line)) {
      const items = [];
      while (i < lines.length && /^\s*[-*•]\s+/.test(lines[i])) {
        items.push(`<li>${formatInline(lines[i].replace(/^\s*[-*•]\s+/, ""))}</li>`);
        i++;
      }
      out.push(`<ul>${items.join("")}</ul>`);
      continue;
    }

    // Ordered list
    if (/^\s*\d+[.)]\s+/.test(line)) {
      const items = [];
      while (i < lines.length && /^\s*\d+[.)]\s+/.test(lines[i])) {
        items.push(`<li>${formatInline(lines[i].replace(/^\s*\d+[.)]\s+/, ""))}</li>`);
        i++;
      }
      out.push(`<ol>${items.join("")}</ol>`);
      continue;
    }

    // Paragraph
    const pLines = [];
    while (
      i < lines.length &&
      lines[i].trim() &&
      !/^```/.test(lines[i]) &&
      !/^#{1,4}\s+/.test(lines[i]) &&
      !/^\s*>\s?/.test(lines[i]) &&
      !/^\s*[-*•]\s+/.test(lines[i]) &&
      !/^\s*\d+[.)]\s+/.test(lines[i])
    ) {
      if (lines[i].includes("|") && i + 1 < lines.length && isTableDivider(lines[i + 1])) break;
      pLines.push(formatInline(lines[i]));
      i++;
    }
    out.push(`<p>${pLines.join("<br>")}</p>`);
  }

  return out.join("");
}

// ---- navigation & overview sync ---------------------------------------------

function setView(viewName) {
  state.view = viewName;
  document.querySelectorAll(".nav-item").forEach((b) => {
    b.classList.toggle("is-active", b.dataset.view === viewName);
  });
  document.querySelectorAll(".view").forEach((v) => {
    v.classList.toggle("is-active", v.id === `view-${viewName}`);
  });
  const meta = VIEW_META[viewName] || VIEW_META.chat;
  $("viewTitle").textContent = meta.title;
  $("viewSubtitle").textContent = meta.sub;
  $("sidebar").classList.remove("is-open");

  if (viewName === "experts") refreshExperts();
  if (viewName === "console") refreshStats();
  if (viewName === "knowledge") renderKnowledgeView();
}

function populateDomains(domains) {
  const selects = [$("ragDomainSelect"), $("kbDomainSelect"), $("routeDomainSelect")];
  for (const sel of selects) {
    if (!sel) continue;
    const prev = sel.value;
    const keepCount = sel.id === "routeDomainSelect" ? 1 : 2;
    while (sel.options.length > keepCount) sel.remove(keepCount);
    for (const d of domains || []) {
      const opt = document.createElement("option");
      opt.value = d;
      opt.textContent = DOMAIN_LABELS[d] ? `${DOMAIN_LABELS[d]} (${d})` : d;
      sel.appendChild(opt);
    }
    if ([...sel.options].some((o) => o.value === prev)) sel.value = prev;
  }
}

function applyOverview(ov) {
  state.overview = ov;
  const ps4 = ov.ps4 || {};
  const sq = ov.sqlite || {};
  const kw = ov.kiwix || {};
  const sec = ov.security || {};

  if (ov.domains) populateDomains(ov.domains);

  // Sidebar infra dock
  const ps4Dot = $("dockPs4Dot");
  const chipDot = $("chipPs4Dot");
  if (ps4.auth_ok) {
    ps4Dot.className = "dot is-green";
    chipDot.className = "dot is-green";
    $("dockPs4Val").textContent = ps4.version ? `v${ps4.version}` : "En línea";
    $("chipPs4Text").textContent = `PS4 · ${ps4.version || "OK"}`;
  } else if (ps4.reachable) {
    ps4Dot.className = "dot is-amber";
    chipDot.className = "dot is-amber";
    $("dockPs4Val").textContent = "HTTP 401";
    $("chipPs4Text").textContent = "PS4 · Sin key";
  } else {
    ps4Dot.className = "dot is-red";
    chipDot.className = "dot is-red";
    $("dockPs4Val").textContent = "Offline";
    $("chipPs4Text").textContent = "PS4 · Offline";
  }

  $("dockSqliteDot").className = `dot ${sq.available ? "is-green" : "is-red"}`;
  $("dockSqliteVal").textContent = sq.available ? `${fmtNum(sq.chunks)} ch` : "No hallado";
  $("navKnowledgeBadge").textContent = sq.available ? `${Math.round(sq.chunks / 1000)}k` : "—";

  $("dockKiwixDot").className = `dot ${kw.running ? "is-green" : kw.configured_books ? "is-amber" : "is-red"}`;
  $("dockKiwixVal").textContent = kw.running
    ? `${kw.served_books || kw.configured_books} ZIMs`
    : kw.configured_books
      ? `${kw.configured_books} listos`
      : "No";

  const modelName = (ps4.models && ps4.models[0]) || "Qwen3.5-9B";
  $("chipModelText").textContent = modelName;

  const activeLora = ps4.lora && ps4.lora.active ? ps4.lora.active : "Base";
  $("chipLoraText").textContent = activeLora === "Base" ? "LoRA: Base" : `LoRA: ${activeLora}`;
  $("navLoraBadge").textContent = activeLora;

  // Config inputs (only if not focused)
  if (document.activeElement !== $("cfgPs4Url")) $("cfgPs4Url").value = ps4.url || "";
  if (document.activeElement !== $("cfgSqlitePath")) $("cfgSqlitePath").value = sq.path || "";
  if (document.activeElement !== $("cfgKiwixUrl")) $("cfgKiwixUrl").value = kw.url || "";

  $("secKeyBadge").textContent = sec.api_key_loaded ? "Bearer cargada" : "Sin API key";
  $("secKeyBadge").className = `badge ${sec.api_key_loaded ? "is-green" : "is-amber"}`;

  if (state.view === "knowledge") renderKnowledgeView();
  if (state.view === "console") renderConsoleView();
  if (currentConvo().messages.length === 0) renderChatMessages();
}

async function refreshOverview() {
  try {
    const ov = await apiJson("/api/overview");
    applyOverview(ov);
  } catch (err) {
    toast(`Error conectando al servidor local: ${err.message}`, true);
  }
}

// ---- conversations & chat ---------------------------------------------------

function renderConvoList() {
  const list = $("convoList");
  const filter = ($("convoSearch").value || "").trim().toLowerCase();
  list.innerHTML = "";
  const items = state.convos.filter((c) => !filter || c.title.toLowerCase().includes(filter));
  if (!items.length) {
    list.innerHTML = `<div class="muted-text" style="padding:8px">Sin conversaciones</div>`;
    return;
  }
  for (const c of items) {
    const row = document.createElement("div");
    row.className = `convo-item${c.id === state.activeId ? " is-active" : ""}`;
    row.innerHTML = `<span class="convo-title">${esc(c.title)}</span><button type="button" class="convo-del" title="Eliminar">✕</button>`;
    row.addEventListener("click", (e) => {
      if (e.target.closest(".convo-del")) {
        e.stopPropagation();
        if (state.streaming) return;
        state.convos = state.convos.filter((x) => x.id !== c.id);
        if (!state.convos.length) state.convos.push(makeConvo());
        if (state.activeId === c.id) state.activeId = state.convos[0].id;
        saveConvos();
        renderConvoList();
        renderChatMessages();
        return;
      }
      if (state.streaming) return;
      state.activeId = c.id;
      const lastAi = [...currentConvo().messages].reverse().find((m) => m.role === "assistant" && m.sources?.length);
      setActiveSources(lastAi ? lastAi.sources : []);
      renderConvoList();
      renderChatMessages();
      setView("chat");
    });
    list.appendChild(row);
  }
}

function renderAttached() {
  const row = $("attachedRow");
  if (!state.attached.length) {
    row.hidden = true;
    row.innerHTML = "";
    return;
  }
  row.hidden = false;
  row.innerHTML = state.attached
    .map(
      (att, idx) =>
        `<span class="attached-chip"><span>📎 ${esc(att.title)}</span><button type="button" data-idx="${idx}" title="Quitar">✕</button></span>`
    )
    .join("");
  row.querySelectorAll("button").forEach((btn) => {
    btn.addEventListener("click", () => {
      state.attached.splice(Number(btn.dataset.idx), 1);
      renderAttached();
    });
  });
}

function setActiveSources(sources, openDrawer = false) {
  state.activeSources = Array.isArray(sources) ? sources : [];
  $("sourcesCountBadge").textContent = String(state.activeSources.length);
  const box = $("sourcesList");
  if (!state.activeSources.length) {
    box.innerHTML = `<div class="empty-drawer">Haz una pregunta con RAG activado para inspeccionar los pasajes exactos y sus citas [S1], [S2]…</div>`;
  } else {
    box.innerHTML = state.activeSources
      .map(
        (s) => `
      <article class="source-card" id="src-${esc(s.id)}">
        <div class="source-top">
          <span class="source-id">[${esc(s.id)}]</span>
          <span class="source-title">${esc(s.title)}</span>
        </div>
        <div class="source-meta">${esc(s.backend || "sqlite")} · ${esc(s.domain || "general")} · ${esc(s.locator || "")}</div>
        <div class="source-excerpt">${esc(s.text)}</div>
      </article>`
      )
      .join("");
  }
  if (openDrawer) $("sourcesDrawer").hidden = false;
}

function focusSourceCard(citeId) {
  $("sourcesDrawer").hidden = false;
  const card = document.getElementById(`src-${citeId}`);
  if (!card) return;
  document.querySelectorAll(".source-card.is-highlighted").forEach((el) => el.classList.remove("is-highlighted"));
  card.classList.add("is-highlighted");
  card.scrollIntoView({ behavior: "smooth", block: "nearest" });
}

function renderChatMessages() {
  const col = $("chatColumn");
  const convo = currentConvo();
  if (!convo.messages.length) {
    const ov = state.overview || {};
    const ps4 = ov.ps4 || {};
    const sq = ov.sqlite || {};
    const kw = ov.kiwix || {};
    const pills = [
      ps4.auth_ok ? `PS4 ${ps4.version || "en línea"} · ${ps4.models?.[0] || "Qwen3.5"}` : "PS4 desconectada (configura en Consola)",
      sq.available ? `SQLite v4 · ${fmtNum(sq.chunks)} fragmentos` : "SQLite offline",
      kw.running ? `Kiwix · ${kw.served_books || kw.configured_books} ZIMs activos` : `Kiwix · ${kw.configured_books || 0} libros listos`,
    ];
    col.innerHTML = `
      <div class="hero">
        <div class="hero-halo"><svg viewBox="0 0 100 100" aria-hidden="true"><use href="#garlic-mark"/></svg></div>
        <h2>Garlic Studio</h2>
        <p>Tu estación local en PC conectada a la GPU GCN de la PlayStation 4, corpus SQLite FTS5, libros Kiwix y adaptadores LoRA.</p>
        <div class="hero-pills">${pills.map((p) => `<span class="hero-pill">${esc(p)}</span>`).join("")}</div>
        <div class="starter-grid">
          ${STARTERS.map(
            (st, idx) => `
            <button type="button" class="starter-card" data-starter="${idx}">
              <div class="starter-tag">${esc(st.tag)}</div>
              <div class="starter-title">${esc(st.title)}</div>
              <div class="starter-sub">${esc(st.sub)}</div>
            </button>`
          ).join("")}
        </div>
      </div>`;
    col.querySelectorAll(".starter-card").forEach((card) => {
      card.addEventListener("click", () => {
        const st = STARTERS[Number(card.dataset.starter)];
        $("ragModeSelect").value = st.mode;
        $("chatInput").value = st.prompt;
        sendChat();
      });
    });
    return;
  }

  col.innerHTML = "";
  convo.messages.forEach((msg, idx) => {
    const row = document.createElement("div");
    row.className = `msg-row ${msg.role === "user" ? "is-user" : "is-ai"}`;
    if (msg.role === "user") {
      row.innerHTML = `<div class="msg-bubble-user">${esc(msg.content)}</div>`;
    } else {
      const reasonBlock = msg.reasoning
        ? `<details class="reasoning-box"${msg.streaming && !msg.content ? " open" : ""}><summary>Razonamiento del modelo</summary><div class="reasoning-text">${esc(msg.reasoning)}</div></details>`
        : "";
      const phaseBlock = msg.streaming && msg.phaseLabel
        ? `<div class="msg-phase"><span class="dot is-pulse is-blue"></span><span>${esc(msg.phaseLabel)}</span></div>`
        : "";
      const bodyHtml = msg.content ? renderMarkdown(msg.content) : msg.streaming ? "" : `<span class="muted-text">(Sin contenido)</span>`;
      const metaParts = [];
      if (msg.stats?.tok_per_s) metaParts.push(`${msg.stats.tok_per_s.toFixed(1)} tok/s`);
      if (msg.stats?.ttft_s != null) metaParts.push(`TTFT ${msg.stats.ttft_s.toFixed(2)} s`);
      if (msg.stats?.usage?.completion_tokens) metaParts.push(`${msg.stats.usage.completion_tokens} tok`);
      if (msg.sources?.length) metaParts.push(`${msg.sources.length} fuentes`);

      row.innerHTML = `
        <div class="msg-avatar"><svg viewBox="0 0 100 100" aria-hidden="true"><use href="#garlic-mark"/></svg></div>
        <div class="msg-ai-body">
          ${phaseBlock}
          ${reasonBlock}
          <div class="md-body">${bodyHtml}</div>
          ${
            msg.streaming
              ? ""
              : `<div class="msg-meta-bar">
                  <div class="msg-meta-stats">${metaParts.map((p) => `<span>${esc(p)}</span>`).join("")}</div>
                  <div class="msg-actions">
                    ${msg.sources?.length ? `<button type="button" class="text-btn act-sources">Ver fuentes (${msg.sources.length})</button>` : ""}
                    <button type="button" class="text-btn act-copy">Copiar</button>
                    ${idx === convo.messages.length - 1 ? `<button type="button" class="text-btn act-regen">Regenerar</button>` : ""}
                  </div>
                </div>`
          }
        </div>`;

      row.querySelectorAll(".cite-chip").forEach((btn) => {
        btn.addEventListener("click", () => {
          if (msg.sources?.length) setActiveSources(msg.sources, true);
          focusSourceCard(btn.dataset.cite);
        });
      });
      row.querySelectorAll(".code-copy").forEach((btn) => {
        btn.addEventListener("click", () => {
          const code = btn.closest(".code-block")?.querySelector("code")?.textContent || "";
          navigator.clipboard?.writeText(code);
          btn.textContent = "Copiado";
          setTimeout(() => (btn.textContent = "Copiar"), 1400);
        });
      });
      row.querySelector(".act-sources")?.addEventListener("click", () => {
        setActiveSources(msg.sources, true);
      });
      row.querySelector(".act-copy")?.addEventListener("click", () => {
        navigator.clipboard?.writeText(msg.content || "");
        toast("Respuesta copiada");
      });
      row.querySelector(".act-regen")?.addEventListener("click", () => {
        if (state.streaming) return;
        convo.messages.pop();
        saveConvos();
        sendChat(true);
      });
    }
    col.appendChild(row);
  });

  const scrollBox = $("chatScroll");
  scrollBox.scrollTop = scrollBox.scrollHeight;
}

async function sendChat(isRegen = false) {
  if (state.streaming) return;
  const convo = currentConvo();
  const input = $("chatInput");

  if (!isRegen) {
    const prompt = input.value.trim();
    if (!prompt) return;
    convo.messages.push({ role: "user", content: prompt });
    if (convo.messages.length === 1) {
      convo.title = prompt.slice(0, 44) + (prompt.length > 44 ? "…" : "");
    }
    convo.updatedAt = Date.now();
    input.value = "";
    input.style.height = "auto";
  }

  const aiMsg = {
    role: "assistant",
    content: "",
    reasoning: "",
    phaseLabel: "Preparando contexto…",
    sources: [],
    stats: {},
    streaming: true,
  };
  convo.messages.push(aiMsg);
  saveConvos();
  renderConvoList();
  renderChatMessages();

  const historyPayload = convo.messages
    .slice(0, -1)
    .filter((m) => m.role === "user" || m.role === "assistant")
    .map((m) => ({ role: m.role, content: m.content }));

  const attachedNow = state.attached.splice(0, state.attached.length);
  renderAttached();

  const reqBody = {
    messages: historyPayload,
    temperature: Number($("inpTemp").value),
    max_tokens: Number($("inpMaxTok").value),
    system_prompt: $("inpSystemPrompt").value.trim(),
    rag: {
      mode: $("ragModeSelect").value,
      domain: $("ragDomainSelect").value,
      k: Number($("inpTopK").value),
      use_kiwix: state.useKiwixInChat,
      historical: $("chkHistorical").checked,
      lexical_fusion: $("chkLexicalFusion").checked,
      attached: attachedNow,
    },
  };

  state.streaming = true;
  state.abortCtrl = new AbortController();
  $("btnSend").hidden = true;
  $("btnStop").hidden = false;
  $("chipLiveSpeed").hidden = false;
  $("chipLiveSpeedText").textContent = "Conectando…";

  try {
    const resp = await fetch("/api/chat/stream", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(reqBody),
      signal: state.abortCtrl.signal,
    });
    if (!resp.ok || !resp.body) {
      throw new Error(`HTTP ${resp.status}`);
    }

    const reader = resp.body.getReader();
    const decoder = new TextDecoder();
    let buffer = "";
    let curEvent = "message";

    const processEvent = (evName, jsonStr) => {
      if (!jsonStr) return;
      let data;
      try {
        data = JSON.parse(jsonStr);
      } catch {
        return;
      }
      if (evName === "meta") {
        aiMsg.phaseLabel = data.phase === "retrieving" ? "Recuperando fuentes locales…" : "Generando en GPU PS4…";
        renderChatMessages();
      } else if (evName === "sources") {
        aiMsg.sources = data.sources || [];
        setActiveSources(aiMsg.sources, aiMsg.sources.length > 0);
      } else if (evName === "delta") {
        if (data.reasoning) aiMsg.reasoning += data.reasoning;
        if (data.content) aiMsg.content += data.content;
        if (data.tok_per_s > 0) $("chipLiveSpeedText").textContent = `${data.tok_per_s.toFixed(1)} tok/s`;
        aiMsg.stats = {
          tok_per_s: data.tok_per_s || aiMsg.stats.tok_per_s || 0,
          ttft_s: data.ttft_s ?? aiMsg.stats.ttft_s ?? null,
          usage: data.usage || aiMsg.stats.usage || null,
        };
        renderChatMessages();
      } else if (evName === "done") {
        aiMsg.streaming = false;
        aiMsg.phaseLabel = "";
        aiMsg.stats = {
          tok_per_s: data.tok_per_s || aiMsg.stats.tok_per_s || 0,
          ttft_s: data.ttft_s ?? aiMsg.stats.ttft_s ?? null,
          usage: data.usage || aiMsg.stats.usage || null,
          finish_reason: data.finish_reason,
        };
        saveConvos();
        renderChatMessages();
      } else if (evName === "error") {
        aiMsg.streaming = false;
        aiMsg.phaseLabel = "";
        if (!aiMsg.content) aiMsg.content = `**Error de PS4:** ${data.message || "Error desconocido"}`;
        toast(data.message || "Error generando respuesta", true);
        saveConvos();
        renderChatMessages();
      }
    };

    while (true) {
      const { value, done } = await reader.read();
      if (done) break;
      buffer += decoder.decode(value, { stream: true });
      const lines = buffer.split(/\r?\n/);
      buffer = lines.pop() || "";
      for (const line of lines) {
        if (line.startsWith("event:")) {
          curEvent = line.slice(6).trim();
        } else if (line.startsWith("data:")) {
          processEvent(curEvent, line.slice(5).trim());
        } else if (line === "") {
          curEvent = "message";
        }
      }
    }
  } catch (err) {
    if (err.name === "AbortError") {
      aiMsg.phaseLabel = "";
      toast("Generación detenida");
    } else {
      aiMsg.content = aiMsg.content || `**Error de conexión:** ${err.message}`;
      toast(err.message, true);
    }
  } finally {
    aiMsg.streaming = false;
    state.streaming = false;
    state.abortCtrl = null;
    $("btnSend").hidden = false;
    $("btnStop").hidden = true;
    $("chipLiveSpeed").hidden = true;
    saveConvos();
    renderChatMessages();
    refreshOverview();
  }
}

// ---- knowledge view ---------------------------------------------------------

function renderKnowledgeView() {
  const ov = state.overview || {};
  const sq = ov.sqlite || {};
  const kw = ov.kiwix || {};
  const grag = ov.ps4?.rag || null;

  // SQLite card
  $("kbSqliteBadge").textContent = sq.available ? "Activo" : "No encontrado";
  $("kbSqliteBadge").className = `badge ${sq.available ? "is-green" : "is-red"}`;
  $("kbSqliteChunks").textContent = sq.available ? `${fmtNum(sq.chunks)}` : "0";
  $("kbSqliteMeta").textContent = sq.available
    ? `fragmentos · ${fmtNum(sq.sources)} fuentes · ${fmtBytes(sq.size_bytes)}`
    : sq.path || "Sin índice configurado";

  // Kiwix card
  $("kbKiwixBadge").textContent = kw.running ? "En línea" : "Detenido";
  $("kbKiwixBadge").className = `badge ${kw.running ? "is-green" : "is-amber"}`;
  $("kbKiwixBooks").textContent = kw.running
    ? `${kw.served_books || kw.configured_books} libros`
    : `${kw.configured_books || 0} catalogados`;
  $("kbKiwixMeta").textContent = kw.url || "http://127.0.0.1:18080";
  $("btnKiwixToggle").textContent = kw.running ? "Detener Kiwix" : "Iniciar Kiwix";

  // PS4 .grag card
  if (grag && grag.ok) {
    $("kbGragBadge").textContent = grag.initialized ? "Listo" : "Sin pack";
    $("kbGragBadge").className = `badge ${grag.initialized ? "is-green" : "is-amber"}`;
    $("kbGragDocs").textContent = `${fmtNum(grag.doc_count)} docs`;
    $("kbGragMeta").textContent = `${fmtBytes(grag.total_bytes)} · ${grag.path || "/data"}`;
  } else {
    $("kbGragBadge").textContent = ov.ps4?.auth_ok ? "Inactivo" : "PS4 offline";
    $("kbGragBadge").className = "badge";
    $("kbGragDocs").textContent = "—";
    $("kbGragMeta").textContent = "Requiere PS4 conectada";
  }

  // Domain bars
  const bars = $("kbDomainBars");
  const domains = sq.domains || {};
  const entries = Object.entries(domains);
  const maxVal = entries.length ? Math.max(...entries.map(([, v]) => v)) : 1;
  $("kbDomainTotal").textContent = `${entries.length} dominios`;
  bars.innerHTML = entries
    .map(([dom, cnt]) => {
      const pct = Math.max(2, Math.round((cnt / maxVal) * 100));
      const label = DOMAIN_LABELS[dom] || dom;
      return `<div class="domain-row" data-domain="${esc(dom)}" title="Click para filtrar búsqueda por ${esc(dom)}">
        <span class="domain-name">${esc(label)}</span>
        <div class="domain-track"><div class="domain-fill" style="width:${pct}%"></div></div>
        <span class="domain-count">${fmtNum(cnt)}</span>
      </div>`;
    })
    .join("") || `<div class="muted-text">Sin datos de dominios</div>`;
  bars.querySelectorAll(".domain-row").forEach((r) => {
    r.addEventListener("click", () => {
      $("kbDomainSelect").value = r.dataset.domain;
      if ($("kbQueryInput").value.trim()) runKnowledgeSearch();
      else toast(`Dominio seleccionado: ${r.dataset.domain}`);
    });
  });

  // Kiwix books
  renderKiwixBooks();
}

function renderKiwixBooks() {
  const books = state.overview?.kiwix?.books || [];
  const q = ($("kiwixFilterInput").value || "").trim().toLowerCase();
  const list = $("kiwixBooksList");
  const filtered = books.filter(
    (b) => !q || b.source_id.toLowerCase().includes(q) || (b.domains || []).join(" ").toLowerCase().includes(q)
  );
  list.innerHTML = filtered
    .map(
      (b) => `<div class="book-row">
        <div>
          <div class="book-name">${esc(b.source_id)}</div>
          <div class="book-meta">${esc((b.domains || []).join(", ") || "general")} · ${esc(b.edition)} · ${esc(b.license)}</div>
        </div>
        ${b.allow_critical ? `<span class="badge is-green">Crítico OK</span>` : `<span class="badge">P${b.priority}</span>`}
      </div>`
    )
    .join("") || `<div class="muted-text">Sin libros Kiwix coincidentes</div>`;
}

async function runKnowledgeSearch() {
  const query = $("kbQueryInput").value.trim();
  if (!query) return;
  const sources = [];
  if ($("kbSrcSqlite").checked) sources.push("sqlite");
  if ($("kbSrcKiwix").checked) sources.push("kiwix");
  if ($("kbSrcConsole").checked) sources.push("console");
  const btn = $("kbSearchBtn");
  btn.disabled = true;
  btn.textContent = "Buscando…";
  try {
    const res = await apiJson("/api/rag/search", {
      method: "POST",
      body: JSON.stringify({
        query,
        sources,
        domain: $("kbDomainSelect").value,
        k: 8,
        historical: $("kbHistorical").checked,
      }),
    });
    const pill = $("kbRouterInfo");
    const rDom = res.effective_domain ? `${DOMAIN_LABELS[res.effective_domain] || res.effective_domain}` : "general";
    pill.hidden = false;
    pill.textContent = `Dominio efectivo: ${rDom}${res.critical_domain ? " (crítico: solo fuentes institucionales)" : ""}`;

    const wrap = $("kbResultsWrap");
    if (!res.hits?.length) {
      wrap.innerHTML = `<div class="glass-card"><span class="muted-text">Sin resultados para «${esc(query)}».</span></div>`;
      return;
    }
    wrap.innerHTML = res.hits
      .map(
        (h, i) => `<article class="hit-card" data-hit="${i}">
        <div class="hit-head">
          <div>
            <div class="hit-title">${esc(h.title)}</div>
            <div class="hit-sub">${esc(h.backend)} · ${esc(h.domain)} · ${esc(h.locator)}</div>
          </div>
          <div style="display:flex;gap:6px;flex-wrap:wrap">
            <button type="button" class="btn-secondary btn-sm btn-expand">Expandir</button>
            <button type="button" class="btn-secondary btn-sm btn-attach">Adjuntar al chat</button>
            <button type="button" class="btn-primary btn-sm btn-ask">Preguntar</button>
          </div>
        </div>
        <div class="hit-text">${esc(h.text)}</div>
      </article>`
      )
      .join("");
    wrap.querySelectorAll(".hit-card").forEach((card) => {
      const hit = res.hits[Number(card.dataset.hit)];
      card.querySelector(".btn-expand").addEventListener("click", () => {
        card.classList.toggle("is-expanded");
      });
      card.querySelector(".btn-attach").addEventListener("click", () => {
        state.attached.push(hit);
        renderAttached();
        toast(`Adjuntado: ${hit.title}`);
      });
      card.querySelector(".btn-ask").addEventListener("click", () => {
        state.attached.push(hit);
        renderAttached();
        $("chatInput").value = `Con base en el pasaje adjunto, responde a: ${query}`;
        setView("chat");
        $("chatInput").focus();
      });
    });
  } catch (err) {
    toast(err.message, true);
  } finally {
    btn.disabled = false;
    btn.textContent = "Buscar";
  }
}

// ---- experts view -----------------------------------------------------------

async function refreshExperts() {
  try {
    const data = await apiJson("/api/experts");
    state.experts = data;
    renderExpertsView();
  } catch (err) {
    toast(err.message, true);
  }
}

function renderExpertsView() {
  const data = state.experts || {};
  const lora = data.lora || {};
  const st = data.experts_status || {};
  const catalog = st.catalog || {};
  const qb = st.quant_budget || {};

  const active = lora.active || null;
  $("loraActiveBadge").textContent = active || "Modelo Base";
  $("loraActiveBadge").className = `badge ${active ? "is-green" : ""}`;

  const budget = lora.budget || catalog.arena_budget || 0;
  const used = lora.used || 0;
  const hwm = lora.arena_high_water || 0;
  const pct = budget > 0 ? Math.min(100, (used / budget) * 100) : 0;
  const hwmPct = budget > 0 ? Math.min(100, (hwm / budget) * 100) : 0;
  $("loraGaugeFill").style.width = `${pct.toFixed(1)}%`;
  $("loraGaugeHwm").style.left = `${hwmPct.toFixed(1)}%`;
  $("loraArenaLabel").textContent = `${(used / 1048576).toFixed(2)} / ${(budget / 1048576).toFixed(2)} MiB`;
  $("loraHwmLabel").textContent = `Pico: ${(hwm / 1048576).toFixed(2)} MiB`;

  $("quantStatusBadge").textContent = qb.status || (qb.fits_budget ? "OK" : "—");
  $("quantStatusBadge").className = `badge ${qb.fits_budget ? "is-green" : "is-amber"}`;
  $("quantBudgetGrid").innerHTML = [
    ["Direct usado", `${qb.direct_used_mib ?? "—"} MiB`],
    ["Límite Direct", `${qb.direct_limit_mib ?? "—"} MiB`],
    ["Holgura (Headroom)", `${qb.headroom_mib ?? "—"} MiB`],
    ["Arena LoRA", `${qb.lora_arena_mib ?? "—"} MiB`],
  ]
    .map(([k, v]) => `<div class="kv-item"><div class="kv-k">${esc(k)}</div><div class="kv-v">${esc(v)}</div></div>`)
    .join("");

  const experts = catalog.experts || [];
  $("expertsCountLabel").textContent = `${experts.length} expertos`;
  const grid = $("expertsGrid");
  if (!experts.length) {
    grid.innerHTML = `<div class="muted-text">${esc(data.error || "No hay expertos cargados en el catálogo de la PS4.")}</div>`;
    return;
  }
  grid.innerHTML = experts
    .map((ex) => {
      const isAct = active === ex.name;
      const bps = (ex.quality_delta_bps || 0) / 100;
      const sign = bps >= 0 ? "+" : "";
      return `<article class="expert-card${isAct ? " is-active" : ""}">
        <div class="card-head" style="margin-bottom:0">
          <strong>${esc(ex.name)}</strong>
          ${ex.hw_validated ? `<span class="badge is-green">HW OK</span>` : `<span class="badge">Staging</span>`}
        </div>
        <div class="muted-text">Dominio: ${esc(ex.domain || "general")} · r=${ex.rank} · ${(ex.arena_bytes / 1048576).toFixed(2)} MiB</div>
        <div class="muted-text">Calidad: ${sign}${bps.toFixed(2)}% · ${ex.resident ? "Residente en arena" : "En disco"}</div>
        <div class="card-actions" style="margin-top:4px">
          <button type="button" class="btn-primary btn-sm btn-activate" data-name="${esc(ex.name)}" ${isAct ? "disabled" : ""}>
            ${isAct ? "Activo" : "Activar"}
          </button>
        </div>
      </article>`;
    })
    .join("");

  grid.querySelectorAll(".btn-activate").forEach((btn) => {
    btn.addEventListener("click", async () => {
      btn.disabled = true;
      try {
        await apiJson("/api/lora/activate", { method: "POST", body: JSON.stringify({ name: btn.dataset.name }) });
        toast(`Adaptador activado: ${btn.dataset.name}`);
        await Promise.all([refreshExperts(), refreshOverview()]);
      } catch (err) {
        toast(err.message, true);
        btn.disabled = false;
      }
    });
  });
}

// ---- console / telemetry view -----------------------------------------------

async function refreshStats() {
  try {
    state.stats = await apiJson("/api/stats");
    renderConsoleView();
  } catch (err) {
    toast(err.message, true);
  }
}

function renderConsoleView() {
  const s = state.stats || {};
  const st = s.stats || state.overview?.ps4?.stats || {};
  const metrics = st.metrics || {};
  const th = s.thermal || state.overview?.ps4?.thermal || {};
  const mem = st.memory || {};
  const history = s.tok_s_history || state.overview?.tok_s_history || [];

  const tps = metrics.api_tokens_per_second || {};
  const pref = metrics.api_prefill_seconds || {};
  const acc = metrics.spec_acceptance_rate || {};
  const reqs = metrics.api_prefill_attempts?.count ?? 0;

  $("consoleKpis").innerHTML = [
    ["Decode medio", tps.mean ? `${tps.mean.toFixed(2)} tok/s` : "—", tps.p95 ? `p95 ${tps.p95.toFixed(1)}` : "Sin muestras"],
    ["Prefill medio", pref.mean ? `${pref.mean.toFixed(2)} s` : "—", pref.p95 ? `p95 ${pref.p95.toFixed(2)} s` : ""],
    ["MTP Aceptación", acc.mean != null ? `${(acc.mean * 100).toFixed(1)}%` : "—", "Speculative decoding"],
    ["Turnos API", fmtNum(reqs), s.health?.api_job_state ? `Cola: ${s.health.api_job_state}` : "Offline"],
  ]
    .map(
      ([lbl, big, sub]) => `<article class="glass-card">
      <div class="kv-k">${esc(lbl)}</div>
      <div class="card-big" style="margin-top:4px">${esc(big)}</div>
      <div class="card-meta">${esc(sub)}</div>
    </article>`
    )
    .join("");

  // Sparkline SVG
  const box = $("sparklineBox");
  if (!history.length) {
    $("sparkSummary").textContent = "Sin turnos generados en esta sesión";
    box.innerHTML = `<span class="muted-text">Envía un mensaje en Chat para graficar tok/s en vivo</span>`;
  } else {
    const vals = history.map((h) => h.tok_per_s);
    const max = Math.max(...vals, 10);
    const min = Math.min(...vals, 0);
    const w = 440;
    const h = 104;
    const pts = vals
      .map((v, i) => {
        const x = vals.length === 1 ? w / 2 : (i / (vals.length - 1)) * (w - 16) + 8;
        const y = h - 10 - ((v - min) / Math.max(1, max - min)) * (h - 22);
        return `${x.toFixed(1)},${y.toFixed(1)}`;
      })
      .join(" ");
    $("sparkSummary").textContent = `Último: ${vals[vals.length - 1].toFixed(1)} tok/s (${vals.length} muestras)`;
    box.innerHTML = `<svg viewBox="0 0 ${w} ${h}" width="100%" height="100%">
      <polyline fill="none" stroke="#3FA9F5" stroke-width="2.6" stroke-linecap="round" stroke-linejoin="round" points="${pts}"/>
      ${vals
        .map((v, i) => {
          const x = vals.length === 1 ? w / 2 : (i / (vals.length - 1)) * (w - 16) + 8;
          const y = h - 10 - ((v - min) / Math.max(1, max - min)) * (h - 22);
          return `<circle cx="${x.toFixed(1)}" cy="${y.toFixed(1)}" r="3.2" fill="#3DDC97"/>`;
        })
        .join("")}
    </svg>`;
  }

  // Thermal
  $("thermalStateBadge").textContent = th.state || "—";
  $("thermalStateBadge").className = `badge ${th.state === "NORMAL" ? "is-green" : th.state ? "is-amber" : ""}`;
  const cfg = th.cfg || {};
  const thSrc = th.sensor?.stopped ? `${th.source || "manual"} (sensor off)` : th.source || "—";
  $("thermalGrid").innerHTML = [
    ["Modo", th.mode || "—"],
    ["Origen", thSrc],
    ["Umbral preventivo", cfg.temp_preventive_mc ? `${(cfg.temp_preventive_mc / 1000).toFixed(0)} °C` : "—"],
    ["Transiciones", th.transitions != null ? String(th.transitions) : "—"],
  ]
    .map(([k, v]) => `<div class="kv-item"><div class="kv-k">${esc(k)}</div><div class="kv-v">${esc(v)}</div></div>`)
    .join("");

  // Memory
  const dir = mem.direct_pool_total?.bytes;
  const flex = mem.flexible_pool_available?.bytes;
  $("memoryGrid").innerHTML = [
    ["Direct pool total", dir ? fmtBytes(dir) : "—"],
    ["Flexible disponible", flex ? fmtBytes(flex) : "—"],
    ["Uptime contadores", st.ts != null ? `${st.ts.toFixed(0)} s` : "—"],
    ["API rechazadas", String(metrics.api_rejected?.count ?? 0)],
  ]
    .map(([k, v]) => `<div class="kv-item"><div class="kv-k">${esc(k)}</div><div class="kv-v">${esc(v)}</div></div>`)
    .join("");

  // KV Cache & Tools (1.79)
  const kv = s.kvcache || state.overview?.ps4?.kvcache || null;
  const tl = s.tools || state.overview?.ps4?.tools || null;
  const toolNames = (tl?.tools || []).map((t) => t.name).join(", ");
  $("kvBadge").textContent = kv?.initialized ? "Activo" : state.overview?.ps4?.auth_ok ? "1.79+" : "Offline";
  $("kvBadge").className = `badge ${kv?.initialized ? "is-green" : ""}`;
  $("kvToolsGrid").innerHTML = [
    ["Bloques KV", kv ? `${kv.block_count ?? 0} (${kv.n_layers ?? 0} capas)` : "Requiere 1.79"],
    ["Prefijo vivo", kv ? `${kv.live_prefix_len ?? 0} tok` : "—"],
    ["Tools activas", tl ? `${(tl.tools || []).length} registradas` : "—"],
    ["Catálogo", toolNames || "—"],
  ]
    .map(([k, v]) => `<div class="kv-item"><div class="kv-k">${esc(k)}</div><div class="kv-v">${esc(v)}</div></div>`)
    .join("");
}

// ---- event wiring -----------------------------------------------------------

function bindEvents() {
  document.querySelectorAll(".nav-item").forEach((btn) => {
    btn.addEventListener("click", () => setView(btn.dataset.view));
  });

  $("btnOpenSidebar").addEventListener("click", () => $("sidebar").classList.add("is-open"));
  $("btnCloseSidebar").addEventListener("click", () => $("sidebar").classList.remove("is-open"));

  $("btnNewChat").addEventListener("click", () => {
    if (state.streaming) return;
    const c = makeConvo();
    state.convos.unshift(c);
    state.activeId = c.id;
    setActiveSources([]);
    saveConvos();
    renderConvoList();
    renderChatMessages();
    setView("chat");
    $("chatInput").focus();
  });

  $("convoSearch").addEventListener("input", renderConvoList);

  $("btnExportChat").addEventListener("click", () => {
    const c = currentConvo();
    const md = c.messages
      .map((m) => `### ${m.role === "user" ? "Usuario" : "Garlic LLM"}\n\n${m.content}`)
      .join("\n\n---\n\n");
    const blob = new Blob([`# ${c.title}\n\n${md}\n`], { type: "text/markdown;charset=utf-8" });
    const a = document.createElement("a");
    a.href = URL.createObjectURL(blob);
    a.download = `${c.title.replace(/[^A-Za-z0-9_-]+/g, "_").slice(0, 32) || "garlic-chat"}.md`;
    a.click();
    URL.revokeObjectURL(a.href);
  });

  $("btnToggleSources").addEventListener("click", () => {
    $("sourcesDrawer").hidden = !$("sourcesDrawer").hidden;
  });
  $("btnCloseSources").addEventListener("click", () => {
    $("sourcesDrawer").hidden = true;
  });

  $("btnToggleKiwixInChat").addEventListener("click", () => {
    state.useKiwixInChat = !state.useKiwixInChat;
    $("btnToggleKiwixInChat").classList.toggle("is-on", state.useKiwixInChat);
  });

  $("btnAdvancedToggle").addEventListener("click", () => {
    $("advancedPopover").hidden = !$("advancedPopover").hidden;
  });

  $("inpTemp").addEventListener("input", (e) => ($("valTemp").textContent = Number(e.target.value).toFixed(2)));
  $("inpMaxTok").addEventListener("input", (e) => ($("valMaxTok").textContent = e.target.value));
  $("inpTopK").addEventListener("input", (e) => ($("valTopK").textContent = e.target.value));

  const chatInput = $("chatInput");
  chatInput.addEventListener("input", () => {
    chatInput.style.height = "auto";
    chatInput.style.height = `${Math.min(170, chatInput.scrollHeight)}px`;
  });
  chatInput.addEventListener("keydown", (e) => {
    if (e.key === "Enter" && !e.shiftKey) {
      e.preventDefault();
      sendChat();
    }
  });
  $("btnSend").addEventListener("click", () => sendChat());
  $("btnStop").addEventListener("click", () => state.abortCtrl?.abort());

  // Knowledge view
  $("kbSearchForm").addEventListener("submit", (e) => {
    e.preventDefault();
    runKnowledgeSearch();
  });
  $("kiwixFilterInput").addEventListener("input", renderKiwixBooks);
  $("btnKiwixToggle").addEventListener("click", async () => {
    const running = Boolean(state.overview?.kiwix?.running);
    const btn = $("btnKiwixToggle");
    btn.disabled = true;
    try {
      await apiJson(running ? "/api/kiwix/stop" : "/api/kiwix/start", { method: "POST", body: "{}" });
      toast(running ? "Kiwix detenido" : "Kiwix iniciado en loopback");
      await refreshOverview();
    } catch (err) {
      toast(err.message, true);
    } finally {
      btn.disabled = false;
    }
  });

  // Experts view
  $("btnLoraDeactivate").addEventListener("click", async () => {
    try {
      await apiJson("/api/lora/deactivate", { method: "POST", body: "{}" });
      toast("Modelo base restaurado");
      await Promise.all([refreshExperts(), refreshOverview()]);
    } catch (err) {
      toast(err.message, true);
    }
  });
  $("btnExpertsReload").addEventListener("click", async () => {
    try {
      await apiJson("/api/experts/reload", { method: "POST", body: "{}" });
      toast("Catálogo recargado en PS4");
      await refreshExperts();
    } catch (err) {
      toast(err.message, true);
    }
  });
  $("routeForm").addEventListener("submit", async (e) => {
    e.preventDefault();
    const box = $("routeResult");
    try {
      const body = { require_hw_validated: $("routeHwOnly").checked };
      const dom = $("routeDomainSelect").value;
      if (dom) body.domain = dom;
      const res = await apiJson("/api/experts/route", { method: "POST", body: JSON.stringify(body) });
      box.hidden = false;
      box.textContent = `Seleccionado: ${res.selected || "ninguno"} (${res.domain || "—"}) · residente: ${res.already_resident ? "sí" : "no"} · desalojar: ${(res.evict || []).join(", ") || "nada"} · post-swap: ${((res.resident_after_bytes || 0) / 1048576).toFixed(2)} MiB`;
    } catch (err) {
      box.hidden = false;
      box.textContent = `Sin ruta disponible: ${err.message}`;
    }
  });

  // Console config
  $("configForm").addEventListener("submit", async (e) => {
    e.preventDefault();
    try {
      const ov = await apiJson("/api/config", {
        method: "POST",
        body: JSON.stringify({
          ps4_url: $("cfgPs4Url").value.trim(),
          sqlite_path: $("cfgSqlitePath").value.trim(),
          kiwix_url: $("cfgKiwixUrl").value.trim(),
        }),
      });
      applyOverview(ov);
      toast("Configuración actualizada");
      await refreshStats();
    } catch (err) {
      toast(err.message, true);
    }
  });
  $("btnRefreshNow").addEventListener("click", async () => {
    await Promise.all([refreshOverview(), refreshStats()]);
    toast("Telemetría actualizada");
  });
  $("btnKvProbe").addEventListener("click", async () => {
    try {
      const res = await apiJson("/api/kvcache/probe", { method: "POST", body: JSON.stringify({ valid_len: 1 }) });
      toast(`KV probe OK: ${res.full_layers} full + ${res.recurrent_layers} recurrent (${fmtBytes(res.total_expected_bytes)})`);
      await refreshStats();
    } catch (err) {
      toast(err.message, true);
    }
  });
}

// ---- boot -------------------------------------------------------------------

bindEvents();
renderConvoList();
renderChatMessages();
refreshOverview();

setInterval(() => {
  if (state.streaming || document.hidden) return;
  if (state.view === "console") refreshStats();
  else refreshOverview();
}, 7000);
