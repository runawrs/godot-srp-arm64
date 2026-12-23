/**************************************************************************/
/*  better_ssr_effects.h                                                  */
/**************************************************************************/
/* Independent Better SSR renderer for Godot 4.7.1 Forward+.              */
/**************************************************************************/
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#pragma once

#include "servers/rendering/better_ssr_settings.h"
#include "servers/rendering/renderer_rd/effects/ss_effects.h"
#include "servers/rendering/renderer_rd/pipeline_deferred_rd.h"
#include "servers/rendering/renderer_rd/shaders/effects/better_ssr_merge.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/better_ssr_resolve.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/better_ssr_source_capture.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/better_ssr_roughness.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/better_ssr_temporal.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/better_ssr_trace.glsl.gen.h"

#define RB_SCOPE_BETTER_SSR SNAME("better_ssr")
#define RB_BETTER_SOURCE SNAME("source_opaque_prefog")
#define RB_BETTER_RAW SNAME("raw")
#define RB_BETTER_HIT SNAME("hit")
#define RB_BETTER_TEMPORAL SNAME("temporal")
#define RB_BETTER_HISTORY_COLOR_0 SNAME("history_color_0")
#define RB_BETTER_HISTORY_COLOR_1 SNAME("history_color_1")
#define RB_BETTER_HISTORY_META_0 SNAME("history_meta_0")
#define RB_BETTER_HISTORY_META_1 SNAME("history_meta_1")
#define RB_BETTER_SPREAD SNAME("spread")
#define RB_BETTER_RESOLVED SNAME("resolved")
#define RB_BETTER_MERGED SNAME("merged")

class RenderSceneBuffersRD;

namespace RendererRD {

class CopyEffects;

class BetterSSREffects {
public:
	static constexpr uint32_t MAX_VIEWS = 2;
	struct RenderBuffers {
		Size2i size;
		Size2i output_size;
		uint32_t view_count = 0;
		uint32_t history_index = 0;
		uint32_t frame_index = 0;
		bool half_size = false;
		bool allocated = false;
		bool history_valid = false;
		bool source_valid = false;
		bool previous_projection_jitter_enabled = false;
		Projection previous_projections[MAX_VIEWS];
		Transform3D previous_transform;
	};


	struct SourceCaptureData {
		RID volumetric_fog_texture;
		bool volumetric_enabled = false;
		bool legacy_blending = false;
		float volumetric_inv_length = 1.0f;
		float volumetric_detail_spread = 1.0f;
	};

	BetterSSREffects();
	~BetterSSREffects();

	void process(Ref<RenderSceneBuffersRD> p_render_buffers,
			RenderBuffers &p_buffers,
			const SSEffects::SSRRenderBuffers &p_stock_buffers,
			const RID *p_normal_roughness_slices,
			const BetterSSRSettings &p_settings,
			const Projection *p_projections,
			const Vector3 *p_eye_offsets,
			const Transform3D &p_transform,
			const Vector2 &p_taa_jitter,
			bool p_flip_y,
			bool p_projection_jitter_enabled,
			CopyEffects &p_copy_effects);

	void capture_source(Ref<RenderSceneBuffersRD> p_render_buffers,
			RenderBuffers &p_buffers,
			const BetterSSRSettings &p_settings,
			const SourceCaptureData &p_fog_data);

private:
	struct SceneData {
		float projection[MAX_VIEWS][16] = {};
		float inv_projection[MAX_VIEWS][16] = {};
		float reprojection[MAX_VIEWS][16] = {};
		float previous_inv_projection[MAX_VIEWS][16] = {};
		float normal_reprojection[MAX_VIEWS][12] = {};
		float eye_offset[MAX_VIEWS][4] = {};
	};

	struct TracePushConstant {
		int32_t screen_size[2];
		int32_t mipmaps;
		int32_t num_steps;
		int32_t binary_steps;
		uint32_t view_index;
		uint32_t orthogonal;
		uint32_t frame_index;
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
		uint32_t pad[2];
	};

	struct TemporalPushConstant {
		int32_t screen_size[2];
		float history_weight;
		float miss_decay;
		float depth_rejection;
		float normal_rejection;
		float motion_response;
		float velocity_scale;
		float max_history_frames;
		float clamp_strength;
		float edge_recovery_strength;
		uint32_t temporal_enabled;
		uint32_t history_valid;
		uint32_t hold_last_on_miss;
		uint32_t view_index;
		uint32_t pad;
	};

	struct RoughnessPushConstant {
		int32_t screen_size[2];
		float blur_radius;
		int32_t blur_samples;
		float blur_power;
		float roughness_fade_start;
		float roughness_cutoff;
		float fallback_fade;
		float intensity;
		float blend_factor;
		uint32_t view_index;
		uint32_t pad[1];
	};

	struct ResolvePushConstant {
		int32_t screen_size[2];
		int32_t pad[2];
	};


	struct SourceCapturePushConstant {
		int32_t screen_size[2];
		uint32_t view_index;
		uint32_t volumetric_enabled;
		uint32_t exclude_volumetric_fog;
		uint32_t legacy_blending;
		float volumetric_inv_length;
		float volumetric_detail_spread;
		float min_transmittance;
		uint32_t pad;
	};

	struct MergePushConstant {
		int32_t screen_size[2];
		float original_strength;
		uint32_t use_original;
	};

	struct ShaderState {
		BetterSsrTraceShaderRD trace_shader;
		RID trace_shader_version;
		PipelineDeferredRD trace_pipeline;

		BetterSsrTemporalShaderRD temporal_shader;
		RID temporal_shader_version;
		PipelineDeferredRD temporal_pipeline;

		BetterSsrRoughnessShaderRD roughness_shader;
		RID roughness_shader_version;
		PipelineDeferredRD roughness_pipeline;

		BetterSsrResolveShaderRD resolve_shader;
		RID resolve_shader_version;
		PipelineDeferredRD resolve_pipeline;

		BetterSsrSourceCaptureShaderRD source_capture_shader;
		RID source_capture_shader_version;
		PipelineDeferredRD source_capture_pipeline;

		BetterSsrMergeShaderRD merge_shader;
		RID merge_shader_version;
		PipelineDeferredRD merge_pipeline;

		RID scene_ubo;
	} shaders;

	void _allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers, const SSEffects::SSRRenderBuffers &p_stock_buffers);
	void _clear_history(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers);
};

} // namespace RendererRD
