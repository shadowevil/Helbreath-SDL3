#pragma once

#include <cstdint>
#include <string_view>

namespace hb::client
{

struct color
{
	std::uint8_t r = 0;
	std::uint8_t g = 0;
	std::uint8_t b = 0;
	std::uint8_t a = 255;
};

// Abstract rendering interface. The draw vocabulary grows as the rendering analysis
// (docs/analysis/rendering.md) maps each original draw operation to its SDL3 equivalent;
// game code only ever talks to this interface, never to SDL directly.
class renderer
{
public:
	virtual ~renderer() = default;

	virtual void clear(const color& clear_color) = 0;
	virtual void present() = 0;

	[[nodiscard]] virtual std::string_view get_backend_name() const = 0;
};

} // namespace hb::client
