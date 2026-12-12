// Pixel Tester – Weboberfläche. Nutzt ausschließlich die JSON-API unter /api/
// (dieselbe Schnittstelle wird später von der Android-App verwendet).
'use strict';

const $ = (id) => document.getElementById(id);

let lastStatus = null;
let pollTimer = null;

// ---------------------------------------------------------------------------
// API
// ---------------------------------------------------------------------------

async function api(path, body) {
  const opts = body === undefined
    ? { cache: 'no-store' }
    : { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) };
  const res = await fetch('/api/' + path, opts);
  let data = {};
  try { data = await res.json(); } catch (e) { /* leer */ }
  if (!res.ok) {
    throw new Error(data.error || ('HTTP ' + res.status));
  }
  return data;
}

// ---------------------------------------------------------------------------
// Anzeige-Hilfen
// ---------------------------------------------------------------------------

function el(tag, attrs, ...children) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs || {})) {
    if (k === 'class') e.className = v; else e.setAttribute(k, v);
  }
  for (const c of children) {
    if (c !== null && c !== undefined) e.append(c);
  }
  return e;
}

function link(url) {
  return el('a', { href: url }, url);
}

function setContent(id, ...children) {
  const e = $(id);
  e.replaceChildren(...children);
}

function fmtUptime(s) {
  const d = Math.floor(s / 86400);
  const h = Math.floor((s % 86400) / 3600);
  const m = Math.floor((s % 3600) / 60);
  if (d) return `${d} d ${h} h`;
  if (h) return `${h} h ${m} min`;
  return `${m} min ${s % 60} s`;
}

function signal(rssi) {
  if (rssi >= -55) return 'sehr gut';
  if (rssi >= -67) return 'gut';
  if (rssi >= -75) return 'mittel';
  return 'schwach';
}

// ---------------------------------------------------------------------------
// Geräteinfo
// ---------------------------------------------------------------------------

async function loadInfo() {
  try {
    const i = await api('info');
    $('dev-name').textContent = i.name;
    $('i-protocol').textContent = `${i.protocol} ${i.mode}`;
    $('i-order').textContent = i.mode === 'W' ? '– (weiße Streifen)'
      : `${i.order} ${i.order_custom ? '(ermittelt/eingestellt)' : '(Standard des ICs)'}`;
    $('i-pixels').textContent = `${i.pixel_count} an GPIO ${i.pixel_gpio}`;
    $('i-version').textContent = `${i.version} (ESP-IDF ${i.idf})`;
    setContent('i-hostname', link(`http://${i.hostname}/`));
    $('i-uptime').textContent = fmtUptime(i.uptime_s);
    $('i-heap').textContent = `${Math.round(i.free_heap / 1024)} kB (min. ${Math.round(i.free_heap_min / 1024)} kB)`;
    $('i-reset').textContent = i.reset_reason;
    $('footer').textContent = i.fs_ok ? '' : 'Hinweis: Dateisystem nicht gemountet.';
  } catch (e) {
    $('footer').textContent = 'Keine Verbindung zum Tester: ' + e.message;
  }
}

// ---------------------------------------------------------------------------
// Konfiguration
// ---------------------------------------------------------------------------

let cfgOptions = null;
let cfgDirty = false;   // Formular vom Benutzer geändert -> nicht überschreiben

function fillSelect(sel, items, value) {
  sel.replaceChildren(...items.map(([v, label]) => {
    const o = el('option', { value: v }, label);
    if (v === value) o.selected = true;
    return o;
  }));
}

const MODE_LABELS = {
  RGB: 'RGB',
  RGBW: 'RGBW',
  W: 'W – weiß (3 weiße Pixel je IC)',
};

function updateModeSelect(mode) {
  const ic = cfgOptions.ics.find((x) => x.name === $('c-ic').value);
  const modes = ic ? ic.modes : [];
  const value = modes.includes(mode) ? mode : modes[0];
  fillSelect($('c-mode'), modes.map((m) => [m, MODE_LABELS[m] || m]), value);
  $('c-mode').disabled = modes.length <= 1;
  $('c-mode-hint').textContent = modes.length <= 1 ? 'durch den IC-Typ festgelegt' : '';
  updateModeDependent($('c-test').value);
}

