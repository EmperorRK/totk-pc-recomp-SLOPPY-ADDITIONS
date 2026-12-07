"use strict";

const { spawn } = require("node:child_process");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const readline = require("node:readline");

// Persistent hidden PowerShell worker using Windows 10/11 built-in WinRT OCR.
// Runs in RAM via InMemoryRandomAccessStream (~3-8 ms/frame, zero disk writes).
const OCR_PS_SCRIPT = `
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Runtime.WindowsRuntime
$asTaskGeneric = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
  $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and
  $_.GetParameters()[0].ParameterType.Name -like 'IAsyncOperation*' -and $_.IsGenericMethod
})[0]
function AwaitOp($op, $type) {
  $m = $asTaskGeneric.MakeGenericMethod($type)
  $t = $m.Invoke($null, @($op))
  $t.Wait(-1) | Out-Null
  return $t.Result
}
[Windows.Storage.Streams.InMemoryRandomAccessStream,Windows.Storage.Streams,ContentType=WindowsRuntime] | Out-Null
[Windows.Storage.Streams.DataWriter,Windows.Storage.Streams,ContentType=WindowsRuntime] | Out-Null
[Windows.Graphics.Imaging.BitmapDecoder,Windows.Graphics.Imaging,ContentType=WindowsRuntime] | Out-Null
[Windows.Media.Ocr.OcrEngine,Windows.Foundation,ContentType=WindowsRuntime] | Out-Null

$ocr = [Windows.Media.Ocr.OcrEngine]::TryCreateFromUserProfileLanguages()
if (-not $ocr) {
  try {
    $lang = [Windows.Globalization.Language]::new('en-US')
    $ocr = [Windows.Media.Ocr.OcrEngine]::TryCreateFromLanguage($lang)
  } catch {}
}
if (-not $ocr) {
  [Console]::Out.WriteLine('{"ready":false,"error":"No Windows OCR language pack installed"}')
  [Console]::Out.Flush()
  exit 1
}
[Console]::Out.WriteLine(('{"ready":true,"lang":"' + $ocr.RecognizerLanguage.LanguageTag + '"}'))
[Console]::Out.Flush()

while ($null -ne ($line = [Console]::In.ReadLine())) {
  if ($line -eq 'QUIT') { break }
  if (-not $line) { continue }
  try {
    $bytes = [Convert]::FromBase64String($line)
    $stream = [Windows.Storage.Streams.InMemoryRandomAccessStream]::new()
    $writer = [Windows.Storage.Streams.DataWriter]::new($stream)
    $writer.WriteBytes($bytes)
    $null = AwaitOp ($writer.StoreAsync()) ([UInt32])
    $writer.DetachStream() | Out-Null
    $writer.Dispose()
    $stream.Seek(0)
    $dec = AwaitOp ([Windows.Graphics.Imaging.BitmapDecoder]::CreateAsync($stream)) ([Windows.Graphics.Imaging.BitmapDecoder])
    $bmp = AwaitOp ($dec.GetSoftwareBitmapAsync()) ([Windows.Graphics.Imaging.SoftwareBitmap])
    $res = AwaitOp ($ocr.RecognizeAsync($bmp)) ([Windows.Media.Ocr.OcrResult])
    $bmp.Dispose()
    $stream.Dispose()
    $lines = @()
    foreach ($l in $res.Lines) { $lines += $l.Text }
    $out = @{ ok = $true; text = $res.Text; lines = $lines } | ConvertTo-Json -Compress
    [Console]::Out.WriteLine($out)
    [Console]::Out.Flush()
  } catch {
    $msg = ($_.Exception.Message -replace '[\\r\\n"]', ' ')
    [Console]::Out.WriteLine(('{"ok":false,"error":"' + $msg + '"}'))
    [Console]::Out.Flush()
  }
}
`;

const RECOMMENDED_RE = /\b(totk|tears of the kingdom|zelda|ryujinx|ryubing|yuzu|suyu|eden|citron|torzu|sudachi)\b/i;

// TotK Recomp's `coords_feed` setting (F1 -> General -> Coordinates feed) writes Link's live world position
// to %LOCALAPPDATA%\TotK Recomp\live-position.json five times a second, atomically (write then rename), with
// {"version":1,"t":<port monotonic ms>,"x":<game x>,"y":<game y>,"z":<game z>}. It draws nothing, so the
// Link coordinates overlay can stay off for a clean picture. The same x/y/z and y-up convention as that
// overlay: the map takes x and z straight, and elevation y picks the layer.
const LIVE_FEED_VERSION = 1;
const LIVE_FEED_MAX_AGE_MS = 2500;

function liveFeedPath() {
  const localAppData = process.env.LOCALAPPDATA || path.join(os.homedir(), "AppData", "Local");
  return path.join(localAppData, "TotK Recomp", "live-position.json");
}

