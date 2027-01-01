// ZenithOverdrive app. Everything it changes lives in the same files the tray app reads, so nothing
// keeps running once this window is closed.
const T = window.__TAURI__, invoke = T.core.invoke, win = T.window.getCurrentWindow();
const $ = (s) => document.querySelector(s), $$ = (s) => [...document.querySelectorAll(s)];
const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
const I = (d) => `<svg class="ic" viewBox="0 0 24 24"><path d="${d}"/></svg>`;
const IC = {
  home: 'M3 11l9-7 9 7v9a1 1 0 0 1-1 1h-5v-6H9v6H4a1 1 0 0 1-1-1z', apps: 'M4 4h7v7H4zM13 4h7v7h-7zM4 13h7v7H4zM13 13h7v7h-7z', game: 'M6 9h12a4 4 0 0 1 0 8 3 3 0 0 1-2.6-1.5L14 14h-4l-1.4 1.5A3 3 0 0 1 6 17a4 4 0 0 1 0-8zM8 11v3M6.5 12.5h3M16 12h.01M18 13.5h.01',
  svc: 'M12 3l7 4v5c0 4.5-3 8-7 9-4-1-7-4.5-7-9V7z', zen: 'M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18zM12 7a5 5 0 1 0 0 10', cog: 'M12 9a3 3 0 1 0 0 6 3 3 0 0 0 0-6zM4 12h2M18 12h2M12 4v2M12 18v2M6.3 6.3l1.4 1.4M16.3 16.3l1.4 1.4M6.3 17.7l1.4-1.4M16.3 7.7l1.4-1.4',
  bolt: 'M13 2L4 14h7l-1 8 9-12h-7z', x: 'M7 7l10 10M17 7L7 17', plus: 'M12 5v14M5 12h14', broom: 'M14 4l6 6M12 6l6 6-7 7H5v-6z', leaf: 'M5 19c8 0 14-6 14-14C11 5 5 11 5 19zM5 19l7-7', eye: 'M2 12s4-7 10-7 10 7 10 7-4 7-10 7S2 12 2 12zM12 9a3 3 0 1 0 0 6 3 3 0 0 0 0-6z', info: 'M12 8h.01M11 12h1v5h1M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18z', search: 'M11 4a7 7 0 1 0 0 14 7 7 0 0 0 0-14zM20 20l-4-4',
};
const PAGES = [['home', 'Overview', 'home'], ['apps', 'Apps that stay', 'apps'], ['games', 'Games', 'game'], ['svc', 'Services', 'svc'], ['zen', 'Zenith apps', 'zen'], ['set', 'Settings', 'cog']];
let page = 'home', status = {}, alive = false, APPV = ''; // this window's own version, for when the tray app hasn't said its
const toast = (t) => { const e = $('#toast'); e.textContent = t; e.classList.add('on'); clearTimeout(toast.t); toast.t = setTimeout(() => e.classList.remove('on'), 2400); };
const send = async (n) => { const ok = await invoke('send', { cmd: n }); if (!ok) toast('ZenithOverdrive isn\'t running. Start it from Overview.'); return ok; };

// ---- files ----
const lines = (t) => t.split(/\r?\n/);
async function readList(name) {               // whitelist.txt / services.txt / games.txt: keep comments, return entries
  const t = await invoke('read', { name }); const items = [], head = [];
  for (const l of lines(t)) { const s = l.trim(); if (!s) continue; if (s.startsWith(';')) { if (!items.length) head.push(l); continue; } items.push(s); }
  return { head, items };
}
const writeList = (name, head, items) => invoke('write', { name, text: [...head, ...items].join('\n') + '\n' });
const DEFAULT_SETTINGS = { KeepTracker: '1', KeepClipper: '1', CloseOtherZenithApps: '1', QuietZenithApps: '1', AutoGamingMode: '1', Notifications: '1', GamingHotkey: 'Ctrl+Alt+G', AppHotkey: 'Ctrl+Alt+O' };
async function readSettings() {
  const t = await invoke('read', { name: 'settings.ini' }), s = { ...DEFAULT_SETTINGS };
  for (const l of lines(t)) { const m = l.match(/^\s*([A-Za-z]+)\s*=\s*(.*?)\s*$/); if (m) s[m[1]] = m[2]; }
  return s;
}
async function saveSettings(s) {
  await invoke('write', { name: 'settings.ini', text: '; ZenithOverdrive settings (changed from the ZenithOverdrive app)\n[overdrive]\n' + Object.entries(s).map(([k, v]) => `${k}=${v}`).join('\n') + '\n' });
  await send(3);
}

