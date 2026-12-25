// The save manager's buttons on the Saves page: snapshot, name, restore, delete, import and export. Every write is
// refused with the reason while the game runs; restore and import back the save up first.
'use strict';
(() => {
  const say = (el, cls, text) => el.replaceChildren(Companion.h('span', { class: cls }, text));
  const run = async (msg, fn) => {
    try { await fn(); location.reload(); }
    catch (e) { say(msg, 'bad', e.message); }
  };

  Companion.savesActions = {
    slots({ h, post }, p) {
      const msg = h('p', null);
      const label = h('input', { placeholder: 'Name (optional)', maxlength: 80 });
      const busy = p.in_use === true;
      const importBox = h('div', null);
      async function preview(path) {
        try {
          const r = await post('/api/saves/import/preview', { path });
          importBox.replaceChildren(h('div', { class: 'card' },
            h('p', null, 'Import ', h('span', { class: 'mono' }, path)),
            h('p', { class: 'dim' }, `Save layout ${r.layout || 'unknown'}; this install's game ${r.game || 'unknown'}. Slots: ` +
              r.slots.map(s => `${s.slot} (${s.rupees ?? '?'} rupees)`).join(', ')),
            r.game ? null : h('p', { class: 'warn' }, 'This install does not say which game version it runs (it was not made by the setup), ' +
              'so the companion cannot check that the save is not from a newer game update.'),
            r.problem ? h('p', { class: 'bad' }, r.problem)
              : h('button', { class: 'primary', disabled: busy, onclick: () => run(msg, () => post('/api/saves/import', { user: p.user, path })) },
                  'Replace my save with this one (a backup is made first)')));
        } catch (e) { say(msg, 'bad', e.message); }
      }
      const pick = async kind => {
        const path = await Companion.pickPath(kind, kind === 'folder' ? 'the save folder' : 'the save .zip');
        if (path) preview(path);
      };
      return h('div', null,
        busy ? h('p', { class: 'warn' }, 'Close the game to change saves. Reading and export work while it runs.') : null,
        h('div', { class: 'row' },
          label,
          h('button', { disabled: busy, onclick: () => run(msg, () => post('/api/saves/snapshot', { user: p.user, label: label.value })) }, 'Take a snapshot'),
          h('button', { onclick: () => run(msg, () => post('/api/saves/export', { user: p.user })) }, 'Export as .zip'),
          h('button', { disabled: busy, onclick: () => pick('folder') }, 'Import a save folder…'),
          h('button', { disabled: busy, onclick: () => pick('zip') }, 'Import a .zip…')),
        h('p', { class: 'dim' }, 'Import takes a save from Ryujinx, yuzu, Eden, JKSV or Checkpoint: pick the folder (or .zip) that holds slot_00, slot_01 and so on, or any folder above it.'),
        importBox, msg);
    },
    backup({ h, post }, p, b) {
      const msg = h('span', null);
      const busy = p.in_use === true;
      const own = ['manual', 'pre-edit', 'pre-import', 'pre-restore', 'pre-update'].includes(b.reason);
      return h('span', { class: 'row' },
        h('button', { class: 'plain small', disabled: busy || !b.complete, title: b.complete ? '' : 'no manifest: cannot be checked',
          onclick: () => confirm('Restore this backup? Your current save is backed up first.') &&
            run(msg, () => post('/api/saves/restore', { user: p.user, name: b.name })) }, 'Restore'),
        h('button', { class: 'plain small', disabled: busy, onclick: () => { const v = prompt('Name for this backup', b.label || ''); if (v !== null) run(msg, () => post('/api/saves/label', { name: b.name, label: v })); } }, 'Name'),
        own ? h('button', { class: 'plain small', disabled: busy, onclick: () => confirm('Delete this snapshot?') && run(msg, () => post('/api/saves/delete', { name: b.name })) }, 'Delete') : null,
        msg);
    },
  };
})();
