// WATER SURFACE (HB-0714): the ground just drawn into the world layer, rippled inside the baked water mask, with
// shore foam, a wet swash band, light shimmer and sparkle. Ported from the locked browser preview
// (plans/completed/water_and_fish.md 1-2). t0 is a copy of the world target; t1 the view mask, aligned 1:1 with it: red = the
// soft per-pixel water mask, green = how much shore foam is allowed (0 at a canal's near lip, whose waterline the wall
// in front hides), blue = the signed shore distance (128 at the waterline, 255 = 32 px in, 0 = 16 px up), alpha = the
// class code: 0 a sticky pixel (a dry tile, a solid object), 1 a front object the pass never draws over, 2 shore or
// bank, 3 and up water with its room to the nearest sticky pixel (255 = froth.z px or more).
// t2 is the fish layer (HB-0721): the ambient fish drawn additively onto black, added under the surface through the
// same rippled sample as the ground, on water pixels only. While it rains, drops ring out on open water (HB-0727).
// Every term is evaluated at four sub-pixel points and averaged, which stands in for the preview's 2x canvas.
// Bindings as light_probe_hlsl.
Texture2D<float4> scene_texture : register(t0, space2);
SamplerState scene_sampler : register(s0, space2);
Texture2D<float4> mask_texture : register(t1, space2);
SamplerState mask_sampler : register(s1, space2);
Texture2D<float4> fish_texture : register(t2, space2);
SamplerState fish_sampler : register(s2, space2);

// SLOT 1, NOT 0: SDL pushes its own fragment constants at slot 0
cbuffer water_params : register(b1, space3)
{
	float4 area;   // target size in px (xy), the world px at target (0,0) (zw)
	float4 motion; // time, ripple strength (px), ripple size, sparkle
	float4 look;   // shimmer, river flow, shore foam, foam reach
	float4 froth;  // wave suds, bubble softness, room cap (px at alpha 1), edge clearance (px)
	float4 fish;   // fish layer gain (0 = no fish this frame, the layer is stale), rain density (0 = dry, HB-0727),
	               // rain clock (s), unused
};

struct pixel_input
{
	float4 position : SV_Position;
	float4 color : COLOR0;
	float2 texcoord : TEXCOORD0;
};

// sine-free hashes (Hoskins): they stay well distributed at the large world coordinates a big map reaches
float2 hash2(float2 p)
{
	float3 p3 = frac(p.xyx * float3(0.1031, 0.1030, 0.0973));
	p3 += dot(p3, p3.yzx + 33.33);
	return frac((p3.xx + p3.yz) * p3.zy);
}

float hash1(float2 p)
{
	float3 p3 = frac(p.xyx * 0.1031);
	p3 += dot(p3, p3.yzx + 33.33);
	return frac((p3.x + p3.y) * p3.z);
}

float noise(float2 p)
{
	float2 i = floor(p);
	float2 f = frac(p);
	f = f * f * (3.0 - 2.0 * f);
	return lerp(lerp(hash1(i), hash1(i + float2(1.0, 0.0)), f.x),
	            lerp(hash1(i + float2(0.0, 1.0)), hash1(i + float2(1.0, 1.0)), f.x), f.y);
}

// (mask, signed px to the waterline, foam allowed) out of one mask sample
float3 mask_of(float4 m)
{
	float d = m.b >= 0.502 ? (m.b - 0.502) / 0.498 * 32.0 : (m.b - 0.502) / 0.502 * 16.0;
	return float3(m.r, d, m.g);
}

// the same at a continuous target position, blended between texels
float3 mask_at(float2 target_px)
{
	return mask_of(mask_texture.SampleLevel(mask_sampler, target_px / area.xy, 0.0));
}

// The centre of the texel holding a target position. Both textures are read there for a guarded sample, so the mask
// texel judged and the scene texel taken are the same one by construction
float2 texel_centre(float2 target_px)
{
	return clamp(floor(target_px), 0.0, area.xy - 1.0) + 0.5;
}

