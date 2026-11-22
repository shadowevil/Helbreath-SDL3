// SKINNED MESH (3D player models, wave 5): a posed player model drawn into one cell of the model atlas (sdl_model).
// vs_main skins each vertex by its 4 joints from the bone palette (column-major 4x4 matrices as 4 float4 columns,
// model_math::mat4; this draw's skeleton starts at palette_base), turns it by the camera (yaw, then pitch, in metres)
// and maps metres to cell px (px_per_metre, the foot anchor at the model origin). ps_main lights it with the fixed
// key over an ambient floor, hands each nearby light's share of that light to the side facing it, multiplies
// the submesh's tint over its texture (a 1x1 white when it has none), the body's mask-driven Lab recolour first, and
// writes opaque colour; a FLAT draw writes
// plain white instead, the footprint a status silhouette or stamp tints. Vertex layout: model_gpu_vertex
// (model_gpu.h, keep in step).
// SDL_GPU bindings: vertex storage buffers t[n] in space0 and uniforms b[n] in space1; fragment textures t[n] and
// samplers s[n] in space2 and uniforms b[n] in space3. A standalone pipeline, so slot 0 is ours. Built once per stage
// (-D VERTEX_STAGE / -D FRAGMENT_STAGE), so neither blob declares the other stage's resources.

#ifdef VERTEX_STAGE
#define MAX_MODEL_MORPHS 4 // model_gpu.h max_model_morphs (keep in step)
StructuredBuffer<float4> palette : register(t0, space0);
// the mesh's shape keys, vertex-major: vertex v's rest-space offset (xyz) for key k at [v * key count + k]; read only
// while view_x.w is set
StructuredBuffer<float4> morph : register(t1, space0);

cbuffer model_vertex_params : register(b0, space1)
{
	// the camera rotation's rows (model metres -> view metres); view_x.w: the mesh's key count, 0 when no key is
	// weighted (the buffer is not read)
	float4 view_x;
	float4 view_y;
	float4 view_z;
	float4 project; // px per metre, foot anchor x, foot anchor y (cell px), palette_base (joints)
	float4 cell;    // 1 / cell width, 1 / cell height, 1 / the depth range (metres), the piece's depth bias (metres)
	float4 morph_weights; // per key, in the mesh's key order (the pose correctives)
	// worn items (3D items): x = the body's joint count; y = this piece's first tail joint in the palette (relative to
	// palette_base); z = the cover zones whose vertices are dropped (bit n = zone n); w unused
	uint4 item_params;
};
#endif

#ifdef FRAGMENT_STAGE
Texture2D<float4> base_texture : register(t0, space2);
SamplerState base_sampler : register(s0, space2);
// the tangent-space normal map (glTF convention, +Y up); a 1x1 flat (128,128,255) where the submesh has none
Texture2D<float4> normal_texture : register(t1, space2);
SamplerState normal_sampler : register(s1, space2);
// the tint mask: R = skin region, G = underwear region (1 = fully recoloured); a 1x1 black where the submesh has none
Texture2D<float4> mask_texture : register(t2, space2);
SamplerState mask_sampler : register(s2, space2);

#define MAX_MODEL_LIGHTS 4 // model_gpu.h max_model_lights (keep in step)
cbuffer model_fragment_params : register(b0, space3)
{
	float4 tint; // rgb multiplied over the texture; a: 1 = a flat white footprint, 0 = lit
	// the item colour (3D items): rgb = signed offsets / 255 (add) or the target colour (luminance); w = the mode,
	// 0 none, 1 add, 2 luminance (model_gpu.h model_tint_mode)
	float4 tint_offset;
	float4 tint_curve; // x = the luminance mode's exponent (tint_recolor::luma_exponent of the texture)
	// wave 7b: the nearby lights, the strongest first: the unit direction toward each in view space (w unused), and
	// the share of the body's light it brings per channel (a unused; all zero = no light)
	float4 light_direction[MAX_MODEL_LIGHTS];
	float4 light_share[MAX_MODEL_LIGHTS];
	// the fixed rig (model_gpu.h): rig_key xyz = unit direction toward the key (view space), w = strength;
	// rig_ambient.x = the floor
	float4 rig_key;
	float4 rig_ambient;
	// the body recolour (model_gpu.h model_recolor): the Lab shift of the skin and of the underwear region; both zero =
	// the texture as painted
	float4 recolor_skin;
	float4 recolor_underwear;
};
#endif

