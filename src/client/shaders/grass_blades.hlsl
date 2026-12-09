// GRASS BLADES (HB-0742, HB-0745): the blades the compute passes laid out this frame (grass_compute.hlsl), coloured and
// depth-tested. Each texel names its blade's root (x offset + bias | pressed << 7 in red; rise low 4 | patch << 4 in
// green, the patch bits saying which of the root's 2x2 ground px are grass; HB-0827: the rise's bit 4 is blue's top
// bit), its tone (blue's low 7 bits, over 0..tone_range) and its coverage (alpha). The colour is the average of the
// root's grass px in the ground copy; a blade is dropped where nearer art holds the depth stamp, or whole where its root
// lies under standing art (the stamp's blue). HB-0747: a blade under a body's feet also yields to every body pixel (a
// living body's or a corpse's) whose row is within a press's front reach of its root, so it stays under the body
// pressing it. HB-0827: any other blade in front of a body draws over it only up to the feet cover above its feet
// line (its stamp row). HB-0808:
// grass in front of an object's lower edge, or rooted up to a noisy reach inside it, draws over the object; behind, under.
// Plain (Standard): drawn over the world layer after the sprites, one blade texel per target px; t0 is the ground
// copy, t1 the depth stamp, t2 the blades. Built with -D HIGH_QUALITY (High): drawn over the composited world in
// output px from two layers (the front blade and the one under it, each with its coverage), each blade's share of the
// stamp filtered, lit from the light layer; t0 the ground copy, t1 the stamp, t2 the light layer, t3 and t4 the front
// and back layers. HB-0743: inside the see-through bubble, a blade hidden by object art the bubble faded shows at the
// fade, as the faded art would let it; the footprint mask (Standard t3, High t5) keeps it hidden where the art stays
// whole. The player mask (Standard t4, High t6) says which art the bubble really faded (r) and keeps revealed blades
// off the local player's body (g, by the body rules) and off every other body (b). Output premultiplied. Bindings as
// light_probe_hlsl.
Texture2D<float4> ground_texture : register(t0, space2);
SamplerState ground_sampler : register(s0, space2);
Texture2D<float4> depth_texture : register(t1, space2);
SamplerState depth_sampler : register(s1, space2);
#ifdef HIGH_QUALITY
Texture2D<float4> light_texture : register(t2, space2);
SamplerState light_sampler : register(s2, space2);
Texture2D<float4> front_texture : register(t3, space2);
SamplerState front_sampler : register(s3, space2);
Texture2D<float4> back_texture : register(t4, space2);
SamplerState back_sampler : register(s4, space2);
Texture2D<float4> mask_texture : register(t5, space2);
SamplerState mask_sampler : register(s5, space2);
Texture2D<float4> player_texture : register(t6, space2);
SamplerState player_sampler : register(s6, space2);
#else
Texture2D<float4> blade_texture : register(t2, space2);
SamplerState blade_sampler : register(s2, space2);
Texture2D<float4> mask_texture : register(t3, space2);
SamplerState mask_sampler : register(s3, space2);
Texture2D<float4> player_texture : register(t4, space2);
SamplerState player_sampler : register(s4, space2);
#endif

// SLOT 1, NOT 0: SDL pushes its own fragment constants at slot 0
cbuffer grass_params : register(b1, space3)
{
	float4 area;  // 1 / target width, 1 / target height, target px of world y 0, tile px
	float4 depth; // the stamp's row origin, its bias, its largest row (one 8-bit channel), the tone's range
	float4 layer; // High: target px per output px across, the layer's origin in target px (x, y), 1 = lit
	float4 place; // High: the layer's top-left in output px (x, y), target px per output px down; both: the press window
	// HB-0808: target px of world x 0, the edge intrusion's depth (world px), 1 / its noise cell (world px), tuft share
	float4 edge;
	// HB-0827: x the feet cover, how far above a body's feet line (its stamp row) grass in front of it may draw (target
	// px); HB-0743: y the local player's stamp row (its body rules over the player mask), z 1 while the player mask
	// holds this frame's (else 0: nothing is revealed); HB-0905: w the light-snow frost, 0..1
	float4 body;
	// HB-0743: the see-through bubble, bubble_fade_hlsl's four lines (z of the shape: the fade, 0 = no bubble)
	float4 bubble_ellipse;
	float4 bubble_shape;
	float4 mask_area;
	float4 mask_size;
};

