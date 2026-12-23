#[compute]
#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）
#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D hit_data;
layout(set = 0, binding = 1) uniform sampler2D current_radiance_pyramid;
layout(set = 0, binding = 2) uniform sampler2D previous_radiance_pyramid;
layout(set = 0, binding = 3) uniform sampler2D velocity_buffer;
layout(set = 0, binding = 4) uniform sampler2D linear_depth;
layout(set = 0, binding = 5) uniform sampler2D material_normal;
layout(set = 0, binding = 6) uniform sampler2D material_emission;
layout(set = 0, binding = 7) uniform sampler2D previous_meta;
layout(rgba16f, set = 0, binding = 8) uniform restrict image2D resolved_gi;
layout(rgba16f, set = 0, binding = 9) uniform restrict image2D bootstrap_info;
layout(rgba16f, set = 0, binding = 10) uniform restrict image2D hit_summary;
layout(set = 0, binding = 11, std140) uniform SceneData {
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
	uint radiance_history_valid;
	uint hit_reprojection_enabled;
	uint current_frame_fallback;
	float radiance_mip;
	float hit_velocity_scale;
	float hit_depth_rejection;
	float hit_normal_rejection;
	float bounce_clamp;
	float environment_contribution;
	float emission_contribution;
	float ao_radius;
	uint view_index;
	uint bootstrap_enabled;
	uint ray_index;
	uint ray_count;
} params;

// [中文说明] 命中表面的 Motion Vector 用于寻找上一帧命中位置；离屏或验证失败时历史死亡。
const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);

vec3 decode_normal(vec2 uv) {
	return normalize(textureLod(material_normal, uv, 0.0).xyz * 2.0 - 1.0);
}

vec3 decode_oct(vec2 encoded) {
	vec2 f = encoded * 2.0 - 1.0;
	vec3 n = vec3(f, 1.0 - abs(f.x) - abs(f.y));
	float t = max(-n.z, 0.0);
	n.xy += vec2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
	return normalize(n);
}

vec3 sanitize(vec3 value) {
	if (any(isnan(value)) || any(isinf(value))) {
		return vec3(0.0);
	}
	return clamp(value, vec3(0.0), vec3(65504.0));
}

