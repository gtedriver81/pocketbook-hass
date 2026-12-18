/*
 * hassframe-designer – Lovelace-Karte zum Gestalten des PocketBook-Displays.
 *
 * Die Vorschau zeichnet derselbe C-Code wie das Gerät (src/render.c als
 * WebAssembly). `make wasm` setzt das Modul vor diese Datei
 * (build/hassframe-designer.js) – das ist die Dashboard-Ressource für HA.
 * Das Layout wird in der Konfiguration dieser Karte im Dashboard gespeichert;
 * die App auf dem PocketBook liest es von dort (lovelace/config).
 */
const FONT = '"Liberation Sans", "DejaVu Sans", Arial, Helvetica, sans-serif';
const CARD = "custom:hassframe-designer";
const DEFAULTS = {
  orientation_entity: "input_select.pocketbook_ausrichtung",
  battery_entity: "sensor.pocketbook_akku",
};
const ORIENTATIONS = ["Hochformat", "Querformat", "Hochformat (gedreht)", "Querformat (gedreht)"];
const TYPES = {
  clock: { name: "Uhr", icon: "mdi:clock-outline", size: [6, 2] },
  date: { name: "Datum", icon: "mdi:calendar", size: [6, 1] },
  weather: { name: "Wetter", icon: "mdi:weather-partly-cloudy", size: [6, 2] },
  forecast: { name: "Vorhersage", icon: "mdi:calendar-week", size: [6, 2] },
  entity: { name: "Wert", icon: "mdi:numeric", size: [2, 2] },
  list: { name: "Werteliste", icon: "mdi:format-list-bulleted", size: [3, 4] },
  text: { name: "Text", icon: "mdi:format-text", size: [3, 1] },
  qr: { name: "WLAN-QR-Code", icon: "mdi:qrcode", size: [3, 3] },
};
const PAGES = {
  portrait: { name: "Hochformat", W: 1072, H: 1448, cols: 6, rows: 10 },
  landscape: { name: "Querformat", W: 1448, H: 1072, cols: 10, rows: 6 },
};

const clone = (o) => JSON.parse(JSON.stringify(o));
const esc = (s) => String(s ?? "").replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
const clamp = (v, a, b) => Math.max(a, Math.min(b, v));

/* ---------------- WebAssembly-Renderer ---------------- */
let wasmP = null, X = null, target = null;
const dec = new TextDecoder(), enc = new TextEncoder();
const col = (c) => "#" + (c & 0xffffff).toString(16).padStart(6, "0");
const setFont = (ctx, size, bold) => { ctx.font = `${bold ? "bold " : ""}${size}px ${FONT}`; };
function cstr(p) {
  if (!p) return "";
  const m = new Uint8Array(X.memory.buffer);
  let e = p;
  while (m[e]) e++;
  return dec.decode(m.subarray(p, e));
}
function put(s) {
  if (s == null) return 0;
  const b = enc.encode(s);
  const p = X.hf_alloc(b.length + 1);
  const m = new Uint8Array(X.memory.buffer);
  m.set(b, p);
  m[p + b.length] = 0;
  return p;
}
// Nachbildung von InkView DrawTextRect: Umbruch, Ausrichtung (1/2/4 = links/mitte/rechts,
// 16/32/64 = oben/mitte/unten), 512 = mit „…“ kürzen
function drawText(ctx, x, y, w, h, s, flags, size, bold, color) {
  if (w <= 0 || h <= 0 || !s) return;
  setFont(ctx, size, bold);
  const fits = (t) => ctx.measureText(t).width <= w;
  const lines = [];
  for (const para of s.split("\n")) {
    let cur = "";
    for (const word of para.split(" ")) {
      const t = cur ? cur + " " + word : word;
      if (!cur || fits(t)) cur = t;
      else { lines.push(cur); cur = word; }
    }
    lines.push(cur);
  }
  const lh = Math.round(size * 1.2);
  const maxl = Math.max(1, Math.floor(h / lh));
  const cut = lines.length > maxl;
  if (cut) lines.length = maxl;
  if (flags & 512) {
    for (let i = 0; i < lines.length; i++) {
      let ln = lines[i];
      if (fits(ln) && !(cut && i === lines.length - 1)) continue;
      while (ln.length > 1 && !fits(ln + "…")) ln = ln.slice(0, -1);
      lines[i] = ln.trimEnd() + "…";
    }
  }
  const th = lh * lines.length;
  let ty = flags & 32 ? y + (h - th) / 2 : flags & 64 ? y + h - th : y;
  ctx.save();
  ctx.beginPath();
  ctx.rect(x, y, w, h);
  ctx.clip();
  ctx.fillStyle = col(color);
  ctx.textBaseline = "top";
  for (const ln of lines) {
    const lw = ctx.measureText(ln).width;
    const tx = flags & 2 ? x + (w - lw) / 2 : flags & 4 ? x + w - lw : x;
    ctx.fillText(ln, tx, ty + (lh - size) / 2);
    ty += lh;
  }
  ctx.restore();
}
const imports = {
  js_clear() { target.fillStyle = "#fff"; target.fillRect(0, 0, target.canvas.width, target.canvas.height); },
  js_fill(x, y, w, h, c) { if (w > 0 && h > 0) { target.fillStyle = col(c); target.fillRect(x, y, w, h); } },
  js_line(x1, y1, x2, y2, c) {
    target.strokeStyle = col(c);
    target.lineWidth = 1;
    target.beginPath();
    target.moveTo(x1 + 0.5, y1 + 0.5);
    target.lineTo(x2 + 0.5, y2 + 0.5);
    target.stroke();
  },
  js_textw(p, size, bold) { setFont(target, size, bold); return Math.round(target.measureText(cstr(p)).width); },
  js_text(x, y, w, h, p, flags, size, bold, color) { drawText(target, x, y, w, h, cstr(p), flags, size, bold, color); },
};
function loadWasm() {
  if (!wasmP) {
    // window.__hassframeWasmZ (deflate-raw, Base64) kommt aus der Ressource hassframe-wasm.js;
    // die beiden Ressourcen laden unabhängig voneinander, daher ggf. warten
    wasmP = new Promise((res, rej) => {
      if (window.__hassframeWasmZ) return res();
      window.addEventListener("hassframe-wasm", () => res(), { once: true });
      setTimeout(() => rej(new Error("Ressource hassframe-wasm.js fehlt")), 20000);
    })
      .then(() => {
        const z = Uint8Array.from(atob(window.__hassframeWasmZ), (c) => c.charCodeAt(0));
        return new Response(new Blob([z]).stream().pipeThrough(new DecompressionStream("deflate-raw"))).arrayBuffer();
      })
      .then((bin) => WebAssembly.instantiate(bin, { env: imports }))
      .then(({ instance }) => {
        X = instance.exports;
        if (X._initialize) X._initialize();
        return X;
      });
  }
  return wasmP;
}
function withStrings(strs, fn) {
  const ptrs = strs.map(put);
  try { return fn(...ptrs); } finally { ptrs.forEach((p) => p && X.hf_free(p)); }
}
function takeStr(p) {
  const s = cstr(p);
  if (p) X.hf_free(p);
  return s;
}
const wasmTemplate = (layout) => withStrings([JSON.stringify(layout)], (l) => takeStr(X.hf_w_template(l)));
const wasmForecasts = (layout) => withStrings([JSON.stringify(layout)], (l) => {
  const s = takeStr(X.hf_w_forecasts(l));
  return s ? s.split(",") : [];
});
function wasmCell(page, layoutStr, x, y, w, h) {
  const out = X.hf_alloc(16);
  withStrings([layoutStr], (l) => X.hf_w_cell(page.W, page.H, l, x, y, w, h, out));
  const r = new Int32Array(X.memory.buffer, out, 4);
  const res = { x: r[0], y: r[1], w: r[2], h: r[3] };
  X.hf_free(out);
  return res;
}

