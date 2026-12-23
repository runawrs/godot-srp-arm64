/**************************************************************************/
/*  better_ssr_effects.cpp                                                */
/**************************************************************************/
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#include "better_ssr_effects.h"

#include "core/math/math_funcs.h"
#include "servers/rendering/renderer_rd/effects/copy_effects.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

static _FORCE_INLINE_ void better_ssr_store_projection(const Projection &p_projection, float *p_array) {
	for (int column = 0; column < 4; column++) {
		for (int row = 0; row < 4; row++) {
			p_array[column * 4 + row] = p_projection.columns[column][row];
		}
	}
}

static _FORCE_INLINE_ void better_ssr_store_basis_std140(const Basis &p_basis, float *p_array) {
	for (int column = 0; column < 3; column++) {
		const Vector3 axis = p_basis.get_column(column);
		p_array[column * 4 + 0] = axis.x;
		p_array[column * 4 + 1] = axis.y;
		p_array[column * 4 + 2] = axis.z;
		p_array[column * 4 + 3] = 0.0f;
	}
}

BetterSSREffects::BetterSSREffects() {
	Vector<String> modes;
	modes.push_back("\n");

	shaders.trace_shader.initialize(modes);
	shaders.trace_shader_version = shaders.trace_shader.version_create();
	shaders.trace_pipeline.create_compute_pipeline(shaders.trace_shader.version_get_shader(shaders.trace_shader_version, 0));

	shaders.temporal_shader.initialize(modes);
	shaders.temporal_shader_version = shaders.temporal_shader.version_create();
	shaders.temporal_pipeline.create_compute_pipeline(shaders.temporal_shader.version_get_shader(shaders.temporal_shader_version, 0));

	shaders.roughness_shader.initialize(modes);
	shaders.roughness_shader_version = shaders.roughness_shader.version_create();
	shaders.roughness_pipeline.create_compute_pipeline(shaders.roughness_shader.version_get_shader(shaders.roughness_shader_version, 0));

	shaders.resolve_shader.initialize(modes);
	shaders.resolve_shader_version = shaders.resolve_shader.version_create();
	shaders.resolve_pipeline.create_compute_pipeline(shaders.resolve_shader.version_get_shader(shaders.resolve_shader_version, 0));

	shaders.source_capture_shader.initialize(modes);
	shaders.source_capture_shader_version = shaders.source_capture_shader.version_create();
	shaders.source_capture_pipeline.create_compute_pipeline(shaders.source_capture_shader.version_get_shader(shaders.source_capture_shader_version, 0));

	shaders.merge_shader.initialize(modes);
	shaders.merge_shader_version = shaders.merge_shader.version_create();
	shaders.merge_pipeline.create_compute_pipeline(shaders.merge_shader.version_get_shader(shaders.merge_shader_version, 0));

	shaders.scene_ubo = RD::get_singleton()->uniform_buffer_create(sizeof(SceneData));
}

BetterSSREffects::~BetterSSREffects() {
	shaders.trace_pipeline.free();
	shaders.temporal_pipeline.free();
	shaders.roughness_pipeline.free();
	shaders.resolve_pipeline.free();
	shaders.source_capture_pipeline.free();
	shaders.merge_pipeline.free();

	shaders.trace_shader.version_free(shaders.trace_shader_version);
	shaders.temporal_shader.version_free(shaders.temporal_shader_version);
	shaders.roughness_shader.version_free(shaders.roughness_shader_version);
	shaders.resolve_shader.version_free(shaders.resolve_shader_version);
	shaders.source_capture_shader.version_free(shaders.source_capture_shader_version);
	shaders.merge_shader.version_free(shaders.merge_shader_version);

	if (shaders.scene_ubo.is_valid()) {
		RD::get_singleton()->free_rid(shaders.scene_ubo);
	}
}