// that mask texel, unblended (the linear sampler returns a texel exactly at its centre): its alpha is a class code
float4 texel_at(float2 target_px)
{
	return mask_texture.SampleLevel(mask_sampler, texel_centre(target_px) / area.xy, 0.0);
}

// alpha codes (water_bake.h, keep in step): 0 sticky, 1 front, 2 shore (not water), 3 + 252 levels of water room
static const float alpha_front_code = 1.0;
static const float alpha_water_from = 2.5; // codes above this are water
static const float alpha_room_base = 3.0;
static const float alpha_room_levels = 252.0;
static const float alpha_scale = 255.0;
// the suds fade in over this many px of room from a sticky edge
static const float suds_room_px = 2.0;

float alpha_code(float4 texel)
{
	return round(texel.a * alpha_scale);
}

bool is_front(float4 texel)
{
	return abs(alpha_code(texel) - alpha_front_code) < 0.5;
}

// the bake's water class (thresholded water, not a front object)
bool is_water(float4 texel)
{
	return alpha_code(texel) > alpha_water_from;
}

// a water pixel's px to the nearest sticky edge (a dry tile or a solid object), up to the room cap; 0 on any other
float room_of(float4 texel)
{
	float code = alpha_code(texel);
	return code < alpha_room_base - 0.5 ? 0.0 : (code - alpha_room_base) / alpha_room_levels * froth.z;
}

// One layer of round bubbles: each grid cell may hold one, which swells in, sits, then pops and rolls a new one.
// Returns (opacity, highlight).
float2 bubbles(float2 p, float cs, float cover, float t, float seed)
{
	float2 cell = floor(p / cs);
	float a = 0.0;
	float h = 0.0;
	float soft = froth.y;
	for (int y = -1; y <= 1; y++)
	{
		for (int x = -1; x <= 1; x++)
		{
			float2 c = cell + float2(x, y);
			float2 r1 = hash2(c + seed);
			float ph = t / (2.5 + 2.0 * r1.y) + r1.x;
			float gen = floor(ph);
			float k = frac(ph);
			float2 r2 = hash2(c + gen * 13.7 + seed);
			if (r2.x > cover)
			{
				continue;
			}
			float2 ctr = (c + 0.2 + 0.6 * hash2(c + gen * 5.3 + seed + 3.1)) * cs;
			float rad = cs * (0.2 + 0.32 * r2.y) * smoothstep(0.0, 0.1, k) * (1.0 - smoothstep(0.9, 1.0, k));
			if (rad < 0.3)
			{
				continue;
			}
			float dd = length(p - ctr);
			float edge = 0.35 + 0.6 * soft;
			float body = 1.0 - smoothstep(rad - edge, rad + edge * 0.6, dd);
			float rim = body * smoothstep(rad - 1.2 - edge, rad - 0.2, dd);
			float halo = (1.0 - smoothstep(rad, rad + (0.6 + rad * 0.9) * soft, dd)) * 0.38 * soft;
			a = max(a, max(rim * 0.85 + body * 0.22, halo));
			float hd = length(p - ctr + float2(0.35, 0.35) * rad);
			h = max(h, body * (1.0 - smoothstep(0.0, max(0.45, rad * 0.28), hd)));
		}
	}
	return float2(a, h);
}

