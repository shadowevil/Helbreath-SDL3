"use strict";
// The game-view light preview: a port of the client's night light layer (in_game_screen.cpp ~2645-2955,
// in_game_screen_lighting.cpp, ui_effects.h glow_falloff / make_cone_glow, light_source.h fills), in JavaScript.
// Constants carry the client's names. What it does NOT reproduce is listed in DIFFERENCES (shown in the page).
//
// Cheap by construction, the way the client does it: the pool is a 256 px ground-space glow SPRITE baked once per
// shape (cone, rung, tint) and drawn with the canvas's own compositor ('lighter' into a light layer, 'multiply'
// over the world). A frame only changes the draw scale (flicker reach), alpha (flicker brightness) and rotation
// (sway), so animating costs a handful of drawImage calls, never a per-pixel loop.
const LightPreview = (() => {
	const POOL_BEAM_FRACTION = 0.43, POOL_BEAM_SHARE = 0.72, POOL_FIELD_SHARE = 0.473;
	const POOL_FIELD_POWER = 3.0, POOL_BEAM_POWER = 1.6;
	const BEAM_PLATEAU_MAX = 0.62, BEAM_LADDER_STEPS = 6;
	const LIT_SOURCE_POOL_SHARE = 0.375;
	const SOURCE_CORE_RADIUS = 17, SOURCE_CORE_WHITEN = 0.55, SOURCE_CORE_ALPHA = 235, SOURCE_CORE_OVERDRIVE = 1.95;
	const SOURCE_CORE_MIN_PASS = 0.5, SOURCE_HALO_RADIUS = 46, SOURCE_HALO_ALPHA = 66;
	const FLAME_BRIGHTNESS_MAX = 4.0;
	const LAMP_LIGHT_NIGHT = 0.35, LAMP_DOUSE_NIGHT = 0.28;
	const SUN_FILL = [255, 244, 202], MOON_FILL = [56, 68, 100];
	const FLAME_WAVE = [[0.64, 1.0, 0.0], [0.25, 1.87, 1.7], [0.11, 3.19, 4.1]];   // flame_wave_a/b/c (in_game_screen.h)
	const FLAME_SWAY_PHASE = 2.9;                  // flame_sway_phase
	const FLICKER_SEED_PER_X = 0.017, FLICKER_SEED_PER_Y = 0.011, SWAY_RATE = 0.83;   // in_game_screen_lighting.cpp:318-320
	const GLOW_TEXTURE = 256;                      // night_glow_texture_size
	const DEG = Math.PI / 180;

	const DIFFERENCES = [
		"No sprite occlusion: the client hides a pool (and, with the new depth test, the flame) behind a sprite standing in front of it; here every light shows over everything.",
		"No cast shadows: objects, players and trees drop none from these lights.",
		"No cloud or weather shadows, no player focus light, no night vignette.",
		"The pool is a 256 px glow sprite scaled to the pool, as in the client; passes are blended by the canvas, so a very bright pool can differ by a shade.",
		"Flicker and sway use the client's formula and seed from the pool centre's world position; the clock is this page's own, so the phase will not match a given client frame.",
		"The sun side of the time slider is a flat fill (the client eases the sun's colour through dawn and dusk); night 1.00 is the client's midnight fill.",
		"Tile art is flat: no shader effects (water) are applied.",
		"Object art uses the extracted frame at its pivot; a tinted or faded object is drawn plain.",
	];

	function glowFalloff(d, plateau, power) {
		if (d >= 1) return 0;
		if (d <= plateau) return 1;
		return Math.pow(1 - (d - plateau) / (1 - plateau), power);
	}
	function smoothstep01(t) { const c = Math.min(1, Math.max(0, t)); return c * c * (3 - 2 * c); }

	function flameNoise(t) {   // in_game_screen_lighting.cpp:100-105
		let sum = 0;
		for (const [weight, rate, phase] of FLAME_WAVE) sum += weight * Math.sin(t * rate + phase);
		return sum;
	}

	function fillFor(night) {
		const ts = 1 - night;
		return [0, 1, 2].map((i) => Math.round(Math.min(255, SUN_FILL[i] * ts + MOON_FILL[i] * night)));
	}
	function lampsOn(night) { return night >= LAMP_LIGHT_NIGHT; }

	function beamRungFor(poolIntensity) {
		const strength = Math.min(1, Math.max(0, poolIntensity));
		return Math.round(strength * (BEAM_LADDER_STEPS - 1));
	}
	function beamPlateauForRung(rung) { return BEAM_PLATEAU_MAX * rung / (BEAM_LADDER_STEPS - 1); }

	// An emitter from an effective light and the art/cell origin in region px. `world` = the region's world-px offset,
	// so the flicker seed is the client's (world_x * 0.017 + world_y * 0.011 of the pool centre).
	function emitterFrom(light, originX, originY, seconds, worldX, worldY) {
		const flicker = light.flicker == null ? 0.10 : Math.min(0.75, Math.max(0, light.flicker));
		const sway = light.flicker_sway_degrees || 0;
		const period = Math.max(0.02, light.flicker_seconds == null ? 0.55 : light.flicker_seconds);
		const brightness = Math.min(FLAME_BRIGHTNESS_MAX, light.brightness);
		const pool = Math.min(FLAME_BRIGHTNESS_MAX, light.pool_brightness == null ? light.brightness : light.pool_brightness);
		const cx = originX + light.ambient_x, cy = originY + light.ambient_y;
		let flickerScale = 1, facing = light.cone_facing_degrees == null ? 90 : light.cone_facing_degrees;
		if (seconds != null && (flicker > 0 || sway > 0)) {
			const t = seconds / period, seed = (cx + (worldX || 0)) * FLICKER_SEED_PER_X + (cy + (worldY || 0)) * FLICKER_SEED_PER_Y;
			flickerScale = 1 + flicker * flameNoise(t + seed);
			facing += sway * flameNoise(t * SWAY_RATE + seed + FLAME_SWAY_PHASE);
		}
		return {
			cx, cy, fx: originX + light.x, fy: originY + light.y,
			rx: light.ambient_x_width * 32, ry: light.ambient_y_height * 32,
			intensity: brightness, pool, flickerScale,
			tint: light.tint || [255, 176, 105],
			hard: light.pool_rim !== false,
			coneDegrees: Math.min(360, Math.max(1, light.cone_degrees == null ? 360 : light.cone_degrees)),
			coneFacing: facing,
			coneSoftness: Math.min(1, Math.max(0, light.cone_softness == null ? 0.45 : light.cone_softness)),
			haloRadius: light.halo_radius > 0 ? light.halo_radius : 0,
			haloTint: light.halo_tint || null,
		};
	}

	// ---- sprites (baked once per shape) ---------------------------------------------------------------
	const spriteCache = new Map();
	const MAX_SPRITES = 64;

	function remember(key, build) {
		let s = spriteCache.get(key);
		if (!s) {
			s = build();
			spriteCache.set(key, s);
			if (spriteCache.size > MAX_SPRITES) spriteCache.delete(spriteCache.keys().next().value);
		}
		return s;
	}

	function lut(plateau, power) {
		return remember("lut" + plateau.toFixed(3) + "/" + power, () => {
			const table = new Float32Array(1025);
			for (let i = 0; i <= 1024; i++) table[i] = glowFalloff(i / 1024, plateau, power);
			return table;
		});
	}

	// The pool's ground-space glow, facing +x (make_cone_glow): alpha = share-weighted field+beam, RGB = the tint.
	function poolSprite(em) {
		const plateau = beamPlateauForRung(beamRungFor(em.pool));
		const key = ["pool", em.hard ? 1 : 0, plateau.toFixed(3), em.coneDegrees.toFixed(1), em.coneSoftness.toFixed(2), em.tint.join(",")].join("|");
		return remember(key, () => {
			const canvas = document.createElement("canvas");
			canvas.width = canvas.height = GLOW_TEXTURE;
			const c = canvas.getContext("2d"), image = c.createImageData(GLOW_TEXTURE, GLOW_TEXTURE), px = image.data;
			const fieldLut = lut(0, POOL_FIELD_POWER), beamLut = lut(plateau, POOL_BEAM_POWER);
			const shareF = em.hard ? POOL_FIELD_SHARE : 1, shareB = em.hard ? POOL_BEAM_SHARE : 0, peak = shareF + shareB;
			const half = em.coneDegrees * 0.5 * DEG, solid = half * (1 - em.coneSoftness), coned = em.coneDegrees < 360;
			const centre = GLOW_TEXTURE / 2;
			for (let y = 0; y < GLOW_TEXTURE; y++) {
				const dy = (y + 0.5 - centre) / centre;
				for (let x = 0; x < GLOW_TEXTURE; x++) {
					const dx = (x + 0.5 - centre) / centre;
					const d = Math.sqrt(dx * dx + dy * dy);
					if (d >= 1) continue;
					let amount = shareF * fieldLut[(d * 1024) | 0];
					if (shareB > 0) { const b = d / POOL_BEAM_FRACTION; if (b < 1) amount += shareB * beamLut[(b * 1024) | 0]; }
					amount /= peak;
					if (coned) {
						const off = Math.abs(Math.atan2(dy, dx));
						if (off >= half) continue;
						if (off > solid) amount *= 1 - smoothstep01((off - solid) / Math.max(1e-6, half - solid));
					}
					const i = (y * GLOW_TEXTURE + x) * 4;
					px[i] = em.tint[0]; px[i + 1] = em.tint[1]; px[i + 2] = em.tint[2]; px[i + 3] = Math.round(amount * 255);
				}
			}
			c.putImageData(image, 0, 0);
			return { canvas, peak, coned };
		});
	}

	// The soft round glow of the halo and the core (make_glow, plateau 0).
	function glowSprite(tint) {
		return remember("glow|" + tint.join(","), () => {
			const canvas = document.createElement("canvas");
			canvas.width = canvas.height = GLOW_TEXTURE;
			const c = canvas.getContext("2d"), image = c.createImageData(GLOW_TEXTURE, GLOW_TEXTURE), px = image.data;
			const table = lut(0, POOL_FIELD_POWER), centre = GLOW_TEXTURE / 2;
			for (let y = 0; y < GLOW_TEXTURE; y++) {
				for (let x = 0; x < GLOW_TEXTURE; x++) {
					const dx = (x + 0.5 - centre) / centre, dy = (y + 0.5 - centre) / centre;
					const d = Math.sqrt(dx * dx + dy * dy);
					if (d >= 1) continue;
					const i = (y * GLOW_TEXTURE + x) * 4;
					px[i] = tint[0]; px[i + 1] = tint[1]; px[i + 2] = tint[2]; px[i + 3] = Math.round(table[(d * 1024) | 0] * 255);
				}
			}
			c.putImageData(image, 0, 0);
			return canvas;
		});
	}

	// ---- drawing --------------------------------------------------------------------------------------
	function drawPool(c, em) {
		const reach = Math.sqrt(Math.max(0, em.flickerScale));      // the pool breathes with the flame (pool_reach_scale)
		const radius = em.rx * reach;
		if (radius <= 0 || em.ry <= 0) return;
		const sprite = poolSprite(em);
		const total = em.pool * LIT_SOURCE_POOL_SHARE * sprite.peak * Math.max(0, em.flickerScale);
		if (total <= 0) return;
		const passes = Math.max(1, Math.ceil(total));
		c.save();
		c.globalCompositeOperation = "lighter";
		c.globalAlpha = total / passes;
		c.translate(em.cx, em.cy);
		c.scale(1, em.ry / em.rx);                                   // flatten AFTER rotating, as the client does
		if (sprite.coned) c.rotate(em.coneFacing * DEG);
		for (let p = 0; p < passes; p++) c.drawImage(sprite.canvas, -radius, -radius, radius * 2, radius * 2);
		c.restore();
	}

	function drawGlow(c, cx, cy, radius, tint, alpha) {
		if (alpha <= 0) return;
		c.globalAlpha = Math.min(1, alpha);
		c.drawImage(glowSprite(tint), cx - radius, cy - radius, radius * 2, radius * 2);
	}

	function drawSource(c, em) {
		if (em.intensity <= 0) return;
		const lit = em.intensity * em.flickerScale;
		const haloAlpha = Math.min(255, Math.max(0, Math.round(SOURCE_HALO_ALPHA * lit)));
		drawGlow(c, em.fx, em.fy, em.haloRadius > 0 ? em.haloRadius : SOURCE_HALO_RADIUS, em.haloTint || em.tint, haloAlpha / 255);
		const white = (v) => Math.round(v + (255 - v) * SOURCE_CORE_WHITEN);
		const coreTint = [white(em.tint[0]), white(em.tint[1]), white(em.tint[2])];
		let total = SOURCE_CORE_ALPHA * SOURCE_CORE_OVERDRIVE * lit;
		while (total > SOURCE_CORE_MIN_PASS) {
			drawGlow(c, em.fx, em.fy, SOURCE_CORE_RADIUS, coreTint, Math.min(255, Math.round(total)) / 255);
			total -= 255;
		}
	}

	let lightCanvas = null;
	// target: a 2D context sized like the world; world: the composited ground+objects canvas.
	function render(target, world, emitters, night) {
		const W = world.width, H = world.height;
		if (!lightCanvas) lightCanvas = document.createElement("canvas");
		if (lightCanvas.width !== W || lightCanvas.height !== H) { lightCanvas.width = W; lightCanvas.height = H; }
		const lc = lightCanvas.getContext("2d");
		const on = lampsOn(night);
		lc.globalCompositeOperation = "source-over";
		lc.globalAlpha = 1;
		const fill = fillFor(night);
		lc.fillStyle = "rgb(" + fill.join(",") + ")";
		lc.fillRect(0, 0, W, H);
		if (on) for (const em of emitters) drawPool(lc, em);
		target.globalCompositeOperation = "source-over";
		target.globalAlpha = 1;
		target.drawImage(world, 0, 0);
		target.globalCompositeOperation = "multiply";                // world * light (end_light_layer)
		target.drawImage(lightCanvas, 0, 0);
		target.globalCompositeOperation = "lighter";                 // the halos and cores, added over the lit frame
		if (on) for (const em of emitters) drawSource(target, em);
		target.globalCompositeOperation = "source-over";
		target.globalAlpha = 1;
	}

	return { render, emitterFrom, lampsOn, fillFor, DIFFERENCES, glowFalloff, LAMP_DOUSE_NIGHT, BEAM_LADDER_STEPS };
})();
