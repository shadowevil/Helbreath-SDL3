#pragma once

#include "server/scripts/hook_enums.h"
#include "server/scripts/script_types.h"

#include "server/active_status.h"
#include "server/creature_service.h"
#include "server/npc.h"

#include "shared/game/pathfinding.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// What every hook carries as `context` (HB-0395, plan creature_scripting sect. 2): the creature it is about (a
// read-only view; creature hooks only), the world's queries, the loop clock, and the calling script's own text.

namespace hb::server::scripts
{

	class script_entry;

	// A creature as a script reads it. Never written through: a script changes a creature only through the
	// reference fields its hooks hand it. Valid for the one fire it was made for.
	class creature_view
	{
	public:
		creature_view(const npc& creature, const creature_template* tmpl) : m_creature(creature), m_template(tmpl) {}

		[[nodiscard]] std::uint32_t id() const { return m_creature.entity.id(); }
		[[nodiscard]] int type_id() const { return m_creature.creature_id; }
		[[nodiscard]] std::int64_t map_id() const { return m_creature.map_id; }
		[[nodiscard]] hb::shared::game::tile_coord tile() const
		{
			return {m_creature.entity.tile_x(), m_creature.entity.tile_y()};
		}
		[[nodiscard]] int hp() const { return m_creature.current_hp; }
		[[nodiscard]] int hp_max() const { return m_creature.max_hp; }
		[[nodiscard]] int mp() const { return m_creature.current_mp; }
		[[nodiscard]] int mp_max() const { return m_creature.max_mp; }
		[[nodiscard]] bool is_awake() const { return m_creature.awake; }
		[[nodiscard]] bool is_dead() const { return m_creature.dead; }
		[[nodiscard]] bool is_summon() const { return m_creature.is_summon(); }
		[[nodiscard]] bool survives_reboot() const { return m_creature.is_persisted(); }
		[[nodiscard]] std::uint32_t target_id() const { return m_creature.target_id; }
		[[nodiscard]] const std::vector<active_status>& statuses() const { return m_creature.statuses; }
		// Its creature type, or nullptr when the catalog no longer holds it.
		[[nodiscard]] const creature_template* creature_type() const { return m_template; }

	private:
		const npc& m_creature;
		const creature_template* m_template = nullptr;
	};

	// THE WORLD AS A SCRIPT MAY ASK IT. Queries only; nothing here moves a creature or changes a value. The world
	// runtime implements it; a self-test may fake it. The clock and the text calls are the framework's: a script
	// reaches them through its hook's context, which names the calling script.
	class script_world
	{
	public:
		static constexpr std::int32_t no_spell = 0; // a spell_id field's "none"

		virtual ~script_world() = default;

		// Rolls on the script framework's own generator, apart from the creature rng (whose sequence seeds replay).
		[[nodiscard]] virtual bool roll_percent(int percent) = 0;
		// low to high, both included.
		[[nodiscard]] virtual int roll_between(int low, int high) = 0;
		// Chebyshev tiles between two live entities (players or creatures) on one map; nullopt when either is gone
		// or they stand on different maps.
		[[nodiscard]] virtual std::optional<int> distance_tiles(std::uint32_t from_id, std::uint32_t to_id) const = 0;
		// The lowest-HP prey of `scope` inside the creature's aggro radius, by the targeting's own rules (a player wins
		// a tie); nullopt when there is none.
		[[nodiscard]] virtual std::optional<std::uint32_t> weakest_prey(std::uint32_t creature_id, prey_scope scope) = 0;
		// The nearest prey of `scope` inside the creature's aggro radius, by the rules the default search and
		// creature_before_engage's check ask; nullopt when there is none.
		[[nodiscard]] virtual std::optional<std::uint32_t> nearest_prey(std::uint32_t creature_id, prey_scope scope) = 0;
		// Whether a live id is an entered player (false for a creature or an id that is gone).
		[[nodiscard]] virtual bool is_player(std::uint32_t object_id) const = 0;
		// Whether the creature may cast the spell now (HB-0404): a spell is set (not 0), its mana covers the base cost
		// (creature_on_cast may still change it), and its cooldown on that spell is over.
		[[nodiscard]] virtual bool can_cast(std::uint32_t creature_id, std::int32_t spell_id) const = 0;
		// Puts a status that DOES something (hb_world status_effects, by internal name) on a live player or creature,
		// in the row's units: the magnitude per tick for a ticking one, the duration in milliseconds, where 0 means
		// until removed or death. `source_id` is who gets the credit (0 = none). Skips a corpse, an unknown status
		// and a harmful one on a player in arrival grace; the status's own exclusivity and reapply rules decide the
		// rest. True when it landed.
		[[nodiscard]] virtual bool set_status_effect(std::uint32_t target_id, std::string_view status_name,
		                                             int magnitude, int duration_ms, std::uint32_t source_id) = 0;
		// Puts a VISUAL aura (a status row with no gameplay effect) on a live player or creature until it is cleared or
		// the carrier dies. Refuses (false, one warning) an unknown status and one that is not visual-only.
		[[nodiscard]] virtual bool set_aura(std::uint32_t target_id, std::string_view aura_name) = 0;
		// Takes an aura off; true when the target carried it.
		virtual bool clear_aura(std::uint32_t target_id, std::string_view aura_name) = 0;
		// Takes a status off, whatever put it there; true when the target carried it.
		virtual bool clear_status_effect(std::uint32_t target_id, std::string_view status_name) = 0;

