// GRASS BLADES ON THE GPU (HB-0745): this frame's blades from the baked roots (grass_gpu.h, keep in step), in four
// steps. press (HB-0884, only on a change): the press map's changed pages, per world px what presses a root there.
// prepare: once per blade, its wind, its press read off the map and LOD cull (sim.js windAt, grass_bake.cpp). claim: every
// pixel a blade covers keeps the last blade in painter order (tile rows top to bottom, tiles left to right, each
// tile's blades back to front), by an atomic max of its draw key; High also keeps the one under it (each exchange's
// loser goes to the back owner, so the back holds the second-front blade). write: per layer pixel, each owner's blade
// there in the encoding the blades' fragment shaders read (grass_blades.hlsl, grass_resolve.hlsl). The owners and outputs are
// cleared before every frame's claim.
// Standard draws a tapered 2-px blade at the world layer's resolution; High a 2.5-px blade with a curved taper, a
// midrib and its coverage per pixel at the output resolution (layer px: target px through layer.xw / layer.yz).
// SDL_GPU compute bindings: read-only storage buffers t[n] in space0, read-write storage textures then buffers u[n]
// in space1, uniforms b[n] in space2. Every entry point takes the same bindings.

struct gpu_blade
{
	uint position;   // x | y << 16, world px
	uint shape;      // height px | patch bits << 8 (grass under the root, its right, above, above right)
	float lean;
	float phase;
	float sway;
	float flicker;   // < 0: does not flicker
	uint gain_shade; // gust gain | shade << 16, each over 0..unit_range in 16 bits
	uint thin_keep;  // the zoom LOD's roll | the Density keep << 16, each 0..1 in 16 bits
};

struct gpu_run
{
	uint first;       // the tile's first blade in the pool
	uint count;
	uint key_base;    // the draw key of its first blade
	uint unused_a;
	uint unused_b;
	uint unused_c;
	uint unused_d;
	uint unused_e;
};

// HB-0884: one press map page to make again (grass_gpu.h grass_press_job)
struct press_job
{
	uint page;
	uint tile;       // x | y << 16
	uint weights[3]; // the 3x3 tiles round it, rows top to bottom, a byte each from the low end (0 = not pressing)
	uint first_body; // its own list in pressers: the bodies whose box reaches its tile, in the frame's order
	uint bodies;
	uint unused;
};

struct gpu_presser
{
	float x;
	float y;
	int left;
	int top;
	int width;
	int height;
	uint cells; // its shape's first cell in shape_cells
	float strength;
};

struct prepared_blade
{
	float4 a; // root centre x, root bottom edge y (target px), height (0 = culled), lean
	float4 b; // sway, shade, patch bits | pressed << 4, root row (target px)
};
// HB-0818: held in the buffer as 16 bytes (half the bandwidth), every value exact: the root's target px as two int16
// (x | y << 16), height | bits << 8 | the shade's 16-bit source << 16, then lean and sway as they are. All zero = culled.

StructuredBuffer<gpu_blade> blades : register(t0, space0);
StructuredBuffer<gpu_run> runs : register(t1, space0);
StructuredBuffer<press_job> press_jobs : register(t2, space0);
StructuredBuffer<gpu_presser> pressers : register(t3, space0);
StructuredBuffer<float2> shape_cells : register(t4, space0); // strength, push px
// per tile of the flag rect: grass_bake tile_* | its press map page + 1 << press_page_shift (0 = unpressed)
StructuredBuffer<uint> tile_flags : register(t5, space0);

[[vk::image_format("r32ui")]] RWTexture2D<uint> owner_front : register(u0, space1);
[[vk::image_format("r32ui")]] RWTexture2D<uint> owner_back : register(u1, space1);
[[vk::image_format("rgba8")]] RWTexture2D<unorm float4> out_front : register(u2, space1);
[[vk::image_format("rgba8")]] RWTexture2D<unorm float4> out_back : register(u3, space1);
RWStructuredBuffer<uint4> prepared : register(u4, space1);
// HB-0884: per px of each page, the strength (the press's whole), the body strength alone, the push px; kept across
// frames, a page rewritten only by `press`
RWStructuredBuffer<float4> press_map : register(u5, space1);