void BetterSSREffects::_clear_history(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers) {
	if (!p_buffers.allocated) {
		return;
	}

	const Color clear_color(0, 0, 0, 0);
	RD::get_singleton()->texture_clear(p_render_buffers->get_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_HISTORY_COLOR_0), clear_color, 0, 1, 0, p_buffers.view_count);
	RD::get_singleton()->texture_clear(p_render_buffers->get_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_HISTORY_COLOR_1), clear_color, 0, 1, 0, p_buffers.view_count);
	RD::get_singleton()->texture_clear(p_render_buffers->get_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_HISTORY_META_0), clear_color, 0, 1, 0, p_buffers.view_count);
	RD::get_singleton()->texture_clear(p_render_buffers->get_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_HISTORY_META_1), clear_color, 0, 1, 0, p_buffers.view_count);
	p_buffers.history_index = 0;
	p_buffers.history_valid = false;
	p_buffers.frame_index = 0;
}

void BetterSSREffects::_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers, const SSEffects::SSRRenderBuffers &p_stock_buffers) {
	const Size2i output_size = p_render_buffers->get_internal_size();
	const uint32_t view_count = p_render_buffers->get_view_count();
	const bool needs_reallocation = !p_buffers.allocated ||
			p_buffers.size != p_stock_buffers.size ||
			p_buffers.output_size != output_size ||
			p_buffers.view_count != view_count ||
			p_buffers.half_size != p_stock_buffers.half_size;

	if (!needs_reallocation) {
		return;
	}

	p_render_buffers->clear_context(RB_SCOPE_BETTER_SSR);
	p_buffers.size = p_stock_buffers.size;
	p_buffers.output_size = output_size;
	p_buffers.view_count = view_count;
	p_buffers.half_size = p_stock_buffers.half_size;
	p_buffers.allocated = true;
	p_buffers.history_index = 0;
	p_buffers.history_valid = false;
	p_buffers.source_valid = false;
	p_buffers.previous_projection_jitter_enabled = false;
	p_buffers.frame_index = 0;

	const uint32_t usage = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
	const RD::DataFormat format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;

	p_render_buffers->create_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_SOURCE, format, usage, RD::TEXTURE_SAMPLES_1, output_size, view_count);
	p_render_buffers->create_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_RAW, format, usage, RD::TEXTURE_SAMPLES_1, p_buffers.size, view_count);
	p_render_buffers->create_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_HIT, format, usage, RD::TEXTURE_SAMPLES_1, p_buffers.size, view_count);
	p_render_buffers->create_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_TEMPORAL, format, usage, RD::TEXTURE_SAMPLES_1, p_buffers.size, view_count);
	p_render_buffers->create_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_HISTORY_COLOR_0, format, usage, RD::TEXTURE_SAMPLES_1, p_buffers.size, view_count);
	p_render_buffers->create_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_HISTORY_COLOR_1, format, usage, RD::TEXTURE_SAMPLES_1, p_buffers.size, view_count);
	p_render_buffers->create_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_HISTORY_META_0, format, usage, RD::TEXTURE_SAMPLES_1, p_buffers.size, view_count);
	p_render_buffers->create_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_HISTORY_META_1, format, usage, RD::TEXTURE_SAMPLES_1, p_buffers.size, view_count);
	p_render_buffers->create_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_SPREAD, format, usage, RD::TEXTURE_SAMPLES_1, p_buffers.size, view_count);
	p_render_buffers->create_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_RESOLVED, format, usage, RD::TEXTURE_SAMPLES_1, output_size, view_count);
	p_render_buffers->create_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_MERGED, format, usage, RD::TEXTURE_SAMPLES_1, output_size, view_count);

	_clear_history(p_render_buffers, p_buffers);
	RD::get_singleton()->texture_clear(p_render_buffers->get_texture(RB_SCOPE_BETTER_SSR, RB_BETTER_SOURCE), Color(0, 0, 0, 0), 0, 1, 0, view_count);
}

