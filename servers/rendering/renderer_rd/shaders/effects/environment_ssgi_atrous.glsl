#[compute]
#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）
#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(set = 0, binding = 0) uniform sampler2D input_gi;
layout(set = 0, binding = 1) uniform sampler2D temporal_moments;
layout(set = 0, binding = 2) uniform sampler2D linear_depth;
layout(set = 0, binding = 3) uniform sampler2D material_normal;
layout(set = 0, binding = 4) uniform sampler2D material_orm;
layout(set = 0, binding = 5) uniform sampler2D material_albedo;
layout(rgba16f, set = 0, binding = 6) uniform restrict writeonly image2D output_gi;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	int step_width;
	float depth_sigma;
	float normal_power;
	float luminance_sigma;
	float roughness_response;
	float pad;
} params;

const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);
const float KERNEL[5] = float[](1.0, 4.0, 6.0, 4.0, 1.0);
vec3 normal_at(ivec2 p) { return normalize(texelFetch(material_normal, p, 0).xyz * 2.0 - 1.0); }

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) return;
	float center_depth = texelFetch(linear_depth, pixel, 0).r;
	if (center_depth >= 65000.0) { imageStore(output_gi, pixel, vec4(0.0)); return; }
	vec4 center = texelFetch(input_gi, pixel, 0);
	vec3 center_normal = normal_at(pixel);
	vec4 center_orm = texelFetch(material_orm, pixel, 0);
	vec3 center_albedo = texelFetch(material_albedo, pixel, 0).rgb;
	float center_variance = max(texelFetch(temporal_moments, pixel, 0).z, 0.000001);
	float center_luma = dot(center.rgb, LUMA);
	vec4 sum = vec4(0.0);
	float weight_sum = 0.0;
	for (int y = -2; y <= 2; y++) {
		for (int x = -2; x <= 2; x++) {
			ivec2 sp = pixel + ivec2(x, y) * params.step_width;
			if (any(lessThan(sp, ivec2(0))) || any(greaterThanEqual(sp, params.screen_size))) continue;
			float sd = texelFetch(linear_depth, sp, 0).r;
			if (sd >= 65000.0) continue;
			vec4 sv = texelFetch(input_gi, sp, 0);
			vec3 sn = normal_at(sp);
			vec4 so = texelFetch(material_orm, sp, 0);
			vec3 sa = texelFetch(material_albedo, sp, 0).rgb;
			float relative_depth = abs(sd - center_depth) / max(max(sd, center_depth), 0.001);
			float distance_value = max(length(vec2(ivec2(x, y) * params.step_width)), 1.0);
			float depth_weight = exp(-relative_depth / (params.depth_sigma * distance_value + 0.000001));
			float normal_weight = pow(max(dot(center_normal, sn), 0.0), params.normal_power);
			float roughness_weight = exp(-abs(center_orm.g - so.g) * params.roughness_response);
			float metallic_weight = exp(-abs(center_orm.b - so.b) * 8.0);
			float albedo_weight = exp(-length(center_albedo - sa) * 3.0);
			float sample_luma = dot(sv.rgb, LUMA);
			float sample_variance = max(texelFetch(temporal_moments, sp, 0).z, 0.000001);
			float sigma = params.luminance_sigma * sqrt(max(center_variance, sample_variance)) + 0.02;
			float luminance_weight = exp(-abs(sample_luma - center_luma) / sigma);
			float visibility_weight = exp(-abs(sv.a - center.a) * 4.0);
			float weight = KERNEL[x + 2] * KERNEL[y + 2] * depth_weight * normal_weight * roughness_weight * metallic_weight * albedo_weight * luminance_weight * visibility_weight;
			sum += sv * weight;
			weight_sum += weight;
		}
	}
	imageStore(output_gi, pixel, weight_sum > 0.0001 ? sum / weight_sum : center);
}