// ---- shell ----
function nav() {
  $('#nav').innerHTML = PAGES.map(([k, l, ic]) => `<button class="${k === page ? 'on' : ''}" data-page="${k}">${I(IC[ic])}${l}</button>`).join('') + `<span class="grow"></span><span class="ver">ZenithOverdrive ${esc(status.version || APPV)}</span>`;
}
let turn = 0;   // goes up with every page change, so an answer that comes late is dropped instead of drawn over the page you're on
const stay = () => { const n = turn; return () => n === turn; };
async function go(p, stay) { if (p !== page) PREVIEW = ''; turn++; stopRec?.(); page = p; nav(); if (!stay) $('#view').scrollTop = 0; await VIEWS[p](); }
document.addEventListener('click', (e) => { const b = e.target.closest('[data-page]'); if (b) go(b.dataset.page); });
document.addEventListener('keydown', (e) => { if (e.key === 'Escape' && !document.querySelector('.key.rec')) win.close(); });
$('#wclose').onclick = () => win.close(); $('#wmin').onclick = () => win.minimize();

async function refreshStatus() {
  alive = await invoke('core_running');
  try { status = JSON.parse((await invoke('read', { name: 'status.json' })) || '{}'); } catch { status = {}; }
  document.body.classList.toggle('gaming', alive && !!status.gaming);
}
const offline = () => (alive && !status.version ? `<div class="offline">${I(IC.info)}<div style="flex:1"><b>An older ZenithOverdrive is running</b><br><small style="color:var(--mute)">It can't take commands from this app. Right-click its tray icon, choose Exit, then press Start.</small></div><button class="btn go" id="startcore">Start</button></div>` : alive ? '' : `<div class="offline">${I(IC.info)}<div class="grow" style="flex:1"><b>ZenithOverdrive isn't running</b><br><small style="color:var(--mute)">This window is just the settings. The tray app does the work.</small></div><button class="btn go" id="startcore">Start it</button></div>`);
function wireOffline() { const b = $('#startcore'); if (b) b.onclick = async () => { if (await invoke('start_core')) { toast('Starting…'); setTimeout(() => go(page), 2500); } else toast('ZenithOverdrive.exe isn\'t next to this app.'); }; }
const dur = (s) => { const m = Math.floor(s / 60), h = Math.floor(m / 60); return h ? `${h}h ${m % 60}m` : m ? `${m}m` : `${Math.max(0, Math.floor(s))}s`; };
const ago = (t) => dur(Date.now() / 1000 - t) + ' ago';