// the fixed rig (rig_key, rig_ambient) is the 1999 bake's ONE camera-fixed key over a flat floor: Lambert, no fill,
// no specular. A nearby light's share uses the same floor and key from its own side, so a lamp where the key sits
// reads as the key (the light layer already lifts the body) and one elsewhere moves the light round the body
static const float depth_centre = 0.5; // the model origin's depth: half the range in front of it, half behind
static const uint influences = 4;
static const float flat_threshold = 0.5; // tint.a is 0 or 1
static const float hidden_clip = 2.0;    // a clip position outside the volume on every axis (w = 1)
static const float tint_add_mode = 0.5;  // tint_offset.w: above it add, above tint_luminance_mode luminance
static const float tint_luminance_mode = 1.5;
static const float3 luma_weights = float3(0.3, 0.59, 0.11); // tint_recolor.cpp: the W3C "color" blend's
static const float min_span = 1.0e-6;
static const float min_tangent_length = 1.0e-4; // a tangent shorter than this (after removing N) has no frame

struct vertex_input
{
	[[vk::location(0)]] float3 position : TEXCOORD0;
	[[vk::location(1)]] float3 normal : TEXCOORD1;
	[[vk::location(2)]] float2 uv : TEXCOORD2;
	[[vk::location(3)]] uint4 joints : TEXCOORD3;
	[[vk::location(4)]] float4 weights : TEXCOORD4;
	[[vk::location(5)]] uint cover_zone : TEXCOORD5; // the body zone: dropped while its bit is in item_params.z
	[[vk::location(6)]] float4 tangent : TEXCOORD6;  // glTF TANGENT: xyz + handedness w, for the normal map
};

struct vertex_output
{
	float4 position : SV_Position;
	[[vk::location(0)]] float3 normal : TEXCOORD0;
	[[vk::location(1)]] float2 uv : TEXCOORD1;
	[[vk::location(2)]] float4 tangent : TEXCOORD2;
};

#ifdef VERTEX_STAGE
// joint j's palette matrix applied to (v, w): w = 1 a point, w = 0 a direction
float3 apply_joint(uint joint, float3 v, float w)
{
	// a joint past the body's is one of this piece's tail joints: they sit in the palette after the body's
	const uint slot = joint < item_params.x ? joint : item_params.y + (joint - item_params.x);
	const uint first = (uint(project.w) + slot) * 4;
	return palette[first].xyz * v.x + palette[first + 1].xyz * v.y + palette[first + 2].xyz * v.z
	       + palette[first + 3].xyz * w;
}

vertex_output vs_main(vertex_input input, uint vertex_id : SV_VertexID)
{
	// the weighted shape keys move the rest position before skinning (normals stay); uniform branches, so a draw
	// weighting none never reads the buffer and a key at 0 is skipped
	float3 position = input.position;
	if (view_x.w != 0.0)
	{
		const uint keys = uint(view_x.w);
		const uint first = vertex_id * keys;
		[unroll]
		for (uint key = 0; key < MAX_MODEL_MORPHS; ++key)
		{
			if (key < keys && morph_weights[key] != 0.0)
			{
				position += morph[first + key].xyz * morph_weights[key];
			}
		}
	}
	float3 skinned = float3(0.0, 0.0, 0.0);
	float3 normal = float3(0.0, 0.0, 0.0);
	float3 tangent = float3(0.0, 0.0, 0.0);
	for (uint slot = 0; slot < influences; ++slot)
	{
		const float weight = input.weights[slot];
		skinned += apply_joint(input.joints[slot], position, 1.0) * weight;
		normal += apply_joint(input.joints[slot], input.normal, 0.0) * weight;
		tangent += apply_joint(input.joints[slot], input.tangent.xyz, 0.0) * weight;
	}
	const float3 view = float3(dot(view_x.xyz, skinned), dot(view_y.xyz, skinned), dot(view_z.xyz, skinned));
	const float px_x = project.y + view.x * project.x;
	const float px_y = project.z - view.y * project.x;
	vertex_output output;
	// a vertex of a covered zone leaves the clip volume (z past the far plane, x and y outside), so its triangle drops;
	// zones are per face, so a triangle's vertices agree and none is left stretched
	if (((item_params.z >> input.cover_zone) & 1u) != 0u)
	{
		output.position = float4(hidden_clip, hidden_clip, hidden_clip, 1.0);
		output.normal = float3(0.0, 0.0, 1.0);
		output.uv = input.uv;
		output.tangent = float4(1.0, 0.0, 0.0, 1.0);
		return output;
	}
	// cell px to NDC (+y up), the nearer the smaller the depth
	// the bias pulls a garment's depth toward the camera (never its outline), so cloth wins its hems against skin
	output.position = float4(px_x * cell.x * 2.0 - 1.0, 1.0 - px_y * cell.y * 2.0,
	                         depth_centre - (view.z + cell.w) * cell.z, 1.0);
	output.normal = float3(dot(view_x.xyz, normal), dot(view_y.xyz, normal), dot(view_z.xyz, normal));
	output.uv = input.uv;
	output.tangent = float4(dot(view_x.xyz, tangent), dot(view_y.xyz, tangent), dot(view_z.xyz, tangent), input.tangent.w);
	return output;
}

