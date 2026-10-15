#include "particle_emitter.h"

#include "asset_archives.h"

#include "shared/util/log.h"
#include "shared/util/units.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <system_error>

namespace hb::client
{

	namespace
	{
		constexpr std::size_t rgb_channel_count = 3;
		constexpr std::size_t range_bounds = 2;
		constexpr double channel_ceiling = 255.0;
		constexpr int channel_max = 255;
		constexpr std::uint8_t opaque_alpha = 255;

		// A number, or a [min, max] pair; anything else leaves `out` as it was.
		void read_range(const nlohmann::json& row, std::string_view key, emitter_range& out)
		{
			const auto found = row.find(key);
			if (found == row.end())
			{
				return;
			}
			if (found->is_number())
			{
				out.min = found->get<double>();
				out.max = out.min;
			}
			else if (found->is_array() && found->size() >= range_bounds && (*found)[0].is_number() &&
			         (*found)[1].is_number())
			{
				out.min = std::min((*found)[0].get<double>(), (*found)[1].get<double>());
				out.max = std::max((*found)[0].get<double>(), (*found)[1].get<double>());
			}
		}

		std::uint8_t whitened(std::uint8_t channel, double share)
		{
			return static_cast<std::uint8_t>(std::lround(channel + (channel_ceiling - channel) * share));
		}

		std::uint8_t tint_channel(const nlohmann::json& value)
		{
			return static_cast<std::uint8_t>(std::clamp(value.is_number() ? value.get<int>() : 0, 0, channel_max));
		}

		// false (after a log) when a field has the wrong type; the caller then skips the emitter.
		bool read_spec(std::string_view id, const nlohmann::json& row, particle_emitter_spec& spec)
		{
			try
			{
				spec.name = row.value("name", std::string{});
				spec.effect = row.value("effect", std::string{});
				const std::string blend = row.value("blend", std::string("add"));
				if (blend == "blend")
				{
					spec.blend = effect_player::blend_mode::alpha;
				}
				else if (blend == "none")
				{
					spec.blend = effect_player::blend_mode::none;
				}
				else if (blend != "add")
				{
					log::warning("particle emitter {}: unknown blend '{}' - drawn additive", id, blend);
				}
				read_range(row, "offset_x", spec.offset_x);
				read_range(row, "offset_y", spec.offset_y);
				read_range(row, "velocity_x", spec.velocity_x);
				read_range(row, "velocity_y", spec.velocity_y);
				spec.life_seconds =
					std::max(0.0, row.value("life_ms", 1000.0)) / hb::shared::units::milliseconds_per_second;
				spec.brightness = std::clamp(row.value("brightness", 1.0), 0.0, 1.0);
				spec.whiten = std::clamp(row.value("whiten", 0.0), 0.0, 1.0);
				if (const auto found = row.find("tint");
				    found != row.end() && found->is_array() && found->size() >= rgb_channel_count)
				{
					spec.subject_tint = false;
					spec.tint = color{tint_channel((*found)[0]), tint_channel((*found)[1]), tint_channel((*found)[2]),
					                  spec.tint.a};
				}
			}
			catch (const nlohmann::json::exception& problem)
			{
				log::error("particle emitter {} has a wrong-typed field - skipped: {}", id, problem.what());
				return false;
			}
			if (spec.life_seconds <= 0.0)
			{
				log::warning("particle emitter {} has no life - it never shows", id);
			}
			return true;
		}
	} // namespace

	void particle_field::step(double step_seconds)
	{
		for (emitted_particle& particle : m_particles)
		{
			particle.life -= step_seconds;
			particle.x += particle.vx * step_seconds;
			particle.y += particle.vy * step_seconds;
		}
		std::erase_if(m_particles, [](const emitted_particle& particle) { return particle.life <= 0.0; });
	}

