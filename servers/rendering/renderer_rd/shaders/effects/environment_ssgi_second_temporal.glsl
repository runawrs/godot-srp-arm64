#[compute]
#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）
#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(set = 0, binding = 0) uniform sampler2D temporal_gi;
layout(set = 0, binding = 1) uniform sampler2D denoised_gi;
layout(set = 0, binding = 2) uniform sampler2D previous_second;
layout(set = 0, binding = 3) uniform sampler2D previous_meta;
layout(set = 0, binding = 4) uniform sampler2D velocity_buffer;
layout(set = 0, binding = 5) uniform sampler2D linear_depth;
layout(set = 0, binding = 6) uniform sampler2D material_normal;
layout(set = 0, binding = 7) uniform sampler2D temporal_moments;
layout(set = 0, binding = 8) uniform sampler2D bootstrap_info;
layout(set = 0, binding = 9) uniform sampler2D hit_data;
layout(rgba16f, set = 0, binding = 10) uniform restrict writeonly image2D output_second;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	float denoise_strength;
	float history_weight;
	float motion_history_weight;
	float depth_rejection;
	float normal_rejection;
	float velocity_scale;
	float motion_start_pixels;
	float motion_full_pixels;
	float history_ramp_frames;
	float change_threshold;
	uint enabled;
	uint history_valid;
	uint low_frequency_mode;
	uint hold_last_on_miss;
	float miss_decay;
	uint soft_invalid_hold;
} params;

