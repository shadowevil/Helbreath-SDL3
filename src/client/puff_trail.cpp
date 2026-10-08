#include "puff_trail.h"

#include "shared/util/units.h"

#include <algorithm>
#include <cmath>

namespace hb::client
{
	namespace units = hb::shared::units;

	std::uint8_t puff_trail_spec::alpha_at(double age_ms) const
	{
		const double fade_in = std::max(min_phase_ms, fade_in_ms);
		const double fade_out = std::max(min_phase_ms, fade_out_ms);
		const double hold_end = fade_in + std::max(0.0, hold_ms);
		double level = 0.0;
		if (age_ms < 0.0 || age_ms >= hold_end + fade_out)
		{
			level = 0.0;
		}
		else if (age_ms < fade_in)
		{
			level = age_ms / fade_in;
		}
		else if (age_ms < hold_end)
		{
			level = 1.0;
		}
		else
		{
			level = 1.0 - (age_ms - hold_end) / fade_out;
		}
		return static_cast<std::uint8_t>(std::lround(level * static_cast<double>(alpha)));
	}

	double puff_trail_spec::eased_at(double age_ms) const
	{
		const double life = std::max(min_phase_ms, life_ms());
		const double t = std::clamp(age_ms / life, 0.0, 1.0);
		return 1.0 - (1.0 - t) * (1.0 - t);
	}

	void puff_trail_field::begin_frame()
	{
		for (emitter& one : m_emitters)
		{
			one.seen = false;
		}
	}

	puff_trail_field::emitter* puff_trail_field::find(std::uint32_t host_id, std::string_view effect_id)
	{
		for (emitter& one : m_emitters)
		{
			if (one.host_id == host_id && one.effect_id == effect_id)
			{
				return &one;
			}
		}
		return nullptr;
	}

	double puff_trail_field::gap_seconds(const puff_trail_spec& spec)
	{
		const double low = std::max(puff_trail_spec::min_phase_ms, std::min(spec.spawn_min_ms, spec.spawn_max_ms));
		const double high = std::max(low, spec.spawn_max_ms);
		std::uniform_real_distribution<double> jitter(low, high);
		return jitter(m_rng) / units::milliseconds_per_second;
	}

	bool puff_trail_field::due(std::uint32_t host_id, std::string_view effect_id, const puff_trail_spec& spec,
	                           double now_seconds)
	{
		emitter* found = find(host_id, effect_id);
		if (found == nullptr)
		{
			// The first puff comes after a random share of one gap, so a crowd of poisonous hosts that came into
			// view together does not puff in step.
			emitter fresh;
			fresh.host_id = host_id;
			fresh.effect_id = std::string(effect_id);
			std::uniform_real_distribution<double> stagger(0.0, 1.0);
			fresh.next_spawn_seconds = now_seconds + stagger(m_rng) * gap_seconds(spec);
			m_emitters.push_back(std::move(fresh));
			found = &m_emitters.back();
		}
		found->seen = true;
		return now_seconds >= found->next_spawn_seconds;
	}

	void puff_trail_field::spawn(const puff_request& request)
	{
		if (request.spec == nullptr)
		{
			return;
		}
		if (emitter* found = find(request.host_id, request.effect_id); found != nullptr)
		{
			found->next_spawn_seconds = request.now_seconds + gap_seconds(*request.spec);
		}
		if (m_puffs.size() >= max_live_puffs)
		{
			return; // the schedule still advanced, so a full list thins the trail rather than stalling it
		}
		puff made;
		made.effect_id = std::string(request.effect_id);
		made.spec = *request.spec;
		made.tile_x = request.tile_x;
		made.tile_y = request.tile_y;
		made.world_x = request.world_x;
		made.world_y = request.world_y;
		made.scale = request.scale;
		made.reference = request.reference;
		made.rise_total_px = request.rise_total_px;
		made.frame_start = request.frame_start;
		made.frame_count = request.frame_count;
		made.frame_ms = request.frame_ms;
		made.born_seconds = request.now_seconds;
		m_puffs.push_back(std::move(made));
	}

	void puff_trail_field::end_frame()
	{
		std::erase_if(m_emitters, [](const emitter& one) { return !one.seen; });
	}

	void puff_trail_field::update(double now_seconds)
	{
		std::erase_if(m_puffs, [now_seconds](const puff& one)
		              { return (now_seconds - one.born_seconds) * units::milliseconds_per_second >= one.spec.life_ms(); });
	}

	void puff_trail_field::clear()
	{
		m_emitters.clear();
		m_puffs.clear();
	}

} // namespace hb::client