	private:
		friend class hook_context;
		friend class script_host;

		// The world loop's monotonic clock: what a fire point with no `now` of its own stamps its context with.
		[[nodiscard]] virtual double now_seconds() const = 0;
		// The calling script's text: a key in its settings' localization, or raw text (plan sect. 2b). One subtitle
		// line per script per creature; a line set without a colour draws in the client's 1999 gold.
		virtual void set_subtitle(std::uint32_t creature_id, const script_entry& caller, std::string_view key,
		                          std::optional<subtitle_colour> colour) = 0;
		virtual void clear_subtitle(std::uint32_t creature_id, const script_entry& caller) = 0;
		// One player, or every entered player.
		virtual void tell_player(std::uint32_t player_id, const script_entry& caller, std::string_view key) = 0;
		virtual void tell_everyone(const script_entry& caller, std::string_view key) = 0;
	};

	// The `context` field of every hook: made by the game code at the fire point, alive for that one fire.
	class hook_context
	{
	public:
		hook_context(script_world& world, double clock_seconds) : m_world(world), m_clock_seconds(clock_seconds) {}
		hook_context(script_world& world, double clock_seconds, const creature_view& creature)
			: m_world(world), m_clock_seconds(clock_seconds), m_creature(&creature)
		{
		}
		hook_context(const hook_context&) = delete;
		hook_context& operator=(const hook_context&) = delete;
		hook_context(hook_context&&) = delete;
		hook_context& operator=(hook_context&&) = delete;
		~hook_context() = default;

		[[nodiscard]] script_world& world() const { return m_world; }
		[[nodiscard]] bool has_self() const { return m_creature != nullptr; }
		// The creature a creature hook is about: the script's own. Asked on a hook with none, it throws: a script
		// fault, which disables the script with one message.
		[[nodiscard]] const creature_view& self() const;
		// The world loop's monotonic clock (not the wall clock: that is world_every_second's unix_seconds).
		[[nodiscard]] double clock_seconds() const { return m_clock_seconds; }
		[[nodiscard]] std::int64_t clock_ms() const;

		// The calling script's own text. The subtitle is this creature's; it throws outside a creature hook or a fire.
		void set_subtitle(std::string_view key, std::optional<subtitle_colour> colour = std::nullopt) const;
		void clear_subtitle() const;
		void tell_player(std::uint32_t player_id, std::string_view key) const;
		void tell_everyone(std::string_view key) const;
		// The calling script's name (its file stem), for a message that names it; it throws outside a subscriber.
		[[nodiscard]] const std::string& caller_name() const;

	private:
		friend class hook_table;

		// The caller, or a throw when the text call came from outside a subscriber.
		[[nodiscard]] const script_entry& require_caller() const;

		script_world& m_world;
		double m_clock_seconds = 0.0;
		const creature_view* m_creature = nullptr;
		mutable const script_entry* m_caller = nullptr; // the script whose subscriber is running, set by hook_table
	};

} // namespace hb::server::scripts