void BetterSSREffects::capture_source(Ref<RenderSceneBuffersRD> p_render_buffers,
		RenderBuffers &p_buffers,
		const BetterSSRSettings &p_settings,
		const SourceCaptureData &p_fog_data) {
	ERR_FAIL_COND(p_render_buffers.is_null());
	if (!p_buffers.allocated || p_buffers.view_count == 0) {
		p_buffers.source_valid = false;
		return;
	}

	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);
	ERR_FAIL_COND(p_fog_data.volumetric_fog_texture.is_null());

	const RID linear_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RID nearest_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RID shader = shaders.source_capture_shader.version_get_shader(shaders.source_capture_shader_version, 0);

	RD::get_singleton()->draw_command_begin_label("Better SSR Opaque Pre-Fog Source Capture");
	for (uint32_t view = 0; view < p_buffers.view_count; view++) {
		const RID scene_color = p_render_buffers->get_internal_texture(view);
		const RID scene_depth = p_render_buffers->get_depth_texture(view);
		const RID output_source = p_render_buffers->get_texture_slice(RB_SCOPE_BETTER_SSR, RB_BETTER_SOURCE, view, 0);

		RD::Uniform u_color(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ linear_sampler, scene_color });
		RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ nearest_sampler, scene_depth });
		RD::Uniform u_fog(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>{ linear_sampler, p_fog_data.volumetric_fog_texture });
		RD::Uniform u_scene(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 3, shaders.scene_ubo);
		RD::Uniform u_output(RD::UNIFORM_TYPE_IMAGE, 4, output_source);

		SourceCapturePushConstant push = {};
		push.screen_size[0] = p_buffers.output_size.x;
		push.screen_size[1] = p_buffers.output_size.y;
		push.view_index = view;
		push.volumetric_enabled = (p_fog_data.volumetric_enabled && p_buffers.view_count == 1) ? 1u : 0u;
		push.exclude_volumetric_fog = p_settings.source_exclude_volumetric_fog ? 1u : 0u;
		push.legacy_blending = p_fog_data.legacy_blending ? 1u : 0u;
		push.volumetric_inv_length = p_fog_data.volumetric_inv_length;
		push.volumetric_detail_spread = p_fog_data.volumetric_detail_spread;
		push.min_transmittance = p_settings.source_fog_min_transmittance;

		RD::ComputeListID list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.source_capture_pipeline.get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(list, uniform_set_cache->get_cache(shader, 0, u_color, u_depth, u_fog, u_scene, u_output), 0);
		RD::get_singleton()->compute_list_set_push_constant(list, &push, sizeof(push));
		RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.output_size.x, p_buffers.output_size.y, 1);
		RD::get_singleton()->compute_list_end();
	}
	RD::get_singleton()->draw_command_end_label();
	p_buffers.source_valid = true;
}

