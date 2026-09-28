#include "tile_sheet_set.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING

#include "shared/util/log.h"

#include <cstdint>
#include <exception>

namespace hb::client
{
	namespace
	{

		// How many tile_sheet_load_scope instances are open. A COUNTER, not a flag, so a nested scope
		// (an overlay loaded inside a map load) cannot close the outer one early. Main-thread-only, as
		// tile_sheet_load_scope's comment states.
		int open_load_scopes = 0;

		constexpr int rgba_bytes_per_pixel = 4; // RGBA8: what a sheet's decode costs per pixel
		constexpr int bytes_per_kilobyte = 1024;

	} // namespace

	tile_sheet_load_scope::tile_sheet_load_scope()
	{
		++open_load_scopes;
	}

	tile_sheet_load_scope::~tile_sheet_load_scope()
	{
		--open_load_scopes;
	}

	bool tile_sheet_load_scope::active()
	{
		return open_load_scopes > 0;
	}

	tile_sheet_set::tile_sheet_set(const asset_archives& archives, std::string_view base_prefix)
		: m_base_prefix(base_prefix), m_slots(archives.load_split_group_slots(base_prefix)),
		  m_decoded(m_slots.size())
	{
		// Directory only - no sheet's pixels have been read at this point. The decode happens per sheet in
		// decoded(), so a map pays for the sheets its own tile_ids resolve to and for no others.
	}

	void tile_sheet_set::report_late_decode(std::size_t sprite_index, const sprite_sheet_slot& slot) const
	{
		if (tile_sheet_load_scope::active())
		{
			return; // decoding during a load is the intended behaviour
		}
		// Deferring the decode must never mean moving it out of the load and into a frame. If that ever
		// happens, say so: the size is known from the slot's geometry before a single byte is read.
		const std::int64_t kilobytes = static_cast<std::int64_t>(slot.width) * slot.height * rgba_bytes_per_pixel /
		                               bytes_per_kilobyte;
		hb::log::warning("tile sheet {} of '{}' is being decoded outside a map load ({} KB read inside a "
		                 "frame) - load cost has moved into gameplay",
		                 sprite_index, m_base_prefix, kilobytes);
#ifdef DEF_CLAUDE_TESTING
		// A first-class event as well as the log line, so a driving agent can wait on this specific fault
		// by type instead of pattern-matching log text (the sound_refused precedent).
		journal_record(journal_channel::client_warnings, "sheet_decode_late", [&](journal_fields& fields)
		{
			fields.add("group", m_base_prefix).add("sheet", sprite_index).add("kilobytes", kilobytes);
		});
#endif
	}

	const decoded_tile_sheet* tile_sheet_set::decoded(std::size_t sprite_index)
	{
		if (sprite_index >= m_decoded.size())
		{
			return nullptr;
		}
		decoded_tile_sheet& sheet = m_decoded[sprite_index];
		if (sheet.loaded)
		{
			return &sheet;
		}
		if (sheet.failed)
		{
			return nullptr;
		}

		const sprite_sheet_slot& source = m_slots[sprite_index];
		// A GAP is "the converter skipped this slot", answered from the directory. It is NOT "the pixels
		// have not been fetched yet" - conflating the two would make every deferred sheet look like a gap.
		if (source.is_gap())
		{
			hb::log::error("tile sheet {}: empty/gap slot", sprite_index);
			sheet.failed = true;
			return nullptr;
		}
		report_late_decode(sprite_index, source);

		try
		{
			sheet.pixels = source.materialize_pixels(); // the sheet's first and only pixel read
		}
		catch (const std::exception& error)
		{
			// One unreadable sheet fails its own slot instead of throwing out of the atlas build, so the
			// failure names the sheet that caused it.
			hb::log::error("tile sheet {} of '{}': decode failed: {}", sprite_index, m_base_prefix,
			               error.what());
			sheet.failed = true;
			return nullptr;
		}
		if (sheet.pixels.empty())
		{
			hb::log::error("tile sheet {} of '{}': decoded to no pixels", sprite_index, m_base_prefix);
			sheet.failed = true;
			return nullptr;
		}
		sheet.width = source.width;
		sheet.height = source.height;
		sheet.loaded = true;
		return &sheet;
	}

} // namespace hb::client
