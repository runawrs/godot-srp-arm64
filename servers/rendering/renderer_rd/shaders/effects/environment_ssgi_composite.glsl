#[compute]
#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）
#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(set = 0, binding = 0) uniform sampler2D raw_gi;
layout(set = 0, binding = 1) uniform sampler2D prefiltered_gi;
layout(set = 0, binding = 2) uniform sampler2D temporal_gi;
layout(set = 0, binding = 3) uniform sampler2D denoised_gi;
layout(set = 0, binding = 4) uniform sampler2D second_temporal_gi;
layout(set = 0, binding = 5) uniform sampler2D temporal_moments;
layout(set = 0, binding = 6) uniform sampler2D hit_data;
layout(set = 0, binding = 7) uniform sampler2D linear_depth;
layout(set = 0, binding = 8) uniform sampler2D material_albedo;
layout(set = 0, binding = 9) uniform sampler2D material_orm;
layout(rgba16f, set = 0, binding = 10) uniform restrict image2D scene_color;
layout(set = 0, binding = 11) uniform sampler2D material_emission;
layout(set = 0, binding = 12) uniform sampler3D volumetric_fog_texture;
layout(set = 0, binding = 14) uniform sampler2D bootstrap_info;
layout(set = 0, binding = 13, std140) uniform SceneData {
	mat4 projection[2];
	mat4 inv_projection[2];
	mat4 camera_transform;
	vec4 ambient_color;
	vec4 ambient_data;
	vec4 fog_params0;
	vec4 fog_params1;
	uvec4 fog_flags;
} scene;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	float denoise_strength;
	float intensity;
	float max_added_luminance;
	float saturation;
	float material_ao_strength;
	uint ao_enabled;
	float ao_strength;
	float ao_existing_light_influence;
	uint second_temporal_enabled;
	int debug_view;
	uint view_index;
} params;

// [中文说明] Alpha 保存间接可见性；AO 只保守扣除环境/间接填充，不修改灯光阴影贴图。
const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);

