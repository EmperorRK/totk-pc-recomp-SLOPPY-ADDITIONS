'use strict';
// The Compendium: the map page. Its layout follows the old ZGW map (tools/compendium-patcher, complete-map.js): a tool
// rail, a drawer with the chosen tool, the map with the layer switch and quick buttons floating over it, a detail card
// and a hover tip. Markers, place names, the Hero Path and the live position are drawn on one canvas (MapCanvas).

// Leaflet zoom from which a kind of place is named on the map (0 shows all of Hyrule in about 750 pixels, 2 one
// 1000-unit cell in 250), or undefined for never. Towns, temples and the large areas name the overview; the smallest
// spots and the places that also have their own marker wait until the map is close.
function labelZoom(kind) {
  if (/^(City|Dungeon|SkyArchipelago|SpotBig)/.test(kind)) return 1;
  if (/^(Stable|District|SpotMiddle)/.test(kind)) return 2;
  if (/^SpotSmall/.test(kind)) return 3;
  if (/^(Shrine|Tower|CheckPoint|CaveEntrance|Shop)/.test(kind)) return 4;
}

const MAP_LAYERS = [['S', 'Sky'], ['G', 'Surface'], ['U', 'Depths']];
// The temple floor maps (map_temples): layer 'T' shows one floor of one temple in the temple's own coordinates, a
// picture 500 units across centred on the origin, with the temple's chests and locks.
const TEMPLE_EDGE = 250, TEMPLE_ZOOM = 4.5;

// A world position as the game's minimap prints it: x, north (the game files count z southward) and the height above
// the sea, which lies at 105.5 in the game files. The game cuts each number toward zero (1.2.1 main+0xb76dbc, 1.4.3
// main+0x723bb0). A position without a height gives the first two numbers, no position an empty text.
const SEA_LEVEL = 105.5;
function gamePosition(p) {
  if (!p) return '';
  return [p.x, -p.z].concat(Number.isFinite(p.y) ? p.y - SEA_LEVEL : []).map(v => String(Math.trunc(v))).join(', ');
}
// The world position of a point in a temple's own coordinates, the inverse of templeAt's turn and move. place is the
// temple's placement (map_temples.placement), or null where it is unknown, and then so is the position.
function templeToWorld(place, p) {
  if (!place) return null;
  const c = Math.cos(place.yaw), s = Math.sin(place.yaw);
  return { x: place.x + p.x * c - p.z * s, y: p.y === undefined ? undefined : place.y + p.y, z: place.z + p.x * s + p.z * c };
}
const MAP_TABS = {
  filters: ['Map', 'Categories & filters', 'Filters'], search: ['Search', 'Find a place', 'Search'],
  progress: ['Progress', 'What this save has done', 'Progress'],
  quests: ['Adventure log', 'Quests', 'Quests'], outfits: ['Armor', 'Outfits', 'Outfits'],
  objects: ['Hyrule Compendium', 'Where things are found', 'Objects'],
  hero: ['Journey', "Hero's Path", "Hero's Path"], live: ['Live', 'Live position', 'Live'],
  sync: ['Save & map', 'Save, map data and import', 'Save'],
  settings: ['Settings', 'Map display and your marks', 'Settings'],
};
const RAIL_ICONS = {
  filters: '<polygon points="22 3 2 3 10 12.46 10 19 14 21 14 12.46 22 3"/>',
  search: '<circle cx="11" cy="11" r="8"/><line x1="21" y1="21" x2="16.65" y2="16.65"/>',
  progress: '<path d="M4 20V10M10 20V4M16 20v-7M22 20H2"/>',
  quests: '<path d="M6 3h11a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H6zM6 3a2 2 0 0 0-2 2v2h2M9 8h6M9 12h6M9 16h4"/>',
  outfits: '<path d="M8 3 4 6l2 4 2-1v12h8V9l2 1 2-4-4-3c0 2-1.8 3-4 3S8 5 8 3z"/>',
  objects: '<circle cx="7" cy="7" r="2.5"/><circle cx="17" cy="8" r="2.5"/><circle cx="9" cy="17" r="2.5"/><circle cx="18" cy="17" r="2.5"/>',
  hero: '<circle cx="5" cy="18" r="2.2"/><circle cx="19" cy="6" r="2.2"/><path d="M7.2 17.5C11 16.5 9 11 13 10.5s3-3.5 3.8-4.2"/>',
  live: '<polygon points="3 11 22 2 13 21 11 13 3 11"/>',
  settings: '<path d="M4 6h10M18 6h2M4 12h4M12 12h8M4 18h12M20 18h0"/><circle cx="16" cy="6" r="2"/><circle cx="10" cy="12" r="2"/><circle cx="18" cy="18" r="2"/>',
  sync: '<circle cx="12" cy="12" r="3"/><path d="M12 2v3M12 19v3M2 12h3M19 12h3M4.9 4.9l2.1 2.1M17 17l2.1 2.1M4.9 19.1 7 17M17 7l2.1-2.1"/>',
};

// One canvas over the map for place names, the Hero Path, markers and the live arrow. The page hands it a paint
// function; the layer keeps the canvas on the visible area and hides it while a zoom animates.
const MapCanvas = L.Layer.extend({
  initialize(paint) { this.paint = paint; },
  onAdd(map) {
    this.canvas = L.DomUtil.create('canvas', 'cm-canvas');
    map.getPane('overlayPane').appendChild(this.canvas);
    map.on('move resize viewreset', this.schedule, this);
    map.on('zoomstart', this.hide, this);
    map.on('zoomend', this.show, this);
    this.schedule();
  },
  onRemove(map) {
    map.off('move resize viewreset', this.schedule, this);
    map.off('zoomstart', this.hide, this);
    map.off('zoomend', this.show, this);
    cancelAnimationFrame(this.frame);
    this.canvas.remove();
  },
  hide() { this.zooming = true; this.canvas.style.visibility = 'hidden'; },
  show() { this.zooming = false; this.canvas.style.visibility = 'visible'; this.schedule(); },
  schedule() {
    if (this.frame || this.zooming || !this._map) return;
    this.frame = requestAnimationFrame(() => { this.frame = 0; if (!this.zooming && this._map) this.draw(); });
  },
  draw() {
    const map = this._map, size = map.getSize(), ratio = Math.min(devicePixelRatio || 1, 2);
    L.DomUtil.setPosition(this.canvas, map.containerPointToLayerPoint([0, 0]));
    if (this.canvas.width !== Math.round(size.x * ratio) || this.canvas.height !== Math.round(size.y * ratio)) {
      Object.assign(this.canvas, { width: Math.round(size.x * ratio), height: Math.round(size.y * ratio) });
      Object.assign(this.canvas.style, { width: size.x + 'px', height: size.y + 'px' });
    }
    const ctx = this.canvas.getContext('2d');
    ctx.setTransform(ratio, 0, 0, ratio, 0, 0);
    ctx.clearRect(0, 0, size.x, size.y);
    this.paint(ctx, map, size);
  },
});

// Quest categories of map_catalog and their map categories (web/map-icons.js); steps that are states, not tasks.
const QUEST_CATS = [['main', 'Main Quest', 'Main quests'], ['side_adventure', 'Side Adventure', 'Side adventures'],
  ['shrine', 'Shrine Quest', 'Shrine quests'], ['side_quest', 'Side Quest', 'Side quests']];
const QUEST_STATES = { active: 'In progress', available: 'Can start', done: 'Done', locked: 'Not available yet' };
const NOT_STEPS = new Set(['NotReady', 'Ready', 'Complete']);
// Colours of the compendium entries shown at once, in the order they are turned on.
const OBJECT_COLORS = ['#f472b6', '#facc15', '#22d3ee', '#a3e635', '#fb923c', '#c084fc', '#f87171', '#34d399'];

// The Hero Path holds one point about every 6 seconds of play (153,600 points fill 256 hours). Playback speeds are
// points per second; 1x plays a minute of the journey each second.
const HERO_SECONDS = 6, HERO_SPEEDS = [1, 5, 20, 60, 200], HERO_BASE = 10, HERO_RECENT = 600;
const MARKER_SCALE = { small: 0.8, normal: 1, large: 1.3 };
const clock = s => Math.floor(s / 3600) + ':' + String(Math.floor(s / 60) % 60).padStart(2, '0');

// Region names (api_map.regions) over the overview, fainter as the map comes closer. Returns the boxes they
// take; draws them only when asked, so place names can keep clear of them before the markers are drawn.
function regionNames(ctx, map, zoom, draw) {
  const data = regionNames.data, boxes = [];
  if (!data) return boxes;
  const px = zoom <= 0 ? 15 : zoom <= 1 ? 19 : 22;
  ctx.save();
  ctx.font = '600 ' + px + 'px "Segoe UI", system-ui, sans-serif';
  ctx.textAlign = 'center';
  ctx.textBaseline = 'middle';
  if ('letterSpacing' in ctx) ctx.letterSpacing = '3px';
  for (const r of data.regions) {
    if (r.layer !== data.layer()) continue;
    const pt = map.latLngToContainerPoint([-r.z, r.x]), text = r.name.toUpperCase();
    const half = ctx.measureText(text).width / 2 + 4;
    boxes.push([pt.x - half, pt.y - px / 2 - 2, pt.x + half, pt.y + px / 2 + 2]);
    if (!draw) continue;
    ctx.lineWidth = 4;
    ctx.strokeStyle = 'rgba(0, 0, 0, ' + (zoom <= 1 ? 0.55 : 0.4) + ')';
    ctx.strokeText(text, pt.x, pt.y);
    ctx.fillStyle = 'rgba(255, 244, 214, ' + (zoom <= 1 ? 0.85 : 0.55) + ')';
    ctx.fillText(text, pt.x, pt.y);
  }
  ctx.restore();
  return boxes;
}

const iconImages = new Map();
function iconImage(url, redraw) {
  let img = iconImages.get(url);
  if (!img) {
    img = new Image();
    img.onload = redraw;
    img.src = url;
    iconImages.set(url, img);
  }
  return img;
}

