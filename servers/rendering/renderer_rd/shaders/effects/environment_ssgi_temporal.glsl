#[compute]
#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）
#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(set = 0, binding = 0) uniform sampler2D current_gi;
layout(set = 0, binding = 1) uniform sampler2D previous_color;
layout(set = 0, binding = 2) uniform sampler2D previous_meta;
layout(set = 0, binding = 3) uniform sampler2D previous_moments;
layout(set = 0, binding = 4) uniform sampler2D velocity_buffer;
layout(set = 0, binding = 5) uniform sampler2D linear_depth;
layout(set = 0, binding = 6) uniform sampler2D material_normal;
layout(set = 0, binding = 7) uniform sampler2D material_orm;
layout(set = 0, binding = 8) uniform sampler2D hit_data;
layout(set = 0, binding = 9) uniform sampler2D bootstrap_info;
layout(rgba16f, set = 0, binding = 10) uniform restrict writeonly image2D output_color;
layout(rgba16f, set = 0, binding = 11) uniform restrict writeonly image2D output_meta;
layout(rgba16f, set = 0, binding = 12) uniform restrict writeonly image2D output_moments;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	float static_history_weight;
	float motion_history_weight;
	float miss_decay;
	float depth_rejection;
	float normal_rejection;
	float roughness_rejection;
	float velocity_scale;
	float max_history_frames;
	float variance_clip_gamma;
	float history_ramp_frames;
	float bootstrap_initial_current_weight;
	float bootstrap_emissive_clamp;
	float bootstrap_frames;
	float motion_start_pixels;
	float motion_full_pixels;
	float motion_clip_relaxation;
	uint temporal_enabled;
	uint history_valid;
	uint search_radius;
	uint bootstrap_enabled;
	uint hold_last_on_miss;
	uint soft_invalid_hold;
} params;

// [中文说明] 第一层历史绑定接收表面。当前射线临时 Miss 或轻微重投影失败时，
// 只延续精确 previous_uv 上的历史颜色并缓慢衰减；邻域仅用于验证接收表面，绝不搬运邻居 GI。
const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);

vec3 rgb_to_ycocg(vec3 rgb) {
	return vec3(dot(rgb, vec3(0.25, 0.5, 0.25)), dot(rgb, vec3(0.5, 0.0, -0.5)), dot(rgb, vec3(-0.25, 0.5, -0.25)));
}
vec3 ycocg_to_rgb(vec3 v) {
	return vec3(v.x + v.y - v.z, v.x + v.z, v.x - v.y - v.z);
}
vec2 encode_oct(vec3 n) {
	n /= abs(n.x) + abs(n.y) + abs(n.z);
	vec2 e = n.xy;
	if (n.z < 0.0) e = (1.0 - abs(e.yx)) * sign(e.xy);
	return e * 0.5 + 0.5;
}
vec3 decode_oct(vec2 e) {
	vec2 f = e * 2.0 - 1.0;
	vec3 n = vec3(f, 1.0 - abs(f.x) - abs(f.y));
	float t = max(-n.z, 0.0);
	n.xy += vec2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
	return normalize(n);
}
vec3 normal_at(ivec2 pixel) {
	return normalize(texelFetch(material_normal, pixel, 0).xyz * 2.0 - 1.0);
}
vec3 clamp_to_luminance(vec3 value, float maximum_luma) {
	value = max(value, vec3(0.0));
	float luma = dot(value, LUMA);
	if (luma > maximum_luma) {
		value *= maximum_luma / max(luma, 0.0001);
	}
	return value;
}

vec3 clip_aabb(vec3 h, vec3 lo, vec3 hi) {
	vec3 c = 0.5 * (lo + hi);
	vec3 e = max(0.5 * (hi - lo), vec3(0.0001));
	vec3 o = h - c;
	float m = max(abs(o.x / e.x), max(abs(o.y / e.y), abs(o.z / e.z)));
	return m > 1.0 ? c + o / m : h;
}

