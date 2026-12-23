#[compute]

#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source_last_frame;
layout(set = 0, binding = 1) uniform sampler2D source_hiz;
layout(set = 0, binding = 2) uniform sampler2D source_normal_roughness;
layout(rgba16f, set = 0, binding = 3) uniform restrict writeonly image2D output_color;
layout(rgba16f, set = 0, binding = 4) uniform restrict writeonly image2D output_hit;

layout(set = 0, binding = 5, std140) uniform SceneData {
	mat4 projection[2];
	mat4 inv_projection[2];
	mat4 reprojection[2];
	mat4 previous_inv_projection[2];
	mat3 normal_reprojection[2];
	vec4 eye_offset[2];
}
scene_data;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	int mipmaps;
	int num_steps;
	int binary_steps;
	uint view_index;
	uint orthogonal;
	uint frame_index;
	float max_distance;
	float pixel_stride;
	float thickness;
	float contact_bias;
	float edge_fade;
	float roughness_cutoff;
	float far_fade_start;
	float max_luminance;
	float clamp_knee;
	float legacy_depth_tolerance;
	uint pad0;
	uint pad1;
}
params;

const vec3 REC709_LUMA = vec3(0.2126, 0.7152, 0.0722);

bool invalid_float(float value) {
	return isnan(value) || isinf(value);
}

bool invalid_vec3(vec3 value) {
	return any(isnan(value)) || any(isinf(value));
}

vec3 sanitize_radiance(vec3 color) {
	if (invalid_vec3(color)) {
		return vec3(0.0);
	}
	color = max(color, vec3(0.0));
	float luminance = dot(color, REC709_LUMA);
	if (invalid_float(luminance)) {
		return vec3(0.0);
	}
	float limit_value = params.max_luminance;
	if (limit_value > 0.0) {
		float knee = limit_value * clamp(params.clamp_knee, 0.0, 0.99);
		float shoulder = max(limit_value - knee, 0.0001);
		if (luminance > knee) {
			float compressed = knee + shoulder * (1.0 - exp(-(luminance - knee) / shoulder));
			color *= compressed / max(luminance, 0.000001);
		}
	}
	return min(color, vec3(60000.0));
}

vec3 tonemap_reflection(vec3 color) {
	color = sanitize_radiance(color);
	return color / (1.0 + dot(color, REC709_LUMA));
}

vec4 decode_normal_roughness(vec2 uv) {
	vec4 packed = textureLod(source_normal_roughness, uv, 0.0);
	float roughness = packed.w;
	if (roughness > 0.5) {
		roughness = 1.0 - roughness;
	}
	roughness /= (127.0 / 255.0);
	vec3 normal = packed.xyz * 2.0 - 1.0;
	float normal_length_sq = dot(normal, normal);
	normal = normal_length_sq > 0.000001 ? normal * inversesqrt(normal_length_sq) : vec3(0.0, 0.0, 1.0);
	return vec4(normal, clamp(roughness, 0.0, 1.0));
}

float raw_to_view_depth(vec2 uv, float raw_depth) {
	if (raw_depth <= 0.000001) {
		return 65504.0;
	}
	vec4 view = scene_data.inv_projection[params.view_index] * vec4(uv * 2.0 - 1.0, raw_depth, 1.0);
	if (abs(view.w) <= 0.000001) {
		return 65504.0;
	}
	return max(0.0, -view.z / view.w);
}

vec3 reconstruct_view_position(vec2 uv, float raw_depth) {
	vec4 view = scene_data.inv_projection[params.view_index] * vec4(uv * 2.0 - 1.0, raw_depth, 1.0);
	if (abs(view.w) <= 0.000001) {
		return vec3(0.0);
	}
	return view.xyz / view.w;
}

bool project_to_uv(vec3 view_position, out vec2 uv, out vec4 clip) {
	clip = scene_data.projection[params.view_index] * vec4(view_position, 1.0);
	if (clip.w <= 0.00001 || any(isnan(clip)) || any(isinf(clip))) {
		return false;
	}
	uv = clip.xy / clip.w * 0.5 + 0.5;
	return all(greaterThan(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0)));
}

float hash12(vec2 p) {
	vec3 p3 = fract(vec3(p.xyx) * 0.1031);
	p3 += dot(p3, p3.yzx + 33.33);
	return fract((p3.x + p3.y) * p3.z);
}

