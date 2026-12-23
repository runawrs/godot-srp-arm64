/**************************************************************************/
/*  scriptable_render_pipeline.h                                          */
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

#pragma once

#include "core/object/object.h"
#include "core/object/ref_counted.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_data_rd.h"

// Per-view context handed to a ScriptableRenderPipeline when it takes over rendering of a scene view.
// The context is only valid for the duration of the _render_scene callback.
class RenderPipelineContext : public Object {
	GDCLASS(RenderPipelineContext, Object);

	RenderDataRD *render_data = nullptr;
	Ref<RenderSceneBuffersRD> render_buffers;
	RenderSceneDataRD *scene_data = nullptr;

	RID render_target;
	RID target_texture;
	RID target_framebuffer;
	RID color_texture;
	RID depth_texture;

	Color clear_color;
	Size2i internal_size;
	Size2i target_size;
	uint32_t view_count = 1;
	bool hdr_target = false;
	bool reflection_probe = false;
	int64_t frame = 0;
	double time = 0.0;
	double time_step = 0.0;

	Transform3D cam_transform;
	Projection cam_projection;
	bool orthogonal = false;
	float z_near = 0.0f;
	float z_far = 0.0f;
	Vector2 taa_jitter;
	Projection view_projections[RendererSceneRender::MAX_RENDER_VIEWS];
	Projection inv_view_projections[RendererSceneRender::MAX_RENDER_VIEWS];
	Projection prev_view_projections[RendererSceneRender::MAX_RENDER_VIEWS];
	Vector3 view_eye_offsets[RendererSceneRender::MAX_RENDER_VIEWS];

	int visible_instance_count = 0;
	int light_count = 0;

	friend class RenderPipelineServer;

protected:
	static void _bind_methods();

public:
	// Core render data.
	RenderDataRD *get_render_data() const { return render_data; }
	Ref<RenderSceneBuffersRD> get_render_buffers() const { return render_buffers; }
	RenderSceneDataRD *get_render_scene_data() const { return scene_data; }

	// Render target and internal scene buffers (RenderingDevice resource RIDs).
	// get_target_framebuffer() is the framebuffer the pipeline is expected to draw its final result into.
	RID get_render_target() const { return render_target; }
	RID get_target_texture() const { return target_texture; }
	RID get_target_framebuffer() const { return target_framebuffer; }
	RID get_color_texture() const { return color_texture; }
	RID get_depth_texture() const { return depth_texture; }

	// View size and configuration.
	Color get_clear_color() const { return clear_color; }
	Size2i get_internal_size() const { return internal_size; }
	Size2i get_target_size() const { return target_size; }
	uint32_t get_view_count() const { return view_count; }
	bool is_hdr_target() const { return hdr_target; }
	bool is_reflection_probe() const { return reflection_probe; }

	// Timing.
	int64_t get_frame() const { return frame; }
	double get_time() const { return time; }
	double get_time_step() const { return time_step; }

	// Camera / view data.
	// Camera transform in world space (its affine inverse is the view matrix).
	Transform3D get_camera_transform() const { return cam_transform; }
	// View-space to clip-space projection with the engine's depth/Y correction and TAA jitter applied.
	Projection get_camera_projection() const { return cam_projection; }
	bool is_orthogonal() const { return orthogonal; }
	float get_z_near() const { return z_near; }
	float get_z_far() const { return z_far; }
	Vector2 get_taa_jitter() const { return taa_jitter; }
	// World-space to clip-space matrices (projection incl. multiview eye offset, multiplied by
	// the camera view transform), ready for `view_projection * vec4(world_position, 1.0)`.
	Projection get_view_projection(uint32_t p_view) const;
	Projection get_inv_view_projection(uint32_t p_view) const;
	Projection get_prev_view_projection(uint32_t p_view) const;
	Vector3 get_view_eye_offset(uint32_t p_view) const;

	// Scene state supplied by the engine (read-only in custom pipelines).
	RID get_environment() const;
	RID get_camera_attributes() const;
	int get_visible_instance_count() const { return visible_instance_count; }
	int get_light_count() const { return light_count; }
};

// Base class for scriptable/custom render pipelines (similar in spirit to Unity's SRP).
// Extend this class from GDScript, GDExtension or C++ and install an instance through
// RenderPipelineServer.set_pipeline(). When _render_scene() returns true for a view, the
// built-in Forward+/Mobile scene rendering passes are skipped for that view and the pipeline
// owns the whole frame for the view, including clearing and presenting to the render target.
class ScriptableRenderPipeline : public Resource {
	GDCLASS(ScriptableRenderPipeline, Resource);

	bool enabled = true;

protected:
	static void _bind_methods();

	GDVIRTUAL0(_initialize)
	GDVIRTUAL0(_finalize)
	GDVIRTUAL2(_begin_frame, double, int64_t)
	GDVIRTUAL1R(bool, _render_scene, const RenderPipelineContext *)
	GDVIRTUAL0(_end_frame)

public:
	void set_enabled(bool p_enabled);
	bool get_enabled() const { return enabled; }

	// Lifecycle hooks. The default implementations dispatch to the script/extension virtuals.
	// C++ subclasses may override these directly.
	virtual void notify_initialize();
	virtual void notify_finalize();
	virtual void call_begin_frame(double p_frame_step, int64_t p_frame);
	virtual bool call_render_scene(const RenderPipelineContext *p_context);
	virtual void call_end_frame();

	ScriptableRenderPipeline() {}
	virtual ~ScriptableRenderPipeline() {}
};

// Global registry for the active ScriptableRenderPipeline. Exposed to scripts as the
// RenderPipelineServer singleton.
class RenderPipelineServer : public Object {
	GDCLASS(RenderPipelineServer, Object);

	static RenderPipelineServer *singleton;

	Ref<ScriptableRenderPipeline> pipeline;
	bool pipeline_initialized = false;

	int64_t current_frame = 0;
	double current_time = 0.0;
	double current_time_step = 0.0;

	void _ensure_initialized();

protected:
	static void _bind_methods();

public:
	static RenderPipelineServer *get_singleton() { return singleton; }

	// Installs or replaces the active pipeline. Pass null (or call clear_pipeline()) to
	// return to the engine's built-in renderer.
	void set_pipeline(const Ref<ScriptableRenderPipeline> &p_pipeline);
	Ref<ScriptableRenderPipeline> get_pipeline() const { return pipeline; }
	void clear_pipeline();
	bool has_pipeline() const { return pipeline.is_valid(); }
	bool is_active() const { return pipeline.is_valid() && pipeline->get_enabled(); }

	// Internal rendering hooks called by the RD renderer.
	void begin_frame(double p_frame_step, int64_t p_frame, double p_time);
	bool render_scene(RenderDataRD *p_render_data, const Color &p_clear_color);
	void end_frame();

	RenderPipelineServer();
	~RenderPipelineServer();
};
