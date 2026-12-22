#pragma once
#include <pgmspace.h>

// WLAN-Einrichtung, die der ESP32 im Hotspot-Modus ausliefert (Captive Portal).
static constexpr char WIFI_PAGE[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html lang="de">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ÖffiMonitor – WLAN einrichten</title>
<style>
:root{--bg:#111;--card:#1c1c1c;--line:#2c2c2c;--fg:#eee;--dim:#999;--acc:#ffc800}
*{box-sizing:border-box}
body{margin:0;font:16px/1.4 system-ui,-apple-system,Segoe UI,Roboto,sans-serif;background:var(--bg);color:var(--fg)}
header{padding:16px;border-bottom:2px solid var(--acc)}
h1{margin:0;font-size:20px;color:var(--acc)}
main{padding:16px;max-width:560px;margin:auto}
.card{background:var(--card);border-radius:10px;padding:14px;margin-bottom:16px}
.dim{color:var(--dim);font-size:14px}
ul{list-style:none;margin:8px 0 0;padding:0}
li.res{display:flex;justify-content:space-between;gap:10px;padding:11px 6px;border-bottom:1px solid var(--line);cursor:pointer}
li.res:active,li.res:hover{background:#262626}
li.sel{background:#2a2a2a;box-shadow:inset 3px 0 0 var(--acc)}
label{display:block;margin-top:10px}
input.txt{display:block;width:100%;margin-top:4px;padding:12px;font-size:17px;border-radius:8px;border:1px solid var(--line);background:#000;color:var(--fg)}
label.chk{display:flex;align-items:center;gap:8px;color:var(--dim);font-size:14px}
button{width:100%;padding:13px;font-size:17px;font-weight:600;border:0;border-radius:8px;background:var(--acc);color:#000;margin-top:12px}
button.sec{background:#333;color:var(--fg)}
button:disabled{opacity:.5}
#msg{margin-top:12px}
.err{color:#ff6b6b}
.ok{color:#5fd35f}
</style>
</head>
<body>
<header><h1>ÖffiMonitor</h1><div class="dim">WLAN einrichten</div></header>
<main>
  <div class="card">
    <div class="dim">Wähle dein WLAN. Der ÖffiMonitor kann nur 2,4-GHz-Netze.</div>
    <ul id="list"></ul>
    <button id="rescan" class="sec">Neu suchen</button>
  </div>

  <div class="card">
    <label>Netzwerk<input id="ssid" class="txt" maxlength="32" autocomplete="off" autocapitalize="none" spellcheck="false"></label>
    <label>Passwort<input id="pass" class="txt" type="password" maxlength="63" autocomplete="off"></label>
    <label class="chk"><input type="checkbox" id="show"> Passwort anzeigen</label>
    <button id="go">Verbinden</button>
    <div id="msg"></div>
  </div>
</main>
<script>
const $ = id => document.getElementById(id);
const sleep = ms => new Promise(r => setTimeout(r, ms));

// fetch mit Zeitlimit: bricht der Hotspot weg, soll die Seite nicht ewig hängen
async function getJson(url, opts = {}) {
  const ctl = new AbortController();
  const t = setTimeout(() => ctl.abort(), 4000);
  try {
    const r = await fetch(url, {...opts, signal: ctl.signal});
    if (!r.ok) throw new Error(await r.text());
    return await r.json();
  } finally { clearTimeout(t); }
}

function bars(rssi) { return rssi > -55 ? '▂▄▆█' : rssi > -67 ? '▂▄▆' : rssi > -78 ? '▂▄' : '▂'; }

function info(text) { $('list').innerHTML = ''; const li = document.createElement('li'); li.className = 'dim'; li.style.padding = '10px 6px'; li.textContent = text; $('list').append(li); }

async function scan(fresh) {
  info('Suche Netzwerke …');
  let url = '/api/scan' + (fresh ? '?neu=1' : '');
  for (let i = 0; i < 30; i++) {
    try {
      const r = await getJson(url);
      if (!r.scanning) { show(r.networks || []); return; }
    } catch (e) {}
    url = '/api/scan';
    await sleep(1000);
  }
  info('Keine Netzwerke gefunden.');
}

function show(nets) {
  if (!nets.length) { info('Keine Netzwerke gefunden.'); return; }
  $('list').innerHTML = '';
  for (const n of nets) {
    const li = document.createElement('li');
    li.className = 'res';
    const name = document.createElement('span');
    name.textContent = n.ssid;
    const sig = document.createElement('span');
    sig.className = 'dim';
    sig.textContent = (n.secure ? '🔒 ' : '') + bars(n.rssi);
    li.append(name, sig);
    li.onclick = () => {
      $('ssid').value = n.ssid;
      $('pass').value = '';
      document.querySelectorAll('li.res').forEach(e => e.classList.toggle('sel', e === li));
      if (n.secure) $('pass').focus();
    };
    $('list').append(li);
  }
}

function msg(text, cls) { $('msg').textContent = text; $('msg').className = cls || ''; }

$('show').onchange = e => { $('pass').type = e.target.checked ? 'text' : 'password'; };
$('rescan').onclick = () => scan(true);

$('go').onclick = async () => {
  const ssid = $('ssid').value, pass = $('pass').value;
  if (!ssid) { msg('Bitte ein Netzwerk wählen.', 'err'); return; }
  if (pass && pass.length < 8) { msg('Ein WLAN-Passwort hat mindestens 8 Zeichen.', 'err'); return; }
  $('go').disabled = true;
  msg('Verbinde mit „' + ssid + '“ …');
  try {
    await getJson('/api/wifi', {method: 'POST', body: new URLSearchParams({ssid, pass})});
  } catch (e) {
    msg('Fehler: ' + e.message, 'err');
    $('go').disabled = false;
    return;
  }

  let lost = 0;
  for (let i = 0; i < 40; i++) {
    await sleep(1000);
    try {
      const s = await getJson('/api/wifi/status');
      lost = 0;
      if (s.state === 'ok') {
        msg('Verbunden! Der ÖffiMonitor startet neu und ist danach unter http://' + s.host +
            '.local oder http://' + s.ip + ' erreichbar. Verbinde dein Handy wieder mit deinem WLAN.', 'ok');
        return;
      }
      if (s.state === 'fail') {
        msg('Verbindung fehlgeschlagen. Passwort prüfen und nochmal versuchen.', 'err');
        $('go').disabled = false;
        return;
      }
    } catch (e) {
      // Beim Verbinden wechselt der Hotspot oft den Funkkanal, dann fliegt das Handy kurz raus
      if (++lost >= 5) { msg('Die Verbindung zum ÖffiMonitor ist abgerissen. Das Ergebnis steht auf dem Display.', 'err'); return; }
    }
  }
  msg('Keine Antwort. Das Ergebnis steht auf dem Display.', 'err');
  $('go').disabled = false;
};

scan(false);
</script>
</body>
</html>
)rawliteral";
