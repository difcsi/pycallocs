#pragma once
#include <cstddef>

namespace linkpy::py {

// linkpy.h's typedefs, as types C++ tells from char and size_t.
enum class latin1 : char {};
enum class dict_len : std::size_t {};

} // namespace linkpy::py
