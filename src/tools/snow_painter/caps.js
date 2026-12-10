"use strict";
// The snow cap editor (HB-0905), built on the grass painter's paint workspace (src/tools/grass_painter/app.js): the art fills
// a zoomable, pannable view (wheel zoom at the cursor, Fit, 1:1, middle / right / Space drag to pan), with Brush, Wand,
// Snap and Roof pick tools, Suggest (the server's cap_suggest.py) and Suggest (simple), a brush ring at the current zoom and undo / redo. The default view is the object RENDERED with its snow at the
// preview depth, by the scene's own cap code (SnowLayer.capRender, the base mound from SnowLayer.lipFor); a stroke repaints
// only the rectangle it touched, so the preview follows the brush, and the game view takes the unsaved mask live.
// A mask value is how early a px gathers snow: 1 (the lightest snow) .. 255 (only at depth 1.0); 0 = never. Saved per display
// id to painted_snow_caps.json as run-length bytes (README sect. 3), with the object's bank shade.
const CapsEditor = (() => {
	const MAX_RUN = 255, BYTE_MAX = 255;
	const NO_CAP_TARGET = 256, HALF_STEP = 0.5;   // "no cap" sits one step past the latest value; within half a step of it rounds to no cap
	const BRUSH_KEY = "snow_painter.brush";         // localStorage: the brush settings between sessions
	const FOLLOW_KEY = "snow_painter.follow_editor"; // localStorage: whether the game view follows the editor's zoom and pan ("0" = off)
	const PERCENT = 100;
	const MIN_SCALE = 0.05, MAX_SCALE = 24, WHEEL_STEP = 1.2, FIT_MARGIN_PX = 16;
	const PIXEL_GRID_SCALE = 10;           // a faint px grid from 10 screen px per art px
	const RING_MIN_PX = 3;
	const MAX_UNDO = 60;
	const LIVE_SCENE_MS = 250;             // the game view takes the unsaved mask at most four times a second while painting
	const CIRCLE_TIGHTEN = 1.0;
	const SNAP_WINDOW_PX = 1, RGB_CHANNELS = 3;
	const WAND_GLOBAL_NOTE = "every px of this colour in the art";
	const SUGGEST_REACH = 0.35;            // Suggest: a column's cap reaches this share of the art's height below its top surface
	const SUGGEST_EARLY = 0.12, SUGGEST_LATE = 0.95;
	const LEDGE_MIN_RUN = 3;               // Suggest: an upward-facing ledge needs this many transparent px above it
	const MAX_PICK_POINTS = 12;            // Roof pick: distinct clicks one pick holds (serve.py's MAX_PICK_POINTS)
	const DEFAULT_BANK_SHADE = 0.2;        // the drift bank's shade on an object without its own value (lighter than round 3's 0.35)
	const VIEWS = ["rendered", "values", "art"];
	const $ = (id) => document.getElementById(id);
	const canvas = $("cap-canvas"), ctx = canvas.getContext("2d");
	const E = { did: 0, art: null, img: null, values: null, saved: null, bank: DEFAULT_BANK_SHADE, savedBank: DEFAULT_BANK_SHADE, dirty: false,
		undo: [], redo: [], stroke: null, view: { scale: 1, ox: 0, oy: 0 }, tool: "brush", shape: "circle", size: 8, tolerance: 18, soft: 0, strength: 1, mode: "rendered",
		busy: false, pick: null, cursor: null, pan: null, spaceDown: false, hot: false, lastPaint: null, last: null, snapRef: null, opts: null, drawQueued: false,
		capImg: null, capCvs: null, capKey: "", range: null, heatImg: null, heatCvs: null, liveTimer: 0, liveRect: null, lastKey: "", list: [], filter: "" };

	// ---- the RLE (README sect. 3) ----
	function encode(values) {
		const bytes = [];
		for (let i = 0; i < values.length;) {
			const v = values[i];
			let n = 1;
			while (i + n < values.length && values[i + n] === v && n < MAX_RUN) n++;
			bytes.push(n, v);
			i += n;
		}
		let s = "";
		const CHUNK = 0x8000;
		for (let i = 0; i < bytes.length; i += CHUNK) s += String.fromCharCode.apply(null, bytes.slice(i, i + CHUNK));
		return btoa(s);
	}
	function decode(text, count) {
		const s = atob(text), out = new Uint8Array(count);
		let o = 0;
		for (let i = 0; i + 1 < s.length; i += 2) { const n = s.charCodeAt(i), v = s.charCodeAt(i + 1); out.fill(v, o, o + n); o += n; }
		return out;
	}

	// ---- the object list ----
	function setObjects(list) { E.list = list; renderList(); }
	function renderList() {
		const ul = $("cap-list"), f = E.filter;
		ul.textContent = "";
		for (const o of E.list) {
			if (f && !String(o.d).startsWith(f) && !String(o.category_name || "").toLowerCase().includes(f)) continue;
			const li = document.createElement("li");
			li.dataset.d = String(o.d);
			if (o.d === E.did) li.className = "active";
			const img = document.createElement("img");
			img.loading = "lazy"; img.src = "/api/frame/" + o.d + ".png"; img.alt = "";
			const name = document.createElement("span");
			name.className = "name";
			name.append(String(o.d));
			if (E.opts.hasCap(o.d)) name.append(badge("cap", "cap"));
			if (o.d === E.did && E.dirty) name.append(badge("unsaved", "unsaved"));
			const info = document.createElement("span");
			info.className = "info";
			info.textContent = (o.category_name || "object") + "  " + o.w + "x" + o.h + "  x" + o.count;
			li.append(img, name, info);
			li.addEventListener("click", () => select(o.d));
			ul.append(li);
		}
	}
	function badge(cls, text) { const b = document.createElement("span"); b.className = "badge " + cls; b.textContent = text; return b; }

	// ---- selecting an art ----
	function select(d) {
		if (E.dirty && d !== E.did && !confirm("Drop the unsaved cap on " + E.did + "?")) return false;
		if (E.dirty && E.did) E.opts.preview(E.did, E.saved && E.saved.some(v => v) ? E.saved : null);   // the scene goes back to what is saved
		clearTimeout(E.liveTimer); E.liveTimer = 0; E.liveRect = null;   // no stale push or dirty rect across objects
		E.did = d; E.undo = []; E.redo = []; E.dirty = false; E.stroke = null;
		E.art = d ? E.opts.artOf(d) : null;
		E.img = d ? E.opts.frameImage(d) : null;
		if (!E.art) { E.values = E.saved = null; E.capCvs = E.heatCvs = null; title(); note(d ? "no art for " + d : "pick an object, or Alt+click one in the game view"); renderList(); requestDraw(); return true; }
		const saved = E.opts.savedValues(d);
		E.saved = saved && saved.length === E.art.w * E.art.h ? saved.slice() : new Uint8Array(E.art.w * E.art.h);
		E.values = E.saved.slice();
		E.savedBank = E.bank = E.opts.savedBank(d);
		syncBank();
		buildLayers();
		fit();
		title();
		note(saved ? "saved cap loaded" : "no cap yet: paint one, or Suggest");
		renderList();
		E.opts.focus(d);
		return true;
	}
	function title() {
		$("cap-title").textContent = E.art ? "display id " + E.did + "  " + E.art.w + "x" + E.art.h : "-";
		const s = $("cap-state");
		s.textContent = !E.art ? "-" : E.dirty ? "unsaved" : "saved";
		s.className = "badge " + (!E.art ? "" : E.dirty ? "unsaved" : "saved");
	}
	function note(t) { $("cap-note").textContent = t; }

	// ---- the layers: the rendered cap (padded ImageData + canvas), the values heat map, both art-sized ----
	function buildLayers() {
		const A = E.art, P = SnowLayer.CAP_PAD;
		E.range = null;   // a new art: its face map is measured afresh
		E.capCvs = document.createElement("canvas"); E.capCvs.width = A.w + 2 * P; E.capCvs.height = A.h + 2 * P;
		E.capImg = E.capCvs.getContext("2d").createImageData(E.capCvs.width, E.capCvs.height);
		E.heatCvs = document.createElement("canvas"); E.heatCvs.width = A.w; E.heatCvs.height = A.h;
		E.heatImg = E.heatCvs.getContext("2d").createImageData(A.w, A.h);
		for (let i = 0; i < E.values.length; i++) heatPx(i);
		E.heatCvs.getContext("2d").putImageData(E.heatImg, 0, 0);
		E.capKey = "";
		renderCap(true);
	}
	function heatPx(i) {
		const v = E.values[i], d = E.heatImg.data, q = i * 4;
		if (!v) { d[q + 3] = 0; return; }
		const t = v / BYTE_MAX;   // early (red) .. late (blue)
		d[q] = 255 * (1 - t); d[q + 1] = 90; d[q + 2] = 255 * t; d[q + 3] = 255;
	}
	function depth() { return $("cap-follow").checked ? E.opts.level() : Number($("cap-depth").value); }
	function lookKey() { return [E.opts.capEdge(), E.opts.hard(), JSON.stringify(SnowLayer.capOpts())].join("|"); }
	// the whole cap again when the depth or the look changed (or force); returns whether it did
	// range: the face map already measured for the current mask (the stroke end has them), else measured here
	function renderCap(force, range) {
		if (!E.art || !SnowLayer.capOpts()) return false;
		const key = [depth().toFixed(3), lookKey()].join("|");
		if (!force && key === E.capKey) return false;
		E.capKey = key;
		if (range) E.range = range;
		else if (force || !E.range) E.range = SnowLayer.capRange(E.art, E.values.slice());
		SnowLayer.capRender(E.art, E.values, depth(), E.opts.hard(), E.opts.capEdge(), Object.assign({ range: E.range }, SnowLayer.capOpts()), E.capImg, null);
		E.capCvs.getContext("2d").putImageData(E.capImg, 0, 0);
		requestDraw();
		return true;
	}
	// only the rectangle a stroke step touched (art px, exclusive end)
	function renderRect(r) {
		const opts = SnowLayer.capOpts();
		if (!opts) return;
		const ch = SnowLayer.capRender(E.art, E.values, depth(), E.opts.hard(), E.opts.capEdge(), Object.assign({ range: E.range }, opts), E.capImg, r);
		E.capCvs.getContext("2d").putImageData(E.capImg, 0, 0, ch.x, ch.y, ch.w, ch.h);
		E.heatCvs.getContext("2d").putImageData(E.heatImg, 0, 0, Math.max(0, r.x0), Math.max(0, r.y0), r.x1 - r.x0, r.y1 - r.y0);
	}

	// ---- the view ----
	function resize() {
		const b = $("editor-box"), w = Math.max(1, b.clientWidth), h = Math.max(1, b.clientHeight);
		if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; requestDraw(); }
	}
	function fit() {
		if (!E.art) return;
		resize();
		const s = Math.max(MIN_SCALE, Math.min(MAX_SCALE, Math.min((canvas.width - 2 * FIT_MARGIN_PX) / E.art.w, (canvas.height - 2 * FIT_MARGIN_PX) / E.art.h)));
		setView(s, E.art.w / 2, E.art.h / 2);
	}
	// scale, centred on art px (cx, cy)
	function setView(s, cx, cy) {
		resize();
		E.view.scale = Math.max(MIN_SCALE, Math.min(MAX_SCALE, s));
		E.view.ox = canvas.width / 2 - cx * E.view.scale; E.view.oy = canvas.height / 2 - cy * E.view.scale;
		zoomOut(); requestDraw();
	}
	function viewCentre() { return [(canvas.width / 2 - E.view.ox) / E.view.scale, (canvas.height / 2 - E.view.oy) / E.view.scale]; }
	function zoomOut() { $("cap-zoom-out").textContent = Math.round(E.view.scale * 100) + "%"; }
	function zoomAt(sx, sy, next) {
		next = Math.max(MIN_SCALE, Math.min(MAX_SCALE, next));
		E.view.ox = sx - (sx - E.view.ox) * next / E.view.scale; E.view.oy = sy - (sy - E.view.oy) * next / E.view.scale;
		E.view.scale = next; zoomOut(); requestDraw();
	}
	function requestDraw() { if (!E.drawQueued) { E.drawQueued = true; requestAnimationFrame(paint); } }
	// one frame of the editor: art, then the chosen view's layer, then the hud (bounds, px grid, brush ring)
	function paint() {
		E.drawQueued = false;
		resize();
		ctx.setTransform(1, 0, 0, 1, 0, 0);
		ctx.fillStyle = "#08090b"; ctx.fillRect(0, 0, canvas.width, canvas.height);
		if (!E.art) return;
		drawScene(ctx, E.view);
		const s = E.view.scale, A = E.art;
		ctx.setTransform(1, 0, 0, 1, 0, 0);
		ctx.strokeStyle = "rgba(127,178,230,0.35)"; ctx.lineWidth = 1;
		ctx.strokeRect(Math.round(E.view.ox) - 0.5, Math.round(E.view.oy) - 0.5, Math.round(A.w * s) + 1, Math.round(A.h * s) + 1);
		if (s >= PIXEL_GRID_SCALE) pixelGrid(s);
		if (E.cursor && !E.pan) ring();
	}
	// the art and the view's layer under view v on g (also used for snapshots)
	function drawScene(g, v) {
		const s = v.scale, P = SnowLayer.CAP_PAD;
		g.setTransform(s, 0, 0, s, v.ox, v.oy);
		g.imageSmoothingEnabled = s < 1;      // nearest neighbour when zoomed in
		if (E.img) g.drawImage(E.img, 0, 0);
		if (E.mode === "rendered" && E.capCvs) {
			g.drawImage(E.capCvs, -P, -P);
			const lip = SnowLayer.lipFor(E.did, depth());
			if (lip) g.drawImage(lip, -P, -P);
		} else if (E.mode === "values" && E.heatCvs) {
			g.globalAlpha = Number($("cap-overlay-alpha").value) / 100;
			g.drawImage(E.heatCvs, 0, 0);
			g.globalAlpha = 1;
		}
		g.setTransform(1, 0, 0, 1, 0, 0);
	}
	function pixelGrid(s) {
		const v = E.view, A = E.art;
		const x0 = Math.max(0, Math.floor(-v.ox / s)), y0 = Math.max(0, Math.floor(-v.oy / s));
		const x1 = Math.min(A.w, Math.ceil((canvas.width - v.ox) / s)), y1 = Math.min(A.h, Math.ceil((canvas.height - v.oy) / s));
		ctx.beginPath(); ctx.strokeStyle = "rgba(255,255,255,0.07)";
		for (let x = x0; x <= x1; x++) { const X = Math.round(v.ox + x * s) + 0.5; ctx.moveTo(X, v.oy + y0 * s); ctx.lineTo(X, v.oy + y1 * s); }
		for (let y = y0; y <= y1; y++) { const Y = Math.round(v.oy + y * s) + 0.5; ctx.moveTo(v.ox + x0 * s, Y); ctx.lineTo(v.ox + x1 * s, Y); }
		ctx.stroke();
	}
	// the brush ring at the current zoom (the wand: a crosshair on its px)
	function ring() {
		const [x, y] = E.cursor, s = E.view.scale, cx = E.view.ox + (x + 0.5) * s, cy = E.view.oy + (y + 0.5) * s;
		ctx.lineWidth = 1;
		const colour = erasing() ? "#ff8a8a" : "#ffd36b";
		if (E.tool === "wand" || E.tool === "pick") {
			ctx.strokeStyle = colour;
			ctx.beginPath(); ctx.moveTo(cx - 8, cy); ctx.lineTo(cx + 8, cy); ctx.moveTo(cx, cy - 8); ctx.lineTo(cx, cy + 8); ctx.stroke();
			return;
		}
		const r = Math.max(RING_MIN_PX, E.size / 2 * s);
		outline(cx, cy, r, colour, []);
		// softness: the inner ring is the hard core, the outer one the radius
		if (E.soft > 0 && E.tool !== "wand") outline(cx, cy, Math.max(1, r * (1 - E.soft)), colour, [3, 3]);
	}
	function outline(cx, cy, r, colour, dash) {
		for (const [col, w] of [["rgba(0,0,0,0.6)", 3], [colour, 1]]) {
			ctx.strokeStyle = col; ctx.lineWidth = w; ctx.setLineDash(dash);
			ctx.beginPath();
			if (E.shape === "circle") ctx.arc(cx, cy, r, 0, Math.PI * 2); else ctx.rect(cx - r, cy - r, 2 * r, 2 * r);
			ctx.stroke();
		}
		ctx.setLineDash([]);
	}

	// ---- painting ----
	function erasing() { return $("cap-erase").checked; }
	function brushValue() { return erasing() ? 0 : Math.max(1, Math.min(BYTE_MAX, Math.round(Number($("cap-value").value) * BYTE_MAX))); }
	function artPx(e) { const b = canvas.getBoundingClientRect(); return [Math.floor((e.clientX - b.left - E.view.ox) / E.view.scale), Math.floor((e.clientY - b.top - E.view.oy) / E.view.scale)]; }
	function opaque(x, y) { return x >= 0 && y >= 0 && x < E.art.w && y < E.art.h && E.art.px[(y * E.art.w + x) * 4 + 3] > 0; }
	function beginStroke() { E.stroke = { idx: [], old: [], seen: new Set(), start: new Map(), alpha: new Map(), rect: null }; E.snapRef = null; }
	// a px moves from its value at the stroke's start toward the brush's target by a (strength x softness falloff), the most
	// any dab of this stroke gave it: one stroke never builds on itself, repeated strokes build up. "No cap" counts as
	// NO_CAP_TARGET (later than the latest value), so a soft rim gathers snow later and erase fades a cap out through late
	function setPx(x, y, target, a) {
		if (!opaque(x, y) || a <= 0) return;   // only on the art's own px
		const i = y * E.art.w + x, S = E.stroke;
		if (!S.seen.has(i)) { S.seen.add(i); S.idx.push(i); S.old.push(E.values[i]); S.start.set(i, E.values[i]); }
		const amax = Math.max(S.alpha.get(i) || 0, Math.min(1, a));
		S.alpha.set(i, amax);
		const to = target || NO_CAP_TARGET;   // erase (0) aims at "no cap"
		const from = S.start.get(i) || NO_CAP_TARGET, next = from + (to - from) * amax;
		const v = next >= NO_CAP_TARGET - HALF_STEP ? 0 : Math.max(1, Math.min(BYTE_MAX, Math.round(next)));
		if (E.values[i] === v) return;
		E.values[i] = v;
		heatPx(i);
		const r = S.rect;
		if (r) { r.x0 = Math.min(r.x0, x); r.y0 = Math.min(r.y0, y); r.x1 = Math.max(r.x1, x + 1); r.y1 = Math.max(r.y1, y + 1); } else S.rect = { x0: x, y0: y, x1: x + 1, y1: y + 1 };
	}
	function footprint(x, y) {
		// square: size x size centred on (x, y); circle: px centres inside the disc. Each px carries its distance from the
		// centre in brush radii (Euclidean for the circle, Chebyshev for the square), for the softness falloff
		const out = [], n = E.size, half = (n - 1) / 2, r = Math.max(HALF_STEP, n / 2);
		for (let dy = 0; dy < n; dy++) for (let dx = 0; dx < n; dx++) {
			const ox = dx - half, oy = dy - half;
			if (E.shape === "circle" && ox * ox + oy * oy > r * r * CIRCLE_TIGHTEN) continue;
			const d = (E.shape === "circle" ? Math.hypot(ox, oy) : Math.max(Math.abs(ox), Math.abs(oy))) / r;
			out.push([x + Math.floor(ox + 0.0001), y + Math.floor(oy + 0.0001), d]);
		}
		return out;
	}
	// softness: 1 inside the hard core (1 - softness of the radius), easing to 0 at the rim
	function falloff(d) {
		const core = 1 - E.soft;
		if (d <= core) return 1;
		const t = Math.min(1, (d - core) / Math.max(1e-6, 1 - core));
		return 1 - t * t * (3 - 2 * t);   // smoothstep
	}
	function colourAt(x, y) { const q = (y * E.art.w + x) * 4, p = E.art.px; return [p[q], p[q + 1], p[q + 2]]; }
	function alike(x, y, ref) { const c = colourAt(x, y); return Math.abs(c[0] - ref[0]) + Math.abs(c[1] - ref[1]) + Math.abs(c[2] - ref[2]) <= E.tolerance * RGB_CHANNELS; }
	// snap: the median colour round the stroke's first px; the brush takes only px like it
	function snapRef(x, y) {
		if (E.snapRef) return E.snapRef;
		const ch = [[], [], []];
		for (let yy = y - SNAP_WINDOW_PX; yy <= y + SNAP_WINDOW_PX; yy++) for (let xx = x - SNAP_WINDOW_PX; xx <= x + SNAP_WINDOW_PX; xx++) {
			if (!opaque(xx, yy)) continue;
			const c = colourAt(xx, yy); ch[0].push(c[0]); ch[1].push(c[1]); ch[2].push(c[2]);
		}
		if (!ch[0].length) return null;
		E.snapRef = ch.map(c => { c.sort((a, b) => a - b); return c[c.length >> 1]; });
		return E.snapRef;
	}
	function brush(x, y) {
		const v = brushValue(), ref = E.tool === "snap" ? snapRef(x, y) : null;
		if (E.tool === "snap" && !ref) return;
		for (const [px, py, d] of footprint(x, y)) if (!ref || (opaque(px, py) && alike(px, py, ref))) setPx(px, py, v, E.strength * falloff(d));
	}
	function brushLine(from, to) {
		const steps = Math.max(Math.abs(to[0] - from[0]), Math.abs(to[1] - from[1]), 1);
		const stride = Math.max(1, Math.floor(E.size / 4));
		for (let i = 0; i <= steps; i += Math.min(stride, steps - i || 1)) brush(Math.round(from[0] + (to[0] - from[0]) * i / steps), Math.round(from[1] + (to[1] - from[1]) * i / steps));
	}
	// wand: the touching px within tolerance of the clicked one (Shift: every such px in the art)
	function wand(x, y, global) {
		if (!opaque(x, y)) return;
		const A = E.art, ref = colourAt(x, y), v = brushValue();
		if (global) { for (let yy = 0; yy < A.h; yy++) for (let xx = 0; xx < A.w; xx++) if (opaque(xx, yy) && alike(xx, yy, ref)) setPx(xx, yy, v, E.strength); note("wand: " + WAND_GLOBAL_NOTE); return; }
		const seen = new Uint8Array(A.w * A.h), stack = [y * A.w + x];
		seen[stack[0]] = 1;
		while (stack.length) {
			const i = stack.pop(), cx = i % A.w, cy = (i / A.w) | 0;
			setPx(cx, cy, v, E.strength);
			for (const [nx, ny] of [[cx + 1, cy], [cx - 1, cy], [cx, cy + 1], [cx, cy - 1]]) {
				if (nx < 0 || ny < 0 || nx >= A.w || ny >= A.h) continue;
				const j = ny * A.w + nx;
				if (seen[j]) continue;
				seen[j] = 1;
				if (opaque(nx, ny) && alike(nx, ny, ref)) stack.push(j);
			}
		}
	}
	// after each pointer event: repaint the rectangle the stroke touched since the last flush, and feed the game view
	function flush() {
		const S = E.stroke;
		if (!S || !S.rect) return;
		renderRect(S.rect);
		E.liveRect = unionRect(E.liveRect, S.rect);
		S.rect = null;
		markDirty();
		requestDraw();
		// the game view takes the stroke's pinned face map: measuring them on a big art (1028) costs a few hundred ms
		if (!E.liveTimer) E.liveTimer = setTimeout(() => { E.liveTimer = 0; const r = E.liveRect; E.liveRect = null; E.opts.preview(E.did, E.values.slice(), E.range, r); }, LIVE_SCENE_MS);
	}
	function unionRect(a, b) { return a ? { x0: Math.min(a.x0, b.x0), y0: Math.min(a.y0, b.y0), x1: Math.max(a.x1, b.x1), y1: Math.max(a.y1, b.y1) } : Object.assign({}, b); }
	function endStroke() {
		const S = E.stroke;
		E.stroke = null;
		if (!S) return;
		flush();
		// the stroke end previews the final mask itself: a live update still pending would only repeat it
		clearTimeout(E.liveTimer); E.liveTimer = 0;
		const liveRect = E.liveRect;
		E.liveRect = null;
		if (S.idx.length) {
			const idx = Int32Array.from(S.idx), old = Uint8Array.from(S.old), neu = new Uint8Array(idx.length);
			for (let k = 0; k < idx.length; k++) neu[k] = E.values[idx[k]];
			pushUndo({ idx, old, neu });
			// the face map follows the new mask: a whole repaint only when it moved
			const r = SnowLayer.capRange(E.art, E.values.slice());
			let whole = false;
			if (!E.range || r.sig !== E.range.sig || Math.abs(r.lo - E.range.lo) + Math.abs(r.hi - E.range.hi) > 0.004) whole = renderCap(true, r);
			else E.range = r;
			E.opts.preview(E.did, E.values.slice(), r, liveRect, whole ? rendered() : null);
		}
	}
	function pushUndo(entry) { E.undo.push(entry); if (E.undo.length > MAX_UNDO) E.undo.shift(); E.redo = []; }
	// a whole-mask change (Suggest, Revert) as one undo entry; returns the entry, or null when nothing changed
	function replaceAll(next) {
		const idx = [], old = [], neu = [];
		for (let i = 0; i < next.length; i++) if (next[i] !== E.values[i]) { idx.push(i); old.push(E.values[i]); neu.push(next[i]); }
		if (!idx.length) return null;
		const entry = { idx: Int32Array.from(idx), old: Uint8Array.from(old), neu: Uint8Array.from(neu) };
		pushUndo(entry);
		E.values.set(next);
		afterBulk();
		return entry;
	}
	function applyHistory(from, to, back) {
		const e = from.pop();
		if (!e) return;
		const src = back ? e.old : e.neu;
		for (let k = 0; k < e.idx.length; k++) E.values[e.idx[k]] = src[k];
		to.push(e);
		afterBulk();
	}
	function afterBulk() {
		clearTimeout(E.liveTimer); E.liveTimer = 0; E.liveRect = null;   // the whole push below supersedes it
		for (let i = 0; i < E.values.length; i++) heatPx(i);
		E.heatCvs.getContext("2d").putImageData(E.heatImg, 0, 0);
		const whole = renderCap(true);
		markDirty();
		E.opts.preview(E.did, E.values.slice(), E.range, null, whole ? rendered() : null);
	}
	// the whole cap just drawn and its inputs: the game view takes a copy when they match its own
	function rendered() { return { img: E.capImg, D: depth(), hard: E.opts.hard(), edge: E.opts.capEdge() }; }
	function markDirty() {
		const was = E.dirty;
		E.dirty = !!E.saved && (!same(E.values, E.saved) || Math.abs(E.bank - E.savedBank) > 1e-6);
		if (was !== E.dirty) { title(); renderList(); }
		note(E.dirty ? "unsaved changes (Ctrl+S saves)" : "saved");
	}
	function same(a, b) { if (a.length !== b.length) return false; for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false; return true; }
	// Suggest: the server's mask from the art (cap_suggest.py: roofs told from walls per art, canopy tops, prop ledges),
	// applied as one undo entry; without the route (an older server) the simple suggest below stands in, and says so
	async function smartSuggest() {
		if (!E.art || E.busy) return;
		const did = E.did, n = E.art.w * E.art.h;
		E.busy = true; note("suggesting from the art...");
		try {
			const r = await fetch("/api/caps/suggest?display_id=" + did);
			const j = await r.json().catch(() => ({}));
			if (!r.ok) throw new Error(j.error || "HTTP " + r.status);
			if (did !== E.did) return;
			if (j.w !== E.art.w || j.h !== E.art.h) throw new Error("the suggestion is " + j.w + "x" + j.h);
			replaceAll(decode(j.rle, n));
			note("suggested: " + j.kind + ", " + j.capped + " px, " + j.ms + " ms (Ctrl+Z undoes)");
		} catch (err) {
			if (did !== E.did) return;
			replaceAll(suggested());
			note("smart suggest unavailable (" + err.message + "): used Suggest (simple)");
		} finally { E.busy = false; }
	}
	// Roof pick: a click grows one roof plane on the art's BLURRED colour and texture (server side), so noisy tiles fill
	// as one plane, and fills it with run-based values (ridge early, eave late). Shift+click adds planes to the same pick:
	// the pick is recomputed over all its clicks and replaces its own undo entry, applied over the CURRENT mask with only
	// that entry reversed. A pick whose entry is no longer the newest (a stroke, Suggest, Undo, Revert or Wand since) is
	// over: the next Shift+click starts a new pick, so those edits survive. Erase on: the planes are cleared
	const pickLive = (P) => !P.entry || E.undo[E.undo.length - 1] === P.entry;
	async function roofPick(p, add) {
		if (!E.art || E.busy || !opaque(p[0], p[1])) return;
		if (!add || !E.pick || E.pick.did !== E.did || !pickLive(E.pick)) E.pick = { did: E.did, points: [], entry: null };
		const P = E.pick, did = E.did, n = E.art.w * E.art.h;
		if (P.points.some(q => q[0] === p[0] && q[1] === p[1])) return;
		if (P.points.length >= MAX_PICK_POINTS) { note("roof pick: " + MAX_PICK_POINTS + " clicks is the most one pick holds; a plain click starts a new one"); return; }
		P.points.push([p[0], p[1]]);
		E.busy = true; note("roof pick: growing the plane...");
		try {
			const pts = P.points.map(q => q[0] + "," + q[1]).join(";");
			const r = await fetch("/api/caps/pick?display_id=" + did + "&tolerance=" + E.tolerance + "&points=" + encodeURIComponent(pts));
			const j = await r.json().catch(() => ({}));
			if (!r.ok) throw new Error(j.error || "HTTP " + r.status);
			if (did !== E.did || P !== E.pick) return;
			// the mask was edited while the pick was computed: its entry is no longer the newest, so nothing is applied
			if (!pickLive(P)) { E.pick = null; note("roof pick: the mask changed meanwhile; click again"); return; }
			// a Shift+click replaces the pick's previous entry (still the newest one) instead of stacking on it
			const vals = decode(j.rle, n);
			if (P.entry) { E.undo.pop(); for (let k = 0; k < P.entry.idx.length; k++) E.values[P.entry.idx[k]] = P.entry.old[k]; }
			const next = E.values.slice(), wipe = erasing();
			for (let i = 0; i < n; i++) if (vals[i]) next[i] = wipe ? 0 : vals[i];
			P.entry = replaceAll(next);
			// nothing changed: the pick ends (with no entry of its own it could not tell a later edit), and the reversed
			// values still need redrawing
			if (!P.entry) { E.pick = null; afterBulk(); }
			note("roof pick: " + P.points.length + " plane click(s), " + j.capped + " px, " + j.ms + " ms (Shift+click adds a plane; the Wand slider widens or narrows it)");
		} catch (err) {
			P.points.pop();
			note("roof pick unavailable: " + err.message);
		} finally { E.busy = false; }
	}
	// Suggest (simple), the first suggest: each column's top surface and every upward-facing ledge gathers snow first,
	// deeper below the surface later
	function suggested() {
		const A = E.art, reach = Math.max(3, Math.round(A.h * SUGGEST_REACH)), out = new Uint8Array(A.w * A.h);
		for (let x = 0; x < A.w; x++) {
			let clear = LEDGE_MIN_RUN, top = -1;
			for (let y = 0; y < A.h; y++) {
				const solid = A.px[(y * A.w + x) * 4 + 3] > 0;
				if (!solid) { clear++; top = -1; continue; }
				if (clear >= LEDGE_MIN_RUN) top = y;      // a surface open to the sky
				clear = 0;
				if (top < 0) continue;
				const dd = y - top;
				if (dd > reach) continue;
				out[y * A.w + x] = Math.max(1, Math.round((SUGGEST_EARLY + (SUGGEST_LATE - SUGGEST_EARLY) * (dd / reach)) * BYTE_MAX));
			}
		}
		return out;
	}

	// ---- input ----
	canvas.addEventListener("contextmenu", (e) => e.preventDefault());
	canvas.addEventListener("auxclick", (e) => e.preventDefault());
	canvas.addEventListener("pointerdown", (e) => {
		if (!E.art || E.stroke || E.pan) return;
		canvas.setPointerCapture(e.pointerId);
		if (e.button === 1 || e.button === 2 || (e.button === 0 && E.spaceDown)) {
			e.preventDefault();
			E.pan = { sx: e.clientX, sy: e.clientY, ox: E.view.ox, oy: E.view.oy };
			canvas.classList.add("panning"); flashKey(e.button === 0 ? " " : "mmb");
			return;
		}
		if (e.button !== 0) return;
		const p = artPx(e);
		beginStroke();
		if (E.tool === "wand") { flashKey(e.shiftKey ? "shift" : "lmb"); wand(p[0], p[1], e.shiftKey); endStroke(); return; }
		if (E.tool === "pick") { E.stroke = null; flashKey(e.shiftKey ? "shift-pick" : "lmb"); roofPick(p, e.shiftKey); return; }
		flashKey(e.shiftKey && E.lastPaint ? "shift-line" : "lmb");
		if (e.shiftKey && E.lastPaint) brushLine(E.lastPaint, p); else brush(p[0], p[1]);
		E.last = p;
		flush();
	});
	canvas.addEventListener("pointermove", (e) => {
		if (E.pan) {
			E.view.ox = E.pan.ox + (e.clientX - E.pan.sx); E.view.oy = E.pan.oy + (e.clientY - E.pan.sy);
			requestDraw(); return;
		}
		if (!E.art) return;
		const p = artPx(e);
		E.cursor = p;
		if (E.stroke) {
			const events = e.getCoalescedEvents ? e.getCoalescedEvents() : [e];
			for (const ev of events.length ? events : [e]) { const q = artPx(ev); brushLine(E.last, q); E.last = q; }
			flush();
		}
		showValue(p);
		requestDraw();
	});
	const stopPointer = () => {
		if (E.stroke) { endStroke(); E.lastPaint = E.last; }
		E.pan = null; canvas.classList.remove("panning");
	};
	canvas.addEventListener("pointerup", stopPointer);
	canvas.addEventListener("pointercancel", stopPointer);
	canvas.addEventListener("pointerleave", () => { E.cursor = null; requestDraw(); });
	canvas.addEventListener("wheel", (e) => {
		e.preventDefault();
		if (!E.art) return;
		const b = canvas.getBoundingClientRect();
		zoomAt(e.clientX - b.left, e.clientY - b.top, E.view.scale * (e.deltaY < 0 ? WHEEL_STEP : 1 / WHEEL_STEP));
		flashKey("wheel");
	}, { passive: false });
	function showValue(p) {
		const [x, y] = p;
		if (x < 0 || y < 0 || x >= E.art.w || y >= E.art.h) { $("cap-out").textContent = ""; return; }
		const v = E.values[y * E.art.w + x];
		$("cap-out").textContent = "px " + x + ", " + y + "   " + (opaque(x, y) ? (v ? "gathers snow from depth " + (v / BYTE_MAX).toFixed(2) : "no cap") : "transparent")
			+ "   zoom " + Math.round(E.view.scale * 100) + "%   brush " + E.size + " px";
	}
	const panel = $("editor-panel");
	panel.addEventListener("pointerenter", () => { E.hot = true; });
	panel.addEventListener("pointerleave", () => { E.hot = false; });

	// ---- hotkeys (only while the pointer is over the editor, so WASD still steers the game view) ----
	const HOTKEYS = [
		{ ids: ["lmb"], keys: "L click / drag", label: "Paint (Erase: remove)" },
		{ ids: ["b", "w", "s"], keys: "B / W / S", label: "Brush / wand / snap brush" }, { ids: ["q", "e"], keys: "Q / E", label: "Square / circle" },
		{ ids: ["[", "]"], keys: "[ / ]", label: "Brush size" }, { ids: ["x"], keys: "X", label: "Erase on / off" },
		{ ids: ["shift"], keys: "Shift+wand", label: "Every px of that colour" }, { ids: ["shift-line"], keys: "Shift+click", label: "Line from the last stroke" },
		{ ids: ["r"], keys: "R", label: "Roof pick: click a roof plane" }, { ids: ["shift-pick"], keys: "Shift+roof pick", label: "Add a plane to the pick" },
		{ ids: [" ", "mmb"], keys: "Space / mid / right drag", label: "Pan" }, { ids: ["wheel"], keys: "Wheel", label: "Zoom at the cursor" },
		{ ids: ["f", "1"], keys: "F / 1", label: "Fit / 1:1" }, { ids: ["v"], keys: "V", label: "Rendered / values / art" },
		{ ids: ["3", "6", "0"], keys: "3 / 6 / 0", label: "Preview depth 0.30 / 0.65 / 1.0" },
		{ ids: ["ctrl+z", "ctrl+y"], keys: "Ctrl+Z / Y", label: "Undo / redo" }, { ids: ["ctrl+s"], keys: "Ctrl+S", label: "Save cap" },
		{ ids: ["m"], keys: "M", label: "Editor full width" }, { ids: ["l"], keys: "L", label: "Fold the object list" }, { ids: ["?"], keys: "?", label: "Show / hide every key" },
	];
	const keyRows = new Map();
	(function buildKeys() {
		const ul = $("keys-list");
		for (const h of HOTKEYS) {
			const li = document.createElement("li"), a = document.createElement("span"), k = document.createElement("kbd");
			a.textContent = h.label; k.textContent = h.keys; li.append(a, k); ul.append(li);
			for (const id of h.ids) keyRows.set(id, li);
		}
	})();
	const KEY_FLASH_MS = 180, KEY_PEEK_MS = 1400;
	let lastKeyTimer = 0;
	function flashKey(id, said) {
		const li = keyRows.get(id);
		if (li) {
			li.classList.add("hit"); clearTimeout(li.hitTimer); li.hitTimer = setTimeout(() => li.classList.remove("hit"), KEY_FLASH_MS);
			for (const other of keyRows.values()) if (other !== li) other.classList.remove("peek");
			li.classList.add("peek"); clearTimeout(li.peekTimer); li.peekTimer = setTimeout(() => li.classList.remove("peek"), KEY_PEEK_MS);
		}
		if (said) {
			const last = $("key-last"); last.textContent = said; last.classList.add("show");
			clearTimeout(lastKeyTimer); lastKeyTimer = setTimeout(() => last.classList.remove("show"), KEY_FLASH_MS * 6);
		}
	}
	function foldKeys(folded) { $("keys").classList.toggle("collapsed", folded); $("keys-head").setAttribute("aria-expanded", String(!folded)); return folded; }
	$("keys-head").addEventListener("click", () => foldKeys(!$("keys").classList.contains("collapsed")));
	const typingIn = (t) => t.tagName === "SELECT" || t.tagName === "TEXTAREA" || (t.tagName === "INPUT" && /^(text|number|search)$/.test(t.type));
	document.addEventListener("keydown", (e) => {
		if (!E.hot || typingIn(e.target)) return;
		const k = e.key.toLowerCase();
		if (e.ctrlKey && !e.altKey && k === "s") { e.preventDefault(); flashKey("ctrl+s", "Save cap"); save(); return; }
		if (e.ctrlKey && k === "z") { e.preventDefault(); flashKey("ctrl+z", "Undo"); applyHistory(E.undo, E.redo, true); return; }
		if (e.ctrlKey && k === "y") { e.preventDefault(); flashKey("ctrl+y", "Redo"); applyHistory(E.redo, E.undo, false); return; }
		if (e.ctrlKey || e.altKey) return;
		if (k === " ") { e.preventDefault(); E.spaceDown = true; return; }
		const size = (d) => () => { setSize(E.size + d); remember(); return "Size " + E.size + " px"; };
		const keys = {
			b: () => { setTool("brush"); return "Brush"; }, w: () => { setTool("wand"); return "Wand"; }, s: () => { setTool("snap"); return "Snap brush"; }, r: () => { setTool("pick"); return "Roof pick"; },
			q: () => { setShape("square"); return "Square"; }, e: () => { setShape("circle"); return "Circle"; },
			"[": size(-1), "]": size(1), x: () => { $("cap-erase").checked = !$("cap-erase").checked; return $("cap-erase").checked ? "Erase" : "Paint"; },
			f: () => { fit(); return "Fit"; }, "1": () => { const [cx, cy] = viewCentre(); setView(1, cx, cy); return "1:1"; },
			v: () => { setMode(VIEWS[(VIEWS.indexOf(E.mode) + 1) % VIEWS.length]); return E.mode; },
			"3": () => { setDepth(0.3); return "Depth 0.30"; }, "6": () => { setDepth(0.65); return "Depth 0.65"; }, "0": () => { setDepth(1); return "Depth 1.0"; },
			"?": () => (foldKeys(!$("keys").classList.contains("collapsed")) ? "List hidden" : "List shown"),
		};
		if (keys[k]) { e.preventDefault(); flashKey(k, keys[k]()); requestDraw(); }
	});
	document.addEventListener("keyup", (e) => { if (e.key === " ") E.spaceDown = false; });
	window.addEventListener("blur", () => { E.spaceDown = false; });

	// ---- controls ----
	function pressSeg(id, value) { $(id).querySelectorAll("button").forEach(b => b.setAttribute("aria-pressed", String(b.dataset.v === value))); }
	function segmented(id, fn) { $(id).addEventListener("click", (e) => { const b = e.target.closest("button"); if (b && b.dataset.v) fn(b.dataset.v); }); }
	function setTool(t) { E.tool = t; pressSeg("cap-tool-seg", t); remember(); requestDraw(); }
	function setShape(s) { E.shape = s; pressSeg("cap-shape-seg", s); remember(); requestDraw(); }
	function setSoft(p) { E.soft = p / PERCENT; $("cap-soft").value = String(p); $("cap-soft-out").textContent = p + "%"; requestDraw(); }
	function setStrength(p) { E.strength = p / PERCENT; $("cap-strength").value = String(p); $("cap-strength-out").textContent = p + "%"; }
	// the brush settings survive a reload (tool, shape, size, softness, strength, value, wand tolerance)
	function remember() {
		try {
			localStorage.setItem(BRUSH_KEY, JSON.stringify({ tool: E.tool, shape: E.shape, size: E.size, soft: Math.round(E.soft * PERCENT),
				strength: Math.round(E.strength * PERCENT), value: Number($("cap-value").value), tolerance: E.tolerance }));
		} catch (err) { /* storage off: settings last this session only */ }
	}
	function recall() {
		let s = null;
		try { s = JSON.parse(localStorage.getItem(BRUSH_KEY) || "null"); } catch (err) { s = null; }
		if (!s) return;
		if (["brush", "wand", "snap", "pick"].includes(s.tool)) { E.tool = s.tool; pressSeg("cap-tool-seg", s.tool); }
		if (["square", "circle"].includes(s.shape)) { E.shape = s.shape; pressSeg("cap-shape-seg", s.shape); }
		if (Number.isFinite(s.size)) setSize(s.size);
		if (Number.isFinite(s.soft)) setSoft(Math.max(0, Math.min(PERCENT, s.soft)));
		if (Number.isFinite(s.strength)) setStrength(Math.max(Number($("cap-strength").min), Math.min(PERCENT, s.strength)));
		if (Number.isFinite(s.value)) { $("cap-value").value = String(s.value); $("cap-value-out").textContent = Number($("cap-value").value).toFixed(2); }
		if (Number.isFinite(s.tolerance)) { E.tolerance = s.tolerance; $("cap-tolerance").value = String(s.tolerance); $("cap-tolerance-out").textContent = String(s.tolerance); }
	}
	function setMode(m) { E.mode = m; pressSeg("cap-view-seg", m); requestDraw(); }
	function setSize(n) { E.size = Math.max(1, Math.min(Number($("cap-brush").max), n)); $("cap-brush").value = E.size; $("cap-brush-out").textContent = E.size + " px"; requestDraw(); }
	function setDepth(D) { $("cap-follow").checked = false; $("cap-depth").value = String(D); depthChanged(); }
	function depthChanged() { $("cap-depth-out").textContent = depth().toFixed(2); renderCap(false); requestDraw(); }
	function syncBank() { $("cap-bank").value = String(E.bank); $("cap-bank-out").textContent = E.bank.toFixed(2); }
	function init(opts) {
		E.opts = opts;
		segmented("cap-tool-seg", setTool);
		segmented("cap-shape-seg", setShape);
		segmented("cap-view-seg", setMode);
		$("cap-brush").addEventListener("input", (e) => { setSize(Number(e.target.value)); remember(); });
		$("cap-soft").addEventListener("input", (e) => { setSoft(Number(e.target.value)); remember(); });
		$("cap-strength").addEventListener("input", (e) => { setStrength(Number(e.target.value)); remember(); });
		$("cap-tolerance").addEventListener("input", (e) => { E.tolerance = Number(e.target.value); $("cap-tolerance-out").textContent = e.target.value; remember(); });
		$("cap-value").addEventListener("input", (e) => { $("cap-value-out").textContent = Number(e.target.value).toFixed(2); remember(); });
		recall();
		$("cap-overlay-alpha").addEventListener("input", (e) => { $("cap-overlay-alpha-out").textContent = e.target.value + "%"; requestDraw(); });
		$("cap-depth").addEventListener("input", () => { $("cap-follow").checked = false; depthChanged(); });
		$("cap-follow").addEventListener("input", depthChanged);
		let follow = true;
		try { follow = localStorage.getItem(FOLLOW_KEY) !== "0"; } catch (err) { follow = true; }
		$("cap-follow-view").checked = follow;
		$("cap-follow-view").addEventListener("input", () => { try { localStorage.setItem(FOLLOW_KEY, $("cap-follow-view").checked ? "1" : "0"); } catch (err) { /* storage off */ } });
		document.querySelectorAll(".depth-quick").forEach(b => b.addEventListener("click", () => setDepth(Number(b.dataset.d))));
		$("cap-bank").addEventListener("input", (e) => {
			if (!E.art) return;
			E.bank = Number(e.target.value); syncBank(); markDirty();
			E.opts.previewBank(E.did, E.bank);
		});
		$("btn-cap-suggest").addEventListener("click", smartSuggest);
		$("btn-cap-suggest-simple").addEventListener("click", () => { if (E.art) { replaceAll(suggested()); note("Suggest (simple): tops and ledges"); } });
		$("btn-cap-undo").addEventListener("click", () => applyHistory(E.undo, E.redo, true));
		$("btn-cap-redo").addEventListener("click", () => applyHistory(E.redo, E.undo, false));
		$("btn-cap-revert").addEventListener("click", () => {
			if (!E.art) return;
			if (E.bank !== E.savedBank) { E.bank = E.savedBank; syncBank(); E.opts.previewBank(E.did, E.bank); }
			replaceAll(E.saved); markDirty();
		});
		$("btn-cap-save").addEventListener("click", save);
		$("btn-cap-clear").addEventListener("click", clearSaved);
		$("btn-cap-fit").addEventListener("click", fit);
		$("btn-cap-one").addEventListener("click", () => { const [cx, cy] = viewCentre(); setView(1, cx, cy); });
		$("list-filter").addEventListener("input", (e) => { E.filter = e.target.value.trim().toLowerCase(); renderList(); });
		$("cap-go-form").addEventListener("submit", async (e) => {
			e.preventDefault();
			const d = Number($("cap-go-id").value);
			if (d > 0 && await E.opts.ensureArt(d)) select(d); else note("no art for display id " + d);
		});
		new ResizeObserver(() => { resize(); requestDraw(); }).observe($("editor-box"));
		window.addEventListener("beforeunload", (e) => { if (E.dirty) { e.preventDefault(); e.returnValue = ""; } });
		title();
		note("pick an object, or Alt+click one in the game view");
	}
	// per frame from the page: follow the level, or a look change, repaints the cap
	function draw(force) {
		if (!E.art) return;
		const D = depth();
		if ($("cap-follow").checked) $("cap-depth-out").textContent = D.toFixed(2);
		if (renderCap(!!force)) requestDraw();
	}
	async function save() {
		if (!E.values) return;
		try {
			const revision = await E.opts.save(E.did, E.art.w, E.art.h, encode(E.values), E.bank);
			E.saved = E.values.slice(); E.savedBank = E.bank; E.dirty = false;
			title(); renderList();
			note("saved (revision " + revision + ")");
		} catch (err) { note("save failed: " + err.message); }
	}
	async function clearSaved() {
		if (!E.did || !confirm("Remove the saved cap of display id " + E.did + " from painted_snow_caps.json?")) return;
		try {
			await E.opts.clear(E.did);
			E.saved = new Uint8Array(E.art.w * E.art.h); E.values = E.saved.slice(); E.undo = []; E.redo = [];
			E.savedBank = E.bank = DEFAULT_BANK_SHADE; syncBank();
			E.dirty = false; buildLayers(); title(); renderList();
			note("cleared");
		} catch (err) { note("clear failed: " + err.message); }
	}
	// the editor's current view without its hud, for captures
	function snapshot() {
		if (!E.art) return null;
		const c = document.createElement("canvas");
		c.width = canvas.width; c.height = canvas.height;
		const g = c.getContext("2d");
		g.fillStyle = "#08090b"; g.fillRect(0, 0, c.width, c.height);
		drawScene(g, E.view);
		return c;
	}
	// the part of the art the editor shows (art px: centre and size), for the game view to follow
	function region() {
		if (!E.art) return null;
		resize();
		const [cx, cy] = viewCentre();
		return { d: E.did, cx, cy, w: canvas.width / E.view.scale, h: canvas.height / E.view.scale };
	}
	return { init, setObjects, renderList, select, draw, encode, decode, save, snapshot, setView, setMode, setDepth, fit, region, follow: () => $("cap-follow-view").checked,
		current: () => E.did, dirty: () => E.dirty,
		hot: () => E.hot, view: () => Object.assign({}, E.view), DEFAULT_BANK_SHADE };
})();