#endif

#ifdef FRAGMENT_STAGE
float luminance_of(float3 c)
{
	return dot(c, luma_weights);
}

// tint_recolor.cpp with_luminance: SetLum then ClipColor (model_gpu.h model_tint_math::with_luminance mirrors it; the
// gamut tests use the unclipped colour's extremes, as the CPU does)
float3 with_luminance(float3 c, float target)
{
	float3 result = c + (target - luminance_of(c));
	const float lum = luminance_of(result);
	const float low = min(result.r, min(result.g, result.b));
	const float high = max(result.r, max(result.g, result.b));
	if (low < 0.0)
	{
		result = lum + (result - lum) * lum / max(lum - low, min_span);
	}
	if (high > 1.0)
	{
		result = lum + (result - lum) * (1.0 - lum) / max(high - lum, min_span);
	}
	return result;
}

// the item colour over a texel before lighting: add = the 1999 signed offsets, luminance = tint_recolor::recolor_pixel
// at full strength (model_gpu.h model_tint_math::apply mirrors it)
float3 apply_item_tint(float3 texel)
{
	if (tint_offset.w > tint_luminance_mode)
	{
		return saturate(with_luminance(tint_offset.rgb, pow(luminance_of(texel), tint_curve.x)));
	}
	if (tint_offset.w > tint_add_mode)
	{
		return saturate(texel + tint_offset.rgb);
	}
	return texel;
}

// CIE Lab of an sRGB colour (D65), as model_lab.h (the texture tool's RGB2Lab convention; keep in step)
static const float3x3 rgb_to_xyz = float3x3(0.412453, 0.357580, 0.180423, 0.212671, 0.715160, 0.072169, 0.019334,
                                            0.119193, 0.950227);
static const float3x3 xyz_to_rgb = float3x3(3.240479, -1.537150, -0.498535, -0.969256, 1.875991, 0.041556, 0.055648,
                                            -0.204043, 1.057311);
static const float3 white_point = float3(0.950456, 1.0, 1.088754);
static const float srgb_toe = 0.04045;
static const float srgb_toe_slope = 12.92;
static const float srgb_offset = 0.055;
static const float srgb_gamma = 2.4;
static const float linear_toe = 0.0031308;
static const float lab_epsilon = 0.008856;
static const float lab_linear_slope = 7.787;
static const float lab_linear_offset = 16.0 / 116.0;
static const float lab_lightness_scale = 116.0;
static const float lab_lightness_offset = 16.0;
static const float lab_a_scale = 500.0;
static const float lab_b_scale = 200.0;
static const float lab_lightness_max = 100.0;

float3 linear_of(float3 encoded)
{
	const float3 curved = pow((max(encoded, 0.0) + srgb_offset) / (1.0 + srgb_offset), srgb_gamma);
	return lerp(curved, encoded / srgb_toe_slope, step(encoded, srgb_toe));
}

float3 encoded_of(float3 lin)
{
	const float3 curved = (1.0 + srgb_offset) * pow(max(lin, 0.0), 1.0 / srgb_gamma) - srgb_offset;
	return lerp(curved, lin * srgb_toe_slope, step(lin, linear_toe));
}

