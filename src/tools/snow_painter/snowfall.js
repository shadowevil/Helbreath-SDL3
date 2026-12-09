"use strict";
// Snowfall (HB-0905, snow.md sect. 6) from the generated flake art (build/snowflakes/snowflakes_sheet.png + .json, made
// by src/tools/snowflake_art/snowflake_art.py). Like the client's rain drops (weather.cpp reseed_drop: impact_x / impact_y),
// each flake picks a world landing point inside the view at spawn and is drawn from that point and its height: its path
// is solved back from the landing point, so it always lands exactly there, then leaves a faint settle mark that fades.
// It floats: a slow descent with small speed changes (it hangs a moment, then drifts on), its own slow sway along the
// other ground axis, a flutter, a spiral on some flakes, and the wind's gusts carrying it along a ground axis (34 deg on
// screen). Near the ground the sway, spiral and flutter calm and it settles softly. Height draws at cos 42.3 = 0.74;
// nearer flakes (landing lower on the screen) are larger; sizes step 12 -> 6 -> 3 -> 1 px as a flake nears the ground; a
// tumble squashes it to 0.67; its glint layer flashes when a facet faces the light. Sprites draw at native size.
const Snowfall = (() => {
	const HEIGHT_SCALE = 0.74;                 // cos 42.3 deg: screen px per ground unit of height
	const AXIS_X = [Math.cos(34 * Math.PI / 180), Math.sin(34 * Math.PI / 180)];    // the wind's ground axis on screen
	const AXIS_Z = [-Math.cos(34 * Math.PI / 180), Math.sin(34 * Math.PI / 180)];   // the other ground axis (the sway)
	// descent: slow, each flake its own pace, with a slow speed wave deep enough that a flake hangs a moment
	const FALL_SPEED = [38, 62];               // ground units / s (a tile is 32): about 8-15 s from the top of the view
	const HANG_DEPTH = 0.65;                   // the speed wave: 0.35 .. 1.65 x the flake's pace
	const HANG_HZ = [0.12, 0.3];
	const SPAWN_HEIGHT_SHARE = [0.5, 1.25];    // the start height, as a share of the view height (in ground units)
	const SPAWN_MARGIN = 0.15;                 // landing points reach this share past every edge of the view (weather.cpp)
	// wind: along the ground axis, with gusts (the grass wind's gusts are not shared in the painter)
	const WIND_BASE = 14, WIND_GUST = 12, GUST_PERIOD_S = 7;   // ground units / s
	// float: sway, flutter and spiral, calming near the ground
	const SWAY_AMP = 9, SWAY_HZ = [0.15, 0.35];       // ground units along the other axis
	const FLUTTER_AMP = 1.2, FLUTTER_HZ = [1.5, 3];   // a small quick side flutter
	const SPIRAL_SHARE = 0.35, SPIRAL_R = 5, SPIRAL_HZ = [0.25, 0.5];   // some flakes circle as they come down
	const CALM_HEIGHT = 70;                    // below this height the float calms to nothing at touchdown
	const SETTLE_S = 0.8;                      // the settle mark fades over this long
	const SETTLE_ALPHA = 0.5;
	// size, tiers, light
	const STEP_LARGE = 90, STEP_MEDIUM = 45, STEP_SMALL = 18;   // above: at most 12 / 6 / 3 px; below the last: 1 px
	const LEVEL_SQUASH = 0.673;                // a level crystal is drawn at this height ratio
	const TUMBLE_HZ = [0.2, 0.6];
	// landing row share of the view -> largest size, alpha. Glassy: even the nearest flake shows the world through it
	// (user, 2026-12-08: big opaque flakes read as stickers); the glint flash keeps its own strength (GLINT_ALPHA)
	const TIERS = [[0.34, 3, 0.35], [0.68, 6, 0.45], [Infinity, 12, 0.55]];
	const GLINT_ALPHA = 0.95;
	const FACETS = 6, GLINT_POWER = 10;        // six-fold: a facet faces the light every 60 deg; the flash sharpness
	const DENSITY_PER_MPX = 900;               // flakes per million view px at precipitation 1 and intensity 1
	const MIN_DENSITY_SHARE = 0.25;            // intensity 0 keeps a quarter of the flakes ("minimal but still visible")
	const SIZES = [1, 3, 6, 12];
	let art = null, flakes = [], settles = [], designs = [], started = false, clock = 0;

	async function load() {
		const [meta, img] = await Promise.all([fetch("/api/flakes.json").then(r => r.ok ? r.json() : null),
			new Promise(ok => { const i = new Image(); i.onload = () => ok(i); i.onerror = () => ok(null); i.src = "/api/flakes.png"; })]);
		if (!meta || !img) return false;
		const by = {};
		for (const f of meta.frames) ((by[f.design] = by[f.design] || {})[f.size] = by[f.design][f.size] || {})[f.layer] = f;
		designs = Object.keys(by);
		art = { img, by };
		return true;
	}
	function ready() { return !!art; }
	const rnd = (a, b) => a + Math.random() * (b - a);
	function spawn(clip, initial) {
		const share = rnd(-SPAWN_MARGIN, 1 + SPAWN_MARGIN), tier = TIERS.find(t => share < t[0]);
		let h = clip.h / HEIGHT_SCALE * rnd(SPAWN_HEIGHT_SHARE[0], SPAWN_HEIGHT_SHARE[1]);
		if (initial) h *= Math.random();   // a fresh fall spreads its arrivals (weather.cpp initial fill)
		return { ix: clip.x + clip.w * rnd(-SPAWN_MARGIN, 1 + SPAWN_MARGIN), iy: clip.y + clip.h * share, h,
			v: rnd(FALL_SPEED[0], FALL_SPEED[1]), hang: rnd(HANG_HZ[0], HANG_HZ[1]), size: tier[1], alpha: tier[2],
			design: designs[(Math.random() * designs.length) | 0], spin: Math.random() * Math.PI * 2, tumble: rnd(TUMBLE_HZ[0], TUMBLE_HZ[1]),
			sway: rnd(SWAY_HZ[0], SWAY_HZ[1]), flutter: rnd(FLUTTER_HZ[0], FLUTTER_HZ[1]), spiral: Math.random() < SPIRAL_SHARE ? rnd(SPIRAL_HZ[0], SPIRAL_HZ[1]) * (Math.random() < 0.5 ? -1 : 1) : 0,
			phase: Math.random() * Math.PI * 2 };
	}
	function sizeAt(f) { return Math.min(f.size, f.h > STEP_LARGE ? 12 : f.h > STEP_MEDIUM ? 6 : f.h > STEP_SMALL ? 3 : 1); }
	function windNow(t) { return WIND_BASE + WIND_GUST * Math.sin(t * 2 * Math.PI / GUST_PERIOD_S); }
	// dt s; clip = the view in world px; precip 0..1; intensity 0..1
	function step(dt, clip, precip, intensity) {
		if (!art) return;
		clock += dt;
		const want = Math.round(clip.w * clip.h / 1e6 * DENSITY_PER_MPX * precip * (MIN_DENSITY_SHARE + (1 - MIN_DENSITY_SHARE) * intensity));
		while (flakes.length < want) flakes.push(spawn(clip, !started));
		started = flakes.length > 0;
		if (flakes.length > want) flakes.length = want;
		for (let i = 0; i < flakes.length; i++) {
			const f = flakes[i];
			f.h -= f.v * (1 + HANG_DEPTH * Math.sin(clock * 2 * Math.PI * f.hang + f.phase)) * dt;
			f.spin += f.tumble * 2 * Math.PI * dt;
			if (f.h <= 0) { settles.push({ x: f.ix, y: f.iy, t: clock, a: f.alpha }); flakes[i] = spawn(clip, false); }
		}
		settles = settles.filter(s => clock - s.t < SETTLE_S);
	}
	// the flake's offset from its landing point at its height: the wind it has still to ride (the gust now, over the time
	// left to fall) along the wind axis, plus the float terms that calm to nothing at touchdown
	function offset(f, t) {
		const calm = SnowCore.ease(f.h / CALM_HEIGHT), ride = windNow(t) * f.h / f.v;
		const sway = SWAY_AMP * Math.sin(t * 2 * Math.PI * f.sway + f.phase) + FLUTTER_AMP * Math.sin(t * 2 * Math.PI * f.flutter + f.phase * 3);
		let ox = -ride * AXIS_X[0] + calm * sway * AXIS_Z[0], oy = -ride * AXIS_X[1] + calm * sway * AXIS_Z[1];
		if (f.spiral) { const a = t * 2 * Math.PI * f.spiral + f.phase; ox += calm * SPIRAL_R * Math.cos(a); oy += calm * SPIRAL_R * Math.sin(a) * LEVEL_SQUASH; }
		return [ox, oy - f.h * HEIGHT_SCALE];
	}
	function draw(g, clip, lightDeg, glintGain) {
		if (!art) return 0;
		const L = lightDeg * Math.PI / 180, t = clock;
		let n = 0;
		for (const s of settles) {   // the faint settle mark where a flake landed
			g.globalAlpha = SETTLE_ALPHA * s.a * (1 - (t - s.t) / SETTLE_S);
			g.fillStyle = "#ffffff"; g.fillRect(Math.round(s.x - clip.x), Math.round(s.y - clip.y), 1, 1);
		}
		for (const f of flakes) {
			const [ox, oy] = offset(f, t), sx = Math.round(f.ix + ox - clip.x), sy = Math.round(f.iy + oy - clip.y);
			if (sx < -12 || sy < -12 || sx > clip.w + 12 || sy > clip.h + 12) continue;
			const size = sizeAt(f), fr = art.by[f.design][size];
			if (!fr) continue;
			const calm = SnowCore.ease(f.h / CALM_HEIGHT);
			const tumble = 1 - (1 - LEVEL_SQUASH) * (calm * (0.5 + 0.5 * Math.cos(f.spin)) + (1 - calm));   // lies level at landing
			const body = fr.body, hh = Math.max(1, Math.round(body.h * (size >= 6 ? tumble : 1)));        // squash by row drop
			g.globalAlpha = f.alpha;
			g.drawImage(art.img, body.x, body.y, body.w, body.h, sx - (body.w >> 1), sy - (hh >> 1), body.w, hh);
			if (fr.glint && glintGain > 0) {
				const a = Math.pow(Math.max(0, Math.cos(FACETS * (f.spin - L))), GLINT_POWER) * glintGain;
				if (a > 0.02) {
					const gh = Math.max(1, Math.round(fr.glint.h * hh / body.h));
					g.globalAlpha = Math.min(1, a) * GLINT_ALPHA;
					g.globalCompositeOperation = "lighter";
					g.drawImage(art.img, fr.glint.x, fr.glint.y, fr.glint.w, fr.glint.h, sx - (fr.glint.w >> 1), sy - (gh >> 1), fr.glint.w, gh);
					g.globalCompositeOperation = "source-over";
				}
			}
			n++;
		}
		g.globalAlpha = 1;
		return n;
	}
	function clear() { flakes = []; settles = []; started = false; }
	return { load, ready, step, draw, clear, SIZES, count: () => flakes.length };
})();
