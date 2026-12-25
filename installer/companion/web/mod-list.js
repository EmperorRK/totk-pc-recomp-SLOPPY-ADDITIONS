// Mod lists on the Play page: save a profile's list as a .totkmods file, and make a profile from one.
'use strict';
const ModList = (() => {
  async function share(c, profile) {
    const list = await c.get('/api/play/share?id=' + encodeURIComponent(profile.id));
    const url = URL.createObjectURL(new Blob([JSON.stringify(list, null, 1)], { type: 'application/json' }));
    c.h('a', { href: url, download: profile.name.replace(/[<>:"/\\|?*]/g, ' ').trim() + '.totkmods' }).click();
    setTimeout(() => URL.revokeObjectURL(url), 10000);
    const n = list.mods.length;
    return `Saved a list of ${n} mod${n === 1 ? '' : 's'} to your downloads. It names the mods and holds none of their files.`;
  }

  const STATE = { same: m => m.have === m.name ? 'You have it' : 'You have it as ' + m.have,
    different: () => 'You have another version, or one with other files', missing: () => 'Not installed' };

  // The form that loads a list. done(id) after the profile is made, null when it is closed. opt.busy(): the game runs.
  function form(c, done, opt) {
    const { get, post, h } = c;
    const box = h('div', { class: 'card' }), note = h('p', { class: 'bad', role: 'alert', hidden: true });
    const line = h('span', { class: 'dim', role: 'status' });
    let list = null, seen = null, working = false, getting = null;
    const name = h('input', { type: 'text', maxlength: 40, required: true, placeholder: 'Name', 'aria-label': 'Profile name' });
    const saves = h('select', { 'aria-label': 'Saves' }, h('option', { value: 'new' }, 'Start a new game'),
      h('option', { value: 'copy' }, 'Copy the saves of the profile in use'));

    async function run(work) {
      if (working) return;
      working = true;
      note.hidden = true;
      draw();
      try { await work(); } catch (e) { note.textContent = e.message; note.hidden = false; }
      working = false;
      getting = null;
      if (box.isConnected) draw();
    }
    const check = async () => { seen = await post('/api/play/load/check', { list }); };

    const pick = h('input', { type: 'file', accept: '.totkmods,.json', 'aria-label': 'Mod list file', onchange: () => run(async () => {
      const file = pick.files[0];
      if (!file) return;
      seen = null;
      if (file.size > 900000) throw new Error('This file is too big to be a mod list.');
      try { list = JSON.parse(await file.text()); } catch (e) { throw new Error('This file is not a mod list of TotK Recomp.'); }
      await check();
      name.value = seen.name;
    }) });

    // The file its list names, installed under the name the list has for it and off in the profile in use.
    const download = m => run(async () => {
      getting = m.name;
      line.textContent = 'Downloading…';
      draw();
      const { job } = await post('/api/gb/fetch', m.source);
      const found = await Companion.job(job, line);
      const only = found.candidates.length === 1 && found.candidates[0].verdict === 'ok';
      if (!only) {
        await post('/api/mods/discard', { stage: found.stage });
        throw new Error(found.candidates.length > 1 ? `The download for ${m.name} holds several versions. Pick yours on the Mods page, under GameBanana.`
          : `${m.name} has to be installed by hand: ${(found.candidates[0] || { reasons: ['nothing the game can use was found in it'] }).reasons.join('; ')}.`);
      }
      const r = await post('/api/mods/install', { stage: found.stage, index: 0, name: m.name, off: true });
      if (r.job) await Companion.job(r.job, line);
      await check();
    });

    function row(m) {
      return h('div', { class: 'item' }, h('div', { class: 'what' }, h('div', null, m.name),
        h('div', { class: m.state === 'same' ? 'dim' : 'warn' }, getting === m.name ? line : STATE[m.state](m))),
      m.state !== 'same' && m.url && h('button', { onclick: () => post('/api/open-url', { url: m.url }) }, 'Open its page'),
      m.state === 'missing' && m.source && h('button', { disabled: working || opt.busy(), onclick: () => download(m) }, 'Download'));
    }

    function draw() {
      const missing = seen ? seen.mods.filter(m => !m.have).length : 0, have = seen ? seen.mods.length - missing : 0;
      pick.disabled = working;
      box.replaceChildren(...[
        h('h2', null, 'Load a mod list'),
        h('p', { class: 'dim' }, 'Makes a new profile with the mods of a .totkmods file somebody shared with you.'),
        h('div', { class: 'row' }, pick, !seen && h('button', { disabled: working, onclick: () => done(null) }, 'Cancel')),
        note,
        seen && seen.other_game && h('p', { class: 'warn' }, `This list is for game ${seen.game}. You play ${seen.here}, so some of its mods may not work.`),
        seen && h('div', { class: 'list' }, seen.mods.map(row)),
        seen && missing > 0 && h('p', { class: 'dim' }, 'Mods without a Download button: get them where the sender got them, install them on the Mods page, then check again.'),
        seen && seen.others > 0 && h('p', { class: 'dim' }, `Your ${seen.others} other mod${seen.others === 1 ? '' : 's'} will be off in this profile.`),
        seen && h('form', { class: 'row', onsubmit: e => { e.preventDefault(); run(async () => {
          const { id } = await post('/api/play/load', { list, name: name.value, saves: saves.value });
          done(id);
        }); } }, name, saves,
        h('button', { class: missing ? null : 'primary', type: 'submit', disabled: working || !have || opt.busy() },
          missing ? `Create without the ${missing} missing` : 'Create the profile'),
        missing > 0 && h('button', { type: 'button', disabled: working, onclick: () => run(check) }, 'Check again'),
        h('button', { type: 'button', disabled: working, onclick: () => done(null) }, 'Cancel'))].filter(Boolean));
    }
    draw();
    return box;
  }
  return { share, form };
})();