struct pixel_input
{
	float4 position : SV_Position;
	float4 color : COLOR0;
	float2 texcoord : TEXCOORD0;
};

static const float channel_max = 255.0;
// HB-0905: the frost colour, snow_core.js FROST_RGB [240, 244, 250]
static const float3 frost_rgb = float3(240.0, 244.0, 250.0) / 255.0;
static const float offset_bias = 64.0; // grass_compute.hlsl offset_bias
static const uint offset_mask = 127u;
static const uint pressed_flag = 128u; // grass_compute.hlsl pressed_flag
static const uint rise_mask = 15u;
static const uint patch_shift = 4u;
// HB-0827: blue holds the tone in its low 7 bits and the rise's bit 4 on top (grass_compute.hlsl encoded)
static const uint tone_mask = 127u;
static const float tone_steps = 127.0;
static const uint rise_high_shift = 7u;
static const uint rise_high_place = 4u;
static const float standing_art = 0.5;
// a dropped item's mark (in_game_screen.h grass_ground_item_mark): its hard-edged pixels leave blue 1 and coverage 0,
// whatever lay under them; no alpha-over art leaves blue past its coverage, and art drawn over the mark at half
// coverage or more takes it back under this (open art at a quarter, a body's at about 0.29)
static const float item_mark_threshold = 0.5;
// a body's stamp blue (in_game_screen.h grass_body_mark, 64 / 255); its edge at half coverage over open art keeps half
static const float body_mark = 64.0 / channel_max;
static const float body_mark_floor = body_mark * 0.5;
// HB-0808: an object's edge intrusion scale rides its stamp blue (the band map: in_game_screen.h
// grass_blocked_blue_base): art keeping roots off over 160..255, open art (trees) over 0..24; a ground-layer object's
// mark over 200..250 (192 = none, 255 = a dropped item). A soft mark edge reads lower: toward none, never toward more
static const float blocking_blue_base = 160.0 / channel_max;
static const float blocking_blue_span = 95.0 / channel_max;
static const float open_blue_span = 24.0 / channel_max;
static const float intrusion_mark_base = 200.0 / channel_max;
static const float intrusion_mark_span = 50.0 / channel_max;
static const float item_mark_floor = 254.5 / channel_max; // a dropped item's 255, never another mark's
// HB-0743: the player mask's coverage at or above which a channel counts as set (binary: a soft silhouette edge is
// either in or out)
static const float player_mask_cutoff = 0.5;
// the tuft noise: two octaves of value noise, the finer one this much smaller and weaker, eased in over this band
static const float tuft_soft = 0.25;
static const float tuft_soft_half = tuft_soft * 0.5;
static const float noise_detail_scale = 2.3;
static const float noise_detail_share = 0.35;
static const uint noise_salt_coarse = 11u;
static const uint noise_salt_detail = 29u;
// an integer hash of a noise cell (large odd multipliers, two xor-shifts), kept to 24 bits so a float holds it exactly
static const uint hash_prime_x = 374761393u;
static const uint hash_prime_y = 668265263u;
static const uint hash_prime_salt = 2654435761u;
static const uint hash_mix = 1274126177u;
static const uint hash_shift_first = 13u;
static const uint hash_shift_second = 16u;
static const uint hash_mantissa_mask = 0xffffffu;
static const float noise_hash_max = 16777215.0;
static const float shown_cut = 0.5;
static const int patch_taps = 4;

struct blade_texel
{
	float2 root;    // target px
	uint patch;
	float tone;
	float coverage;
	bool pressed;   // under a body's feet (grass_compute.hlsl body_under_strength)
};

blade_texel decode(float4 texel, float2 pixel)
{
	blade_texel b = (blade_texel)0;
	const uint red = (uint)round(texel.r * channel_max);
	const uint green = (uint)round(texel.g * channel_max);
	const uint blue = (uint)round(texel.b * channel_max);
	const uint rise = (green & rise_mask) | ((blue >> rise_high_shift) << rise_high_place);
	b.root = pixel + float2((float)(red & offset_mask) - offset_bias, (float)rise);
	b.pressed = (red & pressed_flag) != 0u;
	b.patch = green >> patch_shift;
	b.tone = (float)(blue & tone_mask) / tone_steps * depth.w;
	b.coverage = texel.a;
	return b;
}