vec3 clamp_luminance(vec3 value) {
	value = sanitize(value);
	float luma = dot(value, LUMA);
	if (luma > params.bounce_clamp) {
		value *= params.bounce_clamp / max(luma, 0.0001);
	}
	return value;
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) {
		return;
	}
	vec2 uv = (vec2(pixel) + 0.5) / vec2(params.screen_size);
	float receiver_depth = texelFetch(linear_depth, pixel, 0).r;
	if (receiver_depth >= 65000.0) {
		if (params.ray_index == 0u) {
			imageStore(resolved_gi, pixel, vec4(0.0));
			imageStore(bootstrap_info, pixel, vec4(0.0));
			imageStore(hit_summary, pixel, vec4(0.0));
		}
		return;
	}

	vec4 hit = texelFetch(hit_data, pixel, 0);
	bool has_hit = hit.w > 0.0001;
	float max_mip = float(max(textureQueryLevels(current_radiance_pyramid) - 1, 0));
	float mip = clamp(params.radiance_mip, 0.0, max_mip);
	vec3 ambient_fallback = max(scene.ambient_color.rgb * scene.ambient_data.x * params.environment_contribution, vec3(0.0));
	vec3 broad_screen_fallback = textureLod(current_radiance_pyramid, uv, min(mip + 4.0, max_mip)).rgb * params.environment_contribution * 0.20;
	vec3 conservative_seed = max(ambient_fallback, broad_screen_fallback);
	vec3 radiance = conservative_seed;
	float visibility = 1.0;
	bool source_history_missing = false;

	if (has_hit) {
		vec2 hit_uv = hit.xy;
		float current_hit_depth = textureLod(linear_depth, hit_uv, 0.0).r;
		vec3 current_hit_normal = decode_normal(hit_uv);
		vec2 hit_velocity = textureLod(velocity_buffer, hit_uv, 0.0).xy * params.hit_velocity_scale;
		if (any(greaterThan(abs(hit_velocity), vec2(0.999)))) {
			hit_velocity = vec2(0.0);
		}
		vec2 previous_hit_uv = hit_uv + hit_velocity;
		bool previous_valid = params.radiance_history_valid != 0u && params.hit_reprojection_enabled != 0u &&
			all(greaterThan(previous_hit_uv, vec2(0.0))) && all(lessThan(previous_hit_uv, vec2(1.0)));
		if (previous_valid) {
			vec4 previous_surface = textureLod(previous_meta, previous_hit_uv, 0.0);
			float relative_depth = abs(previous_surface.x - current_hit_depth) / max(max(previous_surface.x, current_hit_depth), 0.001);
			float normal_match = dot(decode_oct(previous_surface.zw), current_hit_normal);
			previous_valid = previous_surface.x > 0.0 && relative_depth <= params.hit_depth_rejection && normal_match >= params.hit_normal_rejection;
		}

		source_history_missing = params.bootstrap_enabled != 0u && !previous_valid;
		if (previous_valid) {
			radiance = textureLod(previous_radiance_pyramid, previous_hit_uv, mip).rgb;
		} else if (params.current_frame_fallback != 0u) {
			radiance = textureLod(current_radiance_pyramid, hit_uv, mip).rgb;
		}

		vec3 emission = max(textureLod(material_emission, hit_uv, 0.0).rgb, vec3(0.0));
		float source_luma = dot(max(radiance, vec3(0.0)), LUMA);
		float emission_share = clamp(dot(emission, LUMA) / max(source_luma, 0.0001), 0.0, 1.0);
		radiance *= mix(1.0, params.emission_contribution, emission_share);
		radiance *= hit.w;
		float radius = max(params.ao_radius, 0.001);
		float local_visibility = smoothstep(radius * 0.05, radius, hit.z);
		visibility = mix(1.0, local_visibility, hit.w);
	}

	vec4 current_sample = vec4(clamp_luminance(radiance), clamp(visibility, 0.0, 1.0));
	vec4 current_bootstrap = vec4(clamp_luminance(conservative_seed), source_history_missing ? 1.0 : 0.0);
	float current_confidence = has_hit ? hit.w : 0.0;
	float current_distance = has_hit ? hit.z : 65504.0;
	vec4 current_summary = vec4(current_confidence, current_distance, has_hit ? 1.0 : 0.0, current_confidence);

	if (params.ray_index == 0u) {
		imageStore(resolved_gi, pixel, current_sample);
		imageStore(bootstrap_info, pixel, current_bootstrap);
		imageStore(hit_summary, pixel, current_summary);
	} else {
		uint effective_ray_index = min(params.ray_index, max(params.ray_count, 1u) - 1u);
		float current_weight = 1.0 / float(effective_ray_index + 1u);
		vec4 accumulated = imageLoad(resolved_gi, pixel);
		vec4 accumulated_bootstrap = imageLoad(bootstrap_info, pixel);
		vec4 accumulated_summary = imageLoad(hit_summary, pixel);

		accumulated = mix(accumulated, current_sample, current_weight);
		accumulated_bootstrap.rgb = mix(accumulated_bootstrap.rgb, current_bootstrap.rgb, current_weight);
		// Bootstrap A 现在表示“失败射线比例”，而不是任意一条失败就永久置 1。
		// 这样 8 条射线中只有 1 条重投影失败时得到 0.125，不会把整个像素误判为重新启动。
		accumulated_bootstrap.a = mix(accumulated_bootstrap.a, current_bootstrap.a, current_weight);
		accumulated_summary.r = mix(accumulated_summary.r, current_summary.r, current_weight);
		accumulated_summary.g = min(accumulated_summary.g, current_summary.g);
		accumulated_summary.b = mix(accumulated_summary.b, current_summary.b, current_weight);
		accumulated_summary.a = max(accumulated_summary.a, current_summary.a);

		imageStore(resolved_gi, pixel, accumulated);
		imageStore(bootstrap_info, pixel, accumulated_bootstrap);
		imageStore(hit_summary, pixel, accumulated_summary);
	}
}
