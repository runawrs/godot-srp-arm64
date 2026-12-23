#[compute]
#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）
#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(set = 0, binding = 0) uniform sampler2D source_radiance;
layout(rgba16f, set = 0, binding = 1) uniform restrict writeonly image2D output_radiance;

layout(push_constant, std430) uniform Params {
	ivec2 size;
	ivec2 pad;
} params;

vec3 safe_fetch(ivec2 pixel) {
	ivec2 source_size = textureSize(source_radiance, 0);
	vec3 value = texelFetch(source_radiance, clamp(pixel, ivec2(0), source_size - 1), 0).rgb;
	if (any(isnan(value)) || any(isinf(value))) {
		return vec3(0.0);
	}
	return clamp(value, vec3(0.0), vec3(65504.0));
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.size))) {
		return;
	}
	ivec2 base = pixel * 2;
	vec3 value = safe_fetch(base) + safe_fetch(base + ivec2(1, 0)) + safe_fetch(base + ivec2(0, 1)) + safe_fetch(base + ivec2(1, 1));
	imageStore(output_radiance, pixel, vec4(value * 0.25, 1.0));
}
