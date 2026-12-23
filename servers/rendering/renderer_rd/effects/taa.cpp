/**************************************************************************/
/*  taa.cpp                                                               */
/**************************************************************************/
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including  */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "taa.h"

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_rd/effects/copy_effects.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

TAA::TAA() {
	Vector<String> modes;
	modes.push_back("\n");

	resolve_shader.initialize(modes);
	resolve_shader_version = resolve_shader.version_create();
	resolve_pipeline = RD::get_singleton()->compute_pipeline_create(resolve_shader.version_get_shader(resolve_shader_version, 0));

	sharpen_shader.initialize(modes);
	sharpen_shader_version = sharpen_shader.version_create();
	sharpen_pipeline = RD::get_singleton()->compute_pipeline_create(sharpen_shader.version_get_shader(sharpen_shader_version, 0));
}

TAA::~TAA() {
	resolve_shader.version_free(resolve_shader_version);
	sharpen_shader.version_free(sharpen_shader_version);
}

void TAA::resolve(RID p_frame, RID p_resolved, RID p_depth, RID p_velocity, RID p_prev_velocity, RID p_history, RID p_history_depth, RID p_history_meta, RID p_output_depth, RID p_output_meta, const Size2i &p_resolution, const Vector2 &p_current_jitter, bool p_reset_history) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	RID shader = resolve_shader.version_get_shader(resolve_shader_version, 0);
	ERR_FAIL_COND(shader.is_null());

	RID linear_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID nearest_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	TAAResolvePushConstant pc;
	memset(&pc, 0, sizeof(pc));
	pc.resolution_width = p_resolution.x;
	pc.resolution_height = p_resolution.y;
	pc.inv_resolution_width = 1.0f / MAX(float(p_resolution.x), 1.0f);
	pc.inv_resolution_height = 1.0f / MAX(float(p_resolution.y), 1.0f);
	pc.current_jitter_x = p_current_jitter.x;
	pc.current_jitter_y = p_current_jitter.y;
	pc.history_weight = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/history_weight")), 0.0f, 0.995f);
	pc.max_history_frames = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/max_history_frames")), 2.0f, 64.0f);
	pc.motion_history_weight = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/motion_history_weight")), 0.0f, 0.995f);
	pc.motion_speed_limit = MAX(float(GLOBAL_GET("rendering/anti_aliasing/taa/motion_speed_limit")), 0.01f);
	pc.depth_rejection = MAX(float(GLOBAL_GET("rendering/anti_aliasing/taa/depth_rejection")), 0.000001f);
	pc.velocity_rejection = MAX(float(GLOBAL_GET("rendering/anti_aliasing/taa/speed_rejection_threshold")), 0.01f);
	pc.speed_rejection_strength = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/speed_rejection_strength")), 0.0f, 1.0f);
	pc.variance_clip_gamma = MAX(float(GLOBAL_GET("rendering/anti_aliasing/taa/variance_clip_gamma")), 0.1f);
	pc.anti_flicker = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/anti_flicker")), 0.0f, 2.0f);
	pc.history_rejection_strength = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/history_rejection_strength")), 0.0f, 2.0f);
	pc.history_sharpening = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/history_sharpening")), 0.0f, 1.0f);
	pc.history_anti_ringing = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/anti_ringing")), 0.0f, 1.0f);
	pc.quality = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/quality")), 0.0f, 3.0f);
	pc.reset_history = p_reset_history ? 1.0f : 0.0f;
	pc.sky_silhouette_enabled = bool(GLOBAL_GET("rendering/anti_aliasing/taa/sky_silhouette/enabled")) ? 1.0f : 0.0f;
	pc.sky_edge_radius = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/sky_silhouette/edge_radius")), 1.0f, 2.0f);
	pc.sky_history_floor = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/sky_silhouette/history_floor")), 0.0f, 0.9995f);
	pc.sky_depth_rejection = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/sky_silhouette/depth_rejection")), 0.0f, 1.0f);
	pc.sky_velocity_rejection = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/sky_silhouette/velocity_rejection")), 0.0f, 1.0f);
	pc.sky_clip_relaxation = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/sky_silhouette/clip_relaxation")), 1.0f, 16.0f);
	pc.sky_sharpen_suppression = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/sky_silhouette/sharpen_suppression")), 0.0f, 1.0f);
	pc.sky_geometry_motion_attach = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/sky_silhouette/geometry_motion_attach")), 0.0f, 1.0f);

	RD::Uniform u_current(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, { linear_sampler, p_frame });
	RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, { nearest_sampler, p_depth });
	RD::Uniform u_velocity(RD::UNIFORM_TYPE_IMAGE, 2, { p_velocity });
	RD::Uniform u_prev_velocity(RD::UNIFORM_TYPE_IMAGE, 3, { p_prev_velocity });
	RD::Uniform u_history(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, { linear_sampler, p_history });
	RD::Uniform u_history_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, { nearest_sampler, p_history_depth });
	RD::Uniform u_history_meta(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, { nearest_sampler, p_history_meta });
	RD::Uniform u_resolved(RD::UNIFORM_TYPE_IMAGE, 7, { p_resolved });
	RD::Uniform u_output_depth(RD::UNIFORM_TYPE_IMAGE, 8, { p_output_depth });
	RD::Uniform u_output_meta(RD::UNIFORM_TYPE_IMAGE, 9, { p_output_meta });

	RD::ComputeListID list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(list, resolve_pipeline);
	RD::get_singleton()->compute_list_bind_uniform_set(list, uniform_set_cache->get_cache(shader, 0, u_current, u_depth, u_velocity, u_prev_velocity, u_history, u_history_depth, u_history_meta, u_resolved, u_output_depth, u_output_meta), 0);
	RD::get_singleton()->compute_list_set_push_constant(list, &pc, sizeof(pc));
	RD::get_singleton()->compute_list_dispatch_threads(list, p_resolution.x, p_resolution.y, 1);
	RD::get_singleton()->compute_list_end();
}

