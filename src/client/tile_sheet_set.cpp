#include "tile_sheet_set.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "renderer.h"      // rgba_bytes_per_pixel

#include "shared/util/log.h"

#include <cstdint>
#include <exception>

namespace hb::client
{
	tile_sheet_load_scope::tile_sheet_load_scope()
	{
		++m_open_scopes;
	}

	tile_sheet_load_scope::~tile_sheet_load_scope()
	{
		--m_open_scopes;
	}

	bool tile_sheet_load_scope::active()
	{
		return m_open_scopes > 0;
	}

	tile_sheet_set::tile_sheet_set(const asset_archives& archives, std::string_view base_prefix)
		: m_base_prefix(base_prefix), m_slots(archives.load_split_group_slots(base_prefix)),
		  m_decoded(m_slots.size())
	{
		// directory only: each sheet's pixels decode on its first decoded() call
	}

	void report_late_tile_decode(std::string_view group, std::size_t sprite_index, const sprite_sheet_slot& slot)
	{
		if (tile_sheet_load_scope::active())
		{
			return; // decoding during a load is the intended behaviour
		}
		// a decode inside a frame is a hitch: report it, sized from the slot geometry before any read
		const std::int64_t kilobytes = static_cast<std::int64_t>(slot.width) * slot.height * rgba_bytes_per_pixel /
		                               late_decode_bytes_per_kilobyte;
		hb::log::warning("tile sheet {} of '{}' is being decoded outside a map load ({} KB read inside a "
		                 "frame) - load cost has moved into gameplay",
		                 sprite_index, group, kilobytes);
#ifdef DEF_CLAUDE_TESTING
		// a typed journal event too, so an agent waits on this fault rather than matching log text
		journal_record(journal_channel::client_warnings, "sheet_decode_late", [&](journal_fields& fields)
		{
			fields.add("group", group).add("sheet", sprite_index).add("kilobytes", kilobytes);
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
		// a GAP is a converter-skipped slot, never "not fetched yet" - every deferred sheet is unfetched
		if (source.is_gap())
		{
			hb::log::error("tile sheet {}: empty/gap slot", sprite_index);
			sheet.failed = true;
			return nullptr;
		}
		report_late_tile_decode(m_base_prefix, sprite_index, source);

		try
		{
			sheet.pixels = source.materialize_pixels(); // the sheet's first and only pixel read
		}
		catch (const std::exception& error)
		{
			// fails only its own slot, so the failure names the sheet that caused it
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