float4 texel_at(Texture2D<float4> source, SamplerState filter, float2 pixel)
{
	return source.SampleLevel(filter, (pixel + 0.5) * area.xy, 0.0);
}

bool item_mark(float4 stamp)
{
	return stamp.b - stamp.a > item_mark_threshold;
}

// the stamp row of target row `y` (its px centre), unclamped
float row_at(float y)
{
	return (y - area.z + 0.5) / area.w - depth.x + depth.y;
}

float blade_row_of(float2 root)
{
	return clamp(row_at(root.y), 0.0, depth.z);
}

float art_row_of(float4 stamp)
{
	return (stamp.r / stamp.a) * channel_max + (stamp.g / stamp.a);
}

bool body_art(float4 stamp)
{
	const float blue = stamp.b / stamp.a;
	return blue >= body_mark_floor && blue <= standing_art;
}

// HB-0827: whether `pixel`, on a body stamped at `art_row`, lies within body.x px above that body's feet line (its
// stamp row, one line for every column, so gaps between legs or under a cape never reach higher). Grass in front of a
// body draws over its bottom few px only, so nothing hides in tall grass (user decision 2026-11-01, HB-0827)
bool in_feet_cover(float2 pixel, float art_row)
{
	return row_at(pixel.y) >= art_row - body.x / area.w;
}

// HB-0808: 0..1, how far an object's edge lets grass in, from its stamp's blue band: a mark's (none for a dropped
// item or the cover mark), other art's; a body takes none
float mark_intrusion(float4 stamp)
{
	if (stamp.b >= item_mark_floor || stamp.b < intrusion_mark_base)
	{
		return 0.0;
	}
	return saturate((stamp.b - intrusion_mark_base) / intrusion_mark_span);
}

float art_intrusion(float4 stamp)
{
	const float blue = stamp.b / stamp.a;
	if (blue > standing_art)
	{
		return saturate((blue - blocking_blue_base) / blocking_blue_span);
	}
	return blue < body_mark_floor ? saturate(blue / open_blue_span) : 0.0;
}

// HB-0808: the world-seeded value noise the tufts follow (no time input: still frame to frame)
float noise_hash(int2 cell, uint salt)
{
	uint h = uint(cell.x) * hash_prime_x + uint(cell.y) * hash_prime_y + salt * hash_prime_salt;
	h = (h ^ (h >> hash_shift_first)) * hash_mix;
	h ^= h >> hash_shift_second;
	return float(h & hash_mantissa_mask) / noise_hash_max;
}

float value_noise(float2 p, uint salt)
{
	const float2 cell = floor(p);
	const float2 f = smoothstep(0.0, 1.0, p - cell);
	const int2 c = int2(cell);
	const float top = lerp(noise_hash(c, salt), noise_hash(c + int2(1, 0), salt), f.x);
	const float low = lerp(noise_hash(c + int2(0, 1), salt), noise_hash(c + int2(1, 1), salt), f.x);
	return lerp(top, low, f.y);
}

// the world px a root at `root` (target px) may stand inside an object's near edge and still count as in front of it
float intrusion_reach(float2 root)
{
	if (edge.y <= 0.0)
	{
		return 0.0;
	}
	const float2 p = (root - float2(edge.x, area.z)) * edge.z;
	const float n = lerp(value_noise(p, noise_salt_coarse), value_noise(p * noise_detail_scale, noise_salt_detail),
	                     noise_detail_share);
	const float edge_start = 1.0 - edge.w - tuft_soft_half;
	return edge.y * smoothstep(edge_start, edge_start + tuft_soft, n);
}

// whether the stamp at `pixel` holds nothing: no art and no mark. Anything else there (the object, a body, other art)
// counts as still on the object, so a probe that meets it never reveals grass
bool bare_ground(float2 pixel)
{
	const float4 probe = texel_at(depth_texture, depth_sampler, pixel);
	return probe.a <= 0.0 && !item_mark(probe);
}

#include "bubble_math.hlsli"

