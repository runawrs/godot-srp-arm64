#[compute]

#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D current_reflection;
layout(set = 0, binding = 1) uniform sampler2D current_hit;
layout(set = 0, binding = 2) uniform sampler2D previous_history;
layout(set = 0, binding = 3) uniform sampler2D previous_meta;
layout(set = 0, binding = 4) uniform sampler2D current_depth;
layout(set = 0, binding = 5) uniform sampler2D current_normal_roughness;
layout(set = 0, binding = 6, std140) uniform SceneData {
	mat4 projection[2];
	mat4 inv_projection[2];
	mat4 reprojection[2];
	mat4 previous_inv_projection[2];
	mat3 normal_reprojection[2];
	vec4 eye_offset[2];
}
scene_data;
layout(rgba16f, set = 0, binding = 7) uniform restrict writeonly image2D output_temporal;
layout(rgba16f, set = 0, binding = 8) uniform restrict writeonly image2D output_history;
layout(rgba16f, set = 0, binding = 9) uniform restrict writeonly image2D output_meta;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	float history_weight;
	float miss_decay;
	float depth_rejection;
	float normal_rejection;
	float motion_response;
	float velocity_scale;
	float max_history_frames;
	float clamp_strength;
	float edge_recovery_strength;
	uint temporal_enabled;
	uint history_valid;
	uint hold_last_on_miss;
	uint view_index;
	uint pad0;
}
params;

const vec3 REC709_LUMA = vec3(0.2126, 0.7152, 0.0722);

bool invalid_vec4(vec4 value) {
	return any(isnan(value)) || any(isinf(value));
}

vec4 decode_sample(vec4 value) {
	if (invalid_vec4(value)) {
		return vec4(0.0);
	}
	float alpha = clamp(value.a, 0.0, 1.0);
	if (alpha <= 0.000001) {
		return vec4(0.0);
	}
	vec3 color = max(value.rgb / alpha, vec3(0.0));
	float luma = dot(color, REC709_LUMA);
	if (luma > 0.995) {
		color *= 0.995 / max(luma, 0.000001);
	}
	return vec4(color, alpha);
}

vec4 encode_sample(vec4 value) {
	if (invalid_vec4(value)) {
		return vec4(0.0);
	}
	value.rgb = max(value.rgb, vec3(0.0));
	value.a = clamp(value.a, 0.0, 1.0);
	if (value.a <= 0.000001) {
		return vec4(0.0);
	}
	float luma = dot(value.rgb, REC709_LUMA);
	if (luma > 0.995) {
		value.rgb *= 0.995 / max(luma, 0.000001);
	}
	return vec4(value.rgb * value.a, value.a);
}

vec3 decode_normal(ivec2 pixel) {
	vec3 normal = texelFetch(current_normal_roughness, pixel, 0).xyz * 2.0 - 1.0;
	float length_sq = dot(normal, normal);
	return length_sq > 0.000001 ? normal * inversesqrt(length_sq) : vec3(0.0, 0.0, 1.0);
}

vec2 encode_octahedron(vec3 n) {
	n /= max(abs(n.x) + abs(n.y) + abs(n.z), 0.000001);
	vec2 p = n.xy;
	if (n.z < 0.0) {
		p = (1.0 - abs(p.yx)) * sign(p.xy);
	}
	return p * 0.5 + 0.5;
}

vec3 decode_octahedron(vec2 encoded) {
	vec2 f = encoded * 2.0 - 1.0;
	vec3 n = vec3(f, 1.0 - abs(f.x) - abs(f.y));
	float t = max(-n.z, 0.0);
	n.xy += vec2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
	return normalize(n);
}

float view_depth_from_raw(float raw_depth, mat4 inv_projection, vec2 uv) {
	if (raw_depth <= 0.000001) {
		return 0.0;
	}
	vec4 view_position = inv_projection * vec4(uv * 2.0 - 1.0, raw_depth, 1.0);
	if (abs(view_position.w) <= 0.000001) {
		return 0.0;
	}
	return abs(view_position.z / view_position.w);
}

