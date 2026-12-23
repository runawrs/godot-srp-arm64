#[compute]
#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）
#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(set = 0, binding = 0) uniform sampler2D input_gi;
layout(set = 0, binding = 1) uniform sampler2D linear_depth;
layout(set = 0, binding = 2) uniform sampler2D material_normal;
layout(set = 0, binding = 3) uniform sampler2D material_orm;
layout(set = 0, binding = 4) uniform sampler2D bootstrap_info;
layout(rgba16f, set = 0, binding = 5) uniform restrict writeonly image2D output_gi;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	int radius;
	float strength;
	float depth_sigma;
	float normal_power;
	float roughness_response;
	uint enabled;
	uint pad;
} params;

// [中文说明] 小范围边缘感知预滤波发生在第一层时域之前。
vec3 normal_at(ivec2 pixel) {
	return normalize(texelFetch(material_normal, pixel, 0).xyz * 2.0 - 1.0);
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) {
		return;
	}
	vec4 center = texelFetch(input_gi, pixel, 0);
	float bootstrap_mask = clamp(texelFetch(bootstrap_info, pixel, 0).a, 0.0, 1.0);
	if (params.enabled == 0u || params.radius <= 0 || params.strength <= 0.0001) {
		imageStore(output_gi, pixel, center);
		return;
	}
	float center_depth = texelFetch(linear_depth, pixel, 0).r;
	if (center_depth >= 65000.0) {
		imageStore(output_gi, pixel, vec4(0.0));
		return;
	}
	vec3 center_normal = normal_at(pixel);
	float center_roughness = texelFetch(material_orm, pixel, 0).g;
	vec4 sum = vec4(0.0);
	float weight_sum = 0.0;
	int radius = bootstrap_mask > 0.5 ? 1 : clamp(params.radius, 1, 3);
	for (int y = -3; y <= 3; y++) {
		for (int x = -3; x <= 3; x++) {
			if (abs(x) > radius || abs(y) > radius) {
				continue;
			}
			ivec2 sample_pixel = pixel + ivec2(x, y);
			if (any(lessThan(sample_pixel, ivec2(0))) || any(greaterThanEqual(sample_pixel, params.screen_size))) {
				continue;
			}
			float sample_depth = texelFetch(linear_depth, sample_pixel, 0).r;
			vec3 sample_normal = normal_at(sample_pixel);
			float sample_roughness = texelFetch(material_orm, sample_pixel, 0).g;
			float relative_depth = abs(sample_depth - center_depth) / max(max(sample_depth, center_depth), 0.001);
			float spatial = exp(-float(x * x + y * y) / max(float(radius * radius), 1.0));
			float depth_weight = exp(-relative_depth / max(params.depth_sigma, 0.00001));
			float normal_weight = pow(max(dot(center_normal, sample_normal), 0.0), max(params.normal_power, 1.0));
			float roughness_weight = exp(-abs(sample_roughness - center_roughness) * max(params.roughness_response, 0.0));
			float weight = spatial * depth_weight * normal_weight * roughness_weight;
			sum += texelFetch(input_gi, sample_pixel, 0) * weight;
			weight_sum += weight;
		}
	}
	vec4 filtered = weight_sum > 0.0001 ? sum / weight_sum : center;
	float effective_strength = clamp(params.strength, 0.0, 1.0) * mix(1.0, 0.15, bootstrap_mask);
	imageStore(output_gi, pixel, mix(center, filtered, effective_strength));
}
