#[compute]

#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D input_shadow;
layout(set = 0, binding = 1) uniform sampler2D source_depth;
layout(set = 0, binding = 2) uniform sampler2D source_normal_roughness;
layout(r16f, set = 0, binding = 3) uniform restrict writeonly image2D output_shadow;
layout(set = 0, binding = 4, std140) uniform SceneData {
	mat4 projection;
	mat4 inv_projection;
} scene_data;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	int radius;
	float depth_sigma;
	float normal_power;
	float pad0;
	float pad1;
	float pad2;
} params;

float view_z(ivec2 pixel) {
	float depth = texelFetch(source_depth, pixel, 0).r;
	vec4 pos = scene_data.inv_projection * vec4(0.0, 0.0, depth, 1.0);
	return pos.z / pos.w;
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) {
		return;
	}

	float center_shadow = texelFetch(input_shadow, pixel, 0).r;
	if (params.radius <= 0) {
		imageStore(output_shadow, pixel, vec4(center_shadow));
		return;
	}

	float center_depth = texelFetch(source_depth, pixel, 0).r;
	if (center_depth == 0.0) {
		imageStore(output_shadow, pixel, vec4(1.0));
		return;
	}
	float center_z = view_z(pixel);
	vec3 center_normal = normalize(texelFetch(source_normal_roughness, pixel, 0).xyz * 2.0 - 1.0);

	float sum = 0.0;
	float weight_sum = 0.0;
	for (int y = -2; y <= 2; y++) {
		for (int x = -2; x <= 2; x++) {
			if (abs(x) > params.radius || abs(y) > params.radius) {
				continue;
			}
			ivec2 q = clamp(pixel + ivec2(x, y), ivec2(0), params.screen_size - ivec2(1));
			float q_depth = texelFetch(source_depth, q, 0).r;
			if (q_depth == 0.0) {
				continue;
			}
			float q_z = view_z(q);
			vec3 q_normal = normalize(texelFetch(source_normal_roughness, q, 0).xyz * 2.0 - 1.0);
			float spatial = exp(-0.5 * float(x * x + y * y));
			float depth_weight = exp(-abs(q_z - center_z) / params.depth_sigma);
			float normal_weight = pow(max(dot(center_normal, q_normal), 0.0), params.normal_power);
			float w = spatial * depth_weight * normal_weight;
			sum += texelFetch(input_shadow, q, 0).r * w;
			weight_sum += w;
		}
	}
	float filtered = weight_sum > 0.0 ? sum / weight_sum : center_shadow;
	imageStore(output_shadow, pixel, vec4(mix(center_shadow, filtered, 0.8)));
}
