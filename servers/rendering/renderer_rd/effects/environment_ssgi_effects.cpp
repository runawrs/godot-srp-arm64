/**************************************************************************/
/*  environment_ssgi_effects.cpp                                          */
/**************************************************************************/
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#include "environment_ssgi_effects.h"

#include "core/math/math_funcs.h"
#include "servers/rendering/renderer_rd/framebuffer_cache_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

static _FORCE_INLINE_ void ssgi_store_projection(const Projection &p_projection, float *p_array) {
	for (int column = 0; column < 4; column++) for (int row = 0; row < 4; row++) p_array[column * 4 + row] = p_projection.columns[column][row];
}
static _FORCE_INLINE_ void ssgi_store_transform(const Transform3D &p_transform, float *p_array) {
	Projection projection(p_transform);
	ssgi_store_projection(projection, p_array);
}

EnvironmentSSGIEffects::EnvironmentSSGIEffects() {
	Vector<String> modes;
	modes.push_back("\n");
#define INIT_SHADER(NAME) shaders.NAME##_shader.initialize(modes); shaders.NAME##_version = shaders.NAME##_shader.version_create(); shaders.NAME##_pipeline.create_compute_pipeline(shaders.NAME##_shader.version_get_shader(shaders.NAME##_version, 0));
	INIT_SHADER(hiz_copy)
	INIT_SHADER(hiz_reduce)
	INIT_SHADER(radiance_copy)
	INIT_SHADER(radiance_reduce)
	INIT_SHADER(trace)
	INIT_SHADER(hit_resolve)
	INIT_SHADER(prefilter)
	INIT_SHADER(temporal)
	INIT_SHADER(atrous)
	INIT_SHADER(second_temporal)
	INIT_SHADER(composite)
#undef INIT_SHADER
	shaders.scene_ubo = RD::get_singleton()->uniform_buffer_create(sizeof(SceneData));
}

EnvironmentSSGIEffects::~EnvironmentSSGIEffects() {
#define FREE_SHADER(NAME) shaders.NAME##_pipeline.free(); shaders.NAME##_shader.version_free(shaders.NAME##_version);
	FREE_SHADER(hiz_copy)
	FREE_SHADER(hiz_reduce)
	FREE_SHADER(radiance_copy)
	FREE_SHADER(radiance_reduce)
	FREE_SHADER(trace)
	FREE_SHADER(hit_resolve)
	FREE_SHADER(prefilter)
	FREE_SHADER(temporal)
	FREE_SHADER(atrous)
	FREE_SHADER(second_temporal)
	FREE_SHADER(composite)
#undef FREE_SHADER
	if (shaders.scene_ubo.is_valid()) RD::get_singleton()->free_rid(shaders.scene_ubo);
}

void EnvironmentSSGIEffects::_clear_history(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers) {
	if (!p_buffers.allocated) return;
	const Color zero(0, 0, 0, 0);
	const StringName names[] = {
		RB_ENV_SSGI_HISTORY_COLOR_0, RB_ENV_SSGI_HISTORY_COLOR_1,
		RB_ENV_SSGI_HISTORY_META_0, RB_ENV_SSGI_HISTORY_META_1,
		RB_ENV_SSGI_HISTORY_MOMENTS_0, RB_ENV_SSGI_HISTORY_MOMENTS_1,
		RB_ENV_SSGI_SECOND_HISTORY_0, RB_ENV_SSGI_SECOND_HISTORY_1,
	};
	for (const StringName &name : names) RD::get_singleton()->texture_clear(p_render_buffers->get_texture(RB_SCOPE_ENVIRONMENT_SSGI, name), zero, 0, 1, 0, p_buffers.view_count);
	RD::get_singleton()->texture_clear(p_render_buffers->get_texture(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_RADIANCE_0), zero, 0, p_buffers.mip_count, 0, p_buffers.view_count);
	RD::get_singleton()->texture_clear(p_render_buffers->get_texture(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_RADIANCE_1), zero, 0, p_buffers.mip_count, 0, p_buffers.view_count);
	p_buffers.history_index = 0;
	p_buffers.frame_index = 0;
	p_buffers.history_valid = false;
	p_buffers.radiance_valid = false;
}

