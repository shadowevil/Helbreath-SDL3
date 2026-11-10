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

#include "bubble_math.hlsli"

float4 main(pixel_input input) : SV_Target0
{
	float4 texel = sprite_texture.Sample(sprite_sampler, input.texcoord) * input.color;
	// alpha only: right under the alpha blend and the additive hover pass alike
	texel.a *= 1.0 - bubble_shape.z * bubble_weight(input.position.xy) * (1.0 - footprint_keep(input.position.xy));
	return texel;
}