cbuffer grass_frame : register(b0, space2)
{
	float4 view;   // target px of world (0, 0) x and y, target width, height
	float4 phases; // the wind's clocks, radians: wave, gust, flutter, flicker's slow pulse
	float4 wind;   // flicker's fast clock, the look's gust, base dark, tip light
	float4 misc;   // keep share, the flag rect's left and top tile, its width in tiles
	float4 layer;  // output px per target px across, the layer's origin in target px (x, y), output px per target px down
	float4 counts; // layer width, height (px), blades (draw keys) this frame, runs
	// High: base width (world px), taper power, midrib lift (grass_tiles.json look.high); both: the front-row band (px)
	float4 shape;
	float4 look;   // the Density share, the height scale, an object's press reach and its toward-viewer extra (px)
	// the flag rect's height in tiles, the press jobs this frame, 1 when every page in use holds its press (0: a map made
	// fresh this frame without every page's job, read as unpressed until the next frame remakes them all), unused
	float4 rect;
};

static const uint threads = 64;
static const uint max_groups = 65535u; // sdl_grass.h max_groups: one dispatch dimension
static const int tile_px = 32;
static const uint flag_blocks_roots = 1u;
static const uint flag_front_row = 4u; // grass_bake tile_front_row
static const float half_px = 0.5;
static const float unit_range = 4.0;
static const float unit_steps = 65535.0;
static const uint low_16 = 0xffffu;
static const uint low_8 = 0xffu;
static const uint patch_shift = 8u;
static const uint position_shift = 16u;
static const uint shade_shift = 16u;       // grass_gpu.h grass_shade_shift
static const uint keep_shift = 16u;        // grass_gpu.h grass_keep_shift
static const uint press_page_shift = 8u;   // grass_gpu.h grass_press_page_shift
static const uint page_px = 1024u;         // grass_gpu.h grass_press_page_px: tile_px x tile_px
static const int press_tile_reach = 1;     // grass_bake.h press_tile_reach: the tiles a page reads round its own
static const uint press_neighbours = 9u;   // grass_gpu.h grass_press_neighbours
static const uint neighbours_across = 3u;  // 2 x press_tile_reach + 1
static const uint weights_per_word = 4u;
static const uint weight_bits = 8u;
// sim.js windAt (grass_bake.h, keep in step)
static const float wave_x = 0.045;
static const float wave_y = 0.02;
static const float gust_x = 0.012;
static const float gust_y = 0.005;
static const float wave_tuft_phase = 0.35;
static const float wave_share = 0.55;
static const float gust_gain = 2.4;
static const float flutter_share = 0.18;
static const float flicker_slow_phase = 977.0;
static const float flicker_fast_phase = 61.0;
static const float flicker_px = 1.6;
// the press (grass_bake.h, keep in step)
static const float object_press_band_px = 24.0; // an object's push at its footprint
static const float pressed_height_keep = 0.4;
static const float max_press_px = 16.0;
// HB-0747, HB-0827: a blade yields to the body pressing it (grass_blades.hlsl) only where it is under the feet - pressed
// this hard, near full on the contact shape (user decision 2026-11-01) - and the press visibly shortens it (a px off its
// rounded height); the lightly bent blades in front draw over the feet
static const float body_under_strength = 0.9;
static const uint pressed_patch_bit = 16u; // above the 4 patch bits in prepared_blade.b.z
// the look (grass_bake.h base_dark_gain / tip_light_gain)
static const float base_dark_gain = 0.45;
static const float tip_light_gain = 0.45;
// Standard: the blade's base width in target px, tapering to a point
static const float standard_base_px = 2.0;
// the encoding the fragment shaders read: x offset + bias | pressed << 7, rise low 4 | patch << 4, tone (7 bits over
// 0..tone_range) | rise bit 4 << 7, coverage. A blade's tip stays inside the 7-bit offset: lean, press and sway are
// bounded on the CPU (grass_bake.h max_baked_lean_px, max_pass_sway, max_look_gust and the static_assert on
// blade_offset_bias_px)
static const float offset_bias = 64.0;
static const float offset_max = 127.0;
static const float pressed_flag = 128.0;
static const uint patch_mask = 15u;
static const float tone_range = 2.5;
static const float channel_max = 255.0;
// HB-0827: the rise in 5 bits (grass_bake.h max_blade_px, 32 rows: 0..31), its low 4 under the patch in green and its
// top bit over a 7-bit tone in blue (a step of tone_range / 127: on grass's dark ground about a level of 255)
static const float rise_max = 31.0;
static const uint rise_low_mask = 15u;
static const uint rise_high_shift = 4u;
static const float patch_scale = 16.0;
static const float tone_steps = 127.0;
static const float rise_high_flag = 128.0;
static const float press_weight_steps = 255.0;

