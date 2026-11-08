#include "grass_presses.h"

#include "frame_timing.h" // HB-0748: the shape builds, under DEF_CLAUDE_TESTING

#include <algorithm>
#include <cmath>
#include <utility>

namespace hb::client
{

	void grass_presses::begin_frame(double seconds)
	{
		// a contact shape rebuilt under us (the shadow editor's pivot reload) leaves no pointer behind
		if (shadow_caster::contact_generation() != m_contact_generation)
		{
			clear();
			m_contact_generation = shadow_caster::contact_generation();
		}
		m_seconds = std::max(seconds, 0.0);
		for (fading& press : m_fading)
		{
			press.age += m_seconds;
		}
		std::erase_if(m_fading, [](const fading& press) { return strength_now(press) <= 0.0; });
		for (auto& [key, tracked_body] : m_bodies)
		{
			tracked_body.seen = false;
		}
	}

	double grass_presses::strength_now(const fading& press)
	{
		// held at full for hold_seconds, then down over spring_back_seconds, eased in and out
		const double recovering = std::clamp((press.age - hold_seconds) / spring_back_seconds, 0.0, 1.0);
		return press.strength * (1.0 - recovering * recovering * (smoothstep_a - smoothstep_b * recovering));
	}

	void grass_presses::fade_from(double x, double y, const shadow_caster::contact_shape* contact, double strength,
	                              std::uint32_t owner, bool trail)
	{
		if (contact == nullptr || strength <= 0.0)
		{
			return;
		}
		const auto faintest = [](auto first, auto last)
		{ return std::min_element(first, last, [](const fading& a, const fading& b) { return strength_now(a) < strength_now(b); }); };
		if (trail)
		{
			// a body's held trail is short: its faintest is released now, springing back from where it is
			const auto is_own_trail = [owner](const fading& press) { return press.trail && press.owner == owner; };
			if (static_cast<std::size_t>(std::ranges::count_if(m_fading, is_own_trail)) >= max_trail_per_body)
			{
				auto weakest = m_fading.end();
				for (auto it = m_fading.begin(); it != m_fading.end(); ++it)
				{
					if (is_own_trail(*it) && (weakest == m_fading.end() || strength_now(*it) < strength_now(*weakest)))
					{
						weakest = it;
					}
				}
				weakest->strength = strength_now(*weakest);
				weakest->age = hold_seconds;
				weakest->trail = false;
			}
		}
		if (m_fading.size() >= max_fading)
		{
			m_fading.erase(faintest(m_fading.begin(), m_fading.end()));
		}
		m_fading.push_back(fading{x, y, contact, strength, 0.0, owner, trail});
	}

	void grass_presses::body(std::uint32_t key, double x, double y, const shadow_caster::contact_shape& contact,
	                         bool lying, bool on_grass)
	{
		auto [found, arrived] = m_bodies.try_emplace(key);
		tracked& tracked_body = found->second;
		if (arrived)
		{
			tracked_body = tracked{x, y, &contact, 0.0, x, y, lying, true};
		}
		if (tracked_body.contact != &contact)
		{
			// the old shape lets go where it was; a new stance (standing -> lying) eases in from nothing, a turn of the
			// same stance keeps its strength so the press does not dip
			fade_from(tracked_body.x, tracked_body.y, tracked_body.contact, tracked_body.strength, key, false);
			tracked_body.contact = &contact;
			if (tracked_body.lying != lying)
			{
				tracked_body.strength = 0.0;
				tracked_body.lying = lying;
			}
		}
		tracked_body.strength = std::min(1.0, tracked_body.strength + m_seconds / press_in_seconds);
		// the trail: a press left each time the body has travelled trail_spacing_px from the last one, on grass only
		const double moved_x = x - tracked_body.trail_x;
		const double moved_y = y - tracked_body.trail_y;
		if (moved_x * moved_x + moved_y * moved_y >= trail_spacing_px * trail_spacing_px)
		{
			if (on_grass)
			{
				fade_from(tracked_body.trail_x, tracked_body.trail_y, tracked_body.contact, tracked_body.strength, key, true);
			}
			tracked_body.trail_x = x;
			tracked_body.trail_y = y;
		}
		tracked_body.x = x;
		tracked_body.y = y;
		tracked_body.seen = true;
	}

	void grass_presses::end_frame()
	{
		// a body gone (out of view, dead and faded, invisible) lets go where it last stood
		for (auto it = m_bodies.begin(); it != m_bodies.end();)
		{
			if (it->second.seen)
			{
				++it;
				continue;
			}
			fade_from(it->second.x, it->second.y, it->second.contact, it->second.strength, it->first, false);
			it = m_bodies.erase(it);
		}
		m_pressers.clear();
		for (const auto& [key, tracked_body] : m_bodies)
		{
			m_pressers.push_back(
				grass_bake::presser{tracked_body.x, tracked_body.y, &press_of(*tracked_body.contact), tracked_body.strength});
		}
		const std::size_t bodies = m_pressers.size();
		for (const fading& press : m_fading)
		{
			m_pressers.push_back(grass_bake::presser{press.x, press.y, &press_of(*press.contact), strength_now(press)});
		}
		std::stable_sort(m_pressers.begin() + static_cast<std::ptrdiff_t>(bodies), m_pressers.end(),
		                 [](const grass_bake::presser& a, const grass_bake::presser& b) { return a.strength > b.strength; });
	}

	void grass_presses::clear()
	{
		m_bodies.clear();
		m_fading.clear();
		m_pressers.clear();
		if (!m_shapes.empty())
		{
			++m_shapes_version; // only when shapes go: a pinned capture clears every frame with none held
		}
		m_shapes.clear();
	}

	const grass_bake::press_shape& grass_presses::press_of(const shadow_caster::contact_shape& contact)
	{
		const auto known = m_shapes.find(&contact);
		if (known != m_shapes.end())
		{
			return known->second;
		}
#ifdef DEF_CLAUDE_TESTING
		// HB-0748: each build is counted and timed into the frame it lands on, so a spike names it
		const frame_timing::clock::time_point started = frame_timing::clock::now();
		grass_bake::press_shape built =
			m_reference_shapes ? grass_bake::press_shape_of_reference(contact.mask, contact.left, contact.top,
			                                                          contact.width, contact.height, contact.centre_x)
			                   : grass_bake::press_shape_of(contact.mask, contact.left, contact.top, contact.width,
			                                                contact.height, contact.centre_x);
		const auto spent = std::chrono::duration_cast<std::chrono::microseconds>(frame_timing::clock::now() - started);
		frame_timing::get().note(frame_mark::press_shapes_built);
		frame_timing::get().note(frame_mark::press_shape_us, static_cast<std::uint32_t>(spent.count()));
		return m_shapes.emplace(&contact, std::move(built)).first->second;
#else
		return m_shapes
			.emplace(&contact, grass_bake::press_shape_of(contact.mask, contact.left, contact.top, contact.width,
			                                             contact.height, contact.centre_x))
			.first->second;
#endif
	}

}