// Metadata contains discontinuous receiver depth and normal data. Never bilinearly
// interpolate it at sub-pixel reprojection coordinates: at silhouettes that would
// synthesize a depth which belongs to no surface. Select the best matching exact
// texel from the surrounding 2x2 footprint instead, while reflection color remains
// bilinearly sampled at the true floating-point previous UV.
bool select_history_meta(vec2 previous_uv, float predicted_previous_depth, vec3 expected_previous_normal, out vec4 selected_meta) {
	ivec2 meta_size = textureSize(previous_meta, 0);
	if (any(lessThanEqual(meta_size, ivec2(0)))) {
		selected_meta = vec4(0.0);
		return false;
	}

	vec2 texel_position = previous_uv * vec2(meta_size) - vec2(0.5);
	ivec2 base_pixel = ivec2(floor(texel_position));
	ivec2 max_pixel = meta_size - ivec2(1);
	float best_score = 1e20;
	bool found = false;
	selected_meta = vec4(0.0);

	for (int y = 0; y < 2; y++) {
		for (int x = 0; x < 2; x++) {
			ivec2 sample_pixel = clamp(base_pixel + ivec2(x, y), ivec2(0), max_pixel);
			vec4 candidate = texelFetch(previous_meta, sample_pixel, 0);
			if (invalid_vec4(candidate) || candidate.x <= 0.000001) {
				continue;
			}

			float relative_depth_error = abs(candidate.x - predicted_previous_depth) /
					max(max(candidate.x, predicted_previous_depth), 0.001);
			float normal_match = clamp(dot(decode_octahedron(candidate.yz), expected_previous_normal), -1.0, 1.0);
			float score = relative_depth_error + (1.0 - normal_match) * 0.25;
			if (score < best_score) {
				best_score = score;
				selected_meta = candidate;
				found = true;
			}
		}
	}

	return found;
}

void neighborhood_bounds(ivec2 pixel, out vec3 low, out vec3 high) {
	low = vec3(65504.0);
	high = vec3(-65504.0);
	ivec2 max_pixel = params.screen_size - ivec2(1);
	for (int y = -1; y <= 1; y++) {
		for (int x = -1; x <= 1; x++) {
			ivec2 sample_pixel = clamp(pixel + ivec2(x, y), ivec2(0), max_pixel);
			vec4 sample_value = decode_sample(texelFetch(current_reflection, sample_pixel, 0));
			low = min(low, sample_value.rgb);
			high = max(high, sample_value.rgb);
		}
	}
}


float current_alpha_at(ivec2 sample_pixel) {
	ivec2 clamped_pixel = clamp(sample_pixel, ivec2(0), params.screen_size - ivec2(1));
	vec4 sample_value = texelFetch(current_reflection, clamped_pixel, 0);
	if (invalid_vec4(sample_value)) {
		return 0.0;
	}
	return clamp(sample_value.a, 0.0, 1.0);
}