// Pixel-Hinweis und Testmodi hängen vom IC-Modus ab
function updateModeDependent(testMode) {
  const mode = $('c-mode').value;
  const max = cfgOptions.pixel_count_max;
  $('c-count-hint').textContent = mode === 'W'
    ? `1 – ${max} ICs, jeder IC steuert 3 weiße Pixel`
    : `1 – ${max}`;
  const tests = cfgOptions.test_modes.filter((t) => !t.modes || t.modes.includes(mode));
  const value = tests.some((t) => t.id === testMode) ? testMode : (tests[0] && tests[0].id);
  fillSelect($('c-test'), tests.map((t) => [t.id, t.name]), value);
}

// "2 Hz (alle 0,5 s)" – Schritte pro Sekunde und Dauer eines Schritts
function showSpeed() {
  const hz = Number($('c-speed').value);
  const fmt = (x) => String(Math.round(x * 100) / 100).replace('.', ',');
  $('c-speed-val').textContent = `${fmt(hz)} Hz (alle ${fmt(1 / hz)} s)`;
}

function showBright() {
  $('c-bright-val').textContent = `${$('c-bright').value} %`;
}

function renderConfig(c) {
  cfgOptions = c.options;
  fillSelect($('c-ic'), c.options.ics.map((x) => [x.name, x.name]), c.ic);
  $('c-count').max = c.options.pixel_count_max;
  $('c-count').value = c.pixel_count;
  $('c-speed').min = c.options.speed_hz_min;
  $('c-speed').max = c.options.speed_hz_max;
  $('c-speed').step = c.options.speed_hz_step;
  $('c-speed').value = c.speed_hz;
  showSpeed();
  $('c-bright').min = c.options.brightness_min;
  $('c-bright').max = c.options.brightness_max;
  $('c-bright').step = c.options.brightness_step;
  $('c-bright').value = c.brightness;
  showBright();
  $('c-test').replaceChildren();
  updateModeSelect(c.mode);
  updateModeDependent(c.test_mode);
  cfgDirty = false;
}

async function loadConfig() {
  if (cfgDirty) return;
  try {
    renderConfig(await api('config'));
  } catch (e) {
    $('cfg-msg').textContent = 'Konfiguration nicht lesbar: ' + e.message;
    $('cfg-msg').className = 'small err';
  }
}

async function saveConfig(ev) {
  ev.preventDefault();
  const msg = $('cfg-msg');
  const count = Number($('c-count').value);
  const max = cfgOptions ? cfgOptions.pixel_count_max : 3500;
  if (!Number.isInteger(count) || count < 1 || count > max) {
    msg.textContent = `Pixel-Anzahl muss zwischen 1 und ${max} liegen.`;
    msg.className = 'small err';
    return;
  }
  $('btn-cfg').disabled = true;
  try {
    const c = await api('config', {
      ic: $('c-ic').value,
      mode: $('c-mode').value,
      pixel_count: count,
      test_mode: $('c-test').value,
      speed_hz: Number($('c-speed').value),
      brightness: Number($('c-bright').value),
    });
    renderConfig(c);
    msg.textContent = 'Übernommen und gespeichert.';
    msg.className = 'small ok';
    loadInfo();
  } catch (e) {
    msg.textContent = 'Fehler: ' + e.message;
    msg.className = 'small err';
  } finally {
    $('btn-cfg').disabled = false;
  }
}

// ---------------------------------------------------------------------------
// WLAN-Status
// ---------------------------------------------------------------------------