// HB-0743: the player mask at `pixel` (r: the front art there is faded, g: the local player's body, b: another body),
// or nothing while it holds no frame of a live bubble
float4 player_mask_at(float2 pixel)
{
	if (bubble_shape.z <= 0.0 || body.z <= 0.0)
	{
		return float4(0.0, 0.0, 0.0, 0.0);
	}
	return texel_at(player_texture, player_sampler, pixel);
}

// HB-0743: how much of grass hidden by object art at `position` shows through the bubble: the share of the ground the
// faded art lets through, only where the art in front is one the bubble really faded this frame and no other body
// shows there; 0 = none
float faded_reveal(float2 position)
{
	const float4 mask = player_mask_at(position);
	if (mask.r < player_mask_cutoff || mask.b >= player_mask_cutoff)
	{
		return 0.0;
	}
	return bubble_shape.z * bubble_weight(position) * (1.0 - footprint_keep(position));
}

// the share of a blade a root's ground lets grow: 1, or 0 under standing art (the stamp is premultiplied by coverage, as
// the light compare decodes it; a root under a dropped item still grows). HB-0808: a root within its reach of the art's
// lower edge (bare ground once moved down by the reach) grows. HB-0743: a root behind art the bubble fades grows at it
float root_shown(float2 root, float reach, float blade_row)
{
	const float4 under = texel_at(depth_texture, depth_sampler, root);
	if (!(under.a > 0.0 && !item_mark(under) && under.b / under.a > standing_art))
	{
		return 1.0;
	}
	const float shift = reach * art_intrusion(under);
	if (shift > 0.0 && bare_ground(root + float2(0.0, shift)))
	{
		return 1.0;
	}
	return art_row_of(under) > blade_row ? faded_reveal(root) : 0.0;
}

// HB-0743: whether `pixel` lies on the local player's body: its own channel of the mask, never a reading of the
// stamp, so no other art can pass for it
bool player_at(float2 pixel)
{
	return player_mask_at(pixel).g >= player_mask_cutoff;
}

// HB-0743: whether a blade may draw over the local player's body at `pixel`, by the rules for any body at the
// player's row: in front of it, clear of the press window, within the feet cover
bool over_player(float2 pixel, float blade_row, bool pressed)
{
	return body.y <= blade_row && !(pressed && body.y > blade_row - place.w) && in_feet_cover(pixel, body.y);
}

// `shown` (the root's share) where no nearer art holds the stamp at `pixel` and no dropped item lies there, else 0. A
// pressed blade also yields to a body whose row lies within the press window (place.w rows) behind its root: the body
// that presses it. HB-0808: over an object, a blade whose root moved down by its reach is past the object's lower edge
// in this column (near-edge grass) draws in front; behind that, the object covers it (HB-0743: but for the bubble's
// fade of it). Bodies are never shifted
float open_at(float2 pixel, float2 root, float blade_row, float reach, bool pressed, float shown)
{
	const float4 front = texel_at(depth_texture, depth_sampler, pixel);
	if (item_mark(front))
	{
		// a dropped item sits on top of the grass (its mark may have taken all the coverage); so does a ground object,
		// but for grass rooted in front of its edge in this column, or within its reach of it
		const float scale = mark_intrusion(front);
		const bool near_edge = scale > 0.0 && bare_ground(float2(pixel.x, root.y + reach * scale));
		return near_edge ? shown : 0.0;
	}
	if (front.a <= 0.0)
	{
		return shown;
	}
	const float art_row = art_row_of(front);
	if (art_row > blade_row)
	{
		if (body_art(front))
		{
			return 0.0;
		}
		const float shift = reach * art_intrusion(front);
		const bool near_edge = shift > 0.0 && blade_row_of(float2(root.x, root.y + shift)) >= art_row
		                       && bare_ground(float2(pixel.x, root.y + shift));
		if (near_edge)
		{
			return shown;
		}
		// the bubble fades this art over the player's body too: a blade behind the body stays off it
		return player_at(pixel) && !over_player(pixel, blade_row, pressed) ? 0.0 : faded_reveal(pixel);
	}
	if (!body_art(front))
	{
		return shown;
	}
	// a body behind the root: the one pressing it keeps the blades under its feet beneath it (HB-0747); in front of any
	// other body only the feet cover shows (HB-0827)
	if (pressed && art_row > blade_row - place.w)
	{
		return 0.0;
	}
	return in_feet_cover(pixel, art_row) ? shown : 0.0;
}