// [中文说明] 第二层时域的输入已经完成空间降噪。
// Meta 邻域只做表面验证，历史 GI 始终从精确 previous_uv 采样；轻微验证失败采用短暂 Hold Last，而不是硬切当前帧。
vec3 decode_oct(vec2 e) {
	vec2 f = e * 2.0 - 1.0;
	vec3 n = vec3(f, 1.0 - abs(f.x) - abs(f.y));
	float t = max(-n.z, 0.0);
	n.xy += vec2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
	return normalize(n);
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) return;
	vec4 current = mix(texelFetch(temporal_gi, pixel, 0), texelFetch(denoised_gi, pixel, 0), clamp(params.denoise_strength, 0.0, 1.0));
	if (params.enabled == 0u || params.history_valid == 0u) {
		imageStore(output_second, pixel, current);
		return;
	}
	float depth = texelFetch(linear_depth, pixel, 0).r;
	if (depth >= 65000.0) { imageStore(output_second, pixel, vec4(0.0)); return; }
	vec3 normal = normalize(texelFetch(material_normal, pixel, 0).xyz * 2.0 - 1.0);
	vec2 velocity = texelFetch(velocity_buffer, pixel, 0).xy * params.velocity_scale;
	if (any(greaterThan(abs(velocity), vec2(0.999)))) velocity = vec2(0.0);
	vec2 uv = (vec2(pixel) + 0.5) / vec2(params.screen_size);
	vec2 previous_uv = uv + velocity;
	bool uv_valid = all(greaterThan(previous_uv, vec2(0.0))) && all(lessThan(previous_uv, vec2(1.0)));
	if (!uv_valid) {
		imageStore(output_second, pixel, current);
		return;
	}

	vec4 history = textureLod(previous_second, previous_uv, 0.0);
	bool history_finite = !any(isnan(history)) && !any(isinf(history));
	if (!history_finite) {
		imageStore(output_second, pixel, current);
		return;
	}

	// 用真实 Meta 像素做 2x2 接收表面检查，避免双线性深度在轮廓处制造不存在的中间值。
	bool strict_surface_valid = false;
	bool soft_surface_valid = false;
	ivec2 history_center = clamp(ivec2(floor(previous_uv * vec2(params.screen_size))), ivec2(0), params.screen_size - 1);
	float soft_depth_limit = max(params.depth_rejection * 4.0, params.depth_rejection + 0.02);
	float soft_normal_limit = max(params.normal_rejection - 0.25, 0.0);
	for (int y = -1; y <= 1; y++) {
		for (int x = -1; x <= 1; x++) {
			ivec2 candidate_pixel = clamp(history_center + ivec2(x, y), ivec2(0), params.screen_size - 1);
			vec4 meta = texelFetch(previous_meta, candidate_pixel, 0);
			if (meta.x <= 0.0) continue;
			float relative_depth = abs(meta.x - depth) / max(max(meta.x, depth), 0.001);
			float normal_match = dot(decode_oct(meta.zw), normal);
			strict_surface_valid = strict_surface_valid || (relative_depth <= params.depth_rejection && normal_match >= params.normal_rejection);
			soft_surface_valid = soft_surface_valid || (relative_depth <= soft_depth_limit && normal_match >= soft_normal_limit);
		}
	}

	float motion_pixels = length(velocity * vec2(params.screen_size));
	float motion = smoothstep(params.motion_start_pixels, max(params.motion_full_pixels, params.motion_start_pixels + 0.001), motion_pixels);
	vec4 hit_summary_value = texelFetch(hit_data, pixel, 0);
	float average_confidence = clamp(hit_summary_value.r, 0.0, 1.0);
	float hit_coverage = clamp(hit_summary_value.b, 0.0, 1.0);
	float max_confidence = clamp(hit_summary_value.a, 0.0, 1.0);
	float sample_quality = clamp(hit_coverage * 0.75 + average_confidence * 0.25, 0.0, 1.0);
	bool current_miss = hit_coverage <= 0.0001 || max_confidence <= 0.0001;
	bool allow_soft_hold = params.soft_invalid_hold != 0u && soft_surface_valid;

	const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);
	float current_luma = dot(max(current.rgb, vec3(0.0)), LUMA);
	float history_luma = dot(max(history.rgb, vec3(0.0)), LUMA);
	float collapse_ratio = max(history_luma - current_luma, 0.0) / max(history_luma, 0.05);
	float radiance_collapse = smoothstep(0.15, 0.75, collapse_ratio);
	float low_quality = 1.0 - smoothstep(0.35, 0.80, sample_quality);
	float collapse_hold = radiance_collapse * (1.0 - smoothstep(0.55, 0.90, sample_quality));
	float age = max(texelFetch(temporal_moments, pixel, 0).w, 1.0);
	float mature_history = smoothstep(2.0, max(params.history_ramp_frames, 8.0), age);
	float hold_strength = params.hold_last_on_miss != 0u ? max(low_quality, collapse_hold) * mature_history : 0.0;

	// 第二层直接读取多射线 Coverage/Confidence。完全 Miss 或低质量失配才 Hold，
	// 不再因为任意一条射线 Bootstrap 失败就把历史权重压到 0.5。
	bool soft_hold_needed = allow_soft_hold && (current_miss || hold_strength > 0.50);
	if ((current_miss || soft_hold_needed) && params.hold_last_on_miss != 0u && (strict_surface_valid || allow_soft_hold)) {
		float decay = clamp(params.miss_decay, 0.0, 1.0);
		if (!strict_surface_valid) {
			decay = min(decay, 0.94);
		}
		decay = mix(decay, min(decay, clamp(params.motion_history_weight, 0.0, 1.0)), motion);
		vec4 held;
		held.rgb = mix(current.rgb, max(history.rgb, vec3(0.0)), decay);
		held.a = mix(clamp(current.a, 0.0, 1.0), clamp(history.a, 0.0, 1.0), decay);
		imageStore(output_second, pixel, held);
		return;
	}

	if (!strict_surface_valid) {
		imageStore(output_second, pixel, current);
		return;
	}

	float desired_weight = mix(params.history_weight, params.motion_history_weight, motion);
	float ramp = smoothstep(0.0, 1.0, age / max(params.history_ramp_frames, 1.0));
	float weight = min(desired_weight, mix(0.45, desired_weight, ramp));
	weight = mix(weight, max(desired_weight, 0.995), clamp(hold_strength, 0.0, 1.0));

	if (params.low_frequency_mode != 0u) {
		float relative_change = abs(current_luma - history_luma) / max(max(current_luma, history_luma), 0.05);
		float change = smoothstep(params.change_threshold, max(params.change_threshold * 3.0, params.change_threshold + 0.001), relative_change);
		// 低质量采样的亮度塌陷不是可信的场景变化，不能反过来主动丢弃历史。
		float change_acceptance = change * sample_quality * (1.0 - clamp(hold_strength, 0.0, 1.0));
		weight = mix(weight, min(weight, 0.25), change_acceptance);
	}
	imageStore(output_second, pixel, mix(current, history, clamp(weight, 0.0, 0.999)));
}