float unit_of(uint packed)
{
	return float(packed & low_16) / unit_steps * unit_range;
}

// a prepared blade back out of its 16 bytes, the same floats prepare worked out
prepared_blade load_prepared(uint index)
{
	const uint4 v = prepared[index];
	const float gx = float(int(v.x << position_shift) >> position_shift);
	const float gy = float(int(v.x) >> position_shift);
	prepared_blade p = (prepared_blade)0;
	p.a = float4(gx + half_px, gy + 1.0, float(v.y & low_8), asfloat(v.z));
	p.b = float4(asfloat(v.w), unit_of(v.y >> shade_shift), float((v.y >> patch_shift) & low_8), gy);
	return p;
}

float wind_at(gpu_blade s, float gust_share)
{
	const int x = int(s.position & low_16);
	const int y = int(s.position >> position_shift);
	const float wave_offset = float(x) * wave_x + float(y) * wave_y;
	const float gust_offset = float(x) * gust_x + float(y) * gust_y;
	const float wave = sin(phases.x - wave_offset + s.phase * wave_tuft_phase);
	const float band = max(0.0, sin(phases.y - gust_offset));
	const float band_2 = band * band;
	const float gust = wind.y * gust_gain * (band_2 * band_2 * band) * gust_share;
	const float flutter = flutter_share * sin(phases.z + s.phase);
	float flick = 0.0;
	if (s.flicker >= 0.0)
	{
		const float pulse = max(0.0, sin(phases.w + s.flicker * flicker_slow_phase));
		const float pulse_2 = pulse * pulse;
		const float pulse_4 = pulse_2 * pulse_2;
		flick = pulse_4 * pulse_4 * pulse_4 * pulse_2 * sin(wind.x + s.flicker * flicker_fast_phase) * flicker_px;
	}
	return s.sway * (wave_share * wave + gust + flutter) + flick;
}

// the flag rect's entry for the tile under world px (x, y); 0 off it (the buffer past its rows may hold an older rect)
uint flags_at(int x, int y)
{
	const int tx = x / tile_px - int(misc.y);
	const int ty = y / tile_px - int(misc.z);
	const int wide = int(misc.w);
	if (tx < 0 || ty < 0 || tx >= wide || ty >= int(rect.x))
	{
		return 0u;
	}
	return tile_flags[ty * wide + tx];
}

// `flags` is flags_at the root, `y` its row
bool root_blocked(uint flags, int y)
{
	if ((flags & flag_blocks_roots) == 0u)
	{
		return false;
	}
	// HB-0808: an object's front-row tile keeps the roots in its bottom intrusion band (shape.w px)
	return (flags & flag_front_row) == 0u || float(y - (y / tile_px) * tile_px) < float(tile_px) - shape.w;
}