// Foam at a continuous target position: (opacity, highlight, wet bank). It runs on land too: the swash.
float3 foam_at(float2 target_px, float t)
{
	float2 fp = target_px - area.zw; // world px, so the foam stays put while the camera moves
	float3 here = mask_at(target_px);
	float d = here.y;
	float allowed = here.z; // the shore foam and the swash fade out on a no-foam lip; the open-water suds do not
	float reach = look.w;
	float foam = look.z;
	float flow = look.y;
	float clingW = 3.5 * reach;
	float lapW = 15.0 * reach;
	float surge = sin(t * 0.85 * 6.2832 + noise(fp * 0.03) * 4.0) * 0.5 + 0.5;
	float swash = (1.0 + 4.0 * surge) * reach;
	float cling = smoothstep(-swash, -swash + 1.5, d) * (1.0 - smoothstep(0.5, clingW * (0.6 + 0.6 * surge), d));
	float wet = (d < 0.0 ? 1.0 - smoothstep(0.0, 5.5 * reach, -d) : 0.0) * allowed;
	float wave = sin((d / (5.5 * reach) + t * 0.85) * 6.2832) * 0.5 + 0.5;
	float lap = smoothstep(0.5, 1.0, wave) * (1.0 - smoothstep(clingW, lapW, d)) * step(0.0, d);
	float gaps = noise(fp * 0.04 + float2(t * 0.08, -t * 0.05));
	float rag = noise(fp * 0.14 + float2(-t * 0.22, t * 0.17));
	float shore = (cling * smoothstep(0.15, 0.6, gaps * 0.75 + rag * 0.45)
	             + lap * 0.8 * smoothstep(0.25, 0.7, rag * 0.6 + gaps * 0.5)) * foam * allowed;

	float2 sq = (fp + float2(flow * t * 22.0, 0.0)) * float2(0.6, 1.0);
	float crest = noise(sq / (48.0 * motion.z) + float2(t * 0.12, t * 0.05));
	// the suds ignore the foam gate, so they keep to water texels and fade out next to a sticky edge: none on a
	// front, solid or land pixel, a convex corner's included. Read only when suds are on (a uniform branch)
	float suds = 0.0;
	if (froth.x > 0.0)
	{
		float4 under = texel_at(target_px);
		float suds_room = is_water(under) ? saturate(room_of(under) / suds_room_px) : 0.0;
		suds = smoothstep(0.60, 0.88, crest) * smoothstep(6.0, 16.0, d) * froth.x * suds_room;
	}

	float cover = saturate(max(shore, suds * 0.9));
	if (cover < 0.02)
	{
		return float3(0.0, 0.0, wet * foam);
	}
	float2 drift = float2(flow * t * 10.0 + t * 0.5, t * 0.3);
	float2 b1 = bubbles(fp + drift, 2.4, cover * 1.05, t, 0.0);
	float2 b2 = bubbles(fp + drift * 0.8, 4.0, cover * 0.9, t, 7.0);
	float2 b3 = bubbles(fp + drift * 1.2, 1.4, cover * 1.15, t * 1.3, 19.0);
	float film = smoothstep(0.3, 1.0, cover) * (0.3 + 0.3 * noise(fp * 0.35 + t * 0.2));
	float a = max(max(max(b1.x, b2.x), b3.x * 0.85), film);
	float h = max(max(b1.y, b2.y), b3.y * 0.7);
	return float3(a, h, wet * foam);
}

float3 scene_at(float2 target_px)
{
	float2 clamped = clamp(target_px, 0.5, area.xy - 0.5);
	return scene_texture.SampleLevel(scene_sampler, clamped / area.xy, 0.0).rgb;
}

// the fish light at a texel centre (the layer is 1:1 with the target)
float3 fish_at(float2 target_px)
{
	return fish_texture.SampleLevel(fish_sampler, target_px / area.xy, 0.0).rgb;
}

