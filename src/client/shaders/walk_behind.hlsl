// WALK-BEHIND TEST (HB-0341): a character drawn exactly as SDL draws it, except where the occluder stamp holds a
// large object's column NEARER than the character's own row. Bindings as light_probe_hlsl.
Texture2D<float4> sprite_texture : register(t0, space2);
SamplerState sprite_sampler : register(s0, space2);
Texture2D<float4> occluder_texture : register(t1, space2);
SamplerState occluder_sampler : register(s1, space2);

// SLOT 1, NOT 0. Whole float4 lines; the bubble's two are bubble_fade_hlsl's, so both shaders read one layout.
cbuffer walk_behind_params : register(b1, space3)
{
	float2 occluder_texel; // 1 / occluder size: turns a pixel position into a UV
	float subject_row;     // the character's own row, in stamp units
	float coverage_cut;    // occluder coverage at or above which the pixel belongs to the object
	float4 bubble_ellipse; // HB-0342: the bubble's centre and the core ellipse's semi-axes in target px
	float4 bubble_shape;   // margin (whole fade), feather (beyond it), reveal (0 = none), whole (1 = unfaded)
};

struct pixel_input
{
	float4 position : SV_Position;
	float4 color : COLOR0;
	float2 texcoord : TEXCOORD0;
};

// THE one decision: does a nearer column of a large object hold this pixel?
bool behind_occluder(float2 position)
{
	float4 occluder = occluder_texture.Sample(occluder_sampler, position * occluder_texel);
	if (occluder.a < coverage_cut)
	{
		return false;
	}
	// premultiplied by coverage, exactly as the light compare decodes the depth stamp
	float occluder_row = (occluder.r / occluder.a) * 255.0 + (occluder.g / occluder.a);
	return occluder_row > subject_row;
}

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

// HB-0342: how much of a hidden pixel shows inside the local player's bubble; 0 hides it as before
float bubble_reveal(float2 position)
{
	if (bubble_shape.z <= 0.0)
	{
		return 0.0;
	}
	float weight = bubble_weight(position);
	// drawn before the art that hides it: that art fades over it, so it must not fade twice
	if (bubble_shape.w > 0.0)
	{
		return weight > 0.0 ? 1.0 : 0.0;
	}
	return bubble_shape.z * weight;
}

float4 main(pixel_input input) : SV_Target0
{
	float4 texel = sprite_texture.Sample(sprite_sampler, input.texcoord) * input.color;
	if (behind_occluder(input.position.xy))
	{
		float reveal = bubble_reveal(input.position.xy);
		// discard, not a zero: right under every blend the character's layers use (alpha, add, subtract)
		if (reveal <= 0.0)
		{
			discard;
		}
		texel.a *= reveal;
	}
	return texel;
}