void EnvironmentSSGIEffects::_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers) {
	const Size2i size = p_render_buffers->get_internal_size();
	const uint32_t views = p_render_buffers->get_view_count();
	if (p_buffers.allocated && p_buffers.size == size && p_buffers.view_count == views) return;
	p_render_buffers->clear_context(RB_SCOPE_ENVIRONMENT_SSGI);
	p_buffers.size = size;
	p_buffers.view_count = views;
	p_buffers.mip_count = uint32_t(Math::floor(Math::log2(static_cast<float>(MAX(size.x, size.y))))) + 1;
	p_buffers.allocated = true;
	p_buffers.history_index = 0;
	p_buffers.frame_index = 0;
	p_buffers.history_valid = false;
	p_buffers.radiance_valid = false;

	const uint32_t compute_usage = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
	p_render_buffers->create_texture(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_HIZ, RD::DATA_FORMAT_R32_SFLOAT, compute_usage, RD::TEXTURE_SAMPLES_1, size, views, p_buffers.mip_count);
	p_render_buffers->create_texture(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_RADIANCE_0, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, compute_usage, RD::TEXTURE_SAMPLES_1, size, views, p_buffers.mip_count);
	p_render_buffers->create_texture(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_RADIANCE_1, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, compute_usage, RD::TEXTURE_SAMPLES_1, size, views, p_buffers.mip_count);
	const StringName compute_names[] = {
		RB_ENV_SSGI_HIT_DATA, RB_ENV_SSGI_HIT_SUMMARY, RB_ENV_SSGI_RAW, RB_ENV_SSGI_BOOTSTRAP_INFO, RB_ENV_SSGI_PREFILTERED,
		RB_ENV_SSGI_HISTORY_COLOR_0, RB_ENV_SSGI_HISTORY_COLOR_1,
		RB_ENV_SSGI_HISTORY_META_0, RB_ENV_SSGI_HISTORY_META_1,
		RB_ENV_SSGI_HISTORY_MOMENTS_0, RB_ENV_SSGI_HISTORY_MOMENTS_1,
		RB_ENV_SSGI_DENOISE_0, RB_ENV_SSGI_DENOISE_1,
		RB_ENV_SSGI_SECOND_HISTORY_0, RB_ENV_SSGI_SECOND_HISTORY_1,
	};
	for (const StringName &name : compute_names) p_render_buffers->create_texture(RB_SCOPE_ENVIRONMENT_SSGI, name, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, compute_usage, RD::TEXTURE_SAMPLES_1, size, views);

	const uint32_t material_usage = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT;
	p_render_buffers->create_texture(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_ALBEDO, RD::DATA_FORMAT_R8G8B8A8_UNORM, material_usage, RD::TEXTURE_SAMPLES_1, size, views);
	p_render_buffers->create_texture(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_NORMAL, RD::DATA_FORMAT_R8G8B8A8_UNORM, material_usage, RD::TEXTURE_SAMPLES_1, size, views);
	p_render_buffers->create_texture(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_ORM, RD::DATA_FORMAT_R8G8B8A8_UNORM, material_usage, RD::TEXTURE_SAMPLES_1, size, views);
	p_render_buffers->create_texture(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_EMISSION, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, material_usage, RD::TEXTURE_SAMPLES_1, size, views);
	p_render_buffers->create_texture(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_DEPTH, RD::DATA_FORMAT_R32_SFLOAT, material_usage, RD::TEXTURE_SAMPLES_1, size, views);
	const RD::DataFormat depth_format = RD::get_singleton()->texture_is_format_supported_for_usage(RD::DATA_FORMAT_D16_UNORM, RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) ? RD::DATA_FORMAT_D16_UNORM : RD::DATA_FORMAT_X8_D24_UNORM_PACK32;
	p_render_buffers->create_texture(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_FB_DEPTH, depth_format, RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, RD::TEXTURE_SAMPLES_1, size, views);
	_clear_history(p_render_buffers, p_buffers);
}