	void particle_field::spawn(const particle_emitter_spec& spec, const world_point& origin,
	                           const color& subject_tint, hb::shared::util::rng& dice)
	{
		emitted_particle particle;
		particle.x = origin.x + dice.range_real(spec.offset_x.min, spec.offset_x.max);
		particle.y = origin.y + dice.range_real(spec.offset_y.min, spec.offset_y.max);
		particle.vx = dice.range_real(spec.velocity_x.min, spec.velocity_x.max);
		particle.vy = dice.range_real(spec.velocity_y.min, spec.velocity_y.max);
		particle.life = spec.life_seconds;
		particle.max_life = spec.life_seconds;
		particle.brightness = spec.brightness;
		const color base = spec.subject_tint ? subject_tint : spec.tint;
		particle.tint =
			color{whitened(base.r, spec.whiten), whitened(base.g, spec.whiten), whitened(base.b, spec.whiten), base.a};
		particle.spec = &spec;
		m_particles.push_back(particle);
	}

	void particle_field::draw(renderer& target, const camera& view, const effect_player& effects,
	                          std::string_view fallback_effect, double alpha) const
	{
		// the frame window is looked up again only when the art changes from the previous particle's
		std::string_view window_art;
		int frame_start = 0;
		int frame_count = 0;
		bool window_known = false;
		for (const emitted_particle& particle : m_particles)
		{
			const std::string_view art = particle.spec->effect.empty() ? fallback_effect : particle.spec->effect;
			if (!window_known || art != window_art)
			{
				frame_start = 0;
				frame_count = 0;
				effects.window_of(art, frame_start, frame_count);
				window_art = art;
				window_known = true;
			}
			if (frame_count <= 0)
			{
				continue;
			}
			// one twinkle over the particle's life: the sheet grows, flares and shrinks on its own
			const double spent = particle.max_life > 0.0 ? 1.0 - particle.life / particle.max_life : 1.0;
			const int frame = frame_start + std::clamp(static_cast<int>(spent * frame_count), 0, frame_count - 1);
			const auto shown = static_cast<std::uint8_t>(
				std::lround(std::clamp(particle.brightness * alpha, 0.0, 1.0) * opaque_alpha));
			if (shown == 0)
			{
				continue;
			}
			const color tint{particle.tint.r, particle.tint.g, particle.tint.b, opaque_alpha};
			effects.draw_frame(target, view, art, frame, particle.x, particle.y, particle.spec->blend, tint, shown);
		}
	}

	void particle_emitter_library::ensure_loaded(const asset_archives& archives)
	{
		if (m_loaded)
		{
			return;
		}
		const std::vector<std::uint8_t> bytes = archives.read_data(data_path);
		const nlohmann::json doc = nlohmann::json::parse(bytes.begin(), bytes.end(), nullptr, false, true);
		// missing or unreadable disables particles quietly, with this one warning
		m_loaded = true;
		if (doc.is_discarded() || !doc.contains("emitters") || !doc["emitters"].is_object())
		{
			log::warning("particle emitters: {} is missing or unreadable - no particles draw", data_path);
			return;
		}
		for (const auto& [key, row] : doc["emitters"].items())
		{
			// the key is the integer id
			int id = 0;
			const auto parsed = std::from_chars(key.data(), key.data() + key.size(), id);
			if (parsed.ec != std::errc{} || parsed.ptr != key.data() + key.size() || id < 0 ||
			    id > std::numeric_limits<std::uint16_t>::max() || !row.is_object())
			{
				log::error("particle emitters: key '{}' is not an integer id with an object - skipped", key);
				continue;
			}
			particle_emitter_spec spec;
			if (read_spec(key, row, spec))
			{
				m_specs.emplace(static_cast<std::uint16_t>(id), std::move(spec));
			}
		}
	}

	const particle_emitter_spec* particle_emitter_library::find(particle_emitter_id id) const
	{
		const auto found = m_specs.find(static_cast<std::uint16_t>(id));
		return found != m_specs.end() ? &found->second : nullptr;
	}

} // namespace hb::client
