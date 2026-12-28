const boards = {
  tdeck: {
    name: 'T-Deck', maker: 'LilyGO', chip: 'ESP32-S3', preview: 'launcher',
    display: '320 × 240   /   53 × 20 cells', input: 'Trackball + QWERTY',
    lead: 'Chat over LoRa, follow offline maps and record a voice memo from a pocket-sized keyboard.',
    hardware: 'For T-Deck and T-Deck Plus. GPS features require a receiver. Choose a radio region in MESH before transmitting.',
    connect: 'Connect a USB-C data cable. For download mode, hold the trackball down while powering on.',
    cli: 'pio run -e tdeck -t upload',
    features: [
      ['Mesh', 'Chat over Meshtastic or MeshCore and see nearby nodes on the map.', 'chat', 'LoRa channel chat'],
      ['Maps', 'Load street maps from microSD. Follow your position and record GPX tracks with GPS.', 'mapstreets', 'Street detail from a map pack'],
      ['CW · Morse', 'Learn to copy and send Morse, practise with touch paddles or decode a tone through the microphone.', 'cw-rx', 'CW microphone decoder · simulated signal'],
      ['Voice', 'Record WAV memos with the built-in mic. Click the trackball to listen.', 'voice', 'Recording a voice memo'],
      ['Edit & notes', 'Edit UTF-8 files or keep a quick note in internal storage.', 'edit', 'Text editor'],
      ['USB drive', 'Share the microSD over USB-C and eject it from your computer when done.', 'storage', 'Storage settings'],
      ['Chess & games', 'Play chess using the trackball or type standard notation. Five arcade games are included.', 'chess', 'Chess against the onboard engine'],
      ['Files & media', 'Manage files, browse JPEG and BMP images and play Motion-JPEG video.', 'image', 'Image viewer']
    ],
    extra: 'Pair a phone with the active mesh network over Bluetooth LE. WiFi, key lighting and trackball sensitivity are in SETUP.',
    keynote: 'Roll the trackball to move, click to select and hold to go back. On older keyboards, hold the trackball in place of the microphone key.',
    keys: [['Mic + Space', 'Open GO'], ['Mic + Shift + M', 'Open mesh chat'], ['Mic + Shift + R', 'Open Voice'], ['Mic + Shift + W', 'Open CW'], ['R / Enter / T', 'Record, play or test the speaker in Voice'], ['Mic + Q', 'Back or quit']]
  },
  tab5: {
    name: 'Tab5', maker: 'M5Stack', chip: 'ESP32-P4', preview: 'tab5',
    display: '1280 × 720   /   106 × 30 cells', input: 'Touch · optional A164',
    lead: 'Shoot photos and video, record voice memos and edit text on the landscape display. Use the on-screen keyboard or attach the A164.',
    hardware: 'Experimental build for P4 silicon revisions 0.x and 1.x. WiFi and Bluetooth require compatible ESP-Hosted firmware on the C6. This installer updates only the P4.',
    connect: 'Use the USB-C data port. For download mode, hold the power button until the green LED flashes, then release it.',
    cli: 'idf.py -C flavours/tab5 flash',
    features: [
      ['Camera', 'Frame a shot in the live preview. Save JPEG photos or silent 720p MJPEG clips to microSD.', 'tab5-camera', 'Camera recording · simulator test pattern'],
      ['CW · Morse', 'Train in both directions. Tap the paddles or hold the straight key and tune the microphone decoder on the waterfall.', 'tab5-cw-rx', 'CW microphone decoder · simulated signal'],
      ['Voice', 'Use the built-in mic to record WAV memos. Select a recording to hear it through the speaker.', 'tab5-voice', 'Recording a voice memo'],
      ['USB drive', 'Mount the microSD on your computer over USB-C. Eject it to return the card to BlackDeck.', 'tab5-storage', 'SETUP → Storage'],
      ['Edit & notes', 'Write across 106 columns. Search, undo and save files or use autosaving notes.', 'tab5-edit', 'Text editor at native resolution'],
      ['Maps', 'Explore offline vector maps with pinch zoom, city search, bookmarks and optional SD map packs.', 'tab5-map', 'Built-in world map'],
      ['Chess & games', 'Move by touch, arrow keys or typed notation. Play five arcade games with layouts for the wide screen.', 'tab5-chess', 'Chess on the wide display'],
      ['Files & media', 'Open /sd/DCIM in FILES to view your photos and videos. Select a WAV memo in /sd/voice to listen.', 'tab5-files', 'SD card folders']
    ],
    extra: 'The screen starts in keyboard orientation. Choose between 12 × 24 and 16 × 32 fonts, adjust touch and set up WiFi or Bluetooth in SETUP.',
    keynote: 'Tap ABC for typing or Nav for arrows. Move changes the position of the controls. From Home, press Ctrl and the letter beside an app. Set On-screen keys to Auto, On or Off under SETUP → Keyboard & input.',
    keys: [['Ctrl + V', 'Open Camera from Home'], ['Enter / V', 'Take a photo / start or stop video in Camera'], ['Ctrl + R', 'Open Voice from Home'], ['Ctrl + W', 'Open CW from Home'], ['R / Enter / T', 'Record, play or test the speaker in Voice'], ['Ctrl + F', 'Open Files from Home or find text in Edit'], ['Ctrl + Enter', 'Open the editor menu'], ['Esc', 'Back or quit']]
  }
};