// The lightning strikes the logo when Gaming Mode comes on (from here, the hotkey or a game starting)
let wasGaming = null;
function ignite() { document.body.classList.remove('ignite'); void document.body.offsetWidth; document.body.classList.add('ignite'); setTimeout(() => document.body.classList.remove("ignite"), 1400); }
// ---- Overview ----
const SVC_NAME = { Spooler: 'Print Spooler', WMPNetworkSvc: 'Media Player sharing', wuauserv: 'Windows Update', UsoSvc: 'Update Orchestrator', BITS: 'Background downloads (BITS)', DoSvc: 'Delivery Optimization', edgeupdate: 'Edge updater', edgeupdatem: 'Edge updater (2)', MicrosoftEdgeElevationService: 'Edge elevation', GoogleChromeElevationService: 'Chrome elevation', ClickToRunSvc: 'Office Click-to-Run', 'OneDrive Updater Service': 'OneDrive updater', SysMain: 'SysMain (Superfetch)', WSearch: 'Windows Search', DiagTrack: 'Telemetry', MapsBroker: 'Offline maps', Fax: 'Fax', XblAuthManager: 'Xbox Live auth', XblGameSave: 'Xbox game saves' };
function svcPreview(lines) {
  const items = lines.map((l) => { const i = l.lastIndexOf(':'); return { id: l.slice(0, i).trim(), st: l.slice(i + 1).trim() }; });
  // one that something else running needs is left alone: it stays on, so it isn't "already off"
  const stop = items.filter((x) => /would stop/i.test(x.st)), stay = items.filter((x) => /^skip/i.test(x.st)), idle = items.filter((x) => !stop.includes(x) && !stay.includes(x));
  const row = (x, on) => `<div class="row svc"><div class="grow"><b>${esc(SVC_NAME[x.id] || x.id)}</b><small>${esc(x.id)}</small></div><span class="pill${on ? ' on' : ''}">${on ? 'Would pause' : stay.includes(x) ? 'Stays on, in use' : 'Not running'}</span></div>`;
  if (!items.length) return '<p class="list-empty">None listed.</p>';
  return stop.map((x) => row(x, true)).join('') + stay.map((x) => row(x, false)).join('') + (idle.length ? `<details class="idle"><summary>${idle.length} more already off</summary>${idle.map((x) => row(x, false)).join('')}</details>` : '');
}
let PREVIEW = '';   // kept across the 4-second refresh so the preview stays put
async function home() {
  const here = stay(); await refreshStatus();
  const keepY = $('#view').scrollTop;
  const g = alive && status.gaming;
  if (wasGaming === false && g) setTimeout(ignite, 50); wasGaming = !!g;
  const closed = status.closed || 0, freed = status.freedMB || 0, stopped = (status.stopped || []).length;
  const s = await readSettings(); if (!here()) return;
  const at = $('#view').contains(document.activeElement) ? document.activeElement.id : '', open = $('#prev details')?.open;   // put back after the redraw
  $('#view').innerHTML = `${offline()}
    <div class="card hero"><div class="big-orb"><img class="off" src="logo-normal.svg" alt=""><img class="on" src="logo.svg" alt=""><i class="ring"></i><i class="ring r2"></i><i class="ring r3"></i><svg class="bolt" viewBox="0 0 256 256"><path d="M140 70 L100 136 H126 L114 188 L158 116 H131 Z"/></svg></div><div class="txt">
      <div class="state">${g ? 'Gaming Mode' : 'Normal Mode'}${g && status.auto ? '<span class="badge">' + I(IC.bolt) + 'Auto</span>' : ''}</div>
      <p>${g ? `Everything you don't need is closed and kept closed. On for ${dur(Date.now() / 1000 - status.since)}.` : `Hands off. Press ${esc(s.GamingHotkey)} or the button to strip your PC down for a game.`}</p>
      <div class="acts"><button class="btn go" id="toggle">${I(IC.bolt)}${g ? 'Back to Normal Mode' : 'Start Gaming Mode'}</button><button class="btn" id="closeall">${I(IC.broom)}Close All</button><button class="btn" id="trim">${I(IC.leaf)}Trim RAM now</button><button class="btn" id="preview">${I(IC.eye)}Preview Gaming Mode</button></div></div></div>
    <div class="stats"><div class="stat"><b>${closed.toLocaleString()}</b><span>Apps closed</span></div><div class="stat"><b>${freed >= 1024 ? (freed / 1024).toFixed(1) + ' GB' : freed + ' MB'}</b><span>RAM freed</span></div><div class="stat"><b>${stopped}</b><span>Services paused</span></div><div class="stat"><b>${g ? dur(Date.now() / 1000 - status.since) : 'Off'}</b><span>${g ? 'In Gaming Mode' : 'Gaming Mode'}</span></div></div>
    <div class="cols"><div class="card"><h2>Closed this session</h2>${(status.recent || []).length ? status.recent.map((r) => `<div class="row app">${appIcon(byName(r.name))}<div class="grow"><b>${esc(byName(r.name).title || r.name.replace(/\.exe$/i, ''))}</b><small>${esc(r.name)} · ${ago(r.t)}</small></div><span class="pill">${r.mb} MB</span></div>`).join('') : '<p class="list-empty">Nothing yet.</p>'}</div>
      <div class="card"><h2>Services paused</h2>${stopped ? status.stopped.map((n) => `<div class="row"><div class="grow"><b>${esc(n)}</b></div><span class="pill g">Paused</span></div>`).join('') : '<p class="list-empty">None right now. They\'re paused in Gaming Mode and come back in Normal Mode.</p>'}</div></div>
    <div id="prev"></div>`;
  wireOffline();
  $('#toggle').onclick = async (e) => { const b = e.currentTarget; b.disabled = true; if (!(await send(g ? 2 : 1))) { b.disabled = false; return; } if (!g) ignite(); toast(g ? 'Normal Mode' : 'Gaming Mode on'); setTimeout(() => here() && home(), 900); };
  $('#closeall').onclick = async () => { if (!confirm('Close every app and go back to a clean desktop? Unsaved work in other apps will be lost.')) return; if (await send(4)) toast('Closing everything…'); };
  $('#trim').onclick = async () => { if (!(await readList('whitelist.txt')).items.some((x) => /^\+?~/.test(x))) return toast('No app is set to Keep + trim RAM. Pick one under Apps that stay.'); if (await send(5)) toast('Trimmed the RAM of apps set to Keep + trim RAM'); };
  $('#preview').onclick = async () => {
    if (!(await send(6))) return; await new Promise((r) => setTimeout(r, 900));
    const log = await invoke('read', { name: 'dry-run.log' }), kill = [], prot = [], svc = [];
    for (const l of lines(log)) { if (l.startsWith('WOULD KILL')) kill.push(l.slice(10).trim()); else if (l.startsWith('SERVICE')) svc.push(l.slice(7).trim()); }
    const nm = (l) => esc(l.split('  ')[0]);
    const apps = [...new Set(kill.map((l) => l.split(' (pid')[0].trim()))]; await learn(apps); if (!here()) return;
    PREVIEW = `<div class="card"><h2>If you started Gaming Mode now <button class="x" id="prevx" aria-label="Close preview" style="float:right">${I(IC.x)}</button></h2><p class="lead">Nothing was closed. This is only a preview.</p><div class="cols"><div><b>${apps.length} ${apps.length === 1 ? 'app' : 'apps'} would close</b>${apps.map((n) => `<div class="row app">${appIcon(byName(n))}<div class="grow"><b>${esc(byName(n).title || n.replace(/\.exe$/i, ''))}</b><small>${esc(n)}</small></div></div>`).join('') || '<p class="list-empty">None.</p>'}</div><div><b>Services</b>${svcPreview(svc)}</div></div></div>`;
    $('#prev').innerHTML = PREVIEW; $('#prevx').onclick = () => { PREVIEW = ''; $('#prev').innerHTML = ''; };
    $('#prev').scrollIntoView({ behavior: 'smooth' });
  };
  if (PREVIEW && $('#prev')) { $('#prev').innerHTML = PREVIEW; $('#prevx').onclick = () => { PREVIEW = ''; $('#prev').innerHTML = ''; }; }
  if (open && $('#prev details')) $('#prev details').open = true;
  if (at) $('#' + at)?.focus({ preventScroll: true });
  $('#view').scrollTop = keepY;
  clearTimeout(home.t); home.t = setTimeout(() => page === 'home' && home(), 4000);
}

// An app shown the way you know it: its icon, its real name, then the .exe underneath
const APPI = '<svg class="ic" viewBox="0 0 24 24"><path d="M4 5h16v14H4zM4 9h16"/></svg>';
const appIcon = (p) => `<span class="aico">${p?.icon ? `<img src="${p.icon}" alt="">` : APPI}</span>`;
const appRow = (p, right) => `<div class="row app">${appIcon(p)}<div class="grow"><b>${esc(p.title && p.title.toLowerCase() !== p.name.toLowerCase().replace(/\.exe$/, '') ? p.title : p.name.replace(/\.exe$/i, ''))}</b><small>${esc(p.name)}${p.mb != null ? ` · ${p.mb.toLocaleString()} MB in use` : ''}</small></div>${right}</div>`;
let PROCS = null; const procs = async (fresh) => (PROCS && !fresh ? PROCS : (PROCS = await invoke('processes')));
const KNOWN = {};   // icons and names for apps that aren't running, from Windows' installed programs
const byName = (n) => (PROCS || []).find((p) => p.name.toLowerCase() === n.toLowerCase()) || KNOWN[n.toLowerCase()] || { name: n };
async function learn(names) { const miss = names.filter((n) => !(PROCS || []).some((p) => p.name.toLowerCase() === n.toLowerCase()) && !KNOWN[n.toLowerCase()]); if (!miss.length) return; for (const k of await invoke('app_info', { names: miss })) KNOWN[k.name.toLowerCase()] = k; }
const isZenith = (n) => /^zenith/i.test(n);
// Helpers ride along with their app: SpotifyLauncher with Spotify, steamwebhelper with Steam, ZenithClipper.Recorder with ZenithClipper
const base = (n) => n.toLowerCase().replace(/\.exe$/, '');
const parentOf = (n, all) => all.find((o) => o !== n && base(n).startsWith(base(o)) && base(n).length > base(o).length);
// In the lists below the second press of a double click on a row's x is left alone (e.detail): the next row is under it by then
// ---- Apps that stay (whitelist.txt) ----
const MODES = [['', 'Keep'], ['+', 'Keep + what it opens'], ['~', 'Keep + trim RAM']];
async function apps() {
  const here = stay(), { head, items } = await readList('whitelist.txt'); if (!here()) return;
  const parse = (s) => { const m = s.match(/^([~+]*)(.*)$/); return { flag: m[1].includes('+') ? '+' : m[1].includes('~') ? '~' : '', name: m[2] }; };
  const list = items.map(parse);
  const save = async () => { await writeList('whitelist.txt', head, list.map((x) => x.flag + x.name)); await send(3); toast('Saved'); };
  $('#view').innerHTML = `<h1>Apps that stay</h1><p class="lead">These survive Gaming Mode, along with their own helper processes. Game launchers (Steam, the other big launchers) keep everything they start, so your games are safe. Anything else gets closed.</p>
    <div class="card"><div id="wl"></div></div>
    <div class="card"><h2>Add a running app</h2><label class="search">${I(IC.search)}<input id="q" placeholder="Search running apps"></label><div class="pick" id="pick"><p class="list-empty">Loading…</p></div></div>`;
  const paint = () => {
    if (!here()) return; const names = list.map((x) => x.name), shown = list.map((x, i) => [x, i]).filter(([x]) => !isZenith(x.name) && !parentOf(x.name, names));
    const kids = (x) => list.filter((y) => parentOf(y.name, names) === x.name);
    $('#wl').innerHTML = (shown.length ? shown.map(([x, i]) => `<div class="row app">${appIcon(byName(x.name))}<div class="grow"><b>${esc(byName(x.name).title || x.name.replace(/\.exe$/i, ''))}</b><small>${esc([x.name, ...kids(x).map((k) => k.name)].join(' + '))}</small></div><span class="seg">${MODES.map(([f, l]) => `<button data-i="${i}" data-f="${f}" class="${x.flag === f ? 'on' : ''}">${l}</button>`).join('')}</span><button class="x" data-del="${i}" aria-label="Remove">${I(IC.x)}</button></div>`).join('') : '<p class="list-empty">Nothing here. Everything you didn\'t open yourself will close in Gaming Mode.</p>')
      + (names.some(isZenith) ? `<div class="note" style="margin:12px 0 0">${I(IC.info)}<span>Zenith apps are handled on their own. <a href="#" data-page="zen" style="color:var(--g)">Zenith apps</a> decides which stay open.</span></div>` : ''); };
  paint(); learn(list.map((x) => x.name)).then(paint);
  $('#wl').onclick = (e) => { const b = e.target.closest('[data-f]'), d = e.detail < 2 && e.target.closest('[data-del]');
    const names = list.map((x) => x.name);
    if (b) { const x = list[+b.dataset.i]; x.flag = b.dataset.f; for (const y of list) if (parentOf(y.name, names) === x.name && b.dataset.f !== '~') y.flag = b.dataset.f; paint(); save(); }
    if (d) { const x = list[+d.dataset.del]; for (let j = list.length - 1; j >= 0; j--) if (list[j] === x || parentOf(list[j].name, names) === x.name) list.splice(j, 1); paint(); save(); } };
  const all = await procs(true); if (!here()) return; paint();
  const paintPick = () => { const q = $('#q').value.trim().toLowerCase(), have = new Set(list.map((x) => x.name.toLowerCase()));
    $('#pick').innerHTML = all.filter((p) => !have.has(p.name.toLowerCase()) && (!q || p.name.toLowerCase().includes(q) || (p.title || '').toLowerCase().includes(q))).slice(0, 80).map((p) => appRow(p, `<button class="btn small" data-add="${esc(p.name)}">${I(IC.plus)}Keep</button>`)).join('') || '<p class="list-empty">No matches.</p>'; };
  paintPick(); $('#q').oninput = paintPick;
  $('#pick').onclick = (e) => { const a = e.target.closest('[data-add]'); if (a) { list.push({ flag: '', name: a.dataset.add }); paint(); paintPick(); save(); } };
}

// ---- Games (games.txt + auto mode) ----
async function games() {
  const here = stay(), { head, items } = await readList('games.txt'), s = await readSettings(); if (!here()) return;
  const save = async () => { await writeList('games.txt', head.length ? head : ['; Games that turn Gaming Mode on by themselves (one .exe per line)'], items); await send(3); toast('Saved'); };
  $('#view').innerHTML = `<h1>Games</h1><p class="lead">Start one of these and Gaming Mode switches on by itself. Close it and, after a few seconds, you're back in Normal Mode.</p>
    <div class="card"><label class="tog"><input type="checkbox" id="auto" ${s.AutoGamingMode === '1' ? 'checked' : ''}><span class="sw"></span><span><b>Turn on Gaming Mode when a game starts</b><small>Only for the games below. Switching modes yourself always wins.</small></span></label></div>
    <div class="card"><h2>Your games</h2><div id="gl"></div></div>
    <div class="card"><h2>Add a running game</h2><label class="search">${I(IC.search)}<input id="q" placeholder="Search running apps"></label><div class="pick" id="pick"><p class="list-empty">Loading…</p></div></div>`;
  $('#auto').onchange = async (e) => { s.AutoGamingMode = e.target.checked ? '1' : '0'; await saveSettings(s); toast('Saved'); };
  const paint = () => { if (here()) $('#gl').innerHTML = items.length ? items.map((n, i) => `<div class="row app">${appIcon(byName(n))}<div class="grow"><b>${esc(byName(n).title || n.replace(/\.exe$/i, ''))}</b><small>${esc(n)}</small></div><button class="x" data-del="${i}" aria-label="Remove">${I(IC.x)}</button></div>`).join('') : '<p class="list-empty">No games yet. Start your game, then add it from the list below.</p>'; };
  paint(); learn(items).then(paint); $('#gl').onclick = (e) => { const d = e.detail < 2 && e.target.closest('[data-del]'); if (d) { items.splice(+d.dataset.del, 1); paint(); save(); } };
  const all = await procs(true); if (!here()) return; paint();
  const paintPick = () => { const q = $('#q').value.trim().toLowerCase(), have = new Set(items.map((x) => x.toLowerCase()));
    $('#pick').innerHTML = all.filter((p) => !have.has(p.name.toLowerCase()) && (!q || p.name.toLowerCase().includes(q) || (p.title || '').toLowerCase().includes(q))).slice(0, 80).map((p) => appRow(p, `<button class="btn small" data-add="${esc(p.name)}">${I(IC.plus)}Add</button>`)).join('') || '<p class="list-empty">No matches.</p>'; };
  paintPick(); $('#q').oninput = paintPick;
  $('#pick').onclick = (e) => { const a = e.target.closest('[data-add]'); if (a) { items.push(a.dataset.add); paint(); paintPick(); save(); } };
}

// ---- Services (services.txt) ----
const PROTECTED = new Set('RpcSs RpcEptMapper DcomLaunch LSM SamSs EventLog PlugPlay Power ProfSvc Schedule gpsvc CryptSvc Winmgmt BFE mpssvc WinDefend wscsvc SecurityHealthService Sense Audiosrv AudioEndpointBuilder Dhcp Dnscache nsi NlaSvc netprofm WlanSvc LanmanWorkstation BrokerInfrastructure CoreMessagingRegistrar StateRepository UserManager SystemEventsBroker TimeBrokerSvc Themes FontCache hidserv TabletInputService camsvc AppXSvc ClipSVC TokenBroker KeyIso VaultSvc Netlogon msiserver TrustedInstaller EasyAntiCheat EasyAntiCheat_EOS BEService vgc vgk FACEIT WdiServiceHost DispBrokerDesktopSvc DeviceAssociationService DsmSvc'.split(' ').map((x) => x.toLowerCase()));
async function svc() {
  const here = stay(), { head, items } = await readList('services.txt'); if (!here()) return;
  $('#view').innerHTML = `<h1>Services</h1><p class="lead">Background services paused in Gaming Mode and started again in Normal Mode. Overdrive never touches core Windows, network, audio, security or anti-cheat services, even if you add them, and never changes how a service starts.</p>
    <div class="card"><h2>Paused in Gaming Mode</h2><div id="sl"><p class="list-empty">Loading…</p></div></div>
    <div class="card"><h2>Add a service</h2><label class="search">${I(IC.search)}<input id="q" placeholder="Search services by name"></label><div class="pick" id="pick"></div></div>`;
  const all = await invoke('services'); if (!here()) return; const by = Object.fromEntries(all.map((x) => [x.name.toLowerCase(), x]));
  const save = async () => { await writeList('services.txt', head, items); await send(3); toast('Saved'); };
  const paint = () => { $('#sl').innerHTML = items.length ? items.map((n, i) => { const x = by[n.toLowerCase()]; return `<div class="row"><div class="grow"><b>${esc(x?.display || n)}</b><small class="mono">${esc(n)}</small></div>${!x ? '<span class="pill">Not installed</span>' : x.running ? '<span class="pill g">Running</span>' : '<span class="pill">Stopped</span>'}<button class="x" data-del="${i}" aria-label="Remove">${I(IC.x)}</button></div>`; }).join('') : '<p class="list-empty">No services listed.</p>'; };
  paint(); $('#sl').onclick = (e) => { const d = e.detail < 2 && e.target.closest('[data-del]'); if (d) { items.splice(+d.dataset.del, 1); paint(); save(); } };
  const paintPick = () => { const q = $('#q').value.trim().toLowerCase(), have = new Set(items.map((x) => x.toLowerCase()));
    $('#pick').innerHTML = q.length < 2 ? '<p class="list-empty">Type at least 2 letters.</p>' : all.filter((x) => !have.has(x.name.toLowerCase()) && (x.name.toLowerCase().includes(q) || x.display.toLowerCase().includes(q))).slice(0, 60).map((x) => { const p = PROTECTED.has(x.name.toLowerCase()); return `<div class="row"><div class="grow"><b>${esc(x.display)}</b><small class="mono">${esc(x.name)}</small></div>${p ? '<span class="pill w">Protected</span>' : `<button class="btn small" data-add="${esc(x.name)}">${I(IC.plus)}Pause in Gaming Mode</button>`}</div>`; }).join('') || '<p class="list-empty">No matches.</p>'; };
  paintPick(); $('#q').oninput = paintPick;
  $('#pick').onclick = (e) => { const a = e.target.closest('[data-add]'); if (a) { items.push(a.dataset.add); paint(); paintPick(); save(); } };
}

// ---- Zenith apps ----
async function zen() {
  const here = stay(), s = await readSettings(); if (!here()) return;
  // Each switch shows the logos of the Zenith apps it's about
  const L = (names) => `<span class="zlogos">${names.map((n) => `<img src="logos/${n}.png" alt="" draggable="false">`).join('')}</span>`;
  const t = (k, title, sub, logos = []) => `<label class="tog"><input type="checkbox" data-k="${k}" ${s[k] === '1' ? 'checked' : ''}><span class="sw"></span><span class="grow"><b>${title}</b><small>${sub}</small></span>${logos.length ? L(logos) : ''}</label>`;
  $('#view').innerHTML = `<h1>Zenith apps</h1><p class="lead">How Gaming Mode treats your other Zenith apps. To install, update or launch them, use Zenith Hub.</p>
    <div class="zfamily">${[['zenith', 'Zenith'], ['clipper', 'ZenithClipper'], ['tracker', 'Zenith Tracker'], ['hub', 'Zenith Hub']].map(([n, name]) => `<figure><img src="logos/${n}.png" alt="" draggable="false"><figcaption>${name}</figcaption></figure>`).join('')}</div>
    <div class="note">${I(IC.info)}<span>By default the Zenith Tracker and ZenithClipper keep running, so your plays are logged and you can still clip. Other Zenith apps close until you're done gaming.</span></div>
    <div class="card">${t('KeepTracker', 'Keep the Zenith Tracker running', 'Songs you play while gaming still land on your Libra profile.', ['tracker'])}
      ${t('KeepClipper', 'Keep ZenithClipper running', 'So you can save clips of your game.', ['clipper'])}
      ${t('CloseOtherZenithApps', 'Close other Zenith apps', 'Zenith, Zenith Hub and the rest close in Gaming Mode, like any app you didn\'t open. Turn this off to keep them all.', ['zenith', 'hub'])}
      ${t('QuietZenithApps', 'Ask Zenith apps to go quiet', 'Zenith apps that stay open pause heavy background work (library scans, downloads, image caching) until Gaming Mode ends.')}
      ${t('Notifications', 'Tell me when Zenith apps are closed', 'A small notification the first time it happens in a session.')}</div>`;
  $$('[data-k]').forEach((c) => (c.onchange = async () => { s[c.dataset.k] = c.checked ? '1' : '0'; await saveSettings(s); toast('Saved'); }));
}

// ---- Settings ----
function keyName(e) {
  const k = e.key.length === 1 ? e.key.toUpperCase() : /^F\d{1,2}$/.test(e.key) ? e.key : '';
  if (!k) return '';
  const mods = [e.ctrlKey && 'Ctrl', e.altKey && 'Alt', e.shiftKey && 'Shift', e.metaKey && 'Win'].filter(Boolean);
  return mods.length ? [...mods, k].join('+') : '';
}
let stopRec = null;   // the shortcut waiting for keys, if one is
async function set() {
  const here = stay(), s = await readSettings(), on = await invoke('startup_on'); if (!here()) return;
  $('#view').innerHTML = `<h1>Settings</h1><p class="lead">Changes apply straight away.</p>
    <div class="card"><h2>Shortcuts</h2>
      <div class="row"><div class="grow"><b>Switch Gaming Mode on and off</b><small>Works from anywhere, even inside a game.</small></div><button class="key" data-hk="GamingHotkey">${esc(s.GamingHotkey)}</button></div>
      <div class="row"><div class="grow"><b>Open this app</b><small>It opens fast and closes completely, so it uses no memory while you play.</small></div><button class="key" data-hk="AppHotkey">${esc(s.AppHotkey)}</button></div>
      <p class="lead" style="margin:10px 0 0;font-size:12.5px">Click a shortcut, then press the new keys. It needs Ctrl, Alt, Shift or Win plus a letter, number or F-key.</p></div>
    <div class="card"><label class="tog"><input type="checkbox" id="startup" ${on ? 'checked' : ''}><span class="sw"></span><span><b>Start with Windows</b><small>Runs the tray app when you sign in (it needs admin rights to pause services, so Windows asks once).</small></span></label></div>
    <div class="card"><h2>Look</h2>
      <div class="row"><div class="grow"><b>Effects</b><small>Light drops the glass blur and slows the background, for slower graphics. Auto switches by itself if this window runs slowly.</small></div><span class="seg" id="fxseg">${[['auto', 'Auto'], ['full', 'Full'], ['light', 'Light']].map(([k, l]) => `<button class="${fxMode() === k ? 'on' : ''}" data-fx="${k}">${l}</button>`).join('')}</span></div>
      <div class="row"><div class="grow"><b>Crash reports</b><small>If something breaks, send an anonymous report (the error, the version and your specs; never your files) so it gets fixed.</small></div><span class="seg">${[['ask', 'Ask'], ['always', 'Always send'], ['never', 'Never']].map(([k, l]) => `<button class="${repMode() === k ? 'on' : ''}" data-rep="${k}">${l}</button>`).join('')}</span></div></div>
    <div class="card"><h2>About</h2><div class="row"><div class="grow"><b>ZenithOverdrive ${esc(status.version || APPV)}</b><small>The tray app uses about 1 MB of RAM. This window uses none once it's closed.</small></div></div></div>`;
  $$('[data-hk]').forEach((b) => (b.onclick = () => {
    stopRec?.(); b.classList.add('rec'); b.textContent = 'Press keys…';
    const h = async (e) => { e.preventDefault(); e.stopPropagation(); if (e.key === 'Escape') return stopRec();
      const n = keyName(e); if (!n) return; s[b.dataset.hk] = n; stopRec(); await saveSettings(s); toast(`Shortcut set to ${n}`); };
    stopRec = () => { b.textContent = s[b.dataset.hk]; b.classList.remove('rec'); removeEventListener('keydown', h, true); stopRec = null; };
    addEventListener('keydown', h, true);
  }));
  $('#startup').onchange = async (e) => { if (await send(7)) { setTimeout(async () => { e.target.checked = await invoke('startup_on'); }, 1500); toast(e.target.checked ? 'Starts with Windows' : 'Won\'t start with Windows'); } else e.target.checked = !e.target.checked; };
}

