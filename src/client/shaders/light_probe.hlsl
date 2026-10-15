// SDL_GPU fragment bindings: textures t[n] and samplers s[n] in space2, uniforms b[n] in space3; SDL's
// renderer holds t0 (the sprite), SDL_GPURenderStateCreateInfo::sampler_bindings follow from t1.
Texture2D<float4> sprite_texture : register(t0, space2);
SamplerState sprite_sampler : register(s0, space2);

struct pixel_input
{
	float4 position : SV_Position;
	float4 color : COLOR0;
	float2 texcoord : TEXCOORD0;
};

float4 main(pixel_input input) : SV_Target0
{
	float4 texel = sprite_texture.Sample(sprite_sampler, input.texcoord) * input.color;
	// the probe: hard green, alpha kept, so the shape still reads and the colour says whether this ran
	return float4(texel.r * 0.2, saturate(texel.g * 2.5), texel.b * 0.2, texel.a);
}