// RAIN ON THE WATER (HB-0727): a drop field in world px with one possible drop per cell per life. A drop lands at a
// hashed point, splashes (a bead and a crown of specks), then rings out and fades; each life rolls a new point, and
// fish.y (the rain's density) is the share of cells that drop. A drop lands only where its full-grown ring keeps
// clear of every sticky edge, so no ring crosses the shore or climbs an object.
static const float rain_cell_px = 22.0;        // one drop per cell per life at the heaviest rain
static const float rain_seed = 41.0;           // keeps the drop field apart from the foam's hashes
static const float rain_life_s = 0.9;          // a ring's life, plus up to rain_life_jitter of it per cell, so
static const float rain_life_jitter = 0.4;     // neighbouring cells never beat in step
static const float rain_inset = 0.2;           // a drop lands this share of a cell in from its edges
static const float rain_ring_min_px = 5.0;     // full-grown ring radius across: no two alike
static const float rain_ring_max_px = 10.0;
static const float rain_ring_start = 0.15;     // a ring is born at this share of its full radius
static const float rain_ring_fade_in = 0.08;   // and fades in over this share of its life, under the splash
static const float rain_ring_squash = 0.45;    // ground ellipse, height = width * squash (weather.h ripple_squash)
static const float rain_ring_width_px = 1.0;   // the crest's half width on screen
static const float rain_inner_share = 0.55;    // a fainter second ring follows at this share of the radius
static const float rain_inner_gain = 0.45;
static const float rain_trough_px = 1.6;       // the dark trough just inside the crest
static const float rain_room_margin_px = 1.5;  // what the full-grown ring keeps from a sticky edge
static const float rain_ring_fit_px = 2.5;     // the smallest ring a drop squeezed against an edge still makes
static const float rain_splash_share = 0.16;   // the first part of a life holds the splash
static const float rain_bead_px = 1.2;         // the impact bead's radius at its brightest
static const int rain_crown_specks = 4;
static const float rain_crown_px = 3.2;        // how far the crown's specks fly out
static const float rain_crown_rise_px = 2.4;   // and how high they jump
static const float rain_speck_px = 0.75;
static const float rain_dot_soft_px = 0.7;     // a bead's or speck's soft edge
static const float rain_reach_px = rain_ring_max_px + rain_crown_px + rain_ring_width_px; // farthest mark from its drop
static const float rain_crest_light = 0.55;    // the crest blends this far toward the rain light
static const float rain_splash_light = 0.75;
static const float rain_trough_dark = 0.12;    // the trough darkens by this share
static const float rain_refract_px = 0.8;      // the crest pushes the rippled sample out by this
static const float3 rain_light = float3(0.80, 0.86, 0.93); // world_colors::rain_ripple
static const float rain_tau = 6.2832;
static const float rain_pi = 3.1416;
static const float rain_tiny = 0.001;

