// MODEL STRAIGHTEN (3D player models): one row of atlas cells, multisampled and resolved over a transparent clear,
// holds PREMULTIPLIED colour on its anti-aliased rim. Every reader of the page (the composite, the depth stamp, the
// player mask, a cell drawn in the sprite pass) draws it as an ordinary straight-alpha sprite, so this pass writes the
// row into its page straight: colour divided by coverage, and an empty texel beside a covered one takes that
// neighbour's colour at zero alpha, so a LINEAR read across the silhouette never darkens toward black.
// SDL_GPU bindings: fragment textures t[n] and samplers s[n] in space2, uniforms b[n] in space3; the vertex stage
// binds nothing. Built once per stage (-D VERTEX_STAGE / -D FRAGMENT_STAGE).

struct vertex_output
{
	float4 position : SV_Position;
};

#ifdef VERTEX_STAGE
// one triangle over the whole viewport (the row): corners (-1, 1), (3, 1), (-1, -3), either y convention
vertex_output vs_main(uint id : SV_VertexID)
{
	float2 corner = float2((id << 1) & 2, id & 2);
	vertex_output output;
	output.position = float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
	return output;
}
#endif

#ifdef FRAGMENT_STAGE
Texture2D<float4> resolved_texture : register(t0, space2);
SamplerState resolved_sampler : register(s0, space2);

cbuffer straighten_params : register(b0, space3)
{
	float4 row; // the row's place on the page (x, y), its width and the cell side (= its height), page px
};

static const int neighbour_count = 4;
static const int2 neighbours[neighbour_count] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};

// one texel, read at its centre (exact under any filter), clamped to its cell so no colour crosses into the next
// (SampleLevel, not Load: the stage binds a texture-sampler pair, as every SDL_GPU fragment sampler is)
float4 resolved_at(int2 texel, int2 first, int2 last)
{
	float width = 0.0;
	float height = 0.0;
	resolved_texture.GetDimensions(width, height);
	float2 centre = float2(clamp(texel, first, last)) + 0.5;
	return resolved_texture.SampleLevel(resolved_sampler, centre / float2(width, height), 0.0);
}

float4 ps_main(vertex_output input) : SV_Target0
{
	int2 texel = int2(input.position.xy - row.xy);
	int side = int(row.w);
	int2 first = int2((texel.x / side) * side, 0);
	int2 last = first + int2(side - 1, side - 1);
	float4 colour = resolved_at(texel, first, last);
	if (colour.a > 0.0)
	{
		return float4(colour.rgb / colour.a, colour.a);
	}
	// empty: the most covered neighbour's straight colour, still transparent
	float4 best = float4(0.0, 0.0, 0.0, 0.0);
	for (int index = 0; index < neighbour_count; ++index)
	{
		float4 beside = resolved_at(texel + neighbours[index], first, last);
		if (beside.a > best.a)
		{
			best = beside;
		}
	}
	return best.a > 0.0 ? float4(best.rgb / best.a, 0.0) : float4(0.0, 0.0, 0.0, 0.0);
}
#endif
