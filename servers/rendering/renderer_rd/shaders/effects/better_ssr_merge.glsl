#[compute]

#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D original_ssr;
layout(set = 0, binding = 1) uniform sampler2D better_ssr;
layout(rgba16f, set = 0, binding = 2) uniform restrict writeonly image2D output_ssr;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	float original_strength;
	uint use_original;
}
params;

vec4 sanitize_reflection(vec4 value) {
	if (any(isnan(value)) || any(isinf(value))) {
		return vec4(0.0);
	}
	value.rgb = clamp(value.rgb, vec3(0.0), vec3(60000.0));
	value.a = clamp(value.a, 0.0, 1.0);
	if (value.a <= 0.000001) {
		return vec4(0.0);
	}
	return value;
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) {
		return;
	}

	vec4 original = vec4(0.0);
	vec4 better = sanitize_reflection(texelFetch(better_ssr, pixel, 0));

	if (params.use_original != 0u) {
		float strength = clamp(params.original_strength, 0.0, 1.0);
		original = sanitize_reflection(texelFetch(original_ssr, pixel, 0)) * strength;
	}

	// Both inputs use Godot's premultiplied SSR contract. Better SSR is the
	// foreground layer; the untouched stock SSR fills misses and disocclusion.
	vec4 result = better + original * (1.0 - better.a);
	result = sanitize_reflection(result);
	imageStore(output_ssr, pixel, result);
}