// (light, dark, push) at a world pixel: the blend toward rain_light, the trough's darkening, and the px the crest
// pushes the rippled sample
float4 rain_at(float2 p, float t, float density)
{
	float2 cell = floor(p / rain_cell_px);
	float light = 0.0;
	float dark = 0.0;
	float2 push = float2(0.0, 0.0);
	for (int y = -1; y <= 1; y++)
	{
		for (int x = -1; x <= 1; x++)
		{
			float2 c = cell + float2(x, y);
			float2 r1 = hash2(c + rain_seed);
			float ph = t / (rain_life_s * (1.0 + rain_life_jitter * r1.y)) + r1.x;
			float gen = floor(ph);
			float k = frac(ph);
			float2 r2 = hash2(c + gen * 13.7 + rain_seed);
			if (r2.x >= density)
			{
				continue;
			}
			float2 drop = (c + rain_inset + (1.0 - 2.0 * rain_inset) * hash2(c + gen * 5.3 + rain_seed + 3.1))
			              * rain_cell_px;
			float2 rel = p - drop;
			if (abs(rel.x) > rain_reach_px || abs(rel.y) > rain_reach_px)
			{
				continue;
			}
			// a drop near a sticky edge rings out smaller, so its ring never reaches the edge; one with too little room
			// for a ring does not land
			float4 under = texel_at(drop + area.zw);
			float full = min(lerp(rain_ring_min_px, rain_ring_max_px, r2.y), room_of(under) - rain_room_margin_px);
			if (!is_water(under) || full < rain_ring_fit_px)
			{
				continue;
			}
			// the ring is a circle in squashed space; its distance is taken back to screen px through the gradient,
			// so the crest keeps one width all the way round
			float2 e = float2(rel.x, rel.y / rain_ring_squash);
			float dist = max(length(e), rain_tiny);
			float grad = max(length(float2(e.x, e.y / rain_ring_squash)) / dist, 1.0);
			float fade = (1.0 - k) * smoothstep(0.0, rain_ring_fade_in, k);
			float rad = full * lerp(rain_ring_start, 1.0, sqrt(k));
			float crest = 1.0 - smoothstep(0.0, rain_ring_width_px, abs(dist - rad) / grad);
			float inner = 1.0 - smoothstep(0.0, rain_ring_width_px, abs(dist - rad * rain_inner_share) / grad);
			// the trough lies inside the crest only, darkest against it
			float dip = (1.0 - smoothstep(0.0, rain_trough_px, (rad - dist) / grad)) * step(dist, rad);
			light = max(light, max(crest, inner * rain_inner_gain) * fade * rain_crest_light);
			dark = max(dark, dip * (1.0 - crest) * fade * rain_trough_dark);
			push += rel / max(length(rel), rain_tiny) * (crest - dip) * fade * rain_refract_px;
			if (k < rain_splash_share)
			{
				float s = k / rain_splash_share;
				float glow = 1.0 - s;
				float bead_r = rain_bead_px * glow;
				float splash = (1.0 - smoothstep(bead_r, bead_r + rain_dot_soft_px, length(rel))) * glow;
				for (int i = 0; i < rain_crown_specks; i++)
				{
					float a = (r2.y + float(i) / float(rain_crown_specks)) * rain_tau;
					float2 at = float2(cos(a), sin(a) * rain_ring_squash) * rain_crown_px * s
					          - float2(0.0, rain_crown_rise_px * sin(s * rain_pi));
					float speck = 1.0 - smoothstep(rain_speck_px * 0.5, rain_speck_px + rain_dot_soft_px,
					                               length(rel - at));
					splash = max(splash, speck * glow);
				}
				light = max(light, splash * rain_splash_light);
			}
		}
	}
	return float4(light, dark, push);
}

