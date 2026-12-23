#[compute]

#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D scene_color;
layout(set = 0, binding = 1) uniform sampler2D scene_depth;
layout(set = 0, binding = 2) uniform sampler3D volumetric_fog_texture;
layout(set = 0, binding = 3, std140) uniform SceneData {
	mat4 projection[2];
	mat4 inv_projection[2];
	mat4 reprojection[2];
	mat4 previous_inv_projection[2];
	mat3 normal_reprojection[2];
	vec4 eye_offset[2];
}
scene_data;
layout(rgba16f, set = 0, binding = 4) uniform restrict writeonly image2D output_source;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	uint view_index;
	uint volumetric_enabled;
	uint exclude_volumetric_fog;
	uint legacy_blending;
	float volumetric_inv_length;
	float volumetric_detail_spread;
	float min_transmittance;
	uint pad0;
}
params;

bool invalid_vec4(vec4 value) {
	return any(isnan(value)) || any(isinf(value));
}

float view_depth_from_raw(float raw_depth, vec2 uv) {
	if (raw_depth <= 0.000001) {
		return 0.0;
	}
	vec4 view_position = scene_data.inv_projection[params.view_index] * vec4(uv * 2.0 - 1.0, raw_depth, 1.0);
	if (abs(view_position.w) <= 0.000001 || invalid_vec4(view_position)) {
		return 0.0;
	}
	return abs(view_position.z / view_position.w);
}


float depth_edge_reliability(ivec2 pixel, float center_depth) {
	if (center_depth <= 0.0) {
		return 0.0;
	}

	ivec2 max_pixel = params.screen_size - ivec2(1);
	float max_relative_delta = 0.0;
	const ivec2 offsets[4] = ivec2[4](ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1));
	for (int i = 0; i < 4; i++) {
		ivec2 neighbour_pixel = clamp(pixel + offsets[i], ivec2(0), max_pixel);
		float neighbour_raw_depth = texelFetch(scene_depth, neighbour_pixel, 0).r;
		vec2 neighbour_uv = (vec2(neighbour_pixel) + 0.5) / vec2(params.screen_size);
		float neighbour_depth = view_depth_from_raw(neighbour_raw_depth, neighbour_uv);
		if (neighbour_depth <= 0.0) {
			max_relative_delta = 1.0;
			continue;
		}
		float relative_delta = abs(neighbour_depth - center_depth) /
				max(max(neighbour_depth, center_depth), 0.001);
		max_relative_delta = max(max_relative_delta, relative_delta);
	}

	// The fog volume is low resolution and cannot be inverted reliably across a
	// geometry silhouette. Keep the already-fogged source there instead of
	// subtracting mismatched scattering and creating a black halo.
	return 1.0 - smoothstep(0.012, 0.055, max_relative_delta);
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) {
		return;
	}

	vec4 color = texelFetch(scene_color, pixel, 0);
	if (invalid_vec4(color)) {
		color = vec4(0.0);
	}
	color.rgb = clamp(color.rgb, vec3(0.0), vec3(60000.0));

	if (params.volumetric_enabled != 0u && params.exclude_volumetric_fog != 0u) {
		float raw_depth = texelFetch(scene_depth, pixel, 0).r;
		vec2 uv = (vec2(pixel) + 0.5) / vec2(params.screen_size);
		float view_depth = view_depth_from_raw(raw_depth, uv);
		if (view_depth > 0.0) {
			float fog_z = view_depth * max(params.volumetric_inv_length, 0.0);
			if (fog_z < 1.0) {
				fog_z = pow(max(fog_z, 0.0), max(params.volumetric_detail_spread, 0.0001));
			}
			fog_z = clamp(fog_z, 0.0, 1.0);
			vec4 fog = textureLod(volumetric_fog_texture, vec3(uv, fog_z), 0.0);
			if (!invalid_vec4(fog)) {
				float transmittance = clamp(fog.a, 0.0, 1.0);
				vec3 scattering = max(fog.rgb, vec3(0.0));
				if (params.legacy_blending != 0u) {
					scattering *= 1.0 - transmittance;
				}

				// The opaque shader applies volumetric fog after SSR as:
				// fogged = pre_volume_color * T + scattering.
				// Recover the pre-volume color for next frame's SSR source. Very dense
				// fog is left untouched to avoid amplifying quantization/noise by 1/T.
				float minimum_t = clamp(params.min_transmittance, 0.001, 1.0);
				if (transmittance > minimum_t) {
					vec3 raw_defogged = (color.rgb - scattering) / transmittance;
					vec3 defogged = clamp(max(raw_defogged, vec3(0.0)), vec3(0.0), vec3(60000.0));

					float transmittance_reliability = smoothstep(minimum_t, min(1.0, minimum_t * 2.0), transmittance);
					float silhouette_reliability = depth_edge_reliability(pixel, view_depth);

					// Negative reconstructed radiance means the low-resolution fog sample
					// does not match this exact color pixel. Blending such a clamped value
					// creates the characteristic thick black SSR outline, so conservatively
					// fall back to the original fogged source instead.
					float negative_amount = max(max(-raw_defogged.r, -raw_defogged.g), -raw_defogged.b);
					float color_scale = max(max(max(color.r, color.g), color.b), 0.05);
					float reconstruction_reliability = 1.0 - smoothstep(0.01, 0.20, negative_amount / color_scale);

					float reliability = transmittance_reliability * silhouette_reliability * reconstruction_reliability;
					color.rgb = mix(color.rgb, defogged, reliability);
				}
			}
		}
	}

	imageStore(output_source, pixel, color);
}
