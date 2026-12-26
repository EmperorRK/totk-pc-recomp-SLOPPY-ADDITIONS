// The Setup window (installer/core/window.py). The server holds the state; this draws it and sends what the player does.
'use strict';
const token = new URLSearchParams(location.search).get('t') || '';
const page = document.getElementById('page');
let events = null, text = {}, view = null, typing = null, log = null, note = '', opening = false, stopping = false, drawn = '';

async function call(path, body) {
  const options = { headers: { 'X-Companion-Token': token } };
  if (body) { options.method = 'POST'; options.headers['Content-Type'] = 'application/json'; options.body = JSON.stringify(body); }
  const answer = await fetch('/api/setup' + path, options);
  return answer.json();
}

const say = (key, more = {}) => String(text[key] ?? key).replace(/\{(\w+)\}/g, (_, name) => more[name] ?? '');

// el('p', 'dim', child...) ; a child is a node or a text, never HTML
function el(name, look, ...children) {
  const node = document.createElement(name);
  if (look) node.className = look;
  node.append(...children.filter(c => c !== null && c !== undefined));
  return node;
}

function button(look, label, act, name) {
  const b = el('button', look, say(label));
  b.type = 'button';
  b.dataset.id = name || label;
  if (name) b.setAttribute('aria-label', `${say(label)}: ${say(name)}`);
  b.onclick = act;
  return b;
}

const act = (what, more) => call('/do', { what, ...more }).then(show);

function row(label, value, control, look) {
  return el('div', '', el('dt', look, say(label)), el('dd', '', ...[].concat(value)), control ? el('dd', '', control) : null);
}

function head(title, words, buttons, dim = true) {
  const top = el('div', 'top');
  if (view.cover && view.page !== 'bad' && view.page !== 'start') {
    const image = el('img');
    image.src = '/api/setup/cover?t=' + encodeURIComponent(token);
    image.alt = say('cover');
    top.append(image);
  }
  top.append(el('div', '', el('h1', '', title), el('p', dim ? 'dim' : '', words), buttons.length ? el('div', 'act', ...buttons) : null));
  return top;
}

async function pick(what) {
  if (opening) return;
  opening = true; note = ''; draw();
  const answer = await call('/pick', { what, title: say({ dest: 'dest', folder: 'choose_folder', firmware: 'choose_firmware' }[what] || 'choose_files') });
  opening = false;
  if (answer.none) { typing = what; note = say('no_picker'); }
  draw();
}

function pathForm() {
  const form = el('form'), field = el('input'), label = el('label', '', note || say('type_path'));
  field.id = label.htmlFor = 'path';
  field.value = typing === 'dest' ? view.dest : '';
  const use = el('button', '', say('use'));
  use.dataset.id = 'use';
  form.append(label, field, use);
  form.onsubmit = async event => {
    event.preventDefault();
    const answer = await call('/path', { what: typing, path: field.value });
    if (answer.missing) { label.textContent = say('path_missing'); label.className = 'warn'; field.focus(); return; }
    typing = null; note = ''; draw();
  };
  return form;
}

function choice(name, options, value) {
  const select = el('select');
  select.dataset.id = name;
  select.setAttribute('aria-label', say(name));
  for (const [key, label] of options) { const o = el('option', '', label); o.value = key; o.selected = key === value; select.append(o); }
  select.onchange = () => act('choose', { [name]: select.value });
  return select;
}

function extra([name, on]) {
  const box = el('input');
  box.type = 'checkbox';
  box.checked = on;
  box.dataset.id = 'extra_' + name;
  box.onchange = () => act('choose', { extras: { [name]: box.checked } });
  return el('label', 'tick', box, say('extra_' + name));
}

const rebuildWords = {
  mods: () => [say('mods_head'), say(view.starts ? 'mods_text' : 'mods_text_only')],
  update: () => [say('update_head'), say('update_text')],
};

