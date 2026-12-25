// Builds: Zonai builds shared in the Discord server's #autobuild-codes, as installer/companion/builds.py loads
// them (the ones staff featured first). Each card copies the build's share code or writes it into the game's
// autobuild folder, where the game's F1 > Autobuild tab lists it.
'use strict';
Companion.page('builds', {
  title: 'Builds', order: 3.5,
  async render(c) {
    const { h, get, post } = c;
    const msg = h('p', null);
    const say = (cls, text) => msg.replaceChildren(h('span', { class: cls }, text));
    const grid = h('div', { class: 'mcards' });
    const filter = h('input', { placeholder: 'Filter by name, part or author', 'aria-label': 'Filter' });
    const zgw = h('input', { type: 'checkbox', checked: true, 'aria-label': 'Show builds that need ZGW' });
    let list = [], canSend = false;

    function card(b) {
      const status = h('span', { class: 'dim' });
      const copy = h('button', { onclick: async () => {
        try { await navigator.clipboard.writeText(b.code); status.textContent = 'Code copied. In the game: F1 › Autobuild › Paste code.'; }
        catch (e) { status.textContent = 'Copy failed: ' + e.message; }
      } }, 'Copy code');
      const send = canSend ? h('button', { class: 'primary', onclick: async () => {
        try {
          const r = await post('/api/builds/send', { id: b.id });
          status.textContent = 'Saved as ' + r.path.split(/[\\/]/).pop() + '. In the game: F1 › Autobuild › Add the selected file.';
        } catch (e) { status.textContent = e.message; }
      } }, 'Send to game') : null;
      const open = b.post ? h('button', { onclick: () => post('/api/builds/open', { id: b.id }).catch(e => { status.textContent = e.message; }) }, 'Discord post') : null;
      const tags = [b.featured ? 'Featured' : null, b.parts ? b.parts + ' parts' : null, b.game ? 'game ' + b.game : null,
        b.zgw ? 'needs ZGW' : null, b.author ? 'by ' + b.author : null].filter(Boolean).join(' · ');
      return h('div', { class: 'mcard' },
        b.thumb ? h('img', { src: 'data:image/jpeg;base64,' + b.thumb, alt: '', loading: 'lazy' }) : h('div', { class: 'noimg' }),
        h('b', null, b.title), h('span', { class: 'dim' }, tags),
        b.summary ? h('span', { class: 'dim', title: b.summary }, b.summary.length > 120 ? b.summary.slice(0, 117) + '…' : b.summary) : null,
        h('div', { class: 'row' }, send, copy, open), status);
    }
    function draw() {
      const q = filter.value.trim().toLowerCase();
      const shown = list.filter(b => (zgw.checked || !b.zgw)
        && (!q || [b.title, b.summary, b.author].join(' ').toLowerCase().includes(q)));
      grid.replaceChildren(...shown.map(card));
      if (!list.length) say('dim', 'No builds yet. Share yours in the Discord server\'s #autobuild-codes: it shows here '
        + 'a few minutes after the bot has checked it.');
      else msg.replaceChildren(h('span', { class: 'dim' }, `${shown.length} of ${list.length} builds`));
    }
    async function load(force) {
      try {
        say('dim', 'Loading the build list…');
        const r = await get('/api/builds' + (force ? '?reload=1' : ''));
        list = r.builds; canSend = r.can_send;
        draw();
      } catch (e) { say('bad', e.message); }
    }
    filter.addEventListener('input', draw);
    zgw.addEventListener('change', draw);
    load(false);
    return h('div', { class: 'wide' },
      h('h1', null, 'Builds'),
      h('p', { class: 'dim' }, 'Zonai builds players shared in #autobuild-codes on Discord. '
        + 'Send one to the game, then add it in F1 › Autobuild and save the game to keep it.'),
      h('div', { class: 'row' }, filter, h('label', { class: 'row' }, zgw, 'Builds that need ZGW'),
        h('button', { onclick: () => load(true) }, 'Reload')),
      msg, grid);
  },
});
