#[compute]

#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D temporal_reflection;
layout(set = 0, binding = 1) uniform sampler2D source_depth;
layout(set = 0, binding = 2) uniform sampler2D source_normal_roughness;
layout(set = 0, binding = 3, std140) uniform SceneData {
	mat4 projection[2];
	mat4 inv_projection[2];
	mat4 reprojection[2];
	mat4 previous_inv_projection[2];
	mat3 normal_reprojection[2];
	vec4 eye_offset[2];
}
scene_data;
layout(rgba16f, set = 0, binding = 4) uniform restrict writeonly image2D output_reflection;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	float blur_radius;
	int blur_samples;
	float blur_power;
	float roughness_fade_start;
	float roughness_cutoff;
	float fallback_fade;
	float intensity;
	float blend_factor;
	uint view_index;
	uint pad0;
}
params;

const vec3 REC709_LUMA = vec3(0.2126, 0.7152, 0.0722);

bool invalid_float(float value) {
	return isnan(value) || isinf(value);
}

vec4 decode_sample(vec4 value) {
	if (any(isnan(value)) || any(isinf(value))) {
		return vec4(0.0);
	}
	float alpha = clamp(value.a, 0.0, 1.0);
	if (alpha <= 0.000001) {
		return vec4(0.0);
	}
	vec3 color = max(value.rgb / alpha, vec3(0.0));
	float luma = dot(color, REC709_LUMA);
	if (luma > 0.995) {
		color *= 0.995 / max(luma, 0.000001);
	}
	return vec4(color, alpha);
}

vec4 encode_sample(vec3 color, float alpha) {
	if (any(isnan(color)) || any(isinf(color)) || invalid_float(alpha)) {
		return vec4(0.0);
	}
	alpha = clamp(alpha, 0.0, 1.0);
	if (alpha <= 0.000001) {
		return vec4(0.0);
	}
	color = max(color, vec3(0.0));
	float luma = dot(color, REC709_LUMA);
	if (luma > 0.995) {
		color *= 0.995 / max(luma, 0.000001);
	}
	return vec4(color * alpha, alpha);
}

vec4 decode_normal_roughness(vec2 uv) {
	vec4 packed = textureLod(source_normal_roughness, uv, 0.0);
	float roughness = packed.w;
	if (roughness > 0.5) {
		roughness = 1.0 - roughness;
	}
	roughness /= (127.0 / 255.0);
	vec3 normal = packed.xyz * 2.0 - 1.0;
	float length_sq = dot(normal, normal);
	normal = length_sq > 0.000001 ? normal * inversesqrt(length_sq) : vec3(0.0, 0.0, 1.0);
	return vec4(normal, clamp(roughness, 0.0, 1.0));
}

float view_depth(vec2 uv) {
	float raw_depth = textureLod(source_depth, uv, 0.0).r;
	if (raw_depth <= 0.000001) {
		return 65504.0;
	}
	vec4 view = scene_data.inv_projection[params.view_index] * vec4(uv * 2.0 - 1.0, raw_depth, 1.0);
	if (abs(view.w) <= 0.000001) {
		return 65504.0;
	}
	return max(0.0, -view.z / view.w);
}

float hash12(vec2 p) {
	vec3 p3 = fract(vec3(p.xyx) * 0.1031);
	p3 += dot(p3, p3.yzx + 33.33);
	return fract((p3.x + p3.y) * p3.z);
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) {
		return;
	}

	vec2 uv = (vec2(pixel) + 0.5) / vec2(params.screen_size);
	vec4 center_nr = decode_normal_roughness(uv);
	float cutoff = max(params.roughness_cutoff, 0.001);
	if (center_nr.w >= cutoff) {
		imageStore(output_reflection, pixel, vec4(0.0));
		return;
	}

	vec4 center = decode_sample(texelFetch(temporal_reflection, pixel, 0));
	float center_depth = view_depth(uv);
	if (center_depth >= 65000.0) {
		imageStore(output_reflection, pixel, vec4(0.0));
		return;
	}

	float normalized_roughness = clamp(center_nr.w / cutoff, 0.0, 1.0);
	float radius = pow(normalized_roughness, max(params.blur_power, 0.01)) * max(params.blur_radius, 0.0);
	int sample_count = clamp(params.blur_samples, 4, 64);
	vec2 texel = 1.0 / vec2(params.screen_size);
	vec2 half_texel = texel * 0.5;
	float random_angle = hash12(vec2(pixel)) * 6.28318530718;
	const float golden_angle = 2.39996322973;

	float support_sum = 1.0;
	float coverage_sum = center.a;
	float color_weight = center.a;
	vec3 color_sum = center.rgb * center.a;

	if (radius >= 0.5) {
		for (int i = 0; i < 64; i++) {
			if (i >= sample_count) {
				break;
			}
			float sequence = (float(i) + 0.5) / float(sample_count);
			float disk_radius = sqrt(sequence);
			float angle = random_angle + float(i) * golden_angle;
			vec2 disk = vec2(cos(angle), sin(angle)) * disk_radius;
			vec2 sample_uv = clamp(uv + disk * radius * texel, half_texel, 1.0 - half_texel);

			float sample_depth = view_depth(sample_uv);
			if (sample_depth >= 65000.0) {
				continue;
			}
			vec4 sample_nr = decode_normal_roughness(sample_uv);
			float relative_depth_delta = abs(sample_depth - center_depth) / max(max(sample_depth, center_depth), 0.001);
			float depth_tolerance = mix(0.003, 0.025, normalized_roughness);
			float depth_weight = exp(-relative_depth_delta / depth_tolerance);
			float normal_match = max(dot(center_nr.xyz, sample_nr.xyz), 0.0);
			float normal_weight = pow(normal_match, mix(96.0, 18.0, normalized_roughness));
			float roughness_weight = exp(-abs(sample_nr.w - center_nr.w) / 0.12);
			float kernel_weight = exp(-disk_radius * disk_radius * 1.75);
			float support_weight = kernel_weight * depth_weight * normal_weight * roughness_weight;
			if (invalid_float(support_weight) || support_weight <= 0.00001) {
				continue;
			}

			vec4 sample_value = decode_sample(textureLod(temporal_reflection, sample_uv, 0.0));
			support_sum += support_weight;
			coverage_sum += sample_value.a * support_weight;
			float radiance_weight = sample_value.a * support_weight;
			color_sum += sample_value.rgb * radiance_weight;
			color_weight += radiance_weight;
		}
	}

	float blurred_coverage = coverage_sum / max(support_sum, 0.0001);
	blurred_coverage *= mix(1.0, 2.25, normalized_roughness);
	blurred_coverage = clamp(max(center.a, blurred_coverage), 0.0, 1.0);
	vec3 blurred_color = color_weight > 0.0001 ? color_sum / color_weight : center.rgb;

	float coverage_visibility = smoothstep(0.0, max(params.fallback_fade, 0.001), blurred_coverage);
	float fade_start = min(params.roughness_fade_start, cutoff - 0.001);
	float roughness_visibility = 1.0 - smoothstep(fade_start, cutoff, center_nr.w);
	float final_strength = max(params.intensity, 0.0) * clamp(params.blend_factor, 0.0, 1.0);
	float final_alpha = clamp(coverage_visibility * roughness_visibility * final_strength, 0.0, 0.95);
	imageStore(output_reflection, pixel, encode_sample(blurred_color, final_alpha));
}
