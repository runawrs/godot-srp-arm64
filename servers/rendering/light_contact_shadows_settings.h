/**************************************************************************/
/*  light_contact_shadows_settings.h                                      */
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

class LightContactShadowsSettingsRegistry {
	static HashMap<RID, bool> &_settings() {
		static HashMap<RID, bool> settings;
		return settings;
	}

	static Mutex &_mutex() {
		static Mutex mutex;
		return mutex;
	}

public:
	static void set_enabled(const RID &p_light, bool p_enabled) {
		if (p_light.is_valid()) {
			MutexLock lock(_mutex());
			_settings().insert(p_light, p_enabled);
		}
	}

	static bool is_enabled(const RID &p_light) {
		MutexLock lock(_mutex());
		const bool *enabled = _settings().getptr(p_light);
		return enabled ? *enabled : false;
	}

	static void erase(const RID &p_light) {
		MutexLock lock(_mutex());
		_settings().erase(p_light);
	}
};
