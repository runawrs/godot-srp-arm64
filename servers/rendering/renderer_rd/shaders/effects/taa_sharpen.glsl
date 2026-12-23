///////////////////////////////////////////////////////////////////////////////////
// Contrast-adaptive post sharpen for the rewritten TAA.
// The unsharpened resolve is stored in history; this pass affects presentation only.
///////////////////////////////////////////////////////////////////////////////////

#[compute]

#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source_buffer;
layout(rgba16f, set = 0, binding = 1) uniform restrict writeonly image2D output_buffer;
layout(set = 0, binding = 2) uniform sampler2D depth_buffer;

layout(push_constant, std430) uniform Params {
	vec2 resolution;
	vec2 inv_resolution;
	float sharpness;
	float anti_ringing;
	float sky_silhouette_enabled;
	float sky_edge_radius;

	float sky_sharpen_suppression;
	float pad_0;
	float pad_1;
	float pad_2;
} params;

float luma(vec3 c) {
	return max(dot(c, vec3(0.2126, 0.7152, 0.0722)), 0.0);
}

ivec2 clamp_pixel(ivec2 p) {
	return clamp(p, ivec2(0), ivec2(params.resolution) - ivec2(1));
}

vec4 fetch_pixel(ivec2 p) {
	return texelFetch(source_buffer, clamp_pixel(p), 0);
}

float fetch_depth(ivec2 p) {
	return texelFetch(depth_buffer, clamp_pixel(p), 0).r;
}

bool is_sky_depth(float depth) {
	return depth <= 0.000001;
}

bool is_sky_silhouette(ivec2 pixel) {
	if (params.sky_silhouette_enabled <= 0.5) {
		return false;
	}
	int radius = int(clamp(params.sky_edge_radius, 1.0, 2.0) + 0.5);
	bool has_sky = false;
	bool has_geometry = false;
	for (int y = -2; y <= 2; y++) {
		for (int x = -2; x <= 2; x++) {
			if (abs(x) > radius || abs(y) > radius) {
				continue;
			}
			float depth = fetch_depth(pixel + ivec2(x, y));
			has_sky = has_sky || is_sky_depth(depth);
			has_geometry = has_geometry || !is_sky_depth(depth);
		}
	}
	return has_sky && has_geometry;
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, ivec2(params.resolution)))) {
		return;
	}

	vec4 c4 = fetch_pixel(pixel);
	vec3 c = max(c4.rgb, vec3(0.0));
	vec3 n = max(fetch_pixel(pixel + ivec2(0, -1)).rgb, vec3(0.0));
	vec3 s = max(fetch_pixel(pixel + ivec2(0, 1)).rgb, vec3(0.0));
	vec3 e = max(fetch_pixel(pixel + ivec2(1, 0)).rgb, vec3(0.0));
	vec3 w = max(fetch_pixel(pixel + ivec2(-1, 0)).rgb, vec3(0.0));

	vec3 minimum_value = min(c, min(min(n, s), min(e, w)));
	vec3 maximum_value = max(c, max(max(n, s), max(e, w)));
	float minimum_luma = min(luma(c), min(min(luma(n), luma(s)), min(luma(e), luma(w))));
	float maximum_luma = max(luma(c), max(max(luma(n), luma(s)), max(luma(e), luma(w))));
	float contrast = (maximum_luma - minimum_luma) / max(maximum_luma, 0.05);

	vec3 laplacian = c * 4.0 - n - s - e - w;
	float adaptive_amount = params.sharpness * (1.0 / (1.0 + contrast * 3.0));
	if (is_sky_silhouette(pixel)) {
		adaptive_amount *= 1.0 - clamp(params.sky_sharpen_suppression, 0.0, 1.0);
	}
	vec3 sharpened = c + laplacian * (adaptive_amount * 0.125);

	vec3 range = maximum_value - minimum_value;
	vec3 ringing_margin = range * (1.0 - params.anti_ringing) * 0.25 + vec3(0.0001);
	sharpened = clamp(sharpened, minimum_value - ringing_margin, maximum_value + ringing_margin);

	if (any(isnan(sharpened)) || any(isinf(sharpened))) {
		sharpened = c;
	}
	imageStore(output_buffer, pixel, vec4(max(sharpened, vec3(0.0)), c4.a));
}
