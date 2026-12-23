#[compute]
#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）
#VERSION_DEFINES
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(set = 0, binding = 0) uniform sampler2D source_depth;
layout(r32f, set = 0, binding = 1) uniform restrict writeonly image2D linear_depth;
layout(set = 0, binding = 2, std140) uniform SceneData {
	mat4 projection[2];
	mat4 inv_projection[2];
} scene;
layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	uint view_index;
	uint pad;
} params;
float view_depth_from_raw(vec2 uv, float raw_depth) {
	if (raw_depth <= 0.000001) return 65504.0;
	vec3 ndc = vec3(uv * 2.0 - 1.0, raw_depth);
	vec4 view = scene.inv_projection[params.view_index] * vec4(ndc, 1.0);
	return max(0.0, -view.z / max(view.w, 0.000001));
}
void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) return;
	vec2 uv = (vec2(pixel) + 0.5) / vec2(params.screen_size);
	float raw_depth = texelFetch(source_depth, pixel, 0).r;
	imageStore(linear_depth, pixel, vec4(view_depth_from_raw(uv, raw_depth)));
}
