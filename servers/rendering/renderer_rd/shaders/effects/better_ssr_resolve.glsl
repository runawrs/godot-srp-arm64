#[compute]

#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source_depth;
layout(set = 0, binding = 1) uniform sampler2D source_normal_roughness;
layout(set = 0, binding = 2) uniform sampler2D source_depth_half;
layout(set = 0, binding = 3) uniform sampler2D source_normal_roughness_half;
layout(set = 0, binding = 4) uniform sampler2D source_color;
layout(rgba16f, set = 0, binding = 5) uniform restrict writeonly image2D output_color;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	ivec2 pad;
}
params;

const vec3 REC709_LUMA = vec3(0.2126, 0.7152, 0.0722);

vec4 sanitize_reflection(vec4 color) {
	if (any(isnan(color)) || any(isinf(color))) {
		return vec4(0.0);
	}
	color.rgb = clamp(color.rgb, vec3(0.0), vec3(60000.0));
	color.a = clamp(color.a, 0.0, 1.0);
	if (color.a <= 0.000001) {
		return vec4(0.0);
	}
	return color;
}

vec4 safe_inverse_tonemap(vec4 color) {
	color = sanitize_reflection(color);
	if (color.a <= 0.000001) {
		return vec4(0.0);
	}

	// The roughness pyramid stores tone-mapped reflection color premultiplied
	// by confidence. Invert the tone map in unpremultiplied space, then restore
	// premultiplication. Inverting the premultiplied value directly causes
	// low-confidence bright samples to produce dark cores or unstable energy.
	vec3 mapped_color = color.rgb / color.a;
	float mapped_luminance = clamp(dot(mapped_color, REC709_LUMA), 0.0, 0.995);
	vec3 reflection = mapped_color / max(1.0 - mapped_luminance, 0.005);
	color.rgb = reflection * color.a;
	return sanitize_reflection(color);
}

void get_sample(float depth, vec3 normal, float roughness, ivec2 pixel_pos, out vec4 color, out float weight) {
	ivec2 half_size = max(params.screen_size / 2, ivec2(1));
	pixel_pos = clamp(pixel_pos, ivec2(0), half_size - ivec2(1));

	float sample_depth = texelFetch(source_depth_half, pixel_pos, 0).x;
	vec4 sample_normal_roughness = texelFetch(source_normal_roughness_half, pixel_pos, 0);
	vec3 sample_normal = normalize(sample_normal_roughness.xyz * 2.0 - 1.0);
	float sample_roughness = sample_normal_roughness.w;
	if (sample_roughness > 0.5) {
		sample_roughness = 1.0 - sample_roughness;
	}
	sample_roughness /= (127.0 / 255.0);

	vec2 uv = (vec2(pixel_pos) + 0.5) / vec2(half_size);
	color = safe_inverse_tonemap(textureLod(source_color, uv, 0.0));

	const float DEPTH_FACTOR = 2048.0;
	const float NORMAL_FACTOR = 32.0;
	const float ROUGHNESS_FACTOR = 16.0;

	float depth_diff = abs(depth - sample_depth);
	float weight_depth = exp(-depth_diff * DEPTH_FACTOR);
	float normal_diff = clamp(1.0 - dot(normal, sample_normal), 0.0, 1.0);
	float weight_normal = exp(-normal_diff * NORMAL_FACTOR);
	float roughness_diff = abs(roughness - sample_roughness);
	float weight_roughness = exp(-roughness_diff * ROUGHNESS_FACTOR);
	weight = weight_depth * weight_normal * weight_roughness;

	if (isnan(weight) || isinf(weight)) {
		weight = 0.0;
	}
}

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}

	float depth = texelFetch(source_depth, pixel_pos, 0).x;
	vec4 normal_roughness = texelFetch(source_normal_roughness, pixel_pos, 0);
	vec3 normal = normalize(normal_roughness.xyz * 2.0 - 1.0);
	float roughness = normal_roughness.w;
	if (roughness > 0.5) {
		roughness = 1.0 - roughness;
	}
	roughness /= (127.0 / 255.0);

	vec2 half_tex_coord = (vec2(pixel_pos) + 0.5) * 0.5;
	vec2 bilinear_weights = fract(half_tex_coord);

	vec4 color0, color1, color2, color3;
	float weight0, weight1, weight2, weight3;
	ivec2 base_pixel = (pixel_pos - ivec2(1)) / 2;

	get_sample(depth, normal, roughness, base_pixel + ivec2(0, 0), color0, weight0);
	get_sample(depth, normal, roughness, base_pixel + ivec2(1, 0), color1, weight1);
	get_sample(depth, normal, roughness, base_pixel + ivec2(0, 1), color2, weight2);
	get_sample(depth, normal, roughness, base_pixel + ivec2(1, 1), color3, weight3);

	weight0 *= bilinear_weights.x * bilinear_weights.y;
	weight1 *= (1.0 - bilinear_weights.x) * bilinear_weights.y;
	weight2 *= bilinear_weights.x * (1.0 - bilinear_weights.y);
	weight3 *= (1.0 - bilinear_weights.x) * (1.0 - bilinear_weights.y);

	vec4 result_color = color0 * weight0 + color1 * weight1 + color2 * weight2 + color3 * weight3;
	float result_weight = weight0 + weight1 + weight2 + weight3;
	if (result_weight > 0.000001) {
		result_color /= result_weight;
	} else {
		result_color = vec4(0.0);
	}

	imageStore(output_color, pixel_pos, sanitize_reflection(result_color));
}
