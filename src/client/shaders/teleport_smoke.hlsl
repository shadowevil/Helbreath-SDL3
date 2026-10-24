// TELEPORT SMOKE (HB-0348): the drawn texture is a smooth DENSITY field (its alpha) built from the teleport tiles;
// two layers of drifting value noise, anchored in WORLD space so separate field draws meet without a seam, break it
// into wisps. Bindings as light_probe_hlsl. Built twice: plain, and with -D GROUND_DEPTH, which masks the draw by
// which large object the occluder stamp says owns each pixel (HB-0355; the depth itself is decided per tile on the CPU).
Texture2D<float4> field_texture : register(t0, space2);
SamplerState field_sampler : register(s0, space2);
#ifdef GROUND_DEPTH
Texture2D<float4> occluder_texture : register(t1, space2);
SamplerState occluder_sampler : register(s1, space2);
#endif

// SLOT 1, NOT 0: SDL pushes its own fragment constants at slot 0
cbuffer smoke_params : register(b1, space3)
{
	float4 world_map; // noise cells per target px (xy), the noise cell at target (0,0) (zw)
	float4 drift;     // the two layers' drift in noise cells (each wrapped to the period)
	float4 shape;     // the noise period in cells, the second layer's scale, contrast, edge erosion
#ifdef GROUND_DEPTH
	float4 ground;        // 1 / occluder size (xy), coverage cut (z), kept where no large object stands (w)
	float4 owner_rect;    // over one object only: its art rect in target px (left, top, right, bottom)
	float4 owner_columns; // its column 0's left edge, column width, column count (0 = none), plain (1 = no noise)
	float4 owner_rows[16];  // its stamp-unit rows, four columns per vector
#endif
};

struct pixel_input
{
	float4 position : SV_Position;
	float4 color : COLOR0;
	float2 texcoord : TEXCOORD0;
};

float cell_hash(float2 cell)
{
	float3 p = frac(cell.xyx * 0.1031);
	p += dot(p, p.yzx + 33.33);
	return frac((p.x + p.y) * p.z);
}

float2 wrap_cell(float2 cell, float period)
{
	return cell - period * floor(cell / period);
}

// smoothstepped value noise that repeats every `period` cells, so a drift wrapped to the period never jumps
float value_noise(float2 position, float period)
{
	float2 cell = floor(position);
	float2 f = position - cell;
	float2 u = f * f * (3.0 - 2.0 * f);
	float a = cell_hash(wrap_cell(cell, period));
	float b = cell_hash(wrap_cell(cell + float2(1.0, 0.0), period));
	float c = cell_hash(wrap_cell(cell + float2(0.0, 1.0), period));
	float d = cell_hash(wrap_cell(cell + float2(1.0, 1.0), period));
	return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// three octaves, each twice as fine; its period doubles with it, so every octave repeats over the same span
float fbm(float2 position, float period)
{
	float sum = 0.5 * value_noise(position, period);
	sum += 0.3 * value_noise(position * 2.0 + 17.0, period * 2.0);
	sum += 0.2 * value_noise(position * 4.0 + 41.0, period * 4.0);
	return sum;
}

#ifdef GROUND_DEPTH
// THE one decision: may this draw touch this pixel? Open ground, or exactly the owner's own pixels.
bool ground_kept(float2 position)
{
	float4 occluder = occluder_texture.Sample(occluder_sampler, position * ground.xy);
	if (occluder.a < ground.z)
	{
		return ground.w > 0.0;
	}
	if (owner_columns.z <= 0.0 || any(position < owner_rect.xy) || any(position >= owner_rect.zw))
	{
		return false;
	}
	// premultiplied by coverage, decoded exactly as the walk-behind test does; the row names the owner, not a depth
	float occluder_row = (occluder.r / occluder.a) * 255.0 + (occluder.g / occluder.a);
	int last = max(int(owner_columns.z) - 1, 0);
	int column = clamp(int(floor((position.x - owner_columns.x) / owner_columns.y)), 0, last);
	// another object's pixels were drawn for that object, and sprites may have drawn on them since
	return abs(occluder_row - owner_rows[column >> 2][column & 3]) < 0.5;
}
#endif

float4 main(pixel_input input) : SV_Target0
{
#ifdef GROUND_DEPTH
	if (!ground_kept(input.position.xy))
	{
		discard;
	}
	if (owner_columns.w > 0.0)
	{
		// a plain textured draw (a mote's bloom): the sprite as SDL draws it
		return field_texture.Sample(field_sampler, input.texcoord) * input.color;
	}
#endif
	float density = field_texture.Sample(field_sampler, input.texcoord).a;
	float2 cells = input.position.xy * world_map.xy + world_map.zw;
	float period = shape.x;
	// the broad layer drifts one way; the finer one another, its lookup bent by the first (a light domain warp)
	float broad = fbm(cells + drift.xy, period);
	float fine = fbm(cells * shape.y + (broad - 0.5) * 1.5 + drift.zw, period);
	// fbm bunches around one half; stretched back to the whole range, the gaps open into clear air between wisps
	float n = smoothstep(0.28, 0.72, broad * 0.6 + fine * 0.4);
	// low noise eats the thin edge first, so the rim breaks into wisps; the body is mottled by the same noise
	float erosion = shape.w;
	float body = saturate((density - erosion * (1.0 - n)) / max(1.0 - erosion, 0.001));
	float alpha = body * lerp(1.0 - shape.z, 1.0, n);
	// denser puffs read a little brighter, thin ones a little duller
	float3 shade = input.color.rgb * lerp(0.82, 1.12, n);
	return float4(saturate(shade), input.color.a * alpha);
}