function renderStatus(s) {
  // Access Point
  if (s.ap.active) {
    setContent('w-ap',
      el('span', { class: 'ok' }, 'aktiv'),
      ` – „${s.ap.ssid}“, `, link(`http://${s.ap.ip}/`),
      `, ${s.ap.clients} Gerät(e) verbunden`);
  } else {
    setContent('w-ap', el('span', { class: 'muted' }, 'aus'));
  }

  // Client
  if (s.sta.connected) {
    setContent('w-sta',
      el('span', { class: 'ok' }, 'verbunden'),
      ` mit „${s.sta.ssid}“`, el('br'),
      'IP ', link(`http://${s.sta.ip}/`), ' · ', link(`http://${s.hostname}/`), el('br'),
      el('span', { class: 'muted small' }, `Signal ${s.sta.rssi} dBm (${signal(s.sta.rssi)})`));
  } else if (s.sta.configured) {
    setContent('w-sta', el('span', { class: 'warn' }, 'nicht verbunden'),
      ` – gespeichert: „${s.sta.ssid}“`);
  } else {
    setContent('w-sta', el('span', { class: 'muted' }, 'kein WLAN eingerichtet'));
  }

  // AP-Abschaltung nach erfolgreicher Umstellung
  const showApOff = s.ap.active && s.sta.connected;
  $('w-apoff').classList.toggle('hidden', !showApOff);
  if (showApOff) {
    $('w-apoff-text').textContent = s.ap.off_in_s >= 0
      ? `Der Access Point wird in ${s.ap.off_in_s} s abgeschaltet.`
      : 'Der Tester ist zusätzlich im WLAN erreichbar.';
  }

  renderTest(s);
}

function renderTest(s) {
  const t = s.test;
  const card = $('test-card');
  if (t.state === 'idle') {
    card.classList.add('hidden');
    return;
  }
  card.classList.remove('hidden');

  if (t.state === 'connecting') {
    setContent('test-box', el('div', { class: 'result' },
      `Verbinde mit „${t.ssid}“ …`));
  } else if (t.state === 'ok') {
    const parts = [el('strong', { class: 'ok' }, `Verbunden mit „${t.ssid}“`), el('br')];
    if (s.sta.connected) {
      parts.push('IP-Adresse: ', el('strong', {}, s.sta.ip), el('br'),
        'Erreichbar unter ', link(`http://${s.sta.ip}/`), ' oder ', link(`http://${s.hostname}/`), el('br'));
    }
    if (s.ap.active) {
      parts.push(el('span', { class: 'muted small' },
        `Verbinde dein Gerät jetzt mit „${t.ssid}“ und öffne eine der Adressen. ` +
        'Der Access Point wird danach abgeschaltet.'));
    }
    setContent('test-box', el('div', { class: 'result' }, ...parts));
  } else if (t.state === 'failed') {
    setContent('test-box', el('div', { class: 'result' },
      el('strong', { class: 'err' }, `Verbindung mit „${t.ssid}“ fehlgeschlagen`), el('br'),
      t.error || 'Unbekannter Fehler', el('br'),
      el('span', { class: 'muted small' }, 'Der Access Point bleibt aktiv.')));
  }
}

async function pollStatus() {
  clearTimeout(pollTimer);
  try {
    const s = await api('wifi/status');
    lastStatus = s;
    renderStatus(s);
  } catch (e) {
    // Verbindung weg (z. B. AP abgeschaltet) – letzten Stand stehen lassen
    $('footer').textContent = 'Keine Verbindung zum Tester: ' + e.message;
  }
  const fast = lastStatus && lastStatus.test.state === 'connecting';
  pollTimer = setTimeout(pollStatus, fast ? 1000 : 3000);
}

// ---------------------------------------------------------------------------
// Aktionen
// ---------------------------------------------------------------------------

async function scan() {
  const btn = $('btn-scan');
  btn.disabled = true;
  btn.textContent = 'Suche läuft …';
  try {
    const r = await api('wifi/scan');
    const items = r.networks.map((n) => {
      const li = el('li', {},
        el('span', {}, (n.secure ? '🔒 ' : '') + n.ssid),
        el('span', { class: 'muted small' }, `${n.rssi} dBm`));
      li.addEventListener('click', () => {
        $('f-ssid').value = n.ssid;
        $('f-pass').value = '';
        $('f-pass').focus();
      });
      return li;
    });
    if (!items.length) {
      items.push(el('li', { class: 'muted' }, 'Keine Netze gefunden'));
    }
    setContent('scan-list', ...items);
  } catch (e) {
    setContent('scan-list', el('li', { class: 'err' }, e.message));
  } finally {
    btn.disabled = false;
    btn.textContent = 'Netzwerke suchen';
  }
}

