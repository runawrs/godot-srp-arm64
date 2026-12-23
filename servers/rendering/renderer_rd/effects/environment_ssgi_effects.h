/**************************************************************************/
/*  environment_ssgi_effects.h                                           */
/**************************************************************************/
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#pragma once

#include "servers/rendering/environment_ssgi_settings.h"
#include "servers/rendering/renderer_rd/pipeline_deferred_rd.h"
#include "servers/rendering/renderer_rd/shaders/effects/environment_ssgi_atrous.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/environment_ssgi_composite.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/environment_ssgi_hit_resolve.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/environment_ssgi_hiz_copy.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/environment_ssgi_hiz_reduce.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/environment_ssgi_prefilter.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/environment_ssgi_radiance_copy.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/environment_ssgi_radiance_reduce.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/environment_ssgi_second_temporal.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/environment_ssgi_temporal.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/environment_ssgi_trace.glsl.gen.h"

#define RB_SCOPE_ENVIRONMENT_SSGI SNAME("environment_ssgi")
#define RB_ENV_SSGI_HIZ SNAME("hiz")
#define RB_ENV_SSGI_RADIANCE_0 SNAME("radiance_0")
#define RB_ENV_SSGI_RADIANCE_1 SNAME("radiance_1")
#define RB_ENV_SSGI_HIT_DATA SNAME("hit_data")
#define RB_ENV_SSGI_HIT_SUMMARY SNAME("hit_summary")
#define RB_ENV_SSGI_RAW SNAME("raw")
#define RB_ENV_SSGI_BOOTSTRAP_INFO SNAME("bootstrap_info")
#define RB_ENV_SSGI_PREFILTERED SNAME("prefiltered")
#define RB_ENV_SSGI_HISTORY_COLOR_0 SNAME("history_color_0")
#define RB_ENV_SSGI_HISTORY_COLOR_1 SNAME("history_color_1")
#define RB_ENV_SSGI_HISTORY_META_0 SNAME("history_meta_0")
#define RB_ENV_SSGI_HISTORY_META_1 SNAME("history_meta_1")
#define RB_ENV_SSGI_HISTORY_MOMENTS_0 SNAME("history_moments_0")
#define RB_ENV_SSGI_HISTORY_MOMENTS_1 SNAME("history_moments_1")
#define RB_ENV_SSGI_DENOISE_0 SNAME("denoise_0")
#define RB_ENV_SSGI_DENOISE_1 SNAME("denoise_1")
#define RB_ENV_SSGI_SECOND_HISTORY_0 SNAME("second_history_0")
#define RB_ENV_SSGI_SECOND_HISTORY_1 SNAME("second_history_1")
#define RB_ENV_SSGI_MATERIAL_ALBEDO SNAME("material_albedo")
#define RB_ENV_SSGI_MATERIAL_NORMAL SNAME("material_normal")
#define RB_ENV_SSGI_MATERIAL_ORM SNAME("material_orm")
#define RB_ENV_SSGI_MATERIAL_EMISSION SNAME("material_emission")
#define RB_ENV_SSGI_MATERIAL_DEPTH SNAME("material_depth")
#define RB_ENV_SSGI_MATERIAL_FB_DEPTH SNAME("material_fb_depth")

class RenderSceneBuffersRD;

namespace RendererRD {

class EnvironmentSSGIEffects {
public:
	static constexpr uint32_t MAX_VIEWS = 2;

	struct FogData {
		RID volumetric_fog_texture;
		float density = 0.0f;
		float height = 0.0f;
		float height_density = 0.0f;
		float depth_curve = 1.0f;
		float depth_begin = 0.0f;
		float depth_end = 1000.0f;
		float volumetric_inv_length = 1.0f;
		float volumetric_detail_spread = 1.0f;
		bool fog_enabled = false;
		bool depth_mode = false;
		bool volumetric_enabled = false;
	};

	struct EnvironmentData {
		FogData fog;
		Color ambient_color;
		float ambient_energy = 1.0f;
	};

	struct RenderBuffers {
		Size2i size;
		uint32_t view_count = 0;
		uint32_t mip_count = 0;
		uint32_t history_index = 0;
		uint32_t frame_index = 0;
		bool allocated = false;
		bool history_valid = false;
		bool radiance_valid = false;
		Projection previous_projections[MAX_VIEWS];
		Transform3D previous_transform;
	};

	EnvironmentSSGIEffects();
	~EnvironmentSSGIEffects();

	void prepare_material_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers);
	RID get_material_framebuffer(Ref<RenderSceneBuffersRD> p_render_buffers, const RenderBuffers &p_buffers, uint32_t p_view) const;
	void process(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers, const EnvironmentSSGISettings &p_settings, const Projection *p_projections, const Transform3D &p_transform, const EnvironmentData &p_environment);

private:
	struct alignas(16) SceneData {
		float projection[MAX_VIEWS][16] = {};
		float inv_projection[MAX_VIEWS][16] = {};
		float camera_transform[16] = {};
		float ambient_color[4] = {};
		float ambient_data[4] = {};
		float fog_params0[4] = {};
		float fog_params1[4] = {};
		uint32_t fog_flags[4] = {};
	};
	static_assert(sizeof(SceneData) == 400, "Environment SSGI SceneData must match GLSL std140 layout.");