// one object tile's press on a root (dx, dy) px outside its footprint (0, 0 inside), scaled by the object's weight:
// full inside, fading to nothing look.z px past it (look.w further toward the viewer); the push keeps the band's size.
// `centre_side` is never 0: a root sits on a px centre and a tile's centre on a px corner
void add_press(float dx, float dy, float weight, float centre_side, inout float strength, inout float push)
{
	float share = 0.0;
	float side = centre_side;
	if (dx != 0.0 || dy != 0.0)
	{
		if (look.z <= 0.0)
		{
			return; // no reach: only the footprint presses
		}
		const float across = dx / look.z;
		const float along = dy / (dy > 0.0 ? look.z + look.w : look.z);
		const float share_squared = across * across + along * along;
		if (share_squared >= 1.0)
		{
			return;
		}
		share = sqrt(share_squared);
		side = across / share;
	}
	const float t = 1.0 - share;
	strength = max(strength, weight * t * t * (3.0 - 2.0 * t));
	push += weight * side * object_press_band_px * (1.0 - share);
}

// HB-0884: one changed page of the press map, per world px of its tile: the pressing tiles round it in map order (rows
// top to bottom, each left to right; a tile out of reach adds nothing), then its bodies in the frame's order, so
// each px sums its push in the order the blades' own press lists once did, and a root reads it whole
[numthreads(threads, 1, 1)]
void press(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID)
{
	// in rows of max_groups groups past one dimension's reach
	const uint index = group.y * max_groups + group.x;
	if (index >= uint(rect.y))
	{
		return;
	}
	const press_job job = press_jobs[index];
	const int tile_x = int(job.tile & low_16);
	const int tile_y = int(job.tile >> position_shift);
	for (uint i = thread.x; i < page_px; i += threads)
	{
		const float root_x = float(tile_x * tile_px + int(i % uint(tile_px))) + half_px;
		const float root_y = float(tile_y * tile_px + int(i / uint(tile_px))) + half_px;
		float strength = 0.0;
		// the presser list's press alone, not an object tile's: bodies, their trails and fading presses, dropped items
		float body_strength = 0.0;
		float push = 0.0;
		for (uint k = 0; k < press_neighbours; ++k)
		{
			const uint steps = (job.weights[k / weights_per_word] >> ((k % weights_per_word) * weight_bits)) & low_8;
			if (steps == 0u)
			{
				continue;
			}
			const float left = float((tile_x + int(k % neighbours_across) - press_tile_reach) * tile_px);
			const float top = float((tile_y + int(k / neighbours_across) - press_tile_reach) * tile_px);
			const float weight = float(steps) / press_weight_steps;
			const float from_centre = root_x - (left + float(tile_px) * half_px);
			add_press(root_x - clamp(root_x, left, left + float(tile_px)), root_y - clamp(root_y, top, top + float(tile_px)),
			          weight, sign(from_centre), strength, push);
		}
		for (uint e = 0; e < job.bodies; ++e)
		{
			const gpu_presser body = pressers[job.first_body + e];
			const int at_x = int(floor(root_x - body.x)) - body.left;
			const int at_y = int(floor(root_y - body.y)) - body.top;
			if (at_x < 0 || at_y < 0 || at_x >= body.width || at_y >= body.height)
			{
				continue;
			}
			const float2 cell = shape_cells[body.cells + uint(at_y * body.width + at_x)];
			body_strength = max(body_strength, cell.x * body.strength);
			push += cell.y * body.strength;
		}
		strength = max(strength, body_strength);
		push = clamp(push, -max_press_px, max_press_px);
		press_map[job.page * page_px + i] = float4(strength, body_strength, push, 0.0);
	}
}