vec3 reconstruct_view_position(vec2 uv, float depth) {
	vec4 p = scene.inv_projection[params.view_index] * vec4(uv * 2.0 - 1.0, 1.0, 1.0);
	vec3 ray = p.xyz / max(abs(p.w), 0.000001);
	return ray * (depth / max(0.00001, -ray.z));
}
float fixed_fog_transmittance(vec3 view_position) {
	if (scene.fog_flags.x == 0u) return 1.0;
	float distance_to_camera = length(view_position);
	float fog_amount;
	if (scene.fog_flags.y != 0u) {
		float fog_z = smoothstep(scene.fog_params1.x, scene.fog_params1.y, distance_to_camera);
		fog_amount = pow(fog_z, max(scene.fog_params0.w, 0.0001)) * max(scene.fog_params0.x, 0.0);
	} else {
		fog_amount = 1.0 - exp(min(0.0, -distance_to_camera * max(scene.fog_params0.x, 0.0)));
	}
	if (abs(scene.fog_params0.z) >= 0.0001) {
		float world_y = (scene.camera_transform * vec4(view_position, 1.0)).y;
		float height_amount = 1.0 - exp(min(0.0, (world_y - scene.fog_params0.y) * scene.fog_params0.z));
		fog_amount = max(fog_amount, height_amount);
	}
	return clamp(1.0 - fog_amount, 0.0, 1.0);
}
float volumetric_fog_transmittance(vec2 uv, float view_depth) {
	if (scene.fog_flags.z == 0u) return 1.0;
	float fog_z = view_depth * scene.fog_params1.z;
	if (fog_z < 0.0) return 1.0;
	if (fog_z < 1.0) fog_z = pow(fog_z, scene.fog_params1.w);
	return clamp(textureLod(volumetric_fog_texture, vec3(uv, fog_z), 0.0).a, 0.0, 1.0);
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) return;
	vec4 existing = imageLoad(scene_color, pixel);
	vec4 raw = texelFetch(raw_gi, pixel, 0);
	vec4 prefiltered = texelFetch(prefiltered_gi, pixel, 0);
	vec4 temporal = texelFetch(temporal_gi, pixel, 0);
	vec4 denoised = texelFetch(denoised_gi, pixel, 0);
	vec4 second = texelFetch(second_temporal_gi, pixel, 0);
	vec4 moments = texelFetch(temporal_moments, pixel, 0);
	vec4 hit = texelFetch(hit_data, pixel, 0);
	vec3 albedo = max(texelFetch(material_albedo, pixel, 0).rgb, vec3(0.0));
	vec4 orm = texelFetch(material_orm, pixel, 0);
	float material_ao = clamp(orm.r, 0.0, 1.0);
	float roughness = clamp(orm.g, 0.0, 1.0);
	float metallic = clamp(orm.b, 0.0, 1.0);
	vec4 first_final = mix(temporal, denoised, clamp(params.denoise_strength, 0.0, 1.0));
	vec4 gi = params.second_temporal_enabled != 0u ? second : first_final;

	if (params.debug_view == 1) { imageStore(scene_color, pixel, vec4(vec3(hit.r), 1.0)); return; }
	if (params.debug_view == 2) { float hit_distance = hit.a > 0.0001 ? hit.g : 0.0; imageStore(scene_color, pixel, vec4(vec3(clamp(hit_distance / 24.0, 0.0, 1.0)), 1.0)); return; }
	if (params.debug_view == 3) { imageStore(scene_color, pixel, vec4(raw.rgb, 1.0)); return; }
	if (params.debug_view == 4) { imageStore(scene_color, pixel, vec4(vec3(raw.a), 1.0)); return; }
	if (params.debug_view == 5) { imageStore(scene_color, pixel, vec4(prefiltered.rgb, 1.0)); return; }
	if (params.debug_view == 6) { imageStore(scene_color, pixel, vec4(temporal.rgb, 1.0)); return; }
	if (params.debug_view == 7) { imageStore(scene_color, pixel, vec4(vec3(moments.w / 96.0), 1.0)); return; }
	if (params.debug_view == 8) { imageStore(scene_color, pixel, vec4(denoised.rgb, 1.0)); return; }
	if (params.debug_view == 9) { imageStore(scene_color, pixel, vec4(second.rgb, 1.0)); return; }
	if (params.debug_view == 10) { imageStore(scene_color, pixel, vec4(vec3(gi.a), 1.0)); return; }
	if (params.debug_view == 12) { imageStore(scene_color, pixel, vec4(albedo, 1.0)); return; }
	if (params.debug_view == 13) { imageStore(scene_color, pixel, vec4(vec3(roughness), 1.0)); return; }
	if (params.debug_view == 14) { imageStore(scene_color, pixel, vec4(vec3(metallic), 1.0)); return; }
	vec4 bootstrap = texelFetch(bootstrap_info, pixel, 0);
	if (params.debug_view == 15) { imageStore(scene_color, pixel, vec4(vec3(bootstrap.a), 1.0)); return; }
	if (params.debug_view == 16) { imageStore(scene_color, pixel, vec4(bootstrap.rgb, 1.0)); return; }

	float depth = texelFetch(linear_depth, pixel, 0).r;
	if (depth >= 65000.0) { imageStore(scene_color, pixel, existing); return; }
	float ao_response = mix(1.0, material_ao, clamp(params.material_ao_strength, 0.0, 1.0));
	vec3 material_response = albedo * (1.0 - metallic) * ao_response;
	float irradiance_luma = dot(max(gi.rgb, vec3(0.0)), LUMA);
	vec3 irradiance = mix(vec3(irradiance_luma), max(gi.rgb, vec3(0.0)), max(params.saturation, 0.0));
	vec3 added = irradiance * material_response * params.intensity;
	float added_luma = dot(added, LUMA);
	if (added_luma > params.max_added_luminance) added *= params.max_added_luminance / max(added_luma, 0.0001);

	float visibility = clamp(gi.a, 0.0, 1.0);
	float occlusion = params.ao_enabled != 0u ? (1.0 - visibility) * clamp(params.ao_strength, 0.0, 1.0) : 0.0;
	vec3 explicit_ambient = max(scene.ambient_color.rgb * scene.ambient_data.x, vec3(0.0)) * albedo * (1.0 - metallic);
	vec3 screen_estimate = min(existing.rgb, existing.rgb * clamp(params.ao_existing_light_influence, 0.0, 1.0));
	vec3 ambient_estimate = max(explicit_ambient, screen_estimate);
	vec3 removed = min(existing.rgb, ambient_estimate * occlusion);
	if (params.debug_view == 11) { imageStore(scene_color, pixel, vec4(removed * 4.0, 1.0)); return; }

	vec2 uv = (vec2(pixel) + 0.5) / vec2(params.screen_size);
	float material_fog_override = texelFetch(material_emission, pixel, 0).a;
	float fog_transmittance;
	if (material_fog_override >= -0.5) {
		fog_transmittance = clamp(material_fog_override, 0.0, 1.0);
	} else {
		vec3 view_position = reconstruct_view_position(uv, depth);
		fog_transmittance = fixed_fog_transmittance(view_position) * volumetric_fog_transmittance(uv, depth);
	}
	imageStore(scene_color, pixel, vec4(existing.rgb + (added - removed) * fog_transmittance, existing.a));
}