// Distinguish a one-frame hole inside a reflection from a true reflection
// silhouette. Opposite-side support is strong for an interior hole but weak at
// an outer edge. Only confidence is inspected here; reflection colour is never
// borrowed from neighbours, so this cannot dilate the reflection over time.
float current_miss_support(ivec2 pixel) {
	float left = current_alpha_at(pixel + ivec2(-1, 0));
	float right = current_alpha_at(pixel + ivec2(1, 0));
	float up = current_alpha_at(pixel + ivec2(0, -1));
	float down = current_alpha_at(pixel + ivec2(0, 1));

	float bridge_support = max(min(left, right), min(up, down));

	float diagonal_sum =
			current_alpha_at(pixel + ivec2(-1, -1)) +
			current_alpha_at(pixel + ivec2(1, -1)) +
			current_alpha_at(pixel + ivec2(-1, 1)) +
			current_alpha_at(pixel + ivec2(1, 1));
	float local_average = (left + right + up + down + diagonal_sum * 0.65) / 6.6;
	float area_support = smoothstep(0.72, 0.96, local_average);
	return clamp(max(bridge_support, area_support), 0.0, 1.0);
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) {
		return;
	}

	vec2 uv = (vec2(pixel) + 0.5) / vec2(params.screen_size);
	vec4 current = decode_sample(texelFetch(current_reflection, pixel, 0));
	vec4 hit = texelFetch(current_hit, pixel, 0);
	if (invalid_vec4(hit) || (current.a > 0.000001 && hit.z <= 0.0)) {
		current = vec4(0.0);
	}

	float raw_depth = texelFetch(current_depth, pixel, 0).x;
	vec3 receiver_normal = decode_normal(pixel);
	float receiver_view_depth = view_depth_from_raw(raw_depth, scene_data.inv_projection[params.view_index], uv);

	bool temporal_history_enabled = params.temporal_enabled != 0u && params.history_valid != 0u;
	vec2 previous_uv = vec2(-1.0);
	bool previous_uv_valid = false;
	if (temporal_history_enabled && raw_depth > 0.000001) {
		vec4 current_clip = vec4(uv * 2.0 - 1.0, raw_depth, 1.0);
		vec4 previous_clip = scene_data.reprojection[params.view_index] * current_clip;
		if (abs(previous_clip.w) > 0.000001) {
			vec3 previous_ndc = previous_clip.xyz / previous_clip.w;
			previous_uv = previous_ndc.xy * 0.5 + 0.5;
			previous_uv_valid = all(greaterThan(previous_uv, vec2(0.0))) &&
					all(lessThan(previous_uv, vec2(1.0))) &&
					!any(isnan(previous_uv)) && !any(isinf(previous_uv));
		}
	}

	// Exact-reprojection hold candidate. Reflection radiance is sampled only at
	// the true floating-point previous UV. Do not search neighbouring history
	// texels for the strongest alpha and do not fall back to the same screen
	// pixel: either behaviour can propagate reflection coverage laterally across
	// frames and create a smoke-like outward drag at reflection silhouettes.
	vec4 hold_history = vec4(0.0);
	vec4 hold_meta = vec4(0.0);
	bool hold_history_available = false;

	if (temporal_history_enabled && previous_uv_valid) {
		hold_history = decode_sample(textureLod(previous_history, previous_uv, 0.0));
		hold_history_available = hold_history.a > 0.000001;

		// Metadata may be point-sampled for history age bookkeeping, but it never
		// supplies reflection colour. This keeps sub-pixel radiance reprojection
		// while preventing max-alpha neighbour selection from dilating the image.
		if (hold_history_available) {
			ivec2 meta_size = textureSize(previous_meta, 0);
			if (all(greaterThan(meta_size, ivec2(0)))) {
				ivec2 meta_pixel = clamp(ivec2(previous_uv * vec2(meta_size)), ivec2(0), meta_size - ivec2(1));
				hold_meta = texelFetch(previous_meta, meta_pixel, 0);
				if (invalid_vec4(hold_meta)) {
					hold_meta = vec4(0.0);
				}
			}
		}
	}

	bool current_hit_valid = current.a > 0.000001;
	vec4 result = current;
	float history_length = 1.0;

	if (temporal_history_enabled) {
		if (current_hit_valid) {
			if (hold_history_available) {
				// Alpha-aware edge recovery. decode_sample() has already converted
				// both inputs from premultiplied storage to straight radiance. At
				// reflection silhouettes a bilinear history lookup can have much less
				// coverage than the current hit. Such a low-coverage history sample
				// must not dominate the colour while result alpha is raised by the
				// current hit, otherwise a dark/black outline appears.
				float base_history_weight = min(clamp(params.history_weight, 0.0, 0.999), 0.80);
				float history_to_current_coverage = clamp(hold_history.a / max(current.a, 0.000001), 0.0, 1.0);
				float edge_history_support = mix(1.0, smoothstep(0.10, 0.85, history_to_current_coverage), clamp(params.edge_recovery_strength, 0.0, 1.0));
				float hit_history_weight = base_history_weight * edge_history_support;

				// Blend straight radiance using confidence-aware weights, then let
				// encode_sample() premultiply exactly once. This preserves the true
				// edge colour instead of mixing it with transparent black.
				float hit_hold_decay = max(clamp(params.miss_decay, 0.0, 1.0), 0.98);
				float history_confidence = hold_history.a * hit_hold_decay;
				float current_weight = (1.0 - hit_history_weight) * current.a;
				float history_weight = hit_history_weight * history_confidence;
				float total_weight = current_weight + history_weight;
				result.rgb = total_weight > 0.000001
						? (current.rgb * current_weight + hold_history.rgb * history_weight) / total_weight
						: current.rgb;

				// Confidence can still rise immediately on a valid hit. Because low
				// coverage history has already lost colour weight above, raising alpha
				// here no longer creates a high-alpha dark rim.
				result.a = max(current.a, history_confidence);
				history_length = min(max(hold_meta.w, 1.0) + 1.0, max(params.max_history_frames, 1.0));
			}
		} else if (hold_history_available && params.hold_last_on_miss != 0u) {
			// Hold exact reprojected history on a transient Trace miss, but do not
			// keep a high-alpha dark sample alive around the outer silhouette. An
			// interior one-frame hole normally has current hits on opposite sides;
			// a true edge normally does not. This keeps the anti-flicker behaviour
			// while letting the fallback reflection reappear quickly at boundaries.
			float support = current_miss_support(pixel);
			float slow_miss_decay = max(clamp(params.miss_decay, 0.0, 1.0), 0.96);
			float history_luma = dot(hold_history.rgb, REC709_LUMA);
			float dark_history = 1.0 - smoothstep(0.025, 0.16, history_luma);
			float unsupported_decay = mix(0.68, 0.42, dark_history);
			float miss_decay = mix(unsupported_decay, slow_miss_decay, support);
			float decayed_alpha = hold_history.a * miss_decay;
			result = decayed_alpha > 0.000001 ? vec4(hold_history.rgb, decayed_alpha) : vec4(0.0);
			history_length = support > 0.25 ? max(hold_meta.w, 1.0) : max(hold_meta.w - 1.0, 1.0);
		} else {
			result = vec4(0.0);
		}
	}

	if (params.temporal_enabled == 0u) {
		result = current;
		history_length = 1.0;
	}

	vec4 encoded = encode_sample(result);
	vec4 meta = vec4(receiver_view_depth, encode_octahedron(receiver_normal), history_length);
	if (raw_depth <= 0.000001) {
		encoded = vec4(0.0);
		meta = vec4(0.0);
	}

	imageStore(output_temporal, pixel, encoded);
	imageStore(output_history, pixel, encoded);
	imageStore(output_meta, pixel, meta);
}