Companion.page('map', {
  title: 'Compendium', order: 4,
  render({ get, post, h, withToken, stale }) {
    const svgIcon = body => {
      const el = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
      el.setAttribute('viewBox', '0 0 24 24');
      el.innerHTML = body;   // fixed strings from RAIL_ICONS only
      return el;
    };
    const status = h('span', { role: 'status' });
    const pickPath = Companion.pickPath;
    const curtainText = h('div', null, 'Reading the map…');
    const curtain = h('div', { class: 'cm-loading' }, h('div', { class: 'cm-loading-box' }, h('img', { src: 'icon.svg', alt: '' }), curtainText));
    const choose = h('button', { onclick: async () => {
      try {
        const path = await pickPath('romfs', 'the romfs folder of your TotK Recomp install');
        if (path && !stale()) open({ folder: path });
      } catch (e) { status.textContent = e.message; }
    } }, 'Choose RomFS…');
    // Offered after a failed ZGW load: opens vanilla for this session and keeps the stored choice.
    const vanillaButton = h('button', { hidden: true, onclick: () => open({ source: 'vanilla', remember: false }) }, 'Open vanilla map');
    const root = h('div', { class: 'cm' }, h('main', { class: 'cm-stage' }, curtain));
    let seq = 0, dispose = () => {}, keepId = null, keepTab = null;
    async function open(request) {
      const current = ++seq;
      const text = request.zgw || request.source === 'zgw' ? 'Reading vanilla and ZGW map data…' : 'Reading vanilla map…';
      status.textContent = text;
      curtainText.textContent = text;
      choose.disabled = true;
      vanillaButton.hidden = true;
      try {
        const data = await post('/api/map/open', request);
        const prefs = await get('/api/map/prefs').catch(() => ({ story: 'after' }));
        const marks = (await get('/api/map/marks').catch(() => ({ marks: {} }))).marks;
        if (stale() || current !== seq) return;   // a late answer for an older choice is dropped
        dispose();
        status.textContent = (data.source === 'ZGW' ? 'Vanilla + ZGW' : 'Vanilla') + ' · English pack ' + data.version +
          ' · ' + data.markers.length + ' places';
        dispose = show(data, prefs, marks);
      } catch (e) {
        if (current === seq) {
          // The working map stays; only the message changes.
          status.textContent = e.message;
          vanillaButton.hidden = !/ZGW/.test(e.message);
          if (!root.querySelector('.cm-map'))
            root.replaceChildren(h('div', { class: 'cm-start' }, h('h1', null, 'Compendium'), h('p', null, e.message), h('div', { class: 'row' }, choose, vanillaButton)));
        }
      } finally { choose.disabled = false; }
    }

    function show(data, prefs, marks) {
      const args = new URLSearchParams(location.hash.split('?')[1] || '');
      const keep = (key, value) => post('/api/map/prefs', { [key]: value }).catch(() => {});
      const known = new Set(MapIcons.groups.flatMap(g => g.items.map(i => i.cat)));
      const enabled = new Set((prefs.cats || MapIcons.defaults).filter(c => known.has(c)));
      const collapsed = new Set(prefs.collapsed || []);
      const st = { layer: 'G', tab: keepTab || 'filters', drawer: true, hideDone: !!prefs.hide_done, labels: prefs.labels !== false,
        hero: !!prefs.hero, selected: null, stack: null, hovered: null, flags: {}, found: new Set(), places: null, heroPoints: null,
        book: null, quests: null, outfits: null, position: null, questFilter: 'all', questOpen: null, outfitFilter: 'all',
        objects: null, objShown: new Map(), objGroup: 'all',
        heroCursor: null, heroPlaying: false, heroSpeed: 20, heroDir: 1, heroFollow: true, heroAutoLayer: true, heroRecent: false,
        deaths: prefs.deaths !== false, paths: prefs.paths !== false, size: prefs.size || 'normal', trailShown: true, liveLayer: true,
        player: null, trail: [], live: false, follow: true, search: '', temple: null, floor: null, worldView: null, worldLayer: 'G', templeGeo: null };
      keepTab = null;

      // Map data choice, story state, save, slot: the Save tool. They stay alive across tab changes.
      const source = h('select', { 'aria-label': 'Map data', onchange: async () => {
        const value = source.value;
        source.value = data.source === 'ZGW' ? 'zgw' : 'vanilla';   // the shown map stays until the new one loads
        keepId = st.selected ? st.selected.id : null;
        keepTab = st.tab;
        if (value === 'pick' || value === 'picktkcl') {
          try {
            const path = value === 'pick' ? await pickPath('zgw', 'the romfs folder inside the ZGW mod')
              : await pickPath('zgwtkcl', 'the ZGW .tkcl file');
            if (path && !stale()) open({ zgw: path });
          } catch (e) { status.textContent = e.message; }
        } else open({ source: value });
      } }, h('option', { value: 'vanilla' }, 'Vanilla map data'),
        data.zgw_folder ? h('option', { value: 'zgw' }, 'Vanilla + ZGW') : null,
        h('option', { value: 'pick' }, 'Add ZGW from its romfs folder…'),
        h('option', { value: 'picktkcl' }, 'Add ZGW from its .tkcl file (TKMM)…'));
      source.value = data.source === 'ZGW' ? 'zgw' : 'vanilla';
      // Regions whose map art changes with a regional quest. The game picks per save from the save's flags
      // (data.story_flags, read with the chosen save); the player can also show the whole map before or after.
      const story = h('select', { 'aria-label': 'Story state', disabled: !data.stories.length, onchange: () => {
        keep('story', story.value);
        drawTiles();
      } }, data.story_flags.length ? h('option', { value: 'save' }, 'Map as the chosen save shows it') : null,
        h('option', { value: 'after' }, 'Map after the regional quests'),
        h('option', { value: 'before' }, 'Map before the regional quests'));
      story.value = prefs.story === 'save' && !data.story_flags.length ? 'after' : prefs.story || 'save';
      // The tiles' story: a letter per story flag (A set, B clear; unknown counts as set) with a save, else after.
      const storyParam = () => story.value !== 'save' ? story.value : !st.story ? 'after' :
        'save:' + data.story_flags.map(f => st.story[f] === false ? 'B' : 'A').join('');
      const progress = h('select', { 'aria-label': 'Save or backup', onchange: () => { slot.replaceChildren(); loadFlags(); } },
        h('option', { value: '' }, 'No save selected'));
      const slot = h('select', { 'aria-label': 'Save slot', hidden: true, onchange: () => loadFlags() });
      const saveNote = h('small', { class: 'dim' });
      const heroNote = h('small', { class: 'dim' });
      const liveNote = h('small', { class: 'dim' });
      const importNote = h('small', { class: 'dim', role: 'status' });
      // The old ZGW-based map's progress and preferences come in only from a file the player picks.
      const importButton = h('button', { onclick: async () => {
        try {
          const path = await pickPath('mapstate', "the old map's map-progress.json");
          if (!path || stale()) return;
          const r = await post('/api/map/legacy', { path });
          if (stale()) return;
          if (r.already) importNote.textContent = 'This file was already imported.';
          else importNote.textContent = 'Imported ' + r.marks + ' marks and ' + r.prefs + ' settings from the old map.' +
            (r.pending ? ' ' + r.pending + ' marks wait for places this map does not show yet.' : '');
          if (!r.already) { keepTab = st.tab; open({ source: data.source === 'ZGW' ? 'zgw' : 'vanilla', remember: false }); }
        } catch (e) { importNote.textContent = e.message; }
      } }, 'Import old map progress…');

      // Layout.
      const panel = h('div', { class: 'cm-map', 'aria-label': 'World map' });
      const drawerBody = h('div', { class: 'cm-drawer-body' });
      const drawerTitle = h('h2');
      const drawer = h('aside', { class: 'cm-drawer', 'aria-label': 'Map tool' },
        h('header', { class: 'cm-drawer-head' }, drawerTitle,
          h('button', { class: 'cm-icon-btn', title: 'Collapse panel', 'aria-label': 'Collapse panel', onclick: () => { st.drawer = false; layout(); } }, '✕')),
        drawerBody);
      const railStat = h('div', { class: 'cm-rail-stat', title: 'Markers in view' }, '0');
      const railButtons = Object.keys(MAP_TABS).map(tab => h('button', { class: 'cm-rail-btn', 'data-tab': tab, title: MAP_TABS[tab][1],
        'aria-label': MAP_TABS[tab][1], onclick: () => { st.drawer = !(st.drawer && st.tab === tab); st.tab = tab; layout(); } },
        svgIcon(RAIL_ICONS[tab]), h('span', null, MAP_TABS[tab][2])));
      const rail = h('nav', { class: 'cm-rail', 'aria-label': 'Map tools' }, ...railButtons, h('div', { class: 'cm-rail-spacer' }), railStat);
      const layerButtons = MAP_LAYERS.map(([key, name]) => h('button', { class: 'cm-layer-btn', role: 'tab', 'data-layer': key,
        onclick: () => setLayer(key) }, name));
      const temples = data.temples || [];
      if (temples.length) layerButtons.push(h('button', { class: 'cm-layer-btn', role: 'tab', 'data-layer': 'T',
        title: "The temples' floor maps", onclick: () => setTemple(st.temple) }, 'Temples'));
      const templeBar = h('div', { class: 'cm-temple-bar', hidden: true });
      const liveDot = h('span', { class: 'cm-dot' });
      const saveDot = h('span', { class: 'cm-dot' });
      const saveLabel = h('span', null, 'Choose save');
      const hideButton = h('button', { class: 'cm-pill', onclick: () => setHideDone(!st.hideDone) }, 'Hide done');
      const liveButton = h('button', { class: 'cm-pill', title: 'Follow the live position from the game', onclick: () => setLive(!st.live) }, liveDot, 'Live');
      const saveButton = h('button', { class: 'cm-pill', title: 'Choose the save whose progress the map shows',
        onclick: () => { st.tab = 'sync'; st.drawer = true; layout(); } }, saveDot, saveLabel);
      const coords = h('div', { class: 'cm-coords', title: 'Position as the game shows it (X, north)' }, '—');
      const detail = h('section', { class: 'cm-detail', hidden: true, 'aria-label': 'Place details' });
      const tip = h('div', { class: 'cm-tip', hidden: true });
      let map;
      const stage = h('main', { class: 'cm-stage' }, panel,
        h('div', { class: 'cm-float-tr' }, h('div', { class: 'cm-layers', role: 'tablist', 'aria-label': 'Map layers' }, ...layerButtons),
          templeBar, h('div', { class: 'cm-quick' }, liveButton, saveButton, hideButton)),
        h('div', { class: 'cm-float-br' }, coords, h('div', { class: 'cm-zoom' },
          h('button', { title: 'Zoom in', 'aria-label': 'Zoom in', onclick: () => map.zoomIn() }, '+'),
          h('button', { title: 'Zoom out', 'aria-label': 'Zoom out', onclick: () => map.zoomOut() }, '−'))),
        detail, tip);
      root.replaceChildren(rail, drawer, stage);

      // The map. Same world axes and origin as complete-map.js STOCK_CRS. At zoom 2 a 1000-unit cell is 250 CSS
      // pixels; zoom 5 draws the game's sharpest map images (api_map.ZOOMS) at 2000 pixels a cell.
      const crs = L.Util.extend({}, L.CRS.Simple, { transformation: new L.Transformation(1/16, 375, -1/16, 312.5) });
      const bounds = [[-5000, -6000], [5000, 6000]];
      map = L.map(panel, { crs, minZoom: 0, maxZoom: 6, maxBounds: bounds, zoomControl: false, attributionControl: false,
        zoomSnap: 0.5 }).setView([0, 0], 1);
      const observer = new ResizeObserver(() => map.invalidateSize());
      observer.observe(panel);
      const at = p => [-p.z, p.x];
      // A world position inside a temple, in the temple's own coordinates with its floor (map_temples: the scene is
      // turned by yaw and moved to place; the smallest floor box holding the point names the floor), or null. heading
      // is a map angle and turns with the temple.
      function templeAt(p) {
        if (!st.templeGeo || !Number.isFinite(p.y)) return null;
        for (const [id, g] of Object.entries(st.templeGeo)) {
          if (!g.place) continue;
          const c = Math.cos(g.place.yaw), s = Math.sin(g.place.yaw), dx = p.x - g.place.x, dz = p.z - g.place.z;
          const x = dx * c + dz * s, y = p.y - g.place.y, z = -dx * s + dz * c;
          let best = null;
          for (const b of g.boxes) {
            const bx = x - b[0], bz = z - b[2], bc = Math.cos(b[3]), bs = Math.sin(b[3]), size = b[4] * b[5] * b[6];
            if (Math.abs(bx * bc - bz * bs) <= b[4] && Math.abs(y - b[1]) <= b[5] && Math.abs(bx * bs + bz * bc) <= b[6] &&
                !(best && best.size <= size)) best = { size, floor: b[7] };
          }
          if (best) return { temple: id, floor: best.floor, x, y, z, heading: (p.heading || 0) - g.place.yaw };
        }
        return null;
      }
      // The world position of a marker, or of a point in the current view: on a temple floor through the temple's
      // placement, elsewhere as it is.
      function worldOf(p, layer = st.layer, temple = st.temple) {
        return layer === 'T' ? templeToWorld(((st.templeGeo || {})[temple] || {}).place, p) : p;
      }
      // Where a world position shows in the current view: on its own layer as it is, on a temple floor in the
      // temple's coordinates when that floor holds it, else nowhere.
      function viewOf(p) {
        if (st.layer !== 'T') return p.layer === st.layer ? p : null;
        const t = templeAt(p);
        return t && t.temple === st.temple && t.floor === st.floor ? t : null;
      }
      // Show the view that holds a world position: its temple floor, or its layer.
      function showLayerOf(p) {
        const t = templeAt(p);
        if (t) setTemple(t.temple, t.floor);
        else if (p.layer !== st.layer) setLayer(p.layer);
        return viewOf(p);
      }
      let tiles;
      function drawTiles() {
        if (tiles) tiles.remove();
        if (st.layer === 'T') {
          const t = temples.find(x => x.id === st.temple), edge = [[-TEMPLE_EDGE, -TEMPLE_EDGE], [TEMPLE_EDGE, TEMPLE_EDGE]];
          const picture = floor => withToken('/api/map/temple?v=' + data.fingerprint + '&temple=' + encodeURIComponent(st.temple) +
            '&floor=' + encodeURIComponent(floor));
          tiles = L.layerGroup([t.outline ? L.imageOverlay(picture('Outline'), edge, { opacity: 0.3 }) : null,
            L.imageOverlay(picture(st.floor), edge)].filter(Boolean)).addTo(map);
          return;
        }
        tiles = L.tileLayer(withToken('/api/map/tile?v=' + data.fingerprint + '&story=' + storyParam() + '&cell=' + st.layer + '/{z}/{x}/{y}'),
          { tileSize: 250, bounds, noWrap: true, minNativeZoom: 2, maxNativeZoom: 5, maxZoom: 6 }).addTo(map);
        tiles.bringToBack();
      }

      regionNames.data = { regions: data.regions || [], layer: () => st.layer };
      // One name per place and layer, the most important kinds first.
      const named = new Map();
      for (const m of data.markers) {
        const zoom = labelZoom(m.kind), key = m.layer + '|' + m.name;
        if (zoom !== undefined && !(named.get(key)?.zoom <= zoom)) named.set(key, { name: m.name, x: m.x, z: m.z, layer: m.layer, zoom });
      }
      const namesByLayer = {};
      for (const p of [...named.values()].sort((a, b) => a.zoom - b.zoom)) (namesByLayer[p.layer] ||= []).push(p);

      // Progress: the player's own mark wins over the save. The save's verdict per place comes from its track
      // (api_map.TRACKS, map_places.state); a place without one is only ever marked by hand.
      // Quest markers: where each quest starts and, for a quest in progress, where its current step leads.
      let questMarkers = [];
      function buildQuestMarkers() {
        questMarkers = [];
        if (!st.book) return;
        const catOf = Object.fromEntries(QUEST_CATS.map(([k, c]) => [k, c]));
        for (const q of st.book.quests.quests) {
          const p = q.start.points[0];
          if (p) questMarkers.push({ id: 'Quest/' + q.id, name: q.name, cat: catOf[q.category], kind: 'Quest', quest: q.id,
            sub: q.region || '', x: p[0], y: p[1], z: p[2], layer: p[3] });
          const s = st.quests && st.quests[q.id];
          const step = s && s[0] === 'active' && q.steps.find(x => x.name === s[1]);
          if (step) step.points.forEach((pt, i) => questMarkers.push({ id: 'Objective/' + q.id + '/' + i, name: q.name, cat: 'Quest Objective',
            kind: 'Objective', quest: q.id, sub: (step.text.split('\n')[0] || '').slice(0, 90), x: pt[0], y: pt[1], z: pt[2], layer: pt[3] }));
        }
      }
      const all = () => (st.places ? data.markers.concat(st.places) : data.markers).concat(questMarkers);
      const marked = m => Object.prototype.hasOwnProperty.call(marks, m.id);
      const questState = id => st.quests && st.quests[id] ? st.quests[id][0] : null;
      const done = m => marked(m) ? marks[m.id] : m.quest ? questState(m.quest) === 'done' : st.flags[m.id] === true;
      // [done, not done] in the words of the flag behind the place.
      const VERBS = [[/^DungeonState\./, 'Cleared', 'Not found yet'], [/^ArrivalPointState\./, 'Lit', 'Not lit yet'],
        [/^IsOpenCannon\./, 'Unlocked', 'Not unlocked yet'], [/^IsVisitLocation\./, 'Visited', 'Not visited yet'],
        [/^IsAppearKorok\.|^KorokCarryProgress\./, 'Seed found', 'Seed not found yet'],
        [/^IsDefeatBossEnemy\./, 'Defeated', 'Not defeated yet'], [/^IsGetCaveMasterMedal\./, 'Bubbulfrog caught', 'Bubbulfrog not caught yet'],
        [/^IsFindTreasureMap\./, 'Treasure found', 'Treasure not found yet'], [/IsOwned$/, 'Schematic owned', 'Schematic not owned yet'],
        [/^RecycleBoxData\./, 'Used', 'Not used yet'], [/^IsAppear_/, 'Met', 'Not met yet'], [/^Complete_/, 'Memory seen', 'Memory not seen yet'],
        [/_Generation$/, 'Read', 'Not read yet'], [/^Step_/, 'Temple cleared', 'Temple not cleared yet']];
      const verbs = m => {
        if (!m.track) return null;
        if (m.track[0] === 'guid' || m.track[0] === 'armor') return m.cat === 'Hudson Sign' ? ['Fixed', 'Not fixed yet'] : ['Opened', 'Not opened yet'];
        const v = VERBS.find(r => r[0].test(m.track[1]));
        return v ? [v[1], v[2]] : ['Done', 'Not done yet'];
      };
      const visit = m => {
        if (marked(m)) return marks[m.id] ? 'Marked done' : 'Marked not done';
        if (m.quest) return !progress.value ? 'Choose a save to see its progress' : QUEST_STATES[questState(m.quest)] || 'This save does not say';
        const v = verbs(m);
        if (!v) return 'The save does not record this; mark it yourself';
        if (!progress.value) return 'Choose a save to see its progress';
        if (st.found.has(m.id)) return 'Found, not cleared yet';
        return st.flags[m.id] === true ? v[0] + ' in this save' : st.flags[m.id] === false ? v[1] : 'This save does not say';
      };
      // A temple floor shows all of its places; the category filters are for the world map.
      const shown = m => m.layer === st.layer && (m.layer === 'T' ? m.temple === st.temple && m.floor === st.floor : enabled.has(m.cat)) &&
        !(st.hideDone && done(m));

      // Drawing.
      let hits = [];
      const canvas = new MapCanvas((ctx, m, size) => {
        const zoom = m.getZoom(), pad = 40;
        const inView = pt => pt.x >= -pad && pt.y >= -pad && pt.x <= size.x + pad && pt.y <= size.y + pad;
        ctx.lineCap = ctx.lineJoin = 'round';
        // Place names under their places, decluttered: a name that would overlap one drawn before it is left out.
        if (st.labels) {
          const boxes = [];
          ctx.textAlign = 'center';
          ctx.textBaseline = 'middle';
          // Region names keep their room; they are drawn over the markers below.
          if (zoom <= 2) boxes.push(...regionNames(ctx, m, zoom, false));
          for (const p of namesByLayer[st.layer] || []) {
            if (p.zoom > zoom) continue;
            const pt = m.latLngToContainerPoint(at(p));
            if (pt.x < -100 || pt.y < -20 || pt.x > size.x + 100 || pt.y > size.y + 20) continue;
            const major = p.zoom <= 1, px = major ? (zoom <= 1 ? 12.5 : 14) : 11.5;
            ctx.font = (major ? '700 ' : '500 ') + px + 'px "Segoe UI", system-ui, sans-serif';
            const half = ctx.measureText(p.name).width / 2 + 3, y = pt.y + 10 + px / 2;
            const box = [pt.x - half, y - px / 2 - 2, pt.x + half, y + px / 2 + 2];
            if (boxes.some(b => box[0] < b[2] && box[2] > b[0] && box[1] < b[3] && box[3] > b[1])) continue;
            boxes.push(box);
            ctx.lineWidth = 3.2;
            ctx.strokeStyle = 'rgba(0, 0, 0, 0.82)';
            ctx.strokeText(p.name, pt.x, y);
            ctx.fillStyle = major ? 'rgba(245, 224, 152, 0.95)' : 'rgba(232, 238, 234, 0.88)';
            ctx.fillText(p.name, pt.x, y);
          }
        }
        // The Hero Path: broken after every warp point (the game marks the last point before fast travel) and at
        // every change of layer; only the shown layer's parts. A dark casing under a green line. During playback the
        // line ends at the playback head, drawn as an arrow between two points; deaths are red crosses.
        if (st.hero && st.heroPoints && st.heroPoints.length) {
          const pts = st.heroPoints, end = st.heroCursor === null ? pts.length - 1 : Math.floor(st.heroCursor);
          const from = st.heroRecent ? Math.max(0, end - HERO_RECENT) : 0;
          ctx.beginPath();
          let pen = false, warped = false;
          for (let i = from; i <= end; i++) {
            const [x, z, lay, warp] = pts[i];
            if (lay !== st.layer) { pen = false; warped = !!warp; continue; }
            const pt = m.latLngToContainerPoint([-z, x]);
            if (!pen || warped) ctx.moveTo(pt.x, pt.y); else ctx.lineTo(pt.x, pt.y);
            pen = true;
            warped = !!warp;
          }
          ctx.strokeStyle = 'rgba(5, 46, 22, 0.78)'; ctx.lineWidth = zoom >= 4 ? 6 : 5; ctx.stroke();
          ctx.strokeStyle = 'rgba(74, 222, 128, 0.92)'; ctx.lineWidth = zoom >= 4 ? 3 : 2.3; ctx.stroke();
          if (st.deaths) {
            ctx.strokeStyle = '#ef4444'; ctx.lineWidth = 2.6;
            for (let i = from; i <= end; i++) {
              const p = pts[i];
              if (!p[4] || p[2] !== st.layer) continue;
              const pt = m.latLngToContainerPoint([-p[1], p[0]]);
              if (!inView(pt)) continue;
              ctx.beginPath(); ctx.arc(pt.x, pt.y, 6.5, 0, Math.PI * 2); ctx.fillStyle = 'rgba(0, 0, 0, 0.6)'; ctx.fill();
              ctx.beginPath(); ctx.moveTo(pt.x - 3.5, pt.y - 3.5); ctx.lineTo(pt.x + 3.5, pt.y + 3.5);
              ctx.moveTo(pt.x + 3.5, pt.y - 3.5); ctx.lineTo(pt.x - 3.5, pt.y + 3.5); ctx.stroke();
            }
          }
          const head = heroHead();
          if (head && head.layer === st.layer) {
            const pt = m.latLngToContainerPoint([-head.z, head.x]);
            if (st.heroCursor === null) {
              ctx.beginPath(); ctx.arc(pt.x, pt.y, 7, 0, Math.PI * 2);
              ctx.fillStyle = '#4ade80'; ctx.fill(); ctx.lineWidth = 2; ctx.strokeStyle = '#052e16'; ctx.stroke();
            } else {
              ctx.save(); ctx.translate(pt.x, pt.y); ctx.rotate(head.heading);
              ctx.beginPath(); ctx.moveTo(0, -11); ctx.lineTo(8.5, 8); ctx.lineTo(0, 3.5); ctx.lineTo(-8.5, 8); ctx.closePath();
              ctx.fillStyle = '#4ade80'; ctx.fill(); ctx.lineWidth = 2.2; ctx.strokeStyle = '#052e16'; ctx.stroke();
              ctx.restore();
            }
          }
        }
        // Where the chosen slot was saved.
        const saved = st.position && viewOf(savedAt());
        if (saved) {
          const pt = m.latLngToContainerPoint(at(saved));
          ctx.beginPath(); ctx.moveTo(pt.x, pt.y); ctx.lineTo(pt.x - 9, pt.y - 15); ctx.lineTo(pt.x + 9, pt.y - 15); ctx.closePath();
          ctx.fillStyle = '#facc15'; ctx.fill(); ctx.lineWidth = 2; ctx.strokeStyle = '#422006'; ctx.stroke();
          ctx.font = '700 10px "Segoe UI", system-ui, sans-serif'; ctx.textAlign = 'center';
          ctx.lineWidth = 3; ctx.strokeStyle = '#000'; ctx.strokeText('SAVED HERE', pt.x, pt.y - 21);
          ctx.fillStyle = '#fde68a'; ctx.fillText('SAVED HERE', pt.x, pt.y - 21);
        }
        // Korok puzzle paths (the flower trail, the race from its start block, the friend to carry): the selected or
        // hovered place's always, every shown one's from zoom 4.
        const pathOf = mk => {
          if (!mk || !mk.path || mk.layer !== st.layer) return;
          ctx.beginPath();
          mk.path.forEach(([x, z], i) => { const pt = m.latLngToContainerPoint([-z, x]); if (i) ctx.lineTo(pt.x, pt.y); else ctx.moveTo(pt.x, pt.y); });
          ctx.setLineDash([6, 5]);
          ctx.strokeStyle = 'rgba(0, 0, 0, 0.6)'; ctx.lineWidth = 4; ctx.stroke();
          ctx.strokeStyle = 'rgba(190, 242, 100, 0.95)'; ctx.lineWidth = 2; ctx.stroke();
          ctx.setLineDash([]);
          const start = m.latLngToContainerPoint([-mk.path[0][1], mk.path[0][0]]);
          ctx.beginPath(); ctx.arc(start.x, start.y, 4, 0, Math.PI * 2);
          ctx.fillStyle = '#bef264'; ctx.fill(); ctx.lineWidth = 1.5; ctx.strokeStyle = '#1a2e05'; ctx.stroke();
        };
        if (zoom >= 4 && st.paths) for (const mk of st.places || []) if (mk.path && shown(mk) && mk !== st.selected && mk !== st.hovered) pathOf(mk);
        pathOf(st.selected); if (st.hovered !== st.selected) pathOf(st.hovered);
        // Compendium entries the Objects tab shows: small dots in the entry's colour.
        for (const [actor, color] of st.objShown) {
          const o = st.objects && st.objects.find(x => x.actor === actor);
          if (!o) continue;
          ctx.fillStyle = color; ctx.strokeStyle = 'rgba(0, 0, 0, 0.75)'; ctx.lineWidth = 1.2;
          const r = zoom >= 4 ? 4.5 : zoom >= 2 ? 3.5 : 2.5;
          for (const [x, z, lay] of o.points) {
            if (lay !== st.layer) continue;
            const pt = m.latLngToContainerPoint([-z, x]);
            if (!inView(pt)) continue;
            ctx.beginPath(); ctx.arc(pt.x, pt.y, r, 0, Math.PI * 2); ctx.fill(); ctx.stroke();
          }
        }
        // Markers. Selected and hovered ones grow; ZGW chests not yet done get a gold ring; done ones fade with a check.
        const scale = (zoom <= 1 ? 0.8 : zoom <= 2 ? 0.92 : zoom >= 5 ? 1.15 : 1.02) * (MARKER_SCALE[st.size] || 1);
        const next = [];
        let count = 0;
        const drawOne = mk => {
          const pt = m.latLngToContainerPoint(at(mk));
          if (!inView(pt)) return;
          count++;
          const isSel = st.selected === mk, isHov = st.hovered === mk, isDone = done(mk);
          const r = 11 * scale * (isSel || isHov ? 1.25 : 1);
          if (isSel) {
            ctx.beginPath(); ctx.arc(pt.x, pt.y, r * 1.55, 0, Math.PI * 2);
            ctx.fillStyle = 'rgba(250, 204, 21, 0.25)'; ctx.fill(); ctx.lineWidth = 2.5; ctx.strokeStyle = '#fde047'; ctx.stroke();
          } else if (mk.cat === 'ZGW Custom Chest' && !isDone) {
            ctx.beginPath(); ctx.arc(pt.x, pt.y, r * 1.3, 0, Math.PI * 2);
            ctx.fillStyle = 'rgba(230, 198, 103, 0.2)'; ctx.fill(); ctx.lineWidth = 1.4; ctx.strokeStyle = 'rgba(243, 214, 125, 0.8)'; ctx.stroke();
          }
          const img = iconImage(MapIcons.meta(mk.cat).url, () => canvas.schedule());
          ctx.globalAlpha = isDone && !isSel ? 0.45 : 1;
          if (img.complete && img.naturalWidth) ctx.drawImage(img, pt.x - r, pt.y - r, r * 2, r * 2);
          else { ctx.beginPath(); ctx.arc(pt.x, pt.y, r * 0.7, 0, Math.PI * 2); ctx.fillStyle = MapIcons.meta(mk.cat).color; ctx.fill(); }
          ctx.globalAlpha = 1;
          if (!isDone && st.found.has(mk.id) && !marked(mk)) {
            ctx.beginPath(); ctx.arc(pt.x + r * 0.72, pt.y + r * 0.68, 4.5, 0, Math.PI * 2);
            ctx.fillStyle = '#f59e0b'; ctx.fill(); ctx.lineWidth = 1.3; ctx.strokeStyle = '#451a03'; ctx.stroke();
          }
          if (isDone) {
            const bx = pt.x + r * 0.72, by = pt.y + r * 0.68;
            ctx.beginPath(); ctx.arc(bx, by, 5.5, 0, Math.PI * 2);
            ctx.fillStyle = '#16a34a'; ctx.fill(); ctx.lineWidth = 1.3; ctx.strokeStyle = '#052e16'; ctx.stroke();
            ctx.beginPath(); ctx.moveTo(bx - 2.8, by + 0.1); ctx.lineTo(bx - 0.7, by + 2.2); ctx.lineTo(bx + 3, by - 2);
            ctx.strokeStyle = '#fff'; ctx.lineWidth = 1.6; ctx.stroke();
          }
          next.push({ mk, x: pt.x, y: pt.y, r: Math.max(12, r) });
        };
        for (const mk of all()) if (mk !== st.selected && shown(mk)) drawOne(mk);
        if (st.selected && st.selected.layer === st.layer) drawOne(st.selected);   // on top, even when filtered out
        if (st.labels && zoom <= 2) regionNames(ctx, m, zoom, true);
        hits = next;
        railStat.textContent = String(count);
        // The live position: its recent trail and an arrow in the direction of travel.
        const me = st.live && st.player ? viewOf(st.player) : null;
        if (me) {
          if (st.trailShown && st.trail.length > 1) {
            ctx.beginPath();
            let pen = false;
            for (const p of st.trail) {
              const v = viewOf(p);
              if (!v) { pen = false; continue; }
              const pt = m.latLngToContainerPoint(at(v));
              if (pen) ctx.lineTo(pt.x, pt.y); else ctx.moveTo(pt.x, pt.y);
              pen = true;
            }
            ctx.strokeStyle = 'rgba(56, 189, 248, 0.78)'; ctx.lineWidth = 3; ctx.stroke();
          }
          const lp = m.latLngToContainerPoint(at(me));
          ctx.beginPath(); ctx.arc(lp.x, lp.y, 17, 0, Math.PI * 2);
          ctx.fillStyle = 'rgba(56, 189, 248, 0.24)'; ctx.fill(); ctx.lineWidth = 2.2; ctx.strokeStyle = '#38bdf8'; ctx.stroke();
          ctx.save(); ctx.translate(lp.x, lp.y); ctx.rotate(me.heading || 0);
          ctx.beginPath(); ctx.moveTo(0, -11); ctx.lineTo(8.5, 8); ctx.lineTo(0, 3.5); ctx.lineTo(-8.5, 8); ctx.closePath();
          ctx.fillStyle = '#22d3ee'; ctx.fill(); ctx.lineWidth = 2.2; ctx.strokeStyle = '#fff'; ctx.stroke();
          ctx.restore();
          ctx.font = '700 11px "Segoe UI", system-ui, sans-serif'; ctx.textAlign = 'center';
          ctx.lineWidth = 3; ctx.strokeStyle = '#000'; ctx.strokeText('LIVE', lp.x, lp.y - 21);
          ctx.fillStyle = '#7dd3fc'; ctx.fillText('LIVE', lp.x, lp.y - 21);
        }
      }).addTo(map);
      const redraw = () => canvas.schedule();

      function hitsAt(pt) {
        return hits.map(t => ({ mk: t.mk, d: Math.hypot(pt.x - t.x, pt.y - t.y), r: t.r }))
          .filter(t => t.d <= t.r).sort((a, b) => a.d - b.d).map(t => t.mk);
      }
      map.on('mousemove', e => {
        coords.textContent = gamePosition(worldOf({ x: e.latlng.lng, z: -e.latlng.lat })) || '—';
        const found = hitsAt(e.containerPoint);
        const mk = found[0] || null;
        panel.style.cursor = mk ? 'pointer' : '';
        if (mk !== st.hovered) { st.hovered = mk; redraw(); }
        if (mk) {
          tip.replaceChildren(h('strong', null, mk.name), h('span', null, (mk.sub || mk.cat) + (found.length > 1 ? ' · ' + (found.length - 1) + ' more here' : '')));
          tip.style.left = (e.containerPoint.x + 16) + 'px';
          tip.style.top = (e.containerPoint.y + 12) + 'px';
          tip.hidden = false;
        } else tip.hidden = true;
      });
      map.on('mouseout', () => { tip.hidden = true; if (st.hovered) { st.hovered = null; redraw(); } });
      map.on('click', e => {
        const found = hitsAt(e.containerPoint);
        if (found.length > 1) { st.stack = found; st.selected = null; renderDetail(); redraw(); }
        else if (found.length === 1) select(found[0], false);
        else if (st.selected || st.stack) { st.selected = null; st.stack = null; renderDetail(); redraw(); }
      });

      // The detail card: one place, or the list of places under the click.
      const layerName = key => key === 'T' ? 'Temple' : (MAP_LAYERS.find(l => l[0] === key) || [key, key])[1];
      async function mark(m, value) {
        try {
          marks = (await post('/api/map/marks', { id: m.id, done: value })).marks;
        } catch (e) { detail.append(h('div', { class: 'bad' }, e.message)); return; }
        if (stale()) return;
        renderDetail(); renderDrawer(); redraw();
      }
      function renderDetail() {
        const close = h('button', { class: 'cm-icon-btn', title: 'Close', 'aria-label': 'Close',
          onclick: () => { st.selected = null; st.stack = null; renderDetail(); redraw(); } }, '✕');
        if (st.stack) {
          detail.replaceChildren(h('div', { class: 'cm-detail-head' }, h('div', { class: 'cm-grow' },
            h('h3', null, st.stack.length + ' places overlap here')), close),
            h('div', { class: 'cm-list' }, st.stack.map(m => row(m, () => select(m, false)))));
          detail.hidden = false;
          return;
        }
        const m = st.selected;
        if (!m) { detail.hidden = true; detail.replaceChildren(); return; }
        const isDone = done(m);
        const coordText = gamePosition(worldOf(m, m.layer, m.temple));
        const copy = h('button', { class: 'small', onclick: async () => {
          try { await navigator.clipboard.writeText(coordText); copy.textContent = 'Copied'; } catch (e) { copy.textContent = 'Copy failed'; }
        } }, 'Copy coordinates');
        detail.replaceChildren(
          h('div', { class: 'cm-detail-head' }, h('img', { class: 'cm-detail-icon', src: MapIcons.meta(m.cat).url, alt: '' }),
            h('div', { class: 'cm-grow' }, h('h3', null, m.name), h('div', { class: 'cm-row-sub' }, m.cat + ' · ' + layerName(m.layer))), close),
          h('div', { class: 'cm-badge ' + (isDone ? 'done' : st.found.has(m.id) && !marked(m) ? 'found' : 'open') }, (isDone ? '✓ ' : '○ ') + visit(m)),
          h('div', { class: 'cm-chips' }, m.sub ? h('span', { class: 'cm-chip' }, m.sub) : '',
            m.source === 'ZGW' ? h('span', { class: 'cm-chip zgw' }, 'Added by ZGW') : '',
            coordText ? h('span', { class: 'cm-chip mono', title: 'X, north and height, as the game shows them' }, coordText) : ''),
          h('div', { class: 'cm-actions' },
            h('button', { class: isDone ? '' : 'primary', onclick: () => mark(m, !isDone) }, isDone ? 'Mark as not done' : 'Mark as done'),
            marked(m) ? h('button', { class: 'small', title: 'Go back to what the save says', onclick: () => mark(m, null) }, 'Clear my mark') : '',
            m.quest ? h('button', { class: 'small', onclick: () => { st.questOpen = m.quest; st.tab = 'quests'; st.drawer = true; layout(); } }, 'Open in quests') : '',
            temples.some(t => t.location === m.location) && m.layer !== 'T' ?
              h('button', { class: 'small', onclick: () => setTemple(temples.find(t => t.location === m.location).id) }, 'Floor map') : '',
            coordText ? copy : '', m.quest ? '' : h('a', { class: 'btn small', href: '#/map?id=' + encodeURIComponent(m.id) }, 'Link to this place')));
        detail.hidden = false;
      }
      function row(m, onclick) {
        return h('button', { class: 'cm-row', onclick }, h('img', { src: MapIcons.meta(m.cat).url, alt: '' }),
          h('div', { class: 'cm-grow' }, h('div', { class: 'cm-row-title' }, m.name), h('div', { class: 'cm-row-sub' }, (m.sub ? m.sub + ' · ' : '') + m.cat + ' · ' + layerName(m.layer))),
          done(m) ? h('span', { class: 'cm-tag done' }, 'Done') : m.source === 'ZGW' ? h('span', { class: 'cm-tag zgw' }, 'ZGW') : '');
      }
      function select(m, center = true) {
        if (m.layer === 'T') setTemple(m.temple, m.floor);
        else if (m.layer !== st.layer) setLayer(m.layer);
        st.selected = m;
        st.stack = null;
        if (center) map.setView(at(m), Math.max(map.getZoom(), 3));
        renderDetail();
        redraw();
      }

      // The drawer's tools.
      function layout() {
        drawer.hidden = !st.drawer;
        for (const b of railButtons) b.classList.toggle('active', st.drawer && b.dataset.tab === st.tab);
        for (const b of layerButtons) {
          const on = b.dataset.layer === st.layer;
          b.classList.toggle('active', on);
          b.setAttribute('aria-selected', String(on));
        }
        renderTempleBar();
        hideButton.setAttribute('aria-pressed', String(st.hideDone));
        hideButton.classList.toggle('on', st.hideDone);
        liveButton.setAttribute('aria-pressed', String(st.live));
        liveButton.classList.toggle('on', st.live);
        liveDot.classList.toggle('live', st.live && !!st.player);
        saveDot.classList.toggle('ok', !!progress.value);
        saveLabel.textContent = progress.value ? progress.selectedOptions[0].textContent : 'Choose save';
        renderDrawer();
        map.invalidateSize();
      }
      function toggle(label, checked, onchange) {
        return h('label', { class: 'cm-toggle' }, h('span', null, label), h('input', { type: 'checkbox', checked, onchange: e => onchange(e.target.checked) }));
      }
      function renderDrawer() {
        if (!st.drawer) return;
        const title = MAP_TABS[st.tab][1];
        drawerTitle.textContent = title;
        const body = { filters: filtersTab, search: searchTab, progress: progressTab, quests: questsTab, outfits: outfitsTab, objects: objectsTab,
          hero: heroTab, live: liveTab, sync: syncTab, settings: settingsTab }[st.tab]();
        drawerBody.replaceChildren(...[body].flat().filter(Boolean));
      }
      function counts() {
        const out = new Map();
        for (const m of all()) {
          if (!out.has(m.cat)) out.set(m.cat, { total: 0, done: 0 });
          const c = out.get(m.cat);
          c.total++;
          if (done(m)) c.done++;
        }
        return out;
      }
      function setCats(list) {
        enabled.clear();
        for (const c of list) enabled.add(c);
        keep('cats', [...enabled]);
        renderDrawer();
        redraw();
      }
      function filtersTab() {
        const c = counts();
        // While the places are read every category is offered; ZGW's only while ZGW is on.
        const has = cat => c.has(cat) || (!st.places && (cat !== 'ZGW Custom Chest' || data.source === 'ZGW'));
        const groups = MapIcons.groups.map(g => {
          const items = g.items.filter(it => has(it.cat));
          if (!items.length) return null;
          const folded = collapsed.has(g.id);
          return h('div', { class: 'cm-group' },
            h('div', { class: 'cm-group-head' },
              h('button', { class: 'cm-link cm-group-name', 'aria-expanded': String(!folded), onclick: () => {
                if (folded) collapsed.delete(g.id); else collapsed.add(g.id);
                keep('collapsed', [...collapsed]);
                renderDrawer();
              } }, (folded ? '▸ ' : '▾ ') + g.label),
              h('span', null, h('button', { class: 'cm-link', onclick: () => setCats([...enabled, ...items.map(i => i.cat)]) }, 'All'),
                h('button', { class: 'cm-link', onclick: () => setCats([...enabled].filter(x => !items.some(i => i.cat === x))) }, 'None'))),
            folded ? null : h('div', { class: 'cm-cats' }, items.map(it => {
              const n = c.get(it.cat) || { total: 0, done: 0 };
              const on = enabled.has(it.cat);
              return h('button', { class: 'cm-cat' + (on ? ' on' : ''), 'aria-pressed': String(on),
                onclick: () => setCats(on ? [...enabled].filter(x => x !== it.cat) : [...enabled, it.cat]) },
                h('img', { src: it.url, alt: '' }), h('span', { class: 'cm-cat-name' }, it.cat),
                h('span', { class: 'cm-cat-count' + (n.total && n.done >= n.total ? ' all' : '') },
                  !st.places && !n.total ? '…' : n.done ? n.done + '/' + n.total : String(n.total)));
            })));
        });
        const present = MapIcons.groups.flatMap(g => g.items.map(i => i.cat)).filter(has);
        return [h('div', { class: 'cm-toolbar' },
          h('button', { class: 'small primary', onclick: () => setCats(MapIcons.defaults) }, 'Core'),
          h('button', { class: 'small', onclick: () => setCats(present) }, 'Show all'),
          h('button', { class: 'small', onclick: () => setCats([]) }, 'Hide all')),
          toggle('Hide done places', st.hideDone, setHideDone),
          toggle('Place names', st.labels, v => { st.labels = v; keep('labels', v); redraw(); }),
          ...groups];
      }
      function searchTab() {
        const results = h('div', { class: 'cm-list' });
        const input = h('input', { type: 'search', class: 'cm-input', placeholder: 'Search places, quests, armor and the compendium', 'aria-label': 'Search everything',
          value: st.search, oninput: () => { st.search = input.value; fill(); } });
        function fill() {
          const q = st.search.trim().toLowerCase();
          if (!q) {
            results.replaceChildren(h('p', { class: 'dim' }, 'Search any shrine, lightroot, tower, cave, town or landmark, a chest by its ' +
              'contents, a boss by its name, a korok by its puzzle, a quest, an armor piece or a compendium entry' +
              (st.places ? '.' : ' (still reading the places).')));
            return;
          }
          const has = text => text.toLowerCase().includes(q);
          const first = (a, b) => (b.name.toLowerCase().startsWith(q) - a.name.toLowerCase().startsWith(q)) || a.name.localeCompare(b.name);
          const found = all().filter(m => has(m.name + ' ' + m.cat + ' ' + (m.sub || ''))).sort(first);
          const quests = st.book ? st.book.quests.quests.filter(x => has(x.name + ' ' + (x.giver || '') + ' ' + (x.region || ''))).sort(first) : [];
          const pieces = st.book ? st.book.outfits.sets.flatMap(set => set.pieces).filter(x => has(x.name + ' ' + x.set + ' ' + (x.effect || ''))).sort(first) : [];
          const entries = st.objects ? st.objects.filter(o => has(o.name)).sort(first) : [];
          const head = (title, n, max) => h('div', { class: 'cm-group-head' }, h('span', { class: 'cm-group-name' }, title),
            h('span', { class: 'dim' }, n > max ? 'first ' + max + ' of ' + n : String(n)));
          const line = (title, sub, onclick, tag) => h('button', { class: 'cm-row', onclick }, h('div', { class: 'cm-grow' },
            h('div', { class: 'cm-row-title' }, title), h('div', { class: 'cm-row-sub' }, sub)), tag || '');
          const go = tab => { st.tab = tab; st.drawer = true; layout(); };
          results.replaceChildren(
            head('Places', found.length, 100), ...found.slice(0, 100).map(m => row(m, () => select(m))),
            quests.length ? head('Quests', quests.length, 30) : '', ...quests.slice(0, 30).map(x => line(x.name,
              [x.giver && 'From ' + x.giver, x.region].filter(Boolean).join(' · ') || 'Quest',
              () => { st.questOpen = x.id; st.questSearch = ''; st.questFilter = 'all'; go('quests'); },
              questState(x.id) === 'done' ? h('span', { class: 'cm-tag done' }, 'Done') : '')),
            pieces.length ? head('Armor', pieces.length, 30) : '', ...pieces.slice(0, 30).map(x => line(x.name, x.set + (x.effect ? ' · ' + x.effect : ''),
              () => { st.outfitSearch = x.name; st.outfitFilter = 'all'; go('outfits'); })),
            entries.length ? head('Compendium', entries.length, 30) : '', ...entries.slice(0, 30).map(o => line(o.name, o.group + ' · ' + o.points.length + ' placed',
              () => {
                if (!st.objShown.has(o.actor)) {
                  const used = new Set(st.objShown.values());
                  st.objShown.set(o.actor, OBJECT_COLORS.find(c => !used.has(c)) || OBJECT_COLORS[st.objShown.size % OBJECT_COLORS.length]);
                }
                go('objects'); redraw();
              })));
        }
        // The compendium entries are read on first use; a search asks for them once.
        if (!st.objects && !objectsLoading) objectsLoading = post('/api/map/objects', { v: data.fingerprint }).then(r => {
          if (stale()) return;
          st.objects = r.objects;
          if (st.tab === 'search') fill();
        }).catch(() => {}).finally(() => { objectsLoading = null; });
        fill();
        setTimeout(() => input.focus(), 0);
        return [input, results];
      }
      // Progress: per category, the places the save (or the player's marks) counts as done. Only categories whose
      // places the save records count; the others are listed by their totals.
      // Armor pieces of the outfits that the save has ever owned, and those raised to their highest level.
      function armorCount() {
        const own = st.outfits ? st.outfits.pieces : null;
        let total = 0, have = 0, full = 0;
        for (const set of st.book.outfits.sets) for (const p of set.pieces) {
          total++;
          const ever = own && own[p.id] ? own[p.id][0] : -1;
          if (ever >= 0) have++;
          if (ever >= 0 && ever >= p.levels.length - 1) full++;
        }
        return { total, have, full };
      }
      function progressTab() {
        const c = counts(), tracked = new Map();
        for (const m of all()) if (m.track || marked(m)) {
          if (!tracked.has(m.cat)) tracked.set(m.cat, { total: 0, done: 0, found: 0 });
          const t = tracked.get(m.cat);
          t.total++;
          if (done(m)) t.done++; else if (st.found.has(m.id)) t.found++;
        }
        let total = 0, finished = 0;
        for (const t of tracked.values()) { total += t.total; finished += t.done; }
        const bar = (doneN, totalN, foundN = 0) => h('div', { class: 'cm-bar' },
          h('span', { class: 'cm-bar-done', style: 'width:' + (totalN ? 100 * doneN / totalN : 0).toFixed(2) + '%' }),
          foundN ? h('span', { class: 'cm-bar-found', style: 'width:' + (100 * foundN / totalN).toFixed(2) + '%' }) : '');
        const pct = (a, b) => b ? Math.floor(100 * a / b) + '%' : '—';
        const groups = MapIcons.groups.map(g => {
          const items = g.items.filter(it => c.has(it.cat));
          if (!items.length) return null;
          return h('div', { class: 'cm-group' }, h('div', { class: 'cm-group-head' }, h('span', { class: 'cm-group-name' }, g.label)),
            items.map(it => {
              const t = tracked.get(it.cat), n = c.get(it.cat);
              return h('button', { class: 'cm-prog', title: 'Show ' + it.cat + ' on the map', onclick: () => {
                if (!enabled.has(it.cat)) setCats([...enabled, it.cat]);
                st.tab = 'filters'; layout(); redraw();
              } }, h('img', { src: it.url, alt: '' }), h('div', { class: 'cm-grow' },
                h('div', { class: 'cm-prog-head' }, h('span', null, it.cat),
                  h('span', { class: 'cm-prog-num' }, t ? t.done + ' / ' + t.total + (t.found ? ' · ' + t.found + ' found' : '') : n.total + ' on the map')),
                t ? bar(t.done, t.total, t.found) : ''));
            }));
        });
        return [h('div', { class: 'cm-card cm-prog-total' }, h('div', { class: 'cm-part' }, progress.value ? 'This save' : 'Your marks'),
            h('div', { class: 'cm-prog-big' }, pct(finished, total)), h('small', { class: 'dim' }, finished + ' of ' + total + ' places the save can record'),
            bar(finished, total)),
          progress.value ? null : h('p', { class: 'dim' }, 'Choose a save under Save to count what it has done; until then only your own marks count.',
            ' ', h('button', { class: 'small', onclick: () => { st.tab = 'sync'; layout(); } }, 'Choose a save…')),
          st.places ? null : h('p', { class: 'dim' }, 'Reading chests, koroks and the other places…'),
          progress.value && st.book ? bookProgress(bar) : null,
          ...groups];
      }
      // The quest log and the armor, counted from the save like the places.
      function bookProgress(bar) {
        const quests = st.book.quests.quests, doneQ = quests.filter(q => questState(q.id) === 'done').length;
        const activeQ = quests.filter(q => questState(q.id) === 'active').length;
        const a = armorCount();
        const line = (label, n, total, note, tab) => h('button', { class: 'cm-prog', title: 'Open ' + label, onclick: () => { st.tab = tab; layout(); } },
          h('div', { class: 'cm-grow' }, h('div', { class: 'cm-prog-head' }, h('span', null, label),
            h('span', { class: 'cm-prog-num' }, n + ' / ' + total + (note ? ' · ' + note : ''))), bar(n, total)));
        return h('div', { class: 'cm-group' }, h('div', { class: 'cm-group-head' }, h('span', { class: 'cm-group-name' }, 'Adventure log & armor')),
          st.quests ? line('Quests done', doneQ, quests.length, activeQ + ' in progress', 'quests') : '',
          st.outfits ? line('Armor owned', a.have, a.total, a.full + ' fully upgraded', 'outfits') : '');
      }
      // The quest log: every adventure-log quest of the RomFS, its giver, region, steps and what the save says.
      function questsTab() {
        if (!st.book) return h('p', { class: 'dim' }, 'Reading the quests…');
        const list = h('div', { class: 'cm-list' });
        const input = h('input', { type: 'search', class: 'cm-input', placeholder: 'Search quests, givers and regions', 'aria-label': 'Search quests',
          value: st.questSearch || '', oninput: () => { st.questSearch = input.value; fill(); } });
        const quests = st.book.quests.quests, byId = new Map(quests.map(q => [q.id, q]));
        const stateOf = q => questState(q.id) || 'unknown';
        const counts = {};
        for (const q of quests) counts[stateOf(q)] = (counts[stateOf(q)] || 0) + 1;
        const pills = h('div', { class: 'cm-toolbar' }, ['all', 'active', 'available', 'done', 'locked'].map(k => h('button', {
          class: 'small' + (st.questFilter === k ? ' primary' : ''), disabled: k !== 'all' && !st.quests,
          onclick: () => { st.questFilter = k; renderDrawer(); } }, (k === 'all' ? 'All' : QUEST_STATES[k]) + (k === 'all' ? ' ' + quests.length : counts[k] ? ' ' + counts[k] : ''))));
        function detailOf(q) {
          const s = st.quests && st.quests[q.id];
          const current = s && s[0] === 'active' ? s[1] : null;
          // An active quest lists its steps up to the current one, as the game's log does.
          let steps = q.steps.filter(x => !NOT_STEPS.has(x.name) && x.text);
          const upTo = steps.findIndex(x => x.name === current);
          if (upTo >= 0) steps = steps.slice(0, upTo + 1);
          const need = (q.requires && q.requires.quests || []).map(id => byId.get(id)).filter(Boolean);
          const marker = questMarkers.find(m => m.id === 'Quest/' + q.id);
          return h('div', { class: 'cm-quest-body' },
            h('div', { class: 'cm-chips' }, q.giver ? h('span', { class: 'cm-chip' }, 'From ' + q.giver) : '', q.region ? h('span', { class: 'cm-chip' }, q.region) : ''),
            s && s[0] === 'available' && s[2] === false ? h('p', { class: 'dim' }, 'The save does not meet what this quest needs yet.') : '',
            need.length ? h('p', { class: 'dim' }, 'Needs: ', ...need.map((n, i) => h('button', { class: 'cm-link', onclick: () => { st.questOpen = n.id; renderDrawer(); } }, n.name + (i < need.length - 1 ? ',' : '')))) : '',
            q.after && byId.get(q.after) ? h('p', { class: 'dim' }, 'Follows ', h('button', { class: 'cm-link', onclick: () => { st.questOpen = q.after; renderDrawer(); } }, byId.get(q.after).name)) : '',
            h('ol', { class: 'cm-steps' }, steps.map(x => h('li', { class: x.name === current ? 'now' : '' },
              x.text.replace(/([^\n])\n(?!\n)/g, '$1 ')))),   // the game breaks lines for its own text box
            h('div', { class: 'cm-actions' }, marker ? h('button', { class: 'small', onclick: () => {
              if (!enabled.has(marker.cat)) setCats([...enabled, marker.cat]);
              select(marker);
            } }, 'Show on map') : h('span', { class: 'dim' }, 'No map position')));
        }
        function fill() {
          const q = (st.questSearch || '').trim().toLowerCase();
          const shownQ = quests.filter(x => (st.questFilter === 'all' || stateOf(x) === st.questFilter) &&
            (!q || (x.name + ' ' + x.giver + ' ' + x.region).toLowerCase().includes(q)));
          list.replaceChildren(...QUEST_CATS.map(([key, cat, title]) => {
            const items = shownQ.filter(x => x.category === key);
            if (!items.length) return null;
            const doneN = items.filter(x => stateOf(x) === 'done').length;
            return h('div', { class: 'cm-group' }, h('div', { class: 'cm-group-head' }, h('span', { class: 'cm-group-name' }, title),
              h('span', { class: 'dim' }, st.quests ? doneN + ' / ' + items.length : String(items.length))),
              items.map(x => {
                const open = st.questOpen === x.id, state = stateOf(x);
                return h('div', { class: 'cm-quest' + (open ? ' open' : '') },
                  h('button', { class: 'cm-row', onclick: () => { st.questOpen = open ? null : x.id; fill(); } },
                    h('img', { src: MapIcons.meta(cat).url, alt: '' }),
                    h('div', { class: 'cm-grow' }, h('div', { class: 'cm-row-title' }, x.name), h('div', { class: 'cm-row-sub' }, [x.giver, x.region].filter(Boolean).join(' · '))),
                    st.quests ? h('span', { class: 'cm-tag ' + state }, QUEST_STATES[state] || '?') : ''),
                  open ? detailOf(x) : '');
              }));
          }).filter(Boolean));
          if (!list.childNodes.length) list.replaceChildren(h('p', { class: 'dim' }, 'No quest matches.'));
          const openRow = list.querySelector('.cm-quest.open');
          if (openRow) setTimeout(() => openRow.scrollIntoView({ block: 'nearest' }), 0);
        }
        fill();
        return [st.quests ? null : h('p', { class: 'dim' }, 'Choose a save under Save to see which quests are done.'), input, pills, list];
      }
      // Outfits: every armor piece with its upgrades, where to buy or find it, and what the save owns.
      function outfitsTab() {
        if (!st.book) return h('p', { class: 'dim' }, 'Reading the outfits…');
        const own = st.outfits ? st.outfits.pieces : null, mats = st.outfits ? st.outfits.materials : {};
        const list = h('div', { class: 'cm-list' });
        const input = h('input', { type: 'search', class: 'cm-input', placeholder: 'Search armor, sets and effects', 'aria-label': 'Search outfits',
          value: st.outfitSearch || '', oninput: () => { st.outfitSearch = input.value; fill(); } });
        const pills = h('div', { class: 'cm-toolbar' }, [['all', 'All'], ['owned', 'Owned'], ['missing', 'Missing']].map(([k, t]) => h('button', {
          class: 'small' + (st.outfitFilter === k ? ' primary' : ''), disabled: k !== 'all' && !own,
          onclick: () => { st.outfitFilter = k; renderDrawer(); } }, t)));
        const stars = (n, max) => [h('b', null, '★'.repeat(Math.max(0, n))), '★'.repeat(Math.max(0, max - Math.max(0, n)))];
        function piece(p) {
          const o = own ? own[p.id] : null, ever = o ? o[0] : -1, max = p.levels.length - 1;
          const nextLv = p.levels[ever + 1];
          // A piece made from another one: who does it, and what to do next while the save does not have it.
          const convert = x => {
            const from = own ? own[x.of] : null, has = from && from[1] >= 0;
            return h('div', { class: 'cm-src' }, '◇ ' + x.who + (x.place ? ', ' + x.place : '') + ' · made from the ' + x.ofName + ', keeps its upgrades',
              own && ever < 0 ? h('div', { class: has ? 'ok' : '' }, has ? 'You carry the ' + x.ofName + ': wear it and talk to ' + x.who + '.' :
                from && from[0] >= 0 ? 'You have owned the ' + x.ofName + ' but do not carry it now.' : 'Get the ' + x.ofName + ' first.') : '');
          };
          const quest = x => h('div', { class: 'cm-src' }, '◇ Quest ', h('button', { class: 'cm-link', title: 'Open this quest', onclick: () => {
            st.questOpen = x.id; st.questSearch = ''; st.questFilter = 'all'; st.tab = 'quests'; layout();
          } }, x.name), ' · ' + x.how);
          const src = p.sources.map(x => x.type === 'convert' ? convert(x) : x.type === 'quest' ? quest(x) :
            x.type === 'prize' ? h('div', { class: 'cm-src' }, '◇ ' + (x.place ? x.place + ' · ' : '') + x.how) : x.type === 'chest' ?
            h('button', { class: 'cm-link', title: 'Show this chest', onclick: () => {
              const chest = (st.places || []).find(c => c.id === x.id);
              if (chest) { if (!enabled.has(chest.cat)) setCats([...enabled, chest.cat]); select(chest); }
            } }, '◆ Chest' + (x.place ? ' near ' + x.place : '')) :
            h('div', { class: 'cm-src' }, (x.currency === 'poe' ? '◇ ' : '◇ ') + x.who + (x.place ? ', ' + x.place : '') +
              (x.price ? ' · ' + x.price + (x.currency === 'poe' ? ' poes' : ' rupees') : '') + (x.later ? ' · later in the story' : '') + (x.rebuy ? ' · to buy again' : '')));
          const upgrade = ever >= 0 && nextLv && nextLv.mats.length ? h('div', { class: 'cm-src' }, 'Next upgrade: ',
            ...nextLv.mats.map(([id, name, n], i) => h('span', { class: (mats[id] || 0) >= n ? 'ok' : 'short' },
              name + ' ' + (own ? (mats[id] || 0) + '/' : '') + n + (i < nextLv.mats.length - 1 ? ', ' : ''))),
            nextLv.rupees ? ' · ' + nextLv.rupees + ' rupees' : '') : '';
          return h('div', { class: 'cm-piece' + (ever >= 0 ? ' owned' : '') },
            h('div', { class: 'cm-piece-head' }, h('span', { class: 'cm-row-title' }, p.name),
              max ? h('span', { class: 'cm-stars', title: own ? 'Upgrade level ever reached' : 'Upgrade levels' }, ...stars(ever, max)) : '',
              own ? h('span', { class: 'cm-tag ' + (ever >= 0 ? 'done' : '') }, ever >= 0 ? (o[1] >= 0 ? 'Carried' : 'Owned') : 'Missing') : ''),
            h('div', { class: 'cm-row-sub' }, [p.slot, p.effect, p.price ? p.price + ' rupees' : ''].filter(Boolean).join(' · ')),
            ...src, upgrade);
        }
        function fill() {
          const q = (st.outfitSearch || '').trim().toLowerCase();
          const keepPiece = p => (st.outfitFilter === 'all' || (st.outfitFilter === 'owned') === ((own && own[p.id] ? own[p.id][0] : -1) >= 0)) &&
            (!q || (p.name + ' ' + p.set + ' ' + p.effect).toLowerCase().includes(q));
          const a = armorCount();
          list.replaceChildren(own ? h('div', { class: 'dim' }, a.have + ' of ' + a.total + ' pieces owned · ' + a.full + ' fully upgraded') : '',
            ...st.book.outfits.sets.map(set => {
              const pieces = set.pieces.filter(keepPiece);
              if (!pieces.length) return null;
              const n = own ? set.pieces.filter(p => own[p.id] && own[p.id][0] >= 0).length : null;
              return h('div', { class: 'cm-group' }, h('div', { class: 'cm-group-head' }, h('span', { class: 'cm-group-name' }, set.name),
                h('span', { class: 'dim' }, n === null ? String(set.pieces.length) : n + ' / ' + set.pieces.length)), pieces.map(piece));
            }).filter(Boolean));
        }
        fill();
        return [own ? null : h('p', { class: 'dim' }, 'Choose a save under Save to see which pieces you own and what upgrades need.'), input, pills, list];
      }
      // Objects: every Hyrule Compendium entry placed in the map units, with where it is placed on each layer.
      let objectsLoading = null;
      function objectsTab() {
        if (!st.objects) {
          if (!objectsLoading) objectsLoading = post('/api/map/objects', { v: data.fingerprint }).then(r => {
            if (stale()) return;
            st.objects = r.objects;
            if (st.tab === 'objects') renderDrawer();
          }).catch(e => { if (!stale()) status.textContent = e.message; }).finally(() => { objectsLoading = null; });
          return h('p', { class: 'dim' }, 'Reading where things are placed…');
        }
        const list = h('div', { class: 'cm-list' });
        const input = h('input', { type: 'search', class: 'cm-input', placeholder: 'Search creatures, monsters, materials…', 'aria-label': 'Search the compendium',
          value: st.objSearch || '', oninput: () => { st.objSearch = input.value; fill(); } });
        const groups = ['all', 'Creatures', 'Monsters', 'Materials', 'Equipment', 'Other'];
        const pills = h('div', { class: 'cm-toolbar' }, groups.map(g => h('button', { class: 'small' + (st.objGroup === g ? ' primary' : ''),
          onclick: () => { st.objGroup = g; renderDrawer(); } }, g === 'all' ? 'All' : g)));
        const shownList = h('div', { class: 'cm-chips' }, [...st.objShown].map(([actor, color]) => {
          const o = st.objects.find(x => x.actor === actor);
          return h('button', { class: 'cm-chip', title: 'Hide', onclick: () => toggleObject(actor) },
            h('span', { class: 'cm-swatch', style: 'background:' + color }), (o ? o.name : actor) + ' ✕');
        }), st.objShown.size ? h('button', { class: 'cm-link', onclick: () => { st.objShown.clear(); renderDrawer(); redraw(); } }, 'Clear all') : '');
        function toggleObject(actor) {
          if (st.objShown.has(actor)) st.objShown.delete(actor);
          else {
            const used = new Set(st.objShown.values());
            st.objShown.set(actor, OBJECT_COLORS.find(c => !used.has(c)) || OBJECT_COLORS[st.objShown.size % OBJECT_COLORS.length]);
          }
          renderDrawer(); redraw();
        }
        function fill() {
          const q = (st.objSearch || '').trim().toLowerCase();
          const found = st.objects.filter(o => (st.objGroup === 'all' || o.group === st.objGroup) && (!q || o.name.toLowerCase().includes(q)));
          list.replaceChildren(h('div', { class: 'dim' }, found.length + ' entries · turn one on to see where it is placed'),
            ...found.slice(0, 200).map(o => {
              const here = o.points.filter(p => p[2] === st.layer).length, color = st.objShown.get(o.actor);
              return h('button', { class: 'cm-row' + (color ? ' on' : ''), 'aria-pressed': String(!!color), onclick: () => toggleObject(o.actor) },
                h('span', { class: 'cm-swatch', style: color ? 'background:' + color : '' }),
                h('div', { class: 'cm-grow' }, h('div', { class: 'cm-row-title' }, o.name), h('div', { class: 'cm-row-sub' }, o.group)),
                h('span', { class: 'cm-tag', title: 'On this layer / everywhere' }, here + ' / ' + o.points.length));
            }));
        }
        fill();
        return [input, pills, shownList, list];
      }
      // Hero's Path playback: the head moves along the recorded points; the map follows it and changes layer with it.
      function heroHead() {
        const pts = st.heroPoints;
        if (!pts || !pts.length) return null;
        const c = st.heroCursor === null ? pts.length - 1 : Math.min(st.heroCursor, pts.length - 1);
        const i = Math.floor(c), a = pts[i], b = pts[Math.min(i + 1, pts.length - 1)], f = c - i;
        const same = b[2] === a[2] && !a[3];
        const x = same ? a[0] + (b[0] - a[0]) * f : a[0], z = same ? a[1] + (b[1] - a[1]) * f : a[1];
        // Heading from the next point that moved, so a pause keeps the last direction.
        let k = i, heading = 0;
        while (k + 1 < pts.length && k < i + 20) {
          const n = pts[k + 1];
          if (n[2] === a[2] && (n[0] !== pts[k][0] || n[1] !== pts[k][1])) { heading = Math.atan2(n[0] - pts[k][0], -(n[1] - pts[k][1])); break; }
          k++;
        }
        return { x, z, layer: a[2], heading, index: i };
      }
      let heroFrame = 0, heroLast = 0;
      function setHeroCursor(c) {
        const n = st.heroPoints ? st.heroPoints.length : 0;
        st.heroCursor = Math.max(0, Math.min(n - 1, c));
        const head = heroHead();
        if (head) {
          if (st.heroAutoLayer && st.layer !== 'T' && head.layer !== st.layer) setLayer(head.layer);
          if (st.heroFollow && st.heroPlaying && st.layer !== 'T') map.panTo([-head.z, head.x], { animate: false });
        }
        updateHeroReadout();
        redraw();
      }
      function heroStep(ts) {
        if (!st.heroPlaying) return;
        const dt = Math.min(0.1, heroLast ? (ts - heroLast) / 1000 : 0);
        heroLast = ts;
        const next = st.heroCursor + st.heroDir * st.heroSpeed * HERO_BASE * dt, n = st.heroPoints.length;
        if (next >= n - 1 || next <= 0) { setHeroCursor(next); setHeroPlaying(false); return; }
        setHeroCursor(next);
        heroFrame = requestAnimationFrame(heroStep);
      }
      function setHeroPlaying(on, dir = st.heroDir) {
        cancelAnimationFrame(heroFrame);
        const was = st.heroPlaying;
        st.heroPlaying = on && !!st.heroPoints && st.heroPoints.length > 1;
        st.heroDir = dir;
        if (st.heroPlaying) {
          if (st.heroCursor === null || (dir > 0 && st.heroCursor >= st.heroPoints.length - 1.5)) st.heroCursor = 0;
          heroLast = 0;
          heroFrame = requestAnimationFrame(heroStep);
        }
        if (st.tab === 'hero' && (was || st.heroPlaying)) renderDrawer();   // the play button's face
      }
      const heroReadout = h('div', { class: 'cm-hero-readout' });
      const heroSlider = h('input', { type: 'range', class: 'cm-slider', min: 0, value: 0, 'aria-label': 'Hero Path playback position',
        oninput: () => { const at = Number(heroSlider.value); if (st.heroPlaying) setHeroPlaying(false); setHeroCursor(at); } });
      function updateHeroReadout() {
        const pts = st.heroPoints;
        if (!pts || !pts.length) { heroReadout.textContent = ''; return; }
        const c = st.heroCursor === null ? pts.length - 1 : st.heroCursor, head = heroHead();
        heroSlider.max = String(pts.length - 1);
        heroSlider.value = String(Math.round(c));
        heroReadout.textContent = clock(Math.round(c) * HERO_SECONDS) + ' of ' + clock((pts.length - 1) * HERO_SECONDS) + ' played · ' +
          layerName(head.layer) + ' · ' + gamePosition({ x: head.x, z: head.z });
      }
      function heroTab() {
        const pts = st.heroPoints;
        const deaths = pts ? pts.map((p, i) => p[4] ? i : -1).filter(i => i >= 0) : [];
        const btn = (label, title, onclick, on) => h('button', { class: 'small' + (on ? ' primary' : ''), title, 'aria-label': title, onclick }, label);
        updateHeroReadout();
        return [h('p', { class: 'dim' }, 'The route the game records as you play, from the save chosen under Save. It breaks at every fast travel.'),
          toggle("Show Hero's Path", st.hero, v => { st.hero = v; keep('hero', v); setHeroPlaying(false); loadHero(); }), heroNote,
          progress.value ? null : h('button', { onclick: () => { st.tab = 'sync'; layout(); } }, 'Choose a save…'),
          st.hero && pts && pts.length > 1 ? h('div', { class: 'cm-card' }, h('div', { class: 'cm-part' }, 'Playback'), heroSlider, heroReadout,
            h('div', { class: 'cm-toolbar' },
              btn('⏮', 'Back to the start', () => { setHeroPlaying(false); setHeroCursor(0); }),
              btn('◀', 'Play backwards', () => setHeroPlaying(!(st.heroPlaying && st.heroDir < 0), -1), st.heroPlaying && st.heroDir < 0),
              btn(st.heroPlaying && st.heroDir > 0 ? '⏸' : '▶', st.heroPlaying ? 'Pause' : 'Play', () => setHeroPlaying(!(st.heroPlaying && st.heroDir > 0), 1), st.heroPlaying && st.heroDir > 0),
              btn('⏭', 'To the newest point', () => { setHeroPlaying(false); st.heroCursor = null; updateHeroReadout(); redraw(); }),
              btn('⌖', 'Centre on the playback head', () => { const hd = heroHead(); if (hd) { if (hd.layer !== st.layer) setLayer(hd.layer); map.setView([-hd.z, hd.x], Math.max(map.getZoom(), 3)); } })),
            h('div', { class: 'cm-toolbar' }, HERO_SPEEDS.map(sp => btn(sp + '×', 'Speed ' + sp + '×', () => { st.heroSpeed = sp; renderDrawer(); }, st.heroSpeed === sp))),
            h('div', { class: 'cm-toolbar' }, btn('Full journey', 'Draw the whole path', () => { st.heroRecent = false; renderDrawer(); redraw(); }, !st.heroRecent),
              btn('Last hour', 'Draw the hour before the playback head', () => { st.heroRecent = true; renderDrawer(); redraw(); }, st.heroRecent))) : null,
          st.hero && pts && pts.length > 1 ? toggle('Follow the playback head', st.heroFollow, v => { st.heroFollow = v; }) : null,
          st.hero && pts && pts.length > 1 ? toggle('Switch Sky, Surface and Depths with it', st.heroAutoLayer, v => { st.heroAutoLayer = v; }) : null,
          st.hero && pts ? toggle('Show deaths (' + deaths.length + ')', st.deaths, v => { st.deaths = v; keep('deaths', v); renderDrawer(); redraw(); }) : null,
          st.hero && st.deaths && deaths.length ? h('div', { class: 'cm-list' }, deaths.slice(-50).reverse().map(i => h('button', { class: 'cm-row', onclick: () => {
            setHeroPlaying(false); setHeroCursor(i);
            const hd = heroHead(); if (hd.layer !== st.layer) setLayer(hd.layer); map.setView([-hd.z, hd.x], Math.max(map.getZoom(), 4));
          } }, h('span', { class: 'cm-death' }, '✕'), h('div', { class: 'cm-grow' }, h('div', { class: 'cm-row-title' }, 'Died at ' + clock(i * HERO_SECONDS)),
            h('div', { class: 'cm-row-sub' }, layerName(pts[i][2]) + ' · ' + pts[i][0] + ', ' + pts[i][1]))))) : null];
      }
      function liveTab() {
        return [h('p', { class: 'dim' }, "Follows Link while TotK Recomp runs on this PC, from the game's position feed. The map switches layer with him."),
          toggle('Follow live position', st.live, setLive),
          toggle('Keep Link centred', st.follow, v => { st.follow = v; }),
          toggle('Switch Sky, Surface and Depths with Link', st.liveLayer, v => { st.liveLayer = v; }),
          toggle('Show the trail behind Link', st.trailShown, v => { st.trailShown = v; redraw(); }),
          h('div', { class: 'cm-toolbar' }, h('button', { class: 'small', onclick: () => { st.trail = []; redraw(); } }, 'Clear trail'),
            st.player ? h('button', { class: 'small', onclick: () => { const v = showLayerOf(st.player); if (v) map.setView(at(v), Math.max(map.getZoom(), 4)); } }, 'Centre on Link') : ''),
          liveNote];
      }
      function syncTab() {
        return [h('div', { class: 'cm-card' }, h('div', { class: 'cm-part' }, 'Save'), progress, slot, saveNote,
            st.position ? h('button', { class: 'small', onclick: jumpToSave }, 'Show where this slot was saved') : ''),
          h('div', { class: 'cm-card' }, h('div', { class: 'cm-part' }, 'Map'), source, story, h('small', { class: 'dim' }, status),
            // Where each choice points, so ZGW markers are not looked for under the old map's import below.
            data.source === 'ZGW' ? null : h('p', { class: 'dim' }, 'For ZGW markers, choose Add ZGW from its romfs folder… above and pick ' +
              'the romfs folder inside the ZGW mod, usually mods/ZGW/romfs in your TotK Recomp folder. If TKMM packed ZGW as a ' +
              '.tkcl file, choose Add ZGW from its .tkcl file (TKMM)… and pick that file in your mods folder.'),
            h('div', { class: 'row' }, choose, vanillaButton),
            h('small', { class: 'dim' }, 'Choose RomFS… is only for the vanilla game data: the romfs folder of a TotK Recomp install, ' +
              'which holds index.json and romfs.bin.')),
          h('div', { class: 'cm-card' }, h('div', { class: 'cm-part' }, 'Old ZGW Complete Map'),
            h('p', { class: 'dim' }, 'Only for players of the old ZGW Complete Map, the Windows app the Compendium Patcher built: ' +
              'bring its marks and settings over from its map-progress.json. It does not add ZGW markers, and without that app ' +
              'there is nothing to import.'), importButton, importNote)];
      }

      const savedAt = () => ({ x: st.position[0], y: st.position[1], z: st.position[2], layer: st.position[3] });
      function jumpToSave() {
        if (!st.position) return;
        const v = showLayerOf(savedAt());
        if (v) map.setView(at(v), Math.max(map.getZoom(), 4));
      }
      // Settings: how the map draws, and the player's own marks.
      function settingsTab() {
        const n = Object.keys(marks).length;
        const sizes = h('div', { class: 'cm-toolbar' }, Object.keys(MARKER_SCALE).map(k => h('button', { class: 'small' + (st.size === k ? ' primary' : ''),
          onclick: () => { st.size = k; keep('size', k); renderDrawer(); redraw(); } }, k[0].toUpperCase() + k.slice(1))));
        const clearNote = h('small', { class: 'dim', role: 'status' });
        let armed = false;
        const clear = h('button', { class: 'small', disabled: !n, onclick: async () => {
          if (!armed) { armed = true; clear.textContent = 'Click again to remove ' + n + ' marks'; return; }
          try { marks = (await post('/api/map/marks', { clear: 'all' })).marks; } catch (e) { clearNote.textContent = e.message; return; }
          if (stale()) return;
          renderDrawer(); renderDetail(); redraw();
        } }, 'Clear all my marks');
        const counts = {};
        for (const m of all()) counts[m.layer] = (counts[m.layer] || 0) + 1;
        return [h('div', { class: 'cm-card' }, h('div', { class: 'cm-part' }, 'Map display'),
            toggle('Hide done places', st.hideDone, setHideDone),
            toggle('Place names', st.labels, v => { st.labels = v; keep('labels', v); redraw(); }),
            toggle('Korok puzzle paths (close zoom)', st.paths, v => { st.paths = v; keep('paths', v); redraw(); }),
            h('div', { class: 'cm-part' }, 'Marker size'), sizes),
          h('div', { class: 'cm-card' }, h('div', { class: 'cm-part' }, 'Your marks'),
            h('p', { class: 'dim' }, n ? n + ' places marked by you. The save decides for the rest.' : 'You have not marked any place.'), clear, clearNote),
          h('div', { class: 'cm-card' }, h('div', { class: 'cm-part' }, 'Map data'),
            h('small', { class: 'dim' }, (data.source === 'ZGW' ? 'Vanilla + ZGW' : 'Vanilla') + ' · English pack ' + data.version),
            h('small', { class: 'dim' }, MAP_LAYERS.map(([k, name]) => name + ' ' + (counts[k] || 0)).join(' · ') + ' places' +
              (st.places ? '' : ' (still reading)')),
            h('small', { class: 'dim mono' }, 'Fingerprint ' + data.fingerprint.slice(0, 12)))];
      }
      function setLayer(key) {
        if (!MAP_LAYERS.some(l => l[0] === key) || key === st.layer) return;
        const fromTemple = st.layer === 'T';
        st.layer = key;
        if (st.selected && st.selected.layer !== key) { st.selected = null; renderDetail(); }
        if (fromTemple) {
          map.setMaxBounds(bounds);
          if (st.worldView) map.setView(st.worldView.center, st.worldView.zoom, { animate: false });
        }
        drawTiles();
        layout();
        redraw();
      }
      // Show a temple's floor: the temple's 1F unless another floor is asked for, and the first temple when none is.
      function setTemple(id, floor) {
        const t = temples.find(x => x.id === id) || temples[0];
        if (!t) return;
        const f = t.floors.find(x => x.id === floor) || t.floors.find(x => x.number === 0) || t.floors[0];
        if (st.layer === 'T' && st.temple === t.id && st.floor === f.id) return;
        const entering = st.layer !== 'T', moved = entering || st.temple !== t.id;
        if (entering) { st.worldView = { center: map.getCenter(), zoom: map.getZoom() }; st.worldLayer = st.layer; }
        st.layer = 'T';
        st.temple = t.id;
        st.floor = f.id;
        if (st.selected && !(st.selected.temple === t.id && st.selected.floor === f.id)) { st.selected = null; renderDetail(); }
        st.stack = null;
        if (moved) {
          map.setMaxBounds([[-1.3 * TEMPLE_EDGE, -1.3 * TEMPLE_EDGE], [1.3 * TEMPLE_EDGE, 1.3 * TEMPLE_EDGE]]);
          map.setView([0, 0], TEMPLE_ZOOM, { animate: false });
        }
        drawTiles();
        layout();
        redraw();
      }
      // The temple and floor choice, shown over the map while a temple is open; each floor says how many of its
      // places are not done yet.
      function renderTempleBar() {
        templeBar.hidden = st.layer !== 'T';
        if (templeBar.hidden) { templeBar.replaceChildren(); return; }
        const t = temples.find(x => x.id === st.temple);
        const left = f => (st.places || []).filter(m => m.layer === 'T' && m.temple === t.id && m.floor === f.id && !done(m)).length;
        templeBar.replaceChildren(
          h('select', { class: 'cm-temple-pick', 'aria-label': 'Temple', onchange: e => setTemple(e.target.value) },
            temples.map(x => h('option', { value: x.id, selected: x.id === t.id }, x.name))),
          h('div', { class: 'cm-floors', role: 'tablist', 'aria-label': 'Floor' }, t.floors.map(f => {
            const n = left(f);
            return h('button', { class: 'cm-floor-btn' + (f.id === st.floor ? ' active' : ''), role: 'tab', 'aria-selected': String(f.id === st.floor),
              title: n ? n + ' not done on this floor' : 'Nothing left on this floor', onclick: () => setTemple(t.id, f.id) },
              f.id, n ? h('span', { class: 'cm-floor-n' }, String(n)) : '');
          })));
      }
      function setHideDone(v) { st.hideDone = v; keep('hide_done', v); layout(); redraw(); }

      // Chests, koroks, bosses and the other places of the map units: read once per map (the first time takes a
      // few seconds, later opens use the companion's cache).
      let placesLoading = null;
      function loadPlaces() {
        if (st.places) return Promise.resolve();
        if (!placesLoading) placesLoading = (async () => {
          try {
            const reply = await post('/api/map/places', { v: data.fingerprint }), list = reply.places;
            st.templeGeo = reply.temples || {};
            // Imported marks for chests resolve once the chests are known.
            const fresh = (await get('/api/map/marks').catch(() => ({ marks }))).marks;
            if (stale()) return;
            st.places = list;
            marks = fresh;
            renderDrawer(); renderDetail(); redraw();
            const book = await post('/api/map/catalog', { v: data.fingerprint });
            if (stale()) return;
            st.book = book;
            buildQuestMarkers();
            renderDrawer(); redraw();
          } catch (e) { if (!stale()) status.textContent = e.message; }
          finally { placesLoading = null; }
        })();
        return placesLoading;
      }

      let heroSeq = 0;
      async function loadHero() {
        const request = ++heroSeq;
        st.heroPoints = null;
        redraw();
        heroNote.textContent = '';
        const id = progress.value;
        if (!st.hero) return;
        if (!id) { heroNote.textContent = 'Choose a save under Save to show its Hero Path.'; return; }
        heroNote.textContent = 'Reading the Hero Path…';
        try {
          const r = await post('/api/map/hero', { slot: slot.value || null,
            user: id === 'current' ? progress.dataset.user : null, backup: id === 'current' ? null : id });
          if (request !== heroSeq || stale()) return;
          st.heroPoints = r.points;
          st.heroCursor = null;
          setHeroPlaying(false);
          if (st.tab === 'hero') renderDrawer();   // the playback controls need the points
          heroNote.textContent = st.heroPoints && st.heroPoints.length ? st.heroPoints.length + ' points.' : 'This slot has no Hero Path.';
          redraw();
        } catch (e) { if (request === heroSeq) heroNote.textContent = e.message; }
      }
      let generation = 0;
      async function loadFlags() {
        const request = ++generation;
        const id = progress.value;
        slot.hidden = !id;
        st.flags = {};
        st.found = new Set();
        st.quests = st.outfits = st.position = null;
        if (st.story) { st.story = null; if (story.value === 'save') drawTiles(); }
        buildQuestMarkers();
        saveNote.textContent = id ? 'Reading progress…' : '';
        layout(); renderDetail(); redraw();
        if (!id) { loadHero(); return; }
        try {
          await loadPlaces();   // the save is read for every place, so the places come first
          const result = await post('/api/map/progress', { v: data.fingerprint, slot: slot.value || null,
            user: id === 'current' ? progress.dataset.user : null, backup: id === 'current' ? null : id });
          if (request !== generation || stale()) return;
          if (!slot.value) slot.replaceChildren(...result.slots.map(s => h('option', null, s)));
          loadHero();
          st.flags = result.flags;
          st.found = new Set(result.found || []);
          st.quests = result.quests || null;
          st.outfits = result.outfits || null;
          st.position = result.position || null;
          st.story = result.story || null;
          if (story.value === 'save') drawTiles();
          buildQuestMarkers();
          saveNote.textContent = 'What this save has done shows as done. Your own marks win.';
          layout(); renderDetail(); redraw();
        } catch (e) { if (request === generation) saveNote.textContent = e.message; }
      }
      get('/api/saves').then(({ profile: p }) => {
        if (!p || stale()) return;
        if (p.user) {
          progress.dataset.user = p.user;
          progress.append(h('option', { value: 'current' }, 'Current save'));
        }
        for (const b of p.backups) progress.append(h('option', { value: b.name }, b.label || b.name));
      }).catch(() => { saveNote.textContent = 'Saves unavailable.'; });

      // The live position, asked for every half second while the page follows it.
      const client = crypto.randomUUID().replaceAll('-', '');
      let liveSeq = 0, liveTimer;
      function setLive(v) {
        st.live = v;
        if (v) track(); else stopLive();
        layout();
      }
      function stopLive() {
        ++liveSeq;
        clearTimeout(liveTimer);
        st.player = null;
        st.trail = [];
        liveNote.textContent = '';
        redraw();
        post('/api/map/live', { client, follow: false }).catch(() => {}); // expiry also covers a closed window
      }
      async function track() {
        if (!st.live || stale()) { stopLive(); return; }
        const n = ++liveSeq;
        let pos, error;
        try { pos = (await post('/api/map/live', { client, follow: true })).position; }
        catch (e) { error = e.message; }
        if (n !== liveSeq || !st.live || stale()) return;
        if (pos) {
          liveNote.textContent = '';
          const key = (MAP_LAYERS.find(l => l[1].toLowerCase() === String(pos.layer).toLowerCase()) || [])[0];
          const prev = st.player;
          const moved = prev ? Math.hypot(pos.x - prev.x, pos.z - prev.z) : 0;
          // The game's feed may not name the layer: then the world layer shown, or the one left for a temple floor.
          st.player = { x: pos.x, y: pos.y, z: pos.z, layer: key || (st.layer === 'T' ? st.worldLayer : st.layer),
            heading: moved > 0.5 ? Math.atan2(pos.x - prev.x, -(pos.z - prev.z)) : prev ? prev.heading : 0 };
          if (!prev || moved > 2) {
            st.trail.push({ x: pos.x, y: pos.y, z: pos.z, layer: st.player.layer });
            if (st.trail.length > 600) st.trail.shift();
          }
          // Following the layer follows Link into a temple's floor map and out again.
          if (st.liveLayer) showLayerOf(st.player);
          const v = viewOf(st.player);
          if (st.follow && v) map.panTo(at(v), { animate: false });
        } else {
          st.player = null;
          liveNote.textContent = error || 'Waiting for a position. Load a save to begin. Older builds need the in-game feed enabled.';
        }
        liveDot.classList.toggle('live', !!st.player);
        redraw();
        liveTimer = setTimeout(track, 500);
      }

      // Links: ours (?id=) and the old ZGW-based map's: ?chest=<actor hash>, ?marker=<its ID>, ?layer=surface|sky|depths
      // and a view from x (north-south), y (east-west) and zoom z. Its marker IDs resolve as api_map.legacy_target says.
      let want = keepId || args.get('id') || '';
      const oldId = !want && (args.get('chest') ? 'zgw:' + args.get('chest').toLowerCase() : args.get('marker') || '');
      const oldLayer = { surface: 'G', sky: 'S', depths: 'U' }[args.get('layer')];
      if (oldLayer) st.layer = oldLayer;
      let oldChest = null;
      if (oldId) {
        const place = /^rom:loc:(\w+)$/.exec(oldId);
        const found = place ? data.markers.filter(m => m.location === place[1]) : [];
        const hash = /^zgw:([0-9a-f]{16})$/.exec(oldId);
        if (found.length === 1) want = found[0].id;
        else if (hash) oldChest = BigInt('0x' + hash[1]).toString();
        else want = oldId;
      }
      const kept = !!keepId;
      keepId = null;
      const linked = data.markers.find(m => m.id === want);
      if (linked) st.layer = linked.layer;
      drawTiles();
      layout();
      if (!want && !oldChest && args.get('x') && args.get('y')) {
        const view = [Number(args.get('x')), Number(args.get('y'))], zoom = Number(args.get('z') || 2);
        if (view.every(Number.isFinite)) map.setView(view, Number.isFinite(zoom) ? zoom : 2);
      }
      const unavailable = text => { detail.replaceChildren(h('div', { class: 'cm-detail-head' }, h('p', { class: 'cm-grow' }, text))); detail.hidden = false; };
      const zgwOnly = 'This place comes from ZGW. Choose Vanilla + ZGW under Save to see it.';
      const placeLink = (test, fromZgw) => {
        loadPlaces().then(() => {
          if (stale()) return;
          const chest = (st.places || []).filter(test);
          if (chest.length !== 1) { unavailable(fromZgw && data.source !== 'ZGW' ? zgwOnly : 'This place is unavailable on this map.'); return; }
          if (!enabled.has(chest[0].cat)) setCats([...enabled, chest[0].cat]);
          select(chest[0]);
        });
      };
      if (linked) select(linked);
      else if (oldChest) placeLink(m => m.id.endsWith('/TBox/' + oldChest), true);
      else if (/^ZGW\//.test(want) && data.source !== 'ZGW') unavailable(zgwOnly);   // a saved link never loads ZGW by itself
      else if (/^(ZGW\/)?(MainField|MinusField|LargeDungeon)\/\w+\/\w+$/.test(want)) placeLink(m => m.id === want, false);
      else if (want) unavailable(kept ? 'The selected place is not on this map.' : 'This place is unavailable on this map.');
      loadPlaces();
      if (st.hero) loadHero();

      const remove = () => {
        if (st.live) stopLive();
        st.live = false;
        st.heroPlaying = false;
        cancelAnimationFrame(heroFrame);
        observer.disconnect();
        map.remove();
        window.removeEventListener('hashchange', remove);
      };
      window.addEventListener('hashchange', remove);
      return remove;
    }
    open({});
    return h('div', { class: 'atlas-page' }, root);
  }
});
