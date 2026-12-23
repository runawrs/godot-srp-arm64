#[compute]
#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）
#VERSION_DEFINES
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(set = 0, binding = 0) uniform sampler2D source_mip;
layout(r32f, set = 0, binding = 1) uniform restrict writeonly image2D target_mip;
layout(push_constant, std430) uniform Params { ivec2 screen_size; ivec2 pad; } params;
void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) return;
	ivec2 src_size = textureSize(source_mip, 0);
	ivec2 base = pixel * 2;
	float closest = 65504.0;
	for (int y=0;y<2;y++) for (int x=0;x<2;x++) {
		ivec2 p = min(base + ivec2(x,y), src_size - 1);
		closest = min(closest, texelFetch(source_mip, p, 0).r);
	}
	imageStore(target_mip, pixel, vec4(closest));
}