async function connect(ev) {
  ev.preventDefault();
  const ssid = $('f-ssid').value.trim();
  const password = $('f-pass').value;
  if (password.length > 0 && password.length < 8) {
    alert('Das Passwort muss mindestens 8 Zeichen haben (oder leer sein bei offenem Netz).');
    return;
  }
  $('btn-connect').disabled = true;
  try {
    await api('wifi/connect', { ssid, password });
    pollStatus();
  } catch (e) {
    alert('Fehler: ' + e.message);
  } finally {
    $('btn-connect').disabled = false;
  }
}

async function apOff() {
  if (!confirm('Access Point jetzt abschalten? Der Tester ist danach nur noch im WLAN erreichbar.')) return;
  try {
    await api('wifi/ap_off', {});
  } catch (e) {
    alert('Fehler: ' + e.message);
  }
  pollStatus();
}

async function forget() {
  if (!confirm('Gespeichertes WLAN vergessen? Der Tester ist danach nur noch über seinen Access Point erreichbar.')) return;
  try {
    await api('wifi/forget', {});
  } catch (e) {
    alert('Fehler: ' + e.message);
  }
  pollStatus();
}

// ---------------------------------------------------------------------------
// Start
// ---------------------------------------------------------------------------

$('btn-scan').addEventListener('click', scan);
$('wifi-form').addEventListener('submit', connect);
$('btn-apoff').addEventListener('click', apOff);
$('btn-forget').addEventListener('click', forget);
$('btn-showpw').addEventListener('click', () => {
  const p = $('f-pass');
  const show = p.type === 'password';
  p.type = show ? 'text' : 'password';
  $('btn-showpw').textContent = show ? 'verbergen' : 'anzeigen';
});

// ---------------------------------------------------------------------------
// Funktion: Pixel-Anzahl ermitteln (nur ein Pixel leuchtet)
// ---------------------------------------------------------------------------

const loc = {
  max: 3500,
  active: 0,         // leuchtendes Pixel laut Tester, 0 = aus
  wanted: null,      // noch zu sendende Nummer (0 = beenden)
  busy: false,       // Anfrage unterwegs
  touched: false,    // Benutzer hat gewählt -> Anzeige nicht überschreiben
  repeat: null,
};

function locValue() {
  return Number($('loc-nr').value) || 1;
}

function locShow(n) {
  $('loc-nr').value = n;
  $('loc-slider').value = n;
}

function locRenderState(msg, cls) {
  const s = $('loc-state');
  if (msg) {
    s.textContent = msg;
    s.className = 'small ' + (cls || '');
    return;
  }
  s.textContent = loc.active ? `Pixel ${loc.active} leuchtet.`
    : funcActive === 'order' ? 'Aus – die Farbreihenfolge wird gerade ermittelt.'
    : 'Aus – der Testmodus läuft.';
  s.className = 'small ' + (loc.active ? 'ok' : 'muted');
  $('loc-stop').disabled = !loc.active;
}

function locApply(f) {
  const r = f.locate;
  loc.max = r.max;
  for (const id of ['loc-nr', 'loc-slider']) $(id).max = r.max;
  loc.active = r.pixel;
  if (!loc.touched) locShow(r.pixel || Math.min(r.pixel_count, r.max));
  locRenderState();
}

// Zustand aller Funktionen (GET /api/functions und Antwort jedes POST)
let funcActive = 'none';

function renderFunctions(f) {
  funcActive = f.active;
  locApply(f);
  ordApply(f);
}

// Sendet immer nur die neueste Nummer, höchstens eine Anfrage gleichzeitig
async function locFlush() {
  if (loc.busy || loc.wanted === null) return;
  const n = loc.wanted;
  loc.wanted = null;
  loc.busy = true;
  try {
    renderFunctions(await api('functions/locate', { pixel: n }));
  } catch (e) {
    locRenderState('Fehler: ' + e.message, 'err');
  } finally {
    loc.busy = false;
    locFlush();
  }
}

function locSend(n) {
  loc.wanted = n;
  locFlush();
}

// Nummer wählen und sofort leuchten lassen
function locSet(n) {
  n = Math.min(loc.max, Math.max(1, Math.round(n)));
  loc.touched = true;
  locShow(n);
  locSend(n);
}

function locStep(d) {
  locSet(locValue() + d);
}