	struct CopyPush { int32_t size[2]; int32_t pad[2]; };
	struct TracePush {
		int32_t size[2]; int32_t max_steps; uint32_t frame_index; uint32_t view_index;
		float max_distance; float step_length; float thickness; float contact_bias;
		float edge_fade; float far_fade_start; uint32_t ray_index; uint32_t ray_count;
	};
	struct HitResolvePush {
		int32_t size[2]; uint32_t radiance_history_valid; uint32_t hit_reprojection_enabled; uint32_t current_frame_fallback;
		float radiance_mip; float hit_velocity_scale; float hit_depth_rejection; float hit_normal_rejection;
		float bounce_clamp; float environment_contribution; float emission_contribution; float ao_radius;
		uint32_t view_index; uint32_t bootstrap_enabled; uint32_t ray_index; uint32_t ray_count;
	};
	struct PrefilterPush {
		int32_t size[2]; int32_t radius; float strength; float depth_sigma; float normal_power;
		float roughness_response; uint32_t enabled; uint32_t pad;
	};
	struct TemporalPush {
		int32_t size[2]; float static_history_weight; float motion_history_weight; float miss_decay; float depth_rejection;
		float normal_rejection; float roughness_rejection; float velocity_scale; float max_history_frames;
		float variance_clip_gamma; float history_ramp_frames; float bootstrap_initial_current_weight; float bootstrap_emissive_clamp;
		float bootstrap_frames; float motion_start_pixels; float motion_full_pixels; float motion_clip_relaxation;
		uint32_t temporal_enabled; uint32_t history_valid; uint32_t search_radius; uint32_t bootstrap_enabled;
		uint32_t hold_last_on_miss; uint32_t soft_invalid_hold;
	};
	struct AtrousPush {
		int32_t size[2]; int32_t step_width; float depth_sigma; float normal_power;
		float luminance_sigma; float roughness_response; float pad;
	};
	struct SecondTemporalPush {
		int32_t size[2]; float denoise_strength; float history_weight; float motion_history_weight; float depth_rejection;
		float normal_rejection; float velocity_scale; float motion_start_pixels; float motion_full_pixels;
		float history_ramp_frames; float change_threshold; uint32_t enabled; uint32_t history_valid;
		uint32_t low_frequency_mode; uint32_t hold_last_on_miss; float miss_decay; uint32_t soft_invalid_hold;
	};
	struct CompositePush {
		int32_t size[2]; float denoise_strength; float intensity; float max_added_luminance; float saturation;
		float material_ao_strength; uint32_t ao_enabled; float ao_strength; float ao_existing_light_influence;
		uint32_t second_temporal_enabled; int32_t debug_view; uint32_t view_index;
	};
	static_assert(sizeof(TracePush) <= 128 && sizeof(HitResolvePush) <= 128 && sizeof(TemporalPush) <= 128 && sizeof(SecondTemporalPush) <= 128 && sizeof(CompositePush) <= 128, "SSGI push constants exceed Vulkan portable minimum.");

	struct ShaderState {
		EnvironmentSsgiHizCopyShaderRD hiz_copy_shader; RID hiz_copy_version; PipelineDeferredRD hiz_copy_pipeline;
		EnvironmentSsgiHizReduceShaderRD hiz_reduce_shader; RID hiz_reduce_version; PipelineDeferredRD hiz_reduce_pipeline;
		EnvironmentSsgiRadianceCopyShaderRD radiance_copy_shader; RID radiance_copy_version; PipelineDeferredRD radiance_copy_pipeline;
		EnvironmentSsgiRadianceReduceShaderRD radiance_reduce_shader; RID radiance_reduce_version; PipelineDeferredRD radiance_reduce_pipeline;
		EnvironmentSsgiTraceShaderRD trace_shader; RID trace_version; PipelineDeferredRD trace_pipeline;
		EnvironmentSsgiHitResolveShaderRD hit_resolve_shader; RID hit_resolve_version; PipelineDeferredRD hit_resolve_pipeline;
		EnvironmentSsgiPrefilterShaderRD prefilter_shader; RID prefilter_version; PipelineDeferredRD prefilter_pipeline;
		EnvironmentSsgiTemporalShaderRD temporal_shader; RID temporal_version; PipelineDeferredRD temporal_pipeline;
		EnvironmentSsgiAtrousShaderRD atrous_shader; RID atrous_version; PipelineDeferredRD atrous_pipeline;
		EnvironmentSsgiSecondTemporalShaderRD second_temporal_shader; RID second_temporal_version; PipelineDeferredRD second_temporal_pipeline;
		EnvironmentSsgiCompositeShaderRD composite_shader; RID composite_version; PipelineDeferredRD composite_pipeline;
		RID scene_ubo;
	} shaders;

	void _allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers);
	void _clear_history(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers);
};

} // namespace RendererRD
