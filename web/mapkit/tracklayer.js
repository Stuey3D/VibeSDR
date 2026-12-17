/* ══════════════════════════════════════════════════════════════════════════════════════════════
 * tracklayer.js — THE SHIP AND STATION LAYER (V12 AIS + APRS, docs/v12/AIS-APRS.md): one layer for anything that
 * reports a position over the air and moves slowly — ships (AIS) and APRS stations — drawn the ADS-B layer's way:
 * icons that GLIDE to each new fix instead of jumping, a new arrival faded in, a TAPPED one's track drawn behind it,
 * and a card with its details and ▲/▼ cues. What an item looks like (its icon, its label, its card) is the HOST's:
 * this file knows positions, selection, tracks and motion, nothing about ships or callsigns.
 *
 * ★★ THE ADS-B LAYER IS THE REFERENCE FOR FEEL (adsblayer.js, after the HFDL map): the 2.2 s glide, the 600 ms fade
 *    in / 900 ms out, the receiver's little house, the dark monospace card. A ship reports every 2–10 s at 10 knots —
 *    a glide is all the motion it needs; nothing here dead-reckons.
 * ★★ ONE CODE PATH FOR BOTH MAPS: written against the slice of Leaflet's API that vibemapgl-compat.js also answers on
 *    the GPU map (L.marker, L.divIcon, L.polyline/polygon, map.on/flyTo/fitBounds), so the GPU map and the Leaflet
 *    fallback behave alike. DOM markers: a few hundred ships is what a busy coast holds.
 * ✗ NO BACKTICKS IN THIS FILE (the app injects it inside a template literal one day, as it does adsblayer.js).
 *
 *   const layer = VibeTrackLayer.create(map, L, {
 *       receiver: {lat, lon} | null,
 *       icon:  function (item) { return { html: '<svg…>', w: 28, h: 28 }; },   // the item's icon, nose up; rotate inside
 *       label: function (item) { return 'WILSON GOOLE'; },                       // shown at closer zooms
 *       card:  function (item) { return '<div>…</div>'; },                      // the tapped item's card (escaped HTML)
 *       trail: function (key, done) { done([[lat, lon], …]); },                  // its track so far (async; may be null)
 *       allTrails: function () { return [{ key, pts: [[lat, lon], …], cols: [colour per segment] }]; },  // ★ b101 EVERY
 *                                                                                 //   item's track at once ([] = none)
 *       onSelect: function (key | null) {},                                       // the selection changed ON THE MAP
 *       labelZoom: 11,                                                            // Leaflet zoom from which labels show
 *       focusZoom: 10,                                                            // focus(key) zooms in at least this far
 *       heard: function (item) { return 12; },
 *       labelRank: function (item) { return 5; },                                // ★ who keeps its label when two collide (higher wins)
 *       arc: function (item) { return true; } });                                  // ★ a faint great-circle line from the receiver                                 // ★ a count that grows when the item is heard
 *                                                                                 //   again: a new item, or a higher count, pulses
 *   ★ V12 2026-11-01 (the NAVTEX warnings and met labels):
 *       shape:   function (item) { return { kind: 'area'|'route'|'points', pts: [[lat, lon], …], colour, faded }; },  // drawn under it
 *       cluster: function (item) { return 'w'; },     // ★ items of one group gather into a numbered marker when zoomed out
 *       clusterZoom: 8,                               //   below this Leaflet zoom (a gathered marker zooms in when chosen)
 *       clusterPx: 22,                                //   how close (screen px) two must be to gather; default 30
 *       clusterAlways: ['m'],                         //   groups that gather at every zoom where their icons overlap
 *       yieldGroups: ['m'],                           // ★ groups whose ICONS give way: hidden where they would cover a
 *                                                     //   higher item's icon or a placed name (the selected one stays)
 *       aria:    function (item) { return '…'; },     // ★ a marker is a button (keyboard, gamepad, TV focus): its words
 *       onCard:  function (key, el) {}                // ★ the card was drawn (or redrawn): the host fills what it fetches
 *       yieldClick: function (item, ev) { return false; }  // ★ beta96 an AREA item asks the host for a point under the press first
 *   ★ V12 2026-11-02 (the SEA AREAS): an item may carry, without any option —
 *       _mz: 5        its icon shows from this Leaflet zoom only (a sea area's name drops before its outline)
 *       _vb: [s, w, n, e]  ★ beta95 drawn only while this box is in (or near) the view — the worldwide sea areas: ~900 of
 *                     them, so only the ones on screen are markers and outlines; the layer redraws them as the map moves
 *       _y: true      its icon YIELDS like a yieldGroups item (hidden where it would cover a higher icon or a name)
 *       _nofit: true  it never widens the first view (fit) and never pulses on arrival — the chart, not something heard
 *     and a shape may be { kind: 'area', rings: [[[lat, lon], …], …], minZoom, weight, fillOpacity, sig } — several
 *     rings (an area in parts), drawn from minZoom, 'sig' standing for the geometry when comparing (no re-stringify).
 *   layer.update(items)   // [{key, lat, lon, …}] — the whole list each time; items without a position are skipped
 *   layer.focus(key) · layer.select(key | null) · layer.fit() · layer.setReceiver(lat, lon) · layer.refreshCard() · layer.destroy()
 *   ★ beta92 layer.points() — [[lat, lon], …] of what was heard (the shared AUTO FIT's input) · opts.firstFit:false — no
 *     immediate first fit (the host's auto fit frames it)
 * ══════════════════════════════════════════════════════════════════════════════════════════════ */
