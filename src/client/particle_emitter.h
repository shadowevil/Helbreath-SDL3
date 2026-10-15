#pragma once

#include "camera.h"
#include "effect_player.h"
#include "renderer.h"

#include "shared/util/rng.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	class asset_archives;

	// Every emitter has an integer id (the data keys by it); a host names one by this enum, never by string.
	enum class particle_emitter_id : std::uint16_t
	{
		pet_body_spark = 1, // rises off a pet's body in its colour
		pet_orb_spark = 2,  // falls gold off a ring's orb
	};

	// A min..max pair read from a two-number JSON array (or one number for a fixed value).
	struct emitter_range
	{
		double min = 0.0;
		double max = 0.0;
	};

	// One emitter definition (effects.hba data/particle_emitters.json, HB-0449): how a particle is born and how it
	// lives. Where it spawns and how often is the host's call; the look and motion are data.
	struct particle_emitter_spec
	{
		std::string name; // for authors and logs only
		std::string effect; // the art's effect id; empty = the host names it (a pet's own sparkle sheet)
		effect_player::blend_mode blend = effect_player::blend_mode::additive;
		emitter_range offset_x;  // world px from the spawn point
		emitter_range offset_y;
		emitter_range velocity_x; // world px per second
		emitter_range velocity_y;
		double life_seconds = 1.0;
		double brightness = 1.0;  // peak alpha share (0..1)
		bool subject_tint = true; // tint omitted: the host's colour
		color tint{255, 255, 255, 255};
		double whiten = 0.0; // share of the way from the tint to white
	};

	// A short-lived particle in world px. It carries its emitter so one field can mix kinds.
	struct emitted_particle
	{
		double x = 0.0;
		double y = 0.0;
		double vx = 0.0;
		double vy = 0.0;
		double life = 0.0;
		double max_life = 0.0;
		double brightness = 1.0;
		color tint{255, 255, 255, 255};
		const particle_emitter_spec* spec = nullptr;
	};

	// The live particles of one host. The sheet's frames play once over a particle's life (a twinkle).
	class particle_field
	{
	public:
		// Moves every particle on and drops the spent ones.
		void step(double step_seconds);
		// Births one particle of `spec` at `origin`; `subject_tint` colours it unless the spec names a tint.
		void spawn(const particle_emitter_spec& spec, const world_point& origin, const color& subject_tint,
		           hb::shared::util::rng& dice);
		// Draws every particle; `fallback_effect` is the art for a spec that names none; `alpha` fades them (0..1).
		void draw(renderer& target, const camera& view, const effect_player& effects,
		          std::string_view fallback_effect, double alpha) const;

		[[nodiscard]] bool empty() const { return m_particles.empty(); }

	private:
		std::vector<emitted_particle> m_particles;
	};

	// Every emitter definition, read once.
	class particle_emitter_library
	{
	public:
		// Reads data/particle_emitters.json once; later calls are free.
		void ensure_loaded(const asset_archives& archives);
		// nullptr when the id is not defined.
		// Pointers stay valid for the library's life: the map is filled once at load and never changed after.
		[[nodiscard]] const particle_emitter_spec* find(particle_emitter_id id) const;

	private:
		static constexpr std::string_view data_path = "data/particle_emitters.json";

		bool m_loaded = false;
		std::unordered_map<std::uint16_t, particle_emitter_spec> m_specs;
	};

} // namespace hb::client
