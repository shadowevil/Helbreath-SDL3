#include "in_game_screen.h"

#include "shared/net/protocol.h"

#include <algorithm>
#include <cstdint>

// The in-game screen's critical-strike static (HB-0365): started from the attack event, its bodies tracked, and drawn
// through the depth stamp. Members declared in in_game_screen.h; the effect itself is critical_static.

namespace hb::client
{
	namespace game = hb::shared::game;

	bool in_game_screen::locate_critical_body(std::uint32_t id, double extra_seconds, critical_static::body& out)
	{
		// the same floor the lightning-hit static puts under a body its hit masks cannot measure
		constexpr double min_body_height = tile_pixels;
		const game::entity* subject = nullptr;
		bool is_player = true;
		if (id == m_player.id())
		{
			subject = &m_player;
		}
		else if (const auto found = m_remote_entities.find(id); found != m_remote_entities.end())
		{
			subject = found->second.sim.get();
			is_player = !found->second.is_creature;
		}
		if (subject == nullptr)
		{
			return false;
		}
		// the foot and the measured height the lightning-hit static uses (draw_status_statics), so the field meets
		// the target exactly where that static would centre on it
		out.foot = entity_render_center(*subject, extra_seconds, tile_pixels);
		out.height = std::max(min_body_height, -static_cast<double>(m_hitmask.silhouette_top(*subject, is_player)));
		return true;
	}

	void in_game_screen::start_critical_static(const hb::shared::net::attack_event& event, double impact_seconds)
	{
		// every critical swing the server announces, hit, miss or evade: the broadcast carries the type to the
		// attacker, the target and everyone who sees either, so the local player and observers start it alike
		if (event.attack_type != attack_type_critical)
		{
			return;
		}
		critical_static::body attacker;
		critical_static::body target;
		if (!locate_critical_body(event.attacker_id, 0.0, attacker) ||
		    !locate_critical_body(event.target_id, 0.0, target))
		{
			return;
		}
		m_critical_static.start(event.attacker_id, event.target_id, attacker, target, impact_seconds);
	}

	void in_game_screen::track_critical_statics(double extra_seconds)
	{
		for (critical_static::strike& subject : m_critical_static.strikes())
		{
			if (subject.rides_arrow)
			{
				continue; // fixed at the release with the arrow it flies beside
			}
			// a body that has streamed out keeps where it last stood
			static_cast<void>(locate_critical_body(subject.attacker_id, extra_seconds, subject.attacker));
			static_cast<void>(locate_critical_body(subject.target_id, extra_seconds, subject.target));
		}
	}

	void in_game_screen::draw_critical_statics(renderer& target, bool depth_lit_wanted, int depth_view_tile_y)
	{
		for (critical_static::strike& subject : m_critical_static.strikes())
		{
			// the rows at the two feet; the effect interpolates each spark's own row between them
			const static_depth depth{
				static_cast<float>(depth_row_biased(subject.attacker.foot.y / tile_pixels, depth_view_tile_y)),
				static_cast<float>(depth_row_biased(subject.target.foot.y / tile_pixels, depth_view_tile_y)),
				pool_depth_softness};
			m_critical_static.draw(target, m_camera, subject, depth_lit_wanted ? &depth : nullptr);
		}
	}

} // namespace hb::client