/* ---------------- Layout-Hilfen ---------------- */
function defaultLayout() {
  return {
    version: 1, footer: true,
    portrait: { cols: 6, rows: 10, widgets: [{ id: "uhr", type: "clock", x: 0, y: 0, w: 6, h: 2, date: true }] },
    landscape: { cols: 10, rows: 6, widgets: [{ id: "q_uhr", type: "clock", x: 0, y: 0, w: 5, h: 2, date: true }] },
  };
}
function fitWidget(w, p) {
  w.w = clamp(parseInt(w.w) || 1, 1, p.cols);
  w.h = clamp(parseInt(w.h) || 1, 1, p.rows);
  w.x = clamp(parseInt(w.x) || 0, 0, p.cols - w.w);
  w.y = clamp(parseInt(w.y) || 0, 0, p.rows - w.h);
}
function normalize(l) {
  l = l && typeof l === "object" ? l : defaultLayout();
  l.version = 1;
  if (l.footer === undefined) l.footer = true;
  for (const k of Object.keys(PAGES)) {
    const p = (l[k] = l[k] && typeof l[k] === "object" ? l[k] : {});
    p.cols = clamp(parseInt(p.cols) || PAGES[k].cols, 1, 16);
    p.rows = clamp(parseInt(p.rows) || PAGES[k].rows, 1, 20);
    p.widgets = Array.isArray(p.widgets) ? p.widgets.filter((w) => w && TYPES[w.type]) : [];
    for (const w of p.widgets) {
      fitWidget(w, p);
      if (w.type === "list")
        w.entities = (Array.isArray(w.entities) ? w.entities : [])
          .map((it) => (typeof it === "string" ? { entity: it } : it))
          .filter((it) => it && typeof it === "object");
    }
  }
  return l;
}
const overlaps = (a, b) => a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
function freeSpot(p, w, h, ignore) {
  for (let y = 0; y + h <= p.rows; y++)
    for (let x = 0; x + w <= p.cols; x++)
      if (!p.widgets.some((o) => o !== ignore && overlaps(o, { x, y, w, h }))) return { x, y };
  return null;
}
function walk(o, fn) {
  if (Array.isArray(o)) o.forEach((c) => walk(c, fn));
  else if (o && typeof o === "object") { fn(o); Object.values(o).forEach((c) => walk(c, fn)); }
}

/* ---------------- Karte ---------------- */
class HassframeDesigner extends HTMLElement {
  constructor() {
    super();
    this.attachShadow({ mode: "open" });
    this._page = null;      // "portrait" | "landscape" – bearbeitete Seite
    this._sel = null;       // id des ausgewählten Widgets
    this._addAt = null;     // {x, y}: leere Zelle angeklickt
    this._dirty = false;
    this._data = null;      // JSON-Text des Template-Ergebnisses
    this._tplErr = null;
    this._fc = {};          // Vorhersagen je Wetter-Entität
    this._fcTime = {};
    this._showGrid = true;
  }

  static getStubConfig() { return { layout: defaultLayout() }; }
  getCardSize() { return 14; }
  getGridOptions() { return { columns: "full", rows: "auto" }; }

  setConfig(config) {
    this._config = { ...DEFAULTS, ...config };
    if (!this._dirty) {
      this._layout = normalize(clone(config.layout || defaultLayout()));
      this._savedStr = JSON.stringify(this._layout);
    }
    if (this._ready) this._changed(true);
  }

  set hass(h) {
    const first = !this._hass;
    this._hass = h;
    if (first) this._init();
    else if (this._ready) this._hassUpdate();
  }