[numthreads(threads, 1, 1)]
void prepare(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID)
{
	const gpu_run run = runs[group.x];
	for (uint i = thread.x; i < run.count; i += threads)
	{
		const gpu_blade s = blades[run.first + i];
		const int x = int(s.position & low_16);
		const int y = int(s.position >> position_shift);
		const float thin = float(s.thin_keep & low_16) / unit_steps;
		const float keep = float(s.thin_keep >> keep_shift) / unit_steps;
		const uint flags = flags_at(x, y);
		if (thin >= misc.x || keep >= look.x || root_blocked(flags, y))
		{
			prepared[run.key_base + i] = uint4(0u, 0u, 0u, 0u);
			continue;
		}
		// the press map's px under the root (`press`): its tile has no page when nothing presses it
		float strength = 0.0;
		float body_strength = 0.0;
		float push = 0.0;
		const uint page = flags >> press_page_shift;
		if (page != 0u && rect.z != 0.0)
		{
			const float4 pressed_by = press_map[(page - 1u) * page_px + uint(y % tile_px) * uint(tile_px) + uint(x % tile_px)];
			strength = pressed_by.x;
			body_strength = pressed_by.y;
			push = pressed_by.z;
		}
		float sway = wind_at(s, unit_of(s.gain_shade));
		float lean = s.lean;
		// baked at the full height: the Average height setting scales it here, so a change never rebakes
		const float full_height = max(1.0, floor(float(s.shape & low_8) * look.y + half_px));
		float height = full_height;
		if (strength > 0.0)
		{
			// a pressed blade is held: the wind moves only what the press leaves free
			sway *= 1.0 - strength;
			lean += push;
			height = max(1.0, floor(height * (1.0 - strength * (1.0 - pressed_height_keep)) + half_px));
		}
		const bool under_feet = body_strength >= body_under_strength && height < full_height;
		const uint pressed = under_feet ? pressed_patch_bit : 0u;
		// the root in target px: whole numbers (view.xy is the integer origin), so int16 holds them exactly
		const uint gx = uint(x + int(view.x));
		const uint gy = uint(y + int(view.y));
		const uint bits = ((s.shape >> patch_shift) & low_8) | pressed;
		prepared[run.key_base + i] = uint4((gx & low_16) | (gy << position_shift),
		                                   uint(height) | (bits << patch_shift) | ((s.gain_shade >> shade_shift) << shade_shift),
		                                   asuint(lean), asuint(sway));
	}
}

// `bits` is prepared_blade.b.z: the patch bits and the pressed flag
float4 encoded(float dx, float rise, float bits, float tone, float coverage)
{
	const uint packed = uint(bits);
	const float patch = float(packed & patch_mask);
	const float pressed = (packed & pressed_patch_bit) != 0u ? pressed_flag : 0.0;
	const uint rows = uint(min(rise, rise_max));
	const float rise_high = (rows >> rise_high_shift) != 0u ? rise_high_flag : 0.0;
	return float4((clamp(dx + offset_bias, 0.0, offset_max) + pressed) / channel_max,
	              (float(rows & rise_low_mask) + patch * patch_scale) / channel_max,
	              (round(saturate(tone / tone_range) * tone_steps) + rise_high) / channel_max, coverage);
}

float tone_at(prepared_blade p, float f)
{
	return p.b.y * lerp(1.0 - wind.z * base_dark_gain, 1.0 + wind.w * tip_light_gain, f);
}

// ---- Standard: row j of the blade covers the px whose centres lie within the taper's half width of its bent centre
// line, at the row's centre f = (j + 0.5) / height (the HB-0745 prototype's taper, user-chosen)

// how far up the blade row j's centre sits, 0 (root) to 1 (tip)
float standard_f(prepared_blade p, int j)
{
	return (float(j) + half_px) / float(int(p.a.z));
}

void standard_row(prepared_blade p, int j, out int ty, out float f, out int x0, out int x1)
{
	ty = int(p.b.w) - j;
	f = standard_f(p, j);
	const float cx = p.a.x + p.a.w * f + p.b.x * f * f;
	const float hw = standard_base_px * half_px * (1.0 - f);
	x0 = max(int(ceil(cx - hw - half_px)), 0);
	x1 = min(int(floor(cx + hw - half_px)), int(view.z) - 1);
}

