/**************************************************************************/
/*  environment_contact_shadows.h                                         */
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
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#include "core/math/vector3.h"
#include "core/templates/vector.h"
#include "servers/rendering/environment_contact_shadows_settings.h"
#include "servers/rendering/renderer_rd/pipeline_deferred_rd.h"
#include "servers/rendering/renderer_rd/shaders/effects/environment_contact_shadows_filter.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/environment_contact_shadows_trace.glsl.gen.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"

#define RB_SCOPE_ENVIRONMENT_CONTACT_SHADOWS SNAME("environment_contact_shadows")
#define RB_ENV_CONTACT_SHADOWS_RAW SNAME("raw")
#define RB_ENV_CONTACT_SHADOWS_FINAL SNAME("final")
#define ENV_CONTACT_SHADOWS_MAX_LIGHTS 8

namespace RendererRD {

class EnvironmentContactShadows {
public:
	enum LightType : uint32_t {
		LIGHT_TYPE_DIRECTIONAL = 0,
		LIGHT_TYPE_OMNI = 1,
		LIGHT_TYPE_SPOT = 2,
	};

	struct LightData {
		uint32_t texture_layer = 0;
		uint32_t light_type = LIGHT_TYPE_DIRECTIONAL;
		uint32_t light_index = 0;
		Vector3 position_view;
		Vector3 direction_view;
		float range = 0.0f;
		float spot_cos = -1.0f;
	};

	struct RenderBuffers {
		bool allocated = false;
		Size2i size;
		uint32_t view_count = 0;
	};

private:
	struct SceneData {
		float projection[16];
		float inv_projection[16];
	};

	struct TracePushConstant {
		int32_t screen_size[2];
		uint32_t step_count;
		uint32_t light_type;
		float length;
		float max_distance;
		float fade_distance;
		float opacity;
		float bias;
		float thickness;
		float edge_fade;
		float near_plane;
		uint32_t orthogonal;
		float light_range;
		float spot_cos;
		float pad0;
		float light_position[4];
		float light_direction[4];
	};

	struct FilterPushConstant {
		int32_t screen_size[2];
		int32_t radius;
		float depth_sigma;
		float normal_power;
		float pad[3];
	};

	EnvironmentContactShadowsTraceShaderRD trace_shader;
	RID trace_shader_version;
	PipelineDeferredRD trace_pipeline;
	EnvironmentContactShadowsFilterShaderRD filter_shader;
	RID filter_shader_version;
	PipelineDeferredRD filter_pipeline;
	RID scene_ubo;

	void _allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers);

public:
	EnvironmentContactShadows();
	~EnvironmentContactShadows();

	void process(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers, const EnvironmentContactShadowsSettings &p_settings, const Projection *p_projections, const Vector<LightData> &p_lights);
};

} // namespace RendererRD
