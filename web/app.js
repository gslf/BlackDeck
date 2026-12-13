// BlackDeck site: a tiny re-creation of the device launcher driving real screenshots.
(function () {
  'use strict';
  var ENTRIES = [
    ['launcher', 'home screen', 'launcher — type to filter, enter to open'],
    ['mapeurope', 'map: Europe, main roads', 'MAP — offline: motorways, main roads, railways and rivers of Europe from a 575 KB pack on the SD card'],
    ['mapregion', 'map: around a city', 'MAP — OpenStreetMap detail from the SD card; the built-in world map takes over where packs end'],
    ['mapcity', 'map: every street', 'MAP — all of Italy down to the streets in 245 MB of packs'],
    ['mapstreets', 'map: street names', 'MAP — street names at about 2 m per pixel; c follows the GPS, r records a GPX track'],
    ['mapalps', 'map: paths and peaks', 'MAP — paths, tracks, peaks with their elevation, huts and cable cars'],
    ['mesh', 'LoRa network: chat', 'MESH — Meshtastic or MeshCore: channels, direct messages, heard nodes'],
    ['chat', 'mesh: conversation', 'MESH • CHAT — type and press enter; ✓ when the message is acknowledged'],
    ['nodes', 'mesh: heard nodes', 'MESH • NODES — signal, hops, distance and bearing of every node'],
    ['trace', 'mesh: trace route', 'MESH • TRACE — every hop to a node and back, with the signal of each link (Meshtastic)'],
    ['telemetry', 'mesh: node telemetry', 'MESH • NODE — battery, voltage, channel use, temperature, humidity, pressure broadcast by a node'],
    ['map', 'mesh: local map', 'MESH • MAP — vector: coastlines, borders, cities, distance rings; pinch or use + and - to zoom'],
    ['world', 'mesh: world map', 'MESH • MAP — Natural Earth coastlines, borders and cities in 162 KB of firmware'],
    ['files', 'browse SD and flash', 'FILES — enter opens, space shows the actions, a letter jumps to the name'],
    ['edit', 'text editor', 'EDIT — word wrap, UTF-8, ^s saves, ^f finds (^ is the microphone key)'],
    ['notes', 'notepad', 'NOTES — n for a new note, autosave to the internal flash'],
    ['image', 'image viewer', 'IMAGES — JPEG and BMP, pinch or use + and - to zoom, trackball to pan'],
    ['video', 'video player', 'VIDEO — Motion-JPEG with pause and 5-second seek'],
    ['chess', 'chess against the CPU', 'CHESS — trackball, or type the move in standard notation: e4, Nf3, exd5, O-O'],
    ['games', 'retro arcade', 'GAMES — five original games with saved high scores'],
    ['serpent', 'game: eat and grow', 'SERPENT — the speed goes up with every bite'],
    ['stack', 'game: falling blocks', 'STACK — rotate, fit, complete the rows'],
    ['wall', 'game: ball and bricks', 'WALL — generated walls, three lives'],
    ['mines', 'game: minesweeper', 'MINES — three sizes, the first dig is always safe'],
    ['duel', 'game: paddle duel', 'DUEL — against the CPU, first to nine wins'],
    ['apps', 'installed programs', 'APPS — .bda files on the SD card: run, read the source, delete'],
    ['setup', 'hardware settings', 'SETUP — display, keys, audio, WiFi, Bluetooth, GPS, time, power'],
    ['wifi', 'setup: WiFi networks', 'SETUP • WIFI — scan, saved passwords, time from the internet'],
    ['keys', 'shortcuts', 'KEYS — reassignable global shortcuts'],
    ['go', 'quick menu', 'GO — ^space from any screen, then a letter'],
    ['paper', 'light theme', 'Six themes: DECK, AMBER, GREEN, ICE, MONO, PAPER'],
    ['big', 'large 8x16 font', 'Two fonts: 6x12 (53 columns) and 8x16 (40 columns)']
  ];
  var menu = document.getElementById('menu'), cmd = document.getElementById('cmd');
  var shot = document.getElementById('shot'), cap = document.getElementById('cap');
  var visible = [], sel = 0;

  function matches(name, f, prefix) {
    return !f || (prefix ? name.indexOf(f) === 0 : name.indexOf(f) >= 0);
  }

  function render() {
    var f = cmd.value.trim().toLowerCase();
    var anyPrefix = ENTRIES.some(function (e) { return matches(e[0], f, true); });
    visible = ENTRIES.filter(function (e) { return matches(e[0], f, anyPrefix); });
    if (sel >= visible.length) sel = Math.max(0, visible.length - 1);
    menu.textContent = '';
    visible.forEach(function (e, i) {
      var li = document.createElement('li'), b = document.createElement('b'), s = document.createElement('span');
      b.textContent = e[0].toUpperCase();
      s.textContent = e[1];
      li.appendChild(b); li.appendChild(s);
      if (i === sel) li.className = 'sel';
      li.addEventListener('click', function () { sel = i; open(); cmd.focus({ preventScroll: true }); });
      menu.appendChild(li);
    });
    if (!visible.length) {
      var none = document.createElement('li');
      none.textContent = 'no match';
      menu.appendChild(none);
    }
    var cur = menu.querySelector('.sel');
    if (cur && cur.scrollIntoView) cur.scrollIntoView({ block: 'nearest' });
  }

  function open() {
    var e = visible[sel];
    if (!e) return;
    shot.src = 'shots/' + e[0] + '.png';
    shot.alt = 'BlackDeck: ' + e[1];
    cap.textContent = e[2];
    render();
  }

  cmd.addEventListener('input', function () { sel = 0; render(); });
  cmd.addEventListener('keydown', function (ev) {
    if (ev.key === 'ArrowDown') { sel = Math.min(sel + 1, visible.length - 1); open(); ev.preventDefault(); }
    else if (ev.key === 'ArrowUp') { sel = Math.max(sel - 1, 0); open(); ev.preventDefault(); }
    else if (ev.key === 'Enter') {
      var picked = visible[sel];
      open();
      cmd.value = '';
      render();
      sel = Math.max(0, visible.indexOf(picked));
      render();
      ev.preventDefault();
    }
    else if (ev.key === 'Escape') { cmd.value = ''; sel = 0; render(); }
  });
  render();

  // clock in the status bar, like the device
  function tick() {
    var d = new Date();
    document.getElementById('clock').textContent =
      String(d.getHours()).padStart(2, '0') + ':' + String(d.getMinutes()).padStart(2, '0');
  }
  tick();
  setInterval(tick, 10000);

  // version and size from the manifest that the installer uses
  fetch('manifest.json').then(function (r) { return r.json(); }).then(function (m) {
    document.getElementById('fw-ver').textContent = 'version ' + m.version + ' · ESP32-S3 · ' + (m.size_kb ? m.size_kb + ' KB' : '');
    document.getElementById('fw-ver2').textContent = m.version;
    if (m.size_kb) document.getElementById('fw-size').textContent = (m.size_kb / 1024).toFixed(1) + ' MB';
  }).catch(function () {});
})();