// the claims run front blade first (thread 0 takes the last draw key): a pixel's winners are then mostly in place
// before the blades they hide arrive, and those lose on a plain read, never reaching the atomics. An owner only
// grows, so a stale read is only ever too low and falls through to the atomic; the result is the same in any order.
uint claim_index(uint thread_id)
{
	return uint(counts.z) - 1u - thread_id;
}

[numthreads(threads, 1, 1)]
void claim_standard(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= uint(counts.z))
	{
		return;
	}
	const uint index = claim_index(id.x);
	const prepared_blade p = load_prepared(index);
	const int rows = int(p.a.z);
	const uint key = index + 1u;
	for (int j = 0; j < rows; ++j)
	{
		int ty = 0;
		int x0 = 0;
		int x1 = -1;
		float f = 0.0;
		standard_row(p, j, ty, f, x0, x1);
		if (ty < 0 || ty >= int(view.w))
		{
			continue;
		}
		for (int tx = x0; tx <= x1; ++tx)
		{
			const uint2 at = uint2(tx, ty);
			if (owner_front[at] < key)
			{
				InterlockedMax(owner_front[at], key);
			}
		}
	}
}

// The writes run once per layer pixel (a row of `threads` px per group, a group row per pixel row), not per blade:
// each owner's blade is worked out at that pixel only, by the same maths the claim covered it with.
int2 write_pixel(uint3 group, uint3 thread)
{
	return int2(int(group.x * threads + thread.x), int(group.y));
}

[numthreads(threads, 1, 1)]
void write_standard(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID)
{
	const int2 px = write_pixel(group, thread);
	if (px.x >= int(counts.x) || px.y >= int(counts.y))
	{
		return;
	}
	const uint2 at = uint2(px);
	const uint key = owner_front[at];
	if (key == 0u)
	{
		return;
	}
	const prepared_blade p = load_prepared(key - 1u);
	// the blade row that covers this pixel row (standard_row's ty = root row - j)
	const int j = int(p.b.w) - px.y;
	const int root_x = int(p.a.x - half_px);
	out_front[at] = encoded(float(root_x - px.x), float(j), p.b.z, tone_at(p, standard_f(p, j)), 1.0);
}

// ---- High: the same blade in layer px, its taper curved and its width per row covered exactly (a box overlap per px)

struct high_blade
{
	float root_x;  // layer px
	float bottom;
	float height;
	float lean;
	float sway;
};

high_blade high_of(prepared_blade p)
{
	high_blade h = (high_blade)0;
	h.root_x = (p.a.x - layer.y) * layer.x;
	h.bottom = (p.a.y - layer.z) * layer.w;
	h.height = p.a.z * layer.w;
	h.lean = p.a.w * layer.x;
	h.sway = p.b.x * layer.x;
	return h;
}

void high_row(high_blade h, int row, out float f, out float cx, out float hw)
{
	f = saturate((h.bottom - (float(row) + half_px)) / h.height);
	cx = h.root_x + h.lean * f + h.sway * f * f;
	hw = shape.x * half_px * layer.x * pow(1.0 - f, shape.y);
}

float high_coverage(high_blade h, int x, int row, float cx, float hw)
{
	const float left = max(float(x), cx - hw);
	const float right = min(float(x) + 1.0, cx + hw);
	const float top = max(float(row), h.bottom - h.height);
	const float low = min(float(row) + 1.0, h.bottom);
	return saturate(right - left) * saturate(low - top);
}

void high_rows(high_blade h, out int first, out int last)
{
	first = max(int(floor(h.bottom - h.height)), 0);
	last = min(int(ceil(h.bottom)) - 1, int(counts.y) - 1);
}

