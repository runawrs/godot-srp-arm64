/**************************************************************************/
/*  environment_ssgi_settings.h                                          */
/**************************************************************************/
/* HDRP-inspired, hit-reprojected screen-space diffuse GI debug branch.   */
/**************************************************************************/
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#pragma once

#include "core/os/mutex.h"
#include "core/templates/hash_map.h"
#include "core/templates/rid.h"

// [中文说明] 该结构只保存 HDRP 思路 SSGI 的参数，不改变 TAA 或 Godot 原生 SSR。
struct EnvironmentSSGISettings {
	bool enabled = false;

	// [中文说明] 屏幕空间追踪阶段只生成命中位置与置信度，辐射会在后续阶段解析。
	// Screen-space ray trace. One ray preserves the original sparse temporal path.
	// Values from 2 to 8 trace independent low-discrepancy directions and average
	// their resolved radiance before temporal accumulation. Cost scales nearly linearly.
	int ray_count = 1;
	int max_steps = 48;
	float max_distance = 24.0f;
	float step_length = 0.30f;
	float thickness = 0.28f;
	float contact_bias = 0.04f;
	float edge_fade = 0.05f;
	float far_fade_start = 0.72f;
	float bounce_clamp = 3.0f;
	float environment_contribution = 0.30f;
	float emission_contribution = 0.75f;

	// The trace stores a hit UV first. Radiance is resolved afterwards from the
	// previous diffuse color pyramid using the hit surface motion vector.
	bool hit_reprojection_enabled = true;
	float hit_velocity_scale = 1.0f;
	float hit_depth_rejection = 0.045f;
	float hit_normal_rejection = 0.72f;
	float radiance_mip = 1.0f;
	bool current_frame_fallback = true;

	// A small edge-aware prefilter is deliberately placed before receiver
	// temporal accumulation. This lets the temporal history store prefiltered
	// sparse particles instead of raw single-pixel impulses.
	bool prefilter_enabled = true;
	int prefilter_radius = 1;
	float prefilter_strength = 1.0f;
	float prefilter_depth_sigma = 0.04f;
	float prefilter_normal_power = 24.0f;
	float prefilter_roughness_response = 5.0f;

	// [中文说明] 第一层时域历史绑定在接收表面；离开视口或几何验证失败时历史立即失效。
	// Receiver-surface temporal history.
	bool temporal_enabled = true;
	// A/B switch: when disabled, receiver temporal uses the legacy strict-history path.
	bool temporal_hold_last_on_miss = true;
	// Allows a relaxed receiver-surface validation only while the current ray is a Miss.
	bool temporal_soft_invalid_hold = true;
	float history_weight = 0.975f;
	float miss_decay = 0.985f;
	float depth_rejection = 0.035f;
	float normal_rejection = 0.78f;
	float roughness_rejection = 0.22f;
	float motion_response = 0.0f; // Retained for old resource compatibility.
	float velocity_scale = 1.0f;
	float max_history_frames = 96.0f;
	float variance_clip_gamma = 2.25f;
	float motion_history_weight = 0.90f;
	float history_ramp_frames = 16.0f;
	float motion_start_pixels = 0.25f;
	float motion_full_pixels = 3.0f;
	float motion_clip_relaxation = 3.0f;
	int history_search_radius = 1;

	// Conservative initialization for receiver disocclusion and hit-radiance history loss.
	bool bootstrap_enabled = true;
	float bootstrap_initial_current_weight = 0.20f;
	float bootstrap_emissive_clamp = 2.0f;
	float bootstrap_frames = 8.0f;

	// Spatial diffuse denoiser after the first temporal stage.
	int denoise_iterations = 2;
	float denoise_depth_sigma = 0.035f;
	float denoise_normal_power = 48.0f;
	float denoise_luminance_sigma = 2.0f;
	float denoise_roughness_response = 8.0f;
	float denoise_strength = 1.0f;

	// [中文说明] 第二层时域接收空间降噪后的结果，用于测试“先降噪、再进入低频历史”。
	// Optional low-frequency temporal pass. Its input is the already spatially
	// denoised signal, which makes the second history behave like a stable diffuse
	// lighting cache rather than a history of raw Monte-Carlo particles.
	bool second_temporal_enabled = true;
	// Separate A/B switch because the second temporal pass can otherwise hide first-pass changes.
	bool second_hold_last_on_miss = true;
	float second_history_weight = 0.90f;
	float second_miss_decay = 0.96f;
	bool second_low_frequency_mode = true;
	float second_change_threshold = 0.20f;

	// Indirect visibility. This does not edit light shadow maps. It subtracts a
	// conservative estimate of ambient/indirect fill and therefore can deepen
	// shadowed corners in a way that visually resembles HDRP SSGI + AO.
	bool ao_enabled = true;
	float ao_radius = 1.5f;
	float ao_strength = 0.70f;
	float ao_existing_light_influence = 0.20f;

	float intensity = 0.75f;
	float max_added_luminance = 2.0f;
	float indirect_saturation = 1.0f;
	float material_ao_strength = 0.75f;

	float camera_cut_distance = 1.5f;
	float camera_cut_angle_degrees = 25.0f;
	int debug_view = 0;
};

class EnvironmentSSGISettingsRegistry {
	static Mutex &_mutex() {
		static Mutex mutex;
		return mutex;
	}
	static HashMap<RID, EnvironmentSSGISettings> &_settings() {
		static HashMap<RID, EnvironmentSSGISettings> settings;
		return settings;
	}

public:
	static void set(const RID &p_environment, const EnvironmentSSGISettings &p_settings) {
		if (p_environment.is_null()) {
			return;
		}
		MutexLock lock(_mutex());
		_settings().insert(p_environment, p_settings);
	}
	static EnvironmentSSGISettings get(const RID &p_environment) {
		MutexLock lock(_mutex());
		const EnvironmentSSGISettings *settings = _settings().getptr(p_environment);
		return settings ? *settings : EnvironmentSSGISettings();
	}
	static void erase(const RID &p_environment) {
		if (p_environment.is_null()) {
			return;
		}
		MutexLock lock(_mutex());
		_settings().erase(p_environment);
	}
};