const byId = id => document.getElementById(id);
let selection = 0;
function renderBoard(id) {
  const b = boards[id];
  document.title = 'BlackDeck for ' + b.maker + ' ' + b.name;
  for (const key of ['maker', 'chip', 'lead', 'display', 'input', 'keynote', 'hardware', 'connect', 'cli', 'extra'])
    byId(key).textContent = b[key];
  byId('target').textContent = b.maker + ' ' + b.name;
  byId('model').textContent = b.name;
  byId('app-caption').textContent = b.name + ' / simulator previews';
  const home = 'shots/' + b.preview + '.png';
  try {
    byId('device').innerHTML = deviceDrawing(id === 'tab5', home, b.name);
  } catch (error) {
    // A decorative illustration should never block previews or installation.
    console.warn('Device illustration unavailable', error);
    const image = new Image();
    image.src = home;
    image.alt = b.name + ' launcher';
    byId('device').replaceChildren(image);
  }
  byId('shortcuts').replaceChildren();
  for (const [combo, action] of b.keys) {
    const row = document.createElement('div');
    row.innerHTML = '<dt><kbd></kbd></dt><dd></dd>';
    row.querySelector('kbd').textContent = combo;
    row.querySelector('dd').textContent = action;
    byId('shortcuts').append(row);
  }
  const list = byId('features'), filter = byId('filter');
  filter.value = '';
  function showApps() {
    list.replaceChildren();
    for (const [name, desc, shot, caption] of b.features) {
      if (!(name+' '+desc).toLowerCase().includes(filter.value.toLowerCase().trim())) continue;
      const btn = document.createElement('button');
      btn.innerHTML = '<strong></strong><span></span>';
      btn.firstChild.textContent = name;
      btn.lastChild.textContent = desc;
      btn.onclick = () => {
        for (const item of list.children) item.setAttribute('aria-pressed', item === btn);
        byId('preview').src = 'shots/' + shot + '.png';
        byId('preview').alt = b.name + ' • ' + caption;
        byId('preview').dataset.file = shot;
        byId('caption').textContent = caption;
      };
      list.append(btn);
    }
    if (list.firstChild) list.firstChild.click();
    else list.textContent = 'No match. Try a different name.';
  }
  filter.oninput = showApps;
  filter.onkeydown = event => {
    if (event.key === 'Enter' && list.firstChild?.tagName === 'BUTTON') byId('zoom').click();
    if (event.key === 'Escape') { filter.value = ''; showApps(); }
  };
  showApps();
  setupTour(b, id === 'tab5');
}