  connectedCallback() {
    this._timer = setInterval(() => { this._render(); this._loadForecasts(); }, 30000);
    this._onUnload = (e) => { if (this._dirty) { e.preventDefault(); e.returnValue = ""; } };
    window.addEventListener("beforeunload", this._onUnload);
    if (this._ready && !this._unsub) { this._tpl = null; this._subscribe(); }
  }

  disconnectedCallback() {
    clearInterval(this._timer);
    window.removeEventListener("beforeunload", this._onUnload);
    this._unsubscribe();
  }

  async _init() {
    this.shadowRoot.innerHTML = `<style>${STYLE}</style>
      <ha-card>
        <div class="top">
          <div class="tabs">
            <button data-page="portrait">Hochformat</button>
            <button data-page="landscape">Querformat</button>
          </div>
          <label class="devorient">Gerät zeigt
            <select id="orient">${ORIENTATIONS.map((o) => `<option>${o}</option>`).join("")}</select>
          </label>
          <div class="spacer"></div>
          <span id="state"></span>
          <button id="discard" class="flat">Verwerfen</button>
          <button id="save" class="primary">Speichern</button>
        </div>
        <div class="main">
          <div class="previewwrap" id="wrap">
            <div class="preview" id="preview">
              <canvas id="cv"></canvas>
              <div class="overlay" id="ov"></div>
            </div>
          </div>
          <div class="side" id="side"></div>
        </div>
        <datalist id="ents"></datalist>
        <datalist id="weathers"></datalist>
      </ha-card>`;
    const $ = (id) => this.shadowRoot.getElementById(id);
    this._cv = $("cv");
    this._ctx = this._cv.getContext("2d");
    this._ov = $("ov");
    this._side = $("side");
    this.shadowRoot.querySelectorAll(".tabs button").forEach((b) =>
      b.addEventListener("click", () => { this._page = b.dataset.page; this._sel = null; this._addAt = null; this._changed(false); }));
    $("save").addEventListener("click", () => this._save());
    $("discard").addEventListener("click", () => {
      this._layout = normalize(JSON.parse(this._savedStr));
      this._sel = null; this._addAt = null;
      this._changed(true);
    });
    $("orient").addEventListener("change", (e) => this._setOrientation(e.target.value));
    this._side.addEventListener("input", (e) => this._onInput(e, false));
    this._side.addEventListener("change", (e) => this._onInput(e, true));
    this._side.addEventListener("click", (e) => this._onSideClick(e));
    this._ov.addEventListener("pointerdown", (e) => this._onPointerDown(e));
    this.addEventListener("keydown", (e) => this._onKey(e));
    this.tabIndex = 0;
    new ResizeObserver(() => this._fit()).observe($("wrap"));

    try { await loadWasm(); }
    catch (err) { this._side.innerHTML = `<p class="err">Vorschau-Renderer nicht geladen: ${esc(err.message)}</p>`; return; }
    const o = this._hass.states[this._config.orientation_entity]?.state || "";
    this._page = o.startsWith("Querformat") ? "landscape" : "portrait";
    this._ready = true;
    this._fillEntities();
    this._changed(false);
    this._hassUpdate();
  }

  /* ---------- Zustand ---------- */
  get _p() { return this._layout[this._page]; }
  get _pageInfo() { return PAGES[this._page]; }
  _widget(id = this._sel) { return this._p.widgets.find((w) => w.id === id); }

  _changed(markDirty) {
    if (markDirty !== false) this._dirty = JSON.stringify(this._layout) !== this._savedStr;
    const r = this.shadowRoot;
    r.querySelectorAll(".tabs button").forEach((b) => b.classList.toggle("on", b.dataset.page === this._page));
    r.getElementById("save").disabled = !this._dirty || this._saving;
    r.getElementById("discard").disabled = !this._dirty || this._saving;
    r.getElementById("state").textContent = this._saving ? "Speichere …" : this._dirty ? "Nicht gespeichert" : "";
    this._renderSide();
    this._fit();
    this._render();
    this._subscribe();
    this._loadForecasts();
  }

  _hassUpdate() {
    const sel = this.shadowRoot.getElementById("orient");
    const o = this._hass.states[this._config.orientation_entity];
    sel.disabled = !o;
    sel.title = o ? "" : `${this._config.orientation_entity} fehlt`;
    if (o && sel.value !== o.state && this.shadowRoot.activeElement !== sel) sel.value = o.state;
    if (Object.keys(this._hass.states).length !== this._entCount) this._fillEntities();
    const b = this._hass.states[this._config.battery_entity];
    const key = b ? b.state + b.attributes.charging : "";
    if (key !== this._battKey) { this._battKey = key; this._render(); }
  }

  _fillEntities() {
    const st = this._hass.states;
    this._entCount = Object.keys(st).length;
    const opt = (e) => `<option value="${esc(e)}">${esc(st[e].attributes.friendly_name || "")}</option>`;
    const ids = Object.keys(st).sort();
    this.shadowRoot.getElementById("ents").innerHTML = ids.map(opt).join("");
    this.shadowRoot.getElementById("weathers").innerHTML = ids.filter((e) => e.startsWith("weather.")).map(opt).join("");
  }

  /* ---------- Vorschau ---------- */
  _fit() {
    if (!this._page) return;
    const pg = this._pageInfo;
    const wrap = this.shadowRoot.getElementById("wrap");
    const avW = Math.max(200, wrap.clientWidth - 24);
    const avH = Math.max(300, window.innerHeight - wrap.getBoundingClientRect().top - 32);
    this._scale = Math.min(avW / pg.W, avH / pg.H, 1);
    const prev = this.shadowRoot.getElementById("preview");
    prev.style.width = Math.round(pg.W * this._scale) + "px";
    prev.style.height = Math.round(pg.H * this._scale) + "px";
    this._renderOverlay();
  }

