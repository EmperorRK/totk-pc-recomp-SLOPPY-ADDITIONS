// The companion with a controller: the D-pad or left stick moves, the bottom button presses, the right button goes back, the shoulder buttons change
// the page and the right stick scrolls. Only while this window has the focus, so a game in front keeps its buttons.
'use strict';
(() => {
  const REPEAT = 180, FIRST = 420;   // milliseconds between steps of a held direction, and before the second one
  let held = '', next = 0, down = new Set(), looping = false;

  const usable = e => !e.disabled && e.getClientRects().length && getComputedStyle(e).visibility !== 'hidden';
  const targets = () => [...document.querySelectorAll('a[href], button, input, select, textarea, summary')].filter(usable);

  // The nearest control in a direction. Up and down go to the next row, however far aside its buttons are, and stay in
  // the page or in the page list; left and right stay on the line when they can.
  function move(dir) {
    const all = targets(), from = document.activeElement;
    let best = null, score = Infinity;
    if (!all.includes(from)) best = document.querySelector('main button.play-button:not(:disabled)') || all.find(e => e.closest('main')) || all[0];
    else {
      const a = from.getBoundingClientRect(), vertical = dir === 'up' || dir === 'down', inNav = !!from.closest('nav');
      for (const e of all) {
        if (e === from || vertical && !!e.closest('nav') !== inNav) continue;
        const b = e.getBoundingClientRect();
        const along = dir === 'up' ? a.top - b.bottom : dir === 'down' ? b.top - a.bottom : dir === 'left' ? a.left - b.right : b.left - a.right;
        if (along < -4) continue;
        const side = vertical ? Math.max(0, b.left - a.right, a.left - b.right) : Math.max(0, b.top - a.bottom, a.top - b.bottom);
        const s = Math.max(0, along) + side * (vertical ? 0.1 : 3);
        if (s < score) { score = s; best = e; }
      }
    }
    if (!best) return;
    document.body.classList.add('pad');
    best.focus();
    best.scrollIntoView({ block: 'nearest' });
  }

  function step(dir) {
    const e = document.activeElement;
    if (e && e.tagName === 'SELECT' && (dir === 'left' || dir === 'right')) {   // a script cannot open the list
      const to = e.selectedIndex + (dir === 'right' ? 1 : -1);
      if (to >= 0 && to < e.options.length) {
        e.selectedIndex = to;
        e.dispatchEvent(new Event('input', { bubbles: true }));
        e.dispatchEvent(new Event('change', { bubbles: true }));
      }
    } else move(dir);
  }

  function page(by) {
    const links = [...document.querySelectorAll('#nav a[href]')].filter(usable);
    const at = links.findIndex(a => a.getAttribute('href').split('?')[0] === (location.hash.split('?')[0] || '#/home'));
    if (links.length) links[(Math.max(at, 0) + by + links.length) % links.length].click();
  }

  function frame(now) {
    const pads = [...navigator.getGamepads()].filter(p => p && p.connected && p.mapping === 'standard');
    if (!pads.length) { looping = false; return; }
    requestAnimationFrame(frame);
    const on = new Set();
    let dir = '', scroll = 0;
    for (const p of pads) {
      p.buttons.forEach((b, i) => { if (b.pressed) on.add(i); });
      const [x, y] = p.axes, big = Math.max(Math.abs(x || 0), Math.abs(y || 0));
      if (big > 0.6) dir = Math.abs(x) > Math.abs(y) ? (x > 0 ? 'right' : 'left') : (y > 0 ? 'down' : 'up');
      if (Math.abs(p.axes[3] || 0) > 0.2) scroll = p.axes[3];
    }
    const pressed = i => on.has(i) && !down.has(i), focused = document.hasFocus();
    if (focused) {
      dir = on.has(12) ? 'up' : on.has(13) ? 'down' : on.has(14) ? 'left' : on.has(15) ? 'right' : dir;
      if (dir && (dir !== held || now >= next)) { next = now + (dir === held ? REPEAT : FIRST); step(dir); }
      if (scroll) document.getElementById('page').scrollBy(0, scroll * 18);
      if (pressed(0) && targets().includes(document.activeElement)) document.activeElement.click();
      if (pressed(1)) history.back();
      if (pressed(4)) page(-1);
      if (pressed(5)) page(1);
    }
    held = focused ? dir : '';
    down = on;   // also without the focus: a button held on the way into this window is not a press
  }
  const begin = () => { if (!looping) { looping = true; requestAnimationFrame(frame); } };
  addEventListener('gamepadconnected', begin);
  addEventListener('pointerdown', () => document.body.classList.remove('pad'));
  if ([...navigator.getGamepads()].some(Boolean)) begin();
})();
