#pragma once

#include "core/error/error_list.h"
#include "core/math/math_funcs.h"
#include "core/string/print_string.h"
#include "core/string/ustring.h"
#include "core/variant/variant.h"

#include <cmath>

class UtilityFunctions {
private:
	static String _concat() {
		return String();
	}

	template <typename T, typename... Args>
	static String _concat(const T &p_first, const Args &...p_args) {
		return String(Variant(p_first)) + _concat(p_args...);
	}

public:
	template <typename... Args>
	static void print(const Args &...p_args) {
		print_line(_concat(p_args...));
	}

	template <typename... Args>
	static void push_error(const Args &...p_args) {
		ERR_PRINT(_concat(p_args...));
	}

	template <typename... Args>
	static void push_warning(const Args &...p_args) {
		WARN_PRINT(_concat(p_args...));
	}

	static String error_string(int64_t p_error) {
		if (p_error >= 0 && p_error < ERR_MAX) {
			return String(error_names[p_error]);
		}
		return String("Unknown Error");
	}

	static int64_t floori(double p_x) {
		return static_cast<int64_t>(std::floor(p_x));
	}

	static double randf() {
		return Math::randf();
	}
};
