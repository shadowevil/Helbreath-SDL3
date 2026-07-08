#pragma once

#include <string_view>

namespace hb::shared
{

inline constexpr int version_major = 0;
inline constexpr int version_minor = 1;
inline constexpr int version_patch = 0;

// Human-readable build description, e.g. "0.1.0-dev".
std::string_view build_description();

} // namespace hb::shared