const pages = {
  start: () => [
    head(say('start_head'), view.busy ? say('looking') : say('start_text'),
      [button('main', 'choose_folder', () => pick('folder')), button('link', 'choose_files', () => pick('files'))]),
    typing ? pathForm() : null,
    el('dl', '', row('base', say('base_what')), row('update', say('update_what')), row('keys', say('keys_what')))],

  files: () => [
    head(say('files_head', { version: view.version }), view.busy ? say('looking') : say('files_text'),
      [['missing', 'wrong'].includes(view.fonts) ? button('main', 'choose_firmware', () => pick('firmware')) : button('main', 'install', () => act('install'))]),
    typing ? pathForm() : null,
    el('dl', '',
      row('files', view.places.join('\n'), button('link', 'change', () => act('start'), 'files')),
      view.versions.length > 1 ? row('version', choice('version', view.versions.map(v => [v, v]), view.version)) : null,
      row('dest', view.dest, button('link', 'change', () => pick('dest'), 'dest')),
      row('language', choice('language', Object.entries(view.languages), view.language)),
      ['missing', 'wrong'].includes(view.fonts) ? row('fonts', say('fonts_' + view.fonts), null, 'warn')
        : view.fonts === 'firmware' ? row('fonts', view.firmware, button('link', 'change', () => pick('firmware'), 'fonts')) : null,
      row('extras', Object.entries(view.extras).map(extra)))],

  work: () => {
    const stop = button('', stopping ? 'stopping' : 'stop', () => { stopping = true; draw(); act('stop'); });
    stop.disabled = stopping;
    return [head(...(view.rebuild ? rebuildWords[view.rebuild]() : [say('work_head'), say('work_text')]), [stop, logButton()]),
      el('dl', 'steps', ...view.parts.map(part)), logBox()];
  },

  bad: () => {
    const { reason, file, detail, at_work } = view.problem || { reason: 'unexpected' };
    const [title, words] = text['bad_' + reason] || text.bad_unexpected;
    if (view.rebuild) return [head(title, words, [button('main', 'again', () => act('install')),
      view.playable ? button('', 'play_before', () => act('play')) : null, logButton()].filter(Boolean), false),
      el('dl', '', file ? row('file', file, null, 'warn') : null, detail ? row('detail', detail) : null), logBox()];
    const fromFiles = !at_work;      // before the work the files are the trouble, later mostly the PC
    const fromPlace = ['little_room', 'disk_full', 'folder_refused', 'folder_busy'].includes(reason);
    return [head(title, words, fromFiles
      ? [button('main', 'choose_other', () => pick('files')), button('', 'choose_folder', () => pick('folder')), button('', 'again', () => act('again'))]
      : [...(fromPlace ? [button('main', 'choose_place', () => act('files').then(() => pick('dest')))] : []),
        button(fromPlace ? '' : 'main', 'again', () => act('files').then(() => act('install'))), button('', 'back', () => act('files')), logButton()], false),
    typing ? pathForm() : null,
    el('dl', '',
      file ? row('file', file, null, 'warn') : null,
      detail ? row('detail', detail) : null,
      ...(fromFiles ? ['base', 'update', 'keys'].map(k => row(k, view.files[k] ? say('good') : say('missing'))) : [])), logBox()];
  },

  left: () => [head(say('left_head'), say('left_text'), [])],

  done: () => [
    head(say('done_head'), say('done_text'), [button('main', 'play', () => act('play'))]),
    el('dl', '', row('folder', [view.dest, el('br'), el('span', 'dim', say('own_use'))], button('link', 'open', () => act('open'), 'folder')),
      ...view.warnings.map(w => row('part_' + w.name, (text['bad_' + w.reason] || text.bad_unexpected)[0], button('link', 'again', () => act('install'), 'part_' + w.name), 'warn')))],
};

function part(p) {
  let words = say(p.state), share = null;
  if (p.state === 'working' && p.all) {
    const size = n => p.unit === 'bytes' ? (n / 1e9).toLocaleString(text.lang, { minimumFractionDigits: 1, maximumFractionDigits: 1 }) : Math.round(n);
    words = say('of', { now: size(p.now), all: size(p.all), unit: say('unit_' + p.unit) });
    share = 100 * p.now / p.all;
  }
  const line = el('div', p.state, el('dt', '', say('part_' + p.name)), el('dd', '', words));
  if (share !== null) {
    const bar = el('div', 'bar'), fill = el('i');
    bar.setAttribute('role', 'progressbar');
    bar.setAttribute('aria-label', say('part_' + p.name));
    bar.setAttribute('aria-valuenow', Math.round(share));
    fill.style.width = share + '%';
    bar.append(fill);
    line.append(bar);
  }
  return line;
}

function logButton() {
  const b = button('', log === null ? 'show_log' : 'hide_log', async () => { log = log === null ? (await call('/log')).text : null; draw(); }, null);
  b.dataset.id = 'log';
  return b;
}

const logBox = () => log === null ? null : el('pre', '', log || say('log_empty'));

function draw() {
  if (!view) return;
  if (drawn !== view.page) { typing = null; log = null; stopping = false; }
  const at = document.activeElement?.dataset?.id, typed = document.getElementById('path')?.value;
  const scroll = page.querySelector('pre')?.scrollTop;
  page.replaceChildren(...pages[view.page]().filter(Boolean));
  if (view.busy || opening) for (const b of page.querySelectorAll('button, select, input')) b.disabled = true;
  const field = document.getElementById('path');
  if (field && typed !== undefined) { field.value = typed; if (!at) field.focus(); } else if (field) field.focus();
  if (scroll) page.querySelector('pre').scrollTop = scroll;
  if (drawn !== view.page) {
    if (drawn) page.focus();
    drawn = view.page;
    document.getElementById('say').textContent = page.querySelector('h1').textContent;
  } else if (at) page.querySelector(`[data-id="${at}"]`)?.focus();     // drawing again must not lose the keyboard's place
}

function show(next) {
  if (!next || !next.page) return;
  view = next;
  if (view.page === 'left') { events.close(); draw(); window.close(); return; }
  const steps = view.page === 'work' && drawn === 'work' && page.querySelector('.steps');
  // Progress comes several times a second: only the list changes, or a click on Stop could fall between two buttons
  if (steps) steps.replaceChildren(...view.parts.map(part));
  else draw();
}

function listen() {
  events = new EventSource('/api/events?t=' + encodeURIComponent(token));
  let lost = 0;
  events.addEventListener('hello', () => { lost = 0; call('').then(show); });
  events.addEventListener('setup', event => show(JSON.parse(event.data)));
  events.onerror = () => {
    if (++lost < 3) return;
    events.close();
    page.replaceChildren(el('p', '', say('gone')));
  };
}

(async () => {
  text = await call('/text?lang=' + encodeURIComponent(navigator.language));
  document.documentElement.lang = text.lang;
  document.title = say('title');
  listen();
})();