// The web launcher browses real simulator captures. Only the selected image
// is fetched. Shared names still resolve to each board's own PNG.
function screenshots(tab5) {
  const names = {
    launcher: 'Home screen', files: 'SD card and flash',
    ...(tab5 ? {camera: 'Video · test pattern', touch: 'On-screen keyboard', 'cw-key': 'Touch paddles and straight key'} : {
      mesh: 'LoRa network', chat: 'Conversation', nodes: 'Heard nodes',
      trace: 'Route hops', telemetry: 'Node telemetry', world: 'Mesh world map'
    }),
    cw: 'Morse trainer', 'cw-rx': 'Microphone decoder · simulated signal',
    voice: 'Recording a memo', storage: 'USB drive', edit: 'Text editor', notes: 'Notepad',
    map: tab5 ? 'Offline map' : 'Mesh map', mapeurope: 'European roads', mapregion: 'Regional map',
    mapcity: 'City streets', mapstreets: 'Street names', mapalps: 'Alpine trails',
    image: 'Image viewer', video: 'MJPEG playback', chess: 'Chess against the CPU',
    games: 'Arcade', serpent: 'Eat and grow', stack: 'Falling blocks', wall: 'Break the bricks',
    mines: 'Minefield', duel: 'Paddle duel', apps: 'SD programs', setup: 'Settings',
    wifi: 'Wireless networks', keys: 'Shortcuts', go: 'Quick menu', paper: 'Light theme',
    big: tab5 ? '16 × 32 font' : '8 × 16 font'
  };
  return Object.entries(names).map(([name, title]) => ({
    name, title, file: tab5 ? (name === 'launcher' ? 'tab5' : 'tab5-' + name) : name
  }));
}

function setupTour(board, tab5) {
  const screens = screenshots(tab5);
  const dialog = byId('tour'), cmd = byId('cmd'), menu = byId('menu');
  let matches, current;
  byId('tour-title').textContent = board.name + ' / Launcher simulator';
  byId('browse').textContent = 'All ' + screens.length + ' screens ↗';

  function show(entry) {
    if (!entry) return;
    current = entry;
    const label = entry.name.toUpperCase() + ' · ' + entry.title;
    const shot = byId('shot');
    shot.alt = board.name + ' · ' + label;
    shot.src = 'shots/' + entry.file + '.png';
    byId('original').href = byId('full').href = shot.src;
    byId('description').textContent = label;
    for (const [i, button] of Array.from(menu.children).entries()) {
      button.setAttribute('aria-pressed', matches[i] === entry);
      if (matches[i] === entry) {
        const top = button.offsetTop - menu.offsetTop;
        if (top < menu.scrollTop) menu.scrollTop = top;
        if (top + button.offsetHeight > menu.scrollTop + menu.clientHeight)
          menu.scrollTop = top + button.offsetHeight - menu.clientHeight;
      }
    }
  }

  function filter(selected) {
    const query = cmd.value.trim().toLowerCase();
    matches = screens.filter(s => s.name.startsWith(query));
    if (!matches.length)
      matches = screens.filter(s => (s.name + ' ' + s.title.toLowerCase()).includes(query));
    menu.replaceChildren();
    byId('next').disabled = byId('prev').disabled = matches.length < 2;
    if (!matches.length) menu.textContent = 'No match. Try another name.';
    for (const entry of matches) {
      const button = document.createElement('button');
      button.textContent = entry.name.toUpperCase() + ' · ' + entry.title;
      button.onclick = () => show(entry);
      menu.append(button);
    }
    show(selected || matches[0]);
  }

  function open(file) {
    cmd.value = '';
    dialog.showModal();
    filter(screens.find(s => s.file === file));
    if (matchMedia('(pointer: fine)').matches) cmd.focus({preventScroll: true});
  }
  function step(delta) {
    if (matches.length) show(matches[(matches.indexOf(current) + delta + matches.length) % matches.length]);
  }
  cmd.oninput = () => filter();
  dialog.onkeydown = event => {
    if (event.key === 'ArrowDown') step(1);
    else if (event.key === 'ArrowUp') step(-1);
    else if (event.key === 'Enter' && event.target === cmd && matches.length) {
      cmd.value = '';
      filter(current);
    } else if (event.key === 'Escape' && cmd.value) {
      cmd.value = '';
      filter();
    } else return;
    event.preventDefault();
  };
  byId('close').onclick = () => dialog.close();
  dialog.onclose = () => {
    if (location.hash === '#prova') history.replaceState(null, '', location.pathname + location.search);
  };
  byId('prev').onclick = () => step(-1);
  byId('next').onclick = () => step(1);
  for (const button of document.querySelectorAll('[data-tour]')) button.onclick = () => open(board.preview);
  byId('zoom').onclick = byId('browse').onclick = () => open(byId('preview').dataset.file);
}

async function available(url) {
  try {
    const response = await fetch(url, {method: 'HEAD', cache: 'no-store'});
    return response.ok && !response.headers.get('content-type')?.includes('text/html')
      && response.headers.get('content-length') !== '0';
  } catch {
    return false;
  }
}

