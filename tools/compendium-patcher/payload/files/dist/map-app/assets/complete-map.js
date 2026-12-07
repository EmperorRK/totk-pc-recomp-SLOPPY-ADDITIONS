(() => {
  "use strict";

  const MAP_SIZE_COORDS = 12032;
  const TILE_SIZE = 564;
  const SCALE = TILE_SIZE / MAP_SIZE_COORDS;
  const OFFSET = TILE_SIZE / 2;
  const BLANK_TILE =
    "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGNgYGAAAAAEAAH2FzhVAAAAAElFTkSuQmCC";

  const ZDCRS = L.Util.extend({}, L.CRS.Simple, {
    transformation: new L.Transformation(SCALE, OFFSET, -SCALE, OFFSET),
  });

  // Without the optional map pack (Zelda Dungeon tiles and markers, added by the player) the map draws the stock
  // ZGW app's own tiles: ./terrain/{layer}/{zoom}/{x}/{y}.webp, 1024 px, zoom 2 to 7, where the world point (x, z)
  // sits at pixel ((x + 6000) / 64, (z + 5000) / 64) times 2^zoom. STOCK_CRS puts Leaflet zoom 0 on stock zoom 2, so
  // the stock tile grid lines up with zoomOffset 2, and toLatLng() stays the same in both modes.
  const STOCK_ZOOM_OFFSET = 2;
  const STOCK_CRS = L.Util.extend({}, L.CRS.Simple, {
    transformation: new L.Transformation(1 / 16, 6000 / 16, -1 / 16, 5000 / 16),
  });
  // The optional map pack has two parts the player adds with the patcher: the Zelda Dungeon map pictures
  // (./tiles, with ./tiles/manifest.json) and the marker data (./data/map-markers.json and the files beside it).
  let mapPack = false;
  let dataPack = false;

  // All 52 categories grouped cleanly like Zelda Dungeon + ZGW & RomFS additions
  const CATEGORY_GROUPS = [
    {
      id: "zgw",
      label: "Zelda Gone Wild",
      items: [
        { cat: "ZGW Custom Chest", icon: "./icons/zelda-chest.png", w: 26, h: 24, def: true, zgw: true },
      ],
    },
    {
      id: "travel",
      label: "Travel Gates",
      items: [
        { cat: "Skyview Tower", icon: "./icons/zd/tower.png", w: 20, h: 26, def: true },
        { cat: "Shrine of Light", icon: "./icons/zd/shrine.png", w: 23, h: 25, def: true },
        { cat: "Lightroot", icon: "./icons/zd/lightroot.png", w: 23, h: 21, def: true },
        { cat: "Tech Lab", icon: "./icons/zd/lab.png", w: 24, h: 21, def: true },
        { cat: "Dungeon", icon: "./icons/zd/windtemple.png", w: 22, h: 25, def: true },
        { cat: "Other Travel Gate", icon: "./icons/zd/start.png", w: 22, h: 22, def: true },
      ],
    },
    {
      id: "quests",
      label: "Quests (253)",
      items: [
        { cat: "Quest Objective", icon: "./icons/zd/objective.png", w: 18, h: 18, def: true },
        { cat: "Main Quest", icon: "./icons/zd/mainquest.png", w: 28, h: 19, def: false },
        { cat: "Side Adventure", icon: "./icons/zd/adventure.png", w: 19, h: 22, def: false },
        { cat: "Shrine Quest", icon: "./icons/zd/shrinequest.png", w: 22, h: 24, def: false },
        { cat: "Side Quest", icon: "./icons/zd/sidequest.png", w: 23, h: 18, def: false },
      ],
    },
    {
      id: "collectibles",
      label: "Collectibles & Treasure",
      items: [
        { cat: "Armor", icon: "./icons/zd/treasurearmor.png", w: 24, h: 19, def: true },
        { cat: "Unique Weapon", icon: "./icons/zd/treasureweapon.png", w: 24, h: 19, def: true },
        { cat: "Dragon's Tear", icon: "./icons/zd/tear.png", w: 24, h: 28, def: true },
        { cat: "Stone Tablet", icon: "./icons/zd/relief.png", w: 22, h: 22, def: true },
        { cat: "Sage's Will", icon: "./icons/zd/sageswill.png", w: 24, h: 19, def: true },
        { cat: "Old Map", icon: "./icons/zd/oldmap.png", w: 24, h: 19, def: true },
        { cat: "Yiga Schematic", icon: "./icons/zd/schematic.png", w: 23, h: 18, def: false },
        { cat: "Schema Stone", icon: "./icons/zd/schemastone.svg", w: 20, h: 22, def: false },
        { cat: "Korok Seed", icon: "./icons/zd/korok.png", w: 20, h: 20, def: false },
        { cat: "Bubbulfrog", icon: "./icons/zd/bubbulfrog.svg", w: 20, h: 20, def: false },
        { cat: "Hudson Sign", icon: "./icons/zd/hudsonsign.svg", w: 20, h: 20, def: false },
        { cat: "Treasure Chest", icon: "./icons/zd/treasure.png", w: 20, h: 16, def: false },
        { cat: "Large Zonaite Deposit", icon: "./icons/zd/zonaite.png", w: 21, h: 17, def: false },
      ],
    },
    {
      id: "explore",
      label: "Exploration & Landmarks",
      items: [
        { cat: "Village", icon: "./icons/zd/village.png", w: 24, h: 24, def: true },
        { cat: "Stable", icon: "./icons/zd/stable.png", w: 24, h: 24, def: true },
        { cat: "Great Fairy", icon: "./icons/zd/fountain.png", w: 26, h: 26, def: true },
        { cat: "Chasm", icon: "./icons/zd/chasm.png", w: 22, h: 22, def: false },
        { cat: "Cave", icon: "./icons/zd/cave.png", w: 21, h: 21, def: false },
        { cat: "Well", icon: "./icons/zd/well.png", w: 21, h: 21, def: false },
        { cat: "Device Dispenser", icon: "./icons/zd/dispenser.png", w: 24, h: 24, def: false },
        { cat: "Goddess Statue", icon: "./icons/zd/statue.png", w: 23, h: 23, def: false },
        { cat: "Cherry Tree", icon: "./icons/zd/cherry-blossom.svg", w: 21, h: 21, def: false },
        { cat: "Ascend Point", icon: "./icons/zd/elevator.svg", w: 20, h: 20, def: false },
        { cat: "Minigame", icon: "./icons/zd/minigame.svg", w: 22, h: 22, def: false },
        { cat: "Discovered Location", icon: "./icons/zd/locationpin.svg", w: 16, h: 16, def: false },
      ],
    },
    {
      id: "shops",
      label: "Shops & Services",
      items: [
        { cat: "Armor Shop", icon: "./icons/zd/armor.png", w: 24, h: 24, def: true },
        { cat: "Bargainer Statue", icon: "./icons/zd/bargainer.png", w: 24, h: 24, def: true },
        { cat: "General Store", icon: "./icons/zd/general.png", w: 22, h: 22, def: false },
        { cat: "Inn", icon: "./icons/zd/inn.png", w: 22, h: 22, def: false },
        { cat: "Koltin Balloon", icon: "./icons/zd/monster.png", w: 23, h: 23, def: false },
        { cat: "Other Shops", icon: "./icons/zd/othershops.png", w: 22, h: 22, def: false },
        { cat: "Cooking Pot", icon: "./icons/zd/pot.png", w: 21, h: 21, def: false },
      ],
    },
    {
      id: "enemies",
      label: "Monsters & Bosses",
      items: [
        { cat: "Hinox", icon: "./icons/zd/hinox.svg", w: 22, h: 20, def: false },
        { cat: "Stone Talus", icon: "./icons/zd/ore.png", w: 24, h: 24, def: false },
        { cat: "Frox", icon: "./icons/zd/frox.svg", w: 22, h: 20, def: false },
        { cat: "Flux Construct", icon: "./icons/zd/square.png", w: 24, h: 24, def: false },
        { cat: "Gleeok", icon: "./icons/zd/gleeok.svg", w: 23, h: 20, def: false },
        { cat: "Molduga", icon: "./icons/zd/molduga.svg", w: 22, h: 20, def: false },
        { cat: "Lynel", icon: "./icons/zd/lynel.png", w: 23, h: 24, def: false },
        { cat: "Gloom Spawn", icon: "./icons/zd/hand-solid.svg", w: 21, h: 21, def: false },
        { cat: "Dungeon Boss", icon: "./icons/zd/skull.png", w: 25, h: 25, def: false },
      ],
    },
  ];

  const CAT_META = new Map();
  const DEFAULT_ENABLED = new Set();
  for (const g of CATEGORY_GROUPS) {
    for (const it of g.items) {
      CAT_META.set(it.cat, it);
      if (it.def) DEFAULT_ENABLED.add(it.cat);
    }
  }

  const PROGRESS_CATEGORIES = [
    "ZGW Custom Chest",
    "Skyview Tower",
    "Shrine of Light",
    "Lightroot",
    "Korok Seed",
    "Bubbulfrog",
    "Cave",
    "Well",
    "Chasm",
    "Dragon's Tear",
    "Stone Tablet",
    "Sage's Will",
    "Old Map",
    "Armor",
    "Yiga Schematic",
    "Schema Stone",
    "Hudson Sign",
    "Great Fairy",
    "Treasure Chest",
    "Hinox",
    "Stone Talus",
    "Frox",
    "Flux Construct",
    "Gleeok",
    "Molduga",
    "Discovered Location",
  ];

  const TAB_TITLES = {
    filters: ["COMPLETE HYRULE MAP", "Categories & Filters"],
    live: ["ON-SCREEN COORD OCR", "Live Player Tracker"],
    hero: ["FOOTPRINT JOURNEY REPLAY", "Hero's Path Mode"],
    search: ["SEARCH EVERYTHING", "Map, Armor & Quests"],
    progress: ["SAVE TRACKER", "Completion Progress"],
    quests: ["ADVENTURE LOG", "Quests (253)"],
    outfits: ["ZGW + VANILLA ARMOR", "Outfits & Renames"],
    compendium: ["HYRULE COMPENDIUM", "Object Spawns"],
    settings: ["DESKTOP COMPANION", "Save Sync & Options"],
  };

  // Global state
  let map = null;
  let tileLayer = null;
  let canvasLayer = null;
  let tileManifest = null;
  let tileBitsets = {};

  let allMarkers = [];
  let markerById = new Map();
  let markerByZgwChestId = new Map();
  let labelsByLayer = { surface: [], sky: [], depths: [] };
  let questsList = [];
  let questById = new Map();
  let outfitsData = null;
  let objectsData = null;
  let objectsLoading = null;

  let currentLayer = "surface";
  let currentTab = "filters";
  let drawerOpen = true;
  let selectedMarker = null;
  let stackedMarkers = null;
  let hoveredMarker = null;
  let hitList = []; // Screen-space hit boxes of drawn markers for fast hover/click
  let objHitList = []; // Screen-space hit boxes of drawn Compendium object points/clusters

  // Save snapshot state (from Electron main process)
  let saveSnapshot = null;
  let saveDoneSet = new Set();
  let saveFoundSet = new Set();
  let saveZgwOpened = new Set();
  let saveQuestState = {};
  let saveOutfits = {};
  let saveMaterials = {};
  let savePlayer = null;
  let dynamicObjectives = []; // Generated from active quests in save!

  // Live Player Window-Capture Tracker state
  const DEFAULT_RECOMP_CROP = { x: 0.84, y: 0.87, w: 0.13, h: 0.08 };
  let liveSources = [];
  let liveSourcesLoaded = false;
  let liveTracking = false;
  let liveSourceId = null;
  let liveSourceName = "";
  let liveError = "";
  let liveRawText = "";
  let livePreviewUrl = "";
  let liveVideoSize = null;
  let liveReadKind = ""; // "feed" | "overlay" | "minimap" | ""
  let liveHint = "";
  let livePlayer = null; // { x, y, z, hud, layer, heading, ts }
  let liveTrail = []; // [{ x, z, layer }]
  let lastUserDragAt = 0;

  // Hero's Path Mode state (extracted from footprint.sav + archived locally in heros-path.json)
  let heroData = null;
  let heroCount = 0;
  let heroX = null; // Int16Array
  let heroZ = null; // Int16Array
  let heroLayer = null; // Uint8Array (0=sky, 1=surface, 2=depths)
  let heroFlags = null; // Uint8Array (bit 0=warp, bit 1=death)
  let heroDeathIndices = [];
  let heroCursor = 0; // float index in [0 .. heroCount - 1]
  let heroPlaying = false;
  let heroDir = 1; // +1 forward, -1 rewind
  let heroSpeed = 120; // samples per second (default 20x)
  let heroSpeedMult = 20; // 1, 5, 20, 60, 200
  let heroRafId = null;
  let heroLastTick = 0;
  let heroRequested = false;
  let heroShowDeathsList = false;

  // Persisted user preferences & manual overrides
  let userState = {
    enabledCats: [...DEFAULT_ENABLED],
    manual: {}, // markerId -> true | false
    hideCompleted: false,
    showLabels: true,
    showPaths: true,
    selectedObjects: [],
    collapsedGroups: {},
    liveCrop: { ...DEFAULT_RECOMP_CROP },
    liveMode: "auto",
    liveFollow: true,
    liveAutoLayer: true,
    liveShowTrail: true,
    heroKeepVisible: false,
    heroAutoLayer: true,
    heroFollow: true,
    heroShowDeaths: true,
    heroTrailWindow: "all",
    outfitTotalMode: false,
    outfitIncludeUnowned: false,
  };
  let enabledSet = new Set(userState.enabledCats);
  let selectedObjectSet = new Set(userState.selectedObjects);
  let saveStateTimer = null;

  // Local UI tab filters
  let searchQuery = "";
  let questFilterStatus = "active";
  let questFilterCat = "all";
  let questSearch = "";
  let outfitFilter = "all";
  let outfitSearch = "";
  let outfitShowShopping = false;
  let compSearch = "";
  let compGroupingIdx = 0;

  // Image cache for Canvas icons
  const iconCache = new Map();
  const iconColors = new Map();

  function escHtml(s) {
    return String(s ?? "")
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;")
      .replace(/'/g, "&#39;");
  }

  function toLatLng(x, z) {
    return L.latLng(-z, x);
  }

  function layerLabel(ly) {
    return ly === "sky" ? "Sky" : ly === "depths" ? "Depths" : "Surface";
  }

  function formatTime(secs) {
    if (!secs || secs <= 0) return "";
    const h = Math.floor(secs / 3600);
    const m = Math.floor((secs % 3600) / 60);
    return `${h}h ${m}m`;
  }

  function hashColor(name) {
    if (iconColors.has(name)) return iconColors.get(name);
    let h = 2166136261;
    for (let i = 0; i < name.length; i++) {
      h ^= name.charCodeAt(i);
      h = Math.imul(h, 16777619);
    }
    const hue = (h >>> 0) % 360;
    const c = { fill: `hsla(${hue}, 88%, 58%, 0.75)`, stroke: `hsl(${hue}, 95%, 74%)`, solid: `hsl(${hue}, 88%, 58%)` };
    iconColors.set(name, c);
    return c;
  }

  function getIconUrl(marker) {
    if (marker.icon) return `./icons/zd/${marker.icon}`;
    return CAT_META.get(marker.cat)?.icon || "./icons/zd/flag.png";
  }

  function loadIcon(url) {
    let entry = iconCache.get(url);
    if (entry) return entry;
    const img = new Image();
    entry = { img, ready: false };
    img.onload = () => {
      entry.ready = true;
      requestRedraw();
    };
    img.onerror = () => {
      entry.failed = true;
    };
    img.src = url;
    iconCache.set(url, entry);
    return entry;
  }

  function isMarkerSaveDone(m) {
    if (m.zgwChestId && saveZgwOpened.has(m.zgwChestId)) return true;
    if (saveDoneSet.has(m.id)) return true;
    if (m.questId && saveQuestState[m.questId]?.[0] === "done") return true;
    return false;
  }

  function isMarkerDone(m) {
    if (Object.prototype.hasOwnProperty.call(userState.manual, m.id)) {
      return Boolean(userState.manual[m.id]);
    }
    return isMarkerSaveDone(m);
  }

  function isMarkerFound(m) {
    return saveFoundSet.has(m.id);
  }

  function persistUserState() {
    userState.enabledCats = [...enabledSet];
    userState.selectedObjects = [...selectedObjectSet];
    try {
      localStorage.setItem("zgw-complete-map:state:v1", JSON.stringify(userState));
    } catch {}
    clearTimeout(saveStateTimer);
    saveStateTimer = setTimeout(() => {
      if (window.parent !== window) {
        window.parent.postMessage({ type: "zgw-map-save-state", state: userState }, window.location.origin);
      }
    }, 350);
  }

  function applyLoadedState(st) {
    if (!st || typeof st !== "object") return;
    if (Array.isArray(st.enabledCats)) {
      enabledSet = new Set(st.enabledCats.filter((c) => CAT_META.has(c)));
    }
    if (st.manual && typeof st.manual === "object") {
      userState.manual = { ...st.manual };
    }
    if (typeof st.hideCompleted === "boolean") userState.hideCompleted = st.hideCompleted;
    if (typeof st.showLabels === "boolean") userState.showLabels = st.showLabels;
    if (typeof st.showPaths === "boolean") userState.showPaths = st.showPaths;
    if (Array.isArray(st.selectedObjects)) {
      selectedObjectSet = new Set(st.selectedObjects);
      if (selectedObjectSet.size > 0) ensureObjectsLoaded();
    }
    if (st.collapsedGroups && typeof st.collapsedGroups === "object") {
      userState.collapsedGroups = { ...st.collapsedGroups };
    }
    if (st.liveCrop && typeof st.liveCrop === "object") {
      const cx = Math.max(0, Math.min(0.95, Number(st.liveCrop.x) || DEFAULT_RECOMP_CROP.x));
      const cy = Math.max(0, Math.min(0.95, Number(st.liveCrop.y) || DEFAULT_RECOMP_CROP.y));
      const cw = Math.max(0.05, Math.min(0.50, Number(st.liveCrop.w) || DEFAULT_RECOMP_CROP.w));
      const ch = Math.max(0.03, Math.min(0.35, Number(st.liveCrop.h) || DEFAULT_RECOMP_CROP.h));
      // Migrate older 1.0.8 defaults (80/88/19/11 or 81/89/18/10) to the calibrated Recomp default (84/87/13/8)
      const isOldDef =
        (Math.abs(cx - 0.80) < 0.005 && Math.abs(cy - 0.88) < 0.005 && Math.abs(cw - 0.19) < 0.005 && Math.abs(ch - 0.11) < 0.005) ||
        (Math.abs(cx - 0.81) < 0.005 && Math.abs(cy - 0.89) < 0.005 && Math.abs(cw - 0.18) < 0.005 && Math.abs(ch - 0.10) < 0.005);
      userState.liveCrop = isOldDef ? { ...DEFAULT_RECOMP_CROP } : { x: cx, y: cy, w: cw, h: ch };
    }
    if (st.liveMode === "overlay" || st.liveMode === "minimap" || st.liveMode === "auto") {
      userState.liveMode = st.liveMode;
    }
    if (typeof st.liveFollow === "boolean") userState.liveFollow = st.liveFollow;
    if (typeof st.liveAutoLayer === "boolean") userState.liveAutoLayer = st.liveAutoLayer;
    if (typeof st.liveShowTrail === "boolean") userState.liveShowTrail = st.liveShowTrail;
    if (typeof st.heroKeepVisible === "boolean") userState.heroKeepVisible = st.heroKeepVisible;
    if (typeof st.heroAutoLayer === "boolean") userState.heroAutoLayer = st.heroAutoLayer;
    if (typeof st.heroFollow === "boolean") userState.heroFollow = st.heroFollow;
    if (typeof st.heroShowDeaths === "boolean") userState.heroShowDeaths = st.heroShowDeaths;
    if (st.heroTrailWindow === "all" || st.heroTrailWindow === "recent") userState.heroTrailWindow = st.heroTrailWindow;
    if (typeof st.outfitTotalMode === "boolean") userState.outfitTotalMode = st.outfitTotalMode;
    if (typeof st.outfitIncludeUnowned === "boolean") userState.outfitIncludeUnowned = st.outfitIncludeUnowned;
    syncQuickBar();
    renderDrawer();
    requestRedraw();
    if (selectedMarker) renderDetailCard();
  }

  // Decode tile bitsets from manifest
  function decodeBase64Bytes(b64) {
    const bin = atob(b64);
    const out = new Uint8Array(bin.length);
    for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
    return out;
  }

  function hasTile(layer, z, x, y) {
    const dim = 1 << z;
    if (x < 0 || y < 0 || x >= dim || y >= dim) return false;
    const bits = tileBitsets[layer]?.[z];
    if (!bits) return false;
    const idx = y * dim + x;
    return (bits[idx >> 3] & (1 << (idx & 7))) !== 0;
  }

  // High-resolution 36,096x36,096 TileLayer with bitset void handling + 1px overlap seam fix
  const HDTileLayer = L.TileLayer.extend({
    _initTile(tile) {
      L.TileLayer.prototype._initTile.call(this, tile);
      const s = this.getTileSize();
      // +1px sub-pixel overlap prevents dark hairline seams on fractional Windows DPI (125%/150%/175%)
      tile.style.width = `${s.x + 1}px`;
      tile.style.height = `${s.y + 1}px`;
    },
    getTileUrl(coords) {
      const z = this._getZoomForUrl();
      if (!hasTile(this.options.mapLayer, z, coords.x, coords.y)) {
        return BLANK_TILE;
      }
      return `./tiles/${this.options.mapLayer}/${z}/${coords.x}_${coords.y}.jpg`;
    },
  });

  // The stock app's own tiles, used when the map pack is not installed.
  const StockTileLayer = L.TileLayer.extend({
    _initTile: HDTileLayer.prototype._initTile,
    getTileUrl(coords) {
      return `./terrain/${this.options.mapLayer}/${this._getZoomForUrl()}/${coords.x}/${coords.y}.webp`;
    },
  });

  // The area the active tiles cover.
  function mapBounds() {
    if (mapPack) {
      return L.latLngBounds(ZDCRS.pointToLatLng(L.point(0, 36096), 6), ZDCRS.pointToLatLng(L.point(36096, 0), 6));
    }
    return L.latLngBounds(toLatLng(-6000, 5000), toLatLng(6000, -5000));
  }

  // Without the map pack the markers are the ZGW chests from the stock app's chests.json.
  function markersFromChests(json) {
    return (json?.chests || []).map((c) => ({
      id: `zgw:${c.id}`,
      zgwChestId: c.id,
      cat: "ZGW Custom Chest",
      layer: c.layer,
      x: c.position.x,
      y: c.position.y,
      z: c.position.z,
      name: c.reward?.name || "ZGW chest",
      sub: [c.reward?.slot, c.mapUnit].filter(Boolean).join(" · "),
      desc: c.reward?.caption || "",
      actor: c.reward?.actor,
      slot: c.reward?.slot,
      mapUnit: c.mapUnit,
      track: "zgw",
    }));
  }

  // The map pack's icons are absent without it: hide a missing one instead of showing a broken picture.
  document.addEventListener(
    "error",
    (e) => {
      const el = e.target;
      if (el instanceof HTMLImageElement && el.src.includes("/icons/zd/")) el.style.visibility = "hidden";
    },
    true
  );
  // Pictures in the page itself may have failed before this script ran.
  for (const img of document.querySelectorAll('img[src*="/icons/zd/"]')) {
    if (img.complete && img.naturalWidth === 0) img.style.visibility = "hidden";
  }

  // A JSON file that may be absent (the map pack's files): null when it cannot be read.
  function optionalJson(url) {
    return fetch(url)
      .then((r) => (r.ok ? r.json() : null))
      .catch(() => null);
  }

  // High-performance Canvas overlay for markers, paths, labels, objects, and Link position
  const CompleteCanvasLayer = L.Layer.extend({
    onAdd(m) {
      this._map = m;
      this._zooming = false;
      this._zoomShowTimer = null;
      this._canvas = L.DomUtil.create("canvas", "cm-overlay-canvas");
      this._canvas.style.position = "absolute";
      this._canvas.style.top = "0";
      this._canvas.style.left = "0";
      this._canvas.style.pointerEvents = "none";
      this._canvas.style.zIndex = "410";
      m.getPanes().overlayPane.appendChild(this._canvas);
      this._ctx = this._canvas.getContext("2d");
      m.on("zoomstart zoomanim", this._onZoomStart, this);
      m.on("zoomend", this._onZoomEnd, this);
      m.on("move resize viewreset moveend", this._schedule, this);
      this._schedule();
    },
    onRemove(m) {
      m.off("zoomstart zoomanim", this._onZoomStart, this);
      m.off("zoomend", this._onZoomEnd, this);
      m.off("move resize viewreset moveend", this._schedule, this);
      if (this._raf) cancelAnimationFrame(this._raf);
      if (this._zoomShowTimer) clearTimeout(this._zoomShowTimer);
      L.DomUtil.remove(this._canvas);
    },
    _onZoomStart() {
      this._zooming = true;
      if (this._zoomShowTimer) {
        clearTimeout(this._zoomShowTimer);
        this._zoomShowTimer = null;
      }
      if (this._canvas) this._canvas.style.visibility = "hidden";
      const tt = document.getElementById("mapTooltip");
      if (tt) tt.hidden = true;
    },
    _onZoomEnd() {
      if (this._zoomShowTimer) clearTimeout(this._zoomShowTimer);
      this._zoomShowTimer = setTimeout(() => {
        this._zoomShowTimer = null;
        this._zooming = false;
        this.redraw();
        if (this._canvas) this._canvas.style.visibility = "visible";
      }, 65);
    },
    _schedule() {
      if (this._zooming) return;
      if (this._raf) return;
      this._raf = requestAnimationFrame(() => {
        this._raf = null;
        if (!this._zooming) this.redraw();
      });
    },
    redraw() {
      if (!this._map || !this._canvas || this._zooming) return;
      const m = this._map;
      const size = m.getSize();
      const dpr = Math.min(window.devicePixelRatio || 1, 2);
      const topLeft = m.containerPointToLayerPoint([0, 0]);
      L.DomUtil.setPosition(this._canvas, topLeft);
      if (this._canvas.width !== Math.round(size.x * dpr) || this._canvas.height !== Math.round(size.y * dpr)) {
        this._canvas.width = Math.round(size.x * dpr);
        this._canvas.height = Math.round(size.y * dpr);
        this._canvas.style.width = `${size.x}px`;
        this._canvas.style.height = `${size.y}px`;
      }
      const ctx = this._ctx;
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      ctx.clearRect(0, 0, size.x, size.y);

      const zoom = m.getZoom();
      const pad = 42;
      const newHits = [];
      const newObjHits = [];

      // 1. Draw Korok/Marker Paths
      if (userState.showPaths || selectedMarker?.path) {
        ctx.save();
        ctx.lineCap = "round";
        ctx.lineJoin = "round";
        for (const mk of allMarkers) {
          if (!mk.path || mk.layer !== currentLayer) continue;
          const isSel = selectedMarker && selectedMarker.id === mk.id;
          if (!isSel) {
            if (!userState.showPaths) continue;
            if (!enabledSet.has(mk.cat)) continue;
            if (userState.hideCompleted && isMarkerDone(mk)) continue;
          }
          const pts = mk.path.map(([px, pz]) => m.latLngToContainerPoint(toLatLng(px, pz)));
          let onScreen = false;
          for (const p of pts) {
            if (p.x >= -pad && p.x <= size.x + pad && p.y >= -pad && p.y <= size.y + pad) {
              onScreen = true;
              break;
            }
          }
          if (!onScreen) continue;
          const done = isMarkerDone(mk);
          ctx.beginPath();
          ctx.moveTo(pts[0].x, pts[0].y);
          for (let i = 1; i < pts.length; i++) ctx.lineTo(pts[i].x, pts[i].y);
          ctx.setLineDash(isSel ? [7, 4] : [5, 5]);
          ctx.lineWidth = isSel ? 3.2 : 2;
          ctx.strokeStyle = isSel ? "#fde047" : (done ? "rgba(74, 222, 128, 0.38)" : "rgba(250, 204, 21, 0.72)");
          ctx.stroke();
          // Draw end target dot
          const last = pts[pts.length - 1];
          ctx.setLineDash([]);
          ctx.beginPath();
          ctx.arc(last.x, last.y, isSel ? 5 : 3.5, 0, Math.PI * 2);
          ctx.fillStyle = isSel ? "#fde047" : "#f59e0b";
          ctx.fill();
          ctx.strokeStyle = "#000";
          ctx.lineWidth = 1.2;
          ctx.stroke();
        }
        ctx.restore();
      }

      // 1b. Draw Hero's Path Emerald Journey Trail (when Hero's Path tab is open or Keep Visible is on)
      if (isHeroPathVisible()) {
        const endIdx = Math.max(0, Math.min(heroCount - 1, Math.floor(heroCursor)));
        const startIdx = userState.heroTrailWindow === "recent" ? Math.max(0, endIdx - 600) : 0;
        const curCode = currentLayer === "sky" ? 0 : (currentLayer === "depths" ? 2 : 1);

        ctx.save();
        ctx.beginPath();
        let penDown = false;
        let lastPx = 0;
        let lastPy = 0;
        for (let i = startIdx; i <= endIdx; i++) {
          if (heroLayer[i] !== curCode) {
            penDown = false;
            continue;
          }
          const x = heroX[i];
          const z = heroZ[i];
          const pt = m.latLngToContainerPoint(toLatLng(x, z));
          if (!penDown) {
            ctx.moveTo(pt.x, pt.y);
            penDown = true;
            lastPx = pt.x;
            lastPy = pt.y;
          } else {
            // Break stroke on explicit warp/death flag on previous sample, or large teleport jump (>380m)
            const prevF = heroFlags[i - 1];
            const dx = x - heroX[i - 1];
            const dz = z - heroZ[i - 1];
            if ((prevF & 3) !== 0 || dx * dx + dz * dz > 144400) {
              ctx.moveTo(pt.x, pt.y);
              lastPx = pt.x;
              lastPy = pt.y;
            } else if (Math.abs(pt.x - lastPx) + Math.abs(pt.y - lastPy) >= 1.25 || i === endIdx) {
              ctx.lineTo(pt.x, pt.y);
              lastPx = pt.x;
              lastPy = pt.y;
            }
          }
        }
        // Append smoothly interpolated fractional head tip during live playback
        const frac = heroCursor - endIdx;
        if (frac > 0.01 && endIdx + 1 < heroCount && heroLayer[endIdx] === curCode && heroLayer[endIdx + 1] === curCode && (heroFlags[endIdx] & 3) === 0) {
          const dx = heroX[endIdx + 1] - heroX[endIdx];
          const dz = heroZ[endIdx + 1] - heroZ[endIdx];
          if (dx * dx + dz * dz <= 144400) {
            const hx = heroX[endIdx] + dx * frac;
            const hz = heroZ[endIdx] + dz * frac;
            const hpt = m.latLngToContainerPoint(toLatLng(hx, hz));
            if (penDown) ctx.lineTo(hpt.x, hpt.y);
          }
        }

        ctx.lineCap = "round";
        ctx.lineJoin = "round";
        ctx.strokeStyle = "rgba(5, 46, 22, 0.78)";
        ctx.lineWidth = zoom >= 4 ? 6.2 : 5.0;
        ctx.stroke();

        ctx.strokeStyle = "rgba(74, 222, 128, 0.92)";
        ctx.lineWidth = zoom >= 4 ? 3.0 : 2.3;
        ctx.stroke();
        ctx.restore();
      }

      // 2. Draw Selected Hyrule Compendium Objects (fast grid cluster at low zoom!)
      if (selectedObjectSet.size > 0 && objectsData) {
        const layerObjs = objectsData.layers?.[currentLayer] || {};
        const clusterCell = zoom <= 2 ? 32 : (zoom <= 4 ? 16 : 0);
        for (const objName of selectedObjectSet) {
          const pts = layerObjs[objName];
          if (!pts || !pts.length) continue;
          const col = hashColor(objName);
          if (clusterCell > 0) {
            const cells = new Map();
            for (let i = 0; i < pts.length; i++) {
              const pt = m.latLngToContainerPoint(toLatLng(pts[i][0], pts[i][1]));
              if (pt.x < -pad || pt.x > size.x + pad || pt.y < -pad || pt.y > size.y + pad) continue;
              const gx = Math.floor(pt.x / clusterCell);
              const gy = Math.floor(pt.y / clusterCell);
              const k = `${gx}:${gy}`;
              let cell = cells.get(k);
              if (!cell) {
                cell = { sx: 0, sy: 0, n: 0 };
                cells.set(k, cell);
              }
              cell.sx += pt.x;
              cell.sy += pt.y;
              cell.n++;
            }
            for (const cell of cells.values()) {
              const cx = cell.sx / cell.n;
              const cy = cell.sy / cell.n;
              const r = cell.n === 1 ? 5 : Math.min(18, 9 + Math.log2(cell.n) * 2.5);
              ctx.beginPath();
              ctx.arc(cx, cy, r, 0, Math.PI * 2);
              ctx.fillStyle = col.fill;
              ctx.fill();
              ctx.lineWidth = 1.5;
              ctx.strokeStyle = col.stroke;
              ctx.stroke();
              if (cell.n > 1) {
                ctx.fillStyle = "#fff";
                ctx.font = "700 10px Calamity, sans-serif";
                ctx.textAlign = "center";
                ctx.textBaseline = "middle";
                ctx.fillText(String(cell.n), cx, cy + 0.5);
              }
              newObjHits.push({ name: objName, n: cell.n, x: cx, y: cy, r: Math.max(8, r + 2) });
            }
          } else {
            ctx.fillStyle = col.fill;
            ctx.strokeStyle = col.stroke;
            ctx.lineWidth = 1.6;
            for (let i = 0; i < pts.length; i++) {
              const pt = m.latLngToContainerPoint(toLatLng(pts[i][0], pts[i][1]));
              if (pt.x < -pad || pt.x > size.x + pad || pt.y < -pad || pt.y > size.y + pad) continue;
              ctx.beginPath();
              ctx.arc(pt.x, pt.y, 5.5, 0, Math.PI * 2);
              ctx.fill();
              ctx.stroke();
              newObjHits.push({ name: objName, n: 1, x: pt.x, y: pt.y, r: 9 });
            }
          }
        }
      }

      // 3. Draw Place Labels (decluttered, zoom-tiered)
      if (userState.showLabels) {
        const list = labelsByLayer[currentLayer] || [];
        const placedBoxes = [];
        ctx.save();
        ctx.textAlign = "center";
        ctx.textBaseline = "middle";
        const zFloor = Math.floor(zoom);
        for (let i = 0; i < list.length; i++) {
          const lb = list[i];
          if (zFloor < lb.minZ || zFloor > lb.maxZ + 2) continue;
          const pt = m.latLngToContainerPoint(toLatLng(lb.x, lb.z));
          if (pt.x < -80 || pt.x > size.x + 80 || pt.y < -20 || pt.y > size.y + 20) continue;
          const isMajor = lb.minZ <= 1;
          const fs = isMajor ? (zoom <= 1 ? 12 : 14) : (lb.minZ <= 3 ? 11.5 : 10.5);
          ctx.font = `${isMajor ? "700" : "400"} ${fs}px Calamity, sans-serif`;
          const tw = ctx.measureText(lb.name).width;
          const box = [pt.x - tw / 2 - 4, pt.y - fs / 2 - 2, pt.x + tw / 2 + 4, pt.y + fs / 2 + 2];
          let overlaps = false;
          for (let j = 0; j < placedBoxes.length; j++) {
            const b = placedBoxes[j];
            if (box[0] < b[2] && box[2] > b[0] && box[1] < b[3] && box[3] > b[1]) {
              overlaps = true;
              break;
            }
          }
          if (overlaps) continue;
          placedBoxes.push(box);
          ctx.lineWidth = 3.2;
          ctx.strokeStyle = "rgba(0, 0, 0, 0.85)";
          ctx.strokeText(lb.name, pt.x, pt.y);
          ctx.fillStyle = isMajor ? "rgba(245, 224, 152, 0.92)" : "rgba(232, 238, 234, 0.84)";
          ctx.fillText(lb.name, pt.x, pt.y);
        }
        ctx.restore();
      }

      // 4. Draw Visible Markers + Dynamic Active Quest Objectives
      const scaleFactor = zoom <= 1 ? 0.84 : (zoom <= 2 ? 0.94 : (zoom >= 5 ? 1.16 : 1.04));
      let visibleOnLayer = 0;

      const drawMarker = (mk, forceHighlight = false) => {
        const pt = m.latLngToContainerPoint(toLatLng(mk.x, mk.z));
        if (pt.x < -pad || pt.x > size.x + pad || pt.y < -pad || pt.y > size.y + pad) return;
        visibleOnLayer++;
        const done = isMarkerDone(mk);
        const found = !done && isMarkerFound(mk);
        const isSel = forceHighlight || (selectedMarker && selectedMarker.id === mk.id);
        const isHov = hoveredMarker && hoveredMarker.id === mk.id;

        const meta = CAT_META.get(mk.cat) || { w: 22, h: 22 };
        let w = meta.w * scaleFactor;
        let h = meta.h * scaleFactor;
        if (isSel || isHov) {
          w *= 1.24;
          h *= 1.24;
        }

        // Glow ring for ZGW custom chests, selected, found shrines, or active quest objectives
        if (isSel) {
          ctx.beginPath();
          ctx.arc(pt.x, pt.y, Math.max(w, h) * 0.78, 0, Math.PI * 2);
          ctx.fillStyle = "rgba(250, 204, 21, 0.25)";
          ctx.fill();
          ctx.lineWidth = 2.5;
          ctx.strokeStyle = "#fde047";
          ctx.stroke();
        } else if (mk.cat === "ZGW Custom Chest" && !done) {
          ctx.beginPath();
          ctx.arc(pt.x, pt.y, Math.max(w, h) * 0.62, 0, Math.PI * 2);
          ctx.fillStyle = "rgba(230, 198, 103, 0.2)";
          ctx.fill();
          ctx.lineWidth = 1.4;
          ctx.strokeStyle = "rgba(243, 214, 125, 0.8)";
          ctx.stroke();
        } else if (found) {
          ctx.beginPath();
          ctx.arc(pt.x, pt.y, Math.max(w, h) * 0.62, 0, Math.PI * 2);
          ctx.fillStyle = "rgba(245, 158, 11, 0.22)";
          ctx.fill();
          ctx.lineWidth = 1.8;
          ctx.strokeStyle = "#fbbf24";
          ctx.stroke();
        }

        const ic = loadIcon(getIconUrl(mk));
        ctx.save();
        ctx.globalAlpha = done && !isSel ? 0.42 : 1.0;
        if (ic.ready) {
          ctx.drawImage(ic.img, pt.x - w / 2, pt.y - h / 2, w, h);
        } else {
          ctx.beginPath();
          ctx.arc(pt.x, pt.y, 7, 0, Math.PI * 2);
          ctx.fillStyle = "#e6c667";
          ctx.fill();
          ctx.strokeStyle = "#000";
          ctx.lineWidth = 1.5;
          ctx.stroke();
        }
        ctx.restore();

        // Crisp green check badge for completed markers
        if (done) {
          const bx = pt.x + w * 0.36;
          const by = pt.y + h * 0.34;
          ctx.beginPath();
          ctx.arc(bx, by, 5.5, 0, Math.PI * 2);
          ctx.fillStyle = "#16a34a";
          ctx.fill();
          ctx.lineWidth = 1.3;
          ctx.strokeStyle = "#052e16";
          ctx.stroke();
          ctx.beginPath();
          ctx.moveTo(bx - 2.8, by + 0.1);
          ctx.lineTo(bx - 0.7, by + 2.2);
          ctx.lineTo(bx + 3.0, by - 2.0);
          ctx.strokeStyle = "#fff";
          ctx.lineWidth = 1.6;
          ctx.stroke();
        }

        newHits.push({ mk, x: pt.x, y: pt.y, r: Math.max(13, Math.max(w, h) * 0.58) });
      };

      for (let i = 0; i < allMarkers.length; i++) {
        const mk = allMarkers[i];
        if (mk.layer !== currentLayer) continue;
        const isSel = selectedMarker && selectedMarker.id === mk.id;
        if (!isSel) {
          if (!enabledSet.has(mk.cat)) continue;
          if (userState.hideCompleted && isMarkerDone(mk)) continue;
        }
        drawMarker(mk, isSel);
      }

      if (enabledSet.has("Quest Objective")) {
        for (let i = 0; i < dynamicObjectives.length; i++) {
          const obj = dynamicObjectives[i];
          if (obj.layer !== currentLayer) continue;
          drawMarker(obj, selectedMarker && selectedMarker.id === obj.id);
        }
      }

      // 5. Draw Live Player Movement Trail + Directional LIVE Arrow (or Save-File LINK Pin)
      if (liveTracking && livePlayer && livePlayer.layer === currentLayer) {
        // Draw breadcrumb trail
        if (userState.liveShowTrail && liveTrail.length >= 2) {
          ctx.save();
          ctx.beginPath();
          let started = false;
          for (let i = 0; i < liveTrail.length; i++) {
            const tp = liveTrail[i];
            if (tp.layer !== currentLayer) {
              started = false;
              continue;
            }
            const pt = m.latLngToContainerPoint(toLatLng(tp.x, tp.z));
            if (!started) {
              ctx.moveTo(pt.x, pt.y);
              started = true;
            } else {
              ctx.lineTo(pt.x, pt.y);
            }
          }
          ctx.strokeStyle = "rgba(56, 189, 248, 0.78)";
          ctx.lineWidth = 3;
          ctx.lineCap = "round";
          ctx.lineJoin = "round";
          ctx.stroke();
          ctx.restore();
        }

        const lp = m.latLngToContainerPoint(toLatLng(livePlayer.x, livePlayer.z));
        if (lp.x >= -pad && lp.x <= size.x + pad && lp.y >= -pad && lp.y <= size.y + pad) {
          ctx.save();
          ctx.beginPath();
          ctx.arc(lp.x, lp.y, 17, 0, Math.PI * 2);
          ctx.fillStyle = "rgba(56, 189, 248, 0.24)";
          ctx.fill();
          ctx.lineWidth = 2.2;
          ctx.strokeStyle = "#38bdf8";
          ctx.stroke();

          ctx.save();
          ctx.translate(lp.x, lp.y);
          ctx.rotate(livePlayer.heading || 0);
          ctx.beginPath();
          ctx.moveTo(0, -11);
          ctx.lineTo(8.5, 8);
          ctx.lineTo(0, 3.5);
          ctx.lineTo(-8.5, 8);
          ctx.closePath();
          ctx.fillStyle = "#22d3ee";
          ctx.fill();
          ctx.lineWidth = 2.2;
          ctx.strokeStyle = "#ffffff";
          ctx.stroke();
          ctx.restore();

          ctx.font = "700 11px Calamity, sans-serif";
          ctx.textAlign = "center";
          ctx.lineWidth = 3;
          ctx.strokeStyle = "#000";
          ctx.strokeText("LIVE", lp.x, lp.y - 20);
          ctx.fillStyle = "#7dd3fc";
          ctx.fillText("LIVE", lp.x, lp.y - 20);
          ctx.restore();
        }
      } else if (savePlayer && savePlayer.layer === currentLayer) {
        const lp = m.latLngToContainerPoint(toLatLng(savePlayer.x, savePlayer.z));
        if (lp.x >= -pad && lp.x <= size.x + pad && lp.y >= -pad && lp.y <= size.y + pad) {
          ctx.save();
          ctx.beginPath();
          ctx.arc(lp.x, lp.y, 14, 0, Math.PI * 2);
          ctx.fillStyle = "rgba(250, 204, 21, 0.25)";
          ctx.fill();
          ctx.lineWidth = 2;
          ctx.strokeStyle = "#fde047";
          ctx.stroke();

          // Gold triangle arrow
          ctx.beginPath();
          ctx.moveTo(lp.x, lp.y - 10);
          ctx.lineTo(lp.x + 8, lp.y + 7);
          ctx.lineTo(lp.x, lp.y + 3);
          ctx.lineTo(lp.x - 8, lp.y + 7);
          ctx.closePath();
          ctx.fillStyle = "#facc15";
          ctx.fill();
          ctx.lineWidth = 1.8;
          ctx.strokeStyle = "#0a0d0b";
          ctx.stroke();

          ctx.font = "700 11px Calamity, sans-serif";
          ctx.textAlign = "center";
          ctx.lineWidth = 3;
          ctx.strokeStyle = "#000";
          ctx.strokeText("SAVE", lp.x, lp.y - 17);
          ctx.fillStyle = "#fde047";
          ctx.fillText("SAVE", lp.x, lp.y - 17);
          ctx.restore();
        }
      }

      // 5b. Draw Hero's Path Death (R.I.P.) Markers & Glowing Playback Head on top of icons
      if (isHeroPathVisible()) {
        const endIdx = Math.max(0, Math.min(heroCount - 1, Math.floor(heroCursor)));
        const curCode = currentLayer === "sky" ? 0 : (currentLayer === "depths" ? 2 : 1);

        // Death markers (red circle + crisp white X)
        if (userState.heroShowDeaths && heroDeathIndices.length) {
          ctx.save();
          for (let k = 0; k < heroDeathIndices.length; k++) {
            const di = heroDeathIndices[k];
            if (di > endIdx) break;
            if (heroLayer[di] !== curCode) continue;
            const pt = m.latLngToContainerPoint(toLatLng(heroX[di], heroZ[di]));
            if (pt.x < -pad || pt.x > size.x + pad || pt.y < -pad || pt.y > size.y + pad) continue;
            ctx.beginPath();
            ctx.arc(pt.x, pt.y, 7.5, 0, Math.PI * 2);
            ctx.fillStyle = "rgba(185, 28, 28, 0.92)";
            ctx.fill();
            ctx.lineWidth = 1.6;
            ctx.strokeStyle = "#fef2f2";
            ctx.stroke();
            ctx.beginPath();
            ctx.moveTo(pt.x - 3.4, pt.y - 3.4);
            ctx.lineTo(pt.x + 3.4, pt.y + 3.4);
            ctx.moveTo(pt.x + 3.4, pt.y - 3.4);
            ctx.lineTo(pt.x - 3.4, pt.y + 3.4);
            ctx.lineWidth = 2.0;
            ctx.strokeStyle = "#ffffff";
            ctx.stroke();
          }
          ctx.restore();
        }

        // Current Hero's Path playback head (interpolated position + directional arrow)
        if (heroLayer[endIdx] === curCode) {
          let hx = heroX[endIdx];
          let hz = heroZ[endIdx];
          let heading = 0;
          const frac = heroCursor - endIdx;
          if (frac > 0.01 && endIdx + 1 < heroCount && heroLayer[endIdx + 1] === curCode && (heroFlags[endIdx] & 3) === 0) {
            const dx = heroX[endIdx + 1] - heroX[endIdx];
            const dz = heroZ[endIdx + 1] - heroZ[endIdx];
            if (dx * dx + dz * dz <= 144400) {
              hx += dx * frac;
              hz += dz * frac;
            }
          }
          // Compute travel heading from recent non-stationary step
          for (let j = endIdx; j > Math.max(0, endIdx - 8); j--) {
            if (heroLayer[j - 1] !== curCode || (heroFlags[j - 1] & 3) !== 0) break;
            const dx = heroX[j] - heroX[j - 1];
            const dz = heroZ[j] - heroZ[j - 1];
            if (dx * dx + dz * dz >= 4) {
              heading = Math.atan2(dx, -dz);
              break;
            }
          }
          const hp = m.latLngToContainerPoint(toLatLng(hx, hz));
          if (hp.x >= -pad && hp.x <= size.x + pad && hp.y >= -pad && hp.y <= size.y + pad) {
            ctx.save();
            ctx.beginPath();
            ctx.arc(hp.x, hp.y, 16, 0, Math.PI * 2);
            ctx.fillStyle = "rgba(74, 222, 128, 0.28)";
            ctx.fill();
            ctx.lineWidth = 2.2;
            ctx.strokeStyle = "#4ade80";
            ctx.stroke();

            ctx.save();
            ctx.translate(hp.x, hp.y);
            ctx.rotate(heading);
            ctx.beginPath();
            ctx.moveTo(0, -10.5);
            ctx.lineTo(8, 7.5);
            ctx.lineTo(0, 3.2);
            ctx.lineTo(-8, 7.5);
            ctx.closePath();
            ctx.fillStyle = "#4ade80";
            ctx.fill();
            ctx.lineWidth = 2;
            ctx.strokeStyle = "#052e16";
            ctx.stroke();
            ctx.restore();

            const tagTxt = heroPlaying ? (heroDir > 0 ? "▶ HERO" : "◀ HERO") : "HERO";
            ctx.font = "700 10.5px Calamity, sans-serif";
            ctx.textAlign = "center";
            ctx.lineWidth = 3;
            ctx.strokeStyle = "#000";
            ctx.strokeText(tagTxt, hp.x, hp.y - 19);
            ctx.fillStyle = "#86efac";
            ctx.fillText(tagTxt, hp.x, hp.y - 19);
            ctx.restore();
          }
        }
      }

      hitList = newHits;
      objHitList = newObjHits;
      const statEl = document.getElementById("railStat");
      if (statEl) statEl.textContent = String(visibleOnLayer);
    },
  });

  function requestRedraw() {
    if (canvasLayer) canvasLayer._schedule();
  }

  function findHitsAt(containerPt) {
    const found = [];
    for (let i = hitList.length - 1; i >= 0; i--) {
      const h = hitList[i];
      const d = Math.hypot(containerPt.x - h.x, containerPt.y - h.y);
      if (d <= h.r) found.push({ mk: h.mk, d });
    }
    found.sort((a, b) => a.d - b.d);
    return found.map((f) => f.mk);
  }

  // Layer switching
  function setLayer(layer, syncUrl = true) {
    if (!["surface", "sky", "depths"].includes(layer)) return;
    currentLayer = layer;
    if (tileLayer) map.removeLayer(tileLayer);
    const bounds = mapBounds();
    tileLayer = mapPack ? new HDTileLayer("", {
      mapLayer: layer,
      // Always 2x supersampled HD tiles (564px native JPEG rendered into 282px CSS tile)
      // At map zoom 5+, loads full 36,096 x 36,096 level-6 native tiles!
      tileSize: TILE_SIZE / 2,
      zoomOffset: 1,
      minZoom: 0,
      maxNativeZoom: 5,
      maxZoom: 8,
      bounds,
      noWrap: true,
      keepBuffer: 2,
    }) : new StockTileLayer("", {
      mapLayer: layer,
      tileSize: 1024,
      zoomOffset: STOCK_ZOOM_OFFSET,
      minZoom: 0,
      minNativeZoom: 0,
      maxNativeZoom: 7 - STOCK_ZOOM_OFFSET,
      maxZoom: 8,
      bounds,
      noWrap: true,
      keepBuffer: 2,
    });
    tileLayer.addTo(map);
    tileLayer.bringToBack();

    document.querySelectorAll(".cm-layer-btn").forEach((btn) => {
      const on = btn.dataset.layer === layer;
      btn.classList.toggle("active", on);
      btn.setAttribute("aria-selected", String(on));
    });
    requestRedraw();
    if (syncUrl) pushParentState();
  }

  function pushParentState() {
    if (window.parent === window) return;
    const msg = { type: "zgw-map-state", layer: currentLayer };
    if (selectedMarker?.zgwChestId) msg.chest = selectedMarker.zgwChestId;
    else if (selectedMarker?.id) msg.marker = selectedMarker.id;
    window.parent.postMessage(msg, window.location.origin);
  }

  function flyToMarker(mk, targetZoom = 4) {
    if (!mk) return;
    if (mk.layer && mk.layer !== currentLayer) setLayer(mk.layer, false);
    if (!enabledSet.has(mk.cat)) {
      enabledSet.add(mk.cat);
      persistUserState();
    }
    selectedMarker = mk;
    stackedMarkers = null;
    map.setView(toLatLng(mk.x, mk.z), Math.max(map.getZoom(), targetZoom), { animate: true });
    renderDetailCard();
    if (currentTab === "filters") renderDrawer();
    requestRedraw();
    pushParentState();
  }

  function flyToPoint(x, y, z, label = "", targetZoom = 4) {
    const ly = y >= 700 ? "sky" : (y < -120 ? "depths" : "surface");
    if (ly !== currentLayer) setLayer(ly, false);
    map.setView(toLatLng(x, z), Math.max(map.getZoom(), targetZoom), { animate: true });
    requestRedraw();
  }

  // Detail Card Rendering (single marker OR stacked marker list!)
  function renderDetailCard() {
    const el = document.getElementById("detailCard");
    if (!el) return;
    if (stackedMarkers && stackedMarkers.length > 1) {
      let html = `
        <div class="cm-detail-head">
          <div style="flex:1">
            <div class="cm-detail-cat">OVERLAPPING MARKERS (${stackedMarkers.length})</div>
            <h3 class="cm-detail-title">Choose a location to inspect</h3>
          </div>
          <button class="cm-icon-btn" data-action="close-detail" title="Close">✕</button>
        </div>
        <div class="cm-stack-list">
      `;
      for (const m of stackedMarkers) {
        const done = isMarkerDone(m);
        html += `
          <button class="cm-row-card" data-action="pick-stack" data-id="${escHtml(m.id)}">
            <img src="${escHtml(getIconUrl(m))}" alt="" />
            <div class="cm-row-main">
              <div class="cm-row-title">${escHtml(m.name)}</div>
              <div class="cm-row-sub">${escHtml(m.cat)}${m.vanilla ? ` · Vanilla: ${escHtml(m.vanilla)}` : (m.sub ? ` · ${escHtml(m.sub)}` : "")}</div>
            </div>
            ${done ? `<span class="cm-tag done">Done</span>` : ""}
          </button>
        `;
      }
      html += `</div>`;
      el.innerHTML = html;
      el.hidden = false;
      return;
    }

    const m = selectedMarker;
    if (!m) {
      el.hidden = true;
      el.innerHTML = "";
      return;
    }

    const done = isMarkerDone(m);
    const saveDone = isMarkerSaveDone(m);
    const found = !done && isMarkerFound(m);
    const hasManual = Object.prototype.hasOwnProperty.call(userState.manual, m.id);
    const isAutoTrackable = Boolean(m.track);

    let statusHtml = "";
    if (done) {
      const src = hasManual ? "Marked Done Manually" : "Completed in Save";
      statusHtml = `<div class="cm-status-badge done">✓ ${src}</div>`;
    } else if (found) {
      statusHtml = `<div class="cm-status-badge found">◆ Shrine Discovered (Not Cleared Yet)</div>`;
    } else if (saveSnapshot?.status === "ready" && isAutoTrackable) {
      statusHtml = `<div class="cm-status-badge open">○ Not Completed in Save</div>`;
    } else if (hasManual) {
      statusHtml = `<div class="cm-status-badge open">○ Marked Undone Manually</div>`;
    }

    // Quest info enrichment
    let questHtml = "";
    if (m.questId && questById.has(m.questId)) {
      const q = questById.get(m.questId);
      const qst = saveQuestState[q.id];
      const stLabel = qst ? qst[0] : "unknown";
      const curStep = qst ? q.steps.find((s) => s.name === qst[1]) : null;
      const stepText = curStep?.text || q.steps.find((s) => s.text)?.text || "";
      questHtml = `
        <div class="cm-detail-meta">
          ${q.giver ? `<span class="cm-meta-chip">Giver: ${escHtml(q.giver)}</span>` : ""}
          ${q.region ? `<span class="cm-meta-chip">${escHtml(q.region)}</span>` : ""}
          ${qst ? `<span class="cm-meta-chip">Status: ${escHtml(stLabel.toUpperCase())}</span>` : ""}
        </div>
        ${stepText ? `<div class="cm-detail-desc">${escHtml(stepText)}</div>` : ""}
      `;
    }

    // Shop stock list (with ZGW renames + live owned state!)
    let shopHtml = "";
    if (Array.isArray(m.shopItems) && m.shopItems.length) {
      const primary = m.shopItems.filter((it) => !it.rebuy);
      const rebuyCount = m.shopItems.length - primary.length;
      const list = primary.length ? primary : m.shopItems.slice(0, 12);
      shopHtml = `<div class="cm-shop-list"><div style="font-size:11px;color:var(--gold);font-weight:700;margin-bottom:2px;">ARMOR SOLD HERE${rebuyCount ? ` (+${rebuyCount} rebuy items)` : ""}</div>`;
      for (const it of list) {
        const owned = saveOutfits[it.pieceId]?.[0] >= 0;
        const unit = it.currency === "poe" ? " Poes" : " R";
        shopHtml += `
          <div class="cm-shop-item">
            <div class="cm-shop-item-name">
              <span>${owned ? "✓ " : ""}${escHtml(it.zgw)}</span>
              ${it.renamed ? `<small>Vanilla: ${escHtml(it.vanilla)}</small>` : ""}
            </div>
            ${it.price != null ? `<span class="cm-shop-price">${it.price}${unit}</span>` : ""}
            ${it.wikiUrl ? `<button class="cm-btn sm" data-action="open-wiki" data-url="${escHtml(it.wikiUrl)}">Wiki</button>` : ""}
          </div>
        `;
      }
      shopHtml += `</div>`;
    }

    const thumbHtml = m.thumb
      ? `<img class="cm-detail-thumb" src="${escHtml(m.thumb)}" alt="" />`
      : `<img class="cm-detail-icon" src="${escHtml(getIconUrl(m))}" alt="" />`;

    const coordStr = `${Math.round(m.x)}, ${Math.round(m.z)}, ${Math.round(m.y ?? 0)}`;
    el.innerHTML = `
      <div class="cm-detail-head">
        ${thumbHtml}
        <div style="flex:1;min-width:0">
          <div class="cm-detail-cat">${escHtml(m.cat)} · ${layerLabel(m.layer)}</div>
          <h3 class="cm-detail-title">${escHtml(m.name)}</h3>
          ${m.vanilla ? `<div class="cm-vanilla-tag">Vanilla Name: ${escHtml(m.vanilla)}</div>` : ""}
        </div>
        <button class="cm-icon-btn" data-action="close-detail" title="Close">✕</button>
      </div>
      ${statusHtml}
      ${m.sub && !m.vanilla ? `<div class="cm-detail-meta"><span class="cm-meta-chip">${escHtml(m.sub)}</span></div>` : ""}
      ${m.desc ? `<div class="cm-detail-desc">${escHtml(m.desc)}</div>` : ""}
      ${questHtml}
      ${shopHtml}
      <div class="cm-detail-meta">
        <span class="cm-meta-chip">Coords (X, Z, Y): ${escHtml(coordStr)}</span>
        ${m.mapUnit ? `<span class="cm-meta-chip">Grid ${escHtml(m.mapUnit)}</span>` : ""}
      </div>
      <div class="cm-detail-actions">
        <button class="cm-btn ${done ? "success" : "primary"}" data-action="toggle-done" data-id="${escHtml(m.id)}">
          ${done ? "✓ Completed (Unmark)" : "○ Mark Completed"}
        </button>
        ${hasManual ? `<button class="cm-btn sm" data-action="reset-manual" data-id="${escHtml(m.id)}" title="Revert to automatic save status">Auto</button>` : ""}
        ${m.wikiUrl ? `<button class="cm-btn primary" data-action="open-wiki" data-url="${escHtml(m.wikiUrl)}">Open ZGW Wiki</button>` : ""}
        <button class="cm-btn sm" data-action="copy-coords" data-coords="${escHtml(coordStr)}">Copy Coords</button>
      </div>
    `;
    el.hidden = false;
  }

  // Category counters
  function computeCatCounts() {
    const counts = new Map();
    for (const m of allMarkers) {
      let c = counts.get(m.cat);
      if (!c) {
        c = { total: 0, done: 0, layerTotal: 0 };
        counts.set(m.cat, c);
      }
      c.total++;
      if (isMarkerDone(m)) c.done++;
      if (m.layer === currentLayer) c.layerTotal++;
    }
    counts.set("Quest Objective", {
      total: dynamicObjectives.length,
      done: 0,
      layerTotal: dynamicObjectives.filter((o) => o.layer === currentLayer).length,
    });
    return counts;
  }

  // Drawer Tab Rendering
  function renderDrawer() {
    const body = document.getElementById("drawerBody");
    const ey = document.getElementById("drawerEyebrow");
    const ti = document.getElementById("drawerTitle");
    if (!body) return;
    const [eyebrow, title] = TAB_TITLES[currentTab] || ["COMPLETE MAP", "Tools"];
    if (ey) ey.textContent = eyebrow;
    if (ti) ti.textContent = title;

    if (currentTab === "filters") renderFiltersTab(body);
    else if (currentTab === "live") renderLiveTab(body);
    else if (currentTab === "hero") renderHeroTab(body);
    else if (currentTab === "search") renderSearchTab(body);
    else if (currentTab === "progress") renderProgressTab(body);
    else if (currentTab === "quests") renderQuestsTab(body);
    else if (currentTab === "outfits") renderOutfitsTab(body);
    else if (currentTab === "compendium") renderCompendiumTab(body);
    else if (currentTab === "settings") renderSettingsTab(body);
    syncLivePreviewSubscription();
    syncHeroRailState();
  }

  function heroLayerName(code) {
    return code === 0 ? "sky" : (code === 2 ? "depths" : "surface");
  }

  function isHeroPathVisible() {
    return heroCount > 0 && ((drawerOpen && currentTab === "hero") || currentTab === "hero" || userState.heroKeepVisible);
  }

  function syncHeroRailState() {
    const btn = document.getElementById("railBtnHero");
    if (btn) btn.classList.toggle("hero-on", isHeroPathVisible());
  }

  function formatHeroClock(idx) {
    if (heroCount <= 1) return "0:00:00";
    const totalSecs = (heroData?.playtime && heroData.playtime > 0)
      ? heroData.playtime
      : heroCount * 6;
    const secs = Math.max(0, Math.round((idx / (heroCount - 1)) * totalSecs));
    const h = Math.floor(secs / 3600);
    const m = Math.floor((secs % 3600) / 60);
    const s = secs % 60;
    return `${h}:${String(m).padStart(2, "0")}:${String(s).padStart(2, "0")}`;
  }

  function applyHeroPathData(data) {
    heroData = data || null;
    if (!data || !data.ok || typeof data.rawBase64 !== "string" || !data.rawBase64.length) {
      heroCount = 0;
      heroX = null;
      heroZ = null;
      heroLayer = null;
      heroFlags = null;
      heroDeathIndices = [];
      heroCursor = 0;
      stopHeroPlayback(false);
      syncHeroRailState();
      if (currentTab === "hero") renderDrawer();
      requestRedraw();
      return;
    }

    const bin = atob(data.rawBase64);
    const n = Math.floor(bin.length / 4);
    const prevCount = heroCount;
    const wasAtEnd = prevCount === 0 || heroCursor >= prevCount - 2;

    const xs = new Int16Array(n);
    const zs = new Int16Array(n);
    const lys = new Uint8Array(n);
    const fls = new Uint8Array(n);
    const deaths = [];

    for (let i = 0; i < n; i++) {
      const o = i * 4;
      const w = (
        bin.charCodeAt(o) |
        (bin.charCodeAt(o + 1) << 8) |
        (bin.charCodeAt(o + 2) << 16) |
        (bin.charCodeAt(o + 3) << 24)
      ) >>> 0;
      const zMag = (w >>> 20) & 0xfff;
      const zNeg = (w >>> 19) & 1;
      const xMag = (w >>> 6) & 0x1fff;
      const xNeg = (w >>> 5) & 1;
      const lc = (w >>> 3) & 3;
      const warp = (w >>> 2) & 1;
      const death = (w >>> 1) & 1;
      xs[i] = xNeg ? -xMag : xMag;
      zs[i] = zNeg ? -zMag : zMag;
      lys[i] = lc === 0 ? 0 : (lc === 2 ? 2 : 1);
      fls[i] = warp | (death << 1);
      if (death) deaths.push(i);
    }

    heroCount = n;
    heroX = xs;
    heroZ = zs;
    heroLayer = lys;
    heroFlags = fls;
    heroDeathIndices = deaths;

    if (wasAtEnd) {
      heroCursor = Math.max(0, n - 1);
    } else {
      heroCursor = Math.max(0, Math.min(n - 1, heroCursor));
    }

    syncHeroRailState();
    if (currentTab === "hero") {
      renderDrawer();
      if (userState.heroAutoLayer && n > 0) {
        const targetLy = heroLayerName(heroLayer[Math.round(heroCursor)]);
        if (targetLy !== currentLayer) setLayer(targetLy, false);
      }
    }
    requestRedraw();
  }

  function updateHeroDomReadout() {
    if (heroCount <= 0) return;
    const idx = Math.max(0, Math.min(heroCount - 1, Math.round(heroCursor)));
    const ly = heroLayerName(heroLayer[idx]);
    const x = heroX[idx];
    const yHud = -heroZ[idx];
    const slider = document.getElementById("heroSlider");
    if (slider && Number(slider.value) !== idx) slider.value = String(idx);
    const timeEl = document.getElementById("heroTimeNow");
    if (timeEl) timeEl.textContent = formatHeroClock(idx);
    const idxEl = document.getElementById("heroIdxNow");
    if (idxEl) idxEl.textContent = `${(idx + 1).toLocaleString()} / ${heroCount.toLocaleString()}`;
    const coordEl = document.getElementById("heroCoordNow");
    if (coordEl) coordEl.textContent = `${x}, ${yHud}`;
    const pill = document.getElementById("heroLayerBadge");
    if (pill) {
      pill.textContent = layerLabel(ly);
      pill.className = `cm-layer-pill ${ly}`;
    }
    const playBtn = document.getElementById("heroBtnPlay");
    if (playBtn) {
      const isFwdPlaying = heroPlaying && heroDir > 0;
      playBtn.innerHTML = isFwdPlaying
        ? `<svg viewBox="0 0 24 24" width="15" height="15" fill="currentColor"><rect x="6" y="4" width="4" height="16" rx="1"/><rect x="14" y="4" width="4" height="16" rx="1"/></svg>`
        : `<svg viewBox="0 0 24 24" width="15" height="15" fill="currentColor"><polygon points="6,4 20,12 6,20"/></svg>`;
      playBtn.classList.toggle("active", isFwdPlaying);
    }
    const rewBtn = document.getElementById("heroBtnRew");
    if (rewBtn) rewBtn.classList.toggle("active", heroPlaying && heroDir < 0);
    const ffBtn = document.getElementById("heroBtnFf");
    if (ffBtn) ffBtn.classList.toggle("active", heroPlaying && heroDir > 0 && heroSpeedMult >= 60);
    drawHeroTimelineCanvas();
  }

  function setHeroCursor(nextIdx, opts = {}) {
    if (heroCount <= 0) return;
    const { autoLayer = true, follow = false, animatePan = false } = opts;
    heroCursor = Math.max(0, Math.min(heroCount - 1, nextIdx));
    const idx = Math.round(heroCursor);
    const targetLy = heroLayerName(heroLayer[idx]);
    if (autoLayer && userState.heroAutoLayer && targetLy !== currentLayer) {
      setLayer(targetLy, false);
    }
    if (follow && userState.heroFollow && Date.now() - lastUserDragAt > 2500) {
      const fl = Math.floor(heroCursor);
      const frac = heroCursor - fl;
      let hx = heroX[fl];
      let hz = heroZ[fl];
      if (frac > 0.01 && fl + 1 < heroCount && heroLayer[fl + 1] === heroLayer[fl] && (heroFlags[fl] & 3) === 0) {
        const dx = heroX[fl + 1] - heroX[fl];
        const dz = heroZ[fl + 1] - heroZ[fl];
        if (dx * dx + dz * dz <= 144400) {
          hx += dx * frac;
          hz += dz * frac;
        }
      }
      map?.panTo(toLatLng(hx, hz), { animate: animatePan });
    }
    updateHeroDomReadout();
    requestRedraw();
  }

  function stopHeroPlayback(syncUi = true) {
    heroPlaying = false;
    if (heroRafId) {
      cancelAnimationFrame(heroRafId);
      heroRafId = null;
    }
    heroLastTick = 0;
    if (syncUi) updateHeroDomReadout();
    requestRedraw();
  }

  function heroTick(ts) {
    if (!heroPlaying || heroCount <= 1) {
      heroRafId = null;
      return;
    }
    if (!heroLastTick) heroLastTick = ts;
    const dt = Math.min(0.1, (ts - heroLastTick) / 1000);
    heroLastTick = ts;

    const next = heroCursor + heroDir * heroSpeed * dt;
    if (heroDir > 0 && next >= heroCount - 1) {
      setHeroCursor(heroCount - 1, { autoLayer: true, follow: true });
      stopHeroPlayback(true);
      return;
    }
    if (heroDir < 0 && next <= 0) {
      setHeroCursor(0, { autoLayer: true, follow: true });
      stopHeroPlayback(true);
      return;
    }
    setHeroCursor(next, { autoLayer: true, follow: true });
    heroRafId = requestAnimationFrame(heroTick);
  }

  function startHeroPlayback(dir = 1) {
    if (heroCount <= 1) return;
    heroDir = dir >= 0 ? 1 : -1;
    if (heroDir > 0 && heroCursor >= heroCount - 1.5) {
      setHeroCursor(0, { autoLayer: true, follow: true });
    } else if (heroDir < 0 && heroCursor <= 0.5) {
      setHeroCursor(heroCount - 1, { autoLayer: true, follow: true });
    }
    heroPlaying = true;
    heroLastTick = 0;
    lastUserDragAt = 0;
    if (!heroRafId) heroRafId = requestAnimationFrame(heroTick);
    updateHeroDomReadout();
    requestRedraw();
  }

  function setHeroSpeedMult(mult) {
    heroSpeedMult = mult;
    // 1x = 6 samples/sec (~36s/sec); 20x = 120 samples/sec; 200x = 1200 samples/sec
    heroSpeed = mult * 6;
  }

  function drawHeroTimelineCanvas() {
    const cv = document.getElementById("heroTimelineCanvas");
    if (!cv || heroCount <= 0) return;
    const w = cv.width;
    const h = cv.height;
    const ctx = cv.getContext("2d");
    if (!ctx) return;
    ctx.clearRect(0, 0, w, h);

    // Draw layer bands across timeline: Sky (gold), Surface (emerald), Depths (purple)
    const cols = ["#fde047", "#4ade80", "#c084fc"];
    for (let px = 0; px < w; px++) {
      const idx = Math.min(heroCount - 1, Math.floor((px / w) * heroCount));
      ctx.fillStyle = cols[heroLayer[idx]] || "#4ade80";
      ctx.fillRect(px, 0, 1, h);
    }
    // Dim unplayed portion right of cursor
    const curX = Math.round((heroCursor / Math.max(1, heroCount - 1)) * w);
    if (curX < w) {
      ctx.fillStyle = "rgba(8, 12, 10, 0.62)";
      ctx.fillRect(curX, 0, w - curX, h);
    }
    // Draw tiny crimson ticks for every death
    if (userState.heroShowDeaths && heroDeathIndices.length) {
      ctx.fillStyle = "#ef4444";
      for (let i = 0; i < heroDeathIndices.length; i++) {
        const dx = Math.round((heroDeathIndices[i] / Math.max(1, heroCount - 1)) * (w - 1));
        ctx.fillRect(dx, 0, 2, h);
      }
    }
    // Playhead indicator
    ctx.fillStyle = "#ffffff";
    ctx.fillRect(Math.max(0, Math.min(w - 2, curX - 1)), 0, 2, h);
  }

  function renderHeroTab(body) {
    if (!heroRequested && window.parent !== window) {
      heroRequested = true;
      window.parent.postMessage({ type: "zgw-heropath-load" }, window.location.origin);
    }

    if (heroCount <= 0) {
      const msg = heroData?.reason === "missingFootprint"
        ? "No <code>footprint.sav</code> found in the connected save slot yet."
        : "Connect your TotK Recomp or Ryujinx save folder to load your full Hero's Path journey from <code>footprint.sav</code>.";
      body.innerHTML = `
        <div class="cm-prog-card">
          <div style="font-size:12px;color:var(--gold);font-weight:700;margin-bottom:6px;">HERO'S PATH MODE</div>
          <div style="font-size:11.5px;color:var(--muted);line-height:1.5;margin-bottom:10px;">
            ${msg} Once loaded, your journey is also archived locally in <code>heros-path.json</code> so you can replay it anytime — even beyond TotK's 256-hour ring buffer.
          </div>
          <div style="display:flex;gap:6px;flex-wrap:wrap;">
            <button class="cm-btn primary" data-action="choose-save">Choose Save Folder</button>
            <button class="cm-btn" data-action="hero-refresh">Reload footprint.sav</button>
          </div>
        </div>
      `;
      return;
    }

    const idx = Math.max(0, Math.min(heroCount - 1, Math.round(heroCursor)));
    const curLy = heroLayerName(heroLayer[idx]);
    const totalClock = formatHeroClock(heroCount - 1);
    const lc = heroData?.layerCounts || { sky: 0, surface: 0, depths: 0 };
    const pct = (v) => Math.round((v / Math.max(1, heroCount)) * 100);
    const srcNote = heroData?.source === "save"
      ? `Synced from ${escHtml(heroData.slot || "save")}${heroData.archived ? " · Archived locally" : ""}`
      : "Loaded from local archive (heros-path.json)";

    let html = `
      <div class="cm-prog-card">
        <div style="display:flex;justify-content:space-between;align-items:center;gap:6px;margin-bottom:4px;">
          <strong style="color:#4ade80;font-size:12px;">● Journey Recorded (${heroCount.toLocaleString()} pts)</strong>
          <button class="cm-btn sm" data-action="hero-refresh" title="Reload footprint.sav">Refresh</button>
        </div>
        <div style="font-size:10.5px;color:var(--muted);">${srcNote}${heroData?.extendedBeyond256h ? " · <strong>Extended past 256h!</strong>" : ""}</div>
        <div class="cm-hero-stat-grid">
          <div class="cm-hero-stat"><strong style="color:#fde047;">${pct(lc.sky)}%</strong><span>Sky</span></div>
          <div class="cm-hero-stat"><strong style="color:#4ade80;">${pct(lc.surface)}%</strong><span>Surface</span></div>
          <div class="cm-hero-stat"><strong style="color:#d8b4fe;">${pct(lc.depths)}%</strong><span>Depths</span></div>
        </div>
      </div>

      <div class="cm-prog-card">
        <div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:4px;">
          <strong id="heroTimeNow" style="font-size:14px;color:#86efac;font-variant-numeric:tabular-nums;">${formatHeroClock(idx)}</strong>
          <span id="heroLayerBadge" class="cm-layer-pill ${curLy}">${layerLabel(curLy)}</span>
        </div>

        <input type="range" id="heroSlider" class="cm-hero-scrubber" min="0" max="${heroCount - 1}" step="1" value="${idx}" data-hero-scrub="1" />
        <canvas id="heroTimelineCanvas" class="cm-hero-timeline" width="290" height="10" title="Timeline: Gold = Sky, Green = Surface, Purple = Depths, Red = Deaths (click to scrub)"></canvas>

        <div class="cm-hero-meta-row">
          <span id="heroIdxNow">${(idx + 1).toLocaleString()} / ${heroCount.toLocaleString()}</span>
          <span id="heroCoordNow">${heroX[idx]}, ${-heroZ[idx]}</span>
          <span>Total ${totalClock}</span>
        </div>

        <div class="cm-hero-transport">
          <button class="cm-hero-btn" data-action="hero-start" title="Jump to Beginning" aria-label="Jump to Beginning"><svg viewBox="0 0 24 24" width="15" height="15" fill="currentColor"><rect x="5" y="5" width="2.5" height="14" rx="0.8"/><polygon points="19,5 9,12 19,19"/></svg></button>
          <button class="cm-hero-btn ${heroPlaying && heroDir < 0 ? "active" : ""}" id="heroBtnRew" data-action="hero-rewind" title="Rewind Journey" aria-label="Rewind"><svg viewBox="0 0 24 24" width="15" height="15" fill="currentColor"><polygon points="11,5 3,12 11,19"/><polygon points="21,5 13,12 21,19"/></svg></button>
          <button class="cm-hero-btn play-main ${heroPlaying && heroDir > 0 ? "active" : ""}" id="heroBtnPlay" data-action="hero-play-toggle" title="Play / Pause" aria-label="Play or Pause">${heroPlaying && heroDir > 0 ? `<svg viewBox="0 0 24 24" width="15" height="15" fill="currentColor"><rect x="6" y="4" width="4" height="16" rx="1"/><rect x="14" y="4" width="4" height="16" rx="1"/></svg>` : `<svg viewBox="0 0 24 24" width="15" height="15" fill="currentColor"><polygon points="6,4 20,12 6,20"/></svg>`}</button>
          <button class="cm-hero-btn ${heroPlaying && heroDir > 0 && heroSpeedMult >= 60 ? "active" : ""}" id="heroBtnFf" data-action="hero-ff" title="Fast-Forward" aria-label="Fast-Forward"><svg viewBox="0 0 24 24" width="15" height="15" fill="currentColor"><polygon points="3,5 11,12 3,19"/><polygon points="13,5 21,12 13,19"/></svg></button>
          <button class="cm-hero-btn" data-action="hero-end" title="Jump to Latest Position" aria-label="Jump to End"><svg viewBox="0 0 24 24" width="15" height="15" fill="currentColor"><polygon points="5,5 15,12 5,19"/><rect x="16.5" y="5" width="2.5" height="14" rx="0.8"/></svg></button>
        </div>

        <div class="cm-hero-speeds">
          ${[1, 5, 20, 60, 200].map((sp) => `
            <button class="cm-chip ${heroSpeedMult === sp ? "active" : ""}" data-action="hero-speed" data-speed="${sp}">${sp}×</button>
          `).join("")}
        </div>
        <div style="display:flex;gap:5px;">
          <button class="cm-btn sm primary" style="flex:1" data-action="hero-center">Center on Playback Head</button>
        </div>
      </div>

      <div class="cm-prog-card">
        <label class="cm-toggle-row">
          <span>Auto-Switch Sky / Surface / Depths</span>
          <input type="checkbox" data-toggle="heroAutoLayer" ${userState.heroAutoLayer ? "checked" : ""} />
        </label>
        <label class="cm-toggle-row">
          <span>Follow Journey Camera</span>
          <input type="checkbox" data-toggle="heroFollow" ${userState.heroFollow ? "checked" : ""} />
        </label>
        <label class="cm-toggle-row">
          <span>Show Death Markers (R.I.P.)</span>
          <input type="checkbox" data-toggle="heroShowDeaths" ${userState.heroShowDeaths ? "checked" : ""} />
        </label>
        <label class="cm-toggle-row">
          <span>Keep Path Visible on Other Tabs</span>
          <input type="checkbox" data-toggle="heroKeepVisible" ${userState.heroKeepVisible ? "checked" : ""} />
        </label>
        <div class="cm-toolbar" style="margin-top:6px;">
          <button class="cm-chip ${userState.heroTrailWindow === "all" ? "active" : ""}" style="flex:1;text-align:center;" data-action="hero-window" data-win="all">Full Journey</button>
          <button class="cm-chip ${userState.heroTrailWindow === "recent" ? "active" : ""}" style="flex:1;text-align:center;" data-action="hero-window" data-win="recent">Recent 1h Tail</button>
        </div>
      </div>
    `;

    if (heroDeathIndices.length > 0) {
      html += `
        <div class="cm-prog-card">
          <div style="display:flex;justify-content:space-between;align-items:center;">
            <strong style="color:#fca5a5;font-size:11.5px;">✕ DEATHS RECORDED (${heroDeathIndices.length})</strong>
            <button class="cm-btn sm" data-action="hero-toggle-deaths">${heroShowDeathsList ? "Hide" : "Show All"}</button>
          </div>
          ${heroShowDeathsList ? `
            <div class="cm-hero-death-list">
              ${heroDeathIndices.map((di, num) => {
                const dLy = heroLayerName(heroLayer[di]);
                return `
                  <button class="cm-death-row" data-action="hero-jump-idx" data-idx="${di}">
                    <span><strong>#${num + 1}</strong> · ${formatHeroClock(di)}</span>
                    <span class="cm-layer-pill ${dLy}">${layerLabel(dLy)}</span>
                    <span style="color:var(--muted);font-variant-numeric:tabular-nums;">${heroX[di]}, ${-heroZ[di]}</span>
                  </button>
                `;
              }).join("")}
            </div>
          ` : ""}
        </div>
      `;
    }

    body.innerHTML = html;
    drawHeroTimelineCanvas();
  }

  function syncLivePreviewSubscription() {
    if (window.parent === window) return;
    window.parent.postMessage({
      type: "zgw-live-preview",
      enabled: Boolean(drawerOpen && currentTab === "live"),
    }, window.location.origin);
  }

  function renderLiveTab(body) {
    if (!liveSourcesLoaded && window.parent !== window) {
      liveSourcesLoaded = true;
      window.parent.postMessage({ type: "zgw-live-list" }, window.location.origin);
    }

    const c = userState.liveCrop;
    const pct = (v) => Math.round(v * 100);
    const hudStr = livePlayer?.hud
      ? `${livePlayer.hud[0]}, ${livePlayer.hud[1]}, ${livePlayer.hud[2]}`
      : "Waiting for coordinates…";
    const readLabel = liveReadKind === "feed"
      ? "Recomp feed"
      : liveReadKind === "overlay"
        ? "Link overlay (top-left)"
        : liveReadKind === "minimap"
          ? "Minimap ring"
          : "searching…";

    let html = `
      <div class="cm-prog-card">
        <div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:6px;">
          <strong id="liveStatusTitle" style="color:${liveTracking ? (livePlayer ? "var(--green)" : "#38bdf8") : "var(--gold)"};">
            ${liveTracking ? (livePlayer ? "● Live Tracking Active" : "● Capturing — Searching Coords…") : "○ Live Tracking Off"}
          </strong>
          ${liveTracking ? `<button class="cm-btn sm danger" data-action="live-stop">Stop</button>` : ""}
        </div>
        ${liveTracking ? `
          <div style="font-size:11.5px;color:var(--text);margin-bottom:4px;">Window: <strong>${escHtml(liveSourceName)}</strong></div>
          <div style="font-size:11.5px;color:var(--text);margin-bottom:4px;">Reading: <strong id="liveReadKind">${readLabel}</strong></div>
          <div style="font-size:12px;color:#7dd3fc;font-variant-numeric:tabular-nums;margin-bottom:4px;">
            HUD Coords: <strong id="liveHudCoords">${escHtml(hudStr)}${livePlayer ? ` · ${layerLabel(livePlayer.layer)}` : ""}</strong>
          </div>
          <div id="liveOcrRawWrap" style="font-size:10.5px;color:var(--muted);margin-bottom:6px;${liveRawText ? "" : "display:none;"}">Read saw: <code id="liveOcrRaw">${escHtml(liveRawText)}</code></div>
          <div style="display:flex;gap:5px;flex-wrap:wrap;margin-top:6px;">
            ${livePlayer ? `<button class="cm-btn sm primary" data-action="jump-live">Center on Player</button>` : ""}
            ${liveTrail.length ? `<button class="cm-btn sm" data-action="live-clear-trail">Clear Trail (${liveTrail.length})</button>` : ""}
          </div>
        ` : `
          <div style="font-size:11.5px;color:var(--muted);line-height:1.45;">
            Select your <strong>TotK Recomp</strong>, <strong>Ryujinx / Ryubing</strong>, or monitor window below. With the Recomp's
            <strong>Coordinates feed</strong> on (F1 → General) the app reads Link's position straight from the port with nothing
            drawn; otherwise it reads the crisp top-left <strong>Link coordinates</strong> overlay or the curved minimap ring.
            Either way it moves the LIVE marker in real time (~5×/sec with the feed).
          </div>
        `}
        ${liveError ? `<div style="margin-top:6px;font-size:11px;color:var(--red);">${escHtml(liveError)}</div>` : ""}
        <div id="liveHint" style="margin-top:6px;font-size:11px;color:#fbbf24;line-height:1.4;display:${liveHint ? "" : "none"};">${escHtml(liveHint)}</div>
      </div>

      <div class="cm-prog-card">
        <div style="font-size:11.5px;color:var(--gold);font-weight:700;margin-bottom:5px;">COORDINATE SOURCE</div>
        <div class="cm-toolbar" style="margin-bottom:6px;">
          <button class="cm-btn sm ${userState.liveMode === "auto" ? "primary" : ""}" data-action="live-mode" data-mode="auto">Auto (recommended)</button>
          <button class="cm-btn sm ${userState.liveMode === "overlay" ? "primary" : ""}" data-action="live-mode" data-mode="overlay">Link overlay</button>
          <button class="cm-btn sm ${userState.liveMode === "minimap" ? "primary" : ""}" data-action="live-mode" data-mode="minimap">Minimap ring</button>
        </div>
        <div style="font-size:10.5px;color:var(--muted);line-height:1.45;">
          <strong>Auto</strong> prefers the Recomp <strong>Coordinates feed</strong>, then the top-left <strong>Link coordinates</strong>
          overlay, then the minimap ring. For a clean picture turn the feed on in TotK Recomp
          (<strong>F1 → General → Coordinates feed</strong>) and leave <strong>Link coordinates</strong> off. The feed is used
          whenever it is fresh, whichever mode is selected; Link overlay mode still requires that overlay.
        </div>
      </div>

      <div class="cm-prog-card">
        <label class="cm-toggle-row">
          <span>Follow Player on Map</span>
          <input type="checkbox" data-toggle="liveFollow" ${userState.liveFollow ? "checked" : ""} />
        </label>
        <label class="cm-toggle-row">
          <span>Auto-Switch Sky / Surface / Depths</span>
          <input type="checkbox" data-toggle="liveAutoLayer" ${userState.liveAutoLayer ? "checked" : ""} />
        </label>
        <label class="cm-toggle-row">
          <span>Show Movement Trail</span>
          <input type="checkbox" data-toggle="liveShowTrail" ${userState.liveShowTrail ? "checked" : ""} />
        </label>
      </div>

      <div class="cm-prog-card">
        <div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:6px;">
          <strong style="color:var(--gold);font-size:11.5px;">SELECT GAME / EMULATOR WINDOW</strong>
          <button class="cm-btn sm" data-action="live-refresh">Refresh</button>
        </div>
        <div class="cm-list">
    `;

    if (!liveSources.length) {
      html += `<div class="cm-empty" style="padding:12px 6px;">Click Refresh to list open windows (TotK Recomp, Ryujinx, displays…).</div>`;
    } else {
      for (const s of liveSources) {
        const active = liveTracking && liveSourceId === s.id;
        html += `
          <button class="cm-win-card ${active ? "selected" : ""}" data-action="live-pick" data-sid="${escHtml(s.id)}" data-sname="${escHtml(s.name)}">
            ${s.thumbnail ? `<img class="cm-win-thumb" src="${escHtml(s.thumbnail)}" alt="" />` : `<div class="cm-win-thumb"></div>`}
            <div class="cm-row-main">
              <div class="cm-row-title">${escHtml(s.name)}</div>
              <div class="cm-row-sub">${s.kind === "screen" ? "Full Display" : "Window"}${active ? " · Tracking" : ""}</div>
            </div>
            ${s.recommended ? `<span class="cm-tag zgw">GAME</span>` : ""}
          </button>
        `;
      }
    }
    html += `</div></div>`;

    // Crop Preview & Alignment Card (used for the minimap ring fallback; the top-left overlay is
    // located automatically, so these sliders do not affect overlay tracking)
    html += `
      <div class="cm-prog-card">
        <div style="font-size:11.5px;color:var(--gold);font-weight:700;margin-bottom:5px;">MINIMAP CORNER CROP (FALLBACK)</div>
        <div class="cm-toolbar" style="margin-bottom:4px;">
          <button class="cm-btn sm" data-action="crop-preset" data-preset="recomp">16:9 / Recomp</button>
          <button class="cm-btn sm" data-action="crop-preset" data-preset="ryujinx">Windowed / Ryujinx</button>
          <button class="cm-btn sm" data-action="crop-preset" data-preset="wide">Wide Corner</button>
        </div>
        <div style="font-size:10.5px;color:var(--muted);">Used only when the Link overlay is off or the source is set to Minimap ring. Keep the 3 curved minimap numbers (e.g. <code>1675 3681 0099</code>) visible in the preview below.</div>
        ${livePreviewUrl ? `<img id="livePreviewImg" class="cm-live-preview" src="${escHtml(livePreviewUrl)}" alt="Captured live coordinate preview" />` : `<img id="livePreviewImg" class="cm-live-preview" hidden alt="" />`}
        <div class="cm-slider-grid">
          <label class="cm-slider-item">
            <span>Left: <strong id="lblCropX">${pct(c.x)}%</strong></span>
            <input type="range" min="50" max="92" step="1" value="${pct(c.x)}" data-crop="x" />
          </label>
          <label class="cm-slider-item">
            <span>Top: <strong id="lblCropY">${pct(c.y)}%</strong></span>
            <input type="range" min="65" max="95" step="1" value="${pct(c.y)}" data-crop="y" />
          </label>
          <label class="cm-slider-item">
            <span>Width: <strong id="lblCropW">${pct(c.w)}%</strong></span>
            <input type="range" min="8" max="38" step="1" value="${pct(c.w)}" data-crop="w" />
          </label>
          <label class="cm-slider-item">
            <span>Height: <strong id="lblCropH">${pct(c.h)}%</strong></span>
            <input type="range" min="4" max="25" step="1" value="${pct(c.h)}" data-crop="h" />
          </label>
        </div>
      </div>
    `;
    body.innerHTML = html;
  }

  function renderFiltersTab(body) {
    const counts = computeCatCounts();
    let html = `
      <div class="cm-toolbar">
        <button class="cm-btn sm primary" data-action="preset-core">Core</button>
        <button class="cm-btn sm" data-action="preset-zgw">ZGW Only</button>
        <button class="cm-btn sm" data-action="preset-all">Show All</button>
        <button class="cm-btn sm" data-action="preset-none">Hide All</button>
      </div>
      <label class="cm-toggle-row">
        <span>Hide Completed Markers</span>
        <input type="checkbox" data-toggle="hideCompleted" ${userState.hideCompleted ? "checked" : ""} />
      </label>
      ${dataPack ? `<label class="cm-toggle-row">
        <span>Show Place Labels (845)</span>
        <input type="checkbox" data-toggle="showLabels" ${userState.showLabels ? "checked" : ""} />
      </label>
      <label class="cm-toggle-row">
        <span>Show Korok Puzzle Paths</span>
        <input type="checkbox" data-toggle="showPaths" ${userState.showPaths ? "checked" : ""} />
      </label>` : ""}
    `;

    if (!dataPack) html += mapPackNoteHtml();
    for (const g of CATEGORY_GROUPS) {
      if (!dataPack && !g.items.some((it) => (counts.get(it.cat)?.total || 0) > 0)) continue;
      const collapsed = Boolean(userState.collapsedGroups[g.id]);
      html += `
        <div class="cm-group">
          <div class="cm-group-head" data-action="toggle-group" data-group="${g.id}">
            <strong>${collapsed ? "▸" : "▾"} ${escHtml(g.label)}</strong>
            <div class="cm-group-actions">
              <button class="cm-mini-link" data-action="group-all" data-group="${g.id}">All</button>
              <button class="cm-mini-link" data-action="group-none" data-group="${g.id}">None</button>
            </div>
          </div>
      `;
      if (!collapsed) {
        html += `<div class="cm-cat-grid">`;
        for (const it of g.items) {
          const on = enabledSet.has(it.cat);
          const c = counts.get(it.cat) || { total: 0, done: 0 };
          if (!dataPack && c.total === 0) continue;
          const allDone = c.total > 0 && c.done >= c.total;
          const numStr = c.done > 0 ? `${c.done}/${c.total}` : String(c.total);
          html += `
            <button class="cm-cat-item ${on ? "on" : ""} ${it.zgw ? "zgw-hl" : ""}" data-action="toggle-cat" data-cat="${escHtml(it.cat)}">
              <img src="${escHtml(it.icon)}" alt="" />
              <span class="cm-cat-name">${escHtml(it.cat)}</span>
              <span class="cm-cat-count ${allDone ? "all-done" : ""}">${escHtml(numStr)}</span>
            </button>
          `;
        }
        html += `</div>`;
      }
      html += `</div>`;
    }
    body.innerHTML = html;
  }

  // Shown where the map pack's content would be: what is missing and how the player adds it.
  function mapPackNoteHtml() {
    const pictures = mapPack
      ? "the Zelda Dungeon map pictures you added"
      : "the ZGW app's own map pictures (the Compendium Patcher can add sharper ones from Zelda Dungeon)";
    return `<div class="cm-empty" style="text-align:left;line-height:1.45;margin-bottom:10px;">
      <strong>Base map.</strong> This map shows the ZGW chests, your progress on them and the live position, on
      ${pictures}. To add shrines, koroks, quests, outfits and the Hyrule Compendium, run the Compendium Patcher
      again with Zelda Dungeon's zip and your TotK Recomp folder.
    </div>`;
  }

  function renderSearchTab(body) {
    const q = searchQuery.trim().toLowerCase();
    let resultsHtml = "";
    if (!q) {
      resultsHtml = `<div class="cm-empty">Search any ZGW chest, renamed or vanilla armor (e.g. "Zora Pearl" or "Zora Helm"), shrine, lightroot, cave, quest, or place name.</div>`;
    } else {
      const hits = [];
      for (const m of allMarkers) {
        const hay = `${m.name} ${m.vanilla || ""} ${m.cat} ${m.sub || ""} ${m.desc || ""}`.toLowerCase();
        if (hay.includes(q)) {
          hits.push({ kind: "marker", m, score: m.name.toLowerCase().startsWith(q) ? 0 : 1 });
        }
        if (hits.length >= 160) break;
      }
      // Also search place labels
      for (const ly of ["surface", "sky", "depths"]) {
        for (const lb of labelsByLayer[ly] || []) {
          if (lb.name.toLowerCase().includes(q)) {
            hits.push({ kind: "label", lb, layer: ly, score: 2 });
          }
          if (hits.length >= 200) break;
        }
      }
      hits.sort((a, b) => a.score - b.score);
      const shown = hits.slice(0, 80);
      if (!shown.length) {
        resultsHtml = `<div class="cm-empty">No matches for "${escHtml(searchQuery)}".</div>`;
      } else {
        resultsHtml = `<div style="font-size:11px;color:var(--muted);margin-bottom:6px;">Showing ${shown.length}${hits.length > 80 ? "+" : ""} results</div><div class="cm-list">`;
        for (const h of shown) {
          if (h.kind === "marker") {
            const m = h.m;
            const done = isMarkerDone(m);
            resultsHtml += `
              <button class="cm-row-card" data-action="jump-marker" data-id="${escHtml(m.id)}">
                <img src="${escHtml(getIconUrl(m))}" alt="" />
                <div class="cm-row-main">
                  <div class="cm-row-title">${escHtml(m.name)}</div>
                  <div class="cm-row-sub">${escHtml(m.cat)} · ${layerLabel(m.layer)}${m.vanilla ? ` · Vanilla: ${escHtml(m.vanilla)}` : ""}</div>
                </div>
                ${done ? `<span class="cm-tag done">Done</span>` : (m.cat === "ZGW Custom Chest" ? `<span class="cm-tag zgw">ZGW</span>` : "")}
              </button>
            `;
          } else {
            resultsHtml += `
              <button class="cm-row-card" data-action="jump-point" data-layer="${h.layer}" data-x="${h.lb.x}" data-z="${h.lb.z}">
                <img src="./icons/zd/locationpin.svg" alt="" />
                <div class="cm-row-main">
                  <div class="cm-row-title">${escHtml(h.lb.name)}</div>
                  <div class="cm-row-sub">Map Label · ${layerLabel(h.layer)}</div>
                </div>
              </button>
            `;
          }
        }
        resultsHtml += `</div>`;
      }
    }

    body.innerHTML = `
      <input class="cm-input" id="searchInput" type="search" placeholder="Search chests, ZGW/vanilla armor, shrines, quests..." value="${escHtml(searchQuery)}" />
      <div id="searchResults">${resultsHtml}</div>
    `;
    const inp = document.getElementById("searchInput");
    if (inp) {
      inp.focus();
      inp.setSelectionRange(inp.value.length, inp.value.length);
      inp.addEventListener("input", () => {
        searchQuery = inp.value;
        const res = document.getElementById("searchResults");
        if (res) {
          // Re-render only results container to keep focus smooth
          const tmp = document.createElement("div");
          renderSearchResultsOnly(tmp);
          res.innerHTML = tmp.innerHTML;
        }
      });
    }
  }

  function renderSearchResultsOnly(container) {
    const q = searchQuery.trim().toLowerCase();
    if (!q) {
      container.innerHTML = `<div class="cm-empty">Search any ZGW chest, renamed or vanilla armor (e.g. "Zora Pearl" or "Zora Helm"), shrine, lightroot, cave, quest, or place name.</div>`;
      return;
    }
    const hits = [];
    for (const m of allMarkers) {
      const hay = `${m.name} ${m.vanilla || ""} ${m.cat} ${m.sub || ""} ${m.desc || ""}`.toLowerCase();
      if (hay.includes(q)) {
        hits.push({ kind: "marker", m, score: m.name.toLowerCase().startsWith(q) ? 0 : 1 });
      }
      if (hits.length >= 160) break;
    }
    for (const ly of ["surface", "sky", "depths"]) {
      for (const lb of labelsByLayer[ly] || []) {
        if (lb.name.toLowerCase().includes(q)) {
          hits.push({ kind: "label", lb, layer: ly, score: 2 });
        }
        if (hits.length >= 200) break;
      }
    }
    hits.sort((a, b) => a.score - b.score);
    const shown = hits.slice(0, 80);
    if (!shown.length) {
      container.innerHTML = `<div class="cm-empty">No matches for "${escHtml(searchQuery)}".</div>`;
      return;
    }
    let html = `<div style="font-size:11px;color:var(--muted);margin-bottom:6px;">Showing ${shown.length}${hits.length > 80 ? "+" : ""} results</div><div class="cm-list">`;
    for (const h of shown) {
      if (h.kind === "marker") {
        const m = h.m;
        const done = isMarkerDone(m);
        html += `
          <button class="cm-row-card" data-action="jump-marker" data-id="${escHtml(m.id)}">
            <img src="${escHtml(getIconUrl(m))}" alt="" />
            <div class="cm-row-main">
              <div class="cm-row-title">${escHtml(m.name)}</div>
              <div class="cm-row-sub">${escHtml(m.cat)} · ${layerLabel(m.layer)}${m.vanilla ? ` · Vanilla: ${escHtml(m.vanilla)}` : ""}</div>
            </div>
            ${done ? `<span class="cm-tag done">Done</span>` : (m.cat === "ZGW Custom Chest" ? `<span class="cm-tag zgw">ZGW</span>` : "")}
          </button>
        `;
      } else {
        html += `
          <button class="cm-row-card" data-action="jump-point" data-layer="${h.layer}" data-x="${h.lb.x}" data-z="${h.lb.z}">
            <img src="./icons/zd/locationpin.svg" alt="" />
            <div class="cm-row-main">
              <div class="cm-row-title">${escHtml(h.lb.name)}</div>
              <div class="cm-row-sub">Map Label · ${layerLabel(h.layer)}</div>
            </div>
          </button>
        `;
      }
    }
    html += `</div>`;
    container.innerHTML = html;
  }

  function renderProgressTab(body) {
    const counts = computeCatCounts();
    const connected = saveSnapshot && ["ready", "unavailable", "unsupported"].includes(saveSnapshot.status) && Array.isArray(saveSnapshot.opened);
    let qDone = 0, qActive = 0;
    for (const q of questsList) {
      const st = saveQuestState[q.id]?.[0];
      if (st === "done") qDone++;
      else if (st === "active") qActive++;
    }
    const allOutfitKeys = Object.keys(saveOutfits);
    const vanKeys = allOutfitKeys.filter((k) => !k.startsWith("zgw:"));
    const outfitTotal = vanKeys.length || 135;
    const outfitOwned = vanKeys.filter((k) => saveOutfits[k]?.[0] >= 0).length;
    const totalMax4 = allOutfitKeys.filter((k) => saveOutfits[k]?.[0] >= 4).length;

    let html = `<div class="cm-prog-card">`;
    if (connected) {
      const slotInfo = `${saveSnapshot.slot || "save"} (${saveSnapshot.manual ? "Manual" : "Auto"})`;
      const pt = formatTime(saveSnapshot.playtime);
      html += `
        <div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:6px;">
          <strong style="color:var(--green);">● Save Connected</strong>
          <span style="font-size:11px;color:var(--muted);">${escHtml(slotInfo)}${pt ? ` · ${pt}` : ""}</span>
        </div>
        <div style="font-size:11px;color:var(--muted);margin-bottom:8px;">
          Updated: ${escHtml((saveSnapshot.stamp || "").replace("T", " "))}${savePlayer ? ` · Link in ${layerLabel(savePlayer.layer)}` : ""}
        </div>
        <div style="display:flex;gap:6px;flex-wrap:wrap;">
          <button class="cm-btn sm primary" data-action="choose-save">Change Folder</button>
          ${savePlayer ? `<button class="cm-btn sm" data-action="jump-link">Jump to Link</button>` : ""}
        </div>
      `;
    } else {
      html += `
        <div style="font-weight:700;color:var(--gold);margin-bottom:4px;">No TotK Save Connected</div>
        <div style="font-size:11.5px;color:var(--muted);margin-bottom:8px;">
          Select your TotK Recomp or Ryujinx save folder (containing <code>slot_00</code>, <code>slot_01</code>…) to automatically track all ZGW chests, shrines, koroks, quests, and outfits.
        </div>
        <button class="cm-btn primary" data-action="choose-save">Choose Save Folder</button>
      `;
    }
    html += `</div>`;

    // Quests & Outfits headline bars
    html += `<div class="cm-prog-card">`;
    html += progBarHtml("Adventure Log Quests", "./icons/zd/mainquest.png", qDone, questsList.length, `data-action="open-tab" data-tab="quests"`, qActive ? ` (${qActive} active)` : "");
    html += progBarHtml("Vanilla Armor Owned", "./icons/zd/armor.png", outfitOwned, outfitTotal, `data-action="open-tab" data-tab="outfits"`, "");
    html += progBarHtml("Armor Upgraded to 4★", "./icons/zd/star.png", totalMax4, 292, `data-action="open-tab" data-tab="outfits"`, "");
    html += `</div>`;

    // All collectible category progress bars
    html += `<div class="cm-prog-card"><div style="font-size:11px;color:var(--gold);font-weight:700;margin-bottom:6px;">CLICK ANY ROW TO SHOW ON MAP</div>`;
    for (const cat of PROGRESS_CATEGORIES) {
      const c = counts.get(cat);
      if (!c) continue;
      const ic = CAT_META.get(cat)?.icon || "./icons/zd/flag.png";
      const extra = cat === "Shrine of Light" && saveFoundSet.size ? ` (+${saveFoundSet.size} found)` : "";
      html += progBarHtml(cat, ic, c.done, c.total, `data-action="focus-cat" data-cat="${escHtml(cat)}"`, extra);
    }
    html += `</div>`;

    body.innerHTML = html;
  }

  function progBarHtml(label, icon, done, total, attrs, extra = "") {
    const pct = total > 0 ? Math.min(100, Math.round((done / total) * 1000) / 10) : 0;
    return `
      <div class="cm-prog-row" ${attrs}>
        <div class="cm-prog-top">
          <span class="cm-prog-label"><img src="${escHtml(icon)}" alt="" />${escHtml(label)}</span>
          <span class="cm-prog-nums">${done}/${total}${escHtml(extra)} (${pct}%)</span>
        </div>
        <div class="cm-bar-track"><div class="cm-bar-fill ${done >= total && total > 0 ? "complete" : ""}" style="width:${pct}%"></div></div>
      </div>
    `;
  }

  function renderQuestsTab(body) {
    if (!dataPack) {
      body.innerHTML = mapPackNoteHtml();
      return;
    }
    const counts = { all: questsList.length, active: 0, available: 0, locked: 0, done: 0 };
    for (const q of questsList) {
      const st = saveQuestState[q.id]?.[0] || "available";
      if (counts[st] !== undefined) counts[st]++;
    }

    const qLower = questSearch.trim().toLowerCase();
    const filtered = questsList.filter((q) => {
      const st = saveQuestState[q.id]?.[0] || "available";
      if (questFilterStatus !== "all" && st !== questFilterStatus) return false;
      if (questFilterCat !== "all" && q.cat !== questFilterCat) return false;
      if (qLower) {
        const hay = `${q.name} ${q.giver} ${q.region} ${q.cat}`.toLowerCase();
        if (!hay.includes(qLower)) return false;
      }
      return true;
    });

    let html = `
      <input class="cm-input" id="questSearchInput" type="search" placeholder="Filter quests by name, giver, or region..." value="${escHtml(questSearch)}" />
      <div class="cm-pills">
        ${["active", "available", "done", "locked", "all"].map((k) =>
          `<button class="cm-chip ${questFilterStatus === k ? "active" : ""}" data-action="q-status" data-val="${k}">${k[0].toUpperCase() + k.slice(1)} (${counts[k]})</button>`
        ).join("")}
      </div>
      <div class="cm-pills">
        ${[["all", "All"], ["Main Quest", "Main"], ["Side Adventure", "Side Adv."], ["Shrine Quest", "Shrine"], ["Side Quest", "Side"]].map(([k, lbl]) =>
          `<button class="cm-chip ${questFilterCat === k ? "active" : ""}" data-action="q-cat" data-val="${escHtml(k)}">${lbl}</button>`
        ).join("")}
      </div>
      <div class="cm-list" id="questListBox">
    `;

    if (!filtered.length) {
      html += `<div class="cm-empty">No quests match these filters.</div>`;
    } else {
      for (const q of filtered.slice(0, 120)) {
        const qst = saveQuestState[q.id];
        const st = qst ? qst[0] : "available";
        const stepName = qst ? qst[1] : null;
        const stepObj = stepName ? q.steps.find((s) => s.name === stepName) : null;
        const pt = (stepObj?.points?.[0]) || q.start || q.steps.find((s) => s.points?.length)?.points?.[0];
        const tagCls = st === "done" ? "done" : (st === "active" ? "active" : (st === "locked" ? "locked" : "avail"));
        const tagLbl = st === "done" ? "Done" : (st === "active" ? "Active" : (st === "locked" ? "Locked" : (qst?.[2] === false ? "Prereq" : "Ready")));
        const ic = CAT_META.get(q.cat)?.icon || "./icons/zd/sidequest.png";
        html += `
          <button class="cm-row-card" data-action="jump-quest" data-qid="${escHtml(q.id)}">
            <img src="${escHtml(ic)}" alt="" />
            <div class="cm-row-main">
              <div class="cm-row-title">${escHtml(q.name)}</div>
              <div class="cm-row-sub">${escHtml(q.cat)}${q.giver ? ` · ${escHtml(q.giver)}` : ""}${q.region ? ` · ${escHtml(q.region)}` : ""}</div>
              ${stepObj?.text ? `<div class="cm-row-sub" style="color:#cbd5d0;white-space:normal;margin-top:3px;">${escHtml(stepObj.text.slice(0, 140))}${stepObj.text.length > 140 ? "…" : ""}</div>` : ""}
            </div>
            <span class="cm-tag ${tagCls}">${tagLbl}</span>
          </button>
        `;
      }
      if (filtered.length > 120) {
        html += `<div class="cm-empty">Showing first 120 of ${filtered.length} quests — narrow with search.</div>`;
      }
    }
    html += `</div>`;
    body.innerHTML = html;

    const inp = document.getElementById("questSearchInput");
    if (inp) {
      inp.addEventListener("input", () => {
        questSearch = inp.value;
        renderQuestsTab(body);
        const inp2 = document.getElementById("questSearchInput");
        if (inp2) {
          inp2.focus();
          inp2.setSelectionRange(inp2.value.length, inp2.value.length);
        }
      });
    }
  }

  function getPieceUpgradeState(p, isZgw) {
    const levels = Array.isArray(p.levels) && p.levels.length ? p.levels : [{ def: p.baseDef || 0, mats: [], rupees: 0 }];
    const maxLv = levels.length - 1;
    let ever = -1;
    let now = -1;
    if (saveOutfits[p.id]) {
      [ever, now] = saveOutfits[p.id];
    } else if (isZgw && (saveZgwOpened.has(p.zgwChestId) || Boolean(userState.manual[p.id]))) {
      ever = 0;
      now = 0;
    }
    const owned = ever >= 0;
    const curLv = owned ? Math.min(ever, maxLv) : 0;
    const curDef = levels[curLv]?.def ?? 0;
    const maxDef = levels[maxLv]?.def ?? curDef;
    const maxed = owned && maxLv > 0 && curLv >= maxLv;
    const startIdx = owned ? curLv + 1 : 1; // remaining levels from current -> maxLv (or 1..maxLv if unowned)
    const remainingLevels = [];
    const totalMats = new Map(); // actor -> { actor, name, need }
    let totalRupees = 0;
    for (let i = startIdx; i <= maxLv; i++) {
      const lv = levels[i];
      if (!lv) continue;
      remainingLevels.push({ star: i, def: lv.def ?? 0, rupees: lv.rupees || 0, mats: lv.mats || [] });
      totalRupees += lv.rupees || 0;
      for (const [actor, mname, need] of lv.mats || []) {
        let entry = totalMats.get(actor);
        if (!entry) {
          entry = { actor, name: mname, need: 0 };
          totalMats.set(actor, entry);
        }
        entry.need += need;
      }
    }
    return {
      levels,
      maxLv,
      ever,
      now,
      owned,
      curLv,
      curDef,
      maxDef,
      maxed,
      upgradeable: maxLv > 0 && (!owned || curLv < maxLv),
      remainingLevels,
      totalMats: [...totalMats.values()],
      totalRupees,
    };
  }

  function renderMatChip(actor, mname, need) {
    const have = saveMaterials[actor] || 0;
    const ok = have >= need;
    const cls = ok ? "ok" : "need";
    const shortStr = ok ? "✓" : `(-${need - have})`;
    return `<span class="cm-mat-chip ${cls}" data-action="farm-mat" data-mat="${escHtml(mname)}" title="Click to search '${escHtml(mname)}' on Hyrule Compendium map">${escHtml(mname)} ${have}/${need} ${shortStr}</span>`;
  }

  function renderPieceUpgradeHtml(st) {
    if (st.maxLv <= 0) return "";
    if (st.maxed) {
      return `<div class="cm-upg-box"><div class="cm-upg-level done">✓ Fully upgraded to ★★★★ (Def ${st.maxDef})</div></div>`;
    }
    if (!st.remainingLevels.length) return "";

    if (userState.outfitTotalMode) {
      const chips = st.totalMats.map((m) => renderMatChip(m.actor, m.name, m.need)).join("");
      const fromLbl = st.owned ? `★${st.curLv} → ★${st.maxLv}` : `★0 → ★${st.maxLv}`;
      return `
        <div class="cm-upg-box">
          <div class="cm-upg-total-head">
            <span>Total to ${st.maxLv}★ (${fromLbl} · Def ${st.curDef} → ${st.maxDef})</span>
            <span>${st.totalRupees.toLocaleString()} R</span>
          </div>
          <div>${chips || `<span class="cm-mats">No materials required</span>`}</div>
        </div>
      `;
    }

    let html = `<div class="cm-upg-box">`;
    if (st.owned && st.curLv > 0) {
      for (let i = 1; i <= st.curLv; i++) {
        html += `<div class="cm-upg-level done">✓ ★${i} (Def ${st.levels[i]?.def ?? 0}) — Completed</div>`;
      }
    }
    for (const lv of st.remainingLevels) {
      const chips = lv.mats.map(([actor, mname, need]) => renderMatChip(actor, mname, need)).join("");
      html += `
        <div class="cm-upg-level">
          <span class="cm-upg-lvl-head">★${lv.star} · Def ${lv.def} · ${lv.rupees} R</span>
          <div>${chips}</div>
        </div>
      `;
    }
    html += `</div>`;
    return html;
  }

  function renderOutfitsTab(body) {
    if (!outfitsData) {
      body.innerHTML = dataPack ? `<div class="cm-empty">Loading outfits…</div>` : mapPackNoteHtml();
      return;
    }
    const q = outfitSearch.trim().toLowerCase();

    // Compute live global armor upgrade progress across ALL 294 pieces (135 vanilla + 159 ZGW)!
    let vanOwned = 0, vanMaxed = 0, vanUpgCap = 0;
    let zgwOwned = 0, zgwMaxed = 0, zgwUpgCap = 0;
    for (const s of outfitsData.vanillaSets || []) {
      for (const p of s.pieces) {
        const st = getPieceUpgradeState(p, false);
        if (st.owned) vanOwned++;
        if (st.maxLv > 0) vanUpgCap++;
        if (st.maxed) vanMaxed++;
      }
    }
    for (const s of outfitsData.zgwSets || []) {
      for (const p of s.pieces) {
        const st = getPieceUpgradeState(p, true);
        if (st.owned) zgwOwned++;
        if (st.maxLv > 0) zgwUpgCap++;
        if (st.maxed) zgwMaxed++;
      }
    }
    const totalOwned = vanOwned + zgwOwned;
    const totalMaxed = vanMaxed + zgwMaxed;
    const totalCap = vanUpgCap + zgwUpgCap;
    const totalPieces = 135 + (outfitsData.zgwSets || []).reduce((a, s) => a + s.pieces.length, 0);
    const maxPct = totalCap > 0 ? Math.round((totalMaxed / totalCap) * 1000) / 10 : 0;

    // Collect grand total across filtered pieces for the Shopping List
    const grandMats = new Map();
    let grandRupees = 0;
    let grandPieceCount = 0;
    const addToGrand = (st) => {
      if (st.maxed || !st.remainingLevels.length) return;
      if (!userState.outfitIncludeUnowned && !st.owned) return;
      grandPieceCount++;
      grandRupees += st.totalRupees;
      for (const m of st.totalMats) {
        let e = grandMats.get(m.actor);
        if (!e) { e = { actor: m.actor, name: m.name, need: 0 }; grandMats.set(m.actor, e); }
        e.need += m.need;
      }
    };

    let setsHtml = "";
    let shownSets = 0;

    const matchPieceFilter = (st, p, setLabel, vanSetName, isZgw) => {
      if (outfitFilter === "missing" && st.owned) return false;
      if (outfitFilter === "owned" && !st.owned) return false;
      if (outfitFilter === "upgrade" && !(st.owned && !st.maxed && st.maxLv > 0)) return false;
      if (outfitFilter === "maxed" && !st.maxed) return false;
      if (outfitFilter === "renamed" && !p.renamed && !p.note) return false;
      if (outfitFilter === "zgw" && !isZgw) return false;
      if (q) {
        const hay = `${setLabel} ${vanSetName || ""} ${p.zgwName || p.name} ${p.vanillaName || ""} ${p.note || ""} ${p.slot || ""}`.toLowerCase();
        if (!hay.includes(q)) return false;
      }
      return true;
    };

    const renderSetTotalBar = (pieceStates) => {
      if (!userState.outfitTotalMode) return "";
      const sMats = new Map();
      let sRupees = 0;
      let sCnt = 0;
      for (const st of pieceStates) {
        if (st.maxed || !st.remainingLevels.length) continue;
        if (!userState.outfitIncludeUnowned && !st.owned) continue;
        sCnt++;
        sRupees += st.totalRupees;
        for (const m of st.totalMats) {
          let e = sMats.get(m.actor);
          if (!e) { e = { actor: m.actor, name: m.name, need: 0 }; sMats.set(m.actor, e); }
          e.need += m.need;
        }
      }
      if (!sCnt) return "";
      const chips = [...sMats.values()]
        .sort((a, b) => ((saveMaterials[a.actor] || 0) >= a.need ? 1 : 0) - ((saveMaterials[b.actor] || 0) >= b.need ? 1 : 0) || b.need - a.need)
        .map((m) => renderMatChip(m.actor, m.name, m.need))
        .join("");
      return `
        <div class="cm-set-total-bar">
          <div class="cm-upg-total-head" style="margin-bottom:3px;">
            <span>Set Total to 4★ (${sCnt} piece${sCnt !== 1 ? "s" : ""})</span>
            <span>${sRupees.toLocaleString()} R</span>
          </div>
          <div>${chips}</div>
        </div>
      `;
    };

    // 1. ZGW Custom Chest Sets
    if (outfitFilter !== "renamed") {
      for (const s of outfitsData.zgwSets || []) {
        const matched = [];
        for (const p of s.pieces) {
          const st = getPieceUpgradeState(p, true);
          if (matchPieceFilter(st, p, s.name, "", true)) {
            matched.push({ p, st });
            addToGrand(st);
          }
        }
        if (!matched.length) continue;
        shownSets++;
        const ownedCnt = matched.filter((x) => x.st.owned).length;
        const maxCnt = matched.filter((x) => x.st.maxed).length;
        setsHtml += `
          <div class="cm-outfit-set">
            <div class="cm-outfit-head">
              <div>
                <strong>${escHtml(s.name)} <span class="cm-tag zgw">ZGW</span></strong>
                <div style="font-size:10px;color:var(--muted);">Owned ${ownedCnt}/${matched.length} · 4★ ${maxCnt}/${matched.length}</div>
              </div>
              ${s.wikiUrl ? `<button class="cm-btn sm" data-action="open-wiki" data-url="${escHtml(s.wikiUrl)}">Wiki</button>` : ""}
            </div>
            ${renderSetTotalBar(matched.map((x) => x.st))}
        `;
        for (const { p, st } of matched) {
          const stars = st.owned && st.maxLv > 0 ? "★".repeat(st.curLv) + "☆".repeat(Math.max(0, st.maxLv - st.curLv)) : "";
          const defBadge = st.maxDef > 0
            ? `<span class="cm-def-badge ${st.maxed ? "maxed" : ""}">${st.maxed ? `Def ${st.maxDef} MAX` : `Def ${st.curDef} → ${st.maxDef}`}</span>`
            : "";
          setsHtml += `
            <div class="cm-outfit-piece">
              <div class="cm-outfit-piece-top">
                <div style="min-width:0;flex:1;">
                  <div style="font-weight:700;color:${st.owned ? "var(--green)" : "var(--text)"}">
                    ${st.owned ? "✓ " : ""}${escHtml(p.name)} ${stars ? `<span class="cm-stars">${stars}</span>` : ""}${defBadge}
                  </div>
                </div>
                <button class="cm-btn sm primary" data-action="jump-marker" data-id="${escHtml(p.id)}">Map</button>
              </div>
              <div class="cm-mats">${escHtml(p.slot)} · ${layerLabel(p.layer)} (${escHtml(p.mapUnit)})</div>
              ${renderPieceUpgradeHtml(st)}
            </div>
          `;
        }
        setsHtml += `</div>`;
      }
    }

    // 2. Vanilla Sets (with ZGW renamed set & armor names + full 4-star upgrade costs + wiki links!)
    if (outfitFilter !== "zgw") {
      for (const s of outfitsData.vanillaSets || []) {
        const setLabel = s.zgwName || s.name;
        const setRenamed = setLabel.toLowerCase() !== s.name.toLowerCase();
        const matched = [];
        for (const p of s.pieces) {
          const st = getPieceUpgradeState(p, false);
          if (matchPieceFilter(st, p, setLabel, s.name, false)) {
            matched.push({ p, st });
            addToGrand(st);
          }
        }
        if (!matched.length) continue;
        shownSets++;
        const firstWiki = matched.find((x) => x.p.wikiUrl)?.p.wikiUrl;
        const ownedCnt = matched.filter((x) => x.st.owned).length;
        const maxCnt = matched.filter((x) => x.st.maxed).length;
        setsHtml += `
          <div class="cm-outfit-set">
            <div class="cm-outfit-head">
              <div>
                <strong>${escHtml(setLabel)}</strong>
                ${setRenamed ? `<div style="font-size:10px;color:#7dd3fc;">Vanilla: ${escHtml(s.name)}</div>` : ""}
                <div style="font-size:10px;color:var(--muted);">Owned ${ownedCnt}/${matched.length} · 4★ ${maxCnt}/${matched.length}</div>
              </div>
              ${firstWiki ? `<button class="cm-btn sm" data-action="open-wiki" data-url="${escHtml(firstWiki)}">ZGW Wiki</button>` : ""}
            </div>
            ${renderSetTotalBar(matched.map((x) => x.st))}
        `;
        for (const { p, st } of matched) {
          const stars = st.owned && st.maxLv > 0 ? "★".repeat(st.curLv) + "☆".repeat(Math.max(0, st.maxLv - st.curLv)) : "";
          const defBadge = st.maxDef > 0
            ? `<span class="cm-def-badge ${st.maxed ? "maxed" : ""}">${st.maxed ? `Def ${st.maxDef} MAX` : `Def ${st.curDef} → ${st.maxDef}`}</span>`
            : "";
          const src = (p.sources || []).find((x) => x.points?.length);
          const pt = src?.points?.[0];
          const srcText = src
            ? (src.type === "shop" ? `${src.who || src.place} (${src.price ?? ""}${src.currency === "poe" ? " Poes" : "R"})` : `Chest: ${src.place || "Hyrule"}`)
            : "";
          setsHtml += `
            <div class="cm-outfit-piece">
              <div class="cm-outfit-piece-top">
                <div style="min-width:0;flex:1;">
                  <div style="font-weight:700;color:${st.owned ? "var(--green)" : "var(--text)"}">
                    ${st.owned ? "✓ " : ""}${escHtml(p.zgwName)} ${stars ? `<span class="cm-stars">${stars}</span>` : ""}${defBadge}
                  </div>
                  ${p.renamed ? `<div style="font-size:10.5px;color:#7dd3fc;">Vanilla: ${escHtml(p.vanillaName)}</div>` : ""}
                  ${p.note ? `<div style="font-size:10.5px;color:var(--gold);">${escHtml(p.note)}</div>` : ""}
                </div>
                ${pt ? `<button class="cm-btn sm primary" data-action="jump-outfit" data-x="${pt[0]}" data-y="${pt[1]}" data-z="${pt[2]}" data-name="${escHtml(p.zgwName)}">Map</button>` : ""}
              </div>
              ${srcText ? `<div class="cm-mats">${escHtml(srcText)}</div>` : ""}
              ${renderPieceUpgradeHtml(st)}
            </div>
          `;
        }
        setsHtml += `</div>`;
      }
    }

    // Shopping List Summary Card (optional expandable grand total to 4★!)
    let shoppingHtml = "";
    if (outfitShowShopping) {
      const sortedGrand = [...grandMats.values()].sort((a, b) => {
        const aNeed = Math.max(0, a.need - (saveMaterials[a.actor] || 0));
        const bNeed = Math.max(0, b.need - (saveMaterials[b.actor] || 0));
        if ((aNeed > 0) !== (bNeed > 0)) return aNeed > 0 ? -1 : 1;
        return bNeed - aNeed || b.need - a.need;
      });
      const stillShort = sortedGrand.filter((m) => (saveMaterials[m.actor] || 0) < m.need).length;
      shoppingHtml = `
        <div class="cm-prog-card" style="border-color:var(--border-strong);">
          <div class="cm-upg-total-head" style="margin-bottom:4px;">
            <span>Grand Total to 4★ (${grandPieceCount} pieces)</span>
            <span>${grandRupees.toLocaleString()} R</span>
          </div>
          <div style="font-size:10.5px;color:var(--muted);margin-bottom:6px;">
            ${sortedGrand.length} material types (${stillShort} still short) · Click any material to locate spawns on the map!
          </div>
          <div>${sortedGrand.map((m) => renderMatChip(m.actor, m.name, m.need)).join("") || `<span class="cm-mats">All matching pieces are already 4★!</span>`}</div>
        </div>
      `;
    }

    let html = `
      <div class="cm-prog-card">
        <div class="cm-prog-top" style="margin-bottom:5px;">
          <strong style="color:var(--gold);">Armor Progress</strong>
          <span class="cm-prog-nums">Owned ${totalOwned}/${totalPieces} · 4★ ${totalMaxed}/${totalCap} (${maxPct}%)</span>
        </div>
        <div class="cm-bar-track" style="margin-bottom:6px;"><div class="cm-bar-fill ${totalMaxed >= totalCap ? "complete" : ""}" style="width:${maxPct}%"></div></div>
        <div style="font-size:10.5px;color:var(--muted);margin-bottom:7px;">
          Vanilla: ${vanOwned}/135 owned (${vanMaxed} at 4★) · ZGW Custom: ${zgwOwned}/159 owned (${zgwMaxed} at 4★)
        </div>
        <label class="cm-toggle-row" style="margin-bottom:4px;">
          <span><strong>Total Cost to 4★</strong> (Materials &amp; Rupees)</span>
          <input type="checkbox" data-toggle="outfitTotalMode" ${userState.outfitTotalMode ? "checked" : ""} />
        </label>
        <label class="cm-toggle-row" style="margin-bottom:6px;">
          <span>Include Unowned Armor in Totals</span>
          <input type="checkbox" data-toggle="outfitIncludeUnowned" ${userState.outfitIncludeUnowned ? "checked" : ""} />
        </label>
        <button class="cm-btn sm ${outfitShowShopping ? "primary" : ""}" style="width:100%;justify-content:center;" data-action="toggle-shopping">
          ${outfitShowShopping ? "▾ Hide Grand 4★ Shopping List" : `▸ Grand 4★ Shopping List (${grandRupees.toLocaleString()} R · ${grandPieceCount} pcs)`}
        </button>
      </div>
      ${shoppingHtml}
      <input class="cm-input" id="outfitSearchInput" type="search" placeholder="Search ZGW or vanilla armor name..." value="${escHtml(outfitSearch)}" />
      <div class="cm-pills">
        ${[
          ["all", "All"],
          ["upgrade", "Upgradeable"],
          ["owned", "Owned"],
          ["maxed", "4★ Maxed"],
          ["missing", "Missing"],
          ["renamed", "ZGW Renamed"],
          ["zgw", "ZGW Custom (159)"],
        ].map(([k, lbl]) =>
          `<button class="cm-chip ${outfitFilter === k ? "active" : ""}" data-action="o-filter" data-val="${k}">${lbl}</button>`
        ).join("")}
      </div>
      ${shownSets === 0 ? `<div class="cm-empty">No armor pieces match these filters.</div>` : setsHtml}
    `;
    body.innerHTML = html;

    const inp = document.getElementById("outfitSearchInput");
    if (inp) {
      inp.addEventListener("input", () => {
        outfitSearch = inp.value;
        renderOutfitsTab(body);
        const inp2 = document.getElementById("outfitSearchInput");
        if (inp2) {
          inp2.focus();
          inp2.setSelectionRange(inp2.value.length, inp2.value.length);
        }
      });
    }
  }

  async function ensureObjectsLoaded() {
    if (objectsData) return objectsData;
    if (!dataPack) return null;
    if (!objectsLoading) {
      objectsLoading = fetch("./data/objects.json")
        .then((r) => r.json())
        .then((d) => {
          objectsData = d;
          requestRedraw();
          if (currentTab === "compendium") renderDrawer();
          return d;
        });
    }
    return objectsLoading;
  }

  function renderCompendiumTab(body) {
    if (!objectsData) {
      if (!dataPack) {
        body.innerHTML = mapPackNoteHtml();
        return;
      }
      body.innerHTML = `<div class="cm-empty">Loading 64,267 Hyrule Compendium spawn points…</div>`;
      ensureObjectsLoaded();
      return;
    }

    const groupings = objectsData.groupings || [];
    const curGrp = groupings[compGroupingIdx] || groupings[0];
    const q = compSearch.trim().toLowerCase();

    let html = `
      <div class="cm-toolbar" style="align-items:center;justify-content:space-between;">
        <span style="font-size:11.5px;color:var(--gold);font-weight:700;">Active: ${selectedObjectSet.size}</span>
        ${selectedObjectSet.size ? `<button class="cm-btn sm danger" data-action="clear-objects">Clear All</button>` : ""}
      </div>
      <input class="cm-input" id="compSearchInput" type="search" placeholder="Search creatures, monsters, materials..." value="${escHtml(compSearch)}" />
      <div class="cm-pills">
        ${groupings.map((g, i) =>
          `<button class="cm-chip ${i === compGroupingIdx && !q ? "active" : ""}" data-action="comp-grp" data-idx="${i}">${escHtml(g.groupingName)}</button>`
        ).join("")}
      </div>
    `;

    const groupsToShow = q
      ? groupings.flatMap((g) => g.groups)
      : (curGrp ? curGrp.groups : []);

    let totalMatches = 0;
    for (const grp of groupsToShow) {
      const names = grp.objectNames.filter((n) => {
        if (q && !n.toLowerCase().includes(q)) return false;
        const c = (objectsData.layers.surface[n]?.length || 0) +
          (objectsData.layers.sky[n]?.length || 0) +
          (objectsData.layers.depths[n]?.length || 0);
        return c > 0;
      });
      if (!names.length) continue;
      totalMatches += names.length;
      html += `<div class="cm-group"><div class="cm-group-head"><strong>${escHtml(grp.groupName)}</strong></div><div class="cm-cat-grid">`;
      for (const n of names) {
        const on = selectedObjectSet.has(n);
        const col = hashColor(n);
        const lCnt = objectsData.layers[currentLayer]?.[n]?.length || 0;
        const totCnt = (objectsData.layers.surface[n]?.length || 0) +
          (objectsData.layers.sky[n]?.length || 0) +
          (objectsData.layers.depths[n]?.length || 0);
        html += `
          <button class="cm-cat-item ${on ? "on" : ""}" data-action="toggle-object" data-obj="${escHtml(n)}">
            <span style="width:12px;height:12px;border-radius:50%;background:${on ? col.solid : "transparent"};border:2px solid ${col.stroke};flex-shrink:0;"></span>
            <span class="cm-cat-name">${escHtml(n)}</span>
            <span class="cm-cat-count">${lCnt}/${totCnt}</span>
          </button>
        `;
      }
      html += `</div></div>`;
    }
    if (!totalMatches) {
      html += `<div class="cm-empty">No Compendium objects with spawn data match "${escHtml(compSearch)}".</div>`;
    }
    body.innerHTML = html;

    const inp = document.getElementById("compSearchInput");
    if (inp) {
      inp.addEventListener("input", () => {
        compSearch = inp.value;
        renderCompendiumTab(body);
        const inp2 = document.getElementById("compSearchInput");
        if (inp2) {
          inp2.focus();
          inp2.setSelectionRange(inp2.value.length, inp2.value.length);
        }
      });
    }
  }

  function renderSettingsTab(body) {
    const connected = saveSnapshot && ["ready", "unavailable", "unsupported"].includes(saveSnapshot.status) && Array.isArray(saveSnapshot.opened);
    const manualCnt = Object.keys(userState.manual).length;
    body.innerHTML = `
      <div class="cm-prog-card">
        <div style="font-weight:700;color:var(--gold);margin-bottom:6px;">TotK Save Connection</div>
        <div style="font-size:11.5px;color:var(--muted);margin-bottom:8px;">
          ${connected
            ? `Connected to <strong>${escHtml(saveSnapshot.slot || "save")}</strong> (${saveSnapshot.manual ? "Manual" : "Auto-save"}). Re-reads automatically every 4 seconds while you play.`
            : "Connect your TotK Recomp or Ryujinx save directory (containing slot_00, slot_01…) to auto-track your full playthrough."}
        </div>
        <div style="display:flex;gap:6px;flex-wrap:wrap;">
          <button class="cm-btn primary" data-action="choose-save">${connected ? "Change Save Folder" : "Choose Save Folder"}</button>
          ${connected ? `<button class="cm-btn danger" data-action="disconnect-save">Disconnect</button>` : ""}
        </div>
      </div>

      <div class="cm-prog-card">
        <div style="font-weight:700;color:var(--gold);margin-bottom:6px;">Map Display</div>
        <label class="cm-toggle-row">
          <span>Hide Completed Markers</span>
          <input type="checkbox" data-toggle="hideCompleted" ${userState.hideCompleted ? "checked" : ""} />
        </label>
        ${dataPack ? `<label class="cm-toggle-row">
          <span>Show Place Labels (845)</span>
          <input type="checkbox" data-toggle="showLabels" ${userState.showLabels ? "checked" : ""} />
        </label>
        <label class="cm-toggle-row">
          <span>Show Korok Puzzle Paths</span>
          <input type="checkbox" data-toggle="showPaths" ${userState.showPaths ? "checked" : ""} />
        </label>` : ""}
      </div>

      <div class="cm-prog-card">
        <div style="font-weight:700;color:var(--gold);margin-bottom:6px;">Manual Checkmarks (${manualCnt})</div>
        <div style="font-size:11.5px;color:var(--muted);margin-bottom:8px;">
          You can click any marker on the map to manually mark it completed (for Stone Tablets, Zonaite Deposits, Minigames, Gloom Spawn, or overrides). Saved automatically in your portable data folder.
        </div>
        <button class="cm-btn danger" data-action="clear-manual" ${manualCnt === 0 ? "disabled" : ""}>Clear All Manual Marks</button>
      </div>

      <div class="cm-prog-card">
        <div style="font-weight:700;color:var(--gold);margin-bottom:4px;">Map Info</div>
        <div style="font-size:11px;color:var(--muted);line-height:1.5;">
          Terrain: 36,096 × 36,096 HD offline tiles (Sky · Surface · Depths)<br/>
          Markers: ${allMarkers.length.toLocaleString()} across 52 categories<br/>
          Quests: ${questsList.length} (RomFS 1.2.1)<br/>
          ZGW Renames: 67 vanilla armor pieces mapped to ZGW Wiki
        </div>
      </div>
    `;
  }

  function syncQuickBar() {
    const hideBtn = document.getElementById("btnQuickHideDone");
    if (hideBtn) hideBtn.classList.toggle("active", userState.hideCompleted);

    const liveDot = document.getElementById("liveQuickDot");
    const liveLbl = document.getElementById("liveQuickLabel");
    const liveBtn = document.getElementById("btnLiveQuick");
    const railLive = document.getElementById("railBtnLive");
    if (liveDot && liveLbl && liveBtn) {
      liveDot.className = "cm-dot-live" + (liveTracking ? (livePlayer ? " locked" : " tracking") : "");
      liveBtn.classList.toggle("active", liveTracking);
      if (liveTracking && livePlayer) {
        liveLbl.textContent = `Live: ${livePlayer.hud[0]}, ${livePlayer.hud[1]}`;
      } else if (liveTracking) {
        liveLbl.textContent = "Live: Scanning…";
      } else {
        liveLbl.textContent = "Live Track";
      }
    }
    if (railLive) railLive.classList.toggle("live-on", liveTracking);

    const dot = document.getElementById("saveStatusDot");
    const lbl = document.getElementById("saveStatusLabel");
    const connected = saveSnapshot && ["ready", "unavailable", "unsupported"].includes(saveSnapshot.status) && Array.isArray(saveSnapshot.opened);
    if (dot && lbl) {
      dot.className = "cm-dot-status" + (connected ? (saveSnapshot.status === "ready" ? " ready" : " stale") : "");
      lbl.textContent = connected ? `Save: ${saveSnapshot.slot || "Live"}` : "Connect Save";
    }

    const linkBtn = document.getElementById("btnJumpLink");
    const linkTxt = document.getElementById("btnJumpLinkText");
    if (linkBtn) {
      linkBtn.hidden = !savePlayer;
      if (savePlayer && linkTxt) {
        linkTxt.textContent = `Save Pos (${layerLabel(savePlayer.layer)})`;
      }
    }
  }

  function classifyLiveLayer(elev, prevLayer) {
    if (elev >= 920) return "sky";
    if (elev <= -160) return "depths";
    if (elev >= -80 && elev <= 800) return "surface";
    return prevLayer || currentLayer || "surface";
  }

  function handleLivePosMessage(d) {
    liveTracking = Boolean(d.tracking);
    if (d.sourceId) liveSourceId = d.sourceId;
    if (d.sourceName) liveSourceName = d.sourceName;
    if (d.error) liveError = d.error;
    else if (d.ok) liveError = "";
    if (typeof d.source === "string" && d.source) liveReadKind = d.source;
    if (typeof d.hint === "string") liveHint = d.hint;
    else if (d.ok) liveHint = "";
    if (typeof d.raw === "string") liveRawText = d.raw;
    if (d.preview) livePreviewUrl = d.preview;
    if (d.videoSize) liveVideoSize = d.videoSize;

    const hadPlayer = Boolean(livePlayer);
    if (d.ok && Number.isFinite(d.x) && Number.isFinite(d.z)) {
      const prevLayer = livePlayer?.layer || currentLayer;
      const ly = classifyLiveLayer(d.y ?? 0, prevLayer);
      let heading = livePlayer?.heading || 0;
      if (livePlayer && livePlayer.layer === ly) {
        const dx = d.x - livePlayer.x;
        const dz = d.z - livePlayer.z;
        if (Math.hypot(dx, dz) >= 2.5) {
          heading = Math.atan2(dx, -dz);
        }
      }
      livePlayer = {
        x: d.x,
        y: d.y ?? 0,
        z: d.z,
        hud: d.hud || [Math.round(d.x), Math.round(-d.z), Math.round(d.y ?? 0)],
        layer: ly,
        heading,
        ts: Date.now(),
      };
      // Append to trail if moved >= 4m
      const lastT = liveTrail[liveTrail.length - 1];
      if (!lastT || lastT.layer !== ly || Math.hypot(d.x - lastT.x, d.z - lastT.z) >= 4) {
        liveTrail.push({ x: d.x, z: d.z, layer: ly });
        if (liveTrail.length > 400) liveTrail.shift();
      }
      if (userState.liveAutoLayer && ly !== currentLayer) {
        setLayer(ly, false);
      }
      if (userState.liveFollow && Date.now() - lastUserDragAt > 6000) {
        map?.panTo(toLatLng(d.x, d.z), { animate: true, duration: 0.25 });
      }
      requestRedraw();
    }

    syncQuickBar();
    // Smoothly update Live tab preview & text in-place without losing slider focus or scroll position!
    if (drawerOpen && currentTab === "live") {
      const img = document.getElementById("livePreviewImg");
      if (img && livePreviewUrl) {
        img.src = livePreviewUrl;
        img.hidden = false;
      }
      const hudEl = document.getElementById("liveHudCoords");
      const readEl = document.getElementById("liveReadKind");
      const hintEl = document.getElementById("liveHint");
      if (readEl) {
        readEl.textContent = liveReadKind === "feed" ? "Recomp feed" : liveReadKind === "overlay" ? "Link overlay (top-left)" : liveReadKind === "minimap" ? "Minimap ring" : "searching…";
      }
      if (hintEl) {
        hintEl.textContent = liveHint || "";
        hintEl.style.display = liveHint ? "" : "none";
      }
      const rawWrap = document.getElementById("liveOcrRawWrap");
      const rawEl = document.getElementById("liveOcrRaw");
      if (!hadPlayer && livePlayer) {
        renderDrawer();
      } else if (hudEl) {
        if (livePlayer?.hud) {
          hudEl.textContent = `${livePlayer.hud[0]}, ${livePlayer.hud[1]}, ${livePlayer.hud[2]} · ${layerLabel(livePlayer.layer)}`;
        }
        if (rawWrap && rawEl) {
          rawEl.textContent = liveRawText || "";
          rawWrap.style.display = liveRawText ? "" : "none";
        }
      } else if (!document.activeElement || document.activeElement.type !== "range") {
        renderDrawer();
      }
    }
  }

  function applySaveSnapshot(snap) {
    saveSnapshot = snap;
    saveDoneSet = new Set(Array.isArray(snap?.doneMarkers) ? snap.doneMarkers : []);
    saveFoundSet = new Set(Array.isArray(snap?.foundMarkers) ? snap.foundMarkers : []);
    saveZgwOpened = new Set(Array.isArray(snap?.opened) ? snap.opened : []);
    saveQuestState = snap?.questState && typeof snap.questState === "object" ? snap.questState : {};
    saveOutfits = snap?.outfits && typeof snap.outfits === "object" ? snap.outfits : {};
    saveMaterials = snap?.materials && typeof snap.materials === "object" ? snap.materials : {};
    savePlayer = snap?.player || null;

    // Rebuild dynamic active quest objective pins!
    dynamicObjectives = [];
    for (const q of questsList) {
      const qst = saveQuestState[q.id];
      if (!qst || qst[0] !== "active") continue;
      const stepObj = q.steps.find((s) => s.name === qst[1]);
      if (!stepObj || !stepObj.points?.length) continue;
      stepObj.points.forEach((pt, idx) => {
        const [x, y, z] = pt;
        const ly = y >= 700 ? "sky" : (y < -120 ? "depths" : "surface");
        dynamicObjectives.push({
          id: `obj:${q.id}:${idx}`,
          cat: "Quest Objective",
          layer: ly,
          x, y, z,
          name: q.name,
          sub: `Active ${q.cat}${q.region ? ` · ${q.region}` : ""}`,
          desc: stepObj.text || "",
          questId: q.id,
        });
      });
    }

    syncQuickBar();
    renderDrawer();
    if (selectedMarker) renderDetailCard();
    requestRedraw();
  }

  // Unified Event Delegation (zero inline JS attributes, 100% CSP compliant!)
  function wireEvents() {
    // Left rail tabs
    document.querySelectorAll(".cm-rail-btn").forEach((btn) => {
      btn.addEventListener("click", () => {
        const tab = btn.dataset.tab;
        if (currentTab === tab && drawerOpen) {
          drawerOpen = false;
        } else {
          currentTab = tab;
          drawerOpen = true;
        }
        document.querySelectorAll(".cm-rail-btn").forEach((b) =>
          b.classList.toggle("active", drawerOpen && b.dataset.tab === currentTab)
        );
        document.getElementById("drawer").classList.toggle("collapsed", !drawerOpen);
        if (currentTab !== "hero" && !userState.heroKeepVisible && heroPlaying) {
          stopHeroPlayback(false);
        }
        if (drawerOpen) renderDrawer();
        syncHeroRailState();
        requestRedraw();
        setTimeout(() => map?.invalidateSize(), 40);
      });
    });

    document.getElementById("drawerClose")?.addEventListener("click", () => {
      drawerOpen = false;
      document.getElementById("drawer").classList.add("collapsed");
      document.querySelectorAll(".cm-rail-btn").forEach((b) => b.classList.remove("active"));
      syncLivePreviewSubscription();
      setTimeout(() => map?.invalidateSize(), 40);
    });

    // Layer buttons
    document.querySelectorAll(".cm-layer-btn").forEach((btn) => {
      btn.addEventListener("click", () => setLayer(btn.dataset.layer));
    });

    // Quick floating buttons
    document.getElementById("btnZoomIn")?.addEventListener("click", () => map?.zoomIn());
    document.getElementById("btnZoomOut")?.addEventListener("click", () => map?.zoomOut());
    document.getElementById("btnLiveQuick")?.addEventListener("click", () => {
      if (liveTracking && livePlayer) {
        lastUserDragAt = 0;
        flyToPoint(livePlayer.x, livePlayer.y, livePlayer.z, "LIVE", Math.max(map.getZoom(), 4));
      } else {
        currentTab = "live";
        drawerOpen = true;
        document.getElementById("drawer").classList.remove("collapsed");
        document.querySelectorAll(".cm-rail-btn").forEach((b) => b.classList.toggle("active", b.dataset.tab === "live"));
        renderDrawer();
        window.parent?.postMessage({ type: "zgw-live-list" }, window.location.origin);
      }
    });
    document.getElementById("btnQuickHideDone")?.addEventListener("click", () => {
      userState.hideCompleted = !userState.hideCompleted;
      persistUserState();
      syncQuickBar();
      renderDrawer();
      requestRedraw();
    });
    document.getElementById("btnQuickConnect")?.addEventListener("click", () => {
      window.parent?.postMessage({ type: "zgw-save-choose" }, window.location.origin);
    });
    document.getElementById("btnJumpLink")?.addEventListener("click", () => {
      if (savePlayer) flyToPoint(savePlayer.x, savePlayer.y, savePlayer.z, "Link", 4);
    });

    // Delegated click handler for Drawer & Detail Card
    const handleActionClick = (e) => {
      const btn = e.target.closest("[data-action]");
      if (!btn) return;
      const act = btn.dataset.action;

      if (act === "toggle-cat") {
        const cat = btn.dataset.cat;
        if (enabledSet.has(cat)) enabledSet.delete(cat);
        else enabledSet.add(cat);
        persistUserState();
        renderDrawer();
        requestRedraw();
      } else if (act === "toggle-group") {
        if (e.target.closest(".cm-mini-link")) return;
        const gid = btn.dataset.group;
        userState.collapsedGroups[gid] = !userState.collapsedGroups[gid];
        persistUserState();
        renderDrawer();
      } else if (act === "group-all" || act === "group-none") {
        e.stopPropagation();
        const grp = CATEGORY_GROUPS.find((g) => g.id === btn.dataset.group);
        if (grp) {
          for (const it of grp.items) {
            if (act === "group-all") enabledSet.add(it.cat);
            else enabledSet.delete(it.cat);
          }
          persistUserState();
          renderDrawer();
          requestRedraw();
        }
      } else if (act === "preset-core") {
        enabledSet = new Set(DEFAULT_ENABLED);
        persistUserState();
        renderDrawer();
        requestRedraw();
      } else if (act === "preset-zgw") {
        enabledSet = new Set(["ZGW Custom Chest"]);
        persistUserState();
        renderDrawer();
        requestRedraw();
      } else if (act === "preset-all") {
        enabledSet = new Set(CAT_META.keys());
        persistUserState();
        renderDrawer();
        requestRedraw();
      } else if (act === "preset-none") {
        enabledSet = new Set();
        persistUserState();
        renderDrawer();
        requestRedraw();
      } else if (act === "focus-cat") {
        const cat = btn.dataset.cat;
        enabledSet = new Set([cat]);
        persistUserState();
        currentTab = "filters";
        document.querySelectorAll(".cm-rail-btn").forEach((b) => b.classList.toggle("active", b.dataset.tab === "filters"));
        renderDrawer();
        requestRedraw();
      } else if (act === "open-tab") {
        currentTab = btn.dataset.tab;
        drawerOpen = true;
        document.getElementById("drawer").classList.remove("collapsed");
        document.querySelectorAll(".cm-rail-btn").forEach((b) => b.classList.toggle("active", b.dataset.tab === currentTab));
        renderDrawer();
      } else if (act === "jump-marker") {
        const mk = markerById.get(btn.dataset.id);
        if (mk) flyToMarker(mk, 4);
      } else if (act === "jump-point") {
        const ly = btn.dataset.layer || "surface";
        if (ly !== currentLayer) setLayer(ly);
        map.setView(toLatLng(Number(btn.dataset.x), Number(btn.dataset.z)), 4, { animate: true });
      } else if (act === "jump-outfit") {
        const x = Number(btn.dataset.x), y = Number(btn.dataset.y), z = Number(btn.dataset.z);
        // Try to find exact armor chest or shop marker near this point
        let best = null, bestD = 80;
        for (const m of allMarkers) {
          if (!["Armor", "Armor Shop", "Bargainer Statue", "Other Shops", "Treasure Chest"].includes(m.cat)) continue;
          const d = Math.hypot(m.x - x, m.z - z);
          if (d < bestD) { bestD = d; best = m; }
        }
        if (best) flyToMarker(best, 4);
        else flyToPoint(x, y, z, btn.dataset.name, 4);
      } else if (act === "jump-quest") {
        const q = questById.get(btn.dataset.qid);
        if (!q) return;
        // Prefer active quest objective pin, else quest start marker
        const obj = dynamicObjectives.find((o) => o.questId === q.id);
        if (obj) {
          flyToMarker(obj, 4);
          return;
        }
        const mk = markerById.get(`q:${q.id}`);
        if (mk) flyToMarker(mk, 4);
        else if (q.start) flyToPoint(q.start[0], q.start[1], q.start[2], q.name, 4);
      } else if (act === "q-status") {
        questFilterStatus = btn.dataset.val;
        renderDrawer();
      } else if (act === "q-cat") {
        questFilterCat = btn.dataset.val;
        renderDrawer();
      } else if (act === "o-filter") {
        outfitFilter = btn.dataset.val;
        renderDrawer();
      } else if (act === "toggle-shopping") {
        outfitShowShopping = !outfitShowShopping;
        renderDrawer();
      } else if (act === "farm-mat") {
        const matName = btn.dataset.mat || "";
        if (matName) {
          compSearch = matName;
          currentTab = "compendium";
          drawerOpen = true;
          document.getElementById("drawer").classList.remove("collapsed");
          document.querySelectorAll(".cm-rail-btn").forEach((b) => b.classList.toggle("active", b.dataset.tab === "compendium"));
          ensureObjectsLoaded().then(() => {
            // Auto-enable exact material match if present in Compendium!
            if (objectsData?.layers) {
              const allNames = new Set([
                ...Object.keys(objectsData.layers.surface || {}),
                ...Object.keys(objectsData.layers.sky || {}),
                ...Object.keys(objectsData.layers.depths || {}),
              ]);
              if (allNames.has(matName)) {
                selectedObjectSet.add(matName);
                persistUserState();
                requestRedraw();
              }
            }
            renderDrawer();
          });
        }
      } else if (act === "comp-grp") {
        compGroupingIdx = Number(btn.dataset.idx);
        compSearch = "";
        renderDrawer();
      } else if (act === "toggle-object") {
        const nm = btn.dataset.obj;
        if (selectedObjectSet.has(nm)) selectedObjectSet.delete(nm);
        else selectedObjectSet.add(nm);
        persistUserState();
        renderDrawer();
        requestRedraw();
      } else if (act === "clear-objects") {
        selectedObjectSet.clear();
        persistUserState();
        renderDrawer();
        requestRedraw();
      } else if (act === "choose-save") {
        window.parent?.postMessage({ type: "zgw-save-choose" }, window.location.origin);
      } else if (act === "disconnect-save") {
        window.parent?.postMessage({ type: "zgw-save-disconnect" }, window.location.origin);
      } else if (act === "jump-link") {
        if (savePlayer) flyToPoint(savePlayer.x, savePlayer.y, savePlayer.z, "Link", 4);
      } else if (act === "live-refresh") {
        liveError = "";
        window.parent?.postMessage({ type: "zgw-live-list" }, window.location.origin);
      } else if (act === "live-pick") {
        liveError = "";
        liveHint = "";
        liveRawText = "";
        livePreviewUrl = "";
        window.parent?.postMessage({
          type: "zgw-live-start",
          sourceId: btn.dataset.sid,
          sourceName: btn.dataset.sname,
          crop: userState.liveCrop,
          mode: userState.liveMode,
        }, window.location.origin);
      } else if (act === "live-mode") {
        const mode = btn.dataset.mode;
        if (mode === "auto" || mode === "overlay" || mode === "minimap") {
          userState.liveMode = mode;
          liveHint = "";
          liveError = "";
          window.parent?.postMessage({ type: "zgw-live-mode", mode }, window.location.origin);
          persistUserState();
          renderDrawer();
        }
      } else if (act === "live-stop") {
        window.parent?.postMessage({ type: "zgw-live-stop" }, window.location.origin);
      } else if (act === "jump-live") {
        if (livePlayer) {
          lastUserDragAt = 0;
          flyToPoint(livePlayer.x, livePlayer.y, livePlayer.z, "LIVE", Math.max(map.getZoom(), 4));
        }
      } else if (act === "live-clear-trail") {
        liveTrail = [];
        renderDrawer();
        requestRedraw();
      } else if (act === "crop-preset") {
        const pr = btn.dataset.preset;
        if (pr === "recomp") userState.liveCrop = { ...DEFAULT_RECOMP_CROP };
        else if (pr === "ryujinx") userState.liveCrop = { x: 0.83, y: 0.85, w: 0.14, h: 0.09 };
        else userState.liveCrop = { x: 0.81, y: 0.84, w: 0.17, h: 0.11 };
        window.parent?.postMessage({ type: "zgw-live-crop", crop: userState.liveCrop }, window.location.origin);
        persistUserState();
        renderDrawer();
      } else if (act === "hero-refresh") {
        window.parent?.postMessage({ type: "zgw-heropath-load" }, window.location.origin);
      } else if (act === "hero-start") {
        stopHeroPlayback(false);
        lastUserDragAt = 0;
        setHeroCursor(0, { autoLayer: true, follow: true, animatePan: true });
      } else if (act === "hero-end") {
        stopHeroPlayback(false);
        lastUserDragAt = 0;
        setHeroCursor(Math.max(0, heroCount - 1), { autoLayer: true, follow: true, animatePan: true });
      } else if (act === "hero-play-toggle") {
        if (heroPlaying && heroDir > 0) stopHeroPlayback(true);
        else startHeroPlayback(1);
      } else if (act === "hero-rewind") {
        if (heroPlaying && heroDir < 0) stopHeroPlayback(true);
        else startHeroPlayback(-1);
      } else if (act === "hero-ff") {
        if (heroSpeedMult < 60) setHeroSpeedMult(60);
        else if (heroSpeedMult < 200) setHeroSpeedMult(200);
        startHeroPlayback(1);
        if (currentTab === "hero") renderDrawer();
      } else if (act === "hero-speed") {
        const sp = Number(btn.dataset.speed) || 20;
        setHeroSpeedMult(sp);
        if (currentTab === "hero") renderDrawer();
      } else if (act === "hero-center") {
        if (heroCount > 0) {
          const idx = Math.max(0, Math.min(heroCount - 1, Math.round(heroCursor)));
          const ly = heroLayerName(heroLayer[idx]);
          if (ly !== currentLayer) setLayer(ly, false);
          lastUserDragAt = 0;
          map?.setView(toLatLng(heroX[idx], heroZ[idx]), Math.max(map.getZoom(), 3), { animate: true });
        }
      } else if (act === "hero-window") {
        userState.heroTrailWindow = btn.dataset.win === "recent" ? "recent" : "all";
        persistUserState();
        if (currentTab === "hero") renderDrawer();
        requestRedraw();
      } else if (act === "hero-toggle-deaths") {
        heroShowDeathsList = !heroShowDeathsList;
        if (currentTab === "hero") renderDrawer();
      } else if (act === "hero-jump-idx") {
        const di = Number(btn.dataset.idx);
        if (Number.isFinite(di) && di >= 0 && di < heroCount) {
          stopHeroPlayback(false);
          lastUserDragAt = 0;
          setHeroCursor(di, { autoLayer: true, follow: false });
          map?.setView(toLatLng(heroX[di], heroZ[di]), Math.max(map.getZoom(), 4), { animate: true });
        }
      } else if (act === "clear-manual") {
        userState.manual = {};
        persistUserState();
        renderDrawer();
        renderDetailCard();
        requestRedraw();
      } else if (act === "close-detail") {
        selectedMarker = null;
        stackedMarkers = null;
        renderDetailCard();
        requestRedraw();
        pushParentState();
      } else if (act === "pick-stack") {
        const mk = markerById.get(btn.dataset.id) || dynamicObjectives.find((o) => o.id === btn.dataset.id);
        if (mk) {
          selectedMarker = mk;
          stackedMarkers = null;
          renderDetailCard();
          requestRedraw();
          pushParentState();
        }
      } else if (act === "toggle-done") {
        const id = btn.dataset.id;
        const mk = markerById.get(id) || dynamicObjectives.find((o) => o.id === id);
        if (!mk) return;
        const next = !isMarkerDone(mk);
        if (next === isMarkerSaveDone(mk)) delete userState.manual[id];
        else userState.manual[id] = next;
        persistUserState();
        renderDetailCard();
        renderDrawer();
        requestRedraw();
      } else if (act === "reset-manual") {
        delete userState.manual[btn.dataset.id];
        persistUserState();
        renderDetailCard();
        renderDrawer();
        requestRedraw();
      } else if (act === "open-wiki") {
        const url = btn.dataset.url;
        if (url && window.parent !== window) {
          window.parent.postMessage({ type: "zgw-open-wiki", url }, window.location.origin);
        } else if (url) {
          window.location.href = url;
        }
      } else if (act === "copy-coords") {
        const txt = btn.dataset.coords || "";
        navigator.clipboard?.writeText(txt).then(() => {
          const orig = btn.textContent;
          btn.textContent = "Copied!";
          setTimeout(() => { btn.textContent = orig; }, 1100);
        }).catch(() => {});
      }
    };

    document.getElementById("drawerBody")?.addEventListener("click", handleActionClick);
    document.getElementById("detailCard")?.addEventListener("click", handleActionClick);

    document.getElementById("drawerBody")?.addEventListener("change", (e) => {
      const cb = e.target.closest("input[data-toggle]");
      if (!cb) return;
      userState[cb.dataset.toggle] = cb.checked;
      persistUserState();
      syncQuickBar();
      syncHeroRailState();
      if (currentTab === "outfits") renderDrawer();
      if (currentTab === "hero") drawHeroTimelineCanvas();
      requestRedraw();
    });

    document.getElementById("drawerBody")?.addEventListener("input", (e) => {
      const hs = e.target.closest("input[data-hero-scrub]");
      if (hs) {
        if (heroPlaying) stopHeroPlayback(false);
        const val = Number(hs.value);
        if (Number.isFinite(val)) {
          lastUserDragAt = 0;
          setHeroCursor(val, { autoLayer: true, follow: true, animatePan: false });
        }
        return;
      }
      const sl = e.target.closest("input[data-crop]");
      if (!sl) return;
      const key = sl.dataset.crop;
      const val = Number(sl.value);
      userState.liveCrop[key] = val / 100;
      const lbl = document.getElementById(`lblCrop${key.toUpperCase()}`);
      if (lbl) lbl.textContent = `${val}%`;
      window.parent?.postMessage({ type: "zgw-live-crop", crop: userState.liveCrop }, window.location.origin);
      persistUserState();
    });

    // Clickable layer timeline bar under Hero's Path scrubber
    document.getElementById("drawerBody")?.addEventListener("click", (e) => {
      const cv = e.target.closest("#heroTimelineCanvas");
      if (!cv || heroCount <= 1) return;
      const rect = cv.getBoundingClientRect();
      if (!rect.width) return;
      const frac = Math.max(0, Math.min(1, (e.clientX - rect.left) / rect.width));
      if (heroPlaying) stopHeroPlayback(false);
      lastUserDragAt = 0;
      setHeroCursor(Math.round(frac * (heroCount - 1)), { autoLayer: true, follow: true, animatePan: false });
    });

    // Parent window messaging
    window.addEventListener("message", (event) => {
      if (window.parent === window || event.source !== window.parent || event.origin !== window.location.origin) return;
      const d = event.data;
      if (!d || typeof d !== "object") return;
      if (d.type === "zgw-save-progress") {
        applySaveSnapshot(d.snapshot || { status: d.opened ? "ready" : "disconnected", opened: d.opened || [] });
      } else if (d.type === "zgw-map-state-loaded" && d.state) {
        applyLoadedState(d.state);
      } else if (d.type === "zgw-heropath-data") {
        applyHeroPathData(d.data);
      } else if (d.type === "zgw-live-sources") {
        liveSources = Array.isArray(d.sources) ? d.sources : [];
        if (d.error) liveError = d.error;
        if (currentTab === "live") renderDrawer();
      } else if (d.type === "zgw-live-status") {
        liveTracking = Boolean(d.tracking);
        liveSourceId = d.sourceId || null;
        liveSourceName = d.sourceName || "";
        liveError = d.error || "";
        if (d.mode === "auto" || d.mode === "overlay" || d.mode === "minimap") userState.liveMode = d.mode;
        if (!liveTracking) {
          livePreviewUrl = "";
          liveRawText = "";
          liveReadKind = "";
          liveHint = "";
        }
        syncQuickBar();
        if (currentTab === "live") renderDrawer();
        requestRedraw();
      } else if (d.type === "zgw-live-pos") {
        handleLivePosMessage(d);
      }
    });
  }

  // Bootstrap
  async function init() {
    // Load localStorage state immediately as initial fallback
    try {
      const saved = JSON.parse(localStorage.getItem("zgw-complete-map:state:v1") || "null");
      if (saved) applyLoadedState(saved);
    } catch {}

    const loadingText = document.getElementById("loadingText");
    try {
      if (loadingText) loadingText.textContent = "Loading 36K map manifest & markers…";
      // Everything but chests.json comes with the optional map pack; the map works without it.
      const [manifest, mkJson, labels, qJson, outfits, chestsJson] = await Promise.all([
        optionalJson("./tiles/manifest.json"),
        optionalJson("./data/map-markers.json"),
        optionalJson("./data/labels.json"),
        optionalJson("./data/quests.json"),
        optionalJson("./data/outfits.json"),
        optionalJson("./data/chests.json"),
      ]);
      mapPack = Boolean(manifest);
      dataPack = Boolean(mkJson);
      tileManifest = manifest;
      for (const ly of ["surface", "sky", "depths"]) {
        tileBitsets[ly] = {};
        for (const [z, b64] of Object.entries(manifest?.layers?.[ly] || {})) {
          tileBitsets[ly][Number(z)] = decodeBase64Bytes(b64);
        }
      }

      allMarkers = mkJson ? mkJson.markers || [] : markersFromChests(chestsJson);
      for (const m of allMarkers) {
        markerById.set(m.id, m);
        if (m.zgwChestId) markerByZgwChestId.set(m.zgwChestId, m);
      }

      if (labels) labelsByLayer = labels;
      questsList = qJson?.quests || [];
      for (const q of questsList) questById.set(q.id, q);

      outfitsData = outfits;
    } catch (err) {
      if (loadingText) loadingText.textContent = `Failed to load map data: ${err.message}`;
      return;
    }

    // Initialize Leaflet Map with exact 36K ZDCRS
    const bounds = mapBounds();
    map = L.map("map", {
      crs: mapPack ? ZDCRS : STOCK_CRS,
      center: [101, -255],
      zoom: 2,
      minZoom: 0,
      maxZoom: 8,
      zoomSnap: 0.5,
      zoomDelta: 0.5,
      zoomControl: false,
      attributionControl: false,
      maxBounds: bounds.pad(0.25),
      maxBoundsViscosity: 0.75,
      fadeAnimation: false,
    });

    canvasLayer = new CompleteCanvasLayer();
    canvasLayer.addTo(map);
    map.on("dragstart", () => { lastUserDragAt = Date.now(); });

    // Map pointer interactions (coordinates, hover tooltip, marker click + stacked picker)
    const coordsEl = document.getElementById("coordsReadout");
    const tooltipEl = document.getElementById("mapTooltip");
    const mapEl = document.getElementById("map");

    map.on("mousemove", (e) => {
      const wx = Math.round(e.latlng.lng);
      const wyHud = Math.round(e.latlng.lat);
      if (coordsEl) coordsEl.textContent = `${wx}, ${wyHud}`;
      const hits = findHitsAt(e.containerPoint);
      const top = hits[0] || null;
      if (top !== hoveredMarker) {
        hoveredMarker = top;
        mapEl.style.cursor = top ? "pointer" : "";
        requestRedraw();
      }
      if (top && tooltipEl) {
        const done = isMarkerDone(top);
        const extra = hits.length > 1 ? ` (+${hits.length - 1} here)` : "";
        tooltipEl.innerHTML = `
          <strong>${escHtml(top.name)}${extra}</strong>
          ${top.vanilla ? `<small class="tt-van">Vanilla: ${escHtml(top.vanilla)}</small>` : ""}
          <small>${escHtml(top.cat)}${done ? ` · <span class="tt-done">Completed</span>` : ""}</small>
        `;
        tooltipEl.style.left = `${e.containerPoint.x}px`;
        tooltipEl.style.top = `${e.containerPoint.y}px`;
        tooltipEl.hidden = false;
      } else if (tooltipEl) {
        let objHit = null;
        for (let i = objHitList.length - 1; i >= 0; i--) {
          const oh = objHitList[i];
          if (Math.hypot(e.containerPoint.x - oh.x, e.containerPoint.y - oh.y) <= oh.r) {
            objHit = oh;
            break;
          }
        }
        if (objHit) {
          tooltipEl.innerHTML = `<strong>${escHtml(objHit.name)}</strong><small>Compendium Spawn${objHit.n > 1 ? ` · ${objHit.n} in area` : ""}</small>`;
          tooltipEl.style.left = `${e.containerPoint.x}px`;
          tooltipEl.style.top = `${e.containerPoint.y}px`;
          tooltipEl.hidden = false;
        } else {
          tooltipEl.hidden = true;
        }
      }
    });

    map.on("mouseout", () => {
      hoveredMarker = null;
      if (tooltipEl) tooltipEl.hidden = true;
      mapEl.style.cursor = "";
    });

    map.on("click", (e) => {
      const hits = findHitsAt(e.containerPoint);
      if (hits.length === 0) {
        if (selectedMarker || stackedMarkers) {
          selectedMarker = null;
          stackedMarkers = null;
          renderDetailCard();
          requestRedraw();
          pushParentState();
        }
        return;
      }
      if (hits.length === 1) {
        selectedMarker = hits[0];
        stackedMarkers = null;
      } else {
        selectedMarker = hits[0];
        stackedMarkers = hits;
      }
      renderDetailCard();
      requestRedraw();
      pushParentState();
    });

    wireEvents();

    // Parse incoming URL query params (from ZGW Wiki deep-links or reload)
    const params = new URLSearchParams(window.location.search);
    const initLayer = params.get("layer");
    const initChest = params.get("chest");
    const initMarker = params.get("marker");
    const initX = params.get("x");
    const initY = params.get("y");
    const initZ = params.get("z");

    setLayer(["surface", "sky", "depths"].includes(initLayer) ? initLayer : "surface", false);

    if (initChest && markerByZgwChestId.has(initChest)) {
      flyToMarker(markerByZgwChestId.get(initChest), 4);
    } else if (initMarker && markerById.has(initMarker)) {
      flyToMarker(markerById.get(initMarker), 4);
    } else if (initX && initY) {
      const zNum = initZ ? Number(initZ) : 2;
      map.setView([Number(initX), Number(initY)], Number.isFinite(zNum) ? zNum : 2);
    }

    // Preload default category icons
    for (const it of CAT_META.values()) {
      if (it.def) loadIcon(it.icon);
    }

    syncQuickBar();
    renderDrawer();
    requestRedraw();

    const loadingEl = document.getElementById("loadingOverlay");
    if (loadingEl) loadingEl.hidden = true;

    // Notify parent /map/ page that iframe is ready to receive save progress & persisted state
    if (window.parent !== window) {
      window.parent.postMessage({ type: "zgw-progress-ready" }, window.location.origin);
    }
  }

  init();
})();