// −/+ gedrückt halten: wiederholen, nach einer Weile schneller
function locHold(btn, d) {
  const stop = () => {
    clearTimeout(loc.repeat);
    loc.repeat = null;
  };
  btn.addEventListener('pointerdown', (e) => {
    e.preventDefault();
    btn.setPointerCapture(e.pointerId);
    locStep(d);
    let count = 0;
    const tick = () => {
      count++;
      locStep(count > 30 ? d * 10 : d);
      loc.repeat = setTimeout(tick, 80);
    };
    loc.repeat = setTimeout(tick, 400);
  });
  for (const ev of ['pointerup', 'pointercancel', 'lostpointercapture']) {
    btn.addEventListener(ev, stop);
  }
  // Tastatur (Enter/Leertaste) löst nur click aus
  btn.addEventListener('click', (e) => { if (e.detail === 0) locStep(d); });
}

async function loadFunctions() {
  try {
    renderFunctions(await api('functions'));
  } catch (e) {
    locRenderState('Nicht verfügbar: ' + e.message, 'err');
  }
}

// ---------------------------------------------------------------------------
// Funktion: Farbreihenfolge ermitteln
// ---------------------------------------------------------------------------

const ORDER_COLORS = [
  { id: 'R', name: 'Rot' },
  { id: 'G', name: 'Grün' },
  { id: 'B', name: 'Blau' },
  { id: 'W', name: 'Weiß' },
];

const ord = {
  info: null,        // f.order vom Tester
  running: false,
  since: 0,          // Startzeit, gegen veraltete Statusabfragen
  channels: 3,
  answers: [],       // gewählte Farben je Kanal auf der Leitung
  busy: false,
};

function ordColors() {
  return ORDER_COLORS.slice(0, ord.channels);
}

function ordState(msg, cls) {
  $('ord-state').textContent = msg;
  $('ord-state').className = 'small ' + (cls || 'muted');
}

function ordRender() {
  const box = $('ord-colors');
  box.classList.toggle('hidden', !ord.running);
  $('ord-stop').disabled = !ord.running;
  $('ord-start').textContent = ord.running || !$('ord-result').classList.contains('hidden')
    ? 'Neu starten' : 'Starten';
  const avail = !ord.info || ord.info.available;
  $('ord-start').disabled = ord.busy || !avail;
  if (!ord.running) return;
  const k = ord.answers.length + 1;
  ordState(`Kanal ${k} von ${ord.channels}: Welche Farbe leuchtet an den ersten `
    + `${ord.info ? ord.info.pixels : 10} Pixeln?`, 'ok');
  box.replaceChildren(...ordColors().map((c) => {
    const b = el('button', { type: 'button', class: c.id }, c.name);
    b.disabled = ord.busy || ord.answers.includes(c.id);
    b.addEventListener('click', () => ordPick(c.id));
    return b;
  }));
}

function ordShowResult(note, cls) {
  setContent('ord-result',
    el('div', { class: 'small muted' }, 'Farbreihenfolge des Streifens:'),
    el('div', { class: 'big' }, ...ord.answers.map((c) => el('span', { class: c }, c))),
    el('div', { class: 'small ' + cls }, note));
  $('ord-result').classList.remove('hidden');
}

// Ergebnis automatisch in der Konfiguration speichern: die Testmuster
// zeigen danach die Farben richtig. Bei einem Vertipper einfach neu starten.
async function ordSave() {
  const result = ord.answers.join('');
  const cur = ord.info ? ord.info.current : '';
  if (cur === result) {
    ordShowResult(`Entspricht der eingestellten Reihenfolge – nichts geändert.`, 'ok');
    return;
  }
  try {
    const c = await api('config', { order: result });
    if (ord.info) ord.info.current = c.order;
    if (!cfgDirty) renderConfig(c);
    loadInfo();
    ordShowResult(`Gespeichert (vorher ${cur}). Die Testmuster zeigen die Farben jetzt richtig.`, 'ok');
  } catch (e) {
    ordShowResult('Nicht gespeichert: ' + e.message, 'err');
  }
}