async function selectBoard(id) {
  const request = ++selection;
  const board = boards[id];
  const base = 'firmware/' + id + '/';
  const installer = byId('installer');
  installer.replaceChildren();
  byId('status').textContent = 'Checking firmware…';
  renderBoard(id);
  byId('version').textContent = board.chip;
  byId('size').textContent = '';
  const downloads = document.querySelectorAll('.download');
  downloads.forEach(link => link.hidden = true);
  available(base + 'apps.zip').then(ok => {
    if (request !== selection) return;
    downloads.forEach(link => {
      link.hidden = false;
      link.textContent = ok ? '↓ ' + board.name + ' SD apps (.zip)' : 'SD package unavailable';
      if (ok) {
        link.href = base + 'apps.zip';
        link.download = 'blackdeck-' + id + '-apps.zip';
      } else {
        link.removeAttribute('href');
      }
    });
  });
  const path = base + 'manifest.json';
  try {
    const response = await fetch(path, {cache: 'no-store'});
    if (!response.ok) throw Error();
    const manifest = await response.json();
    const build = manifest.builds[0];
    if (!manifest.version || manifest.builds.length !== 1 || build.chipFamily !== board.chip ||
        build.parts.map(p => p.path).join() !== 'bootloader.bin,partitions.bin,firmware.bin' ||
        !(await Promise.all(build.parts.map(p => available(base + p.path)))).every(Boolean)) throw Error();
    if (request !== selection) return;
    byId('version').textContent = board.chip + ' / v' + manifest.version;
    byId('size').textContent = manifest.size_kb + ' KB';
  } catch {
    if (request === selection) byId('status').textContent = 'Firmware unavailable. Build with tools/release.sh ' + id;
    return;
  }
  if (!window.isSecureContext || !navigator.serial) {
    byId('status').textContent = 'Web Serial requires desktop Chrome or Edge on HTTPS or localhost.';
    return;
  }
  try {
    await import('https://unpkg.com/esp-web-tools@10.5.2/dist/web/install-button.js?module');
    if (request !== selection) return;
    const element = document.createElement('esp-web-install-button');
    element.setAttribute('manifest', path);
    const button = document.createElement('button');
    button.slot = 'activate';
    button.className = 'primary';
    button.textContent = 'Install on ' + board.name;
    element.append(button);
    installer.append(element);
    byId('status').textContent = '';
  } catch {
    if (request === selection) byId('status').textContent = 'Unable to load ESP Web Tools. Check your connection or flash from source.';
  }
}
function loadSelection() {
  const id = new URLSearchParams(location.search).get('device') === 'tab5' ? 'tab5' : 'tdeck';
  document.querySelector('input[value="' + id + '"]').checked = true;
  selectBoard(id);
}
document.querySelectorAll('input[name=board]').forEach(radio =>
  radio.addEventListener('change', () => {
    const url = new URL(location.href);
    url.searchParams.set('device', radio.value);
    history.replaceState(null, '', url);
    selectBoard(radio.value);
  }));
loadSelection();
function openLinkedTour() {
  if (location.hash === '#prova' && !byId('tour').open) document.querySelector('[data-tour]').click();
}
window.addEventListener('hashchange', openLinkedTour);
openLinkedTour();

