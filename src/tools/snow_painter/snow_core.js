"use strict";
// The snow maths with no DOM (HB-0905), shared by the page and the bake workers (snow_worker.js):
//   season    - the base depth from the date (server values), the storm cap, the drawn level.
//   drift     - a smooth world-space noise seeded per map: depth on grass = level x drift factor.
//   burial    - wraps GrassCore.bakeChunk so the blades are cut to half (height and count) in light snow and to none in deep
//               snow, from the local depth (clump crowns feel less, bald ground holds less). The grass code itself is
//               untouched; sim.js draws the cut blades as usual.
// Depth runs 0 (bare) .. 1 (the deepest drift the look allows); look.client.depth_px turns it into world px.
const SnowCore = (() => {
	const MONTH_DAYS = [31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31];   // the season ends on 28 Feb (leap day reads as 28)
	const NOV = 11, DEC = 12, JAN = 1, FEB = 2;
	const FEB_DAYS = 28, NOV_DAYS = 30;
	const DRIFT_GAIN = 1.2;          // drift_strength 1: the factor runs 1 - 1.2 .. 1 + 1.2 (clamped at 0): bare scoops and deep banks
	const DRIFT_FINE_SHARE = 0.2;    // the second octave's share of the drift noise (low: broad undulation, not lumps)
	const DRIFT_FINE_SCALE = 2.3;    // the second octave's frequency, against the first
	const DRIFT_SALT = 9013;         // keeps the drift field apart from the grass patchiness (same per-map seed)
	const MIN_BLADE_CAP_PX = 12, MAX_BLADE_PX = 32;   // the grass bake's clamp(height_max, 12, 32) (grass_core.js, HB-0827)
	const HIDDEN_VMAX = -1;          // a blade whose density window ends below 0 is never shown (sim.js visibleHeight)

	function clamp01(v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
	function ease(u) { u = clamp01(u); return u * u * (3 - 2 * u); }
	function lerp(a, b, t) { return a + (b - a) * t; }
	// the grass bake's hash (grass_core.js), so the snow fields are as stable as the blades
	function hash(x, y, salt) {
		let h = (x * 374761393 + y * 668265263 + salt * 2147483647) | 0;
		h = Math.imul(h ^ (h >>> 13), 1274126177);
		h ^= h >>> 16;
		return (h >>> 0) / 4294967296;
	}
	function mapSeed(name) {   // FNV-1a of the map name, as the grass patchiness
		let h = 2166136261;
		for (let i = 0; i < name.length; i++) h = Math.imul(h ^ name.charCodeAt(i), 16777619);
		return ((h >>> 0) % 1000003) + DRIFT_SALT;
	}
	function valueNoise(x, y, seed) {
		const ix = Math.floor(x), iy = Math.floor(y), fx = x - ix, fy = y - iy;
		const sx = fx * fx * (3 - 2 * fx), sy = fy * fy * (3 - 2 * fy);
		const a = hash(ix, iy, seed), b = hash(ix + 1, iy, seed), c = hash(ix, iy + 1, seed), d = hash(ix + 1, iy + 1, seed);
		const top = a + (b - a) * sx, bottom = c + (d - c) * sx;
		return top + (bottom - top) * sy;
	}
	// 0..1, mean ~0.5: two octaves in world px
	function drift(wx, wy, scale, seed) {
		const u = wx / scale, v = wy / scale;
		return (1 - DRIFT_FINE_SHARE) * valueNoise(u, v, seed) + DRIFT_FINE_SHARE * valueNoise(u * DRIFT_FINE_SCALE + 17.1, v * DRIFT_FINE_SCALE + 5.3, seed + 31);
	}
	function driftFactor(n, strength) { return Math.max(0, 1 + strength * (2 * n - 1) * DRIFT_GAIN); }

	// ---- the season (server values, snow.md sect. 3) ----
	function inSeason(month) { return month >= NOV || month <= FEB; }
	// month 1..12, day 1..31 with a fraction (blended by day, never a jump on the 1st)
	function seasonBase(month, day, S) {
		if (month === NOV) return S.nov_end_depth * ease((day - 1) / (NOV_DAYS - 1));
		if (month === DEC) return lerp(S.nov_end_depth, S.peak_depth, ease((day - 1) / Math.max(1, S.peak_ramp_days - 1)));
		if (month === JAN) return S.peak_depth;
		if (month === FEB) return lerp(S.peak_depth, S.feb_end_depth, ease((day - 1) / (FEB_DAYS - 1)));
		return 0;
	}
	function stormCap(month, S) {
		if (month === DEC || month === JAN) return S.cap_heavy;
		return inSeason(month) ? S.cap_light : 0;
	}
	// the drawn level: base + accumulation (0..1 of the storm cap), never above 1; 0 out of season (no snow system runs)
	function level(month, day, acc, S) {
		if (!inSeason(month)) return 0;
		return Math.min(1, seasonBase(month, day, S) + clamp01(acc) * stormCap(month, S));
	}
	// day of year 0..364 (fractional) -> { month 1..12, day 1..31 with the fraction }
	function dateOf(doy) {
		let d = ((doy % 365) + 365) % 365, m = 0;
		while (d >= MONTH_DAYS[m]) { d -= MONTH_DAYS[m]; m++; }
		return { month: m + 1, day: d + 1 };
	}
	function dayOfYear(month, day) {
		let d = 0;
		for (let m = 0; m < month - 1; m++) d += MONTH_DAYS[m];
		return d + day - 1;
	}

	// ---- clumps and bald spots under snow (user, 2026-12-08: "the clumps should behave naturally") ----
	// dome 0 (rim / no clump) .. 1 (a clump's crown); grow 0 (bald) .. 1 (grass), both from the grass bake's own fields
	// an even blanket (user, 2026-12-08: "it looks clumpy, like it didn't fall evenly"): clumps barely lift the snow
	const BALD_HOLD = 0.7;       // bald ground holds 70 % of the snow the grass round it holds
	const MOUND_GAIN = 0.06;     // a clump's crown lifts the snow 6 %: never a dome
	const CROWN_RELIEF = 0.3;    // the crown's tufts feel 30 % less depth (the last to go under)
	function holdOf(grow) { return BALD_HOLD + (1 - BALD_HOLD) * clamp01(grow); }
	function moundOf(dome) { return 1 + MOUND_GAIN * clamp01(dome); }
	function crownOf(dome) { return 1 - CROWN_RELIEF * clamp01(dome); }
	// grass shows through only in a few small, sparse patches where the snow lies thinnest
	const THIN_SCALE = 26;       // px: a patch is under a cell of this noise across
	const THIN_FROM = 0.8;       // the noise's top few percent thins the snow
	// superseded (snow.md sect. 2, current rule: "we should hide the grass when the snow is covering it"): no thin patches
	const THIN_DEPTH = 0;
	const THIN_SALT = 6151;
	function thinOf(wx, wy, seed) { return 1 - THIN_DEPTH * ease((valueNoise(wx / THIN_SCALE, wy / THIN_SCALE, seed + THIN_SALT) - THIN_FROM) / (1 - THIN_FROM)); }

	// ---- grass under snow (user, 2026-12-08: "reduced by half or to none while the snow is visible") ----
	const CUT_LIGHT = 0.5;       // light snow: half the blades, at half height
	const DEEP_EASE_FROM = 0.5;  // the cut eases from half to none between half the light / deep threshold and the threshold
	const CUT_SALT = 7717;       // which blades a half cut keeps (stable per root)
	// snow depth in px at a grass root, before the clump and bald terms (the grass-edge softening is left out here)
	function rootPx(wx, wy, P) { return P.level * driftFactor(drift(wx, wy, P.drift_scale, P.seed), P.drift_strength) * P.depth_px; }
	const VISIBLE_PX = 1;        // snow shows from about 1 px of depth: the cut reaches half by then
	const COVERED_SHARE = 2;     // the blades are all under by 2 x cover_px of depth (cover_px 2.5: 5 px)
	// the share of a blade kept (its height, and the chance it stays): px = the local snow, deepPx = the same with the
	// crown's relief. 1 bare, half once snow shows (VISIBLE_PX), then easing to none from half the light / deep threshold
	// to the threshold (depth), so a crown's tufts are the last to go
	// Superseded in part (snow.md sect. 2, "The grass should be covered by the snow, small patches can come through"): the
	// half cut holds only for the thinnest dusting; past it the blades go under by COVERED_SHARE x cover_px of depth, so a
	// settled blanket shows grass only in the thin patches (thinOf), where the snow stays under that
	function bladeShare(px, deepPx, P) {
		if (px <= 0) return 1;
		const covered = Math.max(VISIBLE_PX * 2, P.cover_px * COVERED_SHARE);
		const light = (1 + (CUT_LIGHT - 1) * ease(px / VISIBLE_PX)) * (1 - ease((deepPx - VISIBLE_PX) / (covered - VISIBLE_PX)));
		const u = deepPx / P.depth_px, t0 = P.threshold * DEEP_EASE_FROM;
		return light * (1 - ease((u - t0) / Math.max(1e-6, P.threshold - t0)));
	}
	// each pass's clump / bald field in the chunk's area (GrassCore.S still holds it after bakeChunk), by pass id
	function passFields(job, core) {
		const F = [];
		for (const p of job.look.passes) {
			const f = core.fieldOf(p);
			if (f.v || f.grow) F[core.passId(p.name)] = f;
		}
		return F;
	}
	// job.opts.snow = { level, depth_px, drift_strength, drift_scale, seed, threshold, cover_px }; job.look = the bake's look
	function bury(out, job, core) {
		const P = job.opts.snow, b = out.blades, n = out.blades_n, T = { lo: [], hi: [], cap: [] }, A = core.S;
		for (const p of job.look.passes) {
			const id = core.passId(p.name), lo = Math.min(p.height_min, p.height_max), hi = Math.max(p.height_min, p.height_max);
			T.lo[id] = lo; T.hi[id] = hi; T.cap[id] = Math.max(MIN_BLADE_CAP_PX, Math.min(MAX_BLADE_PX, hi));
		}
		const F = passFields(job, core);
		let hidden = 0;
		for (let i = 0; i < n; i++) {
			const id = b.pid[i];
			if (T.lo[id] === undefined) continue;
			let dome = 0, grow = 1;
			const f = F[id], ax = b.x[i] - A.x0, ay = b.y[i] - A.y0;
			if (f && ax >= 0 && ay >= 0 && ax < A.W && ay < A.H) {
				const fp = core.fieldAt(f, ax, ay);
				if (f.v) dome = f.v[fp];
				if (f.grow) grow = f.grow[fp];
			}
			const px = rootPx(b.x[i], b.y[i], P) * holdOf(grow) * moundOf(dome) * thinOf(b.x[i], b.y[i], P.seed), s = bladeShare(px, px * crownOf(dome), P);
			if (s >= 1) continue;
			if (s <= 0 || hash(b.x[i], b.y[i], CUT_SALT) >= s) { b.vmax[i] = HIDDEN_VMAX; hidden++; continue; }
			// the height sim.js would draw (visibleHeight), cut; written as an absolute height so the cap cannot undo it
			const h = Math.max(1, Math.min(T.cap[id], Math.round(T.lo[id] * b.ha[i] + T.hi[id] * b.hb[i] + b.hc[i])));
			b.ha[i] = 0; b.hb[i] = 0; b.hc[i] = Math.max(1, Math.round(h * s));
		}
		out.buried = hidden;
		frost(out, P);
		return out;
	}
	// light snow frosts the blades that poke through (user, 2026-12-08: "it should be tinted with the snow pixel slightly. 25%
	// snow, 75% grass pixel"): the ground colours the blades are stretched from lean P.frost toward the snow colour once snow
	// shows (VISIBLE_PX of depth)
	const FROST_RGB = [240, 244, 250];
	function frost(out, P) {
		const g = out.colour && out.colour.ground, k = (P.frost || 0) * ease(P.level * P.depth_px / VISIBLE_PX);
		if (!g || k <= 0) return;
		for (let i = 0; i < g.length; i += 4) for (let c = 0; c < 3; c++) g[i + c] = g[i + c] * (1 - k) + FROST_RGB[c] * k;
	}
	function patchBake(core) {
		if (core.snowPatched) return;
		const bake = core.bakeChunk;
		core.bakeChunk = function (job, frames) {
			const out = bake(job, frames);
			return job.opts && job.opts.snow && job.opts.snow.level > 0 ? bury(out, job, core) : out;
		};
		core.snowPatched = true;
	}

	return { clamp01, ease, lerp, hash, mapSeed, valueNoise, drift, driftFactor, inSeason, seasonBase, stormCap, level, dateOf,
		dayOfYear, rootPx, bladeShare, holdOf, moundOf, crownOf, thinOf, patchBake, MONTH_DAYS };
})();
if (typeof module !== "undefined") module.exports = SnowCore;   // a Node check