void EnvironmentSSGIEffects::prepare_material_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers) {
	ERR_FAIL_COND(p_render_buffers.is_null());
	_allocate_buffers(p_render_buffers, p_buffers);
}

RID EnvironmentSSGIEffects::get_material_framebuffer(Ref<RenderSceneBuffersRD> p_render_buffers, const RenderBuffers &p_buffers, uint32_t p_view) const {
	ERR_FAIL_COND_V(p_render_buffers.is_null(), RID());
	ERR_FAIL_UNSIGNED_INDEX_V(p_view, p_buffers.view_count, RID());
	return FramebufferCacheRD::get_singleton()->get_cache(
		p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_ALBEDO, p_view, 0),
		p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_NORMAL, p_view, 0),
		p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_ORM, p_view, 0),
		p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_EMISSION, p_view, 0),
		p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_DEPTH, p_view, 0),
		p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_FB_DEPTH, p_view, 0));
}

// [中文说明] 完整顺序：深度/辐射金字塔 → 命中追踪 → 命中点重投影/保守启动种子 → 自适应预滤波 → 快速接收点时域 → 空间降噪 → 低频第二时域 → 合成。
void EnvironmentSSGIEffects::process(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &p_buffers, const EnvironmentSSGISettings &s, const Projection *p_projections, const Transform3D &p_transform, const EnvironmentData &env) {
	ERR_FAIL_COND(p_render_buffers.is_null());
	_allocate_buffers(p_render_buffers, p_buffers);
	bool camera_cut = !p_buffers.radiance_valid;
	if (p_buffers.radiance_valid) {
		const float distance = p_buffers.previous_transform.origin.distance_to(p_transform.origin);
		const Vector3 pf = -p_buffers.previous_transform.basis.get_column(2).normalized();
		const Vector3 cf = -p_transform.basis.get_column(2).normalized();
		const float angle = Math::rad_to_deg(Math::acos(CLAMP(pf.dot(cf), -1.0f, 1.0f)));
		camera_cut = distance > s.camera_cut_distance || angle > s.camera_cut_angle_degrees;
	}
	if (camera_cut) _clear_history(p_render_buffers, p_buffers);

	SceneData scene;
	for (uint32_t view = 0; view < p_buffers.view_count && view < MAX_VIEWS; view++) {
		ssgi_store_projection(p_projections[view], scene.projection[view]);
		ssgi_store_projection(p_projections[view].inverse(), scene.inv_projection[view]);
	}
	ssgi_store_transform(p_transform, scene.camera_transform);
	const Color ambient = env.ambient_color.srgb_to_linear();
	scene.ambient_color[0] = ambient.r; scene.ambient_color[1] = ambient.g; scene.ambient_color[2] = ambient.b; scene.ambient_color[3] = 1.0f;
	scene.ambient_data[0] = env.ambient_energy;
	scene.fog_params0[0] = env.fog.density; scene.fog_params0[1] = env.fog.height; scene.fog_params0[2] = env.fog.height_density; scene.fog_params0[3] = env.fog.depth_curve;
	scene.fog_params1[0] = env.fog.depth_begin; scene.fog_params1[1] = env.fog.depth_end; scene.fog_params1[2] = env.fog.volumetric_inv_length; scene.fog_params1[3] = env.fog.volumetric_detail_spread;
	scene.fog_flags[0] = env.fog.fog_enabled ? 1u : 0u; scene.fog_flags[1] = env.fog.depth_mode ? 1u : 0u; scene.fog_flags[2] = env.fog.volumetric_enabled ? 1u : 0u;
	RD::get_singleton()->buffer_update(shaders.scene_ubo, 0, sizeof(SceneData), &scene);

	const RID nearest = MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RID linear = MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	UniformSetCacheRD *cache = UniformSetCacheRD::get_singleton();
	const uint32_t write_index = 1u - p_buffers.history_index;
	const StringName previous_radiance_name = p_buffers.history_index ? RB_ENV_SSGI_RADIANCE_1 : RB_ENV_SSGI_RADIANCE_0;
	const StringName current_radiance_name = write_index ? RB_ENV_SSGI_RADIANCE_1 : RB_ENV_SSGI_RADIANCE_0;
	const StringName previous_color_name = p_buffers.history_index ? RB_ENV_SSGI_HISTORY_COLOR_1 : RB_ENV_SSGI_HISTORY_COLOR_0;
	const StringName current_color_name = write_index ? RB_ENV_SSGI_HISTORY_COLOR_1 : RB_ENV_SSGI_HISTORY_COLOR_0;
	const StringName previous_meta_name = p_buffers.history_index ? RB_ENV_SSGI_HISTORY_META_1 : RB_ENV_SSGI_HISTORY_META_0;
	const StringName current_meta_name = write_index ? RB_ENV_SSGI_HISTORY_META_1 : RB_ENV_SSGI_HISTORY_META_0;
	const StringName previous_moments_name = p_buffers.history_index ? RB_ENV_SSGI_HISTORY_MOMENTS_1 : RB_ENV_SSGI_HISTORY_MOMENTS_0;
	const StringName current_moments_name = write_index ? RB_ENV_SSGI_HISTORY_MOMENTS_1 : RB_ENV_SSGI_HISTORY_MOMENTS_0;
	const StringName previous_second_name = p_buffers.history_index ? RB_ENV_SSGI_SECOND_HISTORY_1 : RB_ENV_SSGI_SECOND_HISTORY_0;
	const StringName current_second_name = write_index ? RB_ENV_SSGI_SECOND_HISTORY_1 : RB_ENV_SSGI_SECOND_HISTORY_0;

	for (uint32_t view = 0; view < p_buffers.view_count; view++) {
		const RID depth = p_render_buffers->get_depth_texture(view);
		const RID color = p_render_buffers->get_internal_texture(view);
		const RID velocity = p_render_buffers->get_velocity_buffer(false, view);
		const RID albedo = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_ALBEDO, view, 0);
		const RID normal = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_NORMAL, view, 0);
		const RID orm = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_ORM, view, 0);
		const RID emission = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_MATERIAL_EMISSION, view, 0);
		const RID hiz0 = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_HIZ, view, 0);

		// [中文说明] 生成线性深度金字塔，供分层屏幕空间射线使用。
		// Linear depth pyramid.
		{
			const RID shader = shaders.hiz_copy_shader.version_get_shader(shaders.hiz_copy_version, 0);
			RD::Uniform u0(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest, depth }); RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, hiz0); RD::Uniform u2(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 2, shaders.scene_ubo);
			struct { int32_t size[2]; uint32_t view; uint32_t pad; } pc = { { p_buffers.size.x, p_buffers.size.y }, view, 0 };
			RD::ComputeListID list = RD::get_singleton()->compute_list_begin(); RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.hiz_copy_pipeline.get_rid()); RD::get_singleton()->compute_list_bind_uniform_set(list, cache->get_cache(shader, 0, u0, u1, u2), 0); RD::get_singleton()->compute_list_set_push_constant(list, &pc, sizeof(pc)); RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.size.x, p_buffers.size.y, 1); RD::get_singleton()->compute_list_end();
		}
		for (uint32_t mip = 1; mip < p_buffers.mip_count; mip++) {
			const Size2i ms = p_render_buffers->get_texture_slice_size(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_HIZ, mip);
			const RID src = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_HIZ, view, mip - 1); const RID dst = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_HIZ, view, mip);
			const RID shader = shaders.hiz_reduce_shader.version_get_shader(shaders.hiz_reduce_version, 0); RD::Uniform u0(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest, src }); RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, dst); CopyPush pc = { { ms.x, ms.y }, { 0, 0 } };
			RD::ComputeListID list = RD::get_singleton()->compute_list_begin(); RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.hiz_reduce_pipeline.get_rid()); RD::get_singleton()->compute_list_bind_uniform_set(list, cache->get_cache(shader, 0, u0, u1), 0); RD::get_singleton()->compute_list_set_push_constant(list, &pc, sizeof(pc)); RD::get_singleton()->compute_list_dispatch_threads(list, ms.x, ms.y, 1); RD::get_singleton()->compute_list_end();
		}

		// [中文说明] 在 SSGI 合成前保存当前场景颜色金字塔；下一帧的命中点会通过运动矢量读取它。
		// Store the current diffuse scene color in a mip pyramid before SSGI is composited.
		const RID current_radiance0 = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, current_radiance_name, view, 0);
		{
			const RID shader = shaders.radiance_copy_shader.version_get_shader(shaders.radiance_copy_version, 0); RD::Uniform u0(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest, color }); RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, current_radiance0); CopyPush pc = { { p_buffers.size.x, p_buffers.size.y }, { 0, 0 } };
			RD::ComputeListID list = RD::get_singleton()->compute_list_begin(); RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.radiance_copy_pipeline.get_rid()); RD::get_singleton()->compute_list_bind_uniform_set(list, cache->get_cache(shader, 0, u0, u1), 0); RD::get_singleton()->compute_list_set_push_constant(list, &pc, sizeof(pc)); RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.size.x, p_buffers.size.y, 1); RD::get_singleton()->compute_list_end();
		}
		for (uint32_t mip = 1; mip < p_buffers.mip_count; mip++) {
			const Size2i ms = p_render_buffers->get_texture_slice_size(RB_SCOPE_ENVIRONMENT_SSGI, current_radiance_name, mip); const RID src = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, current_radiance_name, view, mip - 1); const RID dst = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, current_radiance_name, view, mip);
			const RID shader = shaders.radiance_reduce_shader.version_get_shader(shaders.radiance_reduce_version, 0); RD::Uniform u0(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest, src }); RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, dst); CopyPush pc = { { ms.x, ms.y }, { 0, 0 } };
			RD::ComputeListID list = RD::get_singleton()->compute_list_begin(); RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.radiance_reduce_pipeline.get_rid()); RD::get_singleton()->compute_list_bind_uniform_set(list, cache->get_cache(shader, 0, u0, u1), 0); RD::get_singleton()->compute_list_set_push_constant(list, &pc, sizeof(pc)); RD::get_singleton()->compute_list_dispatch_threads(list, ms.x, ms.y, 1); RD::get_singleton()->compute_list_end();
		}

		const RID hit = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_HIT_DATA, view, 0);
		const RID hit_summary = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_HIT_SUMMARY, view, 0);
		const RID previous_meta = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, previous_meta_name, view, 0);
		const RID raw = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_RAW, view, 0);
		const RID bootstrap_info = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_BOOTSTRAP_INFO, view, 0);
		const uint32_t ray_count = uint32_t(CLAMP(s.ray_count, 1, 8));

		// [中文说明] 每条射线独立追踪并解析命中辐射。resolved_gi 在命中解析 Shader 中使用在线平均，
		// 因此 Ray Count=1 保持旧行为，Ray Count>1 才会真实增加当前帧样本，而不是只放开 Inspector。
		for (uint32_t ray_index = 0; ray_index < ray_count; ray_index++) {
			{
				const RID shader = shaders.trace_shader.version_get_shader(shaders.trace_version, 0); RD::Uniform u0(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest, p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_HIZ, view, 0, 1, p_buffers.mip_count) }); RD::Uniform u1(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ nearest, normal }); RD::Uniform u2(RD::UNIFORM_TYPE_IMAGE, 2, hit); RD::Uniform u3(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 3, shaders.scene_ubo);
				TracePush pc = { { p_buffers.size.x, p_buffers.size.y }, CLAMP(s.max_steps, 4, 128), p_buffers.frame_index, view, s.max_distance, s.step_length, s.thickness, s.contact_bias, s.edge_fade, CLAMP(s.far_fade_start, 0.0f, 0.99f), ray_index, ray_count };
				RD::ComputeListID list = RD::get_singleton()->compute_list_begin(); RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.trace_pipeline.get_rid()); RD::get_singleton()->compute_list_bind_uniform_set(list, cache->get_cache(shader, 0, u0, u1, u2, u3), 0); RD::get_singleton()->compute_list_set_push_constant(list, &pc, sizeof(pc)); RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.size.x, p_buffers.size.y, 1); RD::get_singleton()->compute_list_end();
			}

			{
				const RID shader = shaders.hit_resolve_shader.version_get_shader(shaders.hit_resolve_version, 0);
				RD::Uniform u0(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest, hit }); RD::Uniform u1(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ linear, p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, current_radiance_name, view, 0, 1, p_buffers.mip_count) }); RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>{ linear, p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, previous_radiance_name, view, 0, 1, p_buffers.mip_count) }); RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>{ nearest, velocity }); RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>{ nearest, hiz0 }); RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>{ nearest, normal }); RD::Uniform u6(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>{ linear, emission }); RD::Uniform u7(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>{ nearest, previous_meta }); RD::Uniform u8(RD::UNIFORM_TYPE_IMAGE, 8, raw); RD::Uniform u9(RD::UNIFORM_TYPE_IMAGE, 9, bootstrap_info); RD::Uniform u10(RD::UNIFORM_TYPE_IMAGE, 10, hit_summary); RD::Uniform u11(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 11, shaders.scene_ubo);
				HitResolvePush pc = { { p_buffers.size.x, p_buffers.size.y }, p_buffers.radiance_valid ? 1u : 0u, s.hit_reprojection_enabled ? 1u : 0u, s.current_frame_fallback ? 1u : 0u, s.radiance_mip, s.hit_velocity_scale, s.hit_depth_rejection, s.hit_normal_rejection, s.bounce_clamp, s.environment_contribution, s.emission_contribution, s.ao_radius, view, s.bootstrap_enabled ? 1u : 0u, ray_index, ray_count };
				RD::ComputeListID list = RD::get_singleton()->compute_list_begin(); RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.hit_resolve_pipeline.get_rid()); RD::get_singleton()->compute_list_bind_uniform_set(list, cache->get_cache(shader, 0, u0,u1,u2,u3,u4,u5,u6,u7,u8,u9,u10,u11), 0); RD::get_singleton()->compute_list_set_push_constant(list, &pc, sizeof(pc)); RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.size.x, p_buffers.size.y, 1); RD::get_singleton()->compute_list_end();
			}
		}

		const RID prefiltered = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, RB_ENV_SSGI_PREFILTERED, view, 0);
		{
			const RID shader = shaders.prefilter_shader.version_get_shader(shaders.prefilter_version, 0); RD::Uniform u0(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest, raw }); RD::Uniform u1(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ nearest, hiz0 }); RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>{ nearest, normal }); RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>{ nearest, orm }); RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>{ nearest, bootstrap_info }); RD::Uniform u5(RD::UNIFORM_TYPE_IMAGE, 5, prefiltered);
			PrefilterPush pc = { { p_buffers.size.x, p_buffers.size.y }, CLAMP(s.prefilter_radius, 0, 3), s.prefilter_strength, s.prefilter_depth_sigma, s.prefilter_normal_power, s.prefilter_roughness_response, s.prefilter_enabled ? 1u : 0u, 0u };
			RD::ComputeListID list = RD::get_singleton()->compute_list_begin(); RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.prefilter_pipeline.get_rid()); RD::get_singleton()->compute_list_bind_uniform_set(list, cache->get_cache(shader, 0, u0,u1,u2,u3,u4,u5), 0); RD::get_singleton()->compute_list_set_push_constant(list, &pc, sizeof(pc)); RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.size.x, p_buffers.size.y, 1); RD::get_singleton()->compute_list_end();
		}

		const RID previous_color = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, previous_color_name, view, 0); const RID previous_moments = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, previous_moments_name, view, 0); const RID current_color = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, current_color_name, view, 0); const RID current_meta = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, current_meta_name, view, 0); const RID current_moments = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, current_moments_name, view, 0);
		{
			const RID shader = shaders.temporal_shader.version_get_shader(shaders.temporal_version, 0); RD::Uniform u0(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest, prefiltered }); RD::Uniform u1(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ linear, previous_color }); RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>{ nearest, previous_meta }); RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>{ nearest, previous_moments }); RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>{ nearest, velocity }); RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>{ nearest, hiz0 }); RD::Uniform u6(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>{ nearest, normal }); RD::Uniform u7(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>{ nearest, orm }); RD::Uniform u8(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 8, Vector<RID>{ nearest, hit_summary }); RD::Uniform u9(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 9, Vector<RID>{ nearest, bootstrap_info }); RD::Uniform u10(RD::UNIFORM_TYPE_IMAGE, 10, current_color); RD::Uniform u11(RD::UNIFORM_TYPE_IMAGE, 11, current_meta); RD::Uniform u12(RD::UNIFORM_TYPE_IMAGE, 12, current_moments);
			TemporalPush pc = { { p_buffers.size.x, p_buffers.size.y }, s.history_weight, s.motion_history_weight, s.miss_decay, s.depth_rejection, s.normal_rejection, s.roughness_rejection, s.velocity_scale, s.max_history_frames, s.variance_clip_gamma, s.history_ramp_frames, s.bootstrap_initial_current_weight, s.bootstrap_emissive_clamp, s.bootstrap_frames, s.motion_start_pixels, s.motion_full_pixels, s.motion_clip_relaxation, s.temporal_enabled ? 1u : 0u, (s.temporal_enabled && p_buffers.history_valid) ? 1u : 0u, uint32_t(CLAMP(s.history_search_radius, 0, 2)), s.bootstrap_enabled ? 1u : 0u, s.temporal_hold_last_on_miss ? 1u : 0u, s.temporal_soft_invalid_hold ? 1u : 0u };
			RD::ComputeListID list = RD::get_singleton()->compute_list_begin(); RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.temporal_pipeline.get_rid()); RD::get_singleton()->compute_list_bind_uniform_set(list, cache->get_cache(shader, 0, u0,u1,u2,u3,u4,u5,u6,u7,u8,u9,u10,u11,u12), 0); RD::get_singleton()->compute_list_set_push_constant(list, &pc, sizeof(pc)); RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.size.x, p_buffers.size.y, 1); RD::get_singleton()->compute_list_end();
		}

		RID filtered = current_color;
		const int iterations = CLAMP(s.denoise_iterations, 0, 5);
		for (int iteration = 0; iteration < iterations; iteration++) {
			const RID output = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, (iteration & 1) ? RB_ENV_SSGI_DENOISE_1 : RB_ENV_SSGI_DENOISE_0, view, 0); const RID shader = shaders.atrous_shader.version_get_shader(shaders.atrous_version, 0); RD::Uniform u0(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ linear, filtered }); RD::Uniform u1(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ nearest, current_moments }); RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>{ nearest, hiz0 }); RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>{ nearest, normal }); RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>{ nearest, orm }); RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>{ nearest, albedo }); RD::Uniform u6(RD::UNIFORM_TYPE_IMAGE, 6, output); AtrousPush pc = { { p_buffers.size.x, p_buffers.size.y }, 1 << iteration, s.denoise_depth_sigma, s.denoise_normal_power, s.denoise_luminance_sigma, s.denoise_roughness_response, 0.0f };
			RD::ComputeListID list = RD::get_singleton()->compute_list_begin(); RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.atrous_pipeline.get_rid()); RD::get_singleton()->compute_list_bind_uniform_set(list, cache->get_cache(shader, 0, u0,u1,u2,u3,u4,u5,u6), 0); RD::get_singleton()->compute_list_set_push_constant(list, &pc, sizeof(pc)); RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.size.x, p_buffers.size.y, 1); RD::get_singleton()->compute_list_end(); filtered = output;
		}

		const RID previous_second = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, previous_second_name, view, 0); const RID current_second = p_render_buffers->get_texture_slice(RB_SCOPE_ENVIRONMENT_SSGI, current_second_name, view, 0);
		{
			const RID shader = shaders.second_temporal_shader.version_get_shader(shaders.second_temporal_version, 0); RD::Uniform u0(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ linear, current_color }); RD::Uniform u1(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ linear, filtered }); RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>{ linear, previous_second }); RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>{ nearest, previous_meta }); RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>{ nearest, velocity }); RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>{ nearest, hiz0 }); RD::Uniform u6(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>{ nearest, normal }); RD::Uniform u7(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>{ nearest, current_moments }); RD::Uniform u8(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 8, Vector<RID>{ nearest, bootstrap_info }); RD::Uniform u9(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 9, Vector<RID>{ nearest, hit_summary }); RD::Uniform u10(RD::UNIFORM_TYPE_IMAGE, 10, current_second);
			SecondTemporalPush pc = { { p_buffers.size.x, p_buffers.size.y }, s.denoise_strength, s.second_history_weight, s.motion_history_weight, s.depth_rejection, s.normal_rejection, s.velocity_scale, s.motion_start_pixels, s.motion_full_pixels, s.history_ramp_frames, s.second_change_threshold, s.second_temporal_enabled ? 1u : 0u, (s.second_temporal_enabled && p_buffers.history_valid) ? 1u : 0u, s.second_low_frequency_mode ? 1u : 0u, s.second_hold_last_on_miss ? 1u : 0u, s.second_miss_decay, s.temporal_soft_invalid_hold ? 1u : 0u };
			RD::ComputeListID list = RD::get_singleton()->compute_list_begin(); RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.second_temporal_pipeline.get_rid()); RD::get_singleton()->compute_list_bind_uniform_set(list, cache->get_cache(shader, 0, u0,u1,u2,u3,u4,u5,u6,u7,u8,u9,u10), 0); RD::get_singleton()->compute_list_set_push_constant(list, &pc, sizeof(pc)); RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.size.x, p_buffers.size.y, 1); RD::get_singleton()->compute_list_end();
		}

		{
			const RID shader = shaders.composite_shader.version_get_shader(shaders.composite_version, 0); RD::Uniform u0(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest, raw }); RD::Uniform u1(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ linear, prefiltered }); RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>{ linear, current_color }); RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>{ linear, filtered }); RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>{ linear, current_second }); RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>{ nearest, current_moments }); RD::Uniform u6(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>{ nearest, hit_summary }); RD::Uniform u7(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>{ nearest, hiz0 }); RD::Uniform u8(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 8, Vector<RID>{ nearest, albedo }); RD::Uniform u9(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 9, Vector<RID>{ nearest, orm }); RD::Uniform u10(RD::UNIFORM_TYPE_IMAGE, 10, color); RD::Uniform u11(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 11, Vector<RID>{ nearest, emission }); RD::Uniform u12(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 12, Vector<RID>{ linear, env.fog.volumetric_fog_texture }); RD::Uniform u13(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 13, shaders.scene_ubo); RD::Uniform u14(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 14, Vector<RID>{ nearest, bootstrap_info });
			CompositePush pc = { { p_buffers.size.x, p_buffers.size.y }, s.denoise_strength, s.intensity, s.max_added_luminance, s.indirect_saturation, s.material_ao_strength, s.ao_enabled ? 1u : 0u, s.ao_strength, s.ao_existing_light_influence, s.second_temporal_enabled ? 1u : 0u, s.debug_view, view };
			RD::ComputeListID list = RD::get_singleton()->compute_list_begin(); RD::get_singleton()->compute_list_bind_compute_pipeline(list, shaders.composite_pipeline.get_rid()); RD::get_singleton()->compute_list_bind_uniform_set(list, cache->get_cache(shader, 0, u0,u1,u2,u3,u4,u5,u6,u7,u8,u9,u10,u11,u12,u13,u14), 0); RD::get_singleton()->compute_list_set_push_constant(list, &pc, sizeof(pc)); RD::get_singleton()->compute_list_dispatch_threads(list, p_buffers.size.x, p_buffers.size.y, 1); RD::get_singleton()->compute_list_end();
		}
	}
	p_buffers.history_index = write_index;
	p_buffers.history_valid = s.temporal_enabled || s.second_temporal_enabled;
	p_buffers.radiance_valid = true;
	for (uint32_t view = 0; view < p_buffers.view_count && view < MAX_VIEWS; view++) p_buffers.previous_projections[view] = p_projections[view];
	p_buffers.previous_transform = p_transform;
	p_buffers.frame_index++;
}
