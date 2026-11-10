// MODEL ORDER STAMP (3D player models at output resolution): the sprite pass's own painter's order, for the bodies the
// composite draws after it. Every item the sprite pass drew AFTER the first held body (and is not itself held) stamps
// its silhouette here in the vertex colour, which carries its draw index and its opacity (sdl_renderer
// begin_order_stamp). Opaque, whole-texel writes only: a pixel at or above the coverage cut takes the code exactly, a
// fringe below it nothing, so no two codes ever mix. A character is cut where a large object's nearer column covers
// it, as the sprite pass's walk-behind test cut it. Bindings as walk_behind_hlsl: the sprite at t0, ours from t1.
Texture2D<float4> sprite_texture : register(t0, space2);
SamplerState sprite_sampler : register(s0, space2);
Texture2D<float4> occluder_texture : register(t1, space2); // the occluder stamp (large objects' columns)
SamplerState occluder_sampler : register(s1, space2);

// SLOT 1, NOT 0.
cbuffer model_order_params : register(b1, space3)
{
	float2 occluder_texel; // 1 / the occluder stamp's size: turns a pixel position into a UV
	float subject_row;     // the stamping character's own row (stamp units)
	float coverage_cut;    // sprite (and occluder) coverage at or above which a pixel counts
	float4 test;           // x: 1 = cut by the occluder stamp (a character), y..w unused
};

struct pixel_input
{
	float4 position : SV_Position;
	float4 color : COLOR0;
	float2 texcoord : TEXCOORD0;
};

float4 main(pixel_input input) : SV_Target0
{
	float4 texel = sprite_texture.Sample(sprite_sampler, input.texcoord);
	if (texel.a < coverage_cut)
	{
		discard;
	}
	if (test.x > 0.5)
	{
		float4 occluder = occluder_texture.Sample(occluder_sampler, input.position.xy * occluder_texel);
		if (occluder.a >= coverage_cut)
		{
			// premultiplied by coverage, exactly as walk_behind_hlsl decodes it
			float occluder_row = (occluder.r / occluder.a) * 255.0 + (occluder.g / occluder.a);
			if (occluder_row > subject_row)
			{
				discard;
			}
		}
	}
	return float4(input.color.rgb, 1.0);
}