// The feed as the parsers' result shape, or null when the file is missing, stale (the port stopped writing it),
// half-written (caught by the JSON read) or outside the game's world bounds. `now` is injectable for tests.
function readLiveFeed(now = Date.now()) {
  const file = liveFeedPath();
  let stat;
  try {
    stat = fs.statSync(file);
  } catch {
    return null;
  }
  if (!stat.isFile() || now - stat.mtimeMs > LIVE_FEED_MAX_AGE_MS) return null;
  let data;
  try {
    data = JSON.parse(fs.readFileSync(file, "utf8"));
  } catch {
    return null;
  }
  if (!data || data.version !== LIVE_FEED_VERSION) return null;
  const x = data.x;
  const y = data.y;
  const z = data.z;
  const t = data.t;
  if (![x, y, z, t].every((v) => typeof v === "number" && Number.isFinite(v))) return null;
  // The world bounds the overlay parser enforces: x east/west, y elevation, z north/south.
  if (Math.abs(x) > 5200 || Math.abs(z) > 4200 || y < -2600 || y > 3500) return null;
  // A loading save reports the world origin: no real spot of the map sits there.
  if (Math.abs(x) + Math.abs(z) < 1) return null;
  return {
    ok: true,
    x,
    y,
    z,
    hud: [Math.trunc(x), Math.trunc(-z), Math.trunc(y)],
    raw: "live-position.json",
    source: "feed",
  };
}

function normalizeOcrLine(raw) {
  let s = String(raw || "")
    .replace(/[\u2010-\u2015\u2212\uFE63\uFF0D~_=]/g, "-")
    .replace(/[OoDQ]/g, "0")
    .replace(/[Il|!]/g, "1")
    .replace(/[Ss]/g, "5")
    .replace(/[Zz]/g, "2")
    .replace(/B/g, "8")
    .replace(/[;·]/g, ",");
  // Collapse stray space between minus sign and digits ("- 0142" -> "-0142")
  s = s.replace(/-\s+(\d)/g, "-$1");
  const parts = s.split(/\s*,\s*/);
  if (parts.length >= 3) {
    return parts.map((p) => p.replace(/\s+/g, "")).join(", ");
  }
  return s;
}

function buildCoordResult(xHud, yHud, zHud, rawText) {
  if (
    Number.isInteger(xHud) && Number.isInteger(yHud) && Number.isInteger(zHud) &&
    Math.abs(xHud) <= 5200 && Math.abs(yHud) <= 4200 && zHud >= -2600 && zHud <= 3500
  ) {
    return {
      ok: true,
      x: xHud,
      y: zHud,
      z: -yHud,
      hud: [xHud, yHud, zHud],
      raw: String(rawText || "").trim(),
      source: "minimap",
    };
  }
  return null;
}

// Tears of the Kingdom Recomp's "Link coordinates" overlay (F1 -> General -> Link coordinates)
// draws the live player position once, as world floats in the top left:  "-772.1  217.1  2047.6".
// Those are the game's own (x, y, z) values, with y up, so unlike the minimap ring they need no
// sign inversion: the map takes x and z straight, and elevation y picks the layer.
function parseOverlayCoords(rawText) {
  let s = String(rawText || "")
    .replace(/[\u2010-\u2015\u2212\uFE63\uFF0D]/g, "-")
    .replace(/[•·∙●]/g, " ")
    .replace(/[OoDQ]/g, "0")
    .replace(/[Il|!]/g, "1")
    .replace(/[Ss]/g, "5")
    .replace(/[Zz]/g, "2")
    .replace(/B/g, "8");
  // OCR often separates a leading minus into its own token ("- 772.1").
  s = s.replace(/-\s+(\d)/g, "-$1");
  // A decimal comma, should a language pack produce one.
  s = s.replace(/(\d)\s*,\s*(\d)/g, "$1.$2");

  const nums = [];
  const re = /[+-]?\d+(?:\.\d+)?/g;
  let m;
  while ((m = re.exec(s)) !== null) nums.push(parseFloat(m[0]));
  if (nums.length < 3) return null;

  // Try every consecutive triple so stray OCR marks ("•-772.1 ...", "1-772.1 ...]") still parse.
  // The overlay always prints one decimal place, so prefer the triplet that keeps the most decimal
  // points; that stops a stray leading digit from being read as the x coordinate.
  let best = null;
  for (let i = 0; i + 2 < nums.length; i++) {
    const x = nums[i];
    const y = nums[i + 1];
    const z = nums[i + 2];
    if (![x, y, z].every(Number.isFinite)) continue;
    if (Math.abs(x) > 5200 || Math.abs(z) > 4200 || y < -2600 || y > 3500) continue;
    if (Math.abs(x) + Math.abs(y) + Math.abs(z) < 1) continue;
    const decimals = [x, y, z].filter((n) => !Number.isInteger(n)).length;
    // The Recomp always prints one decimal place ("%.1f"). Requiring at least two of the three
    // tokens to carry one keeps stray UI numbers ("5 -55 1") from being taken for the overlay,
    // while still tolerating OCR losing a single decimal point.
    if (decimals < 2) continue;
    if (!best || decimals > best.decimals) best = { x, y, z, decimals };
  }
  if (!best) return null;
  return {
    ok: true,
    x: best.x,
    y: best.y,
    z: best.z,
    hud: [Math.trunc(best.x), Math.trunc(-best.z), Math.trunc(best.y)],
    raw: String(rawText || "").trim(),
    source: "overlay",
  };
}