void BetterSSREffects::process(Ref<RenderSceneBuffersRD> p_render_buffers,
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
		CopyEffects &p_copy_effects) {
	ERR_FAIL_COND(p_render_buffers.is_null());
	ERR_FAIL_NULL(p_normal_roughness_slices);
	ERR_FAIL_NULL(p_projections);
	ERR_FAIL_NULL(p_eye_offsets);
	ERR_FAIL_COND(p_render_buffers->get_view_count() > BetterSSREffects::MAX_VIEWS);

	_allocate_buffers(p_render_buffers, p_buffers, p_stock_buffers);

	// The projection coordinate system changes when temporal projection jitter is
	// enabled or disabled. Reprojecting history across that mode switch is legal in
	// theory, but clearing once is safer for disocclusions and avoids a one-frame
	// reflection ghost when TAA/temporal upscaling is toggled at runtime.
	if (p_buffers.history_valid && p_buffers.previous_projection_jitter_enabled != p_projection_jitter_enabled) {
		_clear_history(p_render_buffers, p_buffers);
	}

	if (p_buffers.history_valid) {
		const float camera_distance = p_buffers.previous_transform.origin.distance_to(p_transform.origin);
		const float camera_angle = p_buffers.previous_transform.basis.get_rotation_quaternion().angle_to(p_transform.basis.get_rotation_quaternion());
		const bool distance_cut = p_settings.camera_cut_distance > 0.0f && camera_distance > p_settings.camera_cut_distance;
		const bool angle_cut = p_settings.camera_cut_angle_degrees > 0.0f && camera_angle > Math::deg_to_rad(p_settings.camera_cut_angle_degrees);
		if (distance_cut || angle_cut) {
			_clear_history(p_render_buffers, p_buffers);
		}
	}

	SceneData scene_data;
	Projection corrected_projections[BetterSSREffects::MAX_VIEWS];
	Projection previous_projections[BetterSSREffects::MAX_VIEWS];
	Projection reprojections[BetterSSREffects::MAX_VIEWS];
	Basis normal_reprojections[BetterSSREffects::MAX_VIEWS];
	const Transform3D previous_transform = p_buffers.history_valid ? p_buffers.previous_transform : p_transform;

	// Scene color, depth and normal buffers were rendered with this exact
	// correction. Keep Better SSR in the same jittered clip-space instead of
	// interpreting jittered depth with an unjittered projection. A disabled TAA
	// path naturally supplies a zero jitter, so no separate shader variant is
	// required.
	Projection correction;
	correction.set_depth_correction(p_flip_y);
	correction.add_jitter_offset(p_taa_jitter);
	for (uint32_t view = 0; view < p_buffers.view_count; view++) {
		corrected_projections[view] = correction * p_projections[view];
		previous_projections[view] = p_buffers.history_valid ? p_buffers.previous_projections[view] : corrected_projections[view];
		reprojections[view] = previous_projections[view] * Projection(previous_transform.affine_inverse()) * Projection(p_transform) * corrected_projections[view].inverse();
		normal_reprojections[view] = previous_transform.basis.inverse() * p_transform.basis;

		better_ssr_store_projection(corrected_projections[view], scene_data.projection[view]);
		better_ssr_store_projection(corrected_projections[view].inverse(), scene_data.inv_projection[view]);
		better_ssr_store_projection(reprojections[view], scene_data.reprojection[view]);
		better_ssr_store_projection(previous_projections[view].inverse(), scene_data.previous_inv_projection[view]);
		better_ssr_store_basis_std140(normal_reprojections[view], scene_data.normal_reprojection[view]);
		scene_data.eye_offset[view][0] = p_eye_offsets[view].x;
		scene_data.eye_offset[view][1] = p_eye_offsets[view].y;
		scene_data.eye_offset[view][2] = p_eye_offsets[view].z;
		scene_data.eye_offset[view][3] = 0.0f;
	}
	RD::get_singleton()->buffer_update(shaders.scene_ubo, 0, sizeof(SceneData), &scene_data);

	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	const RID linear_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RID nearest_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	// Submit the dependent Better SSR stages as one compute list per view. The
	// shader code and pass order remain unchanged; barriers replace repeated
	// begin/end command-list submissions between trace, temporal, spread,
	// optional resolve and merge.
	RD::get_singleton()->draw_command_begin_label("Better SSR Pipeline");
	const RID trace_shader = shaders.trace_shader.version_get_shader(shaders.trace_shader_version, 0);
	const RID temporal_shader = shaders.temporal_shader.version_get_shader(shaders.temporal_shader_version, 0);
	const RID roughness_shader = shaders.roughness_shader.version_get_shader(shaders.roughness_shader_version, 0);
	const RID resolve_shader = shaders.resolve_shader.version_get_shader(shaders.resolve_shader_version, 0);
	const RID merge_shader = shaders.merge_shader.version_get_shader(shaders.merge_shader_version, 0);
	const uint32_t write_history_index = p_buffers.history_index ^ 1u;

	for (uint32_t view = 0; view < p_buffers.view_count; view++) {
		// Use the opaque-only source captured before transparent rendering. The
		// capture pass optionally removes volumetric fog, so the current opaque
		// material shader remains the only place where fog is applied after SSR.
		const RID last_frame = p_render_buffers->get_texture_slice(RB_SCOPE_BETTER_SSR, RB_BETTER_SOURCE, view, 0);

		const RID hiz = p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_HIZ, view, 0, 1, p_stock_buffers.mipmaps);
		const RID depth_low = p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_HIZ, view, 0);
		const RID normal_low = p_buffers.half_size ? p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_NORMAL_ROUGHNESS, view, 0) : p_normal_roughness_slices[view];
		const RID raw = p_render_buffers->get_texture_slice(RB_SCOPE_BETTER_SSR, RB_BETTER_RAW, view, 0);
		const RID hit = p_render_buffers->get_texture_slice(RB_SCOPE_BETTER_SSR, RB_BETTER_HIT, view, 0);
		const RID previous_history = p_render_buffers->get_texture_slice(RB_SCOPE_BETTER_SSR, p_buffers.history_index == 0 ? RB_BETTER_HISTORY_COLOR_0 : RB_BETTER_HISTORY_COLOR_1, view, 0);
		const RID previous_meta = p_render_buffers->get_texture_slice(RB_SCOPE_BETTER_SSR, p_buffers.history_index == 0 ? RB_BETTER_HISTORY_META_0 : RB_BETTER_HISTORY_META_1, view, 0);
		const RID output_history = p_render_buffers->get_texture_slice(RB_SCOPE_BETTER_SSR, write_history_index == 0 ? RB_BETTER_HISTORY_COLOR_0 : RB_BETTER_HISTORY_COLOR_1, view, 0);
		const RID output_meta = p_render_buffers->get_texture_slice(RB_SCOPE_BETTER_SSR, write_history_index == 0 ? RB_BETTER_HISTORY_META_0 : RB_BETTER_HISTORY_META_1, view, 0);
		const RID temporal = p_render_buffers->get_texture_slice(RB_SCOPE_BETTER_SSR, RB_BETTER_TEMPORAL, view, 0);
		const RID spread = p_render_buffers->get_texture_slice(RB_SCOPE_BETTER_SSR, RB_BETTER_SPREAD, view, 0);
		const RID original = p_buffers.half_size ?
				p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_FINAL, view, 0) :
				p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_SSR, view, 0);
		const RID merged = p_render_buffers->get_texture_slice(RB_SCOPE_BETTER_SSR, RB_BETTER_MERGED, view, 0);

		RD::ComputeListID list = RD::get_singleton()->compute_list_begin();

		// Trace.
		{
			RD::Uniform u_last_frame(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ linear_sampler, last_frame });
			RD::Uniform u_hiz(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ nearest_sampler, hiz });
			RD::Uniform u_normal(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>{ nearest_sampler, normal_low });
			RD::Uniform u_raw(RD::UNIFORM_TYPE_IMAGE, 3, raw);
			RD::Uniform u_hit(RD::UNIFORM_TYPE_IMAGE, 4, hit);
			RD::Uniform u_scene(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 5, shaders.scene_ubo);

			TracePushConstant push = {};
			push.screen_size[0] = p_buffers.size.x;
			push.screen_size[1] = p_buffers.size.y;
			push.mipmaps = p_stock_buffers.mipmaps;
			push.num_steps = CLAMP(p_settings.max_steps, 1, 128);
			push.binary_steps = CLAMP(p_settings.binary_steps, 0, 12);
			push.view_index = view;
			push.orthogonal = p_projections[view].is_orthogonal() ? 1u : 0u;
			push.frame_index = p_buffers.frame_index;
			push.max_distance = p_settings.max_distance;
			push.pixel_stride = p_settings.pixel_stride;
			push.thickness = p_settings.thickness;
			push.contact_bias = p_settings.contact_bias;
			push.edge_fade = p_settings.edge_fade;
			push.roughness_cutoff = p_settings.roughness_cutoff;
			push.far_fade_start = p_settings.far_fade_start;
			push.max_luminance = p_settings.max_reflection_luminance;
			push.clamp_knee = p_settings.reflection_clamp_knee;
			push.legacy_depth_tolerance = p_settings.thickness;

			RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.trace_pipeline.get_rid());
			RD::get_singleton()->compute_list_bind_uniform_set(list, uniform_set_cache->get_cache(trace_shader, 0, u_last_frame, u_hiz, u_normal, u_raw, u_hit, u_scene), 0);
			RD::get_singleton()->compute_list_set_push_constant(list, &push, sizeof(push));
			RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.size.x, p_buffers.size.y, 1);
			RD::get_singleton()->compute_list_add_barrier(list);
		}

		// Temporal accumulation.
		{
			RD::Uniform u_raw(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest_sampler, raw });
			RD::Uniform u_hit(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ nearest_sampler, hit });
			RD::Uniform u_previous(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>{ linear_sampler, previous_history });
			RD::Uniform u_previous_meta(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>{ nearest_sampler, previous_meta });
			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>{ nearest_sampler, depth_low });
			RD::Uniform u_normal(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>{ nearest_sampler, normal_low });
			RD::Uniform u_scene(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 6, shaders.scene_ubo);
			RD::Uniform u_temporal(RD::UNIFORM_TYPE_IMAGE, 7, temporal);
			RD::Uniform u_history(RD::UNIFORM_TYPE_IMAGE, 8, output_history);
			RD::Uniform u_meta(RD::UNIFORM_TYPE_IMAGE, 9, output_meta);

			TemporalPushConstant push = {};
			push.screen_size[0] = p_buffers.size.x;
			push.screen_size[1] = p_buffers.size.y;
			push.history_weight = p_settings.temporal_weight;
			push.miss_decay = p_settings.temporal_miss_decay;
			push.depth_rejection = p_settings.temporal_depth_rejection;
			push.normal_rejection = p_settings.temporal_normal_rejection;
			push.motion_response = p_settings.temporal_motion_response;
			push.velocity_scale = p_settings.velocity_scale;
			push.max_history_frames = p_settings.temporal_max_frames;
			push.clamp_strength = p_settings.temporal_clamp_strength;
			push.edge_recovery_strength = p_settings.temporal_edge_recovery_strength;
			push.temporal_enabled = p_settings.temporal_enabled ? 1u : 0u;
			push.history_valid = (p_settings.temporal_enabled && p_buffers.history_valid && p_buffers.source_valid) ? 1u : 0u;
			push.hold_last_on_miss = p_settings.temporal_hold_last_on_miss ? 1u : 0u;
			push.view_index = view;

			RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.temporal_pipeline.get_rid());
			RD::get_singleton()->compute_list_bind_uniform_set(list, uniform_set_cache->get_cache(temporal_shader, 0, u_raw, u_hit, u_previous, u_previous_meta, u_depth, u_normal, u_scene, u_temporal, u_history, u_meta), 0);
			RD::get_singleton()->compute_list_set_push_constant(list, &push, sizeof(push));
			RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.size.x, p_buffers.size.y, 1);
			RD::get_singleton()->compute_list_add_barrier(list);
		}

		// Roughness-aware spread.
		{
			RD::Uniform u_temporal(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ linear_sampler, temporal });
			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ nearest_sampler, depth_low });
			RD::Uniform u_normal(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>{ nearest_sampler, normal_low });
			RD::Uniform u_scene(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 3, shaders.scene_ubo);
			RD::Uniform u_spread(RD::UNIFORM_TYPE_IMAGE, 4, spread);

			RoughnessPushConstant push = {};
			push.screen_size[0] = p_buffers.size.x;
			push.screen_size[1] = p_buffers.size.y;
			push.blur_radius = p_settings.roughness_blur_radius * (p_buffers.half_size ? 0.5f : 1.0f);
			push.blur_samples = CLAMP(p_settings.roughness_blur_samples, 1, 64);
			push.blur_power = p_settings.roughness_blur_power;
			push.roughness_fade_start = MIN(p_settings.roughness_fade_start, p_settings.roughness_cutoff - 0.001f);
			push.roughness_cutoff = p_settings.roughness_cutoff;
			push.fallback_fade = p_settings.fallback_fade;
			push.intensity = p_settings.intensity;
			push.blend_factor = p_settings.blend_factor;
			push.view_index = view;

			RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.roughness_pipeline.get_rid());
			RD::get_singleton()->compute_list_bind_uniform_set(list, uniform_set_cache->get_cache(roughness_shader, 0, u_temporal, u_depth, u_normal, u_scene, u_spread), 0);
			RD::get_singleton()->compute_list_set_push_constant(list, &push, sizeof(push));
			RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.size.x, p_buffers.size.y, 1);
			RD::get_singleton()->compute_list_add_barrier(list);
		}

		RID better = spread;
		if (p_buffers.half_size) {
			const RID depth = p_render_buffers->get_depth_texture(view);
			const RID normal = p_normal_roughness_slices[view];
			const RID normal_half = p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_NORMAL_ROUGHNESS, view, 0);
			const RID resolved = p_render_buffers->get_texture_slice(RB_SCOPE_BETTER_SSR, RB_BETTER_RESOLVED, view, 0);

			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest_sampler, depth });
			RD::Uniform u_normal(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ nearest_sampler, normal });
			RD::Uniform u_depth_half(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>{ nearest_sampler, depth_low });
			RD::Uniform u_normal_half(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>{ nearest_sampler, normal_half });
			RD::Uniform u_spread(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>{ linear_sampler, spread });
			RD::Uniform u_resolved(RD::UNIFORM_TYPE_IMAGE, 5, resolved);

			ResolvePushConstant push = {};
			push.screen_size[0] = p_buffers.output_size.x;
			push.screen_size[1] = p_buffers.output_size.y;

			RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.resolve_pipeline.get_rid());
			RD::get_singleton()->compute_list_bind_uniform_set(list, uniform_set_cache->get_cache(resolve_shader, 0, u_depth, u_normal, u_depth_half, u_normal_half, u_spread, u_resolved), 0);
			RD::get_singleton()->compute_list_set_push_constant(list, &push, sizeof(push));
			RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.output_size.x, p_buffers.output_size.y, 1);
			RD::get_singleton()->compute_list_add_barrier(list);
			better = resolved;
		}

		// Merge into the native SSR output contract.
		{
			RD::Uniform u_original(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ linear_sampler, original });
			RD::Uniform u_better(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ linear_sampler, better });
			RD::Uniform u_merged(RD::UNIFORM_TYPE_IMAGE, 2, merged);

			MergePushConstant push = {};
			push.screen_size[0] = p_buffers.output_size.x;
			push.screen_size[1] = p_buffers.output_size.y;
			push.original_strength = p_settings.original_ssr_fallback_strength;
			push.use_original = p_settings.original_ssr_fallback ? 1u : 0u;

			RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.merge_pipeline.get_rid());
			RD::get_singleton()->compute_list_bind_uniform_set(list, uniform_set_cache->get_cache(merge_shader, 0, u_original, u_better, u_merged), 0);
			RD::get_singleton()->compute_list_set_push_constant(list, &push, sizeof(push));
			RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.output_size.x, p_buffers.output_size.y, 1);
		}

		RD::get_singleton()->compute_list_end();
		p_copy_effects.copy_to_rect(merged, original, Rect2i(Vector2i(), p_buffers.output_size), false, false, false, false, false, true);
	}

	if (p_settings.temporal_enabled) {
		p_buffers.history_index = write_history_index;
		p_buffers.history_valid = true;
	} else {
		p_buffers.history_valid = false;
	}

	// Full-size stock SSR normally chooses a Gaussian mip from RB_MIP_LEVEL.
	// Better SSR already performs its own roughness spread in mip 0, so force
	// the native material path to sample the merged mip 0 result.
	if (!p_buffers.half_size) {
		const RID mip_level = p_render_buffers->get_texture(RB_SCOPE_SSR, RB_MIP_LEVEL);
		RD::get_singleton()->texture_clear(mip_level, Color(0, 0, 0, 0), 0, 1, 0, p_buffers.view_count);
	}
	RD::get_singleton()->draw_command_end_label();

	for (uint32_t view = 0; view < p_buffers.view_count; view++) {
		p_buffers.previous_projections[view] = corrected_projections[view];
	}
	p_buffers.previous_transform = p_transform;
	p_buffers.previous_projection_jitter_enabled = p_projection_jitter_enabled;
	p_buffers.frame_index++;
}
