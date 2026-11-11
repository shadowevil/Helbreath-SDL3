#pragma once

#include "shared/game/animation.h"
#include "shared/game/appearance.h"
#include "shared/game/direction.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace hb::shared::game
{

	// Which team an entity belongs to (every entity carries one); relationships derive from it in relationship.h.
	// Wire-stable byte values, never renumbered (.claude/design/combat_design.md sect. 1).
	enum class faction : std::uint8_t
	{
		traveler = 0, // players only (unaffiliated newcomer; beginner PvP immunity)
		neutral = 1,  // creatures only (passive wildlife: attackable, retaliates only once hit)
		enemy = 2,    // creatures only (hostile monsters: aggress players on sight)
		aresden = 3,  // players + Aresden NPCs/guards
		elvine = 4,   // players + Elvine NPCs/guards
	};

	// A traveler levels no further than this until it becomes a citizen (HB-0515); its experience banks to one
	// point short of the next level, which citizenship then grants.
	inline constexpr int traveler_level_cap = 19;

	// A town faction's internal name; its home town map carries the same name.
	inline constexpr std::string_view aresden_faction_name = "aresden";
	inline constexpr std::string_view elvine_faction_name = "elvine";

	// A player's PvP opt-in (player-only): a civilian cannot INITIATE attacks on enemy-faction players. It lives
	// here so relationship.h need not depend on player.
	enum class engagement : std::uint8_t
	{
		civilian = 0,  // default: cannot initiate PvP on enemy-faction players
		combatant = 1, // opted into PvP
	};

	// WHY A KNOWN ENTITY WENT AWAY (entity_vanished.reason, HB-0446): `removed` lets the client play a departure
	// (a pet's unsummon sound); `left_view` drops it silently.
	enum class entity_vanish_reason : std::uint8_t
	{
		left_view = 0, // it still exists; it left this observer's interest area (walked off, map change)
		removed = 1,   // it is gone from the world (a pet unsummoned or logged out with its owner, a creature deleted)
	};

	// HOW A PET CAME INTO VIEW (entity_appeared.pet_arrival, HB-0446): `summoned` lets the client play the summon.
	enum class pet_arrival : std::uint8_t
	{
		already_present = 0, // it was already out: interest-area entry, map arrival, relog, revive; every non-pet
		summoned = 1,        // brought out this moment by an equip or a pendant swap that changed the pet or tier
	};

	// Generic, KIND-AGNOSTIC base for every world entity (identity, tile, facing, the action state machine), shared
	// by client and server. Nothing ticks itself: every host must call advance(), or every action gate stays shut.
	class entity
	{
	public:
		entity() = default;
		virtual ~entity() = default;

		std::uint32_t id() const { return m_id; }
		void set_id(std::uint32_t value) { m_id = value; }

		// Registry handle (entity_registry): which registered kind this is, 0 for none (a player); the renderer
		// resolves it to art.
		std::uint16_t display_id() const { return m_display_id; }
		void set_display_id(std::uint16_t value) { m_display_id = value; }

		// Team membership (see the faction enum above). Default traveler; creatures set theirs from their
		// template, players from their character row. Read by relationship.h on both client and server.
		faction get_faction() const { return m_faction; }
		void set_faction(faction value) { m_faction = value; }

		// Never damaged (shop/quest keepers) but still targetable and solid; streamed for the friendly cursor
		bool is_invulnerable() const { return m_invulnerable; }
		void set_invulnerable(bool value) { m_invulnerable = value; }
		// No PLAYER may damage it (the neutral guard, HB-0401); creatures still may. Streamed for the cursor.
		bool is_player_proof() const { return m_player_proof; }
		void set_player_proof(bool value) { m_player_proof = value; }

		appearance& look() { return m_appearance; }
		const appearance& look() const { return m_appearance; }

		std::uint8_t facing() const { return m_direction; } // 0-7 direction index (see direction.h)
		void set_direction(std::uint8_t value) { m_direction = value % direction_count; }
		void turn(int delta);

		// world-grid position. tile_x/y is the AUTHORITATIVE logical tile - during a move it is already
		// the DESTINATION (the original snaps logical position on the step; the slide is render-only).
		std::int16_t tile_x() const { return m_tile_x; }
		std::int16_t tile_y() const { return m_tile_y; }
		// teleport/snap: place at a tile and DROP any render slide (a warp, a spawn, a rejected step's snap-back)
		void set_tile(std::int16_t x, std::int16_t y)
		{
			m_tile_x = x;
			m_tile_y = y;
			end_slide();
		}

		// Origin of the render slide in FRACTIONAL tiles (== tile_x/y at rest), so a slide begun mid-slide continues
		// from where the sprite is drawn.
		[[nodiscard]] double slide_from_x() const { return m_slide_from_x; }
		[[nodiscard]] double slide_from_y() const { return m_slide_from_y; }

		// Whether a render slide is on screen. It runs on its OWN clock: a flinch snaps the animation, not the position.
		[[nodiscard]] bool is_sliding() const
		{
			return m_slide_duration > 0.0 && m_slide_elapsed < m_slide_duration;
		}

		// Starts a one-tile step in dir: logical tile jumps to the destination immediately (tile-true),
		// the render slide starts from wherever the entity is currently DRAWN, and the walk/run clock restarts.
		void start_move(direction dir, bool running);

		// Slides to an ABSOLUTE destination tile, restarting the walk/run clock (remote entities, whose steps arrive on
		// network cadence); the leg cycle restarts at frame 0 from rest, or every step where restarts_walk_per_step.
		// chain_overshoot (start_move only) seeds the slide with the time the previous one ran past its end.
		void slide_to(std::int16_t to_x, std::int16_t to_y, direction dir, bool running, bool chain_overshoot = false);

		// Corrects the logical tile but keeps the SPRITE continuous, gliding from where it is drawn (a rejected step's
		// rubber-band). begin_slide still snaps past its distance ceiling.
		void glide_to(std::int16_t x, std::int16_t y, double duration_seconds)
		{
			const double origin_x = slide_position_x();
			const double origin_y = slide_position_y();
			m_tile_x = x;
			m_tile_y = y;
			begin_slide(origin_x, origin_y, duration_seconds);
		}

		// Starts a one-tile LUNGE while playing `action` (the dash); like start_move, but m_lunging paces the slide off
		// the swing's frames until the next start_action.
		void start_lunge(direction dir, std::uint8_t action);

		// Whether a dash lunge is sliding the entity across a tile (renderer interpolates slide_from -> tile
		// on the swing's frame phase rather than on the slide's linear clock).
		[[nodiscard]] bool is_lunging() const { return m_lunging; }

		[[nodiscard]] bool is_moving() const { return is_moving_action(m_action); }

		// whether the entity is in its RUNNING gait (the wire flag); a kind with no run gait is never running
		[[nodiscard]] bool is_running() const
		{
			return run_action() != walk_action() && m_action == run_action();
		}

		// Fraction [0,1] of the current slide on its own clock; extra_seconds samples past the last sim step for smooth
		// motion. 1.0 with no slide.
		[[nodiscard]] double move_progress(double extra_seconds = 0.0) const;

		// the current action, an opaque index into THIS entity kind's action set
		std::uint8_t action() const { return m_action; }

		// switches to the action and restarts its clock; refused (false) when out of range or
		// can_start() denies it - e.g. nothing interrupts dying
		bool start_action(std::uint8_t next);

		// returns to the at-rest (stand) pose - this kind's rest action. Used when authoritative movement
		// ends: a remote entity receiving the server's stop signal leaves its looping walk animation.
		bool start_rest() { return start_action(rest_action()); }

		// advances the action clock; fires on_action_finished() exactly once when a one-shot action's
		// last frame has fully elapsed. action_time_scale (HB-0775) runs the action and animation clocks at
		// step x scale (0.5 = half speed) while the walk slide keeps real time; the server never passes one.
		static constexpr double real_time_scale = 1.0;
		void advance(double step_seconds, double action_time_scale = real_time_scale);

		// animation step within the current direction (frame counts come from the kind's timing table,
		// so server and client compute the identical step)
		std::size_t animation_step() const;

		// complete frame index for direction-major sheets
		std::size_t animation_frame() const;

		// the idle / standing action index (the default at-rest pose), from the derived kind
		[[nodiscard]] virtual std::uint8_t rest_action() const = 0;
		// The at-rest pose at the current facing, its first frame: a stance that holds still whatever the entity is
		// doing (the grass presses from its feet, HB-0742). Its sheet is rest_action(), indexed like action().
		[[nodiscard]] std::size_t rest_frame() const;

		bool action_finished() const { return m_action_finished; }

		// Dwell on one frame of the CURRENT action for extra_periods more frame-periods (the dash's down-strike);
		// cleared by the next start_action.
		void hold_action_frame(std::uint8_t frame, std::uint8_t extra_periods)
		{
			m_hold_frame = frame;
			m_hold_extra = extra_periods;
			m_hold_released = false;
		}

		// Whether a frame hold is set and not yet released: the herb pick's open hold. A renderer that does not draw
		// by frames (the 3D body) reads it to loop its own clip for as long as the hold lasts.
		[[nodiscard]] bool frame_hold_open() const { return m_hold_extra > 0 && !m_hold_released; }

		// After a released frame hold: how far the frames past the held one have played, 0..1 (0 while the held frame
		// still dwells). The hold-aware progress of the stand-up a herb pick plays out. 0 without a released hold.
		[[nodiscard]] double hold_release_progress() const;
		[[nodiscard]] bool frame_hold_released() const { return m_hold_extra > 0 && m_hold_released; }

		// HB-0815: ends an open-ended frame hold now. The held frame finishes its current period, then the rest of the
		// action plays out at its normal pace. No-op without a hold.
		void release_frame_hold();

		// Seconds until the current one-shot action finishes (any frame hold included); 0 once it has.
		[[nodiscard]] double action_seconds_left() const;

		// The continuous (fractional) frame position of the current action: elapsed / frame_period, IGNORING
		// any frame hold. Drives the dash slide so the player arrives exactly as a chosen frame appears.
		[[nodiscard]] double animation_phase() const;

		// duration in seconds of one full cycle of the given action, per this kind's timing table (plus any
		// frame hold on the current action)
		[[nodiscard]] double action_duration(std::uint8_t action) const;

		// Number of action slots this entity KIND defines (its class is the source of truth); indices are
		// 0 .. action_count()-1.
		[[nodiscard]] virtual std::uint8_t action_count() const = 0;

		// Injects the real per-action frames-per-direction from the loaded sheets (client-side); a 0 or absent entry
		// keeps the default. Kinds with baked timing ignore it; the authored DURATION always holds.
		virtual void set_sheet_frame_counts(const std::vector<std::uint8_t>& frames_per_direction)
		{
			static_cast<void>(frames_per_direction);
		}

	protected:
		// --- per-kind action model: the derived entity kind supplies its action set ---
		// timing for one of this kind's actions (caller guarantees action < action_count())
		[[nodiscard]] virtual const action_timing& action_timing_at(std::uint8_t action) const = 0;
		// the walking action index (start_move uses it when not running)
		[[nodiscard]] virtual std::uint8_t walk_action() const = 0;
		// the running action index; defaults to walk for kinds with no separate run
		[[nodiscard]] virtual std::uint8_t run_action() const { return walk_action(); }
		// whether an action slides the entity between tiles; default = the walk or run action
		[[nodiscard]] virtual bool is_moving_action(std::uint8_t action) const
		{
			return action == walk_action() || action == run_action();
		}
		// Whether every step restarts the leg cycle at frame 0, even straight after another step (HB-0394). Default no:
		// a player's held walk keeps one continuous phase; a walk begun from rest restarts for every kind regardless.
		[[nodiscard]] virtual bool restarts_walk_per_step() const { return false; }

		// gate on an action change; base allows everything, kinds tighten (e.g. lock dying). The
		// server's verdict ultimately wins.
		[[nodiscard]] virtual bool can_start(std::uint8_t next) const;
		virtual void on_action_finished() {}

		// Swaps the action index WITHOUT resetting the slide or animation clocks (the peace/combat stance variants); the
		// caller guarantees identical timing.
		void swap_action(std::uint8_t next)
		{
			if (next < action_count())
			{
				m_action = next;
			}
		}

	private:
		// Where the entity is drawn NOW, in fractional tiles on the slide's linear clock - the next slide's origin. A
		// dash mid-swing draws on an eased phase instead (camera.cpp).
		[[nodiscard]] double slide_position_x() const;
		[[nodiscard]] double slide_position_y() const;

		// Begins a render slide from an explicit fractional origin to the (already updated) logical tile over
		// duration_seconds. Snaps instead when the gap is too big to be jitter - see entity.cpp.
		void begin_slide(double origin_x, double origin_y, double duration_seconds);

		// Drops any render slide: the entity is drawn exactly on its logical tile from here on.
		void end_slide()
		{
			m_slide_from_x = static_cast<double>(m_tile_x);
			m_slide_from_y = static_cast<double>(m_tile_y);
			m_slide_elapsed = 0.0;
			m_slide_duration = 0.0;
		}

		std::uint32_t m_id = 0;
		std::uint16_t m_display_id = 0; // entity_registry handle (0 = not a registry entity, e.g. a player)
		faction m_faction = faction::traveler; // team; creatures set theirs from the template, players from the row
		bool m_invulnerable = false;           // keepers: never damaged (still targetable/solid)
		bool m_player_proof = false;           // never damaged by a player; creatures still may
		appearance m_appearance{};
		std::uint8_t m_direction = static_cast<std::uint8_t>(direction::south); // face the camera by default
		std::int16_t m_tile_x = 0;
		std::int16_t m_tile_y = 0;
		// origin of the current render slide, in FRACTIONAL tiles (== m_tile when at rest). Fractional so a
		// slide can start mid-tile, from wherever the previous one had got to on screen.
		double m_slide_from_x = 0.0;
		double m_slide_from_y = 0.0;
		std::uint8_t m_action = 0; // action index 0 is the rest/stand action for every kind
		// Three clocks: the render slide (per STEP, restarted only by move/slide/lunge), the action's own clock
		// (one-shot completion), and the animation phase (continuous across tile seams, reset on a one-shot).
		double m_slide_elapsed = 0.0;
		double m_slide_duration = 0.0; // 0 = no slide in flight (drawn on the logical tile)
		// the last advance() step: bounds how much slide overshoot a chained step may inherit (HB-0728)
		double m_last_advance_seconds = 0.0;
		double m_action_elapsed = 0.0;
		double m_anim_elapsed = 0.0;
		bool m_action_finished = false;
		// true only while a dash lunge slides the entity across a tile during a (non-moving) attack action; set
		// by start_lunge, cleared by the next start_action. Tells the renderer to pace the slide off the swing.
		bool m_lunging = false;
		// optional frame hold (the dash): the current action dwells on m_hold_frame for m_hold_extra EXTRA
		// periods. m_hold_extra 0 = no hold. Cleared by start_action.
		std::uint8_t m_hold_frame = 0;
		std::uint8_t m_hold_extra = 0;
		bool m_hold_released = false; // release_frame_hold ran: the hold is only running out its last period
	};

} // namespace hb::shared::game