(function (global) {
  'use strict';
  var GLIDE_MS = 2200, FADE_IN_MS = 600, FADE_OUT_MS = 900;
  var STYLE_ID = 'vtl-style';
  var CSS = [
    '.vtl-mk{transition:transform ' + GLIDE_MS + 'ms cubic-bezier(.25,.8,.35,1),opacity ' + FADE_IN_MS + 'ms;cursor:pointer}',
    '.vtl-nog .vtl-mk{transition:opacity ' + FADE_IN_MS + 'ms !important}',
    '@media (prefers-reduced-motion:reduce){.vtl-mk{transition:none !important}}',
    '.vtl-mk.vtl-new{opacity:0}',
    '.vtl-mk.vtl-gone{opacity:0;transition:opacity ' + FADE_OUT_MS + 'ms !important}',
    '.vtl-mk .vtl-ic{position:absolute;left:0;top:0;width:100%;height:100%;display:flex;align-items:center;justify-content:center;',
    'filter:drop-shadow(0 1px 1.5px rgba(0,0,0,.75))}',
    '.vtl-mk .vtl-ic svg{display:block;overflow:visible}',
    '.vtl-mk.vtl-sel .vtl-ic{filter:drop-shadow(0 0 4px #fff) drop-shadow(0 0 2px #ffd34d)}',
    // ★ focus(key) — a row or a link chose this item: three rings pulse out from it, then it stays selected
    '.vtl-mk.vtl-pulse::after{content:"";position:absolute;left:50%;top:50%;width:100%;height:100%;border-radius:50%;',
    'border:2px solid #ffd34d;box-sizing:border-box;pointer-events:none;animation:vtl-pulse 1.1s ease-out 3}',
    '@keyframes vtl-pulse{from{transform:translate(-50%,-50%) scale(1);opacity:1}to{transform:translate(-50%,-50%) scale(2.8);opacity:0}}',
    '@media (prefers-reduced-motion:reduce){.vtl-mk.vtl-pulse::after{animation:none;opacity:0}}',
    '.vtl-mk .vtl-lb{position:absolute;left:100%;top:50%;transform:translate(3px,-50%);white-space:nowrap;display:none;',
    'font:600 10.5px/1.2 ui-monospace,Menlo,Consolas,monospace;color:#e8eef5;text-shadow:0 0 3px #000,0 0 2px #000;pointer-events:none}',
    '.vtl-labels .vtl-mk .vtl-lb,.vtl-mk.vtl-sel .vtl-lb{display:block}',
    // ★ DECLUTTER: a label that would sit on a higher-ranked one (or on another icon) is hidden — its icon stays, and
    //   hovering or selecting it shows the name
    '.vtl-labels .vtl-mk .vtl-lb.vtl-lbhide{display:none}',
    '.vtl-mk .vtl-lb.vtl-lbl{left:auto;right:100%;transform:translate(-3px,-50%)}',
    '.vtl-mk:hover .vtl-lb.vtl-lbhide,.vtl-mk.vtl-sel .vtl-lb.vtl-lbhide{display:block}',
    '.vtl-mk:hover{z-index:10000 !important}',
    '.vtl-rx{pointer-events:none}',
    /* ★★★ b98 (Stuart 11-28, Mac Safari: a MeshCore node's ROUTE card, scrolled, whose × did not close it) THE CARD IS A
     *  FRAME THAT DOES NOT SCROLL: its body scrolls inside it (.vtl-sc) and the × sits on the frame, outside the scroller.
     *  It used to be one scrolling box with the × made sticky inside it (mapChrome.ts) — drawn at the top, but a sticky
     *  element in a scrolled box is not reliably where the browser looks for a press (Safari); nothing scrolls under the ×
     *  now. A float the ×'s size at the top of the body (.vtl-xsp) keeps the first lines clear of it. */
    '.vtl-card{position:absolute;right:10px;top:10px;z-index:900;max-width:min(320px,calc(100% - 20px));max-height:calc(100% - 20px);',
    'display:flex;flex-direction:column;overflow:hidden;background:rgba(10,14,20,.94);color:#dfe7ef;border:1px solid #2c3a4a;border-radius:8px;',
    'font:12px/1.45 ui-monospace,Menlo,Consolas,monospace;box-shadow:0 6px 24px rgba(0,0,0,.5)}',
    '.vtl-card[hidden]{display:none}',
    '.vtl-card .vtl-sc{flex:0 1 auto;min-height:0;overflow:auto;overscroll-behavior:contain;padding:10px 12px 10px}',
    '.vtl-card .vtl-xsp{float:right;width:22px;height:18px}',
    '.vtl-card .vtl-x{position:absolute;right:4px;top:3px;z-index:2;background:rgba(10,14,20,.94);border:0;border-radius:6px;color:#9fb0c2;font-size:16px;cursor:pointer;padding:2px 6px}',
    '.vtl-card .vtl-x:hover,.vtl-card .vtl-x:focus-visible{color:#fff}',
    // ★ a marker is a button: a ring round it while it has the keyboard / gamepad / TV focus
    '.vtl-mk:focus{outline:none}',
    '.vtl-mk:focus-visible .vtl-ic,.vtl-mk.vtl-kf .vtl-ic{outline:2px solid #ffd34d;outline-offset:2px;border-radius:50%}',
    // ★ CLUSTERS: the gathered markers are hidden, the one standing for them carries the count
    '.vtl-mk.vtl-clhid{display:none !important}',
    '.vtl-mk.vtl-yhid{display:none !important}',
    '.vtl-mk.vtl-zhid{display:none !important}',
    '.vtl-mk .vtl-cl{position:absolute;right:-7px;top:-7px;min-width:15px;height:15px;padding:0 3px;box-sizing:border-box;border-radius:8px;',
    'background:#ffd34d;color:#111;font:700 10px/15px ui-monospace,Menlo,Consolas,monospace;text-align:center;pointer-events:none;',
    'box-shadow:0 0 0 1.5px #0b1420}',
    '.vtl-mk .vtl-cl[hidden]{display:none}',
  ].join('');

  function addStyle(doc) {
    if (doc.getElementById(STYLE_ID)) return;
    var st = doc.createElement('style'); st.id = STYLE_ID; st.textContent = CSS;
    (doc.head || doc.documentElement).appendChild(st);
  }
  function esc(v) {
    return String(v == null ? '' : v).replace(/[&<>"']/g, function (c) { return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]; });
  }
  var RX_HTML = '<svg width="18" height="18" viewBox="0 0 18 18"><path d="M9 2 L16 8 L14 8 L14 16 L4 16 L4 8 L2 8 Z" fill="#ffcf5a" stroke="#2a1d00" stroke-width="1.2"/></svg>';

  /** ★★★ 11-30 AN ITEM'S CARD, the frame alone: a box that does not scroll, its × on the frame, its body scrolling inside
   *  (.vtl-sc) — the b98 rule. create() makes its card with it; a host that draws its own markers (the amateur map's
   *  stations, mapChrome.ts itemCard) shows its items' cards in the SAME frame, styled and placed the same. Hidden until
   *  shown; presses inside never reach the map. */
  function makeCard(doc, cont, onClose) {
    addStyle(doc);
    var card = doc.createElement('div');
    card.className = 'vtl-card'; card.hidden = true;
    card.setAttribute('role', 'dialog');
    var sc = doc.createElement('div'); sc.className = 'vtl-sc';   // ★★★ b98 the part that scrolls (the × stays on the frame)
    var xsp = doc.createElement('div'); xsp.className = 'vtl-xsp'; xsp.setAttribute('aria-hidden', 'true');
    var body = doc.createElement('div');
    var x = doc.createElement('button');
    x.className = 'vtl-x'; x.type = 'button'; x.textContent = '×'; x.title = 'Close'; x.setAttribute('aria-label', 'Close');
    x.onclick = function () { onClose(); };
    sc.appendChild(xsp); sc.appendChild(body);
    card.appendChild(x); card.appendChild(sc);
    cont.appendChild(card);
    ['mousedown', 'touchstart', 'wheel', 'dblclick', 'click', 'pointerdown'].forEach(function (ev) {
      card.addEventListener(ev, function (e) { e.stopPropagation(); }, { passive: true });
    });
    return { el: card, sc: sc, body: body, x: x };
  }

  function create(map, L, opts) {
    opts = opts || {};
    var doc = (map.getContainer && map.getContainer().ownerDocument) || document;
    addStyle(doc);
    var cont = map.getContainer();
    var items = new Map();        // key → { mk, item, html, label, gone }
    var sel = null, trailLine = null, trailPts = null, trailKey = null;
    var rx = null, rxMk = null, fitted = false, destroyed = false;
    var labelZoom = opts.labelZoom || 11;

    // ── the card (makeCard: the same frame a host's own item card uses — mapChrome.ts itemCard) ──
    var cw = makeCard(doc, cont, function () { select(null, true); });
    var card = cw.el, sc = cw.sc, cardBody = cw.body, x = cw.x;

    // ── no glide while the map itself moves (markers would trail the map) ──
    var nogT = null;
    function nogOn() { clearTimeout(nogT); cont.classList.add('vtl-nog'); }
    function nogOff() { clearTimeout(nogT); nogT = setTimeout(function () { cont.classList.remove('vtl-nog'); }, 80); }
    function zoomed() { cont.classList.toggle('vtl-labels', map.getZoom() >= labelZoom); declutterSoon(); }
    /* ★★ LABEL DECLUTTER (2026-11-01, Stuart's screenshot: three names drawn over each other by the receiver). Labels are
     *  placed best first — the selected item, then opts.labelRank (the host's: repeaters, then the most recent) — and one
     *  that would overlap a placed label, or another item's icon, is hidden. Icons are never hidden. Run after every
     *  update, move and zoom (one pass a frame); ~500 items is a few ms. */
    var dcRaf = 0;
    function declutterSoon() {
      if (dcRaf || destroyed) return;
      var raf = (doc.defaultView && doc.defaultView.requestAnimationFrame) || function (f) { return setTimeout(f, 16); };
      dcRaf = raf(function () { dcRaf = 0; declutter(); });
    }
    function hit(a, b) { return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom; }
    /* ★★★ CITY NAMES ARE PLACED BEFORE ANY ITEM'S LABEL (beta98, Stuart 11-29 — the Pi 500's mesh map: "BS1 Repeater"
     *  written over "Bristol"). The basemap's names of tier 0-2 (capitals and cities over 100k: scripts/lib/place-labels.mjs
     *  CITY_TIER — a national capital, or a population band of 3 or less) seed the declutter as already-placed rects,
     *  so an item's label goes to its icon's other side, or gives up its name (never its icon), rather than cover the
     *  city. Towns and villages are not obstacles: the item is what the map is FOR, a suburb is context.
     *  GPU map: the place layers' symbols MapLibre placed (queryRenderedFeatures), boxed by their text size and the
     *  monospace advance (JetBrains Mono, 0.6 em), 0.8 em above the dot — the anchor the style gives a city first.
     *  Leaflet map: vibemap.js's own city labels (.mapLbl.major / .capital), measured. */
    var PLACE_LAYERS = ['places-a', 'places-b', 'places-c', 'places-d', 'places-a-top', 'places-b-top', 'places-c-top', 'places-d-top'];
    function cityRects() {
      var out = [], gl = map._gl, i;
      try {
        if (gl && gl.queryRenderedFeatures) {
          var ids = PLACE_LAYERS.filter(function (id) { return !!gl.getLayer(id); });
          if (!ids.length) return out;
          var box = gl.getContainer().getBoundingClientRect();
          var fs = gl.queryRenderedFeatures({ layers: ids });
          for (i = 0; i < fs.length; i++) {
            var f = fs[i], pr = f.properties || {};
            var band = pr.pr != null ? Number(pr.pr) : pr.rank != null ? Number(pr.rank) : 9;
            if (!(Number(pr.kind) === 1 || band <= 3)) continue;
            var c = f.geometry && f.geometry.coordinates;
            if (!c) continue;
            var pt = gl.project(c), lay = (f.layer && f.layer.layout) || {};
            var size = typeof lay['text-size'] === 'number' ? lay['text-size'] : 16;
            var name = String(pr.name || ''), w = name.length * size * 0.62 + 4, h = size * 1.2;
            var cx = box.left + pt.x, by = box.top + pt.y - size * 0.8;
            out.push({ left: cx - w / 2, right: cx + w / 2, top: by - h, bottom: by + 2 });
          }
          return out;
        }
        var els = cont.querySelectorAll('.mapLbl.major span, .mapLbl.capital span');
        for (i = 0; i < els.length; i++) { var r = els[i].getBoundingClientRect(); if (r.width) out.push(r); }
      } catch (e) { /* a map without the place layers */ }
      return out;
    }
    /* ★★ CLUSTERS (2026-11-01, the NAVTEX warnings: hundreds of them along one coast). Below clusterZoom, the items the
     *  host puts in a group gather on the screen: best first (the selected one, then opts.labelRank), each within
     *  CL_PX of one already standing joins it; the one standing shows the count, the others are hidden. Screen space, so
     *  zooming in splits them; one pass with the declutter, a frame after every update, move and zoom. */
    /* ★★ 12-12 opts.clusterPx: a gentler radius where a map asks for one (the ISM mesh map 22, the community map's — Stuart 12-12) */
    var CL_PX = opts.clusterPx || 30, clusterZoom = opts.clusterZoom || 8, clAlways = opts.clusterAlways || [];
    /* ★ A group in opts.clusterAlways (the met labels: wide pills) gathers at EVERY zoom, wherever two would overlap. */
    function clusterPass() {
      if (!opts.cluster) return;
      var zoomedOut = map.getZoom() < clusterZoom, can = !!map.latLngToContainerPoint;
      var arr = [];
      items.forEach(function (e, k) {
        e.clMembers = null;
        var g = !e.gone && opts.cluster(e.item);
        if (!g) { e.clHid = false; return; }
        arr.push({ k: k, e: e, g: g, rank: k === sel ? Infinity : (opts.labelRank ? Number(opts.labelRank(e.item)) || 0 : 0) });
      });
      arr.sort(function (a, b) { return b.rank - a.rank; });
      var heads = [], nHeads = 0;
      for (var i = 0; i < arr.length; i++) {
        var a = arr[i], joined = null, always = clAlways.indexOf(a.g) >= 0;
        if (can && (zoomedOut || always)) {
          var pt = map.latLngToContainerPoint([a.e.lat, a.e.lon]); a.pt = pt;
          for (var j = 0; j < heads.length; j++) {
            var h = heads[j];
            if (h.g !== a.g || !h.pt) continue;
            var nx = always ? ((h.e.w || 20) + (a.e.w || 20)) / 2 : CL_PX, ny = always ? ((h.e.h || 20) + (a.e.h || 20)) / 2 : CL_PX;
            if (Math.abs(h.pt.x - pt.x) < nx && Math.abs(h.pt.y - pt.y) < ny) { joined = h; break; }
          }
          if (joined && a.rank === Infinity) joined = null;   // ★ the selected one always stands
        }
        if (joined) { a.e.clHid = true; (joined.e.clMembers = joined.e.clMembers || []).push(a.k); }
        else { a.e.clHid = false; heads.push(a); }
      }
      items.forEach(function (e, k) {
        var el = elOf(e.mk);
        if (!el) return;
        el.classList.toggle('vtl-clhid', !!e.clHid);
        el.tabIndex = e.clHid ? -1 : 0;
        var b = el.querySelector('.vtl-cl');
        if (b) { var n = e.clMembers ? e.clMembers.length + 1 : 0; b.hidden = !n; b.textContent = n ? String(n) : ''; if (n) nHeads++; }
        decorate(k);
      });
      cont.setAttribute('data-vtl-clusters', String(nHeads));
    }
    /* ★★ YIELDING GROUPS (2026-11-01, the NAVTEX map with all three layers on: the weather pills sat over station names and
     *  warning numbers). The priority is the selected item, then the host's labelRank (stations over warnings), and an
     *  item in opts.yieldGroups (the weather labels) LAST: its icon is no obstacle to anyone's name, and it is hidden
     *  wherever it would cover a higher item's icon or a name already placed — the selected one always stands. */
    var yieldG = opts.yieldGroups || [];
    function yields(e) { return !!((e.item && e.item._y) || (yieldG.length && opts.cluster && yieldG.indexOf(opts.cluster(e.item)) >= 0)); }
    function declutter() {
      if (destroyed) return;
      clusterPass();
      var on = cont.classList.contains('vtl-labels');
      var arr = [], icons = [], yl = [], z = map.getZoom();
      items.forEach(function (e, k) {
        if (e.gone || e.clHid) return;
        var el = elOf(e.mk);
        if (!el) return;
        // ★ V12 2026-11-02 an icon with a minimum zoom (a sea area's name) is no obstacle while it is hidden
        var zh = !!(e.item && e.item._mz && z < e.item._mz && k !== sel);
        el.classList.toggle('vtl-zhid', zh);
        if (zh) { el.tabIndex = -1; return; }
        var lb = el.querySelector('.vtl-lb'), ic = el.querySelector('.vtl-ic');
        if (lb) { lb.classList.remove('vtl-lbhide'); lb.classList.remove('vtl-lbl'); }
        if (yields(e)) { el.classList.remove('vtl-yhid'); if (ic) yl.push({ k: k, el: el, ic: ic, rank: k === sel ? Infinity : (opts.labelRank ? Number(opts.labelRank(e.item)) || 0 : 0) }); return; }
        if (ic) icons.push({ k: k, ic: ic, r: null });
        if (lb && on) arr.push({ k: k, lb: lb, el: el, rank: k === sel ? Infinity : (opts.labelRank ? Number(opts.labelRank(e.item)) || 0 : 0) });
      });
      /* ★★ 12-16 READ, THEN WRITE (Stuart: the AUTO flight "a bit jerky … like it wasnt able to load in time"): every rect is
       *  read here, after all the class changes above and before any below — ONE layout a pass. The loop used to read a
       *  rect between writes (a label moved left, then measured again; a yielding icon hidden, the next measured): a
       *  forced layout per label, 50–70 ms at each SNAP flight's landing on the AIR & SEA map (profiled, 863 of the
       *  samples in getBoundingClientRect). A label moved LEFT is now placed by arithmetic: the mirror across its marker. */
      for (var ii = 0; ii < icons.length; ii++) icons[ii].r = icons[ii].ic.getBoundingClientRect();
      if (rxMk) { var re = elOf(rxMk); if (re) icons.push({ k: '', r: re.getBoundingClientRect() }); }
      for (var yi = 0; yi < yl.length; yi++) yl[yi].r = yl[yi].ic.getBoundingClientRect();
      for (var ai = 0; ai < arr.length; ai++) { arr[ai].r = arr[ai].lb.getBoundingClientRect(); arr[ai].mr = arr[ai].el.getBoundingClientRect(); }
      var yieldPass = function (placedNames) {
        yl.sort(function (a, b) { return b.rank - a.rank; });
        var kept = [], nHid = 0;
        for (var i = 0; i < yl.length; i++) {
          var y = yl[i], r = y.r, bad = false;
          if (r.width && y.rank !== Infinity) {
            for (var m = 0; !bad && m < icons.length; m++) if (hit(r, icons[m].r)) bad = true;
            for (var n = 0; !bad && n < placedNames.length; n++) if (hit(r, placedNames[n])) bad = true;
            for (var q = 0; !bad && q < kept.length; q++) if (hit(r, kept[q])) bad = true;
          }
          y.el.classList.toggle('vtl-yhid', bad);
          y.el.tabIndex = bad ? -1 : 0;
          if (bad) nHid++; else kept.push(r);
        }
        cont.setAttribute('data-vtl-yielded', String(nHid));
      };
      var cities = cityRects();
      if (!on) { yieldPass(cities); return; }
      arr.sort(function (a, b) { return b.rank - a.rank; });
      var placed = cities.slice();
      var clash = function (a, r) {
        for (var j = 0; j < placed.length; j++) if (hit(r, placed[j])) return true;
        for (var m = 0; m < icons.length; m++) if (icons[m].k !== a.k && hit(r, icons[m].r)) return true;
        return false;
      };
      for (var i = 0; i < arr.length; i++) {
        var a = arr[i], r = a.r;
        if (!r.width) continue;
        if (clash(a, r)) {   // ★ right of the icon is taken: try its left, then give up the name (never the icon)
          // ★ the CSS's left placement (.vtl-lbl: right:100%, 3 px clear) = the right one mirrored across the marker
          var gap = r.left - a.mr.right, l2 = a.mr.left - gap - r.width;
          var r2 = { left: l2, right: l2 + r.width, top: r.top, bottom: r.bottom, width: r.width, height: r.height };
          if (!clash(a, r2) || a.rank === Infinity) { a.lb.classList.add('vtl-lbl'); placed.push(r2); continue; }
          a.lb.classList.add('vtl-lbhide');
          continue;
        }
        placed.push(r);
      }
      yieldPass(placed);
    }
    map.on('moveend', declutterSoon);
    // ★ beta98 MapLibre places its names a moment after the camera stops: place the items' labels again once it has
    /* ★★ b100 (Stuart 11-29, Safari: 1,350 wake-ups a second on the AIR & SEA map) — but MapLibre fires 'idle' after
     *  EVERY lone frame, and the GPU aircraft layer draws up to 30 of those a second with the camera still: the whole
     *  declutter (a getBoundingClientRect per label between class changes, ~40 forced layouts a pass with the NAVTEX
     *  items) ran on each one, and its own rAF made a second frame. Now only the idle AFTER something that can move a
     *  name — the camera, a resize, the style, the basemap's tiles (not our GeoJSON's setData) — re-places them. */
    var idleDirty = true;
    function idleWant(e) {
      if (e && e.type === 'sourcedata') { var gs = null; try { gs = e.sourceId && map._gl.getSource(e.sourceId); } catch (err) { gs = null; } if (gs && gs.type === 'geojson') return; }
      idleDirty = true;
    }
    function onIdle() { if (!idleDirty) return; idleDirty = false; declutterSoon(); }
    var IDLE_WANT = ['move', 'resize', 'styledata', 'sourcedata'];
    try { if (map._gl) { map._gl.on('idle', onIdle); IDLE_WANT.forEach(function (n) { map._gl.on(n, idleWant); }); } } catch (e) { /* not the GPU map */ }
    // ★ beta96 the map's box changed size (the AIR & SEA map's top bar grows and shrinks with its chips): place again
    try { map.on('resize', declutterSoon); } catch (e) { /* a map without the event */ }
    map.on('movestart', nogOn); map.on('zoomstart', nogOn);
    map.on('moveend', nogOff); map.on('zoomend', nogOff);
    map.on('zoomend', zoomed);
    map.on('zoomend', function () { syncShapes(); });
    zoomed();

    function iconFor(it, selected) {
      var ic = opts.icon ? opts.icon(it) : { html: '', w: 20, h: 20 };
      var lb = opts.label ? opts.label(it) : '';
      var html = '<div class="vtl-ic">' + (ic.html || '') + '</div>' + (lb ? '<div class="vtl-lb">' + esc(lb) + '</div>' : '')
        + (opts.cluster && opts.cluster(it) ? '<div class="vtl-cl" hidden></div>' : '');
      return { html: html, w: ic.w || 20, h: ic.h || 20, sig: html + '|' + (selected ? 1 : 0) };
    }
    function divIcon(ic, extra) {
      return L.divIcon({ className: 'vtl-mk' + (extra || ''), html: ic.html, iconSize: [ic.w, ic.h], iconAnchor: [ic.w / 2, ic.h / 2] });
    }
    function elOf(mk) { return mk.getElement ? mk.getElement() : mk._icon; }
    function setCls(mk, cls, on) { var el = elOf(mk); if (el) el.classList.toggle(cls, !!on); }

    /* ★★ ARCS (the NAVTEX stations map, 2026-11-01): a faint great-circle line from the receiver to each item the host
     *  asks for — the DX map's look; a transatlantic catch spans the ocean as it should. 48 segments; under the markers. */
    var arcs = new Map();
    function gc(a, b) {
      var r = Math.PI / 180, p1 = a[0] * r, l1 = a[1] * r, p2 = b[0] * r, l2 = b[1] * r;
      var d = 2 * Math.asin(Math.sqrt(Math.pow(Math.sin((p2 - p1) / 2), 2) + Math.cos(p1) * Math.cos(p2) * Math.pow(Math.sin((l2 - l1) / 2), 2)));
      if (!(d > 1e-6)) return [a, b];
      var pts = [], prevLon = null;
      for (var i = 0; i <= 48; i++) {
        var f = i / 48, A = Math.sin((1 - f) * d) / Math.sin(d), B = Math.sin(f * d) / Math.sin(d);
        var x = A * Math.cos(p1) * Math.cos(l1) + B * Math.cos(p2) * Math.cos(l2);
        var y = A * Math.cos(p1) * Math.sin(l1) + B * Math.cos(p2) * Math.sin(l2);
        var z = A * Math.sin(p1) + B * Math.sin(p2);
        var lon = Math.atan2(y, x) / r;
        if (prevLon != null) { while (lon - prevLon > 180) lon -= 360; while (lon - prevLon < -180) lon += 360; }   // ★ no jump at ±180
        prevLon = lon;
        pts.push([Math.atan2(z, Math.sqrt(x * x + y * y)) / r, lon]);
      }
      return pts;
    }
    function syncArcs() {
      if (!opts.arc) return;
      var want = new Set();
      if (rx) items.forEach(function (e, k) {
        if (e.gone || !opts.arc(e.item)) return;
        want.add(k);
        var sig = e.lat + ',' + e.lon + '|' + rx.lat + ',' + rx.lon;
        var a = arcs.get(k);
        if (a && a.sig === sig) return;
        if (a) try { a.line.remove(); } catch (err) { /* gone */ }
        var line = (L.polyline || L.polygon)(gc([rx.lat, rx.lon], [e.lat, e.lon]), { color: '#9fd8ff', weight: 1.2, opacity: 0.35, fill: false, interactive: false });
        line.addTo(map);
        arcs.set(k, { line: line, sig: sig });
      });
      arcs.forEach(function (a, k) { if (!want.has(k)) { try { a.line.remove(); } catch (err) { /* gone */ } arcs.delete(k); } });
      cont.setAttribute('data-vtl-arcs', String(arcs.size));   // ★ for tests (a canvas renderer draws them out of the DOM)
    }
    /* ★★ A MARKER IS A BUTTON (2026-11-01: keyboard, gamepad and TV focus): in the tab order, its words for a screen
     *  reader, Enter or Space chooses it — a gathered marker zooms in to its members, any other opens its card and moves
     *  the focus into it (the card's × gives it back). Re-applied after every setIcon (Leaflet rewrites the class). */
    function decorate(k) {
      var e = items.get(k); if (!e) return;
      var el = elOf(e.mk); if (!el) return;
      if (el.getAttribute('role') !== 'button') el.setAttribute('role', 'button');
      if (!e.clHid && el.tabIndex !== 0) el.tabIndex = 0;
      var words = opts.aria ? String(opts.aria(e.item) || '') : (opts.label ? opts.label(e.item) : '');
      if (e.clMembers && e.clMembers.length) words = (e.clMembers.length + 1) + ' here, gathered. ' + words.replace(/ Press Enter[^.]*\.$/, '') + ' Press Enter to zoom in.';
      if (el.getAttribute('aria-label') !== words) el.setAttribute('aria-label', words);
      if (!el._vtlKey) {
        el._vtlKey = true;
        el.addEventListener('keydown', function (ev) {
          if (ev.key !== 'Enter' && ev.key !== ' ') return;
          ev.preventDefault(); ev.stopPropagation();
          activate(el._vtlK, true);
        });
      }
      el._vtlK = k;
    }
    /* ★★ beta96 THE CLICK ORDER (Stuart's community-map bug: an aircraft over a NAVTEX area opened the AREA's card):
     *  receiver → points (aircraft, ships, stations) → lines → areas. opts.yieldClick(item, ev) — the host asks the other
     *  layers for a point under the press; true = it took it, and this item's card is not opened. */
    function yielded(key, ev) {
      if (!opts.yieldClick || !ev) return false;
      var e = items.get(key);
      try { return !!(e && opts.yieldClick(e.item, ev)); } catch (err) { console.error('[tracklayer] yieldClick', err); return false; }
    }
    function activate(k, byKey) {
      var e = items.get(k); if (!e) return;
      var always = opts.cluster && clAlways.indexOf(opts.cluster(e.item)) >= 0;
      if (e.clMembers && e.clMembers.length && (map.getZoom() < clusterZoom || always) && map.getZoom() < 13) {
        var pts = [[e.lat, e.lon]];
        e.clMembers.forEach(function (m) { var o = items.get(m); if (o) pts.push([o.lat, o.lon]); });
        try { map.fitBounds(L.latLngBounds(pts), { padding: [90, 90], maxZoom: always ? Math.min(13, map.getZoom() + 2.5) : clusterZoom }); } catch (err) { console.error('[tracklayer] cluster zoom', err); }
        return;
      }
      select(k, true);
      if (byKey) { lastFocus = elOf(e.mk); setTimeout(function () { try { x.focus(); } catch (err) { /* gone */ } }, 30); }
    }
    var lastFocus = null;
    /* ★★ SHAPES (the NAVTEX warnings): an AREA as a faint filled outline, a ROUTE as a line, separate POINTS as dots —
     *  under the markers, not clickable (the marker is). Faded ones dashed and grey. */
    var shapes = new Map();
    function syncShapes() {
      if (!opts.shape) return;
      var want = new Set(), z = map.getZoom();
      items.forEach(function (e, k) {
        if (e.gone) return;
        var sh = opts.shape(e.item);
        if (!sh || ((!sh.pts || sh.pts.length < 2) && !(sh.rings && sh.rings.length))) return;
        if (sh.minZoom && z < sh.minZoom && k !== sel) return;   // ★ a coastal zone's outline only close in
        want.add(k);
        var sig = (sh.sig ? sh.sig + '|' + sh.colour + '|' + sh.weight + '|' + sh.fillOpacity + '|' + !!sh.faded : JSON.stringify(sh)) + (k === sel ? '|s' : '');
        var cur = shapes.get(k);
        if (cur && cur.sig === sig) return;
        if (cur) cur.layers.forEach(function (l) { try { l.remove(); } catch (err) { /* gone */ } });
        var st = { color: sh.colour || '#ffd34d', weight: k === sel ? 2.6 : (sh.weight || 1.6), opacity: sh.faded ? 0.45 : (sh.opacity || 0.9), interactive: false };
        if (sh.faded) st.dashArray = '4 4';
        var made = [];
        var fo = sh.fillOpacity != null ? sh.fillOpacity : sh.faded ? 0.05 : 0.14;
        if (sh.kind === 'area' && sh.rings) sh.rings.forEach(function (r) { made.push(L.polygon(r, Object.assign({ fill: fo > 0, fillColor: st.color, fillOpacity: fo }, st))); });
        else if (sh.kind === 'area') made.push(L.polygon(sh.pts, Object.assign({ fill: true, fillColor: st.color, fillOpacity: fo }, st)));
        else if (sh.kind === 'route') made.push((L.polyline || L.polygon)(sh.pts, Object.assign({ fill: false }, st)));
        else if (L.circleMarker) sh.pts.forEach(function (p) { made.push(L.circleMarker(p, { radius: 3, color: st.color, weight: 1, opacity: st.opacity, fillColor: st.color, fillOpacity: sh.faded ? 0.3 : 0.8, interactive: false })); });
        made.forEach(function (l) { l.addTo(map); });
        shapes.set(k, { sig: sig, layers: made });
      });
      shapes.forEach(function (v, k) { if (!want.has(k)) { v.layers.forEach(function (l) { try { l.remove(); } catch (err) { /* gone */ } }); shapes.delete(k); } });
      // ★ the chart's shapes (_nofit: the sea areas) counted apart from what was heard
      var nChart = 0;
      shapes.forEach(function (v, k) { var e = items.get(k); if (e && e.item && e.item._nofit) nChart++; });
      cont.setAttribute('data-vtl-shapes', String(shapes.size - nChart));
      cont.setAttribute('data-vtl-chart', String(nChart));
    }
    /* ★★ beta95 IN VIEW ONLY (_vb — the sea areas worldwide, Stuart 11-25: "worldwide shipping areas are fantastic… only seen
     *  the uk ones"). An item with a box is made only while the box meets the view padded by a quarter each way (the
     *  selected one always stays); after a move the last list is gone through again, so areas come and go as you pan. */
    var lastList = null, vbAny = false, vbTimer = 0;
    function viewBox() {
      try {
        var b = map.getBounds(), s0 = b.getSouth(), n0 = b.getNorth(), w0 = b.getWest(), e0 = b.getEast();
        if (!(isFinite(s0) && isFinite(n0) && isFinite(w0) && isFinite(e0))) return null;
        var ph = (n0 - s0) * 0.25, pw = (e0 - w0) * 0.25;
        return [s0 - ph, w0 - pw, n0 + ph, e0 + pw];
      } catch (err) { return null; }
    }
    function boxInView(v, vb) {
      if (!vb || !v || v.length !== 4) return true;
      if (vb[0] > v[2] || vb[2] < v[0]) return false;
      if (vb[3] - vb[1] >= 360) return true;
      for (var sh = -360; sh <= 360; sh += 360) if (vb[1] + sh <= v[3] && vb[3] + sh >= v[1]) return true;   // ★ across ±180°
      return false;
    }
    function vbSoon() {
      if (!vbAny || destroyed) return;
      if (vbTimer) clearTimeout(vbTimer);
      vbTimer = setTimeout(function () { vbTimer = 0; if (!destroyed && lastList) update(lastList); }, 150);
    }
    map.on('moveend', vbSoon);
    map.on('move', placeSoon); map.on('zoomend', placeSoon);   // ★★ 12-14 the anchored card follows its item
    function update(list) {
      if (destroyed) return;
      var seen = new Set();
      lastList = list; vbAny = false;
      var vb = viewBox();
      for (var i = 0; i < list.length; i++) {
        var it = list[i];
        if (!it || it.key == null || !(isFinite(it.lat) && isFinite(it.lon))) continue;
        var k = String(it.key);
        if (it._vb) { vbAny = true; if (k !== sel && !boxInView(it._vb, vb)) continue; }   // ★ beta95 off screen: not made
        seen.add(k);
        var e = items.get(k);
        var ic = iconFor(it, k === sel);
        if (!e) {
          var mk = L.marker([it.lat, it.lon], { icon: divIcon(ic, ' vtl-new' + (k === sel ? ' vtl-sel' : '')), keyboard: false, riseOnHover: true });
          // ★★ beta96 THE CLICK ORDER: an area-class item (opts.yieldClick says) gives the press to a point under it first
          (function (key) { mk.on ? mk.on('click', function (e) { if (yielded(key, e && e.originalEvent)) return; activate(key, false); }) : null; })(k);
          mk.addTo(map);
          // compat markers have no .on — bind on the element
          (function (key, m) {
            var el = elOf(m);
            if (el && !m.on) el.addEventListener('click', function (ev) { ev.stopPropagation(); if (yielded(key, ev)) return; activate(key, false); });
            // ★ fade in on the next frame (a marker placed at opacity 0, then shown)
            setTimeout(function () { var el2 = elOf(m); if (el2) el2.classList.remove('vtl-new'); }, 30);
          })(k, mk);
          items.set(k, { mk: mk, item: it, sig: ic.sig, lat: it.lat, lon: it.lon, heard: opts.heard ? opts.heard(it) : 0, w: ic.w, h: ic.h });
          decorate(k);
          // ★ LIVE: an item that arrives after the map was first drawn pulses (the first batch does not — it is history)
          if (fitted && !it._nofit) pulse(k);
        } else {
          if (e.gone) { e.gone = false; setCls(e.mk, 'vtl-gone', false); }
          if (e.lat !== it.lat || e.lon !== it.lon) { e.mk.setLatLng([it.lat, it.lon]); e.lat = it.lat; e.lon = it.lon; }
          if (e.sig !== ic.sig) {
            e.mk.setIcon(divIcon(ic, k === sel ? ' vtl-sel' : ''));
            e.sig = ic.sig;
            decorate(k);
          }
          e.item = it; e.w = ic.w; e.h = ic.h;
          if (opts.heard) { var h = opts.heard(it); if (h > e.heard) { e.heard = h; pulse(k); } else e.heard = h; }
        }
        if (k === sel) {
          if (trailPts && trailKey === k) {
            var last = trailPts[trailPts.length - 1];
            if (!last || last[0] !== it.lat || last[1] !== it.lon) { trailPts.push([it.lat, it.lon]); drawTrail(); }
          }
        }
      }
      items.forEach(function (e, k) {
        if (seen.has(k) || e.gone) return;
        e.gone = true;
        setCls(e.mk, 'vtl-gone', true);
        setTimeout(function () { var cur = items.get(k); if (cur && cur.gone) { cur.mk.remove(); items.delete(k); if (sel === k) select(null, true); } }, FADE_OUT_MS + 50);
      });
      if (sel) renderCard();
      /* ★★ V12 2026-11-04 THE FIRST VIEW FITS WHAT WAS HEARD (Stuart: "the maritime map starts zoomed in on the server
       *  location when it should default to FIT"). The sea areas (_nofit) arrive first, and counting them as items fitted
       *  the receiver alone: one point, setView(…, 10) — the server's doorstep. Now the first fit waits for a heard item. */
      /* ★★ beta92 a host that runs the shared AUTO FIT (src/utils/mapAutoFit.ts — the ADS-B map's glide) passes
       *  firstFit:false: the first framing is the auto fit's, not this immediate one. */
      if (!fitted && heardCount() > 0) { fitted = true; if (opts.firstFit !== false) fit(); }
      syncArcs();
      syncShapes();
      syncAllTrails();
      declutterSoon();
    }

    /* ★★ b101 EVERY ITEM'S TRACK AT ONCE (opts.allTrails — Stuart 12-01, the sondes: "can we put trails on all of them, as
     *  unlike aircraft the map shouldn't get too busy with them"). The host returns [{key, pts: [[lat, lon], …], cols:
     *  [css colour per SEGMENT] | colour: css}], or [] to show none (its own toggle). Thin lines on a dark casing (so a pale
     *  colour still reads on a light map); the SELECTED item's drawn thicker and on top, in the same colours — and its
     *  dashed single trail (opts.trail) is not drawn beside it. Consecutive segments of one colour are one line, so a
     *  track costs a line per colour band, not per point. Redrawn only when a track, its colours or the selection change. */
    var allLines = [], allSig = '', allKeys = new Set();
    function clearAll() { allLines.forEach(function (l) { try { l.remove(); } catch (err) { /* gone with the map */ } }); allLines = []; }
    function syncAllTrails() {
      if (!opts.allTrails || destroyed) return;
      var list;
      try { list = opts.allTrails() || []; } catch (err) { console.error('[tracklayer] allTrails', err); list = []; }
      list = list.filter(function (t) { return t && t.key != null && Array.isArray(t.pts) && t.pts.length >= 2; });
      var sig = String(sel) + '|' + list.map(function (t) {
        var l = t.pts[t.pts.length - 1];
        return t.key + ':' + t.pts.length + ':' + l[0] + ',' + l[1] + ':' + (t.cols ? t.cols[t.cols.length - 1] + t.cols.length : t.colour || '');
      }).join(';');
      if (sig === allSig) return;
      allSig = sig;
      clearAll();
      allKeys = new Set(list.map(function (t) { return String(t.key); }));
      var line = L.polyline || L.polygon;
      // the selected one last: drawn on top
      list.sort(function (a, b) { return (String(a.key) === sel ? 1 : 0) - (String(b.key) === sel ? 1 : 0); });
      list.forEach(function (t) {
        var me = String(t.key) === sel, w = me ? 4.5 : 2;
        var pts = t.pts.filter(function (p) { return p && isFinite(p[0]) && isFinite(p[1]); }).map(function (p) { return [p[0], p[1]]; });
        if (pts.length < 2) return;
        var casing = line(pts, { color: '#000', weight: w + 2, opacity: me ? 0.6 : 0.35, fill: false, interactive: false, lineCap: 'round', lineJoin: 'round' });
        casing.addTo(map); allLines.push(casing);
        var i = 0;
        while (i < pts.length - 1) {
          var c = (t.cols && t.cols[i]) || t.colour || '#ffd34d', j = i;
          while (j + 1 < pts.length - 1 && ((t.cols && t.cols[j + 1]) || t.colour || '#ffd34d') === c) j++;
          var seg = line(pts.slice(i, j + 2), { color: c, weight: w, opacity: me ? 1 : 0.85, fill: false, interactive: false, lineCap: 'round', lineJoin: 'round' });
          seg.addTo(map); allLines.push(seg);
          i = j + 1;
        }
      });
      drawTrail();
    }
    function drawTrail() {
      if (!trailPts || trailPts.length < 2 || allKeys.has(String(trailKey))) { if (trailLine) { trailLine.remove(); trailLine = null; } return; }
      if (!trailLine) {
        trailLine = (L.polyline || L.polygon)(trailPts, { color: '#ffd34d', weight: 2.5, opacity: 0.85, fill: false, dashArray: '6 4' });
        trailLine.addTo(map);
      } else trailLine.setLatLngs(trailPts);
    }
    /* ★ The card is replaced only when the host's HTML for it CHANGES (not when what the host filled into it — a fetched
     *  text, a translation — makes the DOM differ from it); then onCard lets the host fill it again. */
    var cardHtml = '', cardKey = null;
    function renderCard() {
      var e = sel ? items.get(sel) : null;
      if (!e || !opts.card) { card.hidden = true; cardHtml = ''; cardKey = null; return; }
      var h = opts.card(e.item);
      var fresh = cardKey !== sel;   // ★ another item's card (or one opened again) starts at its top
      if (h !== cardHtml || cardKey !== sel) {
        cardBody.innerHTML = h; cardHtml = h; cardKey = sel;
        card.setAttribute('aria-label', opts.aria ? String(opts.aria(e.item) || '') : (opts.label ? opts.label(e.item) : ''));
        if (opts.onCard) { try { opts.onCard(sel, cardBody); } catch (err) { console.error('[tracklayer] onCard', err); } }
      }
      card.hidden = false;
      if (fresh) sc.scrollTop = 0;   // (after it is shown: a hidden box keeps no scroll to set)
      placeCard();
    }
    /* ★★ 12-14 ON A WIDE MAP THE CARD OPENS BESIDE WHAT WAS TAPPED (Stuart, iPad / Mac: "the cards are not popping up near
     *  to where you clicked … they appear in random places"). The corner suits a phone — everything is near it — but on a
     *  big window it can be a screen away. Wide (≥ 700 × 500): beside the item, to its right (its left where there is no
     *  room), never above the corner's own top or past its right edge (the chip-free area the host gives the corner card),
     *  following the item as the map moves. Narrow: the corner, as before. Through the host's --trk-vtl-t / -r too
     *  (mapChrome.ts sets them !important on the map); set on the card itself, they win for this card alone. */
    function placeCard() {
      if (destroyed || card.hidden) return;
      var e = sel ? items.get(sel) : null;
      card.style.removeProperty('--trk-vtl-t'); card.style.removeProperty('--trk-vtl-r'); card.style.top = ''; card.style.right = '';
      var W = cont.clientWidth, H = cont.clientHeight;
      if (!e || W < 700 || H < 500 || !map.latLngToContainerPoint || !e.mk || !e.mk.getLatLng) return;
      var ll = e.mk.getLatLng(); if (!ll) return;
      var pt = map.latLngToContainerPoint(ll);
      var cr = card.getBoundingClientRect(), kr = cont.getBoundingClientRect();
      var top0 = cr.top - kr.top, right0 = kr.right - cr.right, cw = cr.width, ch = cr.height;
      var hi = W - right0 - cw, x = pt.x + 22;
      if (x > hi) x = pt.x - 22 - cw;
      x = Math.max(60, Math.min(hi, x));
      var y = Math.max(top0, Math.min(H - ch - 10, pt.y - 28));
      var r = Math.round(W - x - cw); y = Math.round(y);
      card.style.setProperty('--trk-vtl-t', y + 'px'); card.style.setProperty('--trk-vtl-r', r + 'px');
      card.style.top = y + 'px'; card.style.right = r + 'px';
    }
    var placeRaf = 0;
    function placeSoon() { if (!placeRaf && !card.hidden) placeRaf = requestAnimationFrame(function () { placeRaf = 0; placeCard(); }); }
    function select(key, fromMap) {
      if (destroyed) return;
      if (sel === key) { if (key) renderCard(); return; }
      if (sel && items.get(sel)) { var p = items.get(sel); var ic0 = iconFor(p.item, false); p.mk.setIcon(divIcon(ic0, '')); p.sig = ic0.sig; decorate(sel); }
      var was = sel;
      sel = key;
      if (trailLine) { trailLine.remove(); trailLine = null; }
      trailPts = null; trailKey = null;
      if (key && items.get(key)) {
        var q = items.get(key); var ic1 = iconFor(q.item, true); q.mk.setIcon(divIcon(ic1, ' vtl-sel')); q.sig = ic1.sig; decorate(key);
        renderCard();
        if (opts.trail) {
          var want = key;
          try {
            opts.trail(key, function (pts) {
              if (destroyed || sel !== want) return;
              trailKey = want;
              trailPts = Array.isArray(pts) ? pts.filter(function (p) { return p && isFinite(p[0]) && isFinite(p[1]); }).map(function (p) { return [p[0], p[1]]; }) : [];
              var cur = items.get(want);
              if (cur) { var l2 = trailPts[trailPts.length - 1]; if (!l2 || l2[0] !== cur.lat || l2[1] !== cur.lon) trailPts.push([cur.lat, cur.lon]); }
              drawTrail();
            });
          } catch (err) { console.error('[tracklayer] trail', err); }
        }
      } else {
        card.hidden = true; cardHtml = ''; cardKey = null;
        // ★ the card closed: the focus goes back to the marker it came from (keyboard / gamepad / TV)
        if (was && lastFocus && card.contains(doc.activeElement || null)) { try { lastFocus.focus(); } catch (err) { /* gone */ } }
        else if (was && lastFocus && (doc.activeElement === x || doc.activeElement === doc.body)) { try { lastFocus.focus(); } catch (err) { /* gone */ } }
      }
      syncShapes();
      syncAllTrails();   // ★ b101 the selected track thicker, on top
      declutterSoon();
      if (fromMap && opts.onSelect) { try { opts.onSelect(key); } catch (err) { console.error('[tracklayer] onSelect', err); } }
    }
    function pulse(key) {
      var e = items.get(String(key));
      if (!e) return;
      e.pulseAt = Date.now();
      setTimeout(function () { var cur = items.get(String(key)); if (cur) setCls(cur.mk, 'vtl-pulse', true); }, 40);
      clearTimeout(e.pulseT);
      e.pulseT = setTimeout(function () { var cur = items.get(String(key)); if (cur) setCls(cur.mk, 'vtl-pulse', false); }, 3600);
    }
    function focus(key) {
      var e = items.get(String(key));
      if (!e) return false;
      select(String(key), false);
      var z = Math.max(map.getZoom(), opts.focusZoom || 10);
      map.flyTo([e.lat, e.lon], z, { duration: 0.9 });
      pulse(key);
      return true;
    }
    /** ★★★ 12-15 SNAP's arrival (src/mapkit/mapSnap.ts): the same three rings a newly heard item gets — not again while
     *  they are still running from its arrival (no double pulse). */
    function ring(key) {
      var e = items.get(String(key));
      if (!e || (e.pulseAt && Date.now() - e.pulseAt < 3600)) return false;
      pulse(key);
      return true;
    }
    function heardCount() { var n = 0; items.forEach(function (e) { if (!e.gone && !(e.item && e.item._nofit)) n++; }); return n; }
    function fit() {
      var pts = [];
      // ★ V12 2026-11-02 an item marked _nofit (a sea area: the chart, not something heard) never widens the first view
      items.forEach(function (e) { if (!e.gone && !(e.item && e.item._nofit)) pts.push([e.lat, e.lon]); });
      if (rx) pts.push([rx.lat, rx.lon]);
      if (!pts.length) return;
      // ★ The receiver alone (nothing heard yet) is not a view to zoom into — the map stays as it opened.
      if (pts.length === 1) { if (!rx || heardCount() > 0) map.setView(pts[0], 10); return; }
      try { map.fitBounds(L.latLngBounds(pts), { padding: [40, 40], maxZoom: 12 }); } catch (err) { console.error('[tracklayer] fit', err); }
    }
    /** ★ beta92 what the shared AUTO FIT frames: every item heard and still on the map, not the chart (_nofit). */
    function points() { var pts = []; items.forEach(function (e) { if (!e.gone && !(e.item && e.item._nofit)) pts.push([e.lat, e.lon]); }); return pts; }
    function setReceiver(lat, lon) {
      if (!(isFinite(lat) && isFinite(lon))) return;
      rx = { lat: lat, lon: lon };
      if (rxMk) rxMk.setLatLng([lat, lon]);
      else {
        rxMk = L.marker([lat, lon], { icon: L.divIcon({ className: 'vtl-rx', html: RX_HTML, iconSize: [18, 18], iconAnchor: [9, 9] }), interactive: false, keyboard: false });
        rxMk.addTo(map);
      }
      syncArcs();
    }
    if (opts.receiver) setReceiver(opts.receiver.lat, opts.receiver.lon);

    function destroy() {
      destroyed = true;
      items.forEach(function (e) { try { e.mk.remove(); } catch (err) { /* gone with the map */ } });
      arcs.forEach(function (a) { try { a.line.remove(); } catch (err) { /* gone with the map */ } });
      arcs.clear();
      shapes.forEach(function (v) { v.layers.forEach(function (l) { try { l.remove(); } catch (err) { /* gone with the map */ } }); });
      shapes.clear();
      items.clear();
      if (trailLine) try { trailLine.remove(); } catch (err) { /* gone with the map */ }
      clearAll();
      if (rxMk) try { rxMk.remove(); } catch (err) { /* gone with the map */ }
      try { map.off('movestart', nogOn); map.off('zoomstart', nogOn); map.off('moveend', nogOff); map.off('zoomend', nogOff); map.off('zoomend', zoomed); map.off('move', placeSoon); map.off('zoomend', placeSoon); map.off('moveend', declutterSoon); map.off('moveend', vbSoon); if (map._gl) { map._gl.off('idle', onIdle); IDLE_WANT.forEach(function (n) { map._gl.off(n, idleWant); }); } } catch (err) { /* gone */ }
      if (vbTimer) { clearTimeout(vbTimer); vbTimer = 0; }
      lastList = null;
      if (card.parentNode) card.parentNode.removeChild(card);
    }
    return { update: update, select: function (k) { select(k == null ? null : String(k), false); }, focus: focus, fit: fit, points: points, receiver: function () { return rx; },
             ring: ring,   // ★★★ 12-15 SNAP's arrival rings
             viewBox: viewBox,   // ★ beta95 [s, w, n, e] the padded view the _vb items are judged against (null = unknown)
             setReceiver: setReceiver, destroy: destroy, selected: function () { return sel; },
             refreshCard: function () { cardHtml = ''; renderCard(); }, cardEl: function () { return cardBody; } };
  }

  global.VibeTrackLayer = { create: create, makeCard: makeCard, esc: esc };
})(typeof window !== 'undefined' ? window : globalThis);
