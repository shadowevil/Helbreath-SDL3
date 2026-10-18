#pragma once

#include "font.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

// The UI kit's measure-once memo (HB-0620): a value derived from a text in a face (its width, its fitted cut, its
// laid-out row) kept under (face, the face's bake generation, a caller detail, text). font::generation() moves on every
// re-bake and every new font, so an entry never outlives the bake it was measured in. Lookups never copy the text.
namespace hb::client
{

	// Which bake a single cached measurement was taken in: an owner keeps one beside its widths and re-measures when
	// `current(face)` is false (a new face, or the same face re-baked).
	struct face_stamp
	{
		const font* face = nullptr;
		std::uint64_t generation = 0;

		[[nodiscard]] bool current(const font& measured) const
		{
			return face == &measured && generation == measured.generation();
		}
		void take(const font& measured)
		{
			face = &measured;
			generation = measured.generation();
		}
		void reset() { face = nullptr; }
	};

	template <typename T>
	class text_memo
	{
	public:
		// A memo that starts over once it holds `cap` entries (a long-lived list redraws far fewer).
		explicit text_memo(std::size_t cap)
			: m_cap(cap)
		{
		}

		// The value for (face, detail, text): found, or made by `make()` and kept. `detail` is whatever else the value
		// depends on (a fitted width, a draw scale's bits); 0 when nothing.
		template <typename make_fn>
		const T& get(const font& face, std::int64_t detail, std::string_view text, make_fn&& make)
		{
			const probe wanted{&face, face.generation(), detail, text};
			if (const auto found = m_entries.find(wanted); found != m_entries.end())
			{
				return found->second;
			}
			if (m_entries.size() >= m_cap)
			{
				m_entries.clear();
			}
			key stored{&face, face.generation(), detail, std::string(text)};
			return m_entries.emplace(std::move(stored), make()).first->second;
		}

	private:
		struct key
		{
			const font* face = nullptr;
			std::uint64_t generation = 0;
			std::int64_t detail = 0;
			std::string text;
		};
		struct probe
		{
			const font* face = nullptr;
			std::uint64_t generation = 0;
			std::int64_t detail = 0;
			std::string_view text;
		};
		// transparent, so a probe finds a key without building a string
		struct order
		{
			using is_transparent = void;
			template <typename left_t, typename right_t>
			bool operator()(const left_t& left, const right_t& right) const
			{
				return std::tie(left.face, left.generation, left.detail) <
				           std::tie(right.face, right.generation, right.detail) ||
				       (std::tie(left.face, left.generation, left.detail) ==
				            std::tie(right.face, right.generation, right.detail) &&
				        std::string_view(left.text) < std::string_view(right.text));
			}
		};

		std::size_t m_cap = 0;
		std::map<key, T, order> m_entries;
	};

} // namespace hb::client