// HB-0818: claim_lanes threads share a blade, each taking every claim_lanes-th row, so a wave walks a few blades in
// step rather than 64 of differing heights; past one dimension's max_groups the dispatch goes two-dimensional
static const uint claim_lanes = 8u;    // sdl_grass.h high_claim_lanes

// the target row layer row `row` reads its root against (its px centre)
float high_target_row(int row)
{
	return floor((float(row) + half_px) / layer.w + layer.z);
}

void claim_high_row(high_blade h, uint key, int row)
{
	float f = 0.0;
	float cx = 0.0;
	float hw = 0.0;
	high_row(h, row, f, cx, hw);
	const int x0 = max(int(floor(cx - hw)), 0);
	const int x1 = min(int(floor(cx + hw)), int(counts.x) - 1);
	for (int x = x0; x <= x1; ++x)
	{
		if (high_coverage(h, x, row, cx, hw) <= 0.0)
		{
			continue;
		}
		const uint2 at = uint2(x, row);
		const uint back = owner_back[at];
		if (back > key)
		{
			continue; // two blades in front of it already (the front owner is never under the back one)
		}
		uint previous = owner_front[at];
		if (previous < key)
		{
			InterlockedMax(owner_front[at], key, previous);
		}
		// the exchange's loser goes to the back owner; the back read above stands in for a second one, since an
		// owner only grows and a stale value only costs an atomic that changes nothing
		const uint loser = min(previous, key);
		if (previous != 0u && back < loser)
		{
			InterlockedMax(owner_back[at], loser);
		}
	}
}

[numthreads(threads, 1, 1)]
void claim_high(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID)
{
	const uint flat = (group.y * max_groups + group.x) * threads + thread.x;
	const uint slot = flat / claim_lanes;
	if (slot >= uint(counts.z))
	{
		return;
	}
	const uint index = claim_index(slot);
	const prepared_blade p = load_prepared(index);
	if (p.a.z <= 0.0)
	{
		return;
	}
	const high_blade h = high_of(p);
	int first = 0;
	int last = -1;
	high_rows(h, first, last);
	for (int row = first + int(flat % claim_lanes); row <= last; row += int(claim_lanes))
	{
		// HB-0827: a 32 px blade's top layer row can straddle into the target row above its tip (rise 32, past the
		// 5-bit rise_max); that sliver of the point is never claimed, so every claimed row encodes its root exactly
		if (p.b.w - high_target_row(row) > rise_max)
		{
			continue;
		}
		claim_high_row(h, index + 1u, row);
	}
}

// the encoding of the blade drawn with `key` at layer pixel (x, row), one the claim found it covering
float4 high_value(uint key, int x, int row)
{
	const prepared_blade p = load_prepared(key - 1u);
	const high_blade h = high_of(p);
	float f = 0.0;
	float cx = 0.0;
	float hw = 0.0;
	high_row(h, row, f, cx, hw);
	const float root_x = p.a.x - half_px;
	// the pixel's target row and column, for the root's offset from it
	const float rise = max(p.b.w - high_target_row(row), 0.0);
	const float cover = high_coverage(h, x, row, cx, hw);
	const float across = hw > 0.0 ? saturate(abs(float(x) + half_px - cx) / hw) : 1.0;
	const float rib = 1.0 + shape.z * (1.0 - across * across);
	const float target_x = floor((float(x) + half_px) / layer.x + layer.y);
	return encoded(root_x - target_x, rise, p.b.z, tone_at(p, f) * rib, cover);
}

[numthreads(threads, 1, 1)]
void write_high(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID)
{
	const int2 px = write_pixel(group, thread);
	if (px.x >= int(counts.x) || px.y >= int(counts.y))
	{
		return;
	}
	const uint2 at = uint2(px);
	const uint front = owner_front[at];
	if (front == 0u)
	{
		return; // no blade here, so none under one either
	}
	out_front[at] = high_value(front, px.x, px.y);
	const uint back = owner_back[at];
	if (back != 0u)
	{
		out_back[at] = high_value(back, px.x, px.y);
	}
}
