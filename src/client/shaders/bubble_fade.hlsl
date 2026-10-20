// SEE-THROUGH BUBBLE (HB-0342): an occluder's art drawn exactly as SDL draws it, except that inside the ellipse
// around the local player its alpha fades. Bindings as light_probe_hlsl.
Texture2D<float4> sprite_texture : register(t0, space2);
SamplerState sprite_sampler : register(s0, space2);
Texture2D<float4> mask_texture : register(t1, space2); // HB-0681: the footprint mask
SamplerState mask_sampler : register(s1, space2);

// SLOT 1, NOT 0. The same two lines walk_behind_hlsl ends with.
cbuffer bubble_params : register(b1, space3)
{
	float4 bubble_ellipse; // the bubble's centre and the core ellipse's semi-axes in target px
	float4 bubble_shape;   // margin (whole fade), feather (beyond it), the whole fade (0 = none), unused
	float4 mask_area;      // HB-0681: the mask's origin (target px), px per texel, enabled (0 = no mask)
	float4 mask_size;      // the used texels (w, h), then 1 / the texture's width and height
};

struct pixel_input
{
	float4 position : SV_Position;
	float4 color : COLOR0;
	float2 texcoord : TEXCOORD0;
};

// 1 out to the core ellipse's axes + margin, then easing to 0 over the feather beyond it
float bubble_weight(float2 position)
{
	float2 offset = position - bubble_ellipse.xy;
	float2 inner_axes = max(bubble_ellipse.zw + bubble_shape.x, 0.001);
	float2 outer_axes = max(bubble_ellipse.zw + bubble_shape.x + bubble_shape.y, 0.001);
	float inner = length(offset / inner_axes);
	if (inner <= 1.0)
	{
		return 1.0;
	}
	float outer = length(offset / outer_axes);
	// along the ray from the centre: 0 on the inner ellipse, 1 on the outer
	float span = max(1.0 / outer - 1.0 / inner, 0.00001);
	float t = saturate((1.0 - 1.0 / inner) / span);
	// smoothstep (3t^2 - 2t^3): flat at both ends, and the gentlest such curve in the middle (slope 1.5)
	return 1.0 - t * t * (3.0 - 2.0 * t);
}

// HB-0681: 1 where the footprint mask keeps an object's art whole (its unwalkable tiles, grown and feathered), 0 clear
// of it. The mask is a quarter-resolution texture; four taps at the texel centres blend it smoothly (point sampler).
float footprint_keep(float2 position)
{
	if (mask_area.w <= 0.0)
	{
		return 0.0;
	}
	float2 texel = (position - mask_area.xy) / mask_area.z - 0.5;
	float2 base = floor(texel);
	float2 blend = texel - base;
	float2 last = mask_size.xy - 1.0;
	float2 low = clamp(base, 0.0, last);
	float2 high = clamp(base + 1.0, 0.0, last);
	float a = mask_texture.SampleLevel(mask_sampler, (low + 0.5) * mask_size.zw, 0).r;
	float b = mask_texture.SampleLevel(mask_sampler, (float2(high.x, low.y) + 0.5) * mask_size.zw, 0).r;
	float c = mask_texture.SampleLevel(mask_sampler, (float2(low.x, high.y) + 0.5) * mask_size.zw, 0).r;
	float d = mask_texture.SampleLevel(mask_sampler, (high + 0.5) * mask_size.zw, 0).r;
	return lerp(lerp(a, b, blend.x), lerp(c, d, blend.x), blend.y);
}

float4 main(pixel_input input) : SV_Target0
{
	float4 texel = sprite_texture.Sample(sprite_sampler, input.texcoord) * input.color;
	// alpha only: right under the alpha blend and the additive hover pass alike
	texel.a *= 1.0 - bubble_shape.z * bubble_weight(input.position.xy) * (1.0 - footprint_keep(input.position.xy));
	return texel;
}