// the root's 2x2 ground patch (the root px, its right neighbour, the two above): the grass ones, else the root alone
float3 ground_at(blade_texel b)
{
	float3 sum = float3(0.0, 0.0, 0.0);
	float taken = 0.0;
	[unroll] for (int k = 0; k < patch_taps; ++k)
	{
		if ((b.patch & (1u << k)) != 0u)
		{
			sum += texel_at(ground_texture, ground_sampler, b.root + float2(k & 1, -(k >> 1))).rgb;
			taken += 1.0;
		}
	}
	const float3 ground = taken > 0.0 ? sum / taken : texel_at(ground_texture, ground_sampler, b.root).rgb;
	// HB-0905: light snow frosts the blades that poke through (snow_core.js frost): body.w of the snow colour
	return lerp(ground, frost_rgb, body.w);
}

#ifdef HIGH_QUALITY
// the share of the output px no nearer art covers: the stamp's open test, filtered over its four nearest texels
float open_share(float2 target, float2 root, float blade_row, float reach, bool pressed, float shown)
{
	const float2 p = target - 0.5;
	const float2 base = floor(p);
	const float2 t = p - base;
	const float top = lerp(open_at(base, root, blade_row, reach, pressed, shown),
	                       open_at(base + float2(1.0, 0.0), root, blade_row, reach, pressed, shown), t.x);
	const float low = lerp(open_at(base + float2(0.0, 1.0), root, blade_row, reach, pressed, shown),
	                       open_at(base + float2(1.0, 1.0), root, blade_row, reach, pressed, shown), t.x);
	return lerp(top, low, t.y);
}

// one layer's blade over this px: premultiplied colour (unlit) and its share
float4 layer_blade(float4 texel, float2 target)
{
	if (texel.a <= 0.0)
	{
		return float4(0.0, 0.0, 0.0, 0.0);
	}
	const blade_texel b = decode(texel, floor(target));
	const float reach = intrusion_reach(b.root);
	const float blade_row = blade_row_of(b.root);
	const float shown = root_shown(b.root, reach, blade_row);
	if (shown <= 0.0)
	{
		return float4(0.0, 0.0, 0.0, 0.0);
	}
	const float share = b.coverage * open_share(target, b.root, blade_row, reach, b.pressed, shown);
	return float4(saturate(ground_at(b) * b.tone) * share, share);
}

float4 main(pixel_input input) : SV_Target0
{
	const float2 at = floor(input.position.xy) - place.xy;
	const float2 target = (at + 0.5) * float2(layer.x, place.z) + layer.yz;
	const int3 texel = int3(at, 0);
	const float4 front = layer_blade(front_texture.Load(texel), target);
	// HB-0884: a whole front blade leaves the back none of the px (times exactly 0), so it is not worked out
	float4 back = float4(0.0, 0.0, 0.0, 0.0);
	if (front.a < 1.0)
	{
		back = layer_blade(back_texture.Load(texel), target);
	}
	const float alpha = front.a + back.a * (1.0 - front.a);
	if (alpha <= 0.0)
	{
		discard;
	}
	const float3 light = layer.w > 0.0 ? light_texture.SampleLevel(light_sampler, target * area.xy, 0.0).rgb
	                                   : float3(1.0, 1.0, 1.0);
	return float4((front.rgb + back.rgb * (1.0 - front.a)) * light, alpha);
}
#else
float4 main(pixel_input input) : SV_Target0
{
	const float2 pixel = floor(input.position.xy);
	const float4 texel = texel_at(blade_texture, blade_sampler, pixel);
	if (texel.a < shown_cut)
	{
		discard;
	}
	const blade_texel b = decode(texel, pixel);
	const float reach = intrusion_reach(b.root);
	const float blade_row = blade_row_of(b.root);
	const float shown = root_shown(b.root, reach, blade_row);
	const float share = shown > 0.0 ? open_at(pixel, b.root, blade_row, reach, b.pressed, shown) : 0.0;
	if (share <= 0.0)
	{
		discard;
	}
	// premultiplied: whole everywhere but through the bubble's fade (HB-0743)
	return float4(saturate(ground_at(b) * b.tone) * share, share);
}
#endif