void TAA::sharpen(RID p_resolved, RID p_output, RID p_depth, const Size2i &p_resolution) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	RID shader = sharpen_shader.version_get_shader(sharpen_shader_version, 0);
	ERR_FAIL_COND(shader.is_null());

	RID linear_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	TAASharpenPushConstant pc;
	memset(&pc, 0, sizeof(pc));
	pc.resolution_width = p_resolution.x;
	pc.resolution_height = p_resolution.y;
	pc.inv_resolution_width = 1.0f / MAX(float(p_resolution.x), 1.0f);
	pc.inv_resolution_height = 1.0f / MAX(float(p_resolution.y), 1.0f);
	pc.sharpness = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/sharpness")), 0.0f, 2.0f);
	pc.anti_ringing = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/anti_ringing")), 0.0f, 1.0f);
	pc.sky_silhouette_enabled = bool(GLOBAL_GET("rendering/anti_aliasing/taa/sky_silhouette/enabled")) ? 1.0f : 0.0f;
	pc.sky_edge_radius = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/sky_silhouette/edge_radius")), 1.0f, 2.0f);
	pc.sky_sharpen_suppression = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/sky_silhouette/sharpen_suppression")), 0.0f, 1.0f);

	RID nearest_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, { linear_sampler, p_resolved });
	RD::Uniform u_output(RD::UNIFORM_TYPE_IMAGE, 1, { p_output });
	RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, { nearest_sampler, p_depth });

	RD::ComputeListID list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(list, sharpen_pipeline);
	RD::get_singleton()->compute_list_bind_uniform_set(list, uniform_set_cache->get_cache(shader, 0, u_source, u_output, u_depth), 0);
	RD::get_singleton()->compute_list_set_push_constant(list, &pc, sizeof(pc));
	RD::get_singleton()->compute_list_dispatch_threads(list, p_resolution.x, p_resolution.y, 1);
	RD::get_singleton()->compute_list_end();
}

