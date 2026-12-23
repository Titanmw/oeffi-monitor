#pragma once
#include <pgmspace.h>

// Einstellungsseite, die vom ESP32 ausgeliefert wird.
// Die Haltestellensuche läuft im Browser über /stations.txt.
static constexpr char WEB_PAGE[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html lang="de">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ÖffiMonitor</title>
<style>
:root{--bg:#111;--card:#1c1c1c;--line:#2c2c2c;--fg:#eee;--dim:#999;--acc:#ffc800}
*{box-sizing:border-box}
body{margin:0;font:16px/1.4 system-ui,-apple-system,Segoe UI,Roboto,sans-serif;background:var(--bg);color:var(--fg)}
header{padding:16px;border-bottom:2px solid var(--acc)}
h1{margin:0;font-size:20px;color:var(--acc)}
main{padding:16px;max-width:560px;margin:auto}
.card{background:var(--card);border-radius:10px;padding:14px;margin-bottom:16px}
.dim{color:var(--dim);font-size:14px}
input[type=search]{width:100%;padding:12px;font-size:17px;border-radius:8px;border:1px solid var(--line);background:#000;color:var(--fg)}
ul{list-style:none;margin:8px 0 0;padding:0}
li.res{padding:10px 6px;border-bottom:1px solid var(--line);cursor:pointer}
li.res:active,li.res:hover{background:#262626}
label.ln{display:flex;align-items:center;gap:10px;padding:8px 4px;border-bottom:1px solid var(--line)}
label.ln input{width:20px;height:20px}
.badge{display:inline-block;min-width:46px;text-align:center;padding:3px 6px;border-radius:5px;color:#fff;font-weight:600}
button{width:100%;padding:13px;font-size:17px;font-weight:600;border:0;border-radius:8px;background:var(--acc);color:#000;margin-top:12px}
button.sec{background:#333;color:var(--fg)}
#msg{margin-top:10px}
.hide{display:none}
input[type=range]{width:100%;margin:10px 0;accent-color:var(--acc)}
.row{display:flex;justify-content:space-between;align-items:center}
.ucol{display:flex;align-items:center;gap:12px;padding:6px 4px;border-bottom:1px solid var(--line)}
.ucol input[type=color]{width:56px;height:34px;border:0;padding:0;background:none}
.ucol code{color:var(--dim)}
</style>
</head>
<body>
<header><h1>ÖffiMonitor</h1><div class="dim">Abfahrtsanzeige &ndash; Einstellungen</div></header>
<main>
  <div class="card">
    <div class="dim">Aktuelle Haltestelle</div>
    <div id="cur" style="font-size:18px;font-weight:600">&hellip;</div>
    <div id="curLines" class="dim"></div>
  </div>

  <div class="card" id="searchCard">
    <input id="q" type="search" placeholder="Haltestelle suchen &hellip;" autocomplete="off" disabled>
    <div id="stHint" class="dim" style="margin-top:6px">Lade Haltestellen &hellip;</div>
    <ul id="res"></ul>
  </div>

  <div class="card hide" id="lineCard">
    <div class="dim">Ausgewählt</div>
    <div id="selName" style="font-size:18px;font-weight:600"></div>
    <div id="lineHint" class="dim" style="margin:8px 0"></div>
    <div id="lines"></div>
    <button id="save">Speichern</button>
    <button id="back" class="sec">Andere Haltestelle</button>
    <div id="msg" class="dim"></div>
  </div>

  <div class="card" id="dispCard">
    <div class="dim">Display</div>
    <label class="row" style="margin-top:8px">Helligkeit <span id="bVal" class="dim"></span></label>
    <input id="bright" type="range" min="5" max="255" step="1">
    <div class="dim" style="margin-top:14px">Titelfarbe</div>
    <div id="tcolor"></div>
    <div class="dim" style="margin-top:14px">U-Bahn-Farben</div>
    <div id="ucolors"></div>
    <button id="saveDisp">Display speichern</button>
    <button id="resetColors" class="sec">Standardfarben</button>
    <div id="dispMsg" class="dim"></div>
  </div>

  <div class="dim">Daten: Wiener Linien &ndash; data.gv.at (CC BY 4.0)</div>
</main>
<script>
const $ = id => document.getElementById(id);
let stations = [], types = {}, sel = null, curCfg = null;

let TITLE = '#FFC800';
let COLORS = {U1:'#E3000F',U2:'#A862A4',U3:'#EF7C00',U4:'#00963F',U5:'#008F95',U6:'#9D6830'};
function color(name){
  if (COLORS[name]) return COLORS[name];
  return {m:'#3B87C9', t:'#C00808', w:'#23568E', b:'#13285A', n:'#141E5A', s:'#459BD6'}[types[name]] || '#555';
}
const norm = s => s.toLowerCase().replace(/ß/g,'ss').normalize('NFD').replace(/[\u0300-\u036f]/g,'');
const esc = s => s.replace(/[&<>"]/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));

async function loadConfig(){
  curCfg = await (await fetch('/api/config')).json();
  $('cur').textContent = curCfg.title || curCfg.query;
  $('curLines').textContent = curCfg.lines ? 'Linien: ' + curCfg.lines.split(',').join(', ') : 'Alle Linien';
  if (curCfg.ucolors) COLORS = {...curCfg.ucolors};
  if (curCfg.titleColor) TITLE = curCfg.titleColor;
}

// ---- Display: Helligkeit, Titelfarbe + U-Bahn-Farben (Änderungen sofort als Vorschau am Gerät)
function postDisplay(params){
  return fetch('/api/display', {method:'POST', body:new URLSearchParams(params)});
}
let bTimer = null;
function renderDisplay(){
  $('bright').value = curCfg.brightness;
  $('bVal').textContent = Math.round(curCfg.brightness / 2.55) + ' %';
  // Titelfarbe: Vorschau auf dem dunklen Hintergrund des Kopfs
  const tbox = $('tcolor'); tbox.innerHTML = '';
  const trow = document.createElement('label');
  trow.className = 'ucol';
  trow.innerHTML = '<input type="color" value="' + TITLE + '">' +
    '<span class="badge" style="background:#1e1e1e;color:' + TITLE + '">' +
    esc(curCfg.title || 'Titel') + '</span><code>' + TITLE + '</code>';
  const tinp = trow.querySelector('input');
  tinp.addEventListener('input', () => {
    TITLE = tinp.value.toUpperCase();
    trow.querySelector('.badge').style.color = TITLE;
    trow.querySelector('code').textContent = TITLE;
  });
  tinp.addEventListener('change', () => postDisplay({title: TITLE}));  // Vorschau am Display
  tbox.appendChild(trow);

  const box = $('ucolors'); box.innerHTML = '';
  for (const k of Object.keys(COLORS)) {
    const row = document.createElement('label');
    row.className = 'ucol';
    row.innerHTML = '<input type="color" value="' + COLORS[k] + '">' +
      '<span class="badge" style="background:' + COLORS[k] + '">' + k + '</span><code>' + COLORS[k] + '</code>';
    const inp = row.querySelector('input');
    inp.addEventListener('input', () => {
      COLORS[k] = inp.value.toUpperCase();
      row.querySelector('.badge').style.background = COLORS[k];
      row.querySelector('code').textContent = COLORS[k];
    });
    inp.addEventListener('change', () => postDisplay({[k]: COLORS[k]}));  // Vorschau am Display
    box.appendChild(row);
  }
}
$('bright').addEventListener('input', e => {
  const v = e.target.value;
  curCfg.brightness = +v;
  $('bVal').textContent = Math.round(v / 2.55) + ' %';
  clearTimeout(bTimer);
  bTimer = setTimeout(() => postDisplay({brightness: v}), 120);  // Live-Vorschau, gedrosselt
});
$('saveDisp').onclick = async () => {
  const r = await postDisplay({brightness: $('bright').value, ...COLORS, title: TITLE, save: '1'});
  $('dispMsg').textContent = r.ok ? 'Gespeichert ✓' : 'Fehler: ' + await r.text();
};
$('resetColors').onclick = () => {
  COLORS = {...curCfg.udefaults};
  if (curCfg.titleDefault) TITLE = curCfg.titleDefault;
  renderDisplay();
  postDisplay({...COLORS, title: TITLE});
  $('dispMsg').textContent = 'Standardfarben gesetzt – zum Behalten „Display speichern“.';
};

// ---- Haltestellen + Linien
// Der ESP32 reicht nur die OGD-CSV-Dateien der Wiener Linien durch (/ogd/<name>.csv),
// ausgewertet wird alles hier im Browser. Das Ergebnis wird im localStorage zwischengespeichert.
const CACHE_KEY = 'oeffi-stations-v1';
const CACHE_DAYS = 7;
const TYPE_CODES = {ptMetro:'m', ptTram:'t', ptTramWLB:'w', ptBusCity:'b', ptRufBus:'b', ptBusNight:'n', ptTrainS:'s'};

function parseCsv(txt){
  const rows = txt.replace(/^\uFEFF/, '').split(/\r?\n/).filter(Boolean).map(l => l.split(';'));
  const head = rows.shift();
  const col = Object.fromEntries(head.map((h, i) => [h.trim(), i]));
  return {rows, col};
}

async function fetchCsv(name, step){
  $('stHint').textContent = 'Lade Haltestellendaten (' + step + '/4: ' + name + ') …';
  const r = await fetch('/ogd/' + name + '.csv');
  if (!r.ok) throw new Error(name + ': HTTP ' + r.status + ' ' + await r.text());
  return parseCsv(await r.text());
}

async function buildStations(){
  // nacheinander laden – der ESP32 bedient immer nur eine Anfrage gleichzeitig
  const lin = await fetchCsv('linien', 1);
  const hp  = await fetchCsv('haltepunkte', 2);
  const fw  = await fetchCsv('fahrwegverlaeufe', 3);
  const hs  = await fetchCsv('haltestellen', 4);
  $('stHint').textContent = 'Werte aus …';

  const lineInfo = {};  // LineID -> {name, code, sort}
  for (const r of lin.rows) {
    const code = TYPE_CODES[(r[lin.col.MeansOfTransport] || '').trim()];
    if (code) lineInfo[r[lin.col.LineID]] = {name: r[lin.col.LineText].trim(), code, sort: +r[lin.col.SortingHelp] || 0};
  }
  const stopToDiva = {};
  for (const r of hp.rows) stopToDiva[r[hp.col.StopID]] = r[hp.col.DIVA].trim();

  const divaLines = {};  // DIVA -> Set(LineID)
  for (const r of fw.rows) {
    const diva = stopToDiva[r[fw.col.StopID]], lid = r[fw.col.LineID];
    if (diva && lineInfo[lid]) (divaLines[diva] ||= new Set()).add(lid);
  }

  const byOrder = (a, b) => lineInfo[a].sort - lineInfo[b].sort || lineInfo[a].name.localeCompare(lineInfo[b].name);
  const t = {};
  for (const id in lineInfo) t[lineInfo[id].name] = lineInfo[id].code;
  const list = [];
  for (const r of hs.rows) {
    const diva = (r[hs.col.DIVA] || '').trim(), name = (r[hs.col.PlatformText] || '').trim();
    if (!/^\d+$/.test(diva) || !name) continue;
    const muni = (r[hs.col.Municipality] || '').trim();
    const lines = [...(divaLines[diva] || [])].sort(byOrder).map(id => lineInfo[id].name);
    list.push([diva, name, muni === 'Wien' ? '' : muni, lines]);
  }
  list.sort((a, b) => a[1].localeCompare(b[1], 'de'));
  return {ts: Date.now(), types: t, list};
}

async function loadStations(force){
  $('q').disabled = true;
  stations = [];
  let data = null;
  try { data = JSON.parse(localStorage.getItem(CACHE_KEY)); } catch (e) {}
  if (force || !data || Date.now() - data.ts > CACHE_DAYS * 864e5) {
    try {
      data = await buildStations();
      try { localStorage.setItem(CACHE_KEY, JSON.stringify(data)); } catch (e) {}
    } catch (e) {
      if (!data) { $('stHint').textContent = 'Fehler beim Laden: ' + e.message; return; }
      // alte Liste weiterverwenden
    }
  }
  types = data.types;
  for (const [diva, name, muni, lines] of data.list) stations.push({diva, name, muni, lines, n: norm(name)});
  $('q').disabled = false;
  $('stHint').innerHTML = stations.length + ' Haltestellen · Stand ' + new Date(data.ts).toLocaleDateString('de-AT') +
    ' · <a href="#" id="reloadSt" style="color:var(--acc)">neu laden</a>';
  $('reloadSt').onclick = e => { e.preventDefault(); loadStations(true); };
  $('q').focus();
}

function search(){
  const q = norm($('q').value.trim());
  const ul = $('res'); ul.innerHTML = '';
  if (q.length < 2) return;
  const starts = [], contains = [];
  for (const s of stations) {
    const i = s.n.indexOf(q);
    if (i === 0) starts.push(s); else if (i > 0) contains.push(s);
  }
  for (const s of starts.concat(contains).slice(0, 40)) {
    const li = document.createElement('li');
    li.className = 'res';
    li.innerHTML = esc(s.name) + (s.muni ? ' <span class="dim">(' + esc(s.muni) + ')</span>' : '') +
      (s.lines.length ? '<div class="dim">' + esc(s.lines.join(' · ')) + '</div>' : '');
    li.onclick = () => pick(s);
    ul.appendChild(li);
  }
}

function pick(s){
  sel = s;
  $('searchCard').classList.add('hide');
  $('lineCard').classList.remove('hide');
  $('selName').textContent = s.name + (s.muni ? ' (' + s.muni + ')' : '');
  $('lines').innerHTML = ''; $('msg').textContent = '';
  const same = curCfg && curCfg.query === 'diva=' + s.diva && curCfg.lines;
  const chosen = same ? curCfg.lines.split(',') : null;
  $('lineHint').textContent = s.lines.length
    ? 'Welche Linien sollen angezeigt werden?'
    : 'Keine Linieninfo – es werden alle Linien angezeigt.';
  for (const name of s.lines) {
    const lab = document.createElement('label');
    lab.className = 'ln';
    const on = !chosen || chosen.includes(name);
    lab.innerHTML = '<input type="checkbox" value="' + esc(name) + '"' + (on ? ' checked' : '') + '>' +
      '<span class="badge" style="background:' + color(name) + '">' + esc(name) + '</span>';
    $('lines').appendChild(lab);
  }
}

$('save').onclick = async () => {
  const boxes = [...document.querySelectorAll('#lines input')];
  const on = boxes.filter(b => b.checked).map(b => b.value);
  if (boxes.length && !on.length) { $('msg').textContent = 'Bitte mindestens eine Linie wählen.'; return; }
  const lines = on.length === boxes.length ? '' : on.join(',');
  const body = new URLSearchParams({diva: sel.diva, lines, name: sel.name});
  const r = await fetch('/api/config', {method:'POST', body});
  if (r.ok) {
    $('msg').textContent = 'Gespeichert ✓ – das Display lädt neu.';
    await loadConfig();
  } else {
    $('msg').textContent = 'Fehler: ' + await r.text();
  }
};
$('back').onclick = () => {
  $('lineCard').classList.add('hide');
  $('searchCard').classList.remove('hide');
  $('q').focus();
};
$('q').addEventListener('input', search);

loadConfig().then(renderDisplay);
loadStations();
</script>
</body>
</html>
)rawliteral";
