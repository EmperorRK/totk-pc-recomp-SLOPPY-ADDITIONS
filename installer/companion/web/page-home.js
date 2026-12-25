// Play: start the game, choose the profile it starts with (its saves and mod list), and what the companion found.
'use strict';
(() => {
  const played = s => s == null ? 'Not played yet' : s < 60 ? 'Under a minute played'
    : s < 3600 ? Math.floor(s / 60) + ' min played' : Math.floor(s / 3600) + ' h ' + Math.floor(s % 3600 / 60) + ' min played';
  const modText = m => !m.all ? 'No mods installed' : !m.on ? 'Mods off' : `${m.on} of ${m.all} mods on`;
  let timer = null;

  const when = s => new Date(s * 1000).toLocaleString([], { dateStyle: 'medium', timeStyle: 'short' });
  const time = p => p.play_seconds == null && p.last_played ? null : played(p.play_seconds);
  const facts = p => [time(p), p.saved && 'saved ' + when(p.saved), modText(p.mods), p.saves ? null : 'no saves yet'].filter(Boolean).join(' · ');
  // Where you left Link: the picture the game keeps with the profile's newest save. The time in the address makes the
  // browser ask again after the next save.
  const picture = (c, p) => p.picture && c.h('img', { class: 'thumb', alt: '', width: 256, height: 144,
    src: c.withToken('/api/play/picture?id=' + encodeURIComponent(p.id) + '&saved=' + p.saved) });

  // Before you start: what the next start does first, the last save backup and the release.
  function readyBox(c) {
    const { get, post, h } = c;
    const box = h('div', null), note = h('p', { class: 'bad', role: 'alert', hidden: true });
    let ready = null, update = {}, busy = false, notes = false, leaving = false, poll = null, seq = 0;

    async function run(path, body) {
      try { await post(path, body); note.hidden = true; return true; }
      catch (e) { note.textContent = e.message; note.hidden = false; return false; }
    }
    const row = (title, text, ...buttons) => h('div', { class: 'item' },
      h('div', { class: 'what' }, h('div', null, title), text && h('div', { class: 'dim' }, text)), buttons);

    function rebuildRow() {
      const r = ready.rebuild;
      if (!r) return row(ready.problem ? 'The mods could not be checked' : 'The game is ready for your mods',
        ready.problem && 'The game checks them itself when it starts. ' + ready.problem);
      const why = [r.mods.length && `New code from ${r.mods.join(', ')}.`, r.merge && 'Your mods have to be merged.',
        r.gone && 'A mod with code was removed.'].filter(Boolean).join(' ');
      return row(h('span', { class: 'warn' }, r.failed ? 'The last rebuild did not finish' : r.off ? 'The game was not rebuilt for your mods' : 'The game has to be rebuilt first'),
        why + (r.off ? ' Rebuilding is off in totk.ini (mods_rebuild), so the game starts without them until you rebuild here.' : r.failed ? ' Until it does, the game may start without them.' : ' This takes a few minutes, now or when you press Play.'),
        h('button', { disabled: busy, onclick: async () => { if (await run('/api/play/rebuild')) c.changed(); } }, 'Rebuild now'));
    }

    function updateRow() {
      const u = update, act = (text, step, primary) => h('button', { class: primary && 'primary', disabled: u.busy || busy && step === 'apply', onclick: async () => {
        if (step === 'apply' && !window.confirm('Install the update now? This window closes; the setup installs the update and starts the game.')) return;
        if (await run('/api/play/update', { do: step })) {
          if (step === 'apply') { leaving = true; draw(); window.close(); } else { u.busy = true; draw(); setTimeout(loadUpdate, 700); }
        }
      } }, text);
      const seeNotes = u.notes && h('button', { onclick: () => { notes = !notes; draw(); } }, notes ? 'Hide' : "What's new");
      const mb = n => Math.round((n || 0) / 1048576);
      if (leaving) return row('The setup is installing the update', 'You can close this window. The game starts when it is done.');
      if (u.state === 'unsupported') return null;
      if (u.state === 'downloading' || u.state === 'staging') return row(`Downloading ${u.latest}`, u.size ? `${mb(u.done)} of ${mb(u.size)} MB` : 'Preparing…', seeNotes);
      if (u.busy || u.state === 'checking' && u.busy) return row('Asking GitHub for a newer release…');
      if (u.state === 'ready') return row(h('span', { class: 'warn' }, `Update ${u.latest} is ready`), 'Your saves, mods and settings stay.', seeNotes, act('Install', 'apply', true));
      if (u.state === 'available') return row(h('span', { class: 'warn' }, `${u.latest} is out`), u.full_only ? 'Download the full setup from the releases page to update.' : `You have ${u.local}. Your saves, mods and settings stay.`,
        seeNotes, u.full_only ? h('a', { class: 'btn', href: u.url, target: '_blank', rel: 'noreferrer' }, 'Releases page') : act('Download', 'prepare'));
      if (u.state === 'error') return row('The update did not work', u.error, act('Try again', 'check'));
      return row(u.state === 'current' ? 'You have the latest release' : `Version ${u.local || 'unknown'}`, null, act('Check for updates', 'check'));
    }

    function draw() {
      box.replaceChildren(...[h('h2', null, 'Before you start'), h('div', { class: 'list' }, [
        ready ? rebuildRow() : row(busy ? 'Close the game to check the mods' : 'Checking your mods…'),
        ready && ready.saves && row('Save backup', ready.backup ? 'Last one: ' + when(new Date(ready.backup) / 1000) : 'None yet',
          h('button', { disabled: busy, onclick: async () => { if (await run('/api/play/backup')) load(); } }, 'Back up now')),
        updateRow(),
        notes && update.notes && h('pre', { class: 'item' }, update.notes)]), note].filter(Boolean));
    }
    async function loadUpdate() {
      if (c.stale() || leaving) return;
      try { update = await get('/api/play/update'); } catch (e) { return; }
      draw();
      clearTimeout(poll);
      if (update.busy) poll = setTimeout(loadUpdate, 1000);
    }
    async function load() {
      const mine = ++seq;
      let answer = null;
      try { answer = await get('/api/play/ready'); } catch (e) { answer = { rebuild: null, problem: e.message }; }
      if (mine === seq) { ready = answer; draw(); }
    }
    draw();
    loadUpdate();
    return { box, load, setBusy(b) { if (b !== busy) { busy = b; draw(); } } };
  }

  async function playBox(c) {
    const { get, post, h } = c;
    const box = h('div', null);
    const before = readyBox({ ...c, changed: () => refresh(true) });
    const note = h('p', { class: 'bad', role: 'alert', hidden: true });
    let shown = '', checked = '', creating = false, renaming = null, busy = false, loading = null, playing = false, said = '';

    async function act(path, body) {
      if (busy) return;
      busy = true;
      note.hidden = true;
      const buttons = [...box.querySelectorAll('button:not(:disabled)')];
      buttons.forEach(b => { b.disabled = true; });
      try {
        await post(path, body);
        creating = false;
        renaming = null;
      } catch (e) {
        note.textContent = e.message;
        note.hidden = false;
        buttons.forEach(b => { b.disabled = false; });
        busy = false;
        return refresh();   // an open form stays as it was typed
      }
      busy = false;
      await refresh(true);
      Companion.refreshStatus();
    }

    function createForm() {
      const name = h('input', { type: 'text', maxlength: 40, required: true, placeholder: 'Name', 'aria-label': 'Profile name' });
      const saves = h('select', { 'aria-label': 'Saves' }, h('option', { value: 'new' }, 'Start a new game'),
        h('option', { value: 'copy' }, 'Copy the saves of the profile in use'));
      const mods = h('select', { 'aria-label': 'Mods' }, h('option', { value: 'same' }, 'Same mods as the profile in use'),
        h('option', { value: 'none' }, 'All mods off'));
      return h('form', { class: 'card', onsubmit: e => {
        e.preventDefault();
        act('/api/play/create', { name: name.value, saves: saves.value, mods: mods.value });
      } }, h('h2', null, 'New profile'),
      h('div', { class: 'row' }, name, saves, mods, h('button', { class: 'primary', type: 'submit' }, 'Create'),
        h('button', { type: 'button', onclick: () => { creating = false; refresh(true); } }, 'Cancel')));
    }

    function row(p, v) {
      if (renaming === p.id) {
        const name = h('input', { type: 'text', maxlength: 40, required: true, value: p.name, 'aria-label': 'Profile name' });
        return h('form', { class: 'item', onsubmit: e => { e.preventDefault(); act('/api/play/rename', { id: p.id, name: name.value }); } },
          name, h('button', { class: 'primary', type: 'submit' }, 'Rename'),
          h('button', { type: 'button', onclick: () => { renaming = null; refresh(true); } }, 'Cancel'));
      }
      const busy = v.running || v.building, off = busy || v.override;
      return h('div', { class: 'item' }, picture(c, p),
        h('div', { class: 'what' }, h('div', null, p.name),
          h('div', { class: 'dim' }, p.current ? 'In use' : p.exists ? facts(p) : 'Its folder is missing: ' + p.path)),
        p.current ? null : h('button', { disabled: off || !p.exists, onclick: () => act('/api/play/select', { id: p.id }) }, 'Use'),
        p.mods.on ? h('button', { class: 'plain', title: 'Save a file that lists the mods of this profile', onclick: () => tell(() => ModList.share(c, p)) }, 'Share mods') : null,
        p.exists ? h('button', { class: 'plain', title: 'Put a shortcut on the desktop that starts the game with this profile', onclick: () => tell(async () =>
          `Made the shortcut ${(await post('/api/play/shortcut', { id: p.id })).name} on your desktop.`) }, 'Shortcut') : null,
        h('button', { class: 'plain', disabled: busy, onclick: () => { renaming = p.id; refresh(true); } }, 'Rename'),
        p.main || p.current ? null : h('button', { class: 'plain', disabled: busy, onclick: () => {
          if (window.confirm(`Remove ${p.name}? Its saves move to the profiles-removed folder of the install.`)) act('/api/play/remove', { id: p.id });
        } }, 'Remove'));
    }

    async function tell(work) {
      said = '';
      note.hidden = true;
      try { said = await work(); } catch (e) { note.textContent = e.message; note.hidden = false; }
      refresh(true);
    }
    const loadList = () => {
      said = '';
      loading = ModList.form(c, () => { loading = null; refresh(true); }, { busy: () => playing });
      refresh(true);
    };

    function draw(v) {
      const here = v.profiles.find(p => p.current);
      const busy = v.running || v.building;
      const start = h('button', { class: 'play-button', disabled: busy || !v.ready,
        onclick: () => act('/api/play/start', {}) }, v.building ? 'Rebuilding…' : v.running ? 'Running' : 'Play');
      box.replaceChildren(...[
        h('div', { class: 'hero' }, here && picture(c, here),
          h('div', { class: 'hero-what' }, h('h1', null, here ? here.name : 'Another save folder'),
            h('p', { class: 'dim' }, here ? [time(here), modText(here.mods)].filter(Boolean).join(' · ') : v.folder),
            here && h('p', { class: 'dim' }, here.saved ? 'Saved ' + when(here.saved) : 'No saves yet'), start)),
        note,
        !v.ready && h('p', { class: 'warn' }, 'The game is not built in this install yet. Run the setup first.'),
        !busy && v.exit_code ? h('div', { class: 'list' }, h('div', { class: 'item' }, h('div', { class: 'what' }, h('div', { class: 'warn' }, `The game closed with an error (code ${v.exit_code})`),
          h('div', { class: 'dim' }, v.safe ? 'Also without mods, so a mod is not the cause.' : 'A safe start shows whether a mod or a setting is the cause: no mods, plain picture settings and a copy of your save.')),
          !v.safe && h('button', { onclick: () => act('/api/play/start', { safe: true }) }, 'Safe start'), h('a', { class: 'btn', href: '#/report' }, 'Report a problem'))) : null,
        v.running && v.safe && h('p', { class: 'dim' }, 'Safe start: no mods, on a copy of your save. What you play now is not kept.'),
        before.box,
        v.override && h('p', { class: 'warn' }, 'TOTK_PROFILE_DIR is set in the environment, so the save folder cannot be changed here.'),
        !here && !v.override && h('p', { class: 'warn' }, 'totk.ini names a save folder that is not one of these profiles (profile_dir). Remove that line to use profiles.'),
        h('div', { class: 'head' }, h('h2', null, 'Profiles'),
          h('div', { class: 'row' }, h('button', { disabled: busy || v.override || !here || loading, onclick: loadList }, 'Load a mod list'),
            h('button', { disabled: busy || v.override || !here || creating, onclick: () => { creating = true; refresh(true); } }, 'New profile'))),
        h('p', { class: 'dim' }, 'Each has its own saves, mods and start settings. '
          + (v.building ? 'The setup is building the game for your mods.' : v.running ? 'Close the game to change profiles.' : '')),
        said && h('p', { class: 'ok', role: 'status' }, said),
        creating && createForm(),
        loading,
        h('div', { class: 'list' }, v.profiles.map(p => row(p, v)))].filter(Boolean));
      const field = box.querySelector('form input');
      if (field && !loading) field.focus();
    }

    // Redrawn only when something changed, so an open form keeps its text and the focus stays.
    async function refresh(force) {
      if (busy) return;
      const v = await get('/api/play');
      const key = JSON.stringify(v);
      playing = v.running || v.building;
      if (!force && (key === shown || creating || renaming)) return;
      shown = key;
      before.setBusy(v.running || v.building);
      draw(v);
      const state = JSON.stringify([v.running, v.building, v.profiles.map(p => [p.current, p.mods])]);
      if (state !== checked) { checked = state; before.load(); }
    }
    await refresh(true);
    const { problem } = await get('/api/play/problem');   // a desktop shortcut that could not start the game
    if (problem) { note.textContent = problem; note.hidden = false; }
    clearInterval(timer);
    timer = setInterval(() => {
      if (c.stale()) return clearInterval(timer);
      refresh().catch(() => {});   // the offline bar tells when the companion is gone
    }, 2000);
    return box;
  }

  Companion.page('home', {
    title: 'Play', order: 1,
    async render(c) {
      const { get, h } = c;
      const [info, wiki] = await Promise.all([get('/api/info'), get('/api/zgwwiki')]);
      return h('div', null,
        info.install ? await playBox(c) : [h('h1', null, 'Play'),
          h('p', { class: 'warn' }, 'No game install was found. Start the companion from the game (F1) or from the install\'s shortcut.')],
        wiki.ready ? null : [h('h2', null, 'Add to the companion'), ZgwWiki.card(c, wiki, ZgwWiki.redraw)],
        h('details', { class: 'folders' }, h('summary', null, 'Folders'), h('div', { class: 'grid2' },
          [['Game', info.install], ['Profile', info.profile], ['Companion data', info.state]].filter(x => x[1])
            .flatMap(([name, path]) => [h('span', null, name), h('span', { class: 'mono' }, path)]))));
    },
  });
})();
