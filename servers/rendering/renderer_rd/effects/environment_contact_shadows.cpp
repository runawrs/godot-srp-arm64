/**************************************************************************/
/*  environment_contact_shadows.cpp                                       */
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

#include "environment_contact_shadows.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

static _FORCE_INLINE_ void contact_shadows_store_projection(const Projection &p_projection, float *p_array) {
	for (int column = 0; column < 4; column++) {
		for (int row = 0; row < 4; row++) {
			p_array[column * 4 + row] = p_projection.columns[column][row];
		}
	}
}

EnvironmentContactShadows::EnvironmentContactShadows() {
	Vector<String> modes;
	modes.push_back("\n");
	trace_shader.initialize(modes);
	trace_shader_version = trace_shader.version_create();
	trace_pipeline.create_compute_pipeline(trace_shader.version_get_shader(trace_shader_version, 0));
	filter_shader.initialize(modes);
	filter_shader_version = filter_shader.version_create();
	filter_pipeline.create_compute_pipeline(filter_shader.version_get_shader(filter_shader_version, 0));
	scene_ubo = RD::get_singleton()->uniform_buffer_create(sizeof(SceneData));
}

EnvironmentContactShadows::~EnvironmentContactShadows() {
	trace_pipeline.free();
	filter_pipeline.free();
	trace_shader.version_free(trace_shader_version);
	filter_shader.version_free(filter_shader_version);
	if (scene_ubo.is_valid()) {
		RD::get_singleton()->free_rid(scene_ubo);
	}
}

void EnvironmentContactShadows::_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers) {
	const Size2i size = p_render_buffers->get_internal_size();
	const uint32_t views = p_render_buffers->get_view_count();
	if (p_buffers.allocated && p_buffers.size == size && p_buffers.view_count == views) {
		return;
	}
	p_render_buffers->clear_context(RB_SCOPE_ENVIRONMENT_CONTACT_SHADOWS);
	p_buffers.allocated = true;
	p_buffers.size = size;
	p_buffers.view_count = views;
	const uint32_t usage = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
	const uint32_t layers = views * ENV_CONTACT_SHADOWS_MAX_LIGHTS;
	p_render_buffers->create_texture(RB_SCOPE_ENVIRONMENT_CONTACT_SHADOWS, RB_ENV_CONTACT_SHADOWS_RAW, RD::DATA_FORMAT_R16_SFLOAT, usage, RD::TEXTURE_SAMPLES_1, size, layers);
	p_render_buffers->create_texture(RB_SCOPE_ENVIRONMENT_CONTACT_SHADOWS, RB_ENV_CONTACT_SHADOWS_FINAL, RD::DATA_FORMAT_R16_SFLOAT, usage, RD::TEXTURE_SAMPLES_1, size, layers);
}

