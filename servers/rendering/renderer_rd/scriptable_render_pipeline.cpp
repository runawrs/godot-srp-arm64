/**************************************************************************/
/*  scriptable_render_pipeline.cpp                                        */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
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

#include "scriptable_render_pipeline.h"

#include "core/object/class_db.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"

/* RenderPipelineContext */

void RenderPipelineContext::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_render_data"), &RenderPipelineContext::get_render_data);
	ClassDB::bind_method(D_METHOD("get_render_buffers"), &RenderPipelineContext::get_render_buffers);
	ClassDB::bind_method(D_METHOD("get_render_scene_data"), &RenderPipelineContext::get_render_scene_data);

	ClassDB::bind_method(D_METHOD("get_render_target"), &RenderPipelineContext::get_render_target);
	ClassDB::bind_method(D_METHOD("get_target_texture"), &RenderPipelineContext::get_target_texture);
	ClassDB::bind_method(D_METHOD("get_target_framebuffer"), &RenderPipelineContext::get_target_framebuffer);
	ClassDB::bind_method(D_METHOD("get_color_texture"), &RenderPipelineContext::get_color_texture);
	ClassDB::bind_method(D_METHOD("get_depth_texture"), &RenderPipelineContext::get_depth_texture);

	ClassDB::bind_method(D_METHOD("get_clear_color"), &RenderPipelineContext::get_clear_color);
	ClassDB::bind_method(D_METHOD("get_internal_size"), &RenderPipelineContext::get_internal_size);
	ClassDB::bind_method(D_METHOD("get_target_size"), &RenderPipelineContext::get_target_size);
	ClassDB::bind_method(D_METHOD("get_view_count"), &RenderPipelineContext::get_view_count);
	ClassDB::bind_method(D_METHOD("is_hdr_target"), &RenderPipelineContext::is_hdr_target);
	ClassDB::bind_method(D_METHOD("is_reflection_probe"), &RenderPipelineContext::is_reflection_probe);

	ClassDB::bind_method(D_METHOD("get_frame"), &RenderPipelineContext::get_frame);
	ClassDB::bind_method(D_METHOD("get_time"), &RenderPipelineContext::get_time);
	ClassDB::bind_method(D_METHOD("get_time_step"), &RenderPipelineContext::get_time_step);

	ClassDB::bind_method(D_METHOD("get_camera_transform"), &RenderPipelineContext::get_camera_transform);
	ClassDB::bind_method(D_METHOD("get_camera_projection"), &RenderPipelineContext::get_camera_projection);
	ClassDB::bind_method(D_METHOD("is_orthogonal"), &RenderPipelineContext::is_orthogonal);
	ClassDB::bind_method(D_METHOD("get_z_near"), &RenderPipelineContext::get_z_near);
	ClassDB::bind_method(D_METHOD("get_z_far"), &RenderPipelineContext::get_z_far);
	ClassDB::bind_method(D_METHOD("get_taa_jitter"), &RenderPipelineContext::get_taa_jitter);
	ClassDB::bind_method(D_METHOD("get_view_projection", "view"), &RenderPipelineContext::get_view_projection);
	ClassDB::bind_method(D_METHOD("get_inv_view_projection", "view"), &RenderPipelineContext::get_inv_view_projection);
	ClassDB::bind_method(D_METHOD("get_prev_view_projection", "view"), &RenderPipelineContext::get_prev_view_projection);
	ClassDB::bind_method(D_METHOD("get_view_eye_offset", "view"), &RenderPipelineContext::get_view_eye_offset);

	ClassDB::bind_method(D_METHOD("get_environment"), &RenderPipelineContext::get_environment);
	ClassDB::bind_method(D_METHOD("get_camera_attributes"), &RenderPipelineContext::get_camera_attributes);
	ClassDB::bind_method(D_METHOD("get_visible_instance_count"), &RenderPipelineContext::get_visible_instance_count);
	ClassDB::bind_method(D_METHOD("get_light_count"), &RenderPipelineContext::get_light_count);
}

Projection RenderPipelineContext::get_view_projection(uint32_t p_view) const {
	ERR_FAIL_INDEX_V(p_view, view_count, Projection());
	ERR_FAIL_INDEX_V(p_view, (uint32_t)RendererSceneRender::MAX_RENDER_VIEWS, Projection());
	return view_projections[p_view];
}

Projection RenderPipelineContext::get_inv_view_projection(uint32_t p_view) const {
	ERR_FAIL_INDEX_V(p_view, view_count, Projection());
	ERR_FAIL_INDEX_V(p_view, (uint32_t)RendererSceneRender::MAX_RENDER_VIEWS, Projection());
	return inv_view_projections[p_view];
}

