#[compute]
#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）
#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(set = 0, binding = 0) uniform sampler2D source_color;
layout(rgba16f, set = 0, binding = 1) uniform restrict writeonly image2D output_radiance;

layout(push_constant, std430) uniform Params {
	ivec2 size;
	ivec2 pad;
} params;

vec3 sanitize_radiance(vec3 value) {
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
	vec3 color = texelFetch(source_color, pixel, 0).rgb;
	imageStore(output_radiance, pixel, vec4(sanitize_radiance(color), 1.0));
}
