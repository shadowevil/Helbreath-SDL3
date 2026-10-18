#pragma once

#include <cstddef>
#include <string>
#include <string_view>

// What the emoji picker edits (HB-0605): any kit field holding a raw value with a byte caret - the one-line text_box
// and the multi-line text_area alike.
namespace hb::client
{

	class editable_text
	{
	public:
		virtual ~editable_text() = default;

		[[nodiscard]] virtual const std::string& get_value() const = 0;
		// the caret as a BYTE index into the value
		[[nodiscard]] virtual std::size_t get_caret() const = 0;
		// Replaces [begin, end) with `text`, caret after it; false (and nothing changed) when it would break a cap.
		virtual bool replace_range(std::size_t begin, std::size_t end, std::string_view text) = 0;
	};

} // namespace hb::client