float4 main(pixel_input input) : SV_Target0
{
	float2 px = floor(input.position.xy); // the target pixel
	float2 centre = px + 0.5;
	float4 own = texel_at(centre);
	float3 here = mask_of(own); // the centre is its own texel's centre: the same sample, read once
	float m = here.x;
	float3 base = scene_at(centre);
	// a front object (a bridge pillar) stands in front of the water: nothing of the pass draws over it
	if (is_front(own))
	{
		return float4(base, 1.0);
	}
	// far up the bank nothing of the water reaches: the swash tops out near 4 px, the shadow and drift add a few
	if (m <= 0.001 && here.y < -10.0)
	{
		return float4(base, 1.0);
	}

	float t = motion.x;
	float strength = motion.y;
	float scale = motion.z;
	float flow = look.y;
	float2 world = px - area.zw;
	float2 off = float2(0.0, 0.0);
	float2 refract_off = float2(0.0, 0.0); // off held clear of sticky edges; the scene sample only
	// HB-0727: the rain's marks, on this pixel's own water texel only (a uniform branch: none while dry)
	float4 rain = float4(0.0, 0.0, 0.0, 0.0);
	if (fish.y > 0.0 && is_water(own))
	{
		rain = rain_at(centre - area.zw, fish.z, fish.y);
	}
	float shimmer_gain = 1.0;
	float rippled_weight = 0.0;
	if (m > 0.001)
	{
		float2 q = (world + float2(flow * t * 14.0, 0.0)) / (32.0 * scale);
		float w1 = sin(q.x * 2.1 + q.y * 0.9 + t * 1.3);
		float w2 = sin(q.x * -1.2 + q.y * 2.4 + t * 1.7);
		float n1 = noise(q * 2.3 + float2(t * 0.35, -t * 0.22)) - 0.5;
		float n2 = noise(q * 2.3 + float2(-t * 0.27, t * 0.31) + 17.0) - 0.5;
		off = float2(w1 * 0.55 + n1 * 1.4, w2 * 0.55 + n2 * 1.4) * strength * m;
		off += rain.zw * m; // the drops' rings bend the surface too, under the same edge clamp
		// sticky edges (dry tiles, solid objects): the sample stays inside the room, less the clearance its sub-sample
		// and texel reach take, so the edge pixel never moves and the motion grows with the room
		float limit = max(room_of(own) - froth.w, 0.0);
		float len = length(off);
		refract_off = len > limit ? off * (limit / len) : off;
		rippled_weight = smoothstep(0.0, 0.6, m);
		float band = noise(q * 0.9 + float2(t * 0.18, t * 0.11));
		shimmer_gain = 1.0 + (band - 0.5) * 0.22 * look.x * m;
	}

	float lum = dot(base, float3(0.3, 0.5, 0.2));
	float s1 = noise(world * 0.23 + float2(t * 1.1, t * 0.5));
	float s2 = noise(world * 0.41 - float2(t * 0.6, t * 0.9) + 9.0);
	float spark = smoothstep(0.86, 0.98, s1 * s2 * 1.25) * smoothstep(0.35, 0.6, lum) * motion.w * m;

	// four sub-pixel points: the rippled sample and the foam differ between them, the rest is per pixel
	float3 sum = float3(0.0, 0.0, 0.0);
	// the fish under this pixel's own texel, only when that texel is water; read once (no fish layer: none)
	bool fish_on = fish.x > 0.0;
	float3 own_fish = fish_on && is_water(own) ? fish_at(centre) : float3(0.0, 0.0, 0.0);
	for (int i = 0; i < 4; i++)
	{
		float2 sub = px + float2((i & 1) != 0 ? 0.75 : 0.25, (i & 2) != 0 ? 0.75 : 0.25);
		// water never takes colour from a front, shore or land texel: per sub-sample, the shifted texel, else its
		// mirror, else the sub-sample's own spot. A sub-sample's own nearest texel is the pixel itself: base
		float3 moved = base;
		// the fish ride the same sample and blend the same way: own texel to the rippled water texel
		float3 moved_fish = own_fish;
		if (rippled_weight > 0.0)
		{
			if (is_water(texel_at(sub + refract_off)))
			{
				float2 source = texel_centre(sub + refract_off);
				moved = scene_at(source);
				moved_fish = fish_on ? fish_at(source) : moved_fish;
			}
			else if (is_water(texel_at(sub - refract_off)))
			{
				float2 source = texel_centre(sub - refract_off);
				moved = scene_at(source);
				moved_fish = fish_on ? fish_at(source) : moved_fish;
			}
		}
		float3 col = lerp(base, moved, rippled_weight) * shimmer_gain;
		// under the foam: added before it
		col += lerp(own_fish, moved_fish, rippled_weight) * fish.x * m;
		float2 fp = sub + off * 0.6;
		float3 f = foam_at(fp, t);
		float shadowA = foam_at(fp - float2(0.0, 1.0), t).x; // the foam one px up, a soft shadow under it
		col *= 1.0 - f.z * 0.2;                               // the bank the swash just left is wet and darker
		col = lerp(col, col * 0.78, shadowA * 0.4 * (1.0 - f.x));
		float3 bubbled = lerp(col + float3(0.16, 0.18, 0.18), float3(0.9, 0.93, 0.94), smoothstep(0.3, 1.0, f.x));
		col = lerp(col, bubbled, f.x * 0.85);
		col += f.y * float3(0.35, 0.37, 0.38);
		sum += col;
	}
	float3 result = sum * 0.25 + spark * float3(0.6, 0.7, 0.8);
	result = lerp(result * (1.0 - rain.y * m), rain_light, rain.x * m);
	return float4(saturate(result), 1.0);
}
