// GRASS BLADES (HB-0742, HB-0745): the blades the compute passes laid out this frame (grass_compute.hlsl), coloured and
// depth-tested. Each texel names its blade's root (x offset + bias | pressed << 7 in red; rise | patch << 4 in green, the
// patch bits saying which of the root's 2x2 ground px are grass), its tone (blue, over 0..tone_range) and its coverage
// (alpha). The colour is the average of the root's grass px in the ground copy; a blade is dropped where nearer art holds
// the depth stamp, or whole where its root lies under standing art (the stamp's blue). HB-0747: a blade a body presses
// also yields to every body pixel (a living body's or a corpse's) whose row is within a press's front reach of its root,
// so pressed grass stays under the body pressing it while untouched grass in front still overlaps the feet.
// Plain (Standard): drawn over the world layer after the sprites, one blade texel per target px; t0 is the ground
// copy, t1 the depth stamp, t2 the blades. Built with -D HIGH_QUALITY (High): drawn over the composited world in
// output px from two layers (the front blade and the one under it, each with its coverage), each blade's share of the
// stamp filtered, lit from the light layer; t0 the ground copy, t1 the stamp, t2 the light layer, t3 and t4 the front
// and back layers. Output premultiplied. Bindings as light_probe_hlsl.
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
#else
Texture2D<float4> blade_texture : register(t2, space2);
SamplerState blade_sampler : register(s2, space2);
#endif

// SLOT 1, NOT 0: SDL pushes its own fragment constants at slot 0
cbuffer grass_params : register(b1, space3)
{
	float4 area;  // 1 / target width, 1 / target height, target px of world y 0, tile px
	float4 depth; // the stamp's row origin, its bias, its largest row (one 8-bit channel), the tone's range
	float4 layer; // High: target px per output px across, the layer's origin in target px (x, y), 1 = lit
	float4 place; // High: the layer's top-left in output px (x, y), target px per output px down; both: the press window
};

struct pixel_input
{
	float4 position : SV_Position;
	float4 color : COLOR0;
	float2 texcoord : TEXCOORD0;
};

static const float channel_max = 255.0;
static const float offset_bias = 64.0; // grass_compute.hlsl offset_bias
static const uint offset_mask = 127u;
static const uint pressed_flag = 128u; // grass_compute.hlsl pressed_flag
static const uint rise_mask = 15u;
static const uint patch_shift = 4u;
static const float standing_art = 0.5;
// a dropped item's mark (in_game_screen.h grass_ground_item_mark): its hard-edged pixels leave blue 1 and coverage 0,
// whatever lay under them; no alpha-over art leaves blue past its coverage, and art drawn over the mark at half
// coverage or more takes it back under this (open art at a quarter, a body's at about 0.29)
static const float item_mark_threshold = 0.5;
// a body's stamp blue (in_game_screen.h grass_body_mark, 64 / 255); its edge at half coverage over open art keeps half
static const float body_mark = 64.0 / channel_max;
static const float body_mark_floor = body_mark * 0.5;
static const float shown = 0.5;
static const int patch_taps = 4;

struct blade_texel
{
	float2 root;    // target px
	uint patch;
	float tone;
	float coverage;
	bool pressed;   // a body presses it (grass_compute.hlsl body_pressed_strength)
};

blade_texel decode(float4 texel, float2 pixel)
{
	blade_texel b = (blade_texel)0;
	const uint red = (uint)round(texel.r * channel_max);
	const uint green = (uint)round(texel.g * channel_max);
	b.root = pixel + float2((float)(red & offset_mask) - offset_bias, (float)(green & rise_mask));
	b.pressed = (red & pressed_flag) != 0u;
	b.patch = green >> patch_shift;
	b.tone = texel.b * depth.w;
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

// the stamp is premultiplied by coverage, as the light compare decodes it; a root under a dropped item still grows
bool root_under_art(float2 root)
{
	const float4 under = texel_at(depth_texture, depth_sampler, root);
	return under.a > 0.0 && !item_mark(under) && under.b / under.a > standing_art;
}

float blade_row_of(float2 root)
{
	return clamp((root.y - area.z + 0.5) / area.w - depth.x + depth.y, 0.0, depth.z);
}

bool body_art(float4 stamp)
{
	const float blue = stamp.b / stamp.a;
	return blue >= body_mark_floor && blue <= standing_art;
}

// 1 where no nearer art holds the stamp at `pixel` and no dropped item lies there, else 0. A pressed blade also yields
// to a body whose row lies within the press window (place.w rows) behind its root: the body that presses it
float open_at(float2 pixel, float blade_row, bool pressed)
{
	const float4 front = texel_at(depth_texture, depth_sampler, pixel);
	if (item_mark(front))
	{
		return 0.0; // a dropped item sits on top of the grass (its mark may have taken all the coverage)
	}
	if (front.a <= 0.0)
	{
		return 1.0;
	}
	const float art_row = (front.r / front.a) * channel_max + (front.g / front.a);
	if (art_row > blade_row)
	{
		return 0.0;
	}
	return pressed && art_row > blade_row - place.w && body_art(front) ? 0.0 : 1.0;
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
	return taken > 0.0 ? sum / taken : texel_at(ground_texture, ground_sampler, b.root).rgb;
}

#ifdef HIGH_QUALITY
// the share of the output px no nearer art covers: the stamp's open test, filtered over its four nearest texels
float open_share(float2 target, float blade_row, bool pressed)
{
	const float2 p = target - 0.5;
	const float2 base = floor(p);
	const float2 t = p - base;
	const float top = lerp(open_at(base, blade_row, pressed), open_at(base + float2(1.0, 0.0), blade_row, pressed), t.x);
	const float low = lerp(open_at(base + float2(0.0, 1.0), blade_row, pressed),
	                       open_at(base + float2(1.0, 1.0), blade_row, pressed), t.x);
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
	if (root_under_art(b.root))
	{
		return float4(0.0, 0.0, 0.0, 0.0);
	}
	const float share = b.coverage * open_share(target, blade_row_of(b.root), b.pressed);
	return float4(saturate(ground_at(b) * b.tone) * share, share);
}

float4 main(pixel_input input) : SV_Target0
{
	const float2 at = floor(input.position.xy) - place.xy;
	const float2 target = (at + 0.5) * float2(layer.x, place.z) + layer.yz;
	const int3 texel = int3(at, 0);
	const float4 front = layer_blade(front_texture.Load(texel), target);
	const float4 back = layer_blade(back_texture.Load(texel), target);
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
	if (texel.a < shown)
	{
		discard;
	}
	const blade_texel b = decode(texel, pixel);
	if (root_under_art(b.root) || open_at(pixel, blade_row_of(b.root), b.pressed) <= 0.0)
	{
		discard;
	}
	return float4(saturate(ground_at(b) * b.tone), 1.0);
}
#endif
