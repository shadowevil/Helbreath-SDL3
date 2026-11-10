// SKINNED MESH (3D player models, wave 5): a posed player model drawn into one cell of the model atlas (sdl_model).
// vs_main skins each vertex by its 4 joints from the bone palette (column-major 4x4 matrices as 4 float4 columns,
// model_math::mat4; this draw's skeleton starts at palette_base), turns it by the camera (yaw, then pitch, in metres)
// and maps metres to cell px (px_per_metre, the foot anchor at the model origin). ps_main lights it with a fixed key
// and fill over an ambient floor, multiplies the submesh's tint over its texture (a 1x1 white when it has none) and
// writes opaque colour; a FLAT draw writes plain white instead, the footprint a status silhouette or stamp tints. Vertex layout: model_gpu_vertex (model_gpu.h, keep in step).
// SDL_GPU bindings: vertex storage buffers t[n] in space0 and uniforms b[n] in space1; fragment textures t[n] and
// samplers s[n] in space2 and uniforms b[n] in space3. A standalone pipeline, so slot 0 is ours. Built once per stage
// (-D VERTEX_STAGE / -D FRAGMENT_STAGE), so neither blob declares the other stage's resources.

#ifdef VERTEX_STAGE
StructuredBuffer<float4> palette : register(t0, space0);

cbuffer model_vertex_params : register(b0, space1)
{
	float4 view_x;  // the camera rotation's rows (model metres -> view metres); w unused
	float4 view_y;
	float4 view_z;
	float4 project; // px per metre, foot anchor x, foot anchor y (cell px), palette_base (joints)
	float4 cell;    // 1 / cell width, 1 / cell height, 1 / the depth range (metres), the piece's depth bias (metres)
};
#endif

#ifdef FRAGMENT_STAGE
Texture2D<float4> base_texture : register(t0, space2);
SamplerState base_sampler : register(s0, space2);

cbuffer model_fragment_params : register(b0, space3)
{
	float4 tint; // rgb multiplied over the texture; a: 1 = a flat white footprint, 0 = lit
};
#endif

// the fixed lights, in view space (x right, y up, z toward the viewer): a key from above left and in front, a softer
// fill from the right, and the ambient floor every surface keeps
static const float3 key_direction = float3(-0.45, 0.65, 0.6);
static const float3 fill_direction = float3(0.7, 0.1, 0.45);
static const float key_strength = 0.7;
static const float fill_strength = 0.25;
static const float ambient_strength = 0.35;
static const float depth_centre = 0.5; // the model origin's depth: half the range in front of it, half behind
static const uint influences = 4;
static const float flat_threshold = 0.5; // tint.a is 0 or 1

struct vertex_input
{
	[[vk::location(0)]] float3 position : TEXCOORD0;
	[[vk::location(1)]] float3 normal : TEXCOORD1;
	[[vk::location(2)]] float2 uv : TEXCOORD2;
	[[vk::location(3)]] uint4 joints : TEXCOORD3;
	[[vk::location(4)]] float4 weights : TEXCOORD4;
};

struct vertex_output
{
	float4 position : SV_Position;
	[[vk::location(0)]] float3 normal : TEXCOORD0;
	[[vk::location(1)]] float2 uv : TEXCOORD1;
};

#ifdef VERTEX_STAGE
// joint j's palette matrix applied to (v, w): w = 1 a point, w = 0 a direction
float3 apply_joint(uint joint, float3 v, float w)
{
	const uint first = (uint(project.w) + joint) * 4;
	return palette[first].xyz * v.x + palette[first + 1].xyz * v.y + palette[first + 2].xyz * v.z
	       + palette[first + 3].xyz * w;
}

vertex_output vs_main(vertex_input input)
{
	float3 skinned = float3(0.0, 0.0, 0.0);
	float3 normal = float3(0.0, 0.0, 0.0);
	for (uint slot = 0; slot < influences; ++slot)
	{
		const float weight = input.weights[slot];
		skinned += apply_joint(input.joints[slot], input.position, 1.0) * weight;
		normal += apply_joint(input.joints[slot], input.normal, 0.0) * weight;
	}
	const float3 view = float3(dot(view_x.xyz, skinned), dot(view_y.xyz, skinned), dot(view_z.xyz, skinned));
	const float px_x = project.y + view.x * project.x;
	const float px_y = project.z - view.y * project.x;
	vertex_output output;
	// cell px to NDC (+y up), the nearer the smaller the depth
	// the bias pulls a garment's depth toward the camera (never its outline), so cloth wins its hems against skin
	output.position = float4(px_x * cell.x * 2.0 - 1.0, 1.0 - px_y * cell.y * 2.0,
	                         depth_centre - (view.z + cell.w) * cell.z, 1.0);
	output.normal = float3(dot(view_x.xyz, normal), dot(view_y.xyz, normal), dot(view_z.xyz, normal));
	output.uv = input.uv;
	return output;
}

#endif

#ifdef FRAGMENT_STAGE
float4 ps_main(vertex_output input) : SV_Target0
{
	if (tint.a > flat_threshold)
	{
		return float4(1.0, 1.0, 1.0, 1.0);
	}
	const float3 n = normalize(input.normal);
	const float light = ambient_strength + key_strength * saturate(dot(n, normalize(key_direction)))
	                    + fill_strength * saturate(dot(n, normalize(fill_direction)));
	const float3 albedo = base_texture.Sample(base_sampler, input.uv).rgb * tint.rgb;
	return float4(saturate(albedo * light), 1.0); // opaque, so straight and premultiplied alpha agree
}
#endif
