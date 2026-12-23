/**************************************************************************/
/*  better_ssr_settings.h                                                 */
/**************************************************************************/
/* Shared settings registry for the Better SSR renderer.                  */
/**************************************************************************/
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#pragma once

#include "core/os/mutex.h"
#include "core/templates/hash_map.h"
#include "core/templates/rid.h"

struct BetterSSRSettings {
	bool enabled = false;

	int max_steps = 128;
	int binary_steps = 5;
	float max_distance = 45.0f;
	float pixel_stride = 1.25f;
	float thickness = 0.18f;
	float contact_bias = 0.025f;
	float edge_fade = 0.045f;
	float roughness_cutoff = 0.72f;
	float far_fade_start = 0.65f;

	bool temporal_enabled = true;
	float temporal_weight = 0.94f;
	float temporal_miss_decay = 0.96f;
	bool temporal_hold_last_on_miss = true;
	float temporal_edge_recovery_strength = 1.0f;
	float temporal_depth_rejection = 0.025f;
	float temporal_normal_rejection = 0.85f;
	float temporal_motion_response = 0.08f;
	float velocity_scale = 1.0f;
	float temporal_clamp_strength = 1.0f;
	float temporal_max_frames = 32.0f;

	float roughness_blur_radius = 48.0f;
	int roughness_blur_samples = 24;
	float roughness_blur_power = 0.8f;
	float roughness_fade_start = 0.52f;
	float fallback_fade = 0.28f;

	float intensity = 1.0f;
	float blend_factor = 1.0f;

	// User-facing SSR and Better SSR are mutually exclusive. Better SSR still
	// reuses the stock pass as an internal Hi-Z/output-contract preparation pass,
	// but its color is never merged while Better SSR mode is active.
	bool original_ssr_fallback = false;
	float original_ssr_fallback_strength = 0.0f;

	float max_reflection_luminance = 16.0f;
	float reflection_clamp_knee = 0.75f;

	float camera_cut_distance = 1.5f;
	float camera_cut_angle_degrees = 25.0f;

	// Capture an opaque-only history source before transparent rendering. When
	// enabled, volumetric fog is removed from that source so fog is applied only
	// after Better SSR in the current frame shading path.
	bool source_exclude_volumetric_fog = true;
	float source_fog_min_transmittance = 0.08f;
};

class BetterSSRSettingsRegistry {
	static Mutex &_mutex() {
		static Mutex mutex;
		return mutex;
	}

	static HashMap<RID, BetterSSRSettings> &_settings() {
		static HashMap<RID, BetterSSRSettings> settings;
		return settings;
	}

public:
	static void set(const RID &p_environment, const BetterSSRSettings &p_settings) {
		if (p_environment.is_null()) {
			return;
		}
		MutexLock lock(_mutex());
		_settings().insert(p_environment, p_settings);
	}

	static BetterSSRSettings get(const RID &p_environment) {
		MutexLock lock(_mutex());
		const BetterSSRSettings *settings = _settings().getptr(p_environment);
		return settings ? *settings : BetterSSRSettings();
	}

	static void erase(const RID &p_environment) {
		if (p_environment.is_null()) {
			return;
		}
		MutexLock lock(_mutex());
		_settings().erase(p_environment);
	}
};