void store_miss(ivec2 pixel) {
	imageStore(output_color, pixel, vec4(0.0));
	imageStore(output_hit, pixel, vec4(0.0));
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) {
		return;
	}

	vec2 uv = (vec2(pixel) + 0.5) / vec2(params.screen_size);
	float receiver_raw_depth = texelFetch(source_hiz, pixel, 0).r;
	vec4 nr = decode_normal_roughness(uv);
	if (receiver_raw_depth <= 0.000001 || nr.w >= params.roughness_cutoff) {
		store_miss(pixel);
		return;
	}

	float receiver_depth = raw_to_view_depth(uv, receiver_raw_depth);
	if (receiver_depth >= 65000.0) {
		store_miss(pixel);
		return;
	}

	vec3 origin = reconstruct_view_position(uv, receiver_raw_depth);
	vec3 normal = nr.xyz;
	vec3 incident = params.orthogonal != 0u ? vec3(0.0, 0.0, -1.0) : normalize(origin + scene_data.eye_offset[params.view_index].xyz);
	vec3 direction = normalize(reflect(incident, normal));
	if (invalid_vec3(direction)) {
		store_miss(pixel);
		return;
	}

	origin += normal * max(params.contact_bias, 0.00001);
	float max_distance = max(params.max_distance, 0.001);
	float thickness = max(params.thickness, 0.0001);
	int max_steps = clamp(params.num_steps, 1, 128);
	int binary_steps = clamp(params.binary_steps, 0, 12);
	int max_mip = min(max(params.mipmaps - 1, 0), 7);

	float projection_scale = max(
			abs(scene_data.projection[params.view_index][0][0]) * float(params.screen_size.x),
			abs(scene_data.projection[params.view_index][1][1]) * float(params.screen_size.y));
	float pixel_world = max(0.0005, receiver_depth * 2.0 / max(projection_scale, 1.0));
	float base_step = max(params.contact_bias * 1.5, pixel_world * max(params.pixel_stride, 0.05));
	float jitter = hash12(vec2(pixel) + float(params.frame_index % 4096u) * 17.0);
	float t = base_step * (1.0 + jitter);
	float last_front_t = 0.0;
	int mip = 0;
	bool found = false;
	vec2 hit_uv = vec2(0.0);
	float hit_view_depth = 0.0;
	float hit_delta = 0.0;
	vec3 hit_view_position = vec3(0.0);

	for (int step_index = 0; step_index < 128; step_index++) {
		if (step_index >= max_steps || t > max_distance) {
			break;
		}

		vec3 ray_position = origin + direction * t;
		vec2 test_uv;
		vec4 test_clip;
		if (!project_to_uv(ray_position, test_uv, test_clip) || ray_position.z >= -0.0001) {
			break;
		}

		float scene_raw_depth = textureLod(source_hiz, test_uv, float(mip)).r;
		float scene_view_depth = raw_to_view_depth(test_uv, scene_raw_depth);
		float ray_depth = -ray_position.z;
		float local_thickness = thickness * (1.0 + ray_depth * 0.015);
		bool behind_surface = ray_depth >= scene_view_depth;

		if (behind_surface && scene_view_depth < 65000.0) {
			if (mip > 0) {
				mip--;
				continue;
			}

			float low = last_front_t;
			float high = t;
			vec2 refined_uv = test_uv;
			float refined_scene_depth = scene_view_depth;
			for (int refine = 0; refine < 12; refine++) {
				if (refine >= binary_steps) {
					break;
				}
				float middle = (low + high) * 0.5;
				vec3 middle_position = origin + direction * middle;
				vec2 middle_uv;
				vec4 middle_clip;
				if (!project_to_uv(middle_position, middle_uv, middle_clip)) {
					high = middle;
					continue;
				}
				float middle_raw_depth = textureLod(source_hiz, middle_uv, 0.0).r;
				float middle_scene_depth = raw_to_view_depth(middle_uv, middle_raw_depth);
				if (-middle_position.z >= middle_scene_depth) {
					high = middle;
					refined_uv = middle_uv;
					refined_scene_depth = middle_scene_depth;
				} else {
					low = middle;
				}
			}

			hit_view_position = origin + direction * high;
			hit_delta = abs(-hit_view_position.z - refined_scene_depth);
			vec3 hit_normal = decode_normal_roughness(refined_uv).xyz;
			float facing = dot(hit_normal, -direction);
			if (hit_delta <= local_thickness && facing > 0.03) {
				found = true;
				hit_uv = refined_uv;
				hit_view_depth = refined_scene_depth;
				t = high;
			}
			break;
		}

		last_front_t = t;
		t += base_step * exp2(float(mip));
		if (mip < max_mip) {
			mip++;
		}
	}

	if (!found) {
		store_miss(pixel);
		return;
	}

	vec4 current_hit_clip = scene_data.projection[params.view_index] * vec4(hit_view_position, 1.0);
	vec4 previous_hit_clip = scene_data.reprojection[params.view_index] * current_hit_clip;
	if (abs(previous_hit_clip.w) <= 0.000001 || any(isnan(previous_hit_clip)) || any(isinf(previous_hit_clip))) {
		store_miss(pixel);
		return;
	}
	vec2 previous_hit_uv = previous_hit_clip.xy / previous_hit_clip.w * 0.5 + 0.5;
	if (any(lessThanEqual(previous_hit_uv, vec2(0.0))) || any(greaterThanEqual(previous_hit_uv, vec2(1.0)))) {
		store_miss(pixel);
		return;
	}

	float edge_current = min(min(hit_uv.x, 1.0 - hit_uv.x), min(hit_uv.y, 1.0 - hit_uv.y));
	float edge_previous = min(min(previous_hit_uv.x, 1.0 - previous_hit_uv.x), min(previous_hit_uv.y, 1.0 - previous_hit_uv.y));
	float edge_confidence = smoothstep(0.0, max(params.edge_fade, 0.0001), min(edge_current, edge_previous));
	float far_start = clamp(params.far_fade_start, 0.0, 0.95);
	float distance_confidence = 1.0 - smoothstep(max_distance * far_start, max_distance, t);
	float thickness_confidence = 1.0 - smoothstep(thickness * 0.25, thickness, hit_delta);
	float confidence = clamp(edge_confidence * distance_confidence * thickness_confidence, 0.0, 1.0);
	if (invalid_float(confidence) || confidence <= 0.000001) {
		store_miss(pixel);
		return;
	}

	vec2 half_texel = 0.5 / vec2(textureSize(source_last_frame, 0));
	vec3 reflected = textureLod(source_last_frame, clamp(previous_hit_uv, half_texel, 1.0 - half_texel), 0.0).rgb;
	reflected = tonemap_reflection(reflected);
	vec4 result = vec4(reflected * confidence, confidence);
	if (any(isnan(result)) || any(isinf(result))) {
		result = vec4(0.0);
	}

	imageStore(output_color, pixel, result);
	imageStore(output_hit, pixel, vec4(hit_uv, hit_view_depth, clamp(t / max_distance, 0.0, 1.0)));
}
