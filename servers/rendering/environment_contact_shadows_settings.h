/**************************************************************************/
/*  environment_contact_shadows_settings.h                                */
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

#include "core/os/mutex.h"
#include "core/templates/hash_map.h"
#include "core/templates/rid.h"

struct EnvironmentContactShadowsSettings {
	bool enabled = false;
	int max_lights = 4;
	float length = 0.5f;
	float max_distance = 30.0f;
	float fade_distance = 10.0f;
	float opacity = 0.8f;
	float bias = 0.01f;
	float thickness = 0.08f;
	int step_count = 16;
	bool filter_enabled = true;
	int filter_radius = 1;
	float filter_depth_sigma = 0.08f;
	float filter_normal_power = 32.0f;
	float edge_fade = 0.05f;
};

class EnvironmentContactShadowsSettingsRegistry {
	static HashMap<RID, EnvironmentContactShadowsSettings> &_settings() {
		static HashMap<RID, EnvironmentContactShadowsSettings> settings;
		return settings;
	}

public:
	static void set(const RID &p_environment, const EnvironmentContactShadowsSettings &p_settings) {
		if (p_environment.is_valid()) {
			_settings().insert(p_environment, p_settings);
		}
	}

	static EnvironmentContactShadowsSettings get(const RID &p_environment) {
		const EnvironmentContactShadowsSettings *settings = _settings().getptr(p_environment);
		return settings ? *settings : EnvironmentContactShadowsSettings();
	}

	static void erase(const RID &p_environment) {
		_settings().erase(p_environment);
	}
};