void TAA::process(Ref<RenderSceneBuffersRD> p_render_buffers, RD::DataFormat p_format, const Vector2 &p_current_jitter, bool p_reset_history) {
	CopyEffects *copy_effects = CopyEffects::get_singleton();
	ERR_FAIL_NULL(copy_effects);
	ERR_FAIL_COND(p_render_buffers.is_null());

	const uint32_t view_count = p_render_buffers->get_view_count();
	const Size2i internal_size = p_render_buffers->get_internal_size();

	bool just_allocated = false;
	if (!p_render_buffers->has_texture(SNAME("taa"), SNAME("history"))) {
		const uint32_t color_usage = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
		const uint32_t data_usage = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;

		p_render_buffers->create_texture(SNAME("taa"), SNAME("history"), p_format, color_usage);
		p_render_buffers->create_texture(SNAME("taa"), SNAME("resolved"), p_format, color_usage);
		p_render_buffers->create_texture(SNAME("taa"), SNAME("prev_velocity"), RD::DATA_FORMAT_R16G16_SFLOAT, data_usage);
		p_render_buffers->create_texture(SNAME("taa"), SNAME("history_depth"), RD::DATA_FORMAT_R32_SFLOAT, data_usage);
		p_render_buffers->create_texture(SNAME("taa"), SNAME("output_depth"), RD::DATA_FORMAT_R32_SFLOAT, data_usage);
		p_render_buffers->create_texture(SNAME("taa"), SNAME("history_meta"), RD::DATA_FORMAT_R16G16_SFLOAT, data_usage);
		p_render_buffers->create_texture(SNAME("taa"), SNAME("output_meta"), RD::DATA_FORMAT_R16G16_SFLOAT, data_usage);
		just_allocated = true;
	}

	RD::get_singleton()->draw_command_begin_label("TAA Rewrite");

	for (uint32_t v = 0; v < view_count; v++) {
		RID internal_texture = p_render_buffers->get_internal_texture(v);
		RID depth_texture = p_render_buffers->get_depth_texture(v);
		RID velocity_buffer = p_render_buffers->get_velocity_buffer(false, v);
		RID history = p_render_buffers->get_texture_slice(SNAME("taa"), SNAME("history"), v, 0);
		RID resolved = p_render_buffers->get_texture_slice(SNAME("taa"), SNAME("resolved"), v, 0);
		RID prev_velocity = p_render_buffers->get_texture_slice(SNAME("taa"), SNAME("prev_velocity"), v, 0);
		RID history_depth = p_render_buffers->get_texture_slice(SNAME("taa"), SNAME("history_depth"), v, 0);
		RID output_depth = p_render_buffers->get_texture_slice(SNAME("taa"), SNAME("output_depth"), v, 0);
		RID history_meta = p_render_buffers->get_texture_slice(SNAME("taa"), SNAME("history_meta"), v, 0);
		RID output_meta = p_render_buffers->get_texture_slice(SNAME("taa"), SNAME("output_meta"), v, 0);

		resolve(internal_texture, resolved, depth_texture, velocity_buffer, prev_velocity, history, history_depth, history_meta, output_depth, output_meta, internal_size, p_current_jitter, just_allocated || p_reset_history);

		// Keep temporal history unsharpened. Feeding sharpened output back into history causes ringing and unstable edges.
		RD::get_singleton()->texture_copy(resolved, history, Vector3(), Vector3(), Vector3(internal_size.x, internal_size.y, 1), 0, 0, 0, 0);
		RD::get_singleton()->texture_copy(output_depth, history_depth, Vector3(), Vector3(), Vector3(internal_size.x, internal_size.y, 1), 0, 0, 0, 0);
		RD::get_singleton()->texture_copy(output_meta, history_meta, Vector3(), Vector3(), Vector3(internal_size.x, internal_size.y, 1), 0, 0, 0, 0);
		copy_effects->copy_to_rect(velocity_buffer, prev_velocity, Rect2(0, 0, internal_size.x, internal_size.y));

		const float sharpness = CLAMP(float(GLOBAL_GET("rendering/anti_aliasing/taa/sharpness")), 0.0f, 2.0f);
		if (sharpness > 0.0001f) {
			sharpen(resolved, internal_texture, output_depth, internal_size);
		} else {
			copy_effects->copy_to_rect(resolved, internal_texture, Rect2(0, 0, internal_size.x, internal_size.y));
		}
	}

	RD::get_singleton()->draw_command_end_label();
}
