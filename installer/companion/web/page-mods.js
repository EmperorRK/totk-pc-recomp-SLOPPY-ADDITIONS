// Mods: the installed mods in the game's order with their switches, install from a file, GameBanana and Nexus Mods.
// Order and switches change here first and are written by one button; the game reads them at its next start.
'use strict';
(() => {
  const fmtSize = n => n >= 1 << 30 ? (n / (1 << 30)).toFixed(1) + ' GB' : n >= 1 << 20 ? (n / (1 << 20)).toFixed(1) + ' MB' : Math.max(1, Math.round(n / 1024)) + ' KB';
  const PART = { romfs: 'files', exefs: 'patches', code: 'code', cheats: 'cheats', tkcl: 'TKMM archive' };
  let tab = 'installed';
  let staged = null;     // the last unpacked package, shown on the Installed tab until installed or dismissed
  let gb = { page: 1, sort: 'default', q: '', list: [], open: null };

  async function wait(get, id, line) {
    for (;;) {
      const j = await get('/api/jobs?id=' + id);
      if (j.state === 'running') {
        line.textContent = j.label + (j.total ? ` ${Math.floor(100 * j.done / j.total)} %` : '…');
        await new Promise(r => setTimeout(r, 400));
        continue;
      }
      if (j.state === 'failed') throw new Error(j.error);
      return j.result;
    }
  }

  function installedTab(c, m, redraw) {
    const { h, post, get } = c;
    const msg = h('p', null);
    const say = (cls, text) => msg.replaceChildren(h('span', { class: cls }, text));
    const busy = m.running;
    const rows = m.mods.map(x => ({ ...x }));
    const save = h('button', { class: 'primary', disabled: true, onclick: async () => {
      try {
        await post('/api/mods/state', { order: rows.map(r => r.name), disabled: rows.filter(r => !r.enabled).map(r => r.name) });
        say('ok', 'Saved. The game uses the new order and switches at its next start.');
        save.disabled = true;
      } catch (e) { say('bad', e.message); }
    } }, 'Save order and switches');
    const body = h('tbody', null);
    const dirty = () => { save.disabled = busy; };
    function draw() {
      body.replaceChildren(...rows.map((r, i) => h('tr', null,
        h('td', { class: 'dim' }, String(i + 1)),
        h('td', null,
          h('button', { class: 'small', disabled: i === 0, title: 'Up: wins over the mods below it', onclick: () => { [rows[i - 1], rows[i]] = [rows[i], rows[i - 1]]; draw(); dirty(); } }, '↑'),
          h('button', { class: 'small', disabled: i === rows.length - 1, title: 'Down', onclick: () => { [rows[i + 1], rows[i]] = [rows[i], rows[i + 1]]; draw(); dirty(); } }, '↓')),
        h('td', null, h('input', { type: 'checkbox', checked: r.enabled, 'aria-label': 'On', onchange: e => { r.enabled = e.target.checked; dirty(); } })),
        h('td', null, h('span', { class: r.bad_name ? 'bad' : null }, r.name)),
        h('td', null, r.parts.length ? r.parts.map(p => h('span', { class: 'pill' }, PART[p] || p)) : h('span', { class: 'dim' }, 'empty')),
        h('td', { class: 'dim' }, r.last ? r.last.verdict : 'not seen by the game yet'),
        h('td', null,
          r.archive ? h('button', { class: 'small', onclick: () => optionsPanel(c, m, r.name, panel, redraw) }, 'Options…') : null,
          r.project ? h('button', { class: 'small', disabled: busy, title: 'Pack this TKMM project into a .tkcl archive so its options can be chosen and merged',
            onclick: async () => {
              const line = h('span', { class: 'dim' }, 'Packing ' + r.name + '…');
              msg.replaceChildren(line);
              try {
                const { job } = await post('/api/mods/pack', { name: r.name });
                const res = await wait(get, job, line);
                say('ok', `Packed into ${res.name}; the folder went to mods-removed.`);
                setTimeout(redraw, 1200);
              } catch (e) { say('bad', e.message); }
            } }, 'Pack with options') : null,
          h('button', { class: 'small', disabled: busy, onclick: async () => {
          if (!confirm(`Remove ${r.name}? It is moved to mods-removed beside the mods folder, where you can put it back.`)) return;
          try { await post('/api/mods/remove', { name: r.name }); redraw(); } catch (e) { say('bad', e.message); }
        } }, 'Remove')))));
    }
    const panel = h('div', null);
    draw();

    async function stageFile() {
      const path = await Companion.pickPath('mod', 'the mod archive');
      if (!path) return;
      const line = h('p', { class: 'dim' }, 'Unpacking…');
      msg.replaceChildren(line);
      try {
        const { job } = await post('/api/mods/stage', { path });
        staged = await wait(get, job, line);
        msg.replaceChildren();
        redraw();
      } catch (e) { say('bad', e.message); }
    }

    return h('div', null,
      h('div', { class: 'card grid2' },
        h('span', { class: 'dim' }, 'Mods folder'), h('span', { class: 'mono' }, m.dir),
        h('span', { class: 'dim' }, 'Game'), h('span', null, m.game || 'version unknown'),
        h('span', { class: 'dim' }, 'Status'), busy ? h('span', { class: 'pill warn' }, 'The game is running: only options can be changed until you close it')
          : h('span', { class: 'pill ok' }, 'The game is closed')),
      h('div', { class: 'row' },
        h('button', { onclick: stageFile }, 'Install from a file…'),   // unpacks into staging; Install itself waits
        h('button', { onclick: () => post('/api/mods/open-folder') }, 'Open the mods folder'),
        save),
      h('p', { class: 'dim' }, 'A mod higher in the list wins whatever two mods both change. ' +
        (m.unpack_7z ? 'Files: .zip, .7z, .rar or a TKMM .tkcl.' : 'Files: .zip or a TKMM .tkcl (.7z and .rar need tar.exe or bsdtar).')),
      msg,
      staged ? stagedCard(c, m, redraw) : null,
      panel,
      rows.length ? h('table', null, h('thead', null, h('tr', null, ['#', 'Order', 'On', 'Mod', 'Holds', 'At the last start', ''].map(t => h('th', null, t)))), body)
        : h('p', { class: 'dim' }, m.exists ? 'No mods installed.' : 'There is no mods folder yet; installing a mod makes it.'),
      m.removed.length ? h('details', { class: 'card' }, h('summary', null, `Removed mods (${m.removed.length})`),
        m.removed.map(n => h('div', { class: 'row' }, h('span', null, n), h('button', { class: 'small', disabled: busy, onclick: async () => {
          try { await post('/api/mods/putback', { name: n }); redraw(); } catch (e) { say('bad', e.message); }
        } }, 'Put back')))) : null);
  }

  // A TKMM archive's options, as F1 › Mods shows them: a single-choice group takes one, a required group at least one.
  // Saved in totk.ini [mods] mods_options; the setup merges the archive again with them at the next start.
  async function optionsPanel(c, m, name, panel, redraw, saved) {
    const { h, get, post } = c;
    if (!saved) panel.replaceChildren(h('p', { class: 'dim' }, 'Reading the options of ' + name + '…'));
    let o = saved;
    try { o = o || await get('/api/mods/options?name=' + encodeURIComponent(name)); }
    catch (e) { panel.replaceChildren(h('p', { class: 'bad' }, e.message)); return; }
    const chosen = new Set(o.chosen);
    // The game may have been closed or started since the page was drawn, so this names both cases.
    const note = !saved ? h('p', { class: 'dim', role: 'status' }, o.custom ? 'Your own choice.' : "The author's defaults.")
      : o.rebuild ? h('p', { class: 'ok', role: 'status' }, `Saved. The setup merges ${name} with these options at the next start. If the game is running, close it and start it again.`)
      : h('p', { class: 'warn', role: 'status' }, 'Saved, but mods_rebuild = off in totk.ini stops the setup from merging mods. Remove that line to use these options.');
    const groups = o.groups.map((g, gi) => {
      const single = g.type.startsWith('Single'), required = g.type.endsWith('Required');
      return h('fieldset', { class: 'card' },
        h('legend', null, g.name + (required ? ' (required)' : '') + (single ? ' · one of' : ' · any of')),
        g.description ? h('p', { class: 'dim' }, g.description) : null,
        g.options.map(opt => h('label', { class: 'row', title: opt.description || '' },
          h('input', { type: single ? 'radio' : 'checkbox', name: 'g' + gi, checked: chosen.has(opt.id),
            onchange: e => {
              if (single) g.options.forEach(x => chosen.delete(x.id));
              if (e.target.checked) chosen.add(opt.id); else chosen.delete(opt.id);
            } }),
          h('span', null, opt.name + (opt.default ? ' (default)' : '')),
          opt.description ? h('span', { class: 'dim' }, ' — ' + opt.description) : null)));
    });
    const store = async value => {
      try {
        const r = await post('/api/mods/options', { name, chosen: value });
        optionsPanel(c, m, name, panel, redraw, r);
      } catch (e) { note.className = 'bad'; note.textContent = e.message; }
    };
    panel.replaceChildren(h('div', { class: 'card' },
      h('h3', null, (o.title || name) + (o.version ? ' ' + o.version : '') + ' · Options'),
      o.groups.length ? groups : h('p', { class: 'dim' }, 'This archive has no options.'),
      note,
      h('div', { class: 'row' },
        o.groups.length ? h('button', { class: 'primary', onclick: () => store([...chosen]) }, 'Save options') : null,
        o.groups.length && o.custom ? h('button', { onclick: () => store(null) }, "Use the author's defaults") : null,
        h('button', { onclick: () => panel.replaceChildren() }, 'Close'))));
  }

  function stagedCard(c, m, redraw) {
    const { h, post } = c;
    const msg = h('p', null);
    const close = async () => { await post('/api/mods/discard', { stage: staged.stage }); staged = null; redraw(); };
    const cands = staged.candidates;
    return h('div', { class: 'card' },
      h('p', null, h('b', null, cands.length ? 'Found in the package:' : 'Nothing the game can use was found in this package.')),
      cands.length > 1 ? h('p', { class: 'dim' }, 'The package holds more than one mod or option. Install each one you want: they become mods of their own, and the Mods list order decides which wins where two change the same file.') : null,
      cands.map((x, i) => {
        staged.done = staged.done || [];
        if (staged.done.includes(i)) return h('div', { class: 'card' }, h('span', { class: 'pill ok' }, 'installed'), ' ', h('span', { class: 'mono dim' }, x.inside));
        const name = h('input', { value: x.name, 'aria-label': 'Name in the mods folder' });
        const exists = staged.installed.includes(x.name);
        const go = replace => async () => {
          const others = cands.some((y, j) => j !== i && y.verdict === 'ok' && !staged.done.includes(j));
          try {
            const r = await post('/api/mods/install', { stage: staged.stage, index: i, name: name.value, replace, keep: others });
            if (r.job) await wait(c.get, r.job, msg);
            if (others) { staged.done.push(i); staged.installed.push(name.value); redraw(); }
            else { staged = null; redraw(); }
          } catch (e) { msg.replaceChildren(h('span', { class: 'bad' }, e.message)); }
        };
        return h('div', { class: 'card' },
          h('div', { class: 'row' }, h('span', { class: 'pill ' + (x.verdict === 'ok' ? 'ok' : x.verdict === 'refused' ? 'bad' : 'warn') },
            x.verdict === 'ok' ? 'recognised' : x.verdict), h('span', { class: 'mono dim' }, x.inside),
            x.parts.map(p => h('span', { class: 'pill' }, PART[p] || p))),
          x.reasons.map(r => h('p', { class: x.verdict === 'refused' ? 'bad' : 'warn' }, r)),
          x.verdict === 'ok' ? h('div', { class: 'row' }, name,
            h('button', { class: 'primary', disabled: m.running, onclick: go(false) }, 'Install'),
            exists ? h('button', { disabled: m.running, onclick: go(true) }, 'Replace the installed one') : null)
          : x.verdict === 'untested' ? h('p', { class: 'dim' }, 'The companion installs only mods it recognises. If you trust this one, copy it into the mods folder yourself; F1 › Mods shows what the game makes of it.') : null);
      }),
      m.running && cands.some(x => x.verdict === 'ok') ? h('p', { class: 'warn' }, 'Close the game to install: the game holds the mods folder while it runs.') : null,
      msg, h('div', { class: 'row' }, h('button', { onclick: close }, 'Dismiss')));
  }

  function gbTab(c, m, redraw) {
    const { h, get, post } = c;
    const msg = h('p', null);
    const say = (cls, text) => msg.replaceChildren(h('span', { class: cls }, text));
    const q = h('input', { value: gb.q, placeholder: 'Search TotK mods', 'aria-label': 'Search' });
    const sort = h('select', { 'aria-label': 'Sort', onchange: e => { gb.sort = e.target.value; load(true); } },
      [['default', 'Featured'], ['new', 'Newest'], ['updated', 'Recently updated']].map(([v, t]) => h('option', { value: v, selected: gb.sort === v }, t)));
    const grid = h('div', { class: 'mcards' });
    const more = h('button', { onclick: () => { gb.page++; load(false); } }, 'More');
    async function load(fresh) {
      if (fresh) { gb.page = 1; gb.list = []; }
      try {
        say('dim', 'Asking GameBanana…');
        const r = await get(`/api/gb/feed?page=${gb.page}&sort=${gb.sort}&q=${encodeURIComponent(gb.q)}`);
        gb.list = gb.list.concat(r.mods);
        more.hidden = r.complete || !r.mods.length;
        msg.replaceChildren();
        draw();
      } catch (e) { say('bad', e.message); }
    }
    function draw() {
      grid.replaceChildren(...gb.list.map(x => h('button', { class: 'mcard', onclick: () => openMod(x.id) },
        x.image ? h('img', { src: x.image, alt: '', loading: 'lazy' }) : h('div', { class: 'noimg' }),
        h('b', null, x.name), h('span', { class: 'dim' }, [x.category, x.by].filter(Boolean).join(' · ')))));
    }
    async function openMod(id) {
      try {
        say('dim', 'Loading the mod…');
        gb.open = await get('/api/gb/mod?id=' + id);
        msg.replaceChildren();
        redraw();
      } catch (e) { say('bad', e.message); }
    }
    if (gb.open) return modView(c, m, redraw);
    if (!gb.list.length) load(true); else draw();
    return h('div', null,
      h('p', { class: 'dim' }, 'Mods from gamebanana.com. The companion downloads only files GameBanana has scanned as clean, checks them, and installs only the ones it recognises.'),
      h('form', { class: 'row', onsubmit: e => { e.preventDefault(); gb.q = q.value.trim(); load(true); } }, q, h('button', { type: 'submit' }, 'Search'), sort),
      msg, grid, more);
  }

  function modView(c, m, redraw) {
    const { h, get, post } = c;
    const x = gb.open;
    const msg = h('p', null);
    return h('div', null,
      h('div', { class: 'row' }, h('button', { onclick: () => { gb.open = null; redraw(); } }, '← Back'),
        h('button', { onclick: () => post('/api/open-url', { url: x.url }) }, 'Open on GameBanana')),
      h('h2', null, x.name), h('p', { class: 'dim' }, 'by ' + x.by),
      x.image ? h('img', { class: 'mshot', src: x.image, alt: '' }) : null,
      x.text ? h('p', { class: 'pre' }, x.text) : null,
      h('table', null, h('thead', null, h('tr', null, ['File', 'Version', 'Size', ''].map(t => h('th', null, t)))),
        h('tbody', null, x.files.map(f => h('tr', null,
          h('td', null, h('span', { class: 'mono' }, f.file), f.description ? h('div', { class: 'dim' }, f.description) : null),
          h('td', null, f.version || ''), h('td', null, f.size ? fmtSize(f.size) : ''),
          h('td', null, !f.clean ? h('span', { class: 'warn' }, 'not scanned clean') : !f.kind_ok ? h('span', { class: 'dim' }, 'not an archive')
            : h('button', { onclick: async e => {   // downloads and unpacks into staging only: allowed while the game runs
              e.target.disabled = true;
              const line = h('span', { class: 'dim' }, 'Downloading…');
              msg.replaceChildren(line);
              try {
                const { job } = await post('/api/gb/fetch', { mod: x.id, file: f.id });
                staged = await wait(get, job, line);
                gb.open = null; tab = 'installed'; redraw();
              } catch (err) { msg.replaceChildren(h('span', { class: 'bad' }, err.message)); e.target.disabled = false; }
            } }, 'Download and check')))))),
      msg);
  }

  function nexusTab(c, m, redraw) {
    const { h, post } = c;
    return h('div', null,
      h('p', null, 'Use your browser to download Nexus mods. The companion does not ask for a Nexus key.'),
      h('ol', null,
        h('li', null, 'Find the mod on Nexus Mods and download it with "Manual download".'),
        h('li', null, 'Come back here and use Installed › Install from a file… on the downloaded archive.')),
      h('div', { class: 'row' }, h('button', { class: 'primary', onclick: () => post('/api/open-url', { url: m.nexus }) }, 'Open Nexus Mods'),
        h('button', { onclick: () => { tab = 'installed'; redraw(); } }, 'Go to Installed')));
  }

  Companion.page('mods', {
    title: 'Mods', order: 3,
    async render(c) {
      const { h, get } = c;
      const want = new URLSearchParams(location.hash.split('?')[1] || '').get('tab');   // #/mods?tab=gamebanana
      if (['installed', 'gamebanana', 'nexus'].includes(want)) tab = want;
      const m = await get('/api/mods');
      const host = h('div', null);
      const redraw = async () => {
        const fresh = await get('/api/mods');
        Object.assign(m, fresh);
        host.replaceChildren(body());
      };
      const tabs = [['installed', 'Installed'], ['gamebanana', 'GameBanana'], ['nexus', 'Nexus Mods']];
      const body = () => h('div', null,
        h('div', { class: 'tabs', role: 'tablist' }, tabs.map(([k, t]) => h('button', { role: 'tab', class: 'tab' + (tab === k ? ' active' : ''),
          'aria-selected': tab === k ? 'true' : 'false', onclick: () => { tab = k; host.replaceChildren(body()); } }, t))),
        tab === 'installed' ? installedTab(c, m, redraw) : tab === 'gamebanana' ? gbTab(c, m, redraw) : nexusTab(c, m, redraw));
      host.replaceChildren(body());
      return h('div', null, h('h1', null, 'Mods'), host);
    },
  });
})();
