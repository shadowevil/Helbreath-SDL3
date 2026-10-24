// WALK-BEHIND COLUMN STAMP (HB-0341): a large object's WHOLE silhouette stamped with one row per tile column, the
// column picked by the pixel's x - the art is never cut. Writes the depth-stamp encoding. Bindings as light_probe_hlsl.
Texture2D<float4> silhouette_texture : register(t0, space2);
SamplerState silhouette_sampler : register(s0, space2);

// SLOT 1, NOT 0: SDL pushes its own fragment constants at slot 0
cbuffer column_params : register(b1, space3)
{
	float origin_x;     // target px of column 0's left edge
	float column_width; // target px per column
	float column_count; // valid entries in rows
	float row_step;     // 1 / 255: one whole row in the red channel
	float4 rows[16];    // stamp-unit rows, four columns per vector
};

struct pixel_input
{
	float4 position : SV_Position;
	float4 color : COLOR0;
	float2 texcoord : TEXCOORD0;
};

float4 main(pixel_input input) : SV_Target0
{
	float4 texel = silhouette_texture.Sample(silhouette_sampler, input.texcoord) * input.color;
	int last = max(int(column_count) - 1, 0);
	int column = clamp(int(floor((input.position.x - origin_x) / column_width)), 0, last);
	float row = rows[column >> 2][column & 3];
	float whole = floor(row);
	// red the whole row, green the fraction, alpha the coverage: alpha-over premultiplies, as the tinted stamp does.
	// Blue is the tint's: art that keeps grass roots off (HB-0742).
	return float4(whole * row_step, row - whole, input.color.b, texel.a);
}
