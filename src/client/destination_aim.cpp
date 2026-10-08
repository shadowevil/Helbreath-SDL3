#include "destination_aim.h"

#include "asset_archives.h"

#include <algorithm>
#include <array>

namespace hb::client
{

	void destination_aim::load(const asset_archives& archives)
	{
		m_smoke.load(archives, "aim_patch");
		m_smoke.set_translate_single_tile(true); // a snap slides the one baked field; it never bakes again
		m_valid_tint = m_smoke.tint();
		const nlohmann::json& section = m_smoke.section();
		if (section.is_object())
		{
			teleport_smoke::read_color(section, "invalid_color", m_invalid_tint);
			teleport_smoke::read_number(section, "fade_seconds", m_fade_seconds);
		}
		m_fade_seconds = std::max(m_fade_seconds, min_fade_seconds);
		reset();
	}

	destination_aim::change destination_aim::update(renderer& target, double seconds, bool tracking,
	                                                 hb::shared::game::tile_coord hover, verdict hover_verdict)
	{
		if (m_locked)
		{
			m_fade_remaining -= seconds;
			if (m_fade_remaining <= 0.0)
			{
				reset();
				return change::faded_out;
			}
			m_smoke.set_opacity(m_fade_remaining / m_fade_seconds);
			return change::none;
		}
		if (!tracking)
		{
			if (!m_shown)
			{
				return change::none;
			}
			hide();
			return change::hidden;
		}
		const bool moved = !m_shown || hover.x != m_tile.x || hover.y != m_tile.y;
		const bool recoloured = m_shown && (hover_verdict == verdict::valid) != (m_verdict == verdict::valid);
		m_verdict = hover_verdict;
		if (!moved && !recoloured)
		{
			return change::none;
		}
		show(target, hover, hover_verdict == verdict::valid ? m_valid_tint : m_invalid_tint);
		return change::snapped;
	}

	void destination_aim::warm_up(renderer& target)
	{
		if (m_warm)
		{
			return;
		}
		m_warm = true;
		if (!m_shown)
		{
			const std::array<hb::shared::game::tile_coord, 1> origin{};
			m_smoke.rebuild(target, origin);
			m_smoke.clear(); // parked, not drawn
		}
	}

	void destination_aim::lock(renderer& target, hb::shared::game::tile_coord tile)
	{
		if (!m_shown || tile.x != m_tile.x || tile.y != m_tile.y || m_verdict != verdict::valid)
		{
			show(target, tile, m_valid_tint);
			m_verdict = verdict::valid;
		}
		m_locked = true;
		m_fade_remaining = m_fade_seconds;
		m_smoke.set_opacity(1.0);
	}

	void destination_aim::unlock()
	{
		if (!m_locked)
		{
			return;
		}
		m_locked = false;
		m_smoke.set_opacity(1.0);
	}

	void destination_aim::reset()
	{
		m_locked = false;
		m_fade_remaining = 0.0;
		hide();
	}

	void destination_aim::show(renderer& target, hb::shared::game::tile_coord tile, const color& tint)
	{
		const std::array<hb::shared::game::tile_coord, 1> one{tile};
		m_tile = tile;
		m_smoke.set_tint(tint);
		m_smoke.set_opacity(1.0);
		m_smoke.rebuild(target, one);
		m_shown = true;
		++m_snaps;
	}

	void destination_aim::hide()
	{
		if (!m_shown)
		{
			return;
		}
		m_shown = false;
		m_smoke.set_opacity(0.0);
		m_smoke.clear();
	}

	std::string_view destination_aim::verdict_name(verdict value)
	{
		switch (value)
		{
		case verdict::out_of_range:
			return "out_of_range";
		case verdict::not_walkable:
			return "not_walkable";
		case verdict::occupied:
			return "occupied";
		case verdict::own_tile:
			return "own_tile";
		case verdict::valid:
		default:
			return "valid";
		}
	}

} // namespace hb::client