void EnvironmentContactShadows::process(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers, const EnvironmentContactShadowsSettings &p_settings, const Projection *p_projections, const Vector<LightData> &p_lights) {
	ERR_FAIL_COND(p_render_buffers.is_null());
	ERR_FAIL_COND(p_lights.is_empty());
	_allocate_buffers(p_render_buffers, p_buffers);

	const RID nearest = MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();

	for (uint32_t view = 0; view < p_buffers.view_count; view++) {
		SceneData scene_data;
		contact_shadows_store_projection(p_projections[view], scene_data.projection);
		contact_shadows_store_projection(p_projections[view].inverse(), scene_data.inv_projection);
		RD::get_singleton()->buffer_update(scene_ubo, 0, sizeof(SceneData), &scene_data);

		const RID depth = p_render_buffers->get_depth_texture(view);
		const StringName forward_scope = SNAME("forward_clustered");
		const StringName normal_name = SNAME("normal_roughness");
		ERR_CONTINUE(!p_render_buffers->has_texture(forward_scope, normal_name));
		const RID normal_roughness = p_render_buffers->get_texture_slice(forward_scope, normal_name, view, 0);

		// Submit all contact-shadow lights for this view in one compute list.
		// Each trace is explicitly synchronized before its matching filter.
		RD::ComputeListID list = RD::get_singleton()->compute_list_begin();

		for (const LightData &light : p_lights) {
			ERR_CONTINUE(light.texture_layer >= ENV_CONTACT_SHADOWS_MAX_LIGHTS);
			const uint32_t layer = view * ENV_CONTACT_SHADOWS_MAX_LIGHTS + light.texture_layer;
			const RID raw = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_CONTACT_SHADOWS, RB_ENV_CONTACT_SHADOWS_RAW, layer, 0);
			const RID final = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_CONTACT_SHADOWS, RB_ENV_CONTACT_SHADOWS_FINAL, layer, 0);

			{
				const RID shader = trace_shader.version_get_shader(trace_shader_version, 0);
				RD::Uniform depth_texture(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest, depth });
				RD::Uniform normal_texture(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ nearest, normal_roughness });
				RD::Uniform output_texture(RD::UNIFORM_TYPE_IMAGE, 2, raw);
				RD::Uniform scene_buffer(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 3, scene_ubo);
				TracePushConstant push = {};
				push.screen_size[0] = p_buffers.size.x;
				push.screen_size[1] = p_buffers.size.y;
				push.step_count = CLAMP(p_settings.step_count, 4, 64);
				push.light_type = light.light_type;
				push.length = MAX(p_settings.length, 0.01f);
				push.max_distance = MAX(p_settings.max_distance, 0.1f);
				push.fade_distance = CLAMP(p_settings.fade_distance, 0.0f, push.max_distance);
				push.opacity = CLAMP(p_settings.opacity, 0.0f, 1.0f);
				push.bias = MAX(p_settings.bias, 0.0f);
				push.thickness = MAX(p_settings.thickness, 0.001f);
				push.edge_fade = CLAMP(p_settings.edge_fade, 0.0f, 0.25f);
				push.near_plane = p_projections[view].get_z_near();
				push.orthogonal = p_projections[view].is_orthogonal() ? 1u : 0u;
				push.light_range = MAX(light.range, 0.001f);
				push.spot_cos = light.spot_cos;
				push.light_position[0] = light.position_view.x;
				push.light_position[1] = light.position_view.y;
				push.light_position[2] = light.position_view.z;
				push.light_position[3] = 1.0f;
				push.light_direction[0] = light.direction_view.x;
				push.light_direction[1] = light.direction_view.y;
				push.light_direction[2] = light.direction_view.z;
				push.light_direction[3] = 0.0f;

				RD::get_singleton()->compute_list_bind_compute_pipeline(list, trace_pipeline.get_rid());
				RD::get_singleton()->compute_list_bind_uniform_set(list, uniform_set_cache->get_cache(shader, 0, depth_texture, normal_texture, output_texture, scene_buffer), 0);
				RD::get_singleton()->compute_list_set_push_constant(list, &push, sizeof(push));
				RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.size.x, p_buffers.size.y, 1);
				RD::get_singleton()->compute_list_add_barrier(list);
			}

			{
				const RID shader = filter_shader.version_get_shader(filter_shader_version, 0);
				RD::Uniform input_texture(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest, raw });
				RD::Uniform depth_texture(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ nearest, depth });
				RD::Uniform normal_texture(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>{ nearest, normal_roughness });
				RD::Uniform output_texture(RD::UNIFORM_TYPE_IMAGE, 3, final);
				RD::Uniform scene_buffer(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 4, scene_ubo);
				FilterPushConstant push = {};
				push.screen_size[0] = p_buffers.size.x;
				push.screen_size[1] = p_buffers.size.y;
				push.radius = p_settings.filter_enabled ? CLAMP(p_settings.filter_radius, 0, 2) : 0;
				push.depth_sigma = MAX(p_settings.filter_depth_sigma, 0.001f);
				push.normal_power = MAX(p_settings.filter_normal_power, 1.0f);

				RD::get_singleton()->compute_list_bind_compute_pipeline(list, filter_pipeline.get_rid());
				RD::get_singleton()->compute_list_bind_uniform_set(list, uniform_set_cache->get_cache(shader, 0, input_texture, depth_texture, normal_texture, output_texture, scene_buffer), 0);
				RD::get_singleton()->compute_list_set_push_constant(list, &push, sizeof(push));
				RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.size.x, p_buffers.size.y, 1);
			}
		}

		RD::get_singleton()->compute_list_end();
	}
}