float3 lab_curve(float3 t)
{
	return lerp(pow(max(t, 0.0), 1.0 / 3.0), lab_linear_slope * t + lab_linear_offset, step(t, lab_epsilon));
}

float3 lab_curve_inverse(float3 f)
{
	const float3 cubed = f * f * f;
	return lerp(cubed, (f - lab_linear_offset) / lab_linear_slope, step(cubed, lab_epsilon));
}

float3 rgb_to_lab(float3 encoded)
{
	const float3 f = lab_curve(mul(rgb_to_xyz, linear_of(encoded)) / white_point);
	return float3(lab_lightness_scale * f.y - lab_lightness_offset, lab_a_scale * (f.x - f.y), lab_b_scale * (f.y - f.z));
}

float3 lab_to_rgb(float3 lab)
{
	const float fy = (lab.x + lab_lightness_offset) / lab_lightness_scale;
	const float3 xyz = white_point * lab_curve_inverse(float3(fy + lab.y / lab_a_scale, fy, fy - lab.z / lab_b_scale));
	return saturate(encoded_of(mul(xyz_to_rgb, xyz)));
}

// the painted texel with each mask region's Lab shift laid on at the mask's strength, so shading survives
// (model_gpu.h model_recolor_math::apply mirrors it); no shift is the texel untouched
float3 apply_body_recolor(float3 texel, float2 mask)
{
	if (all(recolor_skin.xyz == 0.0) && all(recolor_underwear.xyz == 0.0))
	{
		return texel;
	}
	float3 lab = rgb_to_lab(texel) + mask.x * recolor_skin.xyz + mask.y * recolor_underwear.xyz;
	lab.x = clamp(lab.x, 0.0, lab_lightness_max);
	return lab_to_rgb(lab);
}

float4 ps_main(vertex_output input, bool front_face : SV_IsFrontFace) : SV_Target0
{
	if (tint.a > flat_threshold)
	{
		return float4(1.0, 1.0, 1.0, 1.0);
	}
	// a double-sided piece shows its back faces: those are lit from the side the viewer sees
	// the normal map bends the vertex normal in its tangent frame: N, T made orthogonal to N, B = cross(N, T) * w
	// (w = the glTF TANGENT handedness, skinned with the vertex). A flat texel (the stand-in) leaves N as it is, and a
	// tangent along N (a mesh exported without tangents) has no frame, so N stays
	const float3 nv = normalize(input.normal);
	const float3 t_raw = input.tangent.xyz - nv * dot(nv, input.tangent.xyz);
	const float t_length = length(t_raw);
	// sampled outside the branch: uniform flow
	const float3 m = normal_texture.Sample(normal_sampler, input.uv).xyz * 2.0 - 1.0;
	float3 mapped = nv;
	if (t_length > min_tangent_length)
	{
		const float3 tv = t_raw / t_length;
		const float3 bv = cross(nv, tv) * input.tangent.w;
		mapped = normalize(tv * m.x + bv * m.y + nv * m.z);
	}
	const float3 n = front_face ? mapped : -mapped;
	const float fixed_light = rig_ambient.x + rig_key.w * saturate(dot(n, rig_key.xyz));
	// each nearby light takes its share of the body's light off the fixed rig and shines it from its own side; the
	// composite's light layer still sets the overall level, so a share moves light across the body, never adds it
	float3 kept = float3(1.0, 1.0, 1.0);
	float3 pointed = float3(0.0, 0.0, 0.0);
	[unroll]
	for (uint index = 0; index < MAX_MODEL_LIGHTS; ++index)
	{
		const float3 share = light_share[index].rgb;
		kept -= share;
		pointed += share * (rig_ambient.x + rig_key.w * saturate(dot(n, light_direction[index].xyz)));
	}
	const float3 light = fixed_light * saturate(kept) + pointed;
	const float2 mask = mask_texture.Sample(mask_sampler, input.uv).rg;
	const float3 painted = apply_body_recolor(base_texture.Sample(base_sampler, input.uv).rgb, mask);
	const float3 albedo = apply_item_tint(painted) * tint.rgb;
	return float4(saturate(albedo * light), 1.0); // opaque, so straight and premultiplied alpha agree
}
#endif