  _render() {
    if (!this._ready) return;
    const pg = this._pageInfo;
    if (this._cv.width !== pg.W || this._cv.height !== pg.H) { this._cv.width = pg.W; this._cv.height = pg.H; }
    target = this._ctx;
    const now = new Date();
    const b = this._hass.states[this._config.battery_entity];
    const batt = b && !isNaN(parseInt(b.state)) ? parseInt(b.state) : -1;
    const fc = JSON.stringify(this._fc);
    const stand = `${String(now.getHours()).padStart(2, "0")}:${String(now.getMinutes()).padStart(2, "0")}`;
    const status = this._tplErr ? "Template: " + this._tplErr : "";
    withStrings([JSON.stringify(this._layout), this._data, fc, status, stand], (l, d, f, s, st) =>
      X.hf_w_render(pg.W, pg.H, l, d, f, now.getFullYear(), now.getMonth() + 1, now.getDate(),
        now.getHours(), now.getMinutes(), now.getDay(), s, st, batt, b?.attributes?.charging ? 1 : 0));
  }

  _renderOverlay() {
    if (!this._ready || !this._scale) return;
    const p = this._p, pg = this._pageInfo, s = this._scale;
    const ls = JSON.stringify(this._layout);
    const px = (r) => `left:${r.x * s}px;top:${r.y * s}px;width:${r.w * s}px;height:${r.h * s}px`;
    let html = "";
    if (this._showGrid)
      for (let y = 0; y < p.rows; y++)
        for (let x = 0; x < p.cols; x++) {
          const add = this._addAt && this._addAt.x === x && this._addAt.y === y ? " add" : "";
          html += `<div class="cell${add}" data-x="${x}" data-y="${y}" style="${px(wasmCell(pg, ls, x, y, 1, 1))}"></div>`;
        }
    for (const w of p.widgets) {
      const bad = p.widgets.some((o) => o !== w && overlaps(o, w));
      html += `<div class="w${w.id === this._sel ? " sel" : ""}${bad ? " bad" : ""}" data-id="${esc(w.id)}"
        style="${px(wasmCell(pg, ls, w.x, w.y, w.w, w.h))}" title="${esc(TYPES[w.type].name)}${bad ? " – überlappt" : ""}">
        <span class="tag">${esc(TYPES[w.type].name)}</span><div class="handle" data-resize="1"></div></div>`;
    }
    // Rastermaß in Bildschirmpixeln (für Ziehen)
    const a = wasmCell(pg, ls, 0, 0, 1, 1);
    const bx = wasmCell(pg, ls, Math.min(1, p.cols - 1), Math.min(1, p.rows - 1), 1, 1);
    this._pitch = { x: (p.cols > 1 ? bx.x - a.x : a.w) * s, y: (p.rows > 1 ? bx.y - a.y : a.h) * s };
    this._ov.innerHTML = html;
  }

  /* ---------- Ziehen / Größe ändern ---------- */
  _onPointerDown(e) {
    const wEl = e.target.closest(".w");
    const cell = e.target.closest(".cell");
    if (!wEl) {
      if (cell) {
        this._sel = null;
        this._addAt = { x: +cell.dataset.x, y: +cell.dataset.y };
        this._renderSide();
        this._renderOverlay();
      }
      return;
    }
    e.preventDefault();
    this.focus({ preventScroll: true });
    const w = this._widget(wEl.dataset.id);
    if (this._sel !== w.id || this._addAt) {
      this._sel = w.id; this._addAt = null;
      this._renderSide();
    }
    const resize = !!e.target.dataset.resize;
    const start = { px: e.clientX, py: e.clientY, x: w.x, y: w.y, w: w.w, h: w.h };
    const p = this._p;
    const move = (ev) => {
      const dx = Math.round((ev.clientX - start.px) / this._pitch.x);
      const dy = Math.round((ev.clientY - start.py) / this._pitch.y);
      const old = `${w.x},${w.y},${w.w},${w.h}`;
      if (resize) {
        w.w = clamp(start.w + dx, 1, p.cols - w.x);
        w.h = clamp(start.h + dy, 1, p.rows - w.y);
      } else {
        w.x = clamp(start.x + dx, 0, p.cols - w.w);
        w.y = clamp(start.y + dy, 0, p.rows - w.h);
      }
      if (old !== `${w.x},${w.y},${w.w},${w.h}`) {
        this._renderOverlay();
        this._render();
        this._updatePosFields(w);
      }
    };
    const up = () => {
      window.removeEventListener("pointermove", move);
      window.removeEventListener("pointerup", up);
      this._changed(true);
    };
    window.addEventListener("pointermove", move);
    window.addEventListener("pointerup", up);
    this._renderOverlay();
  }