Projection RenderPipelineContext::get_prev_view_projection(uint32_t p_view) const {
	ERR_FAIL_INDEX_V(p_view, view_count, Projection());
	ERR_FAIL_INDEX_V(p_view, (uint32_t)RendererSceneRender::MAX_RENDER_VIEWS, Projection());
	return prev_view_projections[p_view];
}

Vector3 RenderPipelineContext::get_view_eye_offset(uint32_t p_view) const {
	ERR_FAIL_INDEX_V(p_view, view_count, Vector3());
	ERR_FAIL_INDEX_V(p_view, (uint32_t)RendererSceneRender::MAX_RENDER_VIEWS, Vector3());
	return view_eye_offsets[p_view];
}

RID RenderPipelineContext::get_environment() const {
	return render_data ? render_data->environment : RID();
}

RID RenderPipelineContext::get_camera_attributes() const {
	return render_data ? render_data->camera_attributes : RID();
}

/* ScriptableRenderPipeline */

void ScriptableRenderPipeline::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_enabled", "enabled"), &ScriptableRenderPipeline::set_enabled);
	ClassDB::bind_method(D_METHOD("get_enabled"), &ScriptableRenderPipeline::get_enabled);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enabled"), "set_enabled", "get_enabled");

	GDVIRTUAL_BIND(_initialize);
	GDVIRTUAL_BIND(_finalize);
	GDVIRTUAL_BIND(_begin_frame, "frame_step", "frame");
	GDVIRTUAL_BIND(_render_scene, "context");
	GDVIRTUAL_BIND(_end_frame);
}

void ScriptableRenderPipeline::set_enabled(bool p_enabled) {
	enabled = p_enabled;
}

void ScriptableRenderPipeline::notify_initialize() {
	GDVIRTUAL_CALL(_initialize);
}

void ScriptableRenderPipeline::notify_finalize() {
	GDVIRTUAL_CALL(_finalize);
}

void ScriptableRenderPipeline::call_begin_frame(double p_frame_step, int64_t p_frame) {
	GDVIRTUAL_CALL(_begin_frame, p_frame_step, p_frame);
}

bool ScriptableRenderPipeline::call_render_scene(const RenderPipelineContext *p_context) {
	bool handled = false;
	if (GDVIRTUAL_CALL(_render_scene, p_context, handled)) {
		return handled;
	}
	return false;
}

void ScriptableRenderPipeline::call_end_frame() {
	GDVIRTUAL_CALL(_end_frame);
}

/* RenderPipelineServer */

RenderPipelineServer *RenderPipelineServer::singleton = nullptr;

void RenderPipelineServer::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_pipeline", "pipeline"), &RenderPipelineServer::set_pipeline);
	ClassDB::bind_method(D_METHOD("get_pipeline"), &RenderPipelineServer::get_pipeline);
	ClassDB::bind_method(D_METHOD("clear_pipeline"), &RenderPipelineServer::clear_pipeline);
	ClassDB::bind_method(D_METHOD("has_pipeline"), &RenderPipelineServer::has_pipeline);
	ClassDB::bind_method(D_METHOD("is_active"), &RenderPipelineServer::is_active);
}

void RenderPipelineServer::_ensure_initialized() {
	if (pipeline.is_valid() && !pipeline_initialized) {
		pipeline_initialized = true;
		pipeline->notify_initialize();
	}
}

void RenderPipelineServer::set_pipeline(const Ref<ScriptableRenderPipeline> &p_pipeline) {
	if (pipeline == p_pipeline) {
		return;
	}
	if (pipeline.is_valid() && pipeline_initialized) {
		pipeline->notify_finalize();
	}
	pipeline_initialized = false;
	pipeline = p_pipeline;
	if (pipeline.is_valid()) {
		_ensure_initialized();
	}
}

void RenderPipelineServer::clear_pipeline() {
	set_pipeline(Ref<ScriptableRenderPipeline>());
}

void RenderPipelineServer::begin_frame(double p_frame_step, int64_t p_frame, double p_time) {
	current_frame = p_frame;
	current_time = p_time;
	current_time_step = p_frame_step;

	_ensure_initialized();
	if (is_active()) {
		pipeline->call_begin_frame(p_frame_step, p_frame);
	}
}