document.addEventListener('click', (e) => {
  const f = e.target.closest('[data-fx]'); if (f) { try { localStorage.setItem('od-fx', f.dataset.fx); localStorage.removeItem('od-lowfx'); } catch {} applyFx(); go('set', true); }
  const r = e.target.closest('[data-rep]'); if (r) { try { localStorage.setItem('od-rep', r.dataset.rep); } catch {} syncRep(); go('set', true); }   // a choice low on the page keeps you there
});

const VIEWS = { home, apps, games, svc, zen, set };
T.app.getVersion().then((v) => { APPV = v; }).catch(() => {}).then(refreshStatus).then(() => go('home')); procs();

// ---- Smoothness guard: lighter effects if this window can't hold 40 frames a second, with why and a switch back ----
function fxMode() { try { return localStorage.getItem('od-fx') || 'auto'; } catch { return 'auto'; } }
function applyFx() { let auto = false; try { auto = localStorage.getItem('od-lowfx') === '1'; } catch {} const m = fxMode(); document.body.classList.toggle('lowfx', m === 'light' || (m === 'auto' && auto)); }
applyFx();
function fxNote(text, undo) {
  let n = $('#fxnote'); if (!n) { n = document.createElement('div'); n.id = 'fxnote'; n.className = 'fxnote'; document.body.append(n); }
  n.innerHTML = `<p>${esc(text)}</p><div><button class="btn" data-fxkeep>Keep it</button><button class="btn go" data-fxundo>Switch back</button></div>`; n.classList.add('on');
  n.querySelector('[data-fxundo]').onclick = () => { undo(); n.classList.remove('on'); }; n.querySelector('[data-fxkeep]').onclick = () => n.classList.remove('on');
}
(() => {
  let frames = 0, t0 = 0, bad = 0, checks = 0;
  const tick = (now) => {
    if (fxMode() !== 'auto' || document.body.classList.contains('lowfx')) return;
    if (document.hidden || !document.hasFocus()) { t0 = 0; frames = 0; setTimeout(() => requestAnimationFrame(tick), 2000); return; }
    if (!t0) t0 = now; frames++;
    if (now - t0 >= 3000) {
      const fps = Math.round(frames * 1000 / (now - t0)); frames = 0; t0 = 0; checks++;
      if (fps < 40) bad++; else bad = Math.max(0, bad - 1);
      if (bad >= 2) { try { localStorage.setItem('od-lowfx', '1'); } catch {} applyFx();
        fxNote(`This window was running at about ${fps} frames a second, so it switched to lighter effects (no glass blur). To change it later: Settings > Look > Effects.`, () => { try { localStorage.setItem('od-fx', 'full'); localStorage.removeItem('od-lowfx'); } catch {} applyFx(); }); return; }
      if (checks >= 20) return;
    }
    requestAnimationFrame(tick);
  };
  setTimeout(() => requestAnimationFrame(tick), 3000);
})();