function parseTotkCoords(lines, fullText, hints) {
  const hintSigns = Array.isArray(hints?.signs) && hints.signs.length === 3 ? hints.signs : null;
  const applySign = (val, idx) => {
    if (!hintSigns || !hintSigns[idx]) return val;
    return val > 0 ? -val : val;
  };

  // Priority 0: the Recomp's top-left Link coordinates overlay ("-772.1 217.1 2047.6").
  if (hints?.mode === "overlay") {
    const overlay = parseOverlayCoords(Array.isArray(lines) && lines.length ? lines.join(" ") : fullText);
    if (overlay) return overlay;
    const seen = Array.isArray(lines) && lines.length ? lines.join(" | ") : fullText;
    return { ok: false, raw: String(seen || "").trim(), source: "overlay" };
  }

  // Priority 1: Polar-unwrapped 3-row output — each line holds one coordinate ("-0680", "-2686", "0086")
  if (Array.isArray(lines) && lines.length >= 3) {
    const nums = [];
    for (const ln of lines) {
      const compact = normalizeOcrLine(ln).replace(/\s+/g, "");
      const m = compact.match(/^[^0-9-]*(-?\d{3,4})[^0-9]*$/);
      if (m) nums.push(parseInt(m[1], 10));
    }
    if (nums.length >= 3) {
      for (let i = 0; i <= nums.length - 3; i++) {
        const xHud = applySign(nums[i], 0);
        const yHud = applySign(nums[i + 1], 1);
        const zHud = applySign(nums[i + 2], 2);
        const res = buildCoordResult(xHud, yHud, zHud, lines.join(" | "));
        if (res) return res;
      }
    }
  }

  // Priority 2: Single-line / flat HUD triple ("XXXX, YYYY, ZZZZ" or "XXXX YYYY ZZZZ")
  const candidates = [];
  if (Array.isArray(lines)) {
    for (const ln of lines) candidates.push(ln);
    if (lines.length > 1) candidates.push(lines.join(" "));
  }
  if (fullText) candidates.push(fullText);

  for (const raw of candidates) {
    const clean = normalizeOcrLine(raw);
    let m = clean.match(/(-?\d{1,4})\s*,\s*(-?\d{1,4})\s*,\s*(-?\d{1,4})/);
    if (!m) {
      m = clean.match(/(-?\d{3,4})\s*[.,\s]+\s*(-?\d{3,4})\s*[.,\s]+\s*(-?\d{3,4})/);
    }
    if (!m) continue;
    const xHud = applySign(parseInt(m[1], 10), 0);
    const yHud = applySign(parseInt(m[2], 10), 1);
    const zHud = applySign(parseInt(m[3], 10), 2);
    const res = buildCoordResult(xHud, yHud, zHud, raw || fullText);
    if (res) return res;
  }
  return { ok: false, raw: String((Array.isArray(lines) && lines.length ? lines.join(" | ") : fullText) || "").trim() };
}

