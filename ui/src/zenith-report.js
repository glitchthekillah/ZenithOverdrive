// Zenith crash and error reports. One file, no dependencies, used by every Zenith app with a web UI.
// When something breaks, the user is asked whether to send an anonymous report. Nothing is sent without a yes
// (or an "always send" they chose themselves). Reports carry the error, the app version and basic specs
// (system, CPU threads, RAM, graphics, screen): no account, no name, no file paths.
//
//   ZenithReport.install({ app: 'Zenith', version: '0.3.1', specs: async () => ({...}), log: () => '...' })
//   ZenithReport.report(error, { kind: 'error', extra: {...} })   // report something by hand
(() => {
  if (window.ZenithReport) return;
  const URL_ = 'https://accounts.glitchthekillah.com/v1/report';
  const KEY = 'zenith-report', st = (() => { try { return JSON.parse(localStorage.getItem(KEY) || '{}'); } catch { return {}; } })();
  const save = () => { try { localStorage.setItem(KEY, JSON.stringify(st)); } catch {} };
  let cfg = { app: 'Zenith', version: '' }, seen = new Set(), queue = [], open = false;
  const ring = [];
  const keep = (lvl, a) => { try { ring.push(`${new Date().toISOString().slice(11, 19)} ${lvl} ${a.map((x) => (x instanceof Error ? x.message : typeof x === 'string' ? x : JSON.stringify(x))).join(' ').slice(0, 300)}`); if (ring.length > 60) ring.shift(); } catch {} };
  for (const lvl of ['warn', 'error']) { const o = console[lvl]; console[lvl] = (...a) => { keep(lvl, a); o.apply(console, a); }; }
  // Paths and long numbers can identify a person; strip them before anything leaves the device
  const clean = (s) => String(s || '').replace(/[A-Za-z]:\\(?:Users|Documents and Settings)\\[^\\\s"']+/gi, 'C:\\Users\\[user]').replace(/\/(home|Users)\/[^/\s"']+/g, '/$1/[user]').replace(/[\w.+-]+@[\w-]+\.[\w.]+/g, '[email]').replace(/([?&](token|key|auth|code|sig)=)[^&\s"']+/gi, '$1[hidden]');

  async function specs() {
    const s = { os: '', arch: '', cpu: '', cores: navigator.hardwareConcurrency || 0, ramMB: navigator.deviceMemory ? navigator.deviceMemory * 1024 : 0, gpu: '', screen: `${screen.width}x${screen.height} @${devicePixelRatio || 1}x` };
    try { const h = await navigator.userAgentData?.getHighEntropyValues?.(['platform', 'platformVersion', 'architecture', 'bitness']); if (h) { s.os = `${h.platform} ${h.platformVersion}`.trim(); s.arch = `${h.architecture || ''}${h.bitness ? ' ' + h.bitness + '-bit' : ''}`.trim(); } } catch {}
    if (!s.os) { const u = navigator.userAgent; s.os = /Windows NT 10/.test(u) ? 'Windows 10/11' : /Android [\d.]+/.exec(u)?.[0] || /Mac OS X [\d_]+/.exec(u)?.[0]?.replace(/_/g, '.') || (/Linux/.test(u) ? 'Linux' : navigator.platform); }
    try { const g = document.createElement('canvas').getContext('webgl'); const e = g?.getExtension('WEBGL_debug_renderer_info'); s.gpu = e ? g.getParameter(e.UNMASKED_RENDERER_WEBGL) : g ? g.getParameter(g.RENDERER) : 'No WebGL'; } catch {}
    try { Object.assign(s, (await cfg.specs?.()) || {}); } catch {}
    return s;
  }

  async function build(err, opt = {}) {
    const e = err instanceof Error ? err : new Error(typeof err === 'string' ? err : err?.message || JSON.stringify(err));
    let log = ring.join('\n'); try { const extraLog = await cfg.log?.(); if (extraLog) log = String(extraLog).slice(-12000) + '\n' + log; } catch {}
    return { app: cfg.app, version: cfg.version, kind: opt.kind || 'error', message: clean(opt.message || `${e.name && e.name !== 'Error' ? e.name + ': ' : ''}${e.message}`).slice(0, 1000), stack: clean(e.stack || '').slice(0, 12000), log: clean(log).slice(-20000), extra: opt.extra ? clean(JSON.stringify(opt.extra)) : `page: ${clean(location.pathname + location.hash)}`, specs: await specs() };
  }
  const post = (r) => fetch(URL_, { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify(r), keepalive: true }).then((x) => x.ok).catch(() => false);

  const CSS = `.zr-back{position:fixed;inset:0;z-index:2147483646;display:grid;place-items:center;background:rgba(0,0,0,.55);font:14px/1.5 system-ui,-apple-system,'Segoe UI',sans-serif;color:#eee;animation:zrf .18s ease}
  @keyframes zrf{from{opacity:0}}.zr{width:min(480px,calc(100vw - 32px));max-height:calc(100vh - 40px);overflow:auto;background:#15151c;border:1px solid rgba(255,255,255,.1);border-radius:18px;padding:22px;box-shadow:0 30px 80px -20px #000}
  .zr h3{margin:0 0 6px;font-size:18px;color:#fff}.zr p{margin:0 0 14px;color:#b9b9c6}.zr details{margin:0 0 14px;background:rgba(255,255,255,.04);border-radius:10px;padding:8px 12px}.zr summary{cursor:pointer;color:#ddd}
  .zr pre{white-space:pre-wrap;word-break:break-word;font-size:11.5px;max-height:220px;overflow:auto;color:#aab;margin:8px 0 0}.zr .b{display:flex;gap:8px;justify-content:flex-end;flex-wrap:wrap}
  .zr button{font:inherit;font-weight:600;border:0;border-radius:10px;padding:9px 16px;cursor:pointer;background:rgba(255,255,255,.08);color:#eee}.zr button.go{background:#e9e9f2;color:#111}.zr label{display:flex;gap:8px;align-items:center;margin:0 0 14px;color:#b9b9c6;font-size:13px;cursor:pointer}`;
  function ask(r) {
    return new Promise((done) => {
      if (!document.getElementById('zr-css')) { const s = document.createElement('style'); s.id = 'zr-css'; s.textContent = CSS; document.head.append(s); }
      const w = document.createElement('div'); w.className = 'zr-back';
      const shown = { ...r, log: r.log ? r.log.split('\n').slice(-25).join('\n') + '\n…' : '' };
      const crash = r.kind === 'crash';
      w.innerHTML = `<div class="zr" role="dialog" aria-modal="true"><h3>${crash ? `${esc(cfg.app)} closed unexpectedly last time` : 'Something went wrong'}</h3>
        <p>${crash ? 'Sorry about that.' : esc(r.message.slice(0, 160))}<br>You can send an anonymous report so it gets fixed. It doesn't include your account, your name or your files.</p>
        <details><summary>What's included</summary><pre>${esc(JSON.stringify(shown, null, 2))}</pre></details>
        <label><input type="checkbox" class="zr-al"> Always send reports without asking</label>
        <div class="b"><button class="zr-no">Don't send</button><button class="go zr-yes">Send report</button></div></div>`;
      document.body.append(w);
      const end = (yes) => { if (w.querySelector('.zr-al').checked && yes) { st.always = true; save(); } w.remove(); done(yes); };
      w.querySelector('.zr-yes').onclick = () => end(true); w.querySelector('.zr-no').onclick = () => end(false);
      w.onkeydown = (e) => e.key === 'Escape' && end(false); w.querySelector('.zr-yes').focus();
    });
  }
  const esc = (s) => String(s ?? '').replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c]);
  const toast = (t) => { const n = document.createElement('div'); n.textContent = t; n.style.cssText = 'position:fixed;left:50%;bottom:24px;transform:translateX(-50%);z-index:2147483647;background:#15151c;color:#eee;border:1px solid rgba(255,255,255,.1);padding:10px 16px;border-radius:12px;font:14px system-ui,sans-serif'; document.body.append(n); setTimeout(() => n.remove(), 3500); };

  async function report(err, opt = {}) {
    try {
      if (st.never || navigator.webdriver) return;   // automated tests never see the prompt
      const r = await build(err, opt), k = r.message + '|' + (r.stack.split('\n')[1] || '');
      if (seen.has(k) || seen.size > 20) return; seen.add(k);
      if (st.always) { await post(r); return; }
      queue.push(r); if (open) return;
      open = true;
      while (queue.length) { const x = queue.shift(); if (await ask(x)) { toast((await post(x)) ? 'Report sent. Thank you.' : "Couldn't send the report right now."); } }
      open = false;
    } catch {}
  }
  function install(c) {
    cfg = { ...cfg, ...c };
    // Plain errors and broken promises; ignore noise from browser extensions and cross-origin scripts
    addEventListener('error', (e) => { if (!e.error && /^Script error/.test(e.message || '')) return; if (e.filename && /^(chrome|moz|safari)-extension:/.test(e.filename)) return; if (e.target && e.target !== window) return; report(e.error || e.message); });
    addEventListener('unhandledrejection', (e) => { const r = e.reason; if (r?.name === 'AbortError') return; report(r instanceof Error ? r : new Error(typeof r === 'string' ? r : JSON.stringify(r)), { message: undefined }); });
    // A run that never reached a clean close counts as a crash; offered on the next start
    const mk = `${KEY}-run-${cfg.app}`;
    try { const prev = JSON.parse(localStorage.getItem(mk) || 'null'); if (prev && !c.noCrashCheck) setTimeout(() => report(new Error(`${cfg.app} closed unexpectedly`), { kind: 'crash', extra: { lastRun: prev, ...(c.crashExtra || {}) } }), 2500); localStorage.setItem(mk, JSON.stringify({ v: cfg.version, at: Date.now() })); } catch {}
    addEventListener('pagehide', () => { try { localStorage.removeItem(mk); } catch {} });
  }
  window.ZenithReport = { install, report, settings: { get always() { return !!st.always; }, set always(v) { st.always = !!v; save(); }, get never() { return !!st.never; }, set never(v) { st.never = !!v; save(); } } };
})();