// Device drawings use the selected simulator's own screen, surrounded by
// the key matrix, controls and enclosure of that model.
function deviceDrawing(tab, shot, name) {
  function row(keys, x, y, pitch, h, r) {
    return keys.split(' ').map((label, i) => {
      const w = pitch - 3;
      return `<g transform="translate(${x+i*pitch} ${y})">
        <rect y="2" width="${w}" height="${h}" rx="${r}" fill="#101214"/>
        <rect width="${w}" height="${h}" rx="${r}" fill="url(#cap)" stroke="#626569" stroke-width=".7"/>
        <text x="${w/2}" y="${h/2+3.3}" font-size="${label.length>1 ? 8 : 10}" text-anchor="middle" fill="#f3f1e7">${label}</text>
      </g>`;
    }).join('');
  }
  const tablet = `
    <rect x="268" y="21" width="62" height="10" rx="3" fill="#ea5826"/>
    <rect x="56" y="28" width="476" height="272" rx="20" fill="#787a76" stroke="#262923" stroke-width="2"/>
    <rect x="56" y="24" width="476" height="272" rx="20" fill="url(#shell)" stroke="#fdfcf9" stroke-width="3"/>
    <rect x="64" y="32" width="460" height="256" rx="14" fill="#121414"/>
    <circle cx="73" cy="159" r="6" fill="#3c4144"/><circle cx="73" cy="159" r="4" fill="#0c1012"/>
    <circle cx="72" cy="158" r="1.5" fill="#939da0"/>
    <image href="${shot}" x="86" y="43" width="416" height="234"/>
    <path d="M513 135v50" stroke="#686d6e" stroke-width="3" stroke-linecap="round" stroke-dasharray="1 5"/>
    <rect x="110" y="294" width="368" height="14" rx="4" fill="#1c1c1b"/>
    <g transform="translate(0 303) scale(1 .86)">
      <rect x="56" y="5" width="476" height="147" rx="11" fill="#161819"/>
      <rect x="56" width="476" height="145" rx="11" fill="#353638" stroke="#101214" stroke-width="2"/>
      ${row('Esc 1 2 3 4 5 6 7 8 9 0 − + ⌫',71,9,32,21,4)}
      ${row('Tab Q W E R T Y U I O P [ ] ∖',71,35,32,21,4)}
      ${row('Aa A S D F G H J K L : ’ ↵ ↑',71,61,32,21,4)}
      ${row('⇧ Z X C V B N M , . / ← ↓ →',71,87,32,21,4)}
      ${row('Ctrl Alt Sym',71,113,32,21,4)}
      <rect x="167" y="113" width="253" height="21" rx="4" stroke="#666" fill="url(#cap)"/>
      ${row('Alt Fn Ctrl',423,113,32,21,4)}
    </g>`;
  const deck = `
    <rect x="417" y="84" width="12" height="45" rx="5" fill="#37393a"/>
    <rect x="159" y="62" width="12" height="24" rx="4" fill="#f56428"/>
    <rect x="165" y="17" width="258" height="413" rx="29" fill="#111314"/>
    <rect x="165" y="12" width="258" height="411" rx="29" fill="url(#shell)" stroke="#141619" stroke-width="2"/>
    <rect x="173" y="20" width="242" height="395" rx="22" fill="#202224" stroke="#757777"/>
    <rect x="230" y="31" width="128" height="4" rx="2" fill="#0b0c0d"/>
    <circle cx="393" cy="33" r="3" fill="#ffa330"/>
    <rect x="179" y="45" width="230" height="178" rx="6" fill="#080909"/>
    <image href="${shot}" x="186" y="53" width="216" height="162"/>
    <path d="M190 245h70m68 0h70" stroke="#616160" stroke-width="1.5"/>
    <circle cx="294" cy="245" r="20" fill="#131516" stroke="#5d6061"/>
    <circle cx="294" cy="245" r="14" fill="url(#ball)" stroke="#878a86" stroke-width="2"/>
    ${row('Q W E R T Y U I O P',180,272,23,24,7)}
    ${row('A S D F G H J K L ⌫',180,301,23,24,7)}
    ${row('Alt Z X C V B N M . ↵',180,330,23,24,7)}
    ${row('⇧ 0 Mic',180,359,23,24,7)}
    <rect x="249" y="359" width="89" height="24" rx="6" stroke="#626569" fill="url(#cap)"/>
    ${row('Sym $ ⇧',341,359,23,24,7)}
    <text x="294" y="404" font-weight="bold" letter-spacing="3" font-size="9" fill="#c6c7c3" text-anchor="middle">LILYGO</text>`;
  return `<svg viewBox="0 0 588 450" role="img" aria-label="${name} with keyboard and BlackDeck launcher" xmlns="http://www.w3.org/2000/svg">
    <defs>
      <linearGradient id="shell" x2="1" y2="1"><stop stop-color="#656869"/><stop offset="1" stop-color="#262829"/></linearGradient>
      <linearGradient id="cap" x2="0" y2="1"><stop stop-color="#525456"/><stop offset="1" stop-color="#26282a"/></linearGradient>
      <radialGradient id="ball" cx=".35" cy=".28" r=".7"><stop stop-color="#fff"/><stop offset=".6" stop-color="#deddd7"/><stop offset="1" stop-color="#888882"/></radialGradient>
    </defs>
    <g font-family="monospace" font-weight="bold">${tab ? tablet : deck}</g>
  </svg>`;
}
