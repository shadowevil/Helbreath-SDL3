// MODEL COMPOSITE (3D player models at output resolution): a player's 3D body cell, and the sprite layers drawn over it
// (hair, worn gear, status passes), drawn over the upscaled world in OUTPUT pixels. Each pixel maps back to the world
// target's pixel (the stamps', the light layer's) by stamp_map, the same affine draw_grass_high uses. It then hides
// as the sprite pass would have hidden it: under whatever the sprite pass drew after the body there (the order stamp,
// model_order_hlsl: a translucent drawer lets it show through by what it leaves, art the bubble fades by the fade),
// and where a large object's nearer column covers it (the walk-behind test, against the occluder stamp). It is lit
// by the light layer the world was multiplied by, then the over-expose layer is added, as the world got it after the
// multiply (only through an alpha blend: the world under the draw already holds it, so an additive draw adds none).
// SDL_GPU render-state bindings, as walk_behind_hlsl: SDL's sprite at t0; ours from t1 in space2, uniforms at b1 space3.
Texture2D<float4> sprite_texture : register(t0, space2);
SamplerState sprite_sampler : register(s0, space2);
Texture2D<float4> order_texture : register(t1, space2);    // the order stamp: what the sprite pass drew after the body
SamplerState order_sampler : register(s1, space2);
Texture2D<float4> occluder_texture : register(t2, space2); // the occluder stamp: large objects' columns only
SamplerState occluder_sampler : register(s2, space2);
Texture2D<float4> light_texture : register(t3, space2);    // the light layer (LINEAR)
SamplerState light_sampler : register(s3, space2);
Texture2D<float4> mask_texture : register(t4, space2);     // HB-0681: the bubble's footprint mask
SamplerState mask_sampler : register(s4, space2);
Texture2D<float4> overexpose_texture : register(t5, space2); // the over-expose layer (LINEAR), added past the multiply
SamplerState overexpose_sampler : register(s5, space2);

// SLOT 1, NOT 0. Whole float4 lines; the last four are bubble_fade_hlsl's, so bubble_math.hlsli reads them as is.
cbuffer model_composite_params : register(b1, space3)
{
	float4 stamp_map;      // output px -> world target px: x * stamp_map.xy + stamp_map.zw
	float4 stamp_texel;    // 1 / the stamps' size (w, h), the subject's row (stamp units), the coverage cut
	float4 modes;          // the body's draw index, lit (1), walk-behind test (1), unused
	float4 extras;         // walk-behind reveal in the bubble (1), order stamp valid (1), over-expose (overexpose_*),
	                       // unused
	float4 bubble_ellipse; // HB-0342: the bubble's centre and the core ellipse's semi-axes in target px
	float4 bubble_shape;   // margin (whole fade), feather (beyond it), the live fade (0 = none), whole (1 = unfaded)
	float4 mask_area;      // HB-0681: the mask's origin (target px), px per texel, enabled (0 = no mask)
	float4 mask_size;      // the used texels (w, h), then 1 / the texture's width and height
};

struct pixel_input
{
	float4 position : SV_Position;
	float4 color : COLOR0;
	float2 texcoord : TEXCOORD0;
};

static const float code_step = 255.0;  // one 8-bit channel's codes
static const float faded_flag = 128.0; // the order code's top bit: the drawer is art the bubble fades
static const float alpha_floor = 0.002; // below this a pixel adds nothing: discard it
// extras.z: how the draw takes the over-expose layer, by its blend (sdl_renderer composite_output_draws)
static const float overexpose_straight = 0.5;      // above: a straight alpha blend, the layer added whole
static const float overexpose_premultiplied = 1.5; // above: a premultiplied blend, the layer scaled by coverage

#include "bubble_math.hlsli"

// the bubble's fade at this pixel (0 = none): how much of what a faded drawer covers shows through it
float bubble_faint(float2 position)
{
	if (bubble_shape.z <= 0.0)
	{
		return 0.0;
	}
	return bubble_shape.z * bubble_weight(position) * (1.0 - footprint_keep(position));
}

// as walk_behind_hlsl: how much of a part a large object hides shows inside the local player's bubble; 0 hides it
float walk_reveal(float2 position)
{
	if (extras.x <= 0.5)
	{
		return 0.0;
	}
	if (bubble_shape.w > 0.0)
	{
		return bubble_faint(position) > 0.0 ? 1.0 : 0.0;
	}
	return bubble_faint(position);
}

float4 main(pixel_input input) : SV_Target0
{
	float4 texel = sprite_texture.Sample(sprite_sampler, input.texcoord) * input.color;
	float2 target_px = input.position.xy * stamp_map.xy + stamp_map.zw;
	float2 uv = target_px * stamp_texel.xy;
	// the sprite pass's order: what it drew after the body here covers it, by what that drawer leaves
	if (extras.y > 0.5)
	{
		float4 order = order_texture.Sample(order_sampler, uv);
		if (order.a >= stamp_texel.w)
		{
			float high = round(order.r * code_step);
			float faded = high >= faded_flag ? 1.0 : 0.0;
			float index = (high - faded * faded_flag) * (code_step + 1.0) + round(order.g * code_step);
			if (index > modes.x)
			{
				texel.a *= faded > 0.5 ? bubble_faint(target_px) : 1.0 - order.b;
			}
		}
	}
	// the walk-behind test: a large object's nearer column (drawn before the body or not) covers it
	if (modes.z > 0.5)
	{
		float4 occluder = occluder_texture.Sample(occluder_sampler, uv);
		if (occluder.a >= stamp_texel.w)
		{
			float occluder_row = (occluder.r / occluder.a) * code_step + (occluder.g / occluder.a);
			if (occluder_row > stamp_texel.z)
			{
				texel.a *= walk_reveal(target_px);
			}
		}
	}
	// discard, not a zero: right under every blend the layers use (alpha, add, subtract)
	if (texel.a <= alpha_floor)
	{
		discard;
	}
	if (modes.y > 0.5)
	{
		// world * light, as end_light_layer multiplies the world target (white is a no-op)
		texel.rgb *= light_texture.Sample(light_sampler, uv).rgb;
	}
	if (extras.z > overexpose_straight)
	{
		// as end_overexpose_layer ADDs it (its colour times its own alpha); a premultiplied draw adds it by coverage
		float4 over = overexpose_texture.Sample(overexpose_sampler, uv);
		float share = extras.z > overexpose_premultiplied ? texel.a : 1.0;
		texel.rgb += over.rgb * over.a * share;
	}
	return texel;
}