function createLiveTracker() {
  let proc = null;
  let readyPromise = null;
  let busy = false;
  let pendingResolve = null;
  let pendingTimer = null;
  let selectedSourceId = null;

  function stopWorker() {
    if (pendingTimer) { clearTimeout(pendingTimer); pendingTimer = null; }
    if (pendingResolve) {
      const r = pendingResolve;
      pendingResolve = null;
      r({ ok: false, error: "stopped" });
    }
    busy = false;
    readyPromise = null;
    if (proc) {
      const p = proc;
      proc = null;
      try { p.stdin.write("QUIT\n"); } catch {}
      setTimeout(() => { try { p.kill(); } catch {} }, 250);
    }
  }

  function ensureWorker() {
    if (readyPromise && proc && !proc.killed) return readyPromise;
    stopWorker();
    readyPromise = new Promise((resolve) => {
      if (process.platform !== "win32") {
        resolve({ ready: false, error: "Windows OCR requires Windows 10/11" });
        return;
      }
      const encoded = Buffer.from(OCR_PS_SCRIPT, "utf16le").toString("base64");
      const child = spawn("powershell.exe", [
        "-NoProfile",
        "-NonInteractive",
        "-ExecutionPolicy", "Bypass",
        "-EncodedCommand", encoded,
      ], { windowsHide: true, stdio: ["pipe", "pipe", "pipe"] });
      proc = child;

      const rl = readline.createInterface({ input: child.stdout });
      let initialized = false;
      const initTimeout = setTimeout(() => {
        if (!initialized) {
          initialized = true;
          stopWorker();
          resolve({ ready: false, error: "OCR worker startup timed out" });
        }
      }, 10000);

      rl.on("line", (line) => {
        const trimmed = line.trim();
        if (!trimmed) return;
        let parsed;
        try { parsed = JSON.parse(trimmed); } catch { return; }
        if (!initialized) {
          initialized = true;
          clearTimeout(initTimeout);
          resolve(parsed);
          return;
        }
        if (pendingTimer) { clearTimeout(pendingTimer); pendingTimer = null; }
        busy = false;
        const res = pendingResolve;
        pendingResolve = null;
        if (res) res(parsed);
      });

      child.on("exit", () => {
        if (!initialized) {
          initialized = true;
          clearTimeout(initTimeout);
          resolve({ ready: false, error: "OCR worker exited" });
        }
        if (pendingTimer) { clearTimeout(pendingTimer); pendingTimer = null; }
        busy = false;
        if (pendingResolve) {
          const r = pendingResolve;
          pendingResolve = null;
          r({ ok: false, error: "worker exited" });
        }
        if (proc === child) {
          proc = null;
          readyPromise = null;
        }
      });
    });
    return readyPromise;
  }

  async function listSources() {
    const { desktopCapturer } = require("electron");
    const sources = await desktopCapturer.getSources({
      types: ["window", "screen"],
      thumbnailSize: { width: 160, height: 90 },
      fetchWindowIcons: true,
    });
    const out = [];
    for (const s of sources) {
      if (!s.name || /^Zelda Gone Wild\b/i.test(s.name)) continue;
      const isScreen = s.id.startsWith("screen:");
      const recommended = !isScreen && RECOMMENDED_RE.test(s.name);
      out.push({
        id: s.id,
        name: s.name,
        kind: isScreen ? "screen" : "window",
        recommended,
        thumbnail: s.thumbnail && !s.thumbnail.isEmpty() ? s.thumbnail.toDataURL() : "",
        appIcon: s.appIcon && !s.appIcon.isEmpty() ? s.appIcon.toDataURL() : "",
      });
    }
    out.sort((a, b) => {
      if (a.recommended !== b.recommended) return a.recommended ? -1 : 1;
      if (a.kind !== b.kind) return a.kind === "window" ? -1 : 1;
      return a.name.localeCompare(b.name);
    });
    return out;
  }

  function selectSource(sourceId) {
    selectedSourceId = typeof sourceId === "string" && /^(window|screen):[0-9a-zA-Z_-]+:[0-9a-zA-Z_-]+$/.test(sourceId) ? sourceId : null;
    return selectedSourceId;
  }

  function getSelectedSourceId() {
    return selectedSourceId;
  }

  async function ocrCoords(pngBase64, hints) {
    const feed = readLiveFeed();
    if (feed) return feed;
    if (typeof pngBase64 !== "string" || pngBase64.length < 32 || pngBase64.length > 2 * 1024 * 1024) {
      return { ok: false, error: "invalid image" };
    }
    const status = await ensureWorker();
    if (!status?.ready || !proc || proc.killed) {
      return { ok: false, error: status?.error || "OCR unavailable" };
    }
    if (busy) {
      return { ok: false, skipped: true };
    }
    busy = true;
    const rawOcr = await new Promise((resolve) => {
      pendingResolve = resolve;
      pendingTimer = setTimeout(() => {
        pendingTimer = null;
        busy = false;
        const r = pendingResolve;
        pendingResolve = null;
        stopWorker();
        if (r) r({ ok: false, error: "timeout" });
      }, 2500);
      try {
        proc.stdin.write(pngBase64 + "\n");
      } catch (e) {
        clearTimeout(pendingTimer);
        pendingTimer = null;
        busy = false;
        pendingResolve = null;
        resolve({ ok: false, error: e.message });
      }
    });
    if (!rawOcr?.ok) return rawOcr || { ok: false };
    return parseTotkCoords(rawOcr.lines, rawOcr.text, hints);
  }

  return {
    listSources,
    selectSource,
    getSelectedSourceId,
    ocrCoords,
    readFeed: () => readLiveFeed(),
    stopWorker,
    parseTotkCoords,
  };
}

module.exports = { createLiveTracker, parseTotkCoords, parseOverlayCoords, readLiveFeed };