bool RenderPipelineServer::render_scene(RenderDataRD *p_render_data, const Color &p_clear_color) {
	if (!is_active() || p_render_data == nullptr) {
		return false;
	}

	_ensure_initialized();

	Ref<RenderSceneBuffersRD> rb = p_render_data->render_buffers;
	ERR_FAIL_COND_V(rb.is_null(), false);

	RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();

	RenderPipelineContext ctx;
	ctx.render_data = p_render_data;
	ctx.render_buffers = rb;
	ctx.scene_data = p_render_data->scene_data;

	ctx.render_target = rb->get_render_target();
	if (ctx.render_target.is_valid() && texture_storage) {
		ctx.target_texture = texture_storage->render_target_get_rd_texture(ctx.render_target);
		ctx.target_framebuffer = texture_storage->render_target_get_rd_framebuffer(ctx.render_target);
		ctx.hdr_target = texture_storage->render_target_is_using_hdr(ctx.render_target);
	}
	if (rb->has_internal_texture()) {
		ctx.color_texture = rb->get_internal_texture();
	}
	if (rb->has_depth_texture()) {
		ctx.depth_texture = rb->get_depth_texture();
	}

	ctx.clear_color = p_clear_color;
	ctx.internal_size = rb->get_internal_size();
	ctx.target_size = rb->get_target_size();
	ctx.view_count = rb->get_view_count();
	ctx.reflection_probe = p_render_data->reflection_probe.is_valid();
	ctx.frame = current_frame;
	ctx.time = p_render_data->scene_data ? p_render_data->scene_data->time : current_time;
	ctx.time_step = p_render_data->scene_data ? p_render_data->scene_data->time_step : current_time_step;

	if (p_render_data->scene_data) {
		const RenderSceneDataRD *sd = p_render_data->scene_data;
		ctx.cam_transform = sd->cam_transform;
		ctx.orthogonal = sd->cam_orthogonal;
		ctx.z_near = sd->z_near;
		ctx.z_far = sd->z_far;
		ctx.taa_jitter = sd->taa_jitter;

		// Match the engine's render convention: depth/Y correction plus TAA jitter.
		Projection correction;
		correction.set_depth_correction(sd->flip_y);
		correction.add_jitter_offset(sd->taa_jitter);
		ctx.cam_projection = correction * sd->cam_projection;

		Projection prev_correction;
		prev_correction.set_depth_correction(true);
		prev_correction.add_jitter_offset(sd->prev_taa_jitter);

		const Transform3D inv_cam = sd->cam_transform.affine_inverse();
		const Transform3D prev_inv_cam = sd->prev_cam_transform.affine_inverse();

		const uint32_t valid_views = MIN(sd->view_count, (uint32_t)RendererSceneRender::MAX_RENDER_VIEWS);
		for (uint32_t v = 0; v < (uint32_t)RendererSceneRender::MAX_RENDER_VIEWS; v++) {
			if (v < valid_views) {
				// World-space to clip-space matrix for this view (projection with eye offset,
				// multiplied by the camera view transform), ready for `vp * vec4(world_pos, 1.0)`.
				ctx.view_eye_offsets[v] = sd->view_eye_offset[v];
				const Projection view_proj = (correction * sd->view_projection[v]) * Projection(inv_cam);
				ctx.view_projections[v] = view_proj;
				ctx.inv_view_projections[v] = view_proj.inverse();
				ctx.prev_view_projections[v] = (prev_correction * sd->prev_view_projection[v]) * Projection(prev_inv_cam);
			} else {
				ctx.view_projections[v] = Projection();
				ctx.inv_view_projections[v] = Projection();
				ctx.prev_view_projections[v] = Projection();
				ctx.view_eye_offsets[v] = Vector3();
			}
		}
	}

	ctx.visible_instance_count = p_render_data->instances ? (int)p_render_data->instances->size() : 0;
	ctx.light_count = p_render_data->lights ? (int)p_render_data->lights->size() : 0;

	const bool handled = pipeline->call_render_scene(&ctx);
	if (handled && ctx.render_target.is_valid() && texture_storage) {
		// The pipeline owns the render target content. Consume any pending clear request so
		// the engine does not wipe the custom output at the end of the viewport draw.
		texture_storage->render_target_disable_clear_request(ctx.render_target);
	}
	return handled;
}

void RenderPipelineServer::end_frame() {
	if (is_active()) {
		pipeline->call_end_frame();
	}
}

RenderPipelineServer::RenderPipelineServer() {
	ERR_FAIL_COND_MSG(singleton != nullptr, "RenderPipelineServer singleton already exists.");
	singleton = this;
}

RenderPipelineServer::~RenderPipelineServer() {
	pipeline = Ref<ScriptableRenderPipeline>();
	pipeline_initialized = false;
	singleton = nullptr;
}
