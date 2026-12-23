/**************************************************************************/
/*  taa.h                                                                 */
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

#pragma once
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#include "servers/rendering/renderer_rd/shaders/effects/taa_resolve.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/taa_sharpen.glsl.gen.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"

namespace RendererRD {

class TAA {
public:
	TAA();
	~TAA();

	void process(Ref<RenderSceneBuffersRD> p_render_buffers, RD::DataFormat p_format, const Vector2 &p_current_jitter, bool p_reset_history);

private:
	struct TAAResolvePushConstant {
		float resolution_width;
		float resolution_height;
		float inv_resolution_width;
		float inv_resolution_height;

		float current_jitter_x;
		float current_jitter_y;
		float history_weight;
		float max_history_frames;

		float motion_history_weight;
		float motion_speed_limit;
		float depth_rejection;
		float velocity_rejection;

		float speed_rejection_strength;
		float variance_clip_gamma;
		float anti_flicker;
		float history_rejection_strength;

		float history_sharpening;
		float history_anti_ringing;
		float quality;
		float reset_history;

		float sky_silhouette_enabled;
		float sky_edge_radius;
		float sky_history_floor;
		float sky_depth_rejection;

		float sky_velocity_rejection;
		float sky_clip_relaxation;
		float sky_sharpen_suppression;
		float sky_geometry_motion_attach;
	};

	struct TAASharpenPushConstant {
		float resolution_width;
		float resolution_height;
		float inv_resolution_width;
		float inv_resolution_height;
		float sharpness;
		float anti_ringing;
		float sky_silhouette_enabled;
		float sky_edge_radius;

		float sky_sharpen_suppression;
		float pad_0;
		float pad_1;
		float pad_2;
	};

	TaaResolveShaderRD resolve_shader;
	TaaSharpenShaderRD sharpen_shader;
	RID resolve_shader_version;
	RID sharpen_shader_version;
	RID resolve_pipeline;
	RID sharpen_pipeline;

	void resolve(RID p_frame, RID p_resolved, RID p_depth, RID p_velocity, RID p_prev_velocity, RID p_history, RID p_history_depth, RID p_history_meta, RID p_output_depth, RID p_output_meta, const Size2i &p_resolution, const Vector2 &p_current_jitter, bool p_reset_history);
	void sharpen(RID p_resolved, RID p_output, RID p_depth, const Size2i &p_resolution);
};

} // namespace RendererRD