void neighborhood_stats(ivec2 pixel, out vec3 mean, out vec3 variance, out vec3 lo, out vec3 hi, out float visibility_min, out float visibility_max) {
	vec3 m1 = vec3(0.0);
	vec3 m2 = vec3(0.0);
	lo = vec3(65504.0);
	hi = vec3(-65504.0);
	visibility_min = 1.0;
	visibility_max = 0.0;
	float count = 0.0;
	for (int y = -1; y <= 1; y++) {
		for (int x = -1; x <= 1; x++) {
			ivec2 p = clamp(pixel + ivec2(x, y), ivec2(0), params.screen_size - 1);
			vec4 sample_value = texelFetch(current_gi, p, 0);
			vec3 w = rgb_to_ycocg(max(sample_value.rgb, vec3(0.0)));
			m1 += w;
			m2 += w * w;
			lo = min(lo, w);
			hi = max(hi, w);
			visibility_min = min(visibility_min, sample_value.a);
			visibility_max = max(visibility_max, sample_value.a);
			count += 1.0;
		}
	}
	mean = m1 / count;
	variance = max(m2 / count - mean * mean, vec3(0.0));
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) return;
	vec2 uv = (vec2(pixel) + 0.5) / vec2(params.screen_size);
	vec4 current = texelFetch(current_gi, pixel, 0);
	float depth = texelFetch(linear_depth, pixel, 0).r;
	vec3 normal = normal_at(pixel);
	float roughness = texelFetch(material_orm, pixel, 0).g;
	if (depth >= 65000.0) {
		imageStore(output_color, pixel, vec4(0.0));
		imageStore(output_meta, pixel, vec4(0.0));
		imageStore(output_moments, pixel, vec4(0.0));
		return;
	}

	vec2 velocity = texelFetch(velocity_buffer, pixel, 0).xy * params.velocity_scale;
	if (any(greaterThan(abs(velocity), vec2(0.999)))) velocity = vec2(0.0);
	vec2 base_previous_uv = uv + velocity;
	bool history_uv_valid = params.temporal_enabled != 0u && params.history_valid != 0u &&
		all(greaterThan(base_previous_uv, vec2(0.0))) && all(lessThan(base_previous_uv, vec2(1.0)));

	// Meta 邻域只负责判断 previous_uv 附近是否仍是同一个接收表面。
	// 历史颜色和 Moments 始终从精确 previous_uv 采样，避免 GI 横向“爬行”。
	bool strict_surface_valid = false;
	bool soft_surface_valid = false;
	if (history_uv_valid) {
		int strict_radius = int(clamp(params.search_radius, 0u, 2u));
		int validation_radius = max(strict_radius, 1);
		ivec2 history_center = clamp(ivec2(floor(base_previous_uv * vec2(params.screen_size))), ivec2(0), params.screen_size - 1);
		float soft_depth_limit = max(params.depth_rejection * 4.0, params.depth_rejection + 0.02);
		float soft_normal_limit = max(params.normal_rejection - 0.25, 0.0);
		float soft_roughness_limit = max(params.roughness_rejection * 3.0, params.roughness_rejection + 0.10);
		for (int y = -2; y <= 2; y++) {
			for (int x = -2; x <= 2; x++) {
				if (abs(x) > validation_radius || abs(y) > validation_radius) continue;
				ivec2 candidate_pixel = clamp(history_center + ivec2(x, y), ivec2(0), params.screen_size - 1);
				vec4 candidate = texelFetch(previous_meta, candidate_pixel, 0);
				if (candidate.x <= 0.0) continue;
				float relative_depth = abs(candidate.x - depth) / max(max(candidate.x, depth), 0.001);
				float normal_match = dot(decode_oct(candidate.zw), normal);
				float roughness_delta = abs(candidate.y - roughness);
				bool strict_match = abs(x) <= strict_radius && abs(y) <= strict_radius &&
					relative_depth <= params.depth_rejection && normal_match >= params.normal_rejection && roughness_delta <= params.roughness_rejection;
				bool soft_match = relative_depth <= soft_depth_limit && normal_match >= soft_normal_limit && roughness_delta <= soft_roughness_limit;
				strict_surface_valid = strict_surface_valid || strict_match;
				soft_surface_valid = soft_surface_valid || soft_match;
			}
		}
	}

	vec4 history = history_uv_valid ? textureLod(previous_color, base_previous_uv, 0.0) : vec4(0.0);
	vec4 old_moments = history_uv_valid ? textureLod(previous_moments, base_previous_uv, 0.0) : vec4(0.0);
	bool history_finite = !any(isnan(history)) && !any(isinf(history)) && !any(isnan(old_moments)) && !any(isinf(old_moments));
	bool history_initialized = history_uv_valid && history_finite && old_moments.w > 0.5;
	bool strict_history_valid = history_initialized && strict_surface_valid;
	bool soft_history_valid = history_initialized && soft_surface_valid;

	vec3 mean, variance, lo, hi;
	float visibility_min, visibility_max;
	neighborhood_stats(pixel, mean, variance, lo, hi, visibility_min, visibility_max);
	vec4 bootstrap = texelFetch(bootstrap_info, pixel, 0);
	vec3 seed = max(bootstrap.rgb, vec3(0.0));
	// Bootstrap A 现在是 0..1 的“命中源历史失败射线比例”，不再是任意一条失败就置 1。
	float bootstrap_failure_ratio = params.bootstrap_enabled != 0u ? clamp(bootstrap.a, 0.0, 1.0) : 0.0;
	float seed_luma = dot(seed, LUMA);
	float neighborhood_luma = max(mean.x, 0.0);
	float bootstrap_luma_limit = max(seed_luma * max(params.bootstrap_emissive_clamp, 1.0), neighborhood_luma * 1.5 + 0.02);
	vec3 clamped_current_rgb = clamp_to_luminance(current.rgb, bootstrap_luma_limit);
	float initial_current_weight = clamp(params.bootstrap_initial_current_weight, 0.0, 1.0);
	float old_age = history_initialized ? max(old_moments.w, 1.0) : 1.0;
	float bootstrap_maturity = history_initialized ? clamp(old_age / max(params.bootstrap_frames, 1.0), 0.0, 1.0) : 0.0;

	vec4 hit_summary_value = texelFetch(hit_data, pixel, 0);
	float average_confidence = clamp(hit_summary_value.r, 0.0, 1.0);
	float hit_coverage = clamp(hit_summary_value.b, 0.0, 1.0);
	float max_confidence = clamp(hit_summary_value.a, 0.0, 1.0);
	// Coverage 比单条最大命中更能反映多射线结果是否可靠。
	float sample_quality = clamp(hit_coverage * 0.75 + average_confidence * 0.25, 0.0, 1.0);
	bool current_miss = hit_coverage <= 0.0001 || max_confidence <= 0.0001;

	vec4 current_for_temporal = current;
	if (params.bootstrap_enabled != 0u) {
		float bootstrap_need = max(bootstrap_failure_ratio, 1.0 - bootstrap_maturity);
		float current_acceptance = mix(1.0, initial_current_weight, clamp(bootstrap_need, 0.0, 1.0));
		current_for_temporal.rgb = mix(seed, clamped_current_rgb, current_acceptance);
	}

	float motion_pixels = length(velocity * vec2(params.screen_size));
	float motion = smoothstep(params.motion_start_pixels, max(params.motion_full_pixels, params.motion_start_pixels + 0.001), motion_pixels);
	float current_luma = dot(max(current_for_temporal.rgb, vec3(0.0)), LUMA);
	float history_luma = dot(max(history.rgb, vec3(0.0)), LUMA);
	float collapse_ratio = max(history_luma - current_luma, 0.0) / max(history_luma, 0.05);
	float radiance_collapse = smoothstep(0.15, 0.75, collapse_ratio);
	float low_quality = 1.0 - smoothstep(0.35, 0.80, sample_quality);
	// 高质量命中发生真实亮度变化时必须允许更新；只有低质量命中塌陷才保护历史。
	float collapse_hold = radiance_collapse * (1.0 - smoothstep(0.55, 0.90, sample_quality));
	float mature_history = history_initialized ? smoothstep(2.0, max(params.history_ramp_frames, 8.0), old_age) : 0.0;
	float quality_hold = params.hold_last_on_miss != 0u ? max(low_quality, collapse_hold) * mature_history : 0.0;

	vec4 result = current_for_temporal;
	vec4 moments = vec4(0.0);

	bool allow_soft_hold = params.soft_invalid_hold != 0u && soft_history_valid;
	bool soft_hold_needed = params.hold_last_on_miss != 0u && allow_soft_hold && (current_miss || quality_hold > 0.50);
	if ((current_miss || soft_hold_needed) && params.hold_last_on_miss != 0u && history_initialized && (strict_history_valid || allow_soft_hold)) {
		// 完全 Miss 使用用户的 Miss Decay；轻微表面失配上限较低，避免把旧 GI 拖过真实轮廓。
		float decay = clamp(params.miss_decay, 0.0, 1.0);
		if (!strict_history_valid) {
			decay = min(decay, 0.94);
		}
		decay = mix(decay, min(decay, clamp(params.motion_history_weight, 0.0, 1.0)), motion);
		float hold_luma_limit = max(bootstrap_luma_limit * 2.0, max(history_luma, neighborhood_luma) * 4.0 + 0.05);
		vec3 held_history = clamp_to_luminance(history.rgb, hold_luma_limit);
		result.rgb = mix(current_for_temporal.rgb, held_history, decay);
		// Alpha 是可见性；Miss 时向当前可见性恢复，绝不能直接乘到 0。
		result.a = mix(clamp(current_for_temporal.a, 0.0, 1.0), clamp(history.a, 0.0, 1.0), decay);
		float result_luma = dot(max(result.rgb, vec3(0.0)), LUMA);
		moments.x = mix(result_luma, old_moments.x, decay);
		moments.y = mix(result_luma * result_luma, old_moments.y, decay);
		moments.z = max(moments.y - moments.x * moments.x, 0.000001);
		moments.w = max(old_age - (1.0 - decay), 1.0);
	} else if (strict_history_valid) {
		// 低覆盖率/低置信度命中时，当前 3x3 噪声不能把成熟历史强行裁掉。
		float hold_strength = clamp(quality_hold, 0.0, 1.0);
		float clip_scale = mix(1.0, max(params.motion_clip_relaxation, 1.0), motion);
		clip_scale *= mix(1.0, 8.0, hold_strength);
		vec3 sigma = sqrt(variance) * params.variance_clip_gamma * clip_scale + vec3(0.01);
		vec3 clipped_working = clip_aabb(rgb_to_ycocg(max(history.rgb, vec3(0.0))), mean - sigma, mean + sigma);
		vec3 clipped_history = max(ycocg_to_rgb(clipped_working), vec3(0.0));
		// Hold 强时逐渐绕过当前帧包围盒，但仍只使用精确重投影历史，不搬运邻居颜色。
		clipped_history = mix(clipped_history, max(history.rgb, vec3(0.0)), hold_strength);
		float clipped_visibility = clamp(history.a, visibility_min - 0.1 * clip_scale, visibility_max + 0.1 * clip_scale);
		float history_visibility = mix(clipped_visibility, clamp(history.a, 0.0, 1.0), hold_strength);

		float desired_weight = mix(params.static_history_weight, params.motion_history_weight, motion);
		float ramp = smoothstep(0.0, 1.0, old_age / max(params.history_ramp_frames, 1.0));
		float weight = min(desired_weight, mix(0.50, desired_weight, ramp));
		float protected_weight = max(desired_weight, 0.995);
		weight = mix(weight, protected_weight, hold_strength);
		weight = clamp(weight, 0.0, 0.999);

		result.rgb = mix(current_for_temporal.rgb, clipped_history, weight);
		result.a = mix(current_for_temporal.a, history_visibility, weight);
		moments.x = mix(current_luma, old_moments.x, weight);
		moments.y = mix(current_luma * current_luma, old_moments.y, weight);
		moments.z = max(moments.y - moments.x * moments.x, 0.000001);
		// 失败比例只降低年龄增长速度，不再把几十帧历史每帧重置为 1。
		float age_gain = max(0.05, 1.0 - bootstrap_failure_ratio * 0.90);
		moments.w = min(old_age + age_gain, params.max_history_frames);
	}

	// 没有可延续历史、或者当前命中但历史表面不可信：从当前帧/Bootstrap 正常启动。
	if (moments.w <= 0.5) {
		result = current;
		if (params.bootstrap_enabled != 0u) {
			result.rgb = mix(seed, clamped_current_rgb, initial_current_weight);
		}
		float result_luma = dot(max(result.rgb, vec3(0.0)), LUMA);
		moments = vec4(result_luma, result_luma * result_luma, max(dot(variance, vec3(1.0 / 3.0)), 0.000001), 1.0);
	}

	if (params.temporal_enabled == 0u) {
		result = current;
		float result_luma = dot(max(result.rgb, vec3(0.0)), LUMA);
		moments = vec4(result_luma, result_luma * result_luma, max(dot(variance, vec3(1.0 / 3.0)), 0.000001), 1.0);
	}
	imageStore(output_color, pixel, result);
	imageStore(output_meta, pixel, vec4(depth, roughness, encode_oct(normal)));
	imageStore(output_moments, pixel, moments);
}
