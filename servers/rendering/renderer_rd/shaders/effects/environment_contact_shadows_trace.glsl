#[compute]

#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source_depth;
layout(set = 0, binding = 1) uniform sampler2D source_normal_roughness;
layout(r16f, set = 0, binding = 2) uniform restrict writeonly image2D output_shadow;
layout(set = 0, binding = 3, std140) uniform SceneData {
	mat4 projection;
	mat4 inv_projection;
} scene_data;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	uint step_count;
	uint light_type;
	float trace_length;
	float max_distance;
	float fade_distance;
	float opacity;
	float bias;
	float thickness;
	float edge_fade;
	float near_plane;
	uint orthogonal;
	float light_range;
	float spot_cos;
	float pad0;
	vec4 light_position;
	vec4 light_direction;
} params;

vec3 compute_view_pos(vec3 screen_pos) {
	vec4 pos = vec4(screen_pos.xy * 2.0 - 1.0, screen_pos.z, 1.0);
	pos = scene_data.inv_projection * pos;
	return pos.xyz / pos.w;
}

bool compute_screen_pos(vec3 view_pos, out vec3 screen_pos) {
	vec4 clip = scene_data.projection * vec4(view_pos, 1.0);
	if (clip.w <= 0.00001) {
		return false;
	}
	screen_pos = clip.xyz / clip.w;
	screen_pos.xy = screen_pos.xy * 0.5 + 0.5;
	return all(greaterThan(screen_pos.xy, vec2(0.0))) && all(lessThan(screen_pos.xy, vec2(1.0)));
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) {
		return;
	}

	float depth = texelFetch(source_depth, pixel, 0).r;
	if (depth == 0.0) {
		imageStore(output_shadow, pixel, vec4(1.0));
		return;
	}

	vec2 uv = (vec2(pixel) + 0.5) / vec2(params.screen_size);
	vec3 view_pos = compute_view_pos(vec3(uv, depth));
	vec3 normal = normalize(texelFetch(source_normal_roughness, pixel, 0).xyz * 2.0 - 1.0);
	vec3 light_dir;
	float trace_limit = params.trace_length;

	if (params.light_type == 0u) {
		light_dir = normalize(params.light_direction.xyz);
	} else {
		vec3 to_light = params.light_position.xyz - view_pos;
		float light_distance = length(to_light);
		if (light_distance <= max(params.bias * 2.0, 0.001) || light_distance >= params.light_range) {
			imageStore(output_shadow, pixel, vec4(1.0));
			return;
		}
		light_dir = to_light / light_distance;
		trace_limit = min(trace_limit, max(light_distance - params.bias * 2.0, 0.0));

		if (params.light_type == 2u) {
			vec3 from_light = -light_dir;
			if (dot(from_light, normalize(params.light_direction.xyz)) < params.spot_cos) {
				imageStore(output_shadow, pixel, vec4(1.0));
				return;
			}
		}
	}

	if (trace_limit <= 0.0001 || dot(normal, light_dir) <= 0.001) {
		imageStore(output_shadow, pixel, vec4(1.0));
		return;
	}

	float view_distance = -view_pos.z;
	float fade_start = max(0.0, params.max_distance - params.fade_distance);
	float distance_weight = params.fade_distance > 0.0001 ? 1.0 - smoothstep(fade_start, params.max_distance, view_distance) : (view_distance <= params.max_distance ? 1.0 : 0.0);
	if (distance_weight <= 0.0) {
		imageStore(output_shadow, pixel, vec4(1.0));
		return;
	}

	vec3 ray_origin = view_pos + normal * params.bias + light_dir * params.bias;
	float hit_weight = 0.0;

	for (uint i = 0u; i < 64u; i++) {
		if (i >= params.step_count) {
			break;
		}
		float u = (float(i) + 1.0) / float(params.step_count);
		float travel = trace_limit * u * u;
		vec3 sample_pos = ray_origin + light_dir * travel;
		if (sample_pos.z > -params.near_plane * 0.25) {
			break;
		}

		vec3 screen_pos;
		if (!compute_screen_pos(sample_pos, screen_pos)) {
			break;
		}

		float sample_depth = textureLod(source_depth, screen_pos.xy, 0.0).r;
		if (sample_depth == 0.0) {
			continue;
		}
		vec3 scene_pos = compute_view_pos(vec3(screen_pos.xy, sample_depth));
		float delta = scene_pos.z - sample_pos.z;
		float adaptive_thickness = params.thickness * (1.0 + 0.015 * abs(sample_pos.z));
		float receiver_plane_separation = abs(dot(scene_pos - view_pos, normal));
		bool separated_surface = receiver_plane_separation > max(params.bias * 2.0, 0.002);
		bool crossed_surface = delta > 0.0 && delta < adaptive_thickness && separated_surface;
		if (crossed_surface) {
			float contact_fade = 1.0 - smoothstep(trace_limit * 0.55, trace_limit, travel);
			float border = min(min(screen_pos.x, 1.0 - screen_pos.x), min(screen_pos.y, 1.0 - screen_pos.y));
			float edge_weight = params.edge_fade > 0.0 ? smoothstep(0.0, params.edge_fade, border) : 1.0;
			hit_weight = contact_fade * edge_weight;
			break;
		}
	}

	float visibility = 1.0 - params.opacity * distance_weight * hit_weight;
	imageStore(output_shadow, pixel, vec4(clamp(visibility, 0.0, 1.0)));
}