  _onKey(e) {
    if (e.composedPath()[0]?.matches?.("input, textarea, select")) return;
    const w = this._widget();
    if (!w) return;
    const p = this._p;
    const mv = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] }[e.key];
    if (e.key === "Delete" || e.key === "Backspace") { this._remove(w); e.preventDefault(); }
    else if (e.key === "Escape") { this._sel = null; this._changed(false); }
    else if (mv) {
      if (e.shiftKey) { w.w = clamp(w.w + mv[0], 1, p.cols - w.x); w.h = clamp(w.h + mv[1], 1, p.rows - w.y); }
      else { w.x = clamp(w.x + mv[0], 0, p.cols - w.w); w.y = clamp(w.y + mv[1], 0, p.rows - w.h); }
      e.preventDefault();
      this._changed(true);
    }
  }

  /* ---------- Widgets bearbeiten ---------- */
  _newId(type) {
    const all = new Set([...this._layout.portrait.widgets, ...this._layout.landscape.widgets].map((w) => w.id));
    let i = 1;
    while (all.has(`${type}${i}`)) i++;
    return `${type}${i}`;
  }

  _add(type, at) {
    const p = this._p;
    let [w, h] = TYPES[type].size;
    w = Math.min(w, p.cols); h = Math.min(h, p.rows);
    let pos;
    if (at) {
      // so groß wie möglich (bis Standardgröße) ab der angeklickten Zelle, ohne zu überlappen
      const free = (ww, hh) => at.x + ww <= p.cols && at.y + hh <= p.rows &&
        !p.widgets.some((o) => overlaps(o, { x: at.x, y: at.y, w: ww, h: hh }));
      while (w > 1 && !free(w, h)) w--;
      while (h > 1 && !free(w, h)) h--;
      pos = { x: Math.min(at.x, p.cols - w), y: Math.min(at.y, p.rows - h) };
    } else {
      pos = freeSpot(p, w, h);
      if (!pos) { w = 1; h = 1; pos = freeSpot(p, 1, 1) || { x: 0, y: 0 }; }
    }
    const wd = { id: this._newId(type), type, x: pos.x, y: pos.y, w, h };
    const weather = Object.keys(this._hass.states).find((e) => e.startsWith("weather."));
    if ((type === "weather" || type === "forecast") && weather) wd.entity = weather;
    if (type === "text") wd.text = "Text";
    if (type === "qr") { wd.caption = "Gäste-WLAN"; wd.security = "WPA"; }
    if (type === "list") wd.entities = [];
    fitWidget(wd, p);
    p.widgets.push(wd);
    this._sel = wd.id;
    this._addAt = null;
    this._changed(true);
  }

  _remove(w) {
    this._p.widgets = this._p.widgets.filter((o) => o !== w);
    this._sel = null;
    this._changed(true);
  }

  _copyToOther(w) {
    const other = this._page === "portrait" ? "landscape" : "portrait";
    const p = this._layout[other];
    const c = clone(w);
    c.id = this._newId(w.type);
    fitWidget(c, p);
    const spot = freeSpot(p, c.w, c.h);
    if (spot) Object.assign(c, spot);
    p.widgets.push(c);
    this._changed(true);
    this._toast(`Ins ${PAGES[other].name} kopiert`);
  }

  _onSideClick(e) {
    const b = e.target.closest("button");
    if (!b) return;
    const w = this._widget();
    const a = b.dataset.act;
    if (a === "add") this._add(b.dataset.type, this._addAt);
    else if (a === "cancel-add") { this._addAt = null; this._renderSide(); this._renderOverlay(); }
    else if (a === "del" && w) this._remove(w);
    else if (a === "dup" && w) {
      const c = clone(w);
      c.id = this._newId(w.type);
      const spot = freeSpot(this._p, c.w, c.h);
      if (spot) Object.assign(c, spot);
      this._p.widgets.push(c);
      this._sel = c.id;
      this._changed(true);
    } else if (a === "copy" && w) this._copyToOther(w);
    else if (a === "front" && w) { this._p.widgets = this._p.widgets.filter((o) => o !== w).concat([w]); this._changed(true); }
    else if (a === "close") { this._sel = null; this._changed(false); }
    else if (a === "le-add" && w) { w.entities.push({ entity: "" }); this._changed(true); }
    else if (a === "le-del" && w) { w.entities.splice(+b.dataset.i, 1); this._changed(true); }
    else if (a === "le-up" && w) {
      const i = +b.dataset.i;
      if (i > 0) { [w.entities[i - 1], w.entities[i]] = [w.entities[i], w.entities[i - 1]]; this._changed(true); }
    } else if (a === "grid") { this._showGrid = !this._showGrid; this._renderSide(); this._renderOverlay(); }
    else if (a === "clear-page" && confirm(`Alle Widgets im ${this._pageInfo.name} löschen?`)) {
      this._p.widgets = []; this._sel = null; this._changed(true);
    }
  }

  _onInput(e, committed) {
    const el = e.target;
    const k = el.dataset.k, le = el.dataset.le, pk = el.dataset.pk;
    let v = el.type === "checkbox" ? el.checked : el.value;
    if (el.type === "number") v = parseInt(v);
    if (pk) {               // Seiten- / Layout-Einstellungen
      if (pk === "footer") this._layout.footer = v;
      else if (!isNaN(v)) {
        this._p[pk] = clamp(v, 1, pk === "cols" ? 16 : 20);
        this._p.widgets.forEach((w) => fitWidget(w, this._p));
      }
      if (committed) this._changed(true); else this._quick();
      return;
    }
    const w = this._widget();
    if (!w) return;
    if (le) {               // Zeile einer Werteliste
      const it = w.entities[+el.dataset.i];
      if (it) { if (v) it[le] = v; else delete it[le]; }
    } else if (["x", "y", "w", "h"].includes(k)) {
      if (isNaN(v)) return;
      w[k] = v;
      fitWidget(w, this._p);
      if (committed) this._updatePosFields(w);
    } else if (k) {
      if (v === "" || v === null || (k === "days" && isNaN(v))) delete w[k]; else w[k] = v;
    }
    this._quick();
  }

  // schnelle Aktualisierung beim Tippen: Vorschau + Status, Seitenleiste bleibt stehen
  _quick() {
    this._dirty = JSON.stringify(this._layout) !== this._savedStr;
    const r = this.shadowRoot;
    r.getElementById("save").disabled = !this._dirty || this._saving;
    r.getElementById("discard").disabled = !this._dirty || this._saving;
    r.getElementById("state").textContent = this._dirty ? "Nicht gespeichert" : "";
    this._renderOverlay();
    this._render();
    clearTimeout(this._subT);
    this._subT = setTimeout(() => { this._subscribe(); this._loadForecasts(); }, 500);
  }

  _updatePosFields(w) {
    for (const k of ["x", "y", "w", "h"]) {
      const el = this._side.querySelector(`[data-k="${k}"]`);
      if (el && this.shadowRoot.activeElement !== el) el.value = w[k];
    }
  }

  /* ---------- Seitenleiste ---------- */
  _renderSide() {
    if (!this._ready) return;
    const w = this._widget();
    const p = this._p;
    const typeButtons = Object.entries(TYPES).map(([t, d]) =>
      `<button class="type" data-act="add" data-type="${t}"><ha-icon icon="${d.icon}"></ha-icon>${d.name}</button>`).join("");
    let html = "";
    if (this._tplErr) html += `<p class="err">Fehler im Template: ${esc(this._tplErr)}</p>`;
    if (w) html += this._editor(w);
    else if (this._addAt)
      html += `<h3>Neues Widget an Spalte ${this._addAt.x + 1}, Zeile ${this._addAt.y + 1}</h3>
        <div class="types">${typeButtons}</div>
        <button class="flat" data-act="cancel-add">Abbrechen</button>`;
    else
      html += `<h3>Widget hinzufügen</h3><div class="types">${typeButtons}</div>
        <p class="hint">Oder eine leere Zelle in der Vorschau anklicken. Widgets mit der Maus verschieben,
        an der Ecke unten rechts die Größe ändern. Mit der Tastatur: Pfeile verschieben, Umschalt+Pfeile ändern die Größe,
        Entf löscht.</p>
        <h3>${this._pageInfo.name}</h3>
        <div class="row">
          <label>Spalten <input type="number" min="1" max="16" data-pk="cols" value="${p.cols}"></label>
          <label>Zeilen <input type="number" min="1" max="20" data-pk="rows" value="${p.rows}"></label>
        </div>
        <label class="check"><input type="checkbox" data-pk="footer" ${this._layout.footer ? "checked" : ""}>
          Statuszeile (Stand, Akku) – Fehler erscheinen immer</label>
        <div class="row">
          <button class="flat" data-act="grid">${this._showGrid ? "Raster ausblenden" : "Raster einblenden"}</button>
          <button class="flat danger" data-act="clear-page">Alle löschen</button>
        </div>
        <p class="hint">Gespeichert wird beides, Hoch- und Querformat. Welches das PocketBook zeigt, stellst du oben bei
        „Gerät zeigt“ ein. Nach dem Speichern übernimmt das Gerät das Layout beim nächsten Aktualisieren (sofort, wenn du
        aufs Display tippst).</p>`;
    this._side.innerHTML = html;
  }

  _editor(w) {
    const t = TYPES[w.type];
    const f = {
      text: (k, label, ph = "") =>
        `<label>${label}<input type="text" data-k="${k}" value="${esc(w[k] ?? "")}" placeholder="${esc(ph)}"></label>`,
      ent: (k, label, list = "ents") =>
        `<label>${label}<input type="text" list="${list}" data-k="${k}" value="${esc(w[k] ?? "")}" placeholder="z. B. sensor.…" spellcheck="false"></label>`,
      check: (k, label, def) =>
        `<label class="check"><input type="checkbox" data-k="${k}" ${(w[k] ?? def) ? "checked" : ""}> ${label}</label>`,
      select: (k, label, opts, def) =>
        `<label>${label}<select data-k="${k}">${opts.map(([v, n]) =>
          `<option value="${v}" ${(w[k] ?? def) === v ? "selected" : ""}>${n}</option>`).join("")}</select></label>`,
    };
    const frameDef = w.type === "entity" || w.type === "list";
    let body = "";
    switch (w.type) {
      case "clock":
        body = f.check("date", "Datum darunter anzeigen", true);
        break;
      case "date":
        body = f.select("format", "Format", [["long", "Donnerstag, 10. Dezember 2026"], ["short", "Do, 10.12."], ["weekday", "Donnerstag"]], "long") +
          f.select("align", "Ausrichtung", [["left", "links"], ["center", "zentriert"], ["right", "rechts"]], "center");
        break;
      case "weather":
        body = f.ent("entity", "Wetter-Entität", "weathers") + f.check("details", "Feuchte und Wind anzeigen", true);
        break;
      case "forecast":
        body = f.ent("entity", "Wetter-Entität", "weathers") +
          `<label>Tage (0 = so viele wie passen)<input type="number" min="0" max="7" data-k="days" value="${w.days ?? 0}"></label>`;
        break;
      case "entity": {
        const st = this._hass.states[w.entity];
        body = f.ent("entity", "Entität") + f.text("name", "Name", st?.attributes?.friendly_name || "Name aus HA") +
          f.check("show_name", "Name anzeigen", true) +
          f.select("align", "Wert", [["left", "links"], ["center", "zentriert"]], "left");
        break;
      }
      case "list":
        body = f.text("title", "Überschrift", "keine") +
          `<div class="lehead">Entitäten</div>` +
          (w.entities || []).map((it, i) => {
            const st = this._hass.states[it.entity];
            return `<div class="le">
              <input type="text" list="ents" data-le="entity" data-i="${i}" value="${esc(it.entity || "")}" placeholder="Entität" spellcheck="false">
              <input type="text" data-le="name" data-i="${i}" value="${esc(it.name || "")}" placeholder="${esc(st?.attributes?.friendly_name || "Name")}">
              <button class="icon" data-act="le-up" data-i="${i}" title="nach oben"><ha-icon icon="mdi:arrow-up"></ha-icon></button>
              <button class="icon" data-act="le-del" data-i="${i}" title="entfernen"><ha-icon icon="mdi:close"></ha-icon></button>
            </div>`;
          }).join("") +
          `<button class="flat" data-act="le-add"><ha-icon icon="mdi:plus"></ha-icon> Entität hinzufügen</button>` +
          f.check("lines", "Trennlinien", true);
        break;
      case "text":
        body = `<label>Text (darf ein Template sein, z. B. {{ states('sensor.x') }})
            <textarea data-k="text" rows="4" spellcheck="false">${esc(w.text ?? "")}</textarea></label>` +
          f.select("size", "Größe", [["auto", "automatisch"], ["s", "klein"], ["m", "mittel"], ["l", "groß"], ["xl", "sehr groß"]], "auto") +
          f.select("align", "Ausrichtung", [["left", "links"], ["center", "zentriert"], ["right", "rechts"]], "center") +
          f.select("color", "Farbe", [["black", "schwarz"], ["gray", "grau"]], "black") +
          f.check("bold", "fett", false);
        break;
      case "qr":
        body = f.text("ssid", "WLAN-Name (SSID)", "z. B. Gäste-WLAN") +
          f.text("password", "Passwort", "") +
          f.select("security", "Verschlüsselung", [["WPA", "WPA/WPA2/WPA3"], ["WEP", "WEP"], ["nopass", "offen (ohne Passwort)"]], "WPA") +
          f.check("hidden", "verstecktes Netz", false) +
          f.text("caption", "Überschrift", "keine") +
          f.check("show_info", "Netz und Passwort als Text darunter", true) +
          `<p class="hint">Gäste scannen den Code mit der Handykamera und sind verbunden. Das Passwort steht in der
            Dashboard-Konfiguration und ist für alle HA-Benutzer lesbar – am besten nur fürs Gäste-WLAN verwenden.</p>`;
        break;
    }
    return `<div class="edhead"><ha-icon icon="${t.icon}"></ha-icon><h3>${t.name}</h3>
        <button class="icon" data-act="close" title="Schließen"><ha-icon icon="mdi:close"></ha-icon></button></div>
      ${body}
      ${f.check("frame", "Rahmen", frameDef)}
      <div class="row pos">
        <label>Spalte<input type="number" data-k="x" min="0" value="${w.x}"></label>
        <label>Zeile<input type="number" data-k="y" min="0" value="${w.y}"></label>
        <label>Breite<input type="number" data-k="w" min="1" value="${w.w}"></label>
        <label>Höhe<input type="number" data-k="h" min="1" value="${w.h}"></label>
      </div>
      <div class="row">
        <button class="flat" data-act="dup"><ha-icon icon="mdi:content-copy"></ha-icon> Duplizieren</button>
        <button class="flat" data-act="copy"><ha-icon icon="mdi:phone-rotate-landscape"></ha-icon> Ins ${this._page === "portrait" ? "Querformat" : "Hochformat"}</button>
        <button class="flat" data-act="front" title="über überlappende Widgets legen"><ha-icon icon="mdi:arrange-bring-to-front"></ha-icon></button>
        <button class="flat danger" data-act="del"><ha-icon icon="mdi:delete"></ha-icon> Löschen</button>
      </div>`;
  }

  /* ---------- Daten aus HA ---------- */
  async _subscribe() {
    if (!this._ready || !this.isConnected) return;
    const tpl = wasmTemplate(this._layout);
    if (tpl === this._tpl) return;
    this._tpl = tpl;
    await this._unsubscribe();
    const gen = (this._gen = (this._gen || 0) + 1);
    try {
      const unsub = await this._hass.connection.subscribeMessage((msg) => {
        if (gen !== this._gen) return;
        const hadErr = !!this._tplErr;
        if (msg.error) this._tplErr = String(msg.error);
        else if ("result" in msg) {
          this._data = typeof msg.result === "string" ? msg.result : JSON.stringify(msg.result);
          this._tplErr = null;
        }
        this._render();
        if (hadErr !== !!this._tplErr) this._renderSide();
      }, { type: "render_template", template: tpl, strict: false, report_errors: true });
      if (gen === this._gen) this._unsub = unsub;
      else unsub();
    } catch (err) {
      this._tplErr = err.message || String(err);
      this._renderSide();
      this._render();
    }
  }

  async _unsubscribe() {
    const u = this._unsub;
    this._unsub = null;
    this._gen = (this._gen || 0) + 1;
    if (u) try { await u(); } catch (_) { /* Verbindung schon zu */ }
  }

  async _loadForecasts() {
    if (!this._ready) return;
    const now = Date.now();
    for (const e of wasmForecasts(this._layout)) {
      if (this._fcTime[e] && now - this._fcTime[e] < 30 * 60000) continue;
      this._fcTime[e] = now;
      try {
        const r = await this._hass.connection.sendMessagePromise({
          type: "call_service", domain: "weather", service: "get_forecasts",
          service_data: { type: "daily" }, target: { entity_id: e }, return_response: true,
        });
        this._fc[e] = r?.response?.[e]?.forecast || [];
      } catch (err) {
        this._fc[e] = [];
      }
      this._render();
    }
  }

  /* ---------- Speichern / Ausrichtung ---------- */
  _urlPath() {
    if (this._config.dashboard) return this._config.dashboard;
    const seg = location.pathname.split("/")[1];
    return seg && seg !== "lovelace" ? seg : null;
  }

  async _save() {
    if (this._saving) return;
    this._saving = true;
    this._changed(false);
    const conn = this._hass.connection;
    const url_path = this._urlPath();
    try {
      const cfg = await conn.sendMessagePromise({ type: "lovelace/config", url_path, force: true });
      let n = 0;
      walk(cfg, (o) => { if (o.type === CARD) { o.layout = clone(this._layout); n++; } });
      if (!n) throw new Error("Designer-Karte nicht in der Dashboard-Konfiguration gefunden");
      await conn.sendMessagePromise({ type: "lovelace/config/save", url_path, config: cfg });
      this._savedStr = JSON.stringify(this._layout);
      this._dirty = false;
      this._toast("Gespeichert. Das PocketBook übernimmt es beim nächsten Aktualisieren.");
    } catch (err) {
      this._toast("Speichern fehlgeschlagen: " + (err.message || err.code || err));
    }
    this._saving = false;
    this._changed(false);
  }

  _setOrientation(o) {
    const ent = this._config.orientation_entity;
    if (!this._hass.states[ent]) return;
    this._hass.callService("input_select", "select_option", { option: o }, { entity_id: ent });
    const page = o.startsWith("Querformat") ? "landscape" : "portrait";
    if (page !== this._page) { this._page = page; this._sel = null; this._addAt = null; this._changed(false); }
  }

  _toast(message) {
    this.dispatchEvent(new CustomEvent("hass-notification", { detail: { message }, bubbles: true, composed: true }));
  }
}

