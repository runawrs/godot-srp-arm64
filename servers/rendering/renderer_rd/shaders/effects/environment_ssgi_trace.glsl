#[compute]
#version 450
// 画面增强补丁：来源于 B站 大菜头君（已移植至 Godot 4.8）
#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D linear_depth_pyramid;
layout(set = 0, binding = 1) uniform sampler2D material_normal;
layout(rgba16f, set = 0, binding = 2) uniform restrict writeonly image2D hit_data;
layout(set = 0, binding = 3, std140) uniform SceneData {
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
	int max_steps;
	uint frame_index;
	uint view_index;
	float max_distance;
	float step_length;
	float thickness;
	float contact_bias;
	float edge_fade;
	float far_fade_start;
	uint ray_index;
	uint ray_count;
} params;

// [中文说明] 本阶段只输出 hit UV、距离和可信度，不直接读取辐射颜色。
const float PI = 3.14159265359;
const vec2 R2 = vec2(0.7548776662466927, 0.5698402909980532);

vec3 decode_material_normal(vec2 uv) {
	return normalize(textureLod(material_normal, uv, 0.0).xyz * 2.0 - 1.0);
}

vec3 reconstruct_view_position(vec2 uv, float depth) {
	vec4 p = scene.inv_projection[params.view_index] * vec4(uv * 2.0 - 1.0, 1.0, 1.0);
	vec3 ray = p.xyz / max(abs(p.w), 0.000001);
	return ray * (depth / max(0.00001, -ray.z));
}

bool project_to_uv(vec3 p, out vec2 uv) {
	vec4 c = scene.projection[params.view_index] * vec4(p, 1.0);
	if (c.w <= 0.00001) {
		return false;
	}
	uv = c.xy / c.w * 0.5 + 0.5;
	return all(greaterThan(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0)));
}

uint pcg(uint v) {
	uint state = v * 747796405u + 2891336453u;
	uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
	return (word >> 22u) ^ word;
}

uint interleave3(uint x) {
	x &= 7u;
	x = (x | (x << 2u)) & 0x33u;
	x = (x | (x << 1u)) & 0x55u;
	return x;
}

vec2 spatiotemporal_sequence(ivec2 pixel) {
	// An 8x8 spatial stratum plus a Cranley-Patterson frame rotation. This is
	// deliberately generated procedurally so the debug package has no external
	// blue-noise asset, while still avoiding clustered per-pixel white noise.
	uint x = uint(pixel.x) & 7u;
	uint y = uint(pixel.y) & 7u;
	uint rank = interleave3(x) | (interleave3(y) << 1u);
	uint permuted = pcg(rank * 0x9e3779b9u + uint(pixel.x >> 3) * 1973u + uint(pixel.y >> 3) * 9277u) & 63u;
	vec2 spatial = (vec2(float(rank), float(permuted)) + 0.5) / 64.0;
	// Ray 0 is byte-for-byte equivalent to the old sequence. Additional rays use
	// an irrational Cranley-Patterson rotation so they cover different hemisphere strata.
	float ray_fraction = float(params.ray_index) / float(max(params.ray_count, 1u));
	vec2 ray_rotation = float(params.ray_index) * vec2(0.6180339887498948, 0.4142135623730950) + ray_fraction * vec2(0.1732050807568877, 0.2236067977499789);
	return fract(spatial + (float(params.frame_index) + 0.5) * R2 + ray_rotation);
}

vec3 cosine_hemisphere(vec3 n, vec2 r) {
	float radius = sqrt(r.x);
	float angle = 2.0 * PI * r.y;
	vec3 local = vec3(radius * cos(angle), radius * sin(angle), sqrt(max(0.0, 1.0 - r.x)));
	vec3 helper = abs(n.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
	vec3 tangent = normalize(cross(helper, n));
	vec3 bitangent = cross(n, tangent);
	return normalize(tangent * local.x + bitangent * local.y + n * local.z);
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) {
		return;
	}

	vec2 uv = (vec2(pixel) + 0.5) / vec2(params.screen_size);
	float depth = texelFetch(linear_depth_pyramid, pixel, 0).r;
	if (depth >= 65000.0) {
		imageStore(hit_data, pixel, vec4(0.0, 0.0, params.max_distance, 0.0));
		return;
	}

	vec3 normal = decode_material_normal(uv);
	vec3 origin = reconstruct_view_position(uv, depth);
	vec2 sample_value = spatiotemporal_sequence(pixel);
	vec3 direction = cosine_hemisphere(normal, sample_value);
	vec3 ray_origin = origin + normal * params.contact_bias;
	float t = max(params.contact_bias * 2.0, params.step_length * mix(0.55, 1.45, sample_value.x));
	float last_front = 0.0;
	vec2 best_uv = vec2(0.0);
	float hit_delta = 65504.0;
	bool found = false;

	for (int i = 0; i < 128; i++) {
		if (i >= params.max_steps || t > params.max_distance) {
			break;
		}
		vec3 ray_position = ray_origin + direction * t;
		vec2 test_uv;
		if (!project_to_uv(ray_position, test_uv) || ray_position.z >= -0.0001) {
			break;
		}

		float mip = clamp(floor(log2(max(t / max(params.step_length, 0.001), 1.0))) - 1.0, 0.0, float(min(textureQueryLevels(linear_depth_pyramid) - 1, 5)));
		float scene_depth = textureLod(linear_depth_pyramid, test_uv, mip).r;
		if (scene_depth >= 65000.0) {
			break;
		}

		if (-ray_position.z >= scene_depth) {
			float low = last_front;
			float high = t;
			vec2 refined_uv = test_uv;
			float refined_depth = scene_depth;
			for (int j = 0; j < 5; j++) {
				float middle = (low + high) * 0.5;
				vec3 middle_position = ray_origin + direction * middle;
				vec2 middle_uv;
				if (!project_to_uv(middle_position, middle_uv)) {
					high = middle;
					continue;
				}
				float middle_depth = textureLod(linear_depth_pyramid, middle_uv, 0.0).r;
				if (-middle_position.z >= middle_depth) {
					high = middle;
					refined_uv = middle_uv;
					refined_depth = middle_depth;
				} else {
					low = middle;
				}
			}
			vec3 hit_position = ray_origin + direction * high;
			hit_delta = abs(-hit_position.z - refined_depth);
			vec3 hit_normal = decode_material_normal(refined_uv);
			if (hit_delta <= params.thickness && dot(hit_normal, -direction) > 0.02) {
				found = true;
				best_uv = refined_uv;
				t = high;
			}
			break;
		}

		last_front = t;
		t += params.step_length * (1.0 + 1.5 * t / max(params.max_distance, 0.001));
	}

	if (!found) {
		imageStore(hit_data, pixel, vec4(0.0, 0.0, params.max_distance, 0.0));
		return;
	}

	float edge_distance = min(min(best_uv.x, 1.0 - best_uv.x), min(best_uv.y, 1.0 - best_uv.y));
	float edge_confidence = smoothstep(0.0, max(params.edge_fade, 0.0001), edge_distance);
	float distance_confidence = 1.0 - smoothstep(params.max_distance * params.far_fade_start, params.max_distance, t);
	float thickness_confidence = 1.0 - smoothstep(params.thickness * 0.25, params.thickness, hit_delta);
	float confidence = edge_confidence * distance_confidence * clamp(thickness_confidence, 0.0, 1.0);
	imageStore(hit_data, pixel, vec4(best_uv, t, confidence));
}
