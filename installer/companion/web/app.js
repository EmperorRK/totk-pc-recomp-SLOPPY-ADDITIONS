// The companion window's frame: the token, API calls, the page list, the event stream and the window placement.
// Each page-*.js registers itself with Companion.page(name, {title, order, render}); render(el, ctx) fills #page.
'use strict';
const Companion = (() => {
  const params = new URLSearchParams(location.search);
  if (params.get('t')) {
    sessionStorage.setItem('companion-token', params.get('t'));
    history.replaceState(null, '', location.pathname + (params.get('static') ? '?static=1' : '') + location.hash);   // the token leaves the address
  }
  const token = sessionStorage.getItem('companion-token') || '';
  const pages = {};
  let current = null;
  let renderSeq = 0;
  let theme = null;   // the theme.css text the window shows

  async function api(method, path, body) {
    const init = { method, headers: { 'X-Companion-Token': token } };
    if (body !== undefined) {
      init.headers['Content-Type'] = 'application/json';
      init.body = JSON.stringify(body);
    }
    const r = await fetch(path, init);
    let data = null;
    try { data = await r.json(); } catch (e) { data = null; }
    if (!r.ok) throw new Error((data && data.error) || `HTTP ${r.status}`);
    return data;
  }
  const get = path => api('GET', path);
  const post = (path, body) => api('POST', path, body === undefined ? {} : body);
  // A path from the picker window, or typed in when no window can open (the companion says why: a Linux desktop
  // without zenity, kdialog, Tk or a display). Null when cancelled. what names the file or folder in the question.
  async function pickPath(kind, what) {
    const r = await post('/api/pick', { kind });
    if (!r.error) return r.path;
    const typed = window.prompt(r.error + ' Type or paste the path of ' + what + ' instead:');
    return typed && typed.trim() ? typed.trim() : null;
  }
  const withToken = path => path + (path.includes('?') ? '&' : '?') + 't=' + encodeURIComponent(token);

  function h(tag, attrs, ...kids) {
    const el = document.createElement(tag);
    for (const [k, v] of Object.entries(attrs || {})) {
      if (v === null || v === undefined || v === false) continue;
      if (k.startsWith('on')) el.addEventListener(k.slice(2), v);
      else if (k === 'class') el.className = v;
      else el.setAttribute(k, v === true ? '' : v);
    }
    for (const kid of kids.flat()) {
      if (kid === null || kid === undefined || kid === false) continue;
      el.append(kid instanceof Node ? kid : document.createTextNode(String(kid)));
    }
    return el;
  }

  // A page registered with hidden: true is left out of the list until setHidden(name, false) (the ZGW wiki tab,
  // which appears once its copy exists); its address still opens it.
  function setHidden(name, hidden) {
    if (pages[name]) { pages[name].hidden = hidden; drawNav(); }
  }

  function page(name, def) {
    pages[name] = def;
    drawNav();
    // The initial route is rendered on DOMContentLoaded once all page scripts have registered.
  }

  function drawNav() {
    const list = document.getElementById('nav-list');
    list.replaceChildren(...Object.entries(pages)
      .filter(([name, def]) => !def.hidden || name === current)
      .sort((a, b) => (a[1].order || 99) - (b[1].order || 99))
      .map(([name, def]) => h('li', { class: name === 'report' ? 'last' : null },
        h('a', { href: '#/' + name, class: name === current ? 'active' : null, 'aria-current': name === current ? 'page' : null }, def.title))));
  }

  async function show() {
    const name = (location.hash.slice(2) || 'home').split('?')[0];
    const def = pages[name] || pages.home;
    if (!def) return;
    current = pages[name] ? name : 'home';
    drawNav();
    const el = document.getElementById('page');
    const seq = ++renderSeq;
    const slow = setTimeout(() => el.replaceChildren(h('p', { class: 'dim' }, 'Loading…')), 250);   // most pages are there before it would show
    try {
      const frag = await def.render({ api, get, post, h, withToken, stale: () => seq !== renderSeq });
      if (seq === renderSeq) el.replaceChildren(frag);   // a late answer for a page the player left is dropped
    } catch (e) {
      if (seq === renderSeq) el.replaceChildren(h('div', null, h('p', { class: 'bad' }, 'This page could not load: ' + e.message), h('button', { onclick: show }, 'Try again')));
    } finally { clearTimeout(slow); }
    el.focus();
  }

  async function drawStatus() {
    try {
      const info = await get('/api/info');
      // The player picked another menu theme in the game: load its colours.
      if (theme && theme !== info.theme) document.getElementById('theme').href = 'theme.css?' + Date.now();
      theme = info.theme;
      document.getElementById('nav-foot').textContent = info.label ? 'Version ' + info.label : '';
    } catch (e) { /* the page shows its own error */ }
  }

  function events() {
    const es = new EventSource(withToken('/api/events'));
    es.addEventListener('hello', () => { document.getElementById('offline').hidden = true; });
    es.addEventListener('show', ev => {
      const want = '#/' + JSON.parse(ev.data).page;
      if (location.hash !== want) location.hash = want; else show();
      window.focus();
    });
    es.addEventListener('status', () => drawStatus());
    es.addEventListener('zgwwiki', ev => window.dispatchEvent(new CustomEvent('companion:zgwwiki', { detail: JSON.parse(ev.data) })));
    es.onerror = () => { document.getElementById('offline').hidden = es.readyState !== EventSource.CLOSED; };
    return es;
  }

  // Window placement: the browser has no move event, so the rect is compared every second and sent when it settled.
  let lastRect = '', sentRect = '', settleTimer = null;
  function watchPlacement() {
    setInterval(() => {
      const r = { x: window.screenX, y: window.screenY, w: window.outerWidth, h: window.outerHeight };
      const key = JSON.stringify(r);
      if (key === lastRect) return;
      lastRect = key;
      clearTimeout(settleTimer);
      settleTimer = setTimeout(() => {
        if (key !== sentRect) post('/api/window', r).then(() => { sentRect = key; }, () => {});
      }, 800);
    }, 1000);
  }

  window.addEventListener('hashchange', show);
  window.addEventListener('focus', () => drawStatus());
  window.addEventListener('DOMContentLoaded', () => {
    if (!params.get('static')) {   // static=1: no event stream and no placement (headless screenshots in tests)
      events();
      watchPlacement();
    }
    drawStatus();
    if (!location.hash) location.hash = '#/home'; else show();
  });
  // Waits for a job of the companion and shows its progress in line. Its result, or its error thrown.
  async function job(id, line) {
    for (;;) {
      const j = await get('/api/jobs?id=' + id);
      if (j.state === 'failed') throw new Error(j.error);
      if (j.state !== 'running') return j.result;
      line.textContent = j.label + (j.total ? ` ${Math.floor(100 * j.done / j.total)} %` : '…');
      await new Promise(r => setTimeout(r, 400));
    }
  }

  return { page, job, setHidden, api, get, post, pickPath, h, withToken, refreshStatus: drawStatus };
})();
