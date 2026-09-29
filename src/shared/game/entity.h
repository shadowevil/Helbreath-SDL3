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

	// Which team an entity belongs to. Carried by EVERY entity (the base field below); players are
	// traveler/aresden/elvine, creatures are neutral/enemy or a town guard's aresden/elvine. The runtime
	// relationship between two entities (friendly/neutral/enemy) is computed from this plus the player-only
	// engagement/criminal state - see shared/game/relationship.h. Values are wire-stable (streamed as a
	// byte), so never renumber them; they mirror .claude/design/combat_design.md section 1.
	enum class faction : std::uint8_t
	{
		traveler = 0, // players only (unaffiliated newcomer; beginner PvP immunity)
		neutral = 1,  // creatures only (passive wildlife: attackable, retaliates only once hit)
		enemy = 2,    // creatures only (hostile monsters: aggress players on sight)
		aresden = 3,  // players + Aresden NPCs/guards
		elvine = 4,   // players + Elvine NPCs/guards
	};

	// Total enumerator count (for iteration / validation). Grows with the enum above, never renumbers.
	constexpr std::uint8_t faction_count = 5;

	// A town faction's internal name; its home town map carries the same name.
	inline constexpr std::string_view aresden_faction_name = "aresden";
	inline constexpr std::string_view elvine_faction_name = "elvine";

	// A player's PvP opt-in (player-only state; creatures never carry it). Civilian cannot INITIATE attacks
	// on enemy-faction players (it may still fight monsters and be attacked); combatant has opted in. Defined
	// here (not in player.h) so relationship.h can read it without depending on the player class.
	enum class engagement : std::uint8_t
	{
		civilian = 0,  // default: cannot initiate PvP on enemy-faction players
		combatant = 1, // opted into PvP
	};

	// Generic base for everything that lives in the world - players, monsters, npcs. It carries only
	// the logic common to ALL entities: identity, tile position, facing, the action state machine and
	// the animation clock. It is deliberately KIND-AGNOSTIC: it stores the current action as an opaque
	// index and asks the derived kind for the action model (how many actions, each action's timing,
	// which action is rest/walk/run). No kind's action vocabulary or timing table is baked in here -
	// the player's lives in player, a creature's in creature, etc. Pure simulation: no rendering, no
	// sockets, so client and server compile the same state machine and their math can never disagree.
	//
	// Timing model: advance() accumulates real seconds; the current animation step derives from elapsed
	// time over the action's frame period (from the kind's timing table). The server ticks at 20 tps
	// (50 ms steps); the client at frame rate - both walk the same milliseconds, so an action finishes
	// at the same moment on each side.
	//
	// THAT IS A PROMISE EACH SIDE HAS TO KEEP BY ACTUALLY CALLING advance(), and it is not free-standing:
	// nothing here ticks itself. The client drives it from its frame loop; the server from
	// world_runtime::advance_entities() on the 20 tps sim tick. It was written as a guarantee before the
	// server made a single such call, and the sentence read true enough that the resulting bug was hunted on
	// the client first: with no clock, m_action_finished is false forever, so every gate keyed on it stays
	// shut (player::can_start refuses EVERY action change once dying is set, which silently pinned a
	// resurrected player in the dying action and zeroed the wire's running flag on all their steps), and the
	// render slide clock never moves either, so is_sliding() reads true and move_progress() 0.0 for the rest
	// of that entity's life. A new host for this state machine keeps this promise or inherits all of that.
	//
	// Action model: the client starts actions optimistically and reports them; the server validates
	// with can_start() and the same timing, and rejects with its authoritative state when invalid.
	class entity
	{
	public:
		entity() = default;
		virtual ~entity() = default;

		std::uint32_t id() const { return m_id; }
		void set_id(std::uint32_t value) { m_id = value; }

		// Registry handle (entity_registry): WHICH registered entity kind this is - the server's wire id
		// for "show entity N". 0 means "not a registry entity" (e.g. a player character). The renderer
		// resolves this to the entity's art; the server references it on the wire.
		std::uint16_t display_id() const { return m_display_id; }
		void set_display_id(std::uint16_t value) { m_display_id = value; }

		// Team membership (see the faction enum above). Default traveler; creatures set theirs from their
		// template, players from their character row. Read by relationship.h on both client and server.
		faction get_faction() const { return m_faction; }
		void set_faction(faction value) { m_faction = value; }

		// Whether this entity can never be damaged (shop/quest keepers). Still targetable (a click can open a
		// shop) and still solid - this only blocks damage. Server authoritative; streamed so the client can
		// pick the friendly cursor/nameplate over a keeper. Most entities leave this false.
		bool is_invulnerable() const { return m_invulnerable; }
		void set_invulnerable(bool value) { m_invulnerable = value; }

		appearance& look() { return m_appearance; }
		const appearance& look() const { return m_appearance; }

		std::uint8_t facing() const { return m_direction; } // 0-7 direction index (see direction.h)
		void set_direction(std::uint8_t value) { m_direction = value % direction_count; }
		void turn(int delta);

		// world-grid position. tile_x/y is the AUTHORITATIVE logical tile - during a move it is already
		// the DESTINATION (the original snaps logical position on the step; the slide is render-only).
		std::int16_t tile_x() const { return m_tile_x; }
		std::int16_t tile_y() const { return m_tile_y; }
		// teleport/snap: place at a tile and DROP any render slide, so the entity appears there instantly.
		// This is the deliberate snap path - a warp, a spawn, and the authoritative snap-back when the server
		// rejects a predicted step.
		void set_tile(std::int16_t x, std::int16_t y)
		{
			m_tile_x = x;
			m_tile_y = y;
			end_slide();
		}

		// Origin of the render slide, in FRACTIONAL tile units (== tile_x/y at rest). Fractional on purpose: a
		// slide that begins while the previous one is still on screen starts from the CURRENT interpolated
		// position rather than from the logical tile, so back-to-back steps never pop the sprite forward onto
		// its tile before sliding on.
		[[nodiscard]] double slide_from_x() const { return m_slide_from_x; }
		[[nodiscard]] double slide_from_y() const { return m_slide_from_y; }

		// Whether a render slide is still on screen. It runs on its OWN clock, independent of the action: a
		// walk interrupted by a one-shot (the flinch on being hit) keeps gliding into its destination tile
		// while the new animation snaps - animation snaps, position does not.
		[[nodiscard]] bool is_sliding() const
		{
			return m_slide_duration > 0.0 && m_slide_elapsed < m_slide_duration;
		}

		// Starts a one-tile step in dir: logical tile jumps to the destination immediately (tile-true),
		// the render slide starts from wherever the entity is currently DRAWN, and the walk/run clock restarts.
		void start_move(direction dir, bool running);

		// Slides to an ABSOLUTE destination tile, restarting the walk/run clock. For remote entities the
		// server streams each step's destination directly, so this is driven by the authoritative tile rather
		// than a local delta - and those steps arrive on network cadence, so this is the path that most often
		// begins a slide while the previous one is still on screen.
		void slide_to(std::int16_t to_x, std::int16_t to_y, direction dir, bool running);

		// Corrects the logical tile while keeping the SPRITE continuous: the render slide is re-seeded from
		// wherever the entity is currently drawn and glides into the corrected tile over duration_seconds,
		// leaving the ACTION and the facing untouched. This is the small authoritative rubber-band a rejected
		// step produces - set_tile is the deliberate teleport and stays right for a warp, but it ends the
		// slide outright, so a half-tile correction snapped the sprite mid-stride and read as a bug rather
		// than a stumble. begin_slide still snaps by itself past its own distance ceiling, so a correction too
		// large to be jitter can never be smeared across the map.
		void glide_to(std::int16_t x, std::int16_t y, double duration_seconds)
		{
			const double origin_x = slide_position_x();
			const double origin_y = slide_position_y();
			m_tile_x = x;
			m_tile_y = y;
			begin_slide(origin_x, origin_y, duration_seconds);
		}

		// Starts a one-tile LUNGE in dir while playing `action` (the dash: the character travels one tile WHILE
		// swinging, the original's blended attack-move). Like start_move it jumps the logical tile to the
		// destination and begins the render slide, but it plays the given (attack) action instead of a walk
		// gait, and flags m_lunging so the renderer paces the slide off the swing's frames even though an
		// attack is not a "moving" action. The flag clears on the next start_action (e.g. the post-swing rest).
		void start_lunge(direction dir, std::uint8_t action);

		// Whether a dash lunge is sliding the entity across a tile (renderer interpolates slide_from -> tile
		// on the swing's frame phase rather than on the slide's linear clock).
		[[nodiscard]] bool is_lunging() const { return m_lunging; }

		[[nodiscard]] bool is_moving() const { return is_moving_action(m_action); }

		// whether the entity is in its RUNNING gait (the wire "running" flag). Kinds with no separate
		// run gait (run_action defaults to walk_action) are never running, so this stays correct when a
		// generic entity reuses an action index the player happens to use for run.
		[[nodiscard]] bool is_running() const
		{
			return run_action() != walk_action() && m_action == run_action();
		}

		// Fraction [0,1] of the current slide completed, on the slide's OWN clock; extra_seconds lets the
		// renderer sample a little past the last sim step (interpolation_alpha * step) for smooth sub-frame
		// motion. 1.0 when no slide is in flight.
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
		// last frame has fully elapsed
		void advance(double step_seconds);

		// animation step within the current direction (frame counts come from the kind's timing table,
		// so server and client compute the identical step)
		std::size_t animation_step() const;

		// complete frame index for direction-major sheets
		std::size_t animation_frame() const;

		bool action_finished() const { return m_action_finished; }

		// Make the CURRENT action dwell on one frame for `extra_periods` extra frame-periods (the dash holds
		// its down-strike frame so the hit reads with impact). Cleared by the next start_action; extra_periods
		// 0 = no hold. Lengthens the action by that many periods (action_duration accounts for it).
		void hold_action_frame(std::uint8_t frame, std::uint8_t extra_periods)
		{
			m_hold_frame = frame;
			m_hold_extra = extra_periods;
		}

		// The continuous (fractional) frame position of the current action: elapsed / frame_period, IGNORING
		// any frame hold. Drives the dash slide so the player arrives exactly as a chosen frame appears.
		[[nodiscard]] double animation_phase() const;

		// duration in seconds of one full cycle of the given action, per this kind's timing table (plus any
		// frame hold on the current action)
		[[nodiscard]] double action_duration(std::uint8_t action) const;

		// Number of action slots this entity KIND defines - its CLASS is the source of truth (shared by
		// client and server, so they cannot drift). Usually the 5 canonical creature actions
		// (stand/walk/attack/hit/dying), but an entity class may define fewer actually-used actions or
		// MORE than 5; the standardized pak carries one action sheet per slot. Action indices are
		// 0 .. action_count()-1.
		[[nodiscard]] virtual std::uint8_t action_count() const = 0;

		// Injects the REAL per-action frames-per-direction read from the loaded art sheets (client-side,
		// where the pak is available). Indexed by action id; a 0 entry or an absent action keeps that
		// action's default. The base no-ops (kinds whose timing is baked - e.g. the player, matched to its
		// own body pak - need nothing); a data-driven kind like creature applies the counts so frame_index
		// strides by the real sheet width while holding each action's authored DURATION (so the server,
		// which keeps the nominal table, still computes the identical step pacing).
		virtual void set_sheet_frame_counts(const std::vector<std::uint8_t>& frames_per_direction)
		{
			static_cast<void>(frames_per_direction);
		}

	protected:
		// --- per-kind action model: the derived entity kind supplies its action set ---
		// timing for one of this kind's actions (caller guarantees action < action_count())
		[[nodiscard]] virtual const action_timing& action_timing_at(std::uint8_t action) const = 0;
		// the idle / standing action index (the default at-rest pose)
		[[nodiscard]] virtual std::uint8_t rest_action() const = 0;
		// the walking action index (start_move uses it when not running)
		[[nodiscard]] virtual std::uint8_t walk_action() const = 0;
		// the running action index; defaults to walk for kinds with no separate run
		[[nodiscard]] virtual std::uint8_t run_action() const { return walk_action(); }
		// whether an action slides the entity between tiles; default = the walk or run action
		[[nodiscard]] virtual bool is_moving_action(std::uint8_t action) const
		{
			return action == walk_action() || action == run_action();
		}

		// gate on an action change; base allows everything, kinds tighten (e.g. lock dying). The
		// server's verdict ultimately wins.
		[[nodiscard]] virtual bool can_start(std::uint8_t next) const;
		virtual void on_action_finished() {}

		// Swaps the current action index WITHOUT resetting the slide or animation clocks - for swapping
		// between actions that share identical timing (the peace/combat stance variants), so a mid-slide
		// stance toggle neither restarts the current tile's slide nor snaps the gait. The caller guarantees
		// `next` has the same frame timing as the current action.
		void swap_action(std::uint8_t next)
		{
			if (next < action_count())
			{
				m_action = next;
			}
		}

	private:
		// Where the entity is drawn RIGHT NOW, in fractional tiles, on the slide's linear clock. Used to seed
		// the next slide's origin so motion stays continuous across steps. Exact for every slide except a dash
		// mid-swing, which the renderer draws on an eased frame phase instead (camera.cpp); a step commanded
		// during a dash therefore seeds from slightly behind the drawn sprite rather than ahead of it.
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
		appearance m_appearance{};
		std::uint8_t m_direction = static_cast<std::uint8_t>(direction::south); // face the camera by default
		std::int16_t m_tile_x = 0;
		std::int16_t m_tile_y = 0;
		// origin of the current render slide, in FRACTIONAL tiles (== m_tile when at rest). Fractional so a
		// slide can start mid-tile, from wherever the previous one had got to on screen.
		double m_slide_from_x = 0.0;
		double m_slide_from_y = 0.0;
		std::uint8_t m_action = 0; // action index 0 is the rest/stand action for every kind
		// Three clocks. m_slide_elapsed/m_slide_duration are the render slide, which belongs to the STEP and
		// not to the action: it is restarted by start_move/slide_to/start_lunge only, so an action change
		// mid-step (a flinch) snaps the animation without snapping the position. m_action_elapsed is the
		// action's own clock, driving one-shot completion. m_anim_elapsed is the animation phase: it runs
		// CONTINUOUSLY within an action and resets only on a real action CHANGE to a one-shot (mirroring the
		// 1999 client's global frame counter), so a looping walk/run cycle flows unbroken across tile seams
		// instead of being re-snapped to frame 0 every step (which read as a per-tile hitch on run).
		double m_slide_elapsed = 0.0;
		double m_slide_duration = 0.0; // 0 = no slide in flight (drawn on the logical tile)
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
	};

} // namespace hb::shared::game
