///////////////////////////////////////////////////////////////////////////////////
// Modern temporal anti-aliasing resolve for Godot 4.7.1.
//
// Design notes:
// - Current color is sampled at the jitter-corrected UV, so the projection jitter
//   is removed before temporal accumulation.
// - History is stored in the stable output pixel grid and is reprojected using
//   Godot's jitter-free motion vectors (history UV = current UV + velocity).
// - YCoCg variance clipping, motion/depth validation and a per-pixel history length
//   are used to balance stability against disocclusion ghosting.
///////////////////////////////////////////////////////////////////////////////////

#[compute]

#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#VERSION_DEFINES

#define GROUP_SIZE 8
#define TILE_BORDER 2
#define TILE_SIZE (GROUP_SIZE + TILE_BORDER * 2)
#define TILE_COUNT (TILE_SIZE * TILE_SIZE)
#define EPSILON 0.000001
#define HDR_MAX 65504.0

layout(local_size_x = GROUP_SIZE, local_size_y = GROUP_SIZE, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D color_buffer;
layout(set = 0, binding = 1) uniform sampler2D depth_buffer;
layout(rg16f, set = 0, binding = 2) uniform restrict readonly image2D velocity_buffer;
layout(rg16f, set = 0, binding = 3) uniform restrict readonly image2D last_velocity_buffer;
layout(set = 0, binding = 4) uniform sampler2D history_buffer;
layout(set = 0, binding = 5) uniform sampler2D history_depth_buffer;
layout(set = 0, binding = 6) uniform sampler2D history_meta_buffer;
layout(rgba16f, set = 0, binding = 7) uniform restrict writeonly image2D output_buffer;
layout(r32f, set = 0, binding = 8) uniform restrict writeonly image2D output_depth_buffer;
layout(rg16f, set = 0, binding = 9) uniform restrict writeonly image2D output_meta_buffer;

layout(push_constant, std430) uniform Params {
	vec2 resolution;
	vec2 inv_resolution;

	vec2 current_jitter;
	float history_weight;
	float max_history_frames;

	float motion_history_weight;
	float motion_speed_limit;
	float depth_rejection;
	float velocity_rejection;

	float speed_rejection_strength;
	float variance_clip_gamma;
	float anti_flicker;
	float history_rejection_strength;

	float history_sharpening;
	float history_anti_ringing;
	float quality;
	float reset_history;

	float sky_silhouette_enabled;
	float sky_edge_radius;
	float sky_history_floor;
	float sky_depth_rejection;

	float sky_velocity_rejection;
	float sky_clip_relaxation;
	float sky_sharpen_suppression;
	float sky_geometry_motion_attach;
} params;

shared vec4 tile_color[TILE_COUNT];
shared float tile_depth[TILE_COUNT];
shared vec2 tile_velocity[TILE_COUNT];

float saturate(float x) { return clamp(x, 0.0, 1.0); }

vec3 sanitize(vec3 c) {
	if (any(isnan(c)) || any(isinf(c))) {
		return vec3(0.0);
	}
	return clamp(c, vec3(0.0), vec3(HDR_MAX));
}

ivec2 clamp_pixel(ivec2 p) {
	return clamp(p, ivec2(0), ivec2(params.resolution) - ivec2(1));
}

vec2 clamp_uv(vec2 uv) {
	vec2 half_texel = params.inv_resolution * 0.5;
	return clamp(uv, half_texel, vec2(1.0) - half_texel);
}

int tile_index(ivec2 p) {
	return p.y * TILE_SIZE + p.x;
}

void populate_tile() {
	ivec2 group_origin = ivec2(gl_WorkGroupID.xy) * GROUP_SIZE - ivec2(TILE_BORDER);
	for (uint i = gl_LocalInvocationIndex; i < uint(TILE_COUNT); i += uint(GROUP_SIZE * GROUP_SIZE)) {
		ivec2 tile_pos = ivec2(int(i) % TILE_SIZE, int(i) / TILE_SIZE);
		ivec2 output_pixel = clamp_pixel(group_origin + tile_pos);
		vec2 output_uv = (vec2(output_pixel) + 0.5) * params.inv_resolution;

		// taa_jitter is stored in NDC. Half of it is the corresponding UV offset.
		// Sampling the current frame at this shifted UV reconstructs the stable output grid.
		vec2 source_uv = clamp_uv(output_uv + params.current_jitter * 0.5);
		ivec2 source_pixel = clamp_pixel(ivec2(source_uv * params.resolution));

		tile_color[i] = vec4(sanitize(textureLod(color_buffer, source_uv, 0.0).rgb), textureLod(color_buffer, source_uv, 0.0).a);
		tile_depth[i] = texelFetch(depth_buffer, source_pixel, 0).r;
		vec2 velocity = imageLoad(velocity_buffer, source_pixel).xy;
		tile_velocity[i] = (any(isnan(velocity)) || any(isinf(velocity))) ? vec2(0.0) : velocity;
	}
	groupMemoryBarrier();
	barrier();
}

ivec2 local_tile_position(ivec2 offset) {
	return ivec2(gl_LocalInvocationID.xy) + ivec2(TILE_BORDER) + offset;
}

vec4 load_current(ivec2 offset) {
	return tile_color[tile_index(local_tile_position(offset))];
}

float load_depth(ivec2 offset) {
	return tile_depth[tile_index(local_tile_position(offset))];
}

vec2 load_velocity(ivec2 offset) {
	return tile_velocity[tile_index(local_tile_position(offset))];
}

vec3 rgb_to_ycocg(vec3 rgb) {
	float co = rgb.r - rgb.b;
	float t = rgb.b + co * 0.5;
	float cg = rgb.g - t;
	float y = t + cg * 0.5;
	return vec3(y, co, cg);
}

vec3 ycocg_to_rgb(vec3 v) {
	float t = v.x - v.z * 0.5;
	float g = v.z + t;
	float b = t - v.y * 0.5;
	float r = b + v.y;
	return vec3(r, g, b);
}

vec3 to_working(vec3 rgb) {
	vec3 v = rgb_to_ycocg(sanitize(rgb));
	return v / (1.0 + max(v.x, 0.0));
}

vec3 from_working(vec3 v) {
	v.x = min(v.x, 0.9995);
	vec3 linear_ycocg = v / max(1.0 - v.x, 0.0005);
	return sanitize(ycocg_to_rgb(linear_ycocg));
}

float working_luma(vec3 v) {
	return max(v.x, 0.0);
}

vec3 clip_aabb(vec3 minimum_value, vec3 maximum_value, vec3 history) {
	vec3 center = 0.5 * (minimum_value + maximum_value);
	vec3 extent = max(0.5 * (maximum_value - minimum_value), vec3(0.00001));
	vec3 offset = history - center;
	vec3 unit = abs(offset / extent);
	float max_unit = max(max(unit.x, unit.y), unit.z);
	return max_unit > 1.0 ? center + offset / max_unit : history;
}

vec3 sample_history_bilinear(vec2 uv) {
	return sanitize(textureLod(history_buffer, clamp_uv(uv), 0.0).rgb);
}

// Five-tap bicubic history sampling derived from Filmic SMAA / Unity HDRP.
vec3 sample_history_bicubic(vec2 uv) {
	vec2 sample_pos = clamp_uv(uv) * params.resolution;
	vec2 tc1 = floor(sample_pos - 0.5) + 0.5;
	vec2 f = sample_pos - tc1;
	vec2 f2 = f * f;
	vec2 f3 = f2 * f;
	float c = params.history_sharpening;

	vec2 w0 = -c * f3 + 2.0 * c * f2 - c * f;
	vec2 w1 = (2.0 - c) * f3 - (3.0 - c) * f2 + 1.0;
	vec2 w2 = -(2.0 - c) * f3 + (3.0 - 2.0 * c) * f2 + c * f;
	vec2 w3 = c * f3 - c * f2;
	vec2 w12 = w1 + w2;

	vec2 tc0 = (tc1 - 1.0) * params.inv_resolution;
	vec2 tc3 = (tc1 + 2.0) * params.inv_resolution;
	vec2 tc12 = (tc1 + w2 / max(w12, vec2(EPSILON))) * params.inv_resolution;

	vec3 s0 = sample_history_bilinear(vec2(tc12.x, tc0.y));
	vec3 s1 = sample_history_bilinear(vec2(tc0.x, tc12.y));
	vec3 s2 = sample_history_bilinear(vec2(tc12.x, tc12.y));
	vec3 s3 = sample_history_bilinear(vec2(tc3.x, tc12.y));
	vec3 s4 = sample_history_bilinear(vec2(tc12.x, tc3.y));

	float cw0 = w12.x * w0.y;
	float cw1 = w0.x * w12.y;
	float cw2 = w12.x * w12.y;
	float cw3 = w3.x * w12.y;
	float cw4 = w12.x * w3.y;
	float weight_sum = cw0 + cw1 + cw2 + cw3 + cw4;
	vec3 filtered = (s0 * cw0 + s1 * cw1 + s2 * cw2 + s3 * cw3 + s4 * cw4) / max(weight_sum, EPSILON);

	vec3 sample_min = min(min(s0, s1), min(min(s2, s3), s4));
	vec3 sample_max = max(max(s0, s1), max(max(s2, s3), s4));
	filtered = mix(filtered, clamp(filtered, sample_min, sample_max), params.history_anti_ringing);
	return sanitize(filtered);
}

bool include_neighbour(int x, int y, int quality) {
	if (quality <= 0) {
		return abs(x) + abs(y) <= 1;
	}
	if (quality <= 2) {
		return abs(x) <= 1 && abs(y) <= 1;
	}
	return true;
}

void neighbourhood_statistics(int quality, out vec3 mean, out vec3 deviation, out vec3 minimum_value, out vec3 maximum_value, out float depth_min, out float depth_max) {
	vec3 m1 = vec3(0.0);
	vec3 m2 = vec3(0.0);
	minimum_value = vec3(1e20);
	maximum_value = vec3(-1e20);
	depth_min = 1e20;
	depth_max = -1e20;
	float count = 0.0;

	for (int y = -2; y <= 2; y++) {
		for (int x = -2; x <= 2; x++) {
			if (!include_neighbour(x, y, quality)) {
				continue;
			}
			vec3 value = to_working(load_current(ivec2(x, y)).rgb);
			m1 += value;
			m2 += value * value;
			minimum_value = min(minimum_value, value);
			maximum_value = max(maximum_value, value);
			float d = load_depth(ivec2(x, y));
			depth_min = min(depth_min, d);
			depth_max = max(depth_max, d);
			count += 1.0;
		}
	}
	mean = m1 / max(count, 1.0);
	deviation = sqrt(max(m2 / max(count, 1.0) - mean * mean, vec3(0.0)));
}

bool is_sky_depth(float depth) {
	return depth <= EPSILON;
}

bool current_depth_neighbourhood_is_sky_silhouette(int radius) {
	bool has_sky = false;
	bool has_geometry = false;
	for (int y = -2; y <= 2; y++) {
		for (int x = -2; x <= 2; x++) {
			if (abs(x) > radius || abs(y) > radius) {
				continue;
			}
			float depth = load_depth(ivec2(x, y));
			has_sky = has_sky || is_sky_depth(depth);
			has_geometry = has_geometry || !is_sky_depth(depth);
		}
	}
	return has_sky && has_geometry;
}

bool history_depth_neighbourhood_is_sky_silhouette(ivec2 center, int radius) {
	bool has_sky = false;
	bool has_geometry = false;
	for (int y = -2; y <= 2; y++) {
		for (int x = -2; x <= 2; x++) {
			if (abs(x) > radius || abs(y) > radius) {
				continue;
			}
			ivec2 sample_pixel = clamp_pixel(center + ivec2(x, y));
			float depth = texelFetch(history_depth_buffer, sample_pixel, 0).r;
			has_sky = has_sky || is_sky_depth(depth);
			has_geometry = has_geometry || !is_sky_depth(depth);
		}
	}
	return has_sky && has_geometry;
}

vec2 closest_surface_velocity(int radius) {
	// Godot Forward+ uses reversed Z: the front-most surface has the largest depth.
	float closest_depth = -1.0;
	vec2 velocity = vec2(0.0);
	for (int y = -2; y <= 2; y++) {
		for (int x = -2; x <= 2; x++) {
			if (abs(x) > radius || abs(y) > radius) {
				continue;
			}
			float d = load_depth(ivec2(x, y));
			if (d > closest_depth) {
				closest_depth = d;
				velocity = load_velocity(ivec2(x, y));
			}
		}
	}
	return velocity;
}

void main() {
	populate_tile();

	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, ivec2(params.resolution)))) {
		return;
	}

	vec4 current_sample = load_current(ivec2(0));
	vec3 current_working = to_working(current_sample.rgb);
	float current_depth = load_depth(ivec2(0));
	imageStore(output_depth_buffer, pixel, vec4(current_depth, 0.0, 0.0, 0.0));

	if (params.reset_history > 0.5) {
		imageStore(output_buffer, pixel, vec4(sanitize(current_sample.rgb), current_sample.a));
		imageStore(output_meta_buffer, pixel, vec4(1.0, working_luma(current_working), 0.0, 0.0));
		return;
	}

	int sky_radius = int(clamp(params.sky_edge_radius, 1.0, 2.0) + 0.5);
	bool sky_feature_enabled = params.sky_silhouette_enabled > 0.5;
	bool current_sky_silhouette = sky_feature_enabled && current_depth_neighbourhood_is_sky_silhouette(sky_radius);

	// Preserve the v3.0.4 velocity behavior everywhere else. At a geometry/sky edge,
	// allow the sky sample to follow the neighbouring geometry so the silhouette's
	// history remains attached while the camera or object moves.
	vec2 geometry_velocity = closest_surface_velocity(current_sky_silhouette ? sky_radius : 1);
	vec2 velocity = geometry_velocity;
	if (current_sky_silhouette) {
		velocity = mix(load_velocity(ivec2(0)), geometry_velocity, saturate(params.sky_geometry_motion_attach));
	}

	vec2 uv = (vec2(pixel) + 0.5) * params.inv_resolution;
	vec2 history_uv = uv + velocity;
	bool history_on_screen = all(greaterThanEqual(history_uv, vec2(0.0))) && all(lessThanEqual(history_uv, vec2(1.0)));
	vec2 safe_history_uv = clamp_uv(history_uv);
	ivec2 history_pixel = clamp_pixel(ivec2(safe_history_uv * params.resolution));
	float history_depth = texelFetch(history_depth_buffer, history_pixel, 0).r;
	bool history_sky_silhouette = sky_feature_enabled && history_depth_neighbourhood_is_sky_silhouette(history_pixel, sky_radius);
	bool sky_silhouette = sky_feature_enabled && (current_sky_silhouette || history_sky_silhouette);

	int quality = int(clamp(params.quality, 0.0, 3.0) + 0.5);
	vec3 history_rgb = quality == 0 ? sample_history_bilinear(safe_history_uv) : sample_history_bicubic(safe_history_uv);
	if (sky_silhouette && params.sky_sharpen_suppression > 0.0 && quality > 0) {
		vec3 stable_history = sample_history_bilinear(safe_history_uv);
		history_rgb = mix(history_rgb, stable_history, saturate(params.sky_sharpen_suppression));
	}
	vec3 history_working = to_working(history_rgb);
	vec2 history_meta = texelFetch(history_meta_buffer, history_pixel, 0).rg;
	float previous_count = max(history_meta.x, 0.0);
	float previous_luma = max(history_meta.y, 0.0);

	vec3 mean;
	vec3 deviation;
	vec3 neighbourhood_min;
	vec3 neighbourhood_max;
	float depth_min;
	float depth_max;
	neighbourhood_statistics(quality, mean, deviation, neighbourhood_min, neighbourhood_max, depth_min, depth_max);

	float motion_pixels = length(velocity * params.resolution);
	float motion_factor = saturate(motion_pixels / max(params.motion_speed_limit, 0.01));
	float spatial_contrast = (neighbourhood_max.x - neighbourhood_min.x) / max(mean.x, 0.05);
	float temporal_contrast = abs(current_working.x - previous_luma) / max(max(current_working.x, previous_luma), 0.05);

	// Unity HDRP-style anti-flicker: widen the variance box on stationary, high-contrast
	// pixels, but tighten it again under motion to limit ghost trails.
	float localized_anti_flicker = params.anti_flicker * mix(2.25, 0.8, saturate(motion_pixels * 0.5));
	float gamma = params.variance_clip_gamma;
	gamma += localized_anti_flicker * smoothstep(0.04, 0.25, temporal_contrast) * saturate(spatial_contrast);
	gamma = mix(gamma, 0.75, saturate(motion_pixels / 50.0));

	vec3 box_min = mean - deviation * gamma;
	vec3 box_max = mean + deviation * gamma;
	vec3 neighbourhood_range = neighbourhood_max - neighbourhood_min;
	vec3 expansion = neighbourhood_range * (0.05 + params.anti_flicker * 0.05);
	box_min = max(box_min, neighbourhood_min - expansion);
	box_max = min(box_max, neighbourhood_max + expansion);
	if (sky_silhouette) {
		// HDRI and geometry can be extremely different in luminance. Expand only this
		// special edge's clip box so the accumulated silhouette is not snapped back
		// and forth between the two identities every frame.
		float clip_extra = max(params.sky_clip_relaxation - 1.0, 0.0) * 0.125;
		box_min = min(box_min, neighbourhood_min - neighbourhood_range * clip_extra);
		box_max = max(box_max, neighbourhood_max + neighbourhood_range * clip_extra);
	}

	vec3 clipped_history = clip_aabb(box_min, box_max, history_working);
	float box_size = max(length(box_max - box_min), 0.01);
	float rectification = saturate(length(history_working - clipped_history) / box_size * params.history_rejection_strength);
	if (sky_silhouette) {
		rectification /= max(params.sky_clip_relaxation, 1.0);
	}

	bool current_sky = is_sky_depth(current_depth);
	bool history_sky = is_sky_depth(history_depth);
	bool sky_transition = current_sky != history_sky;
	float depth_reject = sky_transition ? 1.0 : 0.0;
	if (sky_transition && sky_silhouette) {
		depth_reject = saturate(params.sky_depth_rejection);
	}
	if (!current_sky && !history_sky) {
		float outside_range = max(max(depth_min - history_depth, history_depth - depth_max), 0.0);
		float depth_margin = max(params.depth_rejection, (depth_max - depth_min) * 0.1);
		depth_margin *= 1.0 + min(motion_pixels, 8.0) * 0.25;
		depth_reject = max(depth_reject, smoothstep(depth_margin, depth_margin * 2.0 + EPSILON, outside_range));
	}

	vec2 previous_velocity = imageLoad(last_velocity_buffer, history_pixel).xy;
	if (any(isnan(previous_velocity)) || any(isinf(previous_velocity))) {
		previous_velocity = vec2(0.0);
	}
	float velocity_delta_pixels = length((previous_velocity - velocity) * params.resolution);
	float velocity_reject = smoothstep(params.velocity_rejection, params.velocity_rejection * 2.0, velocity_delta_pixels) * params.speed_rejection_strength;
	if (sky_silhouette) {
		velocity_reject *= saturate(params.sky_velocity_rejection);
	}

	float maximum_frame_weight = 1.0 - 1.0 / max(params.max_history_frames, 2.0);
	float history_cap = min(params.history_weight, maximum_frame_weight);
	float count_weight = previous_count / max(previous_count + 1.0, 1.0);
	float history_weight = min(history_cap, count_weight);
	float motion_cap = min(history_cap, params.motion_history_weight);
	history_weight = mix(history_weight, min(history_weight, motion_cap), motion_factor);
	history_weight *= (1.0 - depth_reject) * (1.0 - velocity_reject);
	history_weight *= 1.0 - rectification * 0.85;
	if (sky_silhouette && history_on_screen && previous_count >= 0.5) {
		float sky_validity = (1.0 - depth_reject) * (1.0 - velocity_reject);
		history_weight = max(history_weight, saturate(params.sky_history_floor) * sky_validity);
	}

	float stationary_edge_lock = params.anti_flicker * saturate(spatial_contrast) * (1.0 - motion_factor) * (1.0 - depth_reject) * (1.0 - velocity_reject) * (1.0 - rectification);
	history_weight = mix(history_weight, history_cap, saturate(stationary_edge_lock * 0.35));

	if (!history_on_screen || previous_count < 0.5) {
		history_weight = 0.0;
	}

	vec3 resolved_working = mix(current_working, clipped_history, saturate(history_weight));
	vec3 resolved_rgb = from_working(resolved_working);

	float validity = float(history_on_screen) * (1.0 - depth_reject) * (1.0 - velocity_reject);
	float new_count = validity > 0.25 ? min(previous_count + 1.0, params.max_history_frames) : 1.0;
	new_count = mix(new_count, max(1.0, previous_count * 0.5), saturate(rectification * 1.25));

	imageStore(output_buffer, pixel, vec4(resolved_rgb, current_sample.a));
	imageStore(output_meta_buffer, pixel, vec4(new_count, working_luma(resolved_working), 0.0, 0.0));
}