async function ordSend(channel) {
  ord.busy = true;
  ordRender();
  try {
    renderFunctions(await api('functions/order', { channel }));
    return true;
  } catch (e) {
    ord.running = false;
    ordState('Fehler: ' + e.message, 'err');
    return false;
  } finally {
    ord.busy = false;
    ordRender();
  }
}

async function ordStart() {
  ord.answers = [];
  ord.channels = ord.info ? ord.info.channels : 3;
  $('ord-result').classList.add('hidden');
  ord.running = true;
  ord.since = Date.now();
  loc.touched = false;
  if (!(await ordSend(1))) ord.running = false;
  ordRender();
}

async function ordPick(color) {
  if (!ord.running || ord.busy || ord.answers.includes(color)) return;
  ord.answers.push(color);
  if (ord.answers.length >= ord.channels - 1) {
    // Letzter Kanal steht fest: die übrige Farbe
    const rest = ordColors().find((c) => !ord.answers.includes(c.id));
    if (rest) ord.answers.push(rest.id);
    ord.running = false;
    await ordSend(0);
    await ordSave();
    ordState('Fertig – der Testmodus läuft wieder. Bei einem Vertipper einfach neu starten.', 'muted');
    ordRender();
    return;
  }
  await ordSend(ord.answers.length + 1);
}

async function ordStop() {
  ord.running = false;
  await ordSend(0);
  ordState('Abgebrochen.', 'muted');
  ordRender();
}

function ordApply(f) {
  ord.info = f.order;
  if (!f.order.available) {
    ord.running = false;
    ord.unavailable = true;
    ordState(`Im IC-Modus ${f.order.mode} (weiße Streifen) nicht verfügbar.`, 'muted');
  } else if (ord.unavailable) {
    ord.unavailable = false;
    ordState(`${f.order.ic} ${f.order.mode}: ${f.order.channels} Kanäle.`, 'muted');
  } else if (ord.running && f.active !== 'order' && !ord.busy && Date.now() - ord.since > 2000) {
    // Beendet durch andere Funktion, Konfiguration, BOOT-Taste oder Zeitablauf
    ord.running = false;
    ordState('Beendet (andere Funktion, neue Konfiguration oder Zeit abgelaufen).', 'warn');
  } else if (!ord.running && $('ord-state').textContent === '') {
    ordState(`${f.order.ic} ${f.order.mode}: ${f.order.channels} Kanäle.`, 'muted');
  }
  ordRender();
}

$('ord-start').addEventListener('click', ordStart);
$('ord-stop').addEventListener('click', ordStop);

locHold($('loc-minus'), -1);
locHold($('loc-plus'), +1);
$('loc-nr').addEventListener('change', () => locSet(locValue()));
$('loc-slider').addEventListener('input', () => locSet(Number($('loc-slider').value)));
$('loc-start').addEventListener('click', () => locSet(locValue()));
$('loc-stop').addEventListener('click', () => { loc.touched = false; locSend(0); });
$('loc-take').addEventListener('click', async () => {
  const n = locValue();
  try {
    await api('config', { pixel_count: n });   // beendet die Funktion im Tester
    loc.touched = false;
    locRenderState(`Pixel-Anzahl ${n} übernommen und gespeichert.`, 'ok');
    loc.active = 0;
    $('loc-stop').disabled = true;
    cfgDirty = false;
    loadConfig();
    loadInfo();
  } catch (e) {
    locRenderState('Fehler: ' + e.message, 'err');
  }
});

$('cfg-form').addEventListener('submit', saveConfig);
$('c-ic').addEventListener('change', () => { cfgDirty = true; updateModeSelect($('c-mode').value); });
$('c-mode').addEventListener('change', () => { cfgDirty = true; updateModeDependent($('c-test').value); });
$('c-speed').addEventListener('input', showSpeed);
$('c-bright').addEventListener('input', showBright);
for (const id of ['c-mode', 'c-count', 'c-test', 'c-speed', 'c-bright']) {
  $(id).addEventListener('input', () => { cfgDirty = true; $('cfg-msg').textContent = ''; });
}

loadInfo();
loadConfig();
loadFunctions();
// Änderungen per BOOT-Taste übernehmen, solange das Formular unverändert ist
setInterval(() => { loadInfo(); loadConfig(); loadFunctions(); }, 10000);
pollStatus();
