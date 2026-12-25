// Report a problem: what the zip holds (every file, its size and first lines), then one button that writes it.
'use strict';
Companion.page('report', {
  title: 'Report a problem', order: 9,
  async render({ get, post, h }) {
    const r = await get('/api/report/preview');
    const result = h('p', null);
    const save = h('button', { class: 'primary', onclick: async () => {
      save.disabled = true;
      try {
        const w = await post('/api/report/save', { reveal: true });
        result.replaceChildren(h('span', { class: 'ok' }, 'Saved: '), h('span', { class: 'mono' }, w.path),
          h('span', { class: 'dim' }, ` (${Math.round(w.bytes / 1024)} KB). Attach it to your post on Discord or GitHub.`));
      } catch (e) {
        result.replaceChildren(h('span', { class: 'bad' }, 'Could not write the report: ' + e.message));
      } finally { save.disabled = false; }
    } }, 'Save the report');
    return h('div', null,
      h('h1', null, 'Report a problem'),
      h('p', null, 'Packs the game\'s last two logs, the mod and patch reports, your settings and a short system line into one zip on your Desktop.'),
      h('p', { class: 'dim' }, 'It never holds your saves, game files or keys. Your user name, the computer name, folders above the game folder, 32-digit hex values and e-mail addresses are replaced before anything is written. Open a file below to read it as it will be in the zip.'),
      r.install ? null : h('p', { class: 'warn' }, 'No game install found: the report holds only the system line.'),
      h('div', { class: 'row' }, save), result,
      h('h2', null, 'What is in it'),
      r.files.map(f => h('details', { class: 'card' },
        h('summary', null, h('span', { class: 'mono' }, f.name), h('span', { class: 'dim' }, `  ${Math.max(1, Math.round(f.bytes / 1024))} KB`)),
        h('pre', null, f.head || '(empty)'))));
  },
});
