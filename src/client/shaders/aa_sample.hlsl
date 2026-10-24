// ANTI-ALIASED SAMPLE (HB-0396): a magnified texture sampled with a blend band at each texel seam, eased by
// smoothstep - a 0-px band is nearest, a 1-texel band a smoothstep bilinear. The band is band.x output px plus
// band.y of one texel. Each tap is premultiplied, so a transparent neighbour never darkens an edge. Bindings as
// light_probe_hlsl. Built four times: plain (the world); -D UI_SEAM (magnified UI pixel art and text), whose band
// narrows at low magnification; -D PAIR_BLEND (UI art drawn 1:1 from a pair texture), which blends a frame's sharp and
// xBR resamples by the strength; and -D CIRCLE_RIM, which cuts the quad to its inscribed disc with one output pixel
// of coverage - the vertex colour's red and green then carry the quad's local 0..1 position. -D PREMULTIPLIED (the
// world's late layer, HB-0745) reads a premultiplied texture and returns premultiplied colour, so a texel that only
// adds light (alpha 0) keeps it.
Texture2D<float4> sprite_texture : register(t0, space2);
SamplerState sprite_sampler : register(s0, space2);

// SLOT 1, NOT 0: SDL pushes its own fragment constants at slot 0
cbuffer aa_params : register(b1, space3)
{
	float4 band; // the band in output px (x) plus a share of one texel (y); z the pair blend, 0..1
};

struct pixel_input
{
	float4 position : SV_Position;
	float4 color : COLOR0;
	float2 texcoord : TEXCOORD0;
};

// texels per output pixel under which an axis counts as magnified (1:1 measures 1, give or take rounding)
static const float magnified_below = 0.99;

// one texel, read at its centre (exact under any filter) and premultiplied
float4 premultiplied_texel(float2 texel, float2 size)
{
	float4 c = sprite_texture.SampleLevel(sprite_sampler, (texel + 0.5) / size, 0.0);
#ifdef PREMULTIPLIED
	return c;
#else
	return float4(c.rgb * c.a, c.a);
#endif
}

float4 banded_sample(float2 texcoord)
{
	uint width = 0;
	uint height = 0;
	sprite_texture.GetDimensions(width, height);
	float2 size = float2(width, height);
	float2 position = texcoord * size;
	float2 texels_per_pixel = max(fwidth(position), 1.0e-5);
	// drawn 1:1 or smaller there is no seam to ease: the texture's own sampler, exactly as without the shader, so a
	// pre-resampled UI frame a fraction of a pixel off the grid neither softens nor rounds differently
	if (all(texels_per_pixel >= magnified_below))
	{
		return sprite_texture.SampleLevel(sprite_sampler, texcoord, 0.0);
	}
	float2 band_pixels = band.x + band.y / texels_per_pixel;
#ifdef UI_SEAM
	// UI art only a little magnified has texels one or two pixels wide: a whole-pixel band there would be a blur, so
	// the band narrows with the magnification, full from 2x up
	band_pixels *= saturate(1.0 / texels_per_pixel - 1.0);
#endif
	float2 band_texels = min(band_pixels * texels_per_pixel, 1.0);
	// an axis drawn 1:1 beside a magnified one: nearest along it
	band_texels *= step(texels_per_pixel, magnified_below);
	// the nearest seam; how far across its band this pixel sits, 0 = wholly the left texel, 1 = wholly the right
	float2 seam = floor(position + 0.5);
	float2 across = clamp((position - seam) / max(band_texels, 1.0e-5), -0.5, 0.5) + 0.5;
	across = smoothstep(0.0, 1.0, across);
	float4 top = lerp(premultiplied_texel(seam + float2(-1.0, -1.0), size),
	                  premultiplied_texel(seam + float2(0.0, -1.0), size), across.x);
	float4 bottom = lerp(premultiplied_texel(seam + float2(-1.0, 0.0), size),
	                     premultiplied_texel(seam, size), across.x);
	float4 blended = lerp(top, bottom, across.y);
#ifdef PREMULTIPLIED
	return blended;
#else
	return blended.a > 0.0 ? float4(blended.rgb / blended.a, blended.a) : float4(0.0, 0.0, 0.0, 0.0);
#endif
}

#ifdef PAIR_BLEND
// a pair texture holds one frame twice side by side - its sharp resample, then its xBR enlargement - drawn 1:1 from the
// left half; the xBR half differs only along the silhouette, where the two blend in premultiplied space by the
// strength, so no transparent neighbour darkens an edge. The sharp texel comes from the sampler, exactly as a plain
// draw takes it; a draw whose pixel centres sit on texel edges can round either way, so the xBR texel is read at
// whichever texel next to that point holds the sharp value, never at an offset coordinate that rounds on its own.
float4 paired_sample(float2 texcoord)
{
	float4 sharp = sprite_texture.SampleLevel(sprite_sampler, texcoord, 0.0);
	uint width = 0;
	uint height = 0;
	sprite_texture.GetDimensions(width, height);
	int half_width = int(width / 2);
	float2 texel = texcoord * float2(half_width * 2, height);
	int2 under = int2(floor(texel));
	int2 toward = int2(frac(texel.x) < 0.5 ? -1 : 1, frac(texel.y) < 0.5 ? -1 : 1);
	int2 candidates[4] = {under, under + int2(toward.x, 0), under + int2(0, toward.y), under + toward};
	int2 chosen = under;
	bool found = false;
	for (int i = 3; i >= 0; --i)
	{
		int2 at = clamp(candidates[i], int2(0, 0), int2(half_width - 1, int(height) - 1));
		if (all(sprite_texture.Load(int3(at, 0)) == sharp))
		{
			chosen = at;
			found = true;
		}
	}
	if (!found)
	{
		return sharp;
	}
	float4 smooth = sprite_texture.Load(int3(chosen + int2(half_width, 0), 0));
	if (all(sharp == smooth))
	{
		return sharp; // outside the edge band the halves match: the sharp texel, bit for bit, at every strength
	}
	float4 blended = lerp(float4(sharp.rgb * sharp.a, sharp.a), float4(smooth.rgb * smooth.a, smooth.a), band.z);
	return blended.a > 0.0 ? float4(blended.rgb / blended.a, blended.a) : float4(0.0, 0.0, 0.0, 0.0);
}
#endif

float4 main(pixel_input input) : SV_Target0
{
#ifdef PAIR_BLEND
	float4 texel = paired_sample(input.texcoord);
#else
	float4 texel = banded_sample(input.texcoord);
#endif
#ifdef CIRCLE_RIM
	float2 local = input.color.rg;
	float2 pixels_per_unit = 1.0 / max(fwidth(local), 1.0e-6);
	float2 offset = (local - 0.5) * pixels_per_unit;
	float radius = 0.5 * min(pixels_per_unit.x, pixels_per_unit.y);
	float coverage = saturate(radius - length(offset) + 0.5);
	return float4(texel.rgb, texel.a * coverage * input.color.a);
#else
	return texel * input.color;
#endif
}