const STYLE = `
  :host { display: block; outline: none; }
  ha-card { padding: 12px; overflow: hidden; }
  .top { display: flex; align-items: center; gap: 12px; flex-wrap: wrap; margin-bottom: 12px; }
  .tabs { display: flex; border: 1px solid var(--divider-color); border-radius: 8px; overflow: hidden; }
  .tabs button { border: 0; background: none; padding: 8px 14px; cursor: pointer; color: var(--primary-text-color); font: inherit; }
  .tabs button.on { background: var(--primary-color); color: var(--text-primary-color, #fff); }
  .devorient { display: flex; align-items: center; gap: 6px; color: var(--secondary-text-color); }
  .spacer { flex: 1; }
  #state { color: var(--warning-color, #c77700); font-size: 0.9em; }
  button { font: inherit; }
  button.primary, button.flat { border-radius: 8px; padding: 7px 14px; cursor: pointer; display: inline-flex; align-items: center; gap: 4px; }
  button.primary { background: var(--primary-color); color: var(--text-primary-color, #fff); border: 0; }
  button.flat { background: none; border: 1px solid var(--divider-color); color: var(--primary-text-color); }
  button.danger { color: var(--error-color, #db4437); }
  button:disabled { opacity: 0.45; cursor: default; }
  button.icon { background: none; border: 0; cursor: pointer; color: var(--secondary-text-color); padding: 2px; }
  ha-icon { --mdc-icon-size: 20px; }
  .main { display: flex; gap: 16px; align-items: flex-start; }
  .previewwrap { flex: 1; min-width: 0; display: flex; justify-content: center; }
  .preview { position: relative; box-shadow: 0 0 0 10px #2b2b2b, 0 4px 24px rgba(0,0,0,.4); border-radius: 2px; margin: 10px; background: #fff; }
  canvas { width: 100%; height: 100%; display: block; }
  .overlay { position: absolute; inset: 0; touch-action: none; }
  .cell { position: absolute; outline: 1px dashed rgba(0,0,0,.13); outline-offset: -1px; cursor: copy; }
  .cell:hover { background: rgba(3,169,244,.08); }
  .cell.add { background: rgba(3,169,244,.18); outline: 2px solid var(--primary-color); }
  .w { position: absolute; border: 2px solid transparent; cursor: move; box-sizing: border-box; border-radius: 3px; }
  .w:hover { border-color: rgba(3,169,244,.6); }
  .w.sel { border-color: var(--primary-color); background: rgba(3,169,244,.06); }
  .w.bad { border-color: var(--error-color, #db4437); border-style: dashed; }
  .tag { position: absolute; left: 0; top: 0; font-size: 11px; background: var(--primary-color); color: #fff; padding: 0 5px;
         border-radius: 0 0 4px 0; opacity: 0; pointer-events: none; }
  .w:hover .tag, .w.sel .tag { opacity: .9; }
  .handle { position: absolute; right: -7px; bottom: -7px; width: 14px; height: 14px; border-radius: 50%;
            background: var(--primary-color); cursor: nwse-resize; display: none; border: 2px solid #fff; }
  .w.sel .handle, .w:hover .handle { display: block; }
  .side { width: 340px; flex: none; display: flex; flex-direction: column; gap: 10px; }
  .side h3 { margin: 4px 0 0; font-size: 1.05em; font-weight: 500; }
  .side label { display: flex; flex-direction: column; gap: 3px; font-size: 0.9em; color: var(--secondary-text-color); }
  .side label.check { flex-direction: row; align-items: center; gap: 8px; color: var(--primary-text-color); }
  .side input[type=text], .side input[type=number], .side select, .side textarea, .devorient select {
    font: inherit; color: var(--primary-text-color); background: var(--card-background-color, #fff);
    border: 1px solid var(--divider-color); border-radius: 6px; padding: 6px 8px; box-sizing: border-box; width: 100%; }
  .devorient select { width: auto; }
  .side textarea { font-family: monospace; resize: vertical; }
  .types { display: grid; grid-template-columns: 1fr 1fr; gap: 6px; }
  button.type { display: flex; align-items: center; gap: 8px; padding: 10px; border: 1px solid var(--divider-color);
                border-radius: 8px; background: none; cursor: pointer; color: var(--primary-text-color); text-align: left; }
  button.type:hover { border-color: var(--primary-color); }
  .row { display: flex; gap: 8px; flex-wrap: wrap; }
  .row.pos label { flex: 1; min-width: 60px; }
  .row label { flex: 1; }
  .edhead { display: flex; align-items: center; gap: 8px; }
  .edhead h3 { flex: 1; margin: 0; }
  .lehead { font-size: 0.9em; color: var(--secondary-text-color); }
  .le { display: flex; gap: 4px; align-items: center; }
  .le input { min-width: 0; }
  .hint { color: var(--secondary-text-color); font-size: 0.85em; margin: 0; }
  .err { color: var(--error-color, #db4437); font-size: 0.9em; margin: 0; white-space: pre-wrap; }
  @media (max-width: 900px) { .main { flex-direction: column; } .side { width: 100%; } }
`;

if (!customElements.get("hassframe-designer")) {
  customElements.define("hassframe-designer", HassframeDesigner);
  window.customCards = window.customCards || [];
  window.customCards.push({ type: "hassframe-designer", name: "PocketBook Designer", description: "Layout des PocketBook-Bilderrahmens gestalten" });
}
