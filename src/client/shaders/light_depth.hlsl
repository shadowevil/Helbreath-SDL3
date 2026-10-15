// DEPTH-AWARE LIGHT: no light on pixels of sprites that sort IN FRONT of it (plans/partial/lighting-rework-design.md
// sect. 1c, depth stamp encoding). Bindings as light_probe_hlsl: t/s in space2, b in space3.
Texture2D<float4> light_texture : register(t0, space2);
SamplerState light_sampler : register(s0, space2);
Texture2D<float4> depth_texture : register(t1, space2);
SamplerState depth_sampler : register(s1, space2);

// SLOT 1, NOT 0: SDL pushes its own fragment constants at slot 0 (plans/partial/lighting-rework.md, SDL gotchas)
cbuffer light_params : register(b1, space3)
{
	float2 depth_texel;  // 1 / depth target size: turns a pixel position into a UV
	float light_row;     // this light's own tile row, in the stamp's view-relative units
	float row_softness;  // tile rows the cut ramps over, so an edge is not a hard cliff
};

struct pixel_input
{
	float4 position : SV_Position;
	float4 color : COLOR0;
	float2 texcoord : TEXCOORD0;
};

float4 main(pixel_input input) : SV_Target0
{
	float4 texel = light_texture.Sample(light_sampler, input.texcoord) * input.color;

	// the stamp is SCREEN space: sampled by pixel position, not by this glow quad's own texcoord
	float2 depth_uv = input.position.xy * depth_texel;
	float4 stamp = depth_texture.Sample(depth_sampler, depth_uv);

	// alpha is coverage: zero is ground, which always takes the light (a pool in front of its lamp IS the pool)
	float coverage = stamp.a;
	if (coverage > 0.0)
	{
		// premultiplied by coverage; red is the whole tile row, green the fraction within it (smooth, not snapping)
		float sprite_row = (stamp.r / coverage) * 255.0 + (stamp.g / coverage);
		// row only: the x half of the sort is a tie-break, so side-by-side sprites never cut each other's light
		float ahead = sprite_row - light_row;
		// weighted by coverage, so a partial occluder (a canopy) dims the light rather than punching a hole
		float blocked = saturate(ahead / max(row_softness, 0.001)) * coverage;
		// RGB only: these draws are additive, so scaling alpha too would square the attenuation
		texel.rgb *= (1.0 - blocked);
	}
	return texel;
}