// ---- Crash reports ----
function repMode() { try { return localStorage.getItem('od-rep') || 'ask'; } catch { return 'ask'; } }
function syncRep() { const R = window.ZenithReport; if (!R) return; R.settings.never = repMode() === 'never'; R.settings.always = repMode() === 'always'; }
(async () => {
  const R = window.ZenithReport; if (!R) return;
  R.install({ app: 'ZenithOverdrive', version: await T.app.getVersion().catch(() => ''), noCrashCheck: true, log: async () => (await invoke('read', { name: 'status.json' }).catch(() => '')).slice(0, 3000) });
  syncRep();
  for (const [f, label] of [['crash-core.json', 'The tray app'], ['crash-ui.json', 'This window']]) {
    const t = await invoke('read', { name: f }).catch(() => ''); if (!t || !t.trim()) continue;
    await invoke('write', { name: f, text: '' }).catch(() => {});
    let c = {}; try { c = JSON.parse(t); } catch {}
    const msg = c.code ? `${label} crashed (${c.code} in ${c.module}+${c.offset})` : `${label} crashed: ${c.message || 'unknown'}`;
    setTimeout(() => R.report(Object.assign(new Error(msg), { stack: c.stack || `${msg}\n    gaming mode: ${c.gaming ? 'on' : 'off'}, version ${c.version || ''}` }), { kind: 'crash', message: msg, extra: c }), 1500);
  }
})();
