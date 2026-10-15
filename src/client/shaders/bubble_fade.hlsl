// SEE-THROUGH BUBBLE (HB-0342): an occluder's art drawn exactly as SDL draws it, except that inside the ellipse
// around the local player its alpha fades. Bindings as light_probe_hlsl.
Texture2D<float4> sprite_texture : register(t0, space2);
SamplerState sprite_sampler : register(s0, space2);

// SLOT 1, NOT 0. The same two lines walk_behind_hlsl ends with.
cbuffer bubble_params : register(b1, space3)
{
	float4 bubble_ellipse; // the bubble's centre and the core ellipse's semi-axes in target px
	float4 bubble_shape;   // margin (whole fade), feather (beyond it), the whole fade (0 = none), unused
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

float4 main(pixel_input input) : SV_Target0
{
	float4 texel = sprite_texture.Sample(sprite_sampler, input.texcoord) * input.color;
	// alpha only: right under the alpha blend and the additive hover pass alike
	texel.a *= 1.0 - bubble_shape.z * bubble_weight(input.position.xy);
	return texel;
}
