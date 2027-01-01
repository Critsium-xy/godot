#pragma once

#include "core/core_bind.h"
#include "core/object/callable_mp.h"
#include "core/string/string_name.h"
#include "core/string/ustring.h"

#include <array>

namespace core_bind = CoreBind;

inline String operator+(const StringName &p_a, const String &p_b) {
	return String(p_a) + p_b;
}

inline String operator+(const String &p_a, const StringName &p_b) {
	return p_a + String(p_b);
}
