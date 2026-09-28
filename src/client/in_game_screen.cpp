#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING

#include "asset_ids.h"
#include "content_cache.h"
#include "graphics_settings.h"
#include "entity_renderer.h"
#include "font_cache.h" // the glyph-atlas size cache: post-scaled text takes its atlas from here
#include "game_settings.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "renderer.h"
#include "screen_manager.h"
#include "bigmap_dialog.h"
#include "character_select_screen.h"
#include "character_sheet_dialog.h"
#include "drop_confirm_dialog.h"
#include "quantity_dialog.h"
#include "entering_dialog.h"
#include "fireflies.h"
#include "item_catalog.h"
#include "light_emitters.h" // object-mounted lights (lamp posts, wall torches) from light_emitters.json
#include "minimap_dialog.h"
#include "object_display_ids.h" // no symbol used here - included so its cell static_asserts are BUILT
#include "object_tree_table.h"
#include "portrait.h"
#include "resurrect_offer_dialog.h"
#include "revive_dialog.h"
#include "settings_dialog.h"
#include "shop_dialog.h"
#include "spell_book_dialog.h"
#include "sound_manager.h" // the positional-audio listener rides the camera center
#include "sprite.h"
#include "stat_allocate_dialog.h"
#include "tile_sheet_set.h"
#include "ui_colors.h"  // element_color - the palette a spell's damage number is tinted from
#include "ui_effects.h" // make_glow (the shared radial falloff every soft light draws with)

#include "shared/game/creature.h"
#include "shared/game/day_cycle.h" // the day-night clock contract the server paces its pushes against
#include "shared/game/dialogue.h"
#include "shared/game/entity_registry.h"
#include "shared/game/item.h"
#include "shared/game/object_registry.h"
#include "shared/game/relationship.h"
#include "shared/game/shop.h" // the shared economy rules (the gold item id + the repair-cost formula)
#include "shared/game/spell_magnitude.h" // the tooltip's ranges, by the formula the server's roll uses
#include "shared/game/tile_registry.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#ifdef DEF_CLAUDE_TESTING
#include <nlohmann/json.hpp>
#endif

#include <memory>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <iterator> // make_move_iterator: composing the agent widget report out of two ordered halves
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hb::client
{
	namespace
	{

		namespace game = hb::shared::game;

		// 640x480 view. The world is black where no ground is drawn (map edge); the connecting/failed
		// status screens use a plain dusk fill instead.
		constexpr color world_void_color{0, 0, 0, 255};
		constexpr color background_color{40, 44, 54, 255};
		constexpr color title_color{236, 232, 220, 255};
		constexpr color label_color{214, 214, 222, 255};
		constexpr color label_shadow{10, 10, 14, 255};

		// creature name labels + floating damage numbers (combat feedback overlay)
		constexpr color creature_name_color{226, 226, 210, 255};
		constexpr color creature_name_shadow{0, 0, 0, 240}; // near-opaque black so the label reads over any background
		constexpr int creature_name_gap_pixels = 12; // gap from the feet down to the nameplate (drawn below the entity)
		// nameplate faction-line colour by relationship, 1:1 with the original's DrawObjectName (_iGetFOE -> sRGB):
		// foe = red (255,0,0), neutral = blue (50,50,255), friend = green (30,200,30). The colour goes on the
		// FACTION line; the name line above it is plain white.
		constexpr color name_color_enemy{255, 0, 0, 255};
		constexpr color name_color_friendly{30, 200, 30, 255};
		// the original's neutral FOE colour was (50,50,255) - a low-luminance blue that is hard to read on dark or
		// blue ground. Brightened toward azure (more green channel = higher luminance) so it stays clearly "blue"
		// but reads against any background; paired with the near-opaque shadow above.
		constexpr color name_color_neutral{96, 156, 255, 255};
		// the ALLEGIANCE-WITHHELD colour, used for the "(Unknown)" line a viewer under Confusion or Illusion
		// gets instead of a faction (world.db 0106 `disguises_factions`). Verbatim from the original's own
		// (150,150,150) at working/reference/original/Client/Game.cpp:29127 - unlike the neutral blue above it needs no
		// brightening, because a mid grey already carries against both dark ground and daylight, and reading
		// clearly as NEITHER of the three relationship colours is the entire point of it.
		constexpr color name_color_unknown{150, 150, 150, 255};
		// the NAME line (line 1): white, or red when the entity is a flagged criminal player (the original keeps the
		// name white and shows the "Criminal" status on the faction line; we additionally redden the name itself).
		constexpr color name_line_color{255, 255, 255, 255};
		constexpr color name_line_criminal{255, 0, 0, 255};
		constexpr int nameplate_line_gap_pixels = 1;             // vertical gap between the name and faction lines

		// cursor sprite frames (ui_widgets::cursor) by intent, per .claude/design/combat_design.md section 7. The art is
		// the original interface cursor sheet (frames 0-12); these are the meaningful ones for combat.
		constexpr int cursor_frame_default = 0;     // plain pointer
		constexpr int cursor_frame_grab_1 = 1;      // grab hand, animation frame A (over a ground item)
		constexpr int cursor_frame_grab_2 = 2;      // grab hand, animation frame B
		constexpr int cursor_frame_sword = 3;       // attack an attackable target
		constexpr int cursor_frame_friendly = 4;    // a friendly ally (no attack)
		constexpr int cursor_frame_cast = 5;        // an armed spell-book effect (a click casts, not moves)

		// --- the world clock, RUN LOCALLY and corrected by the server -----------------------------------
		// The world time t is a POINT ON A CIRCLE: it wraps at midnight, so a plain subtraction of two times
		// is wrong across the wrap (0.01 and 0.99 are 0.02 apart, not 0.98). Half a cycle is the farthest two
		// times can ever be, which is what the fold in clock_shortest_delta below is measured against.
		constexpr double clock_full_cycle = 1.0;
		constexpr double clock_half_cycle = clock_full_cycle / 2.0;
		// How many phase segments one frame's advance may walk. An ordinary step crosses at most one boundary,
		// which takes two segments (finish this phase, start the next), so this only bites when step_seconds
		// arrives huge - a stall, a loading hitch, a debugger break. There the walk simply stops early and the
		// clock is left short; the next push corrects it, which is exactly what a push is for. Grinding
		// through phase after phase to "catch up" would burn frames replaying a day nobody watched.
		constexpr int clock_phase_walk_limit = 2;
		// HOW FAR OFF THE SERVER COUNTS AS A RESYNC RATHER THAN DRIFT, in REAL seconds of world time - NOT in
		// t. t is the wrong unit: the same 0.01 of t is a third of a second on a ten-second day and half a
		// minute on a ten-minute one, so a fixed t threshold would snap constantly on the first and never on
		// the second. In real seconds the number means the same thing at every configured cycle length.
		// One push interval. Below it lies everything ordinary timing can explain - frame jitter, network
		// latency, the 1/65535 quantization of t on the wire - and all of that eases in invisibly. At or above
		// it the server's clock has genuinely MOVED: a warp onto a time-pinned map and back, a server restart,
		// a checkpoint reload. That is not drift to be caught up with smoothly, it is a different hour.
		constexpr double clock_resync_seconds = 2.0;
		// How long an eased correction takes to hand over. Deliberately shorter than the push cadence, so each
		// correction has fully landed before the next push arrives and two of them can never queue up or pull
		// against each other; long enough that even the largest eased delta is spread across tens of frames
		// instead of landing as the single visible step this whole mechanism exists to remove.
		constexpr double clock_correction_seconds = 0.5;

		// The SIGNED SHORTEST distance from one world time to another around the circle, in t: positive when
		// the target is ahead (later in the day), negative when it is behind. This is the only correct way to
		// compare two world times - the naive difference reads a step across midnight as almost a whole day
		// backwards, which would turn every midnight into a full-speed rewind of the sky.
		[[nodiscard]] constexpr double clock_shortest_delta(double from, double to)
		{
			double delta = to - from;
			if (delta > clock_half_cycle)
			{
				delta -= clock_full_cycle;
			}
			else if (delta < -clock_half_cycle)
			{
				delta += clock_full_cycle;
			}
			return delta;
		}

		// Folds a world time back into [0, 1). Both directions on purpose: the local advance only ever runs
		// forward, but a correction is signed and can carry t back through midnight.
		[[nodiscard]] constexpr double clock_wrapped(double time01)
		{
			if (time01 >= clock_full_cycle)
			{
				return time01 - clock_full_cycle;
			}
			if (time01 < 0.0)
			{
				return time01 + clock_full_cycle;
			}
			return time01;
		}

		// what a running step kicks up, played straight through the effect player (no spell involved): dust on
		// dry ground, a water splash once it is raining. Offset this far to alternating sides so successive
		// puffs read as left/right footfalls. The wet threshold sits below the drizzle anchor (0.3) so any
		// visible rain counts; weather01 is already shelter-zeroed, so indoor/underground maps stay dry.
		constexpr std::string_view run_dust_effect = "footprint_dry";
		constexpr std::string_view run_splash_effect = "footprint_rain";
		constexpr double run_dust_foot_offset = 4.0;
		constexpr double run_wet_ground_threshold = 0.15;

		// where a cast spawns on the caster: a nominal humanoid body height and the fraction up it a spell
		// launches from (the missile starts ~this far up the body, then descends to the target tile). Nominal for
		// now (the player); a per-caster height can replace it once creatures cast.
		constexpr int caster_body_height = 80;
		constexpr double cast_launch_fraction = 0.75;

		// --- the spell wind-up -------------------------------------------------------------------------------
		// THE CLIENT HOLDS NO WIND-UP LENGTH AT ALL, and that is the point. `spell_charge_seconds = 1.28` used
		// to live here - the 1999 client's own figure (16 magic frames at an effective 80ms, MapData.cpp:36-37
		// plus the sprite-omit toggle at :1830-1836) - and it was the last client constant that was still the
		// source of truth for a gameplay number (.claude/design/plans/spells.md sect. 2). It is gone with the local
		// prediction that used it: a cast's wind-up is the SERVER'S, arriving as spell_cast_begin's cast_ms,
		// which is the number a haste effect will vary per cast. The 1999 default now lives in world.db
		// spells.cast_ms, where it is data.
		// ms -> seconds. Every spell number on the wire is milliseconds (cast_ms, offset_ms, remaining_ms) and
		// every clock in this screen is seconds, so the conversion has one name rather than a literal per site.
		constexpr double milliseconds_per_second = 1000.0;
		// Which of the seven primary stats INT is (str, vit, dex, INT, mag, spi, agi) - the book's cast gate
		// reads it, and an index into a 7-array is exactly the kind of literal that goes wrong silently.
		constexpr std::size_t stat_intelligence_index = 3;
		// And which one SPI is, in the same seven-stat order. The book's second cast gate reads it, for the same
		// reason the first one does: the server refuses a spirit-gated spell it never told the book about.
		constexpr std::size_t stat_spirit_index = 5;
		// How long a resolved cast is remembered for the sake of anchoring its hits onto its own beats. Beats
		// carry a u16 offset_ms, so a schedule cannot outrun this; the memory exists only to map a hit back
		// onto the beat that struck its target and is retired as soon as no hit can still refer to it.
		constexpr double spell_cast_memory_seconds = 70.0;
		// Played at the caster's feet for the whole charge, paced to fill it whatever the art was authored at.
		//
		// ITS HEIGHT IS AUTHORED ON THE SHEET, not here. The rune read as sitting a tile behind the caster
		// rather than under them (user, 2026-09-08), and the comparison that settles a placement question like
		// this is the 1999 art: `energy_ball_8` is effect5.pak sprite 7, and our frame table carried its
		// seventeen pivots VERBATIM - same rects, same pvx, same pvy - so the height was faithful and the drop
		// is a deliberate change rather than a correction. (There is nothing else to match on the 1999 side:
		// that sprite's only draw site is effect case 57, which the 1999 server never dispatches - every
		// DEF_COMMONTYPE_MAGIC effect it sends is magic_number + 100 - so the original never drew a rune circle
		// under a casting player at all.) Every frame's pivotY moved down 10 px in effects.hba, which keeps the
		// authored per-frame track (it compensates the sheet's 35 -> 60 px growth) and only lowers it.
		constexpr std::string_view spell_charge_effect = "energy_ball_8";
#ifdef DEF_CLAUDE_TESTING
		// The CLOSED set of reasons a world click is dropped by a cast in flight, as they appear in
		// client.warnings / cast_click_ignored. Every swallow shares one event type - the reason is what tells
		// them apart, so it is a named token rather than a literal at the call site (the same shape
		// sound_manager's refusal reasons take).
		//
		// NOTE that arming no longer swallows the aim click: the two-step cast expects the target click to land
		// DURING the wind-up, so `charging` is now the rare desync case rather than the ordinary one it was when
		// a single click had to both start and fire the cast.
		//
		// `cancel_too_early` WAS the third member and was RETIRED 2026-09-06 with spells.md 4.35 point 4: a
		// released-but-unresolved cast is cancellable, so a right click is never too early and there is nothing
		// left for that reason to name. The right button now sends spell_cancel_request instead of recording a
		// swallow, which is also what un-wedges the `aim_sent` dead end below - an aim that never resolved used
		// to swallow every click for the rest of the session with no way out but Escape.
		constexpr std::string_view cast_ignored_aim_sent = "aim_sent";          // left click: an aim is already on the wire
		constexpr std::string_view cast_ignored_charging = "charging";           // left click: rooted with nothing armed
#endif
		constexpr int cursor_frame_actionable = 6;  // an interactable keeper (shop/quest)
		constexpr int cursor_frame_hourglass = 8;   // input blocked (warps/transitions)
		// the grab hand flips between its two frames every this many seconds while hovering a ground item
		constexpr double grab_anim_frame_interval = 0.2;

		// anti-spam: a ground-item pickup may only be attempted this often (the original's ~200ms pickup tail)
		constexpr double pickup_cooldown_seconds = 0.2;
		// a non-owner sees a ground item faded to this alpha during the owner-protection window (255 = full)
		constexpr std::uint8_t ground_item_unowned_alpha = 110;
		// how long an action-rejection notice (full tile, full bag, ...) stays on screen, in seconds
		constexpr double ground_notice_seconds = 2.5;
		// HOW LONG THE SCAN READOUT HOLDS. Longer than a rejection notice on purpose: a refusal is one clause and
		// is done the moment it is understood, where the scan is a name and four numbers the player spent mana to
		// obtain. Still transient, because the reading is a SNAPSHOT - nothing updates it, so a line that stayed
		// would go on asserting a hit-point total that stopped being true.
		constexpr double spell_scan_notice_seconds = 6.0;
		// the notice baseline y in the 480-tall UI view (upper-middle, clear of the bottom HUD)
		constexpr float ground_notice_y = 158.0f;
		// Alt-revealed ground-item name labels: how far above the tile centre the label sits, and its colour.
		constexpr int ground_label_gap_pixels = 24;
		constexpr color ground_label_color{232, 226, 208, 255};
#ifdef DEF_CLAUDE_TESTING
		// Debug object-id overlay: the label/probe plate style (a dark plate under a bright value stays
		// readable over any ground art), the middle-click target's outline, and the cursor probe's offset
		// from the mouse tip.
		constexpr color object_id_plate_color{8, 8, 8, 200};
		constexpr color object_id_text_color{255, 232, 128, 255};
		constexpr color object_target_outline_color{140, 235, 255, 255};
		constexpr int object_id_label_padding = 2;
		// the probe readout sits BELOW the cursor sprite (which draws over everything in a final overlay
		// pass): a nudge right of the cursor's left edge, and a gap beneath the sprite's scaled bottom
		constexpr int object_probe_gap_x = 2;
		constexpr int object_probe_gap_y = 6;

		// The dev text read-outs share ONE left-hand column: the perf block's lines first, then the light
		// block directly beneath them. Both step by the same line height off the same origin, so the light
		// block's start is DERIVED from where the perf block ends rather than being a copied number that has
		// to be re-checked by hand every time a perf line is added or dropped - which is what the old
		// "below the perf overlay's three lines (24/40/56)" note was standing in for. The user-facing FPS
		// counter sits above at (8, 8) and keeps its own anchor: it is not dev-gated, so it cannot read these.
		constexpr int readout_x = 8;            // the column's left edge, shared by both blocks
		constexpr int readout_line_height = 16; // one text line's step down the column
		constexpr int perf_readout_y = 24;      // the perf block's first line, one step under the FPS counter
		constexpr int perf_readout_lines = 3;   // draw cost / tile count / output size + view
		constexpr int light_readout_y = perf_readout_y + readout_line_height * perf_readout_lines;
#endif
		// a tile with more than one item appends this hint to the top item's name (Diablo-style "...more here")
		constexpr std::string_view ground_label_stack_ellipsis = "...";
		// the player's self-click box (view-space px, around the foot): clicking here is "click your own character"
		// (a pickup), not a move. Generous (you are clicking yourself); a precise player hitmask is a later refinement.
		constexpr int self_pick_half_width = 18;  // half the box width (~one tile)
		constexpr int self_pick_height_up = 52;   // up from the foot, covering the body + head
		constexpr int self_pick_height_down = 10; // a little below the foot

		// how fast a vital bar's fill eases toward its true value (exponential approach per second): higher = snappier
		constexpr double vital_fill_ease_rate = 9.0;
		// An exponential approach converges ASYMPTOTICALLY and, in double precision, sticks one ulp short of its
		// target: once (target - fill) falls below the gap between doubles, adding it changes nothing and the fill
		// compares 0.9999999999999997 forever, never equal. Snap when the remainder is far below a pixel of even
		// the longest bar, so a bar that has reached its value holds that value exactly.
		// This matters at BOTH ends, and the reasons are opposite. The fills round UP (see the draws below) so a
		// single point of health always shows at least one pixel rather than reading as empty - but a bar easing
		// DOWN to zero would likewise stick just above it, and rounding up would then leave a phantom sliver lit
		// on an empty bar forever. Snapping is what lets zero actually be zero, so the round-up is safe.
		constexpr double vital_fill_snap_epsilon = 1e-6;

		// Flatten a sim entity into the relationship identity (faction + invulnerable from the base; the
		// player-only engagement/criminal when is_player). The caller knows whether the entity is a player
		// (the local m_player, or a streamed remote with is_creature == false).
		[[nodiscard]] game::combatant_identity identity_of(const game::entity& subject, bool is_player)
		{
			// one place to flatten an entity for relationship() - delegate to the shared builders so the client and
			// server always agree on what a player/creature identity contains.
			return is_player ? game::identity_of_player(static_cast<const game::player&>(subject))
			                 : game::identity_of_creature(subject);
		}

		// The faction-line text under a nameplate, mirroring the original DrawObjectName labels: a flagged criminal
		// reads "Criminal" / "Aresden Criminal" / "Elvine Criminal"; otherwise the side - "Traveler", "Aresden
		// Combatant"/"Aresden Civilian" (combatant = soldier, civilian = the original's "Hunter"), the Elvine pair,
		// or "Neutral"/"Enemy" for creatures. All strings are localized (stage/client/data/lang.json), never literals.
		[[nodiscard]] std::string faction_label(game::faction team, bool is_player, game::engagement eng,
		                                        bool is_criminal)
		{
			if (is_player && is_criminal)
			{
				switch (team)
				{
				case game::faction::aresden: return std::string(lang::get("world.faction.aresden_criminal"));
				case game::faction::elvine: return std::string(lang::get("world.faction.elvine_criminal"));
				default: return std::string(lang::get("world.faction.criminal"));
				}
			}
			// a faction-aligned CREATURE is a town guard - always a combatant; a faction PLAYER reads their own
			// engagement (civilian / combatant).
			const bool combatant = is_player ? (eng == game::engagement::combatant) : true;
			switch (team)
			{
			case game::faction::traveler: return std::string(lang::get("world.faction.traveler"));
			case game::faction::neutral: return std::string(lang::get("world.faction.neutral"));
			case game::faction::enemy: return std::string(lang::get("world.faction.enemy"));
			case game::faction::aresden:
				return std::string(lang::get(combatant ? "world.faction.aresden_combatant"
				                                       : "world.faction.aresden_civilian"));
			case game::faction::elvine:
				return std::string(lang::get(combatant ? "world.faction.elvine_combatant"
				                                       : "world.faction.elvine_civilian"));
			default: return std::string(lang::get("world.faction.neutral"));
			}
		}

		// the streamed worn list -> the panel_item cache draw_player_equipment consumes (only display_id + slot are
		// needed to pick + place each on-character model). Used for both first sighting and a live equipment update.
		[[nodiscard]] std::vector<panel_item> worn_to_panel_items(const std::vector<hb::shared::net::worn_item>& worn)
		{
			std::vector<panel_item> items;
			items.reserve(worn.size());
			for (const hb::shared::net::worn_item& piece : worn)
			{
				panel_item entry;
				entry.display_id = piece.display_id;
				entry.equip_position = piece.equip_position;
				entry.location = static_cast<int>(game::item_location::equipped);
				items.push_back(entry);
			}
			return items;
		}

		// The items-cache definition -> the panel_item fields every window reads off it (tooltip stats, icon, price).
		// The inventory stream and the shop ware builder both fill an entry from the same row and were writing the
		// same sixteen assignments out by hand, so a field added to item_cache_row could reach one window and not the
		// other. DURABILITY is deliberately NOT here: it is per-INSTANCE for an owned item (off the wire) and
		// full-of-max for a shop ware, so each caller sets it itself.
		void apply_item_definition(panel_item& entry, const hb::shared::net::item_cache_row& def)
		{
			entry.display_id = static_cast<int>(def.display_id);
			entry.item_type = static_cast<int>(def.item_type);
			entry.item_sub_type = static_cast<int>(def.item_sub_type);
			entry.material_type = static_cast<int>(def.material_type);
			entry.equip_position = static_cast<int>(def.equip_position);
			entry.effect_id = static_cast<int>(def.effect_id);
			entry.effect_type = static_cast<int>(def.effect_type);
			entry.effect_value1 = def.effect_value1;
			entry.effect_value2 = def.effect_value2;
			entry.damage_min = static_cast<int>(def.damage_min);
			entry.damage_max = static_cast<int>(def.damage_max);
			entry.defense = static_cast<int>(def.defense);
			entry.sex_restriction = static_cast<int>(def.sex_restriction);
			entry.sell_price = def.sell_price;
			entry.effect_name = def.effect_name;
			entry.name = def.item_name; // the raw internal name doubles as the loc key (localized at render)
		}

		// damage numbers: the original's distinct YELLOW, converted 1:1 from its source. The original authored
		// colour-table entry [13] as RGB(85,85,8) "Yellow", packed to RGB565 (components R5=10, G6=21, B5=1),
		// then drew the damage text at x2 brightness in 565-space (its colour "hack") -> components (20,42,2) ->
		// bit-replicated back to RGBA8888 = (165,170,16). It was also slightly alpha-blended (peak alpha < full).
		constexpr color damage_number_color{165, 170, 16, 255};
		constexpr color heal_number_color{86, 222, 96, 255};   // green "+N" for an HP gain (regen / potion), same style
		// THE ONE INK EVERY RESIST AND IMMUNITY WORD DRAWS IN, whatever the spell's element (.claude/design/plans/spells.md
		// 4.75, user: "Keep resisted and immune neutral"). It is the melee figure's ochre - the ink those words drew in
		// for every elementless spell before 4.73b made Magic a real element and turned them violet on all 38 Magic
		// spells. An element ink says what HURT you; "Resisted" and "Immune" report that nothing did.
		constexpr color spell_word_color = damage_number_color;
		constexpr int damage_number_base_alpha = 224;          // peak alpha (slightly translucent, like the original)
		constexpr int damage_number_head_gap_pixels = 6;       // gap between the silhouette top (head) and the number
		constexpr int name_font_reduction_pixels = 3;          // shrink the name label by this many px (2-4 range)
		constexpr double damage_number_lifetime_seconds = 1.1;
		constexpr double damage_number_pop_seconds = 0.16;     // pop-in (scale overshoot) duration
		constexpr double damage_number_pop_start_scale = 0.35; // initial size at the start of the pop
		constexpr int damage_number_rise_pixels = 26;          // graceful slide distance over its life (logical px)
		constexpr double damage_number_fade_start = 0.55;      // fraction of life before it begins fading out
		constexpr int damage_number_prominent_threshold = 12;  // >= this uses the full/chosen font; below is small
		// Size multiplier for low (< threshold) damage numbers. It was briefly 0.7 x 1.25 = 0.875 to claw back
		// the 20% world_text_scale was taking at the default zoom; that is fixed at the boundary now
		// (graphics_settings.h), so it is back to the authored 0.7.
		constexpr double damage_number_low_scale = 0.7;
		// THE COLUMN. Several outcomes can land on ONE target in the SAME instant - Blizzard's corridor, area and
		// aimed-tile outcomes all resolve on the aim tile and tie on offset_ms - so there is no arrival-time spread
		// to lean on and the separation has to be applied AT SPAWN: a new number takes the lowest row that is not
		// occupied RIGHT NOW. It is fixed there for life, so no per-frame re-layout is needed (one would also slide
		// numbers against each other, which reads worse than the overlap it fixed).
		//
		// "Occupied right now" is the whole rule, and it is not the same as "alive". A readout RISES over its life,
		// so a fraction of a second after it appears it has physically vacated the row it spawned on and the next
		// blow belongs there again. Stacking against every LIVE number instead made the column creep upward under
		// sustained attack - each hit cleared the top of a number that was no longer there - and it only reset
		// during a gap long enough for the whole stack to expire (user, 2026-09-06: "the offset of the damage
		// numbers keeps increasing with consecutive attacks instead of resetting"). Testing where the numbers ARE
		// separates the two cases that must behave differently: outcomes that TIE all sit at rise 0 and still spill
		// upward into a legible column, while consecutive blows a second apart each start at the head again.
		// The clearance a readout is placed with when it does have to go above another. It is not added to the
		// occupancy TEST: a prominent readout is nearly as tall as the whole rise distance, so inflating the test
		// by a gap would keep its row "busy" for almost its entire life and bring the creeping column straight
		// back. The rest of the step is the number's OWN measured line height, because a column can mix a
		// prominent figure with a low one and a single assumed pitch would either overlap or leave a gap.
		constexpr int damage_number_stack_gap_pixels = 3;
		// The column's depth cap, in rows of the tallest (prominent) readout. Past it the offset stops growing and
		// the deepest numbers share the top of the column: a column that runs off the top of the view (or over the
		// HUD) is a worse fault than the overlap, and 5+ simultaneous figures on one target are past reading
		// anyway. Nothing is dropped - every number still draws, and nothing is evicted early.
		constexpr int damage_number_stack_max_rows = 4;
		// THE SIDE COLUMNS. A spell's impact tile pays the full roll and the tiles around it pay
		// spell_outcomes.splash_damage_pct of the same roll, and a player who cannot tell the two apart cannot see
		// the mechanic at all (user, 2026-09-07: "when we deal splash damage, we should indicate them on the
		// left/right of the damage column above the entities head", "Smaller font"). Position carries most of it -
		// a splash figure leaves the centre column entirely - and the size is the confirmation.
		//
		// THE SIZE IS MEASURED, not picked. The two sizes this system already ships are the prominent readout
		// (font_damage, line height 20) and the low one (font_regular's 14 x damage_number_low_scale = 9.8). The
		// geometric midpoint of the pair is sqrt(20 x 9.8) = 14.0 exactly, and 20 x 0.7 lands on it: a splash
		// figure is then 30% shorter than the direct figure beside it and still 43% taller than the smallest
		// figure the game already draws. It is the same NUMBER as damage_number_low_scale and deliberately not the
		// same constant - one answers "how much quieter is a small hit", the other "how much quieter is a splash
		// hit", and they must be free to move apart.
		constexpr double damage_number_splash_scale = 0.7;
		// The horizontal clearance between the centre column and a side column, the twin of the head gap so the
		// air around the whole cluster reads the same on both axes. It is a FLOOR on the separation and not the
		// whole of it - the side offset also carries half of each figure's own width, so a long splash number
		// moves further out instead of growing back into the centre.
		constexpr int damage_number_splash_side_gap_pixels = 6;
		// The centre column's ASSUMED width, as the amount the reference figure is built from: three digits, the
		// common case at these damage numbers. The side columns are placed clear of THIS rather than of whatever
		// happens to be in the centre right now, so a splash figure sits at the same distance whether its direct
		// twin has already arrived, has expired, or was never sent at all. A four-digit figure encroaches about
		// half a digit into the clearance, which is what the clearance is there to absorb.
		constexpr int damage_number_centre_reference_amount = 100;
		constexpr int creature_hit_margin_pixels = 5;          // pixel-perfect hit margin (>= 5px, user spec)
		constexpr int depth_tile_stride = 4096;                // tile_y*stride + tile_x: a monotone draw-depth key

		// --- melee combat (client) ---
		// attack_request.attack_type wire values
		constexpr std::uint8_t attack_type_basic = 0;
		constexpr std::uint8_t attack_type_dash = 1;
		constexpr std::uint8_t attack_type_critical = 2;
		// attack_request.stance wire values
		constexpr std::uint8_t stance_peace = 0;
		constexpr std::uint8_t stance_combat = 1;
		constexpr int hand_reach_tiles = 1;     // a bare-hand basic swing reaches one tile (Chebyshev); always 1
		constexpr int dash_distance_tiles = 2;  // a dash is a lunge from EXACTLY two tiles (the critical's reach is
		                                        // server-authoritative: m_crit_attack_range from the world-enter)
		// dash impact hold: the dash swing dwells on its down-strike frame (frame 5 = 0-based index 4) for this
		// many EXTRA frame-periods (1 = double its time), so the lunge lands with a beat of impact before recovering.
		// Dash path only - a normal swing has no extra hold.
		constexpr std::uint8_t dash_strike_frame = 4;
		constexpr std::uint8_t dash_strike_hold_extra = 1;
		// dash afterimage trail: how often a pose is captured while lunging, the most ghosts kept (the streak
		// length), the peak additive intensity, and how fast the trail COLLAPSES (drops its oldest sample). The
		// trail is BRIGHTEST at the launch end (the oldest/first ghost) and lightest toward the player (the rank
		// gradient, down to ghost_min_alpha_fraction); on reaching the down-strike it collapses fast into the
		// player (before the recovery frames) so the dash reads definitively.
		constexpr double ghost_capture_interval_seconds = 0.022;
		constexpr double ghost_capture_min_move_pixels = 2.0; // skip a capture if the player has not moved (the hold)
		constexpr std::size_t ghost_max_samples = 10;
		constexpr int ghost_base_alpha = 150;
		constexpr double ghost_min_alpha_fraction = 0.15; // the player-end ghost's share of the (launch-end) peak
		constexpr double ghost_collapse_interval_seconds = 0.01;
		// the damage number lands at this fraction of the attacker's swing, so it reads as the blow connecting
		// (the strike is partway through the wind-up/recover arc) rather than popping at the swing's first frame
		constexpr double attack_impact_fraction = 0.45;
		// A SPELL HIT'S RECOIL SOUNDS land on 1999's damage-motion frames (MapData.cpp iObjectFrameCounter, the
		// DEF_OBJECTDAMAGE branch): the hand-attack thud on frame 4 and the victim's own voice on frame 5. That motion
		// drew its recoil art on frames 0-3 only (DrawObject_OnDamage tests cFrame < 4) and ran four frames past it
		// (m_sMaxFrame 3 + 4), so the thud lands as the recoil ends and the voice one frame later. Both are counted in
		// the target's own hit-action frames (restart_recoil_sounds).
		constexpr double recoil_thud_frame = 4.0;
		constexpr double recoil_voice_frame = 5.0;
		// corpse fade-out: once the server retires a slain creature (entity_vanished), its body fades over this
		// long instead of popping. The server holds the corpse for combat.corpse_linger_seconds before that.
		constexpr double corpse_fade_seconds = 0.5;

		// HOW MUCH OF A CORPSE IS LEFT, as an alpha: opaque until the server retires the body (fade_elapsed < 0), then
		// down to nothing over corpse_fade_seconds. ONE definition, because the body, its rings and its light all fade
		// on it and must never disagree about how far a dissolving corpse has gone (spells.md 4.79).
		[[nodiscard]] std::uint8_t corpse_alpha_of(double fade_elapsed)
		{
			if (fade_elapsed < 0.0)
			{
				return entity_opaque_alpha;
			}
			return static_cast<std::uint8_t>(std::lround(
				(1.0 - std::clamp(fade_elapsed / corpse_fade_seconds, 0.0, 1.0)) * entity_opaque_alpha));
		}

		// --- movement reconciliation (a rejected step) ---
		// How far a correction may be GLIDED rather than snapped, in tiles (Chebyshev, from where the player is
		// currently DRAWN to the authoritative tile). Under this it is a rubber-band worth smoothing; at or past
		// it the gap is a warp or a real desync and set_tile's teleport is the honest answer - the same line
		// entity::begin_slide already draws for remote entities at slide_snap_distance_tiles.
		constexpr double move_correction_glide_max_tiles = 1.0;
		// How long that glide takes. About a step-time: snapped, a half-tile rubber-band reads as a bug; glided
		// over this it reads as a stumble.
		constexpr double move_correction_glide_seconds = 0.2;

		// easing for the damage-number pop (slight overshoot) and the graceful slide (decelerating)
		[[nodiscard]] double ease_out_back(double t)
		{
			constexpr double c1 = 1.70158;
			constexpr double c3 = c1 + 1.0;
			const double u = t - 1.0;
			return 1.0 + c3 * u * u * u + c1 * u * u;
		}
		[[nodiscard]] double ease_out_cubic(double t)
		{
			const double u = 1.0 - t;
			return 1.0 - u * u * u;
		}
		// How far a damage readout has RISEN from the row it spawned on, at `age`, in pre-world-scale logical
		// px. ONE definition, shared by the draw pass and the column's slot search - the search asks "where is
		// that number right now", and a second copy of this curve could answer differently from the one that
		// draws it and hand a new readout a row that is still occupied.
		[[nodiscard]] double damage_number_rise_at(double age)
		{
			if (age <= damage_number_pop_seconds)
			{
				return 0.0; // it is still popping in: it has not started to climb
			}
			const double r = std::clamp((age - damage_number_pop_seconds)
			                                / (damage_number_lifetime_seconds - damage_number_pop_seconds),
			                            0.0, 1.0);
			return ease_out_cubic(r) * damage_number_rise_pixels;
		}

		// WHAT A FLOATING FIGURE SAYS. One definition, because two passes build it: the draw shows it, and the
		// side columns MEASURE a reference figure to decide how far out to sit. A suffix that lived in only one of
		// them would drift out of the other and the side offsets would silently stop clearing the centre.
		//
		// (This is combat notation from the 1999 client, not UI prose - it is not a lang.json string, for the same
		// reason a minus sign is not.)
		[[nodiscard]] std::string damage_readout_text(int amount, bool is_heal)
		{
			return is_heal ? "+" + std::to_string(amount) : "-" + std::to_string(amount) + "pts";
		}

		constexpr int view_width = 640;
		constexpr int view_height = 480;
		// teleport fade transition: fade to black, switch maps at full black, fade back in (0.20s total,
		// tuned down from 0.50 so teleports feel snappier - the map swap happens at full black either way)
		constexpr double warp_fade_out_seconds = 0.10;
		constexpr double warp_fade_in_seconds = 0.10;
		// foot anchor at the view center (the player owns the middle of the screen, as in game);
		// the sprite's pivots place the body upward from this point
		constexpr int character_anchor_x = 320;
		constexpr int character_anchor_y = 248;
		constexpr int title_y = 24;
		constexpr int location_y = 46;

		// The in-game HUD bar (ui_widgets::hud), flush across the bottom of the view. The archive is baked at
		// ui_widgets::bake_density, so a frame's on-screen size is atlas/2; the bar's own frame is 1276x160 atlas
		// = 638x80 logical, which is what hud_width/hud_height carry.
		//
		// WHAT THE "measured, never nudged" GUARANTEE COVERS: the bar's own box and every GROOVE-SEATED piece -
		// the portrait, the HP/MP/stamina/hunger/exp fills, the level medallion and the portrait disc. Those are
		// MEASURED from the shipped art (`sprites/ui_widgets/01` in general.hba, proven byte-identical to its
		// authored source) and placed by the centring rule below; each carries its derivation on its own line, and
		// the two that are by eye instead say so and name the art fix that would let them be re-derived. If one of
		// those drifts from the art it is a bug in this block, not a candidate for another nudge: an earlier
		// generation of these constants was measured off a separate source composite and scaled by hand, and the
		// two derivations disagreeing by a pixel is what produced years of "seat it 1px left" comments.
		//
		// It does NOT cover the placements that carry no derivation on their line - hud_stance_x/y/size,
		// hud_grid_x/y and hud_status_x. Those are positions of unrecorded origin: check them against the art
		// before trusting them, and write the derivation down once you have.
		constexpr int hud_width = 638;
		constexpr int hud_height = 80;
		constexpr int hud_x = 1; // the frame's own atlas x/2 - the bar art is inset 1px in its sheet
		constexpr int hud_y = view_height - hud_height; // 400: flush; the art's bottom rows ARE its edge, nothing clips
		// A FILL SITS CENTRED IN ITS GROOVE (user rule): position = groove_start + (groove_extent - fill_extent)/2,
		// on BOTH axes, using the fill frame's own logical size - never a measured pixel run. The HP, MP, stamina
		// and hunger grooves live inside hud_portrait_frame (NOT the background), so they take a second rounding
		// through that frame's placement; only the exp groove is in the background texture. Sizes below equal
		// their frame's logical size exactly, so they are derived, not chosen.
		constexpr int hud_portrait_x = 29;
		constexpr int hud_portrait_y = 12; // the plank's centre line (hud-local y 42.25) less half the frame height
		constexpr int hud_hp_x = 93; // centred: groove x91.638 span 145.821, fill 143
		constexpr int hud_hp_y = 25;  // centred exactly: groove y23.5 span 18, fill 15
		constexpr int hud_mp_y = 48;  // centred at 48.5; 48 is the ONLY value that never crosses the groove wall
		constexpr int hud_bar_h_w = 143; // = the HP/MP fill frame's logical width
		constexpr int hud_bar_h_h = 15;  // = the HP/MP fill frame's logical height
		// These two are the exception to the centring rule above, and deliberately so. Their slots in
		// hud_portrait_frame are only 5.512 logical wide against a 4px fill - 0.756 per side, where surviving the
		// action-bar scale range needs 1.5 - so centring (241 / 249) is not decisive and no value is robust at
		// every scale. Placed by eye at the shipping scale instead; the real fix is margin in the ART (widen the
		// two slots to >= 14 atlas wide), after which these should be re-derived from the rule.
		constexpr int hud_stamina_x = 242;
		constexpr int hud_hunger_x = 250;
		constexpr int hud_bar_v_y = 22;  // centred exactly: groove y21.5 span 44, fill 43
		constexpr int hud_bar_v_w = 4;   // = the stamina/hunger fill frame's logical width
		constexpr int hud_bar_v_h = 43;  // = the stamina/hunger fill frame's logical height (the FULL 100% rect)
		constexpr int hud_stance_x = 472;
		constexpr int hud_stance_y = 19;
		constexpr int hud_stance_size = 45;
		constexpr int hud_grid_x = 520;
		constexpr int hud_grid_y = 22;
		constexpr int hud_grid_cols = 3; // the action grid; cell sizes/positions come from the sliced cell frames
		constexpr int hud_settings_cell = 5; // the bottom-right action cell opens the Settings window (user rule)
		constexpr int hud_inventory_cell = 1; // the (row 0, col 1) action cell toggles the inventory window
		constexpr int hud_character_cell = 0;  // the (row 0, col 0) action cell opens the Character window
		constexpr int hud_spellbook_cell = 2;  // the (row 0, col 2) action cell opens the spell-book (effect preview)
		constexpr int hud_grid_rows = 2;
		// The exp strip is the one groove carried by the BACKGROUND art (x19..619, y71..79 hud-local), so it takes
		// a single rounding rather than two. The fill frame is exactly as wide as the strip (600 = 600), so
		// centring is a no-op on x and there is ZERO clearance: the art must gain margin before this can be made
		// robust across the scale range (see the note below).
		constexpr int hud_exp_x = 19;
		constexpr int hud_exp_y = 71;
		constexpr int hud_exp_w = 600;      // = the exp fill frame's logical width
		constexpr int hud_exp_layer_dy = 1; // centres the 7px fill/gloss in the 8px strip interior
		constexpr int hud_status_x = 257;   // the decorative scrollwork inset over the wooden middle
		constexpr int hud_status_y = 18;    // the plank's centre line (42.25) less half the 49px frame
		// the round level-badge medallion, tracking the portrait ring's measured centre. Seating it dead on the
		// ring's 45-degree rim would be (69,53), which pushes it into the exp strip - deliberately not done.
		constexpr int hud_level_x = 68;
		constexpr int hud_level_y = 50;
		// the character head portrait fills the portrait ring. Centre and radius are fitted to the ring art's own
		// opening (measured 97x101 atlas), not guessed: a larger radius tucks the head under the ring's bevel.
		constexpr int hud_portrait_disc_cx = 60;
		constexpr int hud_portrait_disc_cy = 43;
		constexpr int hud_portrait_disc_r = 25;
		constexpr float hud_level_number_px = 11.0f; // the level digits centered on the medallion's dark face

		// HUD value-text shared across the HP/MP + exp read-outs (drawn additively as a soft highlight over the bar)
		constexpr float bar_number_px = 12.0f;                // HP/MP + exp value text height, in HUD-local pixels
		constexpr color bar_number_color{205, 220, 235, 255}; // a cool near-white glow under ADD blend
		constexpr int bar_number_right_margin = 4;            // gap from the HP/MP value to the bar's right end
		// the map-name band is the one non-additive HUD label: a flat draw under a 1px drop shadow
		constexpr color hud_number_shadow_color{0, 0, 0, 200};
		constexpr float hud_number_shadow_offset = 1.0f;
		// The atlas density a HUD number wants is its glyph fit times the LIVE action-bar scale - and that scale
		// is a slider the player DRAGS: 31 steps across the two number sizes is 62 distinct atlas keys against
		// font_cache's 16-entry lazy cap, so every step minted atlases and dragging back re-baked what the cap had
		// just evicted. A bake is milliseconds, so the drag hitched (steady state never did).
		//
		// These sizes cannot be pinned out of the problem: a pinned binding re-bakes only when its font_density
		// moves, and font_density models the screen and dialog scales - not the action bar's. So the ATLAS REQUEST
		// is snapped to this quantum of the bar scale while the DRAW stays exact: the numbers keep their true size
		// and position, and only the atlas they sample is up to half a quantum off its draw density. A quarter is
		// coarse enough to collapse the whole slider to seven densities per size (well inside the cap, so a drag
		// out and back re-bakes nothing after the first pass) and lands EXACTLY on the 100% default and on every
		// 25% step - the settings players actually stop at.
		constexpr float hud_number_atlas_scale_quantum = 0.25f;

		[[nodiscard]] rect hud_bar_rect()
		{
			return rect{hud_x, hud_y, hud_width, hud_height};
		}

		[[nodiscard]] rect hud_stance_rect()
		{
			return rect{hud_x + hud_stance_x, hud_y + hud_stance_y, hud_stance_size, hud_stance_size};
		}

		// the screen rect of action-grid cell `index` (0..5, row-major), sized + placed from its sliced cell frame.
		// A column's x advances by the WIDEST cell in that column (and a row's y by the TALLEST in that row), never
		// by the walked row's own art: the baked cells are NOT uniform - row 1's middle cell is 22px where the other
		// five are 21 - so accumulating along one row alone slid that row's later columns a pixel out of step with
		// the other's. Taking the extent per column keeps both rows on one grid whatever the per-cell art measures,
		// so this stays correct if the odd cell is ever re-baked back to 21.
		[[nodiscard]] rect hud_action_cell_rect(sprite& hud, int index)
		{
			const int col = index % hud_grid_cols;
			const int row = index / hud_grid_cols;
			int x = hud_x + hud_grid_x;
			for (int c = 0; c < col; ++c)
			{
				int widest = 0;
				for (int r = 0; r < hud_grid_rows; ++r)
				{
					const int cell_width = static_cast<int>(
						hud.get_frame(ui_widgets::hud_action_first + r * hud_grid_cols + c).logical_width());
					widest = std::max(widest, cell_width);
				}
				x += widest;
			}
			int y = hud_y + hud_grid_y;
			for (int r = 0; r < row; ++r)
			{
				int tallest = 0;
				for (int c = 0; c < hud_grid_cols; ++c)
				{
					const int cell_height = static_cast<int>(
						hud.get_frame(ui_widgets::hud_action_first + r * hud_grid_cols + c).logical_height());
					tallest = std::max(tallest, cell_height);
				}
				y += tallest;
			}
			const auto cell = hud.get_frame(ui_widgets::hud_action_first + index);
			return rect{x, y, static_cast<int>(cell.logical_width()), static_cast<int>(cell.logical_height())};
		}

		// the action-grid cell under (x, y) in screen coords, or -1 when none
		[[nodiscard]] int hud_action_cell_at(sprite& hud, int x, int y)
		{
			for (int i = 0; i < hud_grid_cols * hud_grid_rows; ++i)
			{
				if (hud_action_cell_rect(hud, i).contains(x, y))
				{
					return i;
				}
			}
			return -1;
		}

		// The HP/MP bar value text: the current value formatted per the player's chosen stat_value_format. Drawn
		// additively, right-aligned at the bar's far right (stationary - it shows the true value, not the eased fill).
		std::string format_stat_value(int current, int maximum, stat_value_format mode)
		{
			switch (mode)
			{
			case stat_value_format::current_max:
				return std::format("{} / {}", current, maximum);
			case stat_value_format::percentage:
				return std::format("{}%", maximum > 0 ? static_cast<int>(std::lround(100.0 * current / maximum)) : 0);
			case stat_value_format::numeric:
			default:
				return std::format("{}", current);
			}
		}

		// The exp-bar value text: the true progress formatted per the player's chosen exp_value_format, drawn
		// additively and CENTERED over the exp bar. "next" is the experience the next level requires and "current"
		// is the experience earned into the current level; at the level cap (next == 0) there is no next level, so
		// every format reads as the localized "Max".
		std::string format_exp_value(std::uint64_t current, std::uint64_t next, exp_value_format mode)
		{
			if (next == 0)
			{
				return std::string(lang::get("world.exp_max"));
			}
			switch (mode)
			{
			case exp_value_format::next_level:
				return std::format("{}", next);
			case exp_value_format::current_next:
				return std::format("{} / {}", current, next);
			case exp_value_format::percentage:
			default:
				return std::format("{}%", static_cast<int>(std::lround(100.0 * static_cast<double>(current) /
				                                                       static_cast<double>(next))));
			}
		}

		using hb::shared::game::tile_pixels; // the shared 32px tile cell size (tile_registry.h)
		// BASE radius (at zoom L=1), in tiles, of the ground drawn around the player. This is a RENDER margin:
		// 14 tiles reaches past every corner of the 640x480 view (the farthest is ~12.7 tiles away), so the
		// whole visible area is always covered and the drawn boundary stays off-screen - room for oversized
		// objects and smooth scrolling. (User directive: circular radial step outward, 14 tiles.) The live
		// radii (m_render_radius_tiles / m_object_render_radius_tiles) are this BASE times the zoom level L,
		// so the larger far-zoom view's corners stay covered.
		constexpr int base_render_radius_tiles = 14;

		// Objects are culled to 1.5x the tile render radius, NOT the tile radius. A large object (a tall tree
		// or building) whose anchor tile is past the ground edge can still overhang far into view, so it must
		// be drawn while its anchor is well outside the tile radius - otherwise it blips in as the player
		// nears it. 1.5x gives a generous overhang margin past the drawn ground.
		constexpr int base_object_render_radius_tiles = base_render_radius_tiles * 3 / 2; // 1.5x = 21 tiles

		// A map object anchors to its tile exactly as the original did. The original drew objects at
		// (ix-16, iy-16) where ix,iy is the tile reference = the tile CENTER (the same point the player foot
		// anchors to, entity_render_center -> tile*32 + 16). So in our coords the anchor is
		// tile_center - 16 = origin + tile*32 (the tile's top-left); the sprite's own per-frame pivot then
		// positions it. (My first cut wrongly subtracted another 16 and landed objects on the 4-tile corner.)
		constexpr int object_anchor_offset = 0;

		// The baked radial falloff's resolution. The player focus light's REACH is not here: it moved to
		// light_source.h as light_focus_radius, beside the tint it colours, when that light was promoted to an
		// emitter of its own.
		constexpr int night_glow_texture_size = 256;

		// THE GROUND LIGHT IS TWO TIERS, the way a real fixture's is (user, 2026-07-29, with a beam-angle /
		// field-angle diagram): a BEAM - the bright cone's footprint, small and bounded - sitting inside a FIELD,
		// the wide soft spill past it.
		//
		// One falloff cannot be both, and making it try is what read as flat. The AUTHORED radius is the field's:
		// the glass lamp post is 15 x 7.5 TILES, a 960 x 480 px ellipse, wider than the screen. Under the old cubic
		// only its inner quarter ever reached the eye and the rest was an invisible tail, so it passed for a pool
		// by accident. Hardening that single curve then spread the same light evenly across the whole 960 px - it
		// took the punch out of the middle without putting an edge on anything, which is exactly what "the
		// brightness is kind of gone away" describes. The beam is a FRACTION of the authored radius, and it is the
		// tier that has a boundary.
		// The two shares are independent MULTIPLIERS on the ground's intensity, not a partition of it - they are
		// free to sum past 1, and do. Tying them into a split meant every request to strengthen one silently
		// weakened the other, which is not what "make the glow bigger" asks for.
		constexpr double pool_beam_fraction = 0.43; // the beam's radius as a fraction of the authored field's
		constexpr double pool_beam_share = 0.72;    // the beam is the light you SEE - the bright bounded pool
		constexpr double pool_field_share = 0.473;  // the spill, across the whole authored radius
		constexpr double pool_field_power = 3.0;     // a long faint taper - the field should end in nothing much
		constexpr double pool_beam_power = 1.6;      // outside its plateau the beam falls firmly, and then stops

		// THE BEAM'S EDGE, DERIVED FROM THE INTENSITY (user: "it should be something we derive from the intensity
		// of the light"). What gives light a visible boundary is how much of it holds at FULL strength before any
		// falloff starts, so the PLATEAU is what intensity drives: a lamp burning hard lays a flat lit disc with a
		// rim around it, and one guttering has no plateau at all and simply fades from its centre - which is what
		// a dying flame does. Deriving it also tracks something a constant could not: intensity already moves where
		// the light crosses the last 8-bit step, so a fixed shape fights the ramp instead of riding it.
		constexpr double beam_plateau_max = 0.62;
		constexpr int beam_ladder_steps = 6; // quantised: a flame wobbles +/-10%, and a continuous plateau would
		                                     // mean re-baking a 256x256 texture every frame, per lamp. Six rungs
		                                     // put the step below what the flicker is already doing to brightness.

		[[nodiscard]] double beam_plateau_for_rung(int rung)
		{
			constexpr int last_rung = beam_ladder_steps - 1;
			return beam_plateau_max * rung / last_rung;
		}

		[[nodiscard]] int beam_rung_for(const light_emitter& emitter)
		{
			const double strength = std::clamp(static_cast<double>(emitter.intensity), 0.0, 1.0);
			return static_cast<int>(std::lround(strength * (beam_ladder_steps - 1)));
		}

		// WHICH RADIAL CURVE A CONE MASK CARRIES, as one small integer. A cone is an angular mask over a tier's own
		// falloff, and the two tiers do not share a falloff - so the choice has to reach the BAKE and the CACHE KEY
		// alike, and an integer is the only form that does both (a key built from the two doubles would have to
		// quantise them back into exactly this, i.e. the same number written twice).
		//
		// The beam's six rungs take buckets 0..beam_ladder_steps-1, each its own plateau at pool_beam_power. The
		// FIELD is not on that ladder at all - it is authored at no plateau, on pool_field_power - so it takes one
		// bucket of its own past the end rather than pretending to be rung 0, whose plateau is 0 but whose power is
		// the beam's. cone_glow_for is the single place that turns a bucket back into its two numbers.
		constexpr int cone_field_bucket = beam_ladder_steps;
		constexpr int cone_tier_buckets = beam_ladder_steps + 1;

		// How much of an emitter's intensity its ground POOL carries when the emitter also has a visible source.
		// The rest is spent by the core: a lamp's authored brightness was tuned against a pool PLUS a halo PLUS a
		// core, so putting all of it into the pool alone lights too wide AND leaves the lamp itself looking unlit.
		constexpr double lit_source_pool_share = 0.375;

		// THE VISIBLE SOURCE - a bloom drawn at the emitter's own height, on top of the COMPOSITED world. It has
		// to be on top: the light layer only multiplies, so it can never push the glass head past the brightness
		// its own art was painted at, and a lamp whose pool lights the street while its head stays dim reads as
		// glow from nowhere. This is the one pass that can over-expose.
		//
		// It is drawn as an OVERDRIVE - the total deliberately exceeds what one additive pass can carry, and the
		// surplus is spent as further passes. That is what produces the look a real flame has and a single pass
		// cannot: the falloff's bright middle takes every pass and saturates all three channels to WHITE, while
		// its skirt takes only the first and keeps the light's own tint. A tinted glow around a white-hot centre,
		// out of the falloff itself, with nothing hand-authored.
		// The radius is deliberately SMALL - smaller than reads right in isolation. A bloom wide enough to look
		// generous swallows the art it is supposed to be coming from: at 26 px a lamp's glass heads disappeared
		// entirely and a three-headed post read as one white mass on a pole. A lamp reads as a lamp when you can
		// still see the FIXTURE with a hot point burning inside it, so the core is sized to sit within the head
		// rather than around it, and neighbouring heads stay separate lights instead of merging.
		constexpr float source_core_radius = 17.0f;   // world px; a point INSIDE the art, not a pool over it
		constexpr float source_core_whiten = 0.55f;   // how far the tint slides toward white before overdriving
		constexpr float source_core_alpha = 235.0f;   // additive alpha per unit of intensity
		constexpr float source_core_overdrive = 1.95f; // how far past ONE pass a full-strength source pushes
		constexpr double source_core_min_pass = 0.5;  // below half a level a pass rounds away to nothing

		// THE HALO - a wide, soft, gently tinted bloom around the same point, drawn UNDER the core in the same
		// over-exposed pass. The core alone is a 17 px white point with nothing between it and the unlit night, so
		// the head reads as a bright dot painted on the art rather than a flame burning in the air.
		//
		// It also carries the DEPTH (user, 2026-07-29, with reference art: "it offered depth which is a better
		// option overall"). Depth here comes from WHERE the light is, not from modelling it correctly: a lamp whose
		// light is concentrated up at the head, with the ground below it deliberately kept low, reads as elevated,
		// while a bright pool under a dim head reads flat however physically even the two are. The ground going
		// lower is not a separate change - a harder rim spends the pool's fixed budget further out, which takes the
		// brightness off the base by itself.
		// It keeps the flame's OWN tint rather than the core's whitened one, so the two tiers read as a coloured
		// glow with a white-hot middle instead of one white blob at two sizes.
		constexpr float source_halo_radius = 46.0f; // world px; big enough to sit around the head, not over the post
		constexpr float source_halo_alpha = 66.0f;  // additive alpha per unit of intensity - a suggestion, not a pass

		// An emitter's intensity folded into its colour. Both the field and the light layer consume colour only
		// (screen accumulation and the premultiplied blends have no separate intensity term), so this is the one
		// place the two are combined - rather than each consumer remembering to apply it.
		// How much of an emitter's intensity reaches its POOL. One WITH a visible source splits its total between
		// the pool on the ground and the over-exposed core up at the head; one without a core to feed - the sun,
		// the moon, the player's focus light - spends all of it on the pool. Expressed as a rule rather than
		// applied when the emitter is gathered, because doing it there once silently halved the core as well.
		[[nodiscard]] float pool_intensity(const light_emitter& emitter)
		{
			const float lit = emitter.intensity * emitter.flicker_scale;
			return emitter.visible_source ? static_cast<float>(lit * lit_source_pool_share) : lit;
		}

		// How much a flame's flicker moves its REACH, as opposed to its brightness. A brighter flame does throw
		// further, so the pool breathing with it is right - but it has to be CONTINUOUS (user: "it's fine to
		// affect the radius, but it has to be done gradually not instantly"). The jump that broke the illusion
		// was never the radius: it was the beam's plateau, which is quantised into a texture ladder chosen by
		// intensity, so a flicker made the rung HOP between steps. The rung stays on the steady intensity and the
		// radius scales smoothly instead.
		//
		// The square root is physical rather than arbitrary: light spreads over an area, so reach grows as the
		// root of output. It also halves the visible effect - 14% of brightness becomes 7% of radius - which is
		// about right for something that should be felt rather than watched.
		[[nodiscard]] float pool_reach_scale(const light_emitter& emitter)
		{
			return std::sqrt(std::max(0.0f, emitter.flicker_scale));
		}

		[[nodiscard]] color scaled_tint(const color& tint, float intensity)
		{
			const auto channel = [intensity](std::uint8_t value)
			{
				return static_cast<std::uint8_t>(
					std::clamp<std::int32_t>(std::lround(value * intensity), 0, 255));
			};
			return color{channel(tint.r), channel(tint.g), channel(tint.b), tint.a};
		}

		// An emitter's ground light resolved to everything BOTH consumers need. It exists so the field and the
		// light layer cannot pick different answers - they walk the same emitter list in two separate loops, and
		// the beam's shape is now derived rather than constant, so "they each work it out" is exactly the drift
		// the field's header warns about.
		struct ground_light
		{
			color field_lit{0, 0, 0, 255}; // the wide soft spill, over the whole authored radius
			color beam_lit{0, 0, 0, 255};  // the bright bounded footprint inside it
			// HOW MANY ADDITIVE PASSES each tier is spent as. A tint is 8-bit, so an emitter brighter than 1.0
			// cannot be expressed in one draw: scaling the colour clamps every channel at 255 and the light comes
			// out WHITE, losing its hue exactly when it is brightest. Effect lights authored at gain 1.4-2.5 turned
			// every coloured burst into a pale blob (user report, with a capture) - the failure .claude/design/effects.md 11
			// booked as "the hue-preserving intensity scale".
			// N passes of (scale / N) sum to the same light with no channel ever clamped, so the hue survives. It
			// is the same overdrive the lamp cores already spend their surplus through.
			int field_passes = 1;
			int beam_passes = 1;
			int beam_rung = 0;
			bool has_beam = false;
		};

		// The colour for ONE pass, plus how many passes to draw, for a tier that wants `scale` of the tint.
		[[nodiscard]] std::pair<color, int> overdriven(const color& tint, double scale)
		{
			if (scale <= 0.0)
			{
				return {color{0, 0, 0, 255}, 0};
			}
			const int passes = std::max(1, static_cast<int>(std::ceil(scale)));
			return {scaled_tint(tint, static_cast<float>(scale / passes)), passes};
		}

		[[nodiscard]] ground_light ground_light_for(const light_emitter& emitter)
		{
			ground_light light;
			const float ground = pool_intensity(emitter);
			light.has_beam = emitter.hard_edged;
			if (!light.has_beam)
			{
				// an artificial wash is ONE soft tier and spends all of its light there: it models the player's
				// attention rather than a fixture, and a thing with no cone casts no cone's footprint
				std::tie(light.field_lit, light.field_passes) = overdriven(emitter.tint, ground);
				return light;
			}
			std::tie(light.field_lit, light.field_passes) = overdriven(emitter.tint, ground * pool_field_share);
			std::tie(light.beam_lit, light.beam_passes) = overdriven(emitter.tint, ground * pool_beam_share);
			light.beam_rung = beam_rung_for(emitter);
			return light;
		}

		// HOW STRONGLY A LOCAL EMITTER CLAIMS A CASTER'S SHADOW, on the same 0..1 scale the celestial pair uses
		// (the sun claims time_strength, the moon that inverse times light_moon_shadow_opacity = 0.35).
		//
		// It is NORMALISED against the emitter's own pool centre, deliberately: the arbitration is then a question
		// of SHAPE and DISTANCE, not of brightness, so retuning how bright a lamp burns cannot silently re-aim
		// every shadow in town. Only `intensity` scales it, which is what makes a dimmer torch a weaker claimant
		// than a full lamp at the same distance.
		//
		// It uses the emitter's REAL two-tier falloff rather than a convenient approximation, so the light that
		// wins the shadow is the light you can actually see winning on the ground.
		constexpr double lamp_shadow_authority = 1.0;

		// "throws everywhere", the value a fitting with no projection cone carries. Named because three separate
		// places test against it - the claim below, the mask bake's key, and the decision to use a cone texture
		// at all - and a bare 360 in any one of them reads as arithmetic rather than as the sentinel it is.
		constexpr double full_circle_degrees = 360.0;

		// How many times a LOCAL light's band is stacked into the shadow mask. See the note at the call site: one
		// pass removes the 1999 scene-darken, which is far too little when the mask lands on a single lamp's pool
		// rather than on the whole frame. Five is a look dial, not a physical constant - raise it toward a solid
		// black cut-out, lower it for a softer, more ambient-filled shadow.
		constexpr int local_shadow_occlusion_passes = 5;

		// THE LIGHTNING STRIKE's light. Authored, not derived: a strike is procedural geometry with no pixels to
		// threshold (.claude/design/effects.md 10c). The height is what makes it read as coming from the SKY - it feeds the
		// same projection every other light casts through, so a tall strike throws long shadows away from itself,
		// and a height of zero would have the arbitration skip it entirely.
		// HOW HIGH A STRIKE COMES FROM is not declared here. It is MEASURED from the channel weather already
		// built - `path.back().y - path.front().y` - because the bolt's drawn top and the height its light casts
		// shadows from have to be the same number. They were two 900.0 constants in two files with no link, so
		// retuning the visible channel would have left the shadows projecting from the old altitude with no
		// build error and no obvious tell.
		//
		// BACK MINUS FRONT, and the order matters: a strike's path runs from the CLOUD (front, small world y -
		// screen y grows downward) to the GROUND it hits (back, large world y), so back - front is the positive
		// drop and front - back is the negative of it. This comment said front - back for a while, which is the
		// worse kind of documentation bug: a reader who trusts the prose and "fixes" the code hands every strike
		// a negative height, and a height <= 0 makes shadow_claim_at skip the emitter entirely (see the filter
		// there) - so lightning would silently stop casting shadows, with the flash still working perfectly.
		[[nodiscard]] double strike_height_of(std::span<const world_point> channel)
		{
			return channel.size() >= 2 ? channel.back().y - channel.front().y : 0.0;
		}
		// A STRIKE IS TWO THINGS, and splitting them is what stopped it reading as a random white flash. The
		// WASH is the broad lift on everything nearby - the part that makes the world flash rather than the sky.
		// The CHANNEL is the bolt: a wide soft glow around a narrow ferocious core, both riding the same points.
		// The core's gain is far past 1 on purpose - a lightning channel is the one thing in the game that should
		// blow out completely, and the over-expose layer is what finally lets it.
		constexpr double lightning_wash_gain = 0.95;               // how hard a full-envelope flash burns
		constexpr double lightning_channel_glow_gain = 3.0;
		constexpr double lightning_channel_core_gain = 9.0;
		constexpr float lightning_channel_glow_half_width = 96.0f; // px either side of the channel
		constexpr float lightning_channel_core_half_width = 11.0f;
		inline constexpr color lightning_strike_tint{206, 224, 255, 255}; // cold blue-white, the channel's glow

		// THE DEPTH STAMP'S ENCODING. The world sorts y-major then x, so a row is the PAIR (tile_y, tile_x) and
		// the comparable scalar is tile_y * 256 + tile_x - which fits exactly two 8-bit channels with the pair
		// kept intact rather than hashed into one.
		//
		// Rows are stored RELATIVE TO THE VIEW so eight bits is plenty: a screen holds tens of tiles, not
		// hundreds, and an absolute map coordinate would overflow the channel on any real map. The bias buys back
		// the tiles just off the top and left edge - the world target carries a smooth-scroll margin, so items
		// slightly behind the view origin are genuinely drawn and would otherwise all clamp onto row zero and
		// read as maximally distant.
		constexpr int depth_tile_bias = 8;      // tiles of headroom before the view origin
		constexpr int depth_channel_max = 255;  // one 8-bit channel

		// WHERE A TILE'S ROW ACTUALLY SITS: half a row into the tile, not at its leading edge.
		//
		// This is not a tuning value, it is the ONE origin the whole depth buffer has to share. Every other
		// consumer in this file already used the tile CENTRE - entity_render_center is tile_y * tile_pixels +
		// tile_pixels / 2, caster_world_point computes the same point for an object, and depth_row_of derives a
		// light's row from world_y / tile_pixels - while the stamp wrote map objects at the bare tile_y. So an
		// object sat half a row BEHIND a character standing on its own tile: with pool_depth_softness = 1.5 the
		// shader computed blocked = saturate(0.5 / 1.5) = 0.33, which meant that character punched a third of the
		// light back out of any pool whose row matched the object, and no object could ever fully occlude a light
		// standing on its own row. Both halves of the buffer now come from the same origin.
		constexpr double depth_tile_center_row = 0.5;

		// How many tile rows a light's occlusion ramps over. Not a physical constant - it is what keeps an
		// occluder's edge from reading as a cliff, and one and a half rows is roughly the depth a sprite occupies.
		constexpr float pool_depth_softness = 1.5f;

		// A FLAME'S PULSE, in the range -1..1. Three waves at incommensurate frequencies rather than one sine:
		// a single sine is a heartbeat, and fire is irregular. Their periods share no common multiple, so the
		// pattern never visibly repeats and no two lamps fall into step even given the same phase.
		//
		// THE FREQUENCIES ARE CLOSE TOGETHER ON PURPOSE. They were 1 / 2.37 / 5.11, which put real energy five
		// times faster than the base period - so however slowly the lamp was set to gutter, that top component
		// still jittered and the light snapped between states (user: "the time between the changes need to be
		// more gentle"). Keeping the fastest within about three times the base makes the whole thing DRIFT
		// between levels instead, which is what a flame actually does. Weight follows the same rule: most of the
		// movement belongs in the slowest wave.
		[[nodiscard]] double flame_noise(double t)
		{
			return 0.64 * std::sin(t) + 0.25 * std::sin(t * 1.87 + 1.7) + 0.11 * std::sin(t * 3.19 + 4.1);
		}
		// An arbitrary offset so a flame's AIM is not driven by the same point on the curve as its brightness.
		// Dimming exactly as it leans reads as mechanical; a real flame does both on its own schedule.
		constexpr double flame_sway_phase = 2.9;

		// How far apart a channel's spine points must be, as a fraction of the ribbon's half-width. A bolt's raw
		// points are only a few pixels apart while its light is hundreds of pixels wide, so without thinning every
		// quad is far wider than it is long and the ribbon reads as a fan of slabs rather than a length of light.
		constexpr double channel_min_step_per_half_width = 0.6;

		// A MAP ROW EXPRESSED IN THE STAMP'S OWN UNITS: relative to the view's origin tile, biased so the tiles
		// just off the top edge still land inside the channel, and clamped to what a channel can hold.
		//
		// Every producer and every consumer of the buffer goes through this one function, which is the point of
		// it existing: the stamp writes rows through depth_tint_for and the lights read rows through
		// depth_row_of, and if those two ever biased or clamped differently the compare would be off by a
		// constant that nothing would report - every light in the game slightly wrong, in the same direction.
		[[nodiscard]] double depth_row_biased(double row, int view_tile_y)
		{
			return std::clamp(row - view_tile_y + depth_tile_bias, 0.0, static_cast<double>(depth_channel_max));
		}

		// A light's own row, in the units the stamp is encoded in, so the shader compares like with like.
		// FRACTIONAL, like the stamp: a light sitting half a tile from a caster must compare as half a tile.
		//
		// The override is an OPTIONAL rather than a negative sentinel. It carried "unset" as any value below
		// zero, and the fireflies write a row of tile_y + depth_offset / tile_pixels where depth_offset reaches
		// -0.55 rows - so a bug on the far half of its orbit around a row-0 tree wrote a perfectly meaningful
		// negative row that this test read as "not set" and quietly replaced with the bug's screen position.
		[[nodiscard]] float depth_row_of(const light_emitter& emitter, int view_tile_y)
		{
			const double row = emitter.depth_row_override.value_or(emitter.world_y / tile_pixels);
			return static_cast<float>(depth_row_biased(row, view_tile_y));
		}

		// A sort row as the tint a silhouette is stamped with.
		//
		// SIXTEEN BITS ACROSS TWO CHANNELS: red the whole row, green the fraction within it. The row alone is an
		// integer, so anything moving crossed a tile boundary as a single whole step and the occlusion SNAPPED
		// rather than faded (user report). Green is free to carry the fraction because the compare deliberately
		// ignores the column - see the shader.
		//
		// Alpha is FULL because alpha carries "a sprite is here at all": the buffer clears transparent, so
		// anything opaque is a stamp and anything else is ground.
		[[nodiscard]] color depth_tint_for(double row, int view_tile_y)
		{
			// through depth_row_biased, not a second copy of the same expression - see the note there on why the
			// writer and the reader of this buffer must not each own their own bias and clamp
			const double biased = depth_row_biased(row, view_tile_y);
			const double whole = std::floor(biased);
			const auto fraction = static_cast<std::uint8_t>(
				std::clamp<std::int32_t>(std::lround((biased - whole) * depth_channel_max), 0, depth_channel_max));
			return color{static_cast<std::uint8_t>(whole), fraction, 0, 255};
		}

		[[nodiscard]] double local_shadow_claim(const light_emitter& emitter, double caster_x, double caster_y)
		{
			const double dx = (caster_x - emitter.world_x) / emitter.radius;
			const double dy = (caster_y - emitter.world_y) / emitter.radius_y;
			const double field_distance = std::hypot(dx, dy); // 1 on the pool's ellipse, whatever its aspect
			if (field_distance >= 1.0)
			{
				return 0.0;
			}
			const double field = pool_field_share * glow_falloff(field_distance, 0.0, pool_field_power);
			double beam = 0.0;
			double centre = pool_field_share;
			// hard_edged is the same test ground_light_for reads into has_beam, and the rung the same
			// beam_rung_for(emitter) it stores in beam_rung - so this is the drawn tier's own curve, on BOTH draw
			// paths. The coned path spent a while not matching: it drew the beam through a mask baked at no plateau
			// on the FIELD's power, so a character standing on the flat part of a coned beam was claimed - and had
			// their shadow aimed - by light the screen showed as having all but stopped reaching them. That is fixed
			// where it belongs, in the bake (cone_glow_for), rather than by teaching this a second beam curve.
			//
			// Distances here are normalised against the AUTHORED radii while the draw scales its quads by
			// pool_reach_scale, so the two differ by the flicker's breath. That predates the cone and applies to the
			// disc path identically; it moves the whole pool in and out rather than reshaping a tier against itself.
			if (emitter.hard_edged)
			{
				beam = pool_beam_share * glow_falloff(field_distance / pool_beam_fraction,
				                                      beam_plateau_for_rung(beam_rung_for(emitter)),
				                                      pool_beam_power);
				centre += pool_beam_share;
			}
			double claim = emitter.intensity * lamp_shadow_authority * (field + beam) / centre;
			// AND THE FITTING'S AIM, which this ignored entirely: the claim was the radial falloff alone, so a
			// hooded lamp pointed away from a character still out-claimed the moon at their position and then
			// aimed their shadow back at itself - a shadow cast by light that visibly never reached them.
			//
			// The angular test is the same one make_cone_glow bakes into the mask, evaluated instead of sampled:
			// hard cut past the half-angle, smoothstep across the rim, full inside the solid core. It is done in
			// GROUND space, which is free here - dx and dy are already divided by the pool's two half-axes, and
			// that normalisation IS the un-squash, so atan2(dy, dx) is the ground-space bearing the cone's facing
			// is measured in (cone_facing_degrees is screen degrees precisely because the quad is rotated in this
			// space before the floor's foreshortening is applied).
			//
			// The claim reads the AUTHORED angle while the drawn mask is baked at a 5-degree quantum
			// (cone_glow_for); a sub-bucket disagreement cannot flip an arbitration, because the rim it lands in
			// is a continuous ramp rather than a threshold.
			if (emitter.cone_degrees < full_circle_degrees)
			{
				constexpr double degrees_to_radians = std::numbers::pi / 180.0;
				const double half_angle =
					std::clamp(static_cast<double>(emitter.cone_degrees), 1.0, full_circle_degrees) * 0.5
					* degrees_to_radians;
				const double solid_angle =
					half_angle * (1.0 - std::clamp(static_cast<double>(emitter.cone_softness), 0.0, 1.0));
				const double facing = emitter.cone_facing_degrees * degrees_to_radians;
				// remainder folds the bearing difference into [-pi, pi], so the fabs below is a true off-axis
				// angle and a cone aimed near 0/360 does not read as pointing the other way
				const double off_axis =
					std::abs(std::remainder(std::atan2(dy, dx) - facing, 2.0 * std::numbers::pi));
				if (off_axis >= half_angle)
				{
					return 0.0; // outside the cone: this light does not reach the caster at all
				}
				if (off_axis > solid_angle)
				{
					claim *= 1.0 - smoothstep01((off_axis - solid_angle) / std::max(1e-6, half_angle - solid_angle));
				}
			}
			return claim;
		}

		// Whether a map object is a TREE (registry category, baked like the shadow table) - trees get the
		// ambient life treatments: the canopy sway and the circling fireflies.
		[[nodiscard]] bool object_is_tree(std::uint16_t display_id)
		{
			return display_id < object_tree_table_size && object_tree_table[display_id];
		}

		// Tree canopy sway: the crown drifts, the trunk stays pinned. The art draws as full-width bands
		// blitted 1:1 at WHOLE-PIXEL offsets - an integer position samples texels exactly, so the crown
		// never resamples (fractional mesh warping read as U-shaped blur zones wherever the displacement
		// field sat between pixels - user feedback); the bend is a stack of clean 1px steps in the game's
		// own pixel-art language. One phase for the whole tree (a per-height phase is a wave TRAVELING up
		// the art - the earlier scan-band artifact), amplitude still height-squared so the trunk is pinned.
		constexpr float tree_sway_max_pixels = 2.2f; // at the very top of the crown ("slightly")
		constexpr int tree_sway_band_pixels = 10;    // thin bands so the whole-pixel steps stack into a bend
		constexpr double tree_sway_speed_a = 0.9;    // rad/s - two non-harmonic rates, never visibly repeats
		constexpr double tree_sway_speed_b = 1.47;
		constexpr double tree_sway_weight_a = 0.62;
		constexpr double tree_sway_weight_b = 0.38;
		constexpr double tree_sway_trunk_exponent = 2.0; // amplitude ~ height_fraction^2: trunk pinned
		// the second wave's phase runs this much faster than the first's, so the pair never share a crest for long
		constexpr double tree_sway_phase_ratio_b = 1.7;
		// One tree's ambient-life phase, seeded from its tile position: two multipliers spread neighbouring
		// trees so their sway - and the fireflies orbiting them - never move in lockstep.
		constexpr double tree_phase_per_tile_x = 13.7;
		constexpr double tree_phase_per_tile_y = 7.3;

		// THE SWAY'S SHAPE - how far the bands move and how that varies up the art. The trees and an invisible body
		// (.claude/design/plans/spells.md 4.80) are two shapes over ONE mechanism: the same thin bands at whole-pixel offsets,
		// the same two non-harmonic waves above, and band_sway_offset below evaluating both. Nothing about a wave is
		// duplicated for the second subject; only these four numbers differ.
		struct band_sway
		{
			double max_pixels = 0.0;   // the peak shift, where the profile is 1 and both waves crest together
			double pin_exponent = 0.0; // reach ~ height_fraction^exponent: 2 pins a trunk, 0 moves every band alike
			double speed = 1.0;        // a multiple of the two wave rates (1 = the trees' own pace)
			double waves = 0.0;        // wavelengths the phase travels across the art's height (0 = one phase, a bend)
		};
		// THE TREES, exactly as they swayed before the shape was lifted out: trunk pinned, one phase, their own pace.
		// speed 1 and waves 0 reduce band_sway_offset to the old per-tree formula term for term, so no tree pixel moves.
		constexpr band_sway tree_sway_shape{tree_sway_max_pixels, tree_sway_trunk_exponent, 1.0, 0.0};

		// AN INVISIBLE BODY'S RIPPLE (spells.md 4.80) - the same mechanism in a body's shape. Its reach, pace and
		// wavelength count are the status's data (statuses.json "ripple", status_ripple); what stays here is what a
		// BODY is, which no status gets to change.
		//
		// NO PIN. A body has no trunk, and a trunk-pinned curve would hold the feet still and wave only the head, so
		// every band of a body reaches alike and the ripple's phase travels instead (status_ripple).
		constexpr double body_ripple_pin_exponent = 0.0;
		// Thinner than a crown's bands: a body is a fraction of a tree's height and the ripple's phase TRAVELS over
		// it, so its offset changes faster per row than a crown's single bend. At the authored reach and wavelength,
		// six rows keep neighbouring bands within a pixel of each other, which is what makes the steps read as a bend.
		constexpr int body_ripple_band_pixels = 6;
		// Spreads bodies that went invisible together, as tile position spreads trees, so neighbouring ids never sit
		// at the same point of the cycle.
		constexpr double body_ripple_phase_per_id = 2.39;
		// How far past its band the lowest band's clip runs down, the highest's runs up, and every band's runs across.
		// The bands are measured off the silhouette, but a boot below the anchor or a weapon raised over the head is
		// still art that has to land in SOME band - a row outside every band would simply vanish.
		constexpr int body_ripple_clip_reach = 4096;

		// The sideways shift at a given art row (art-local y, 0 = the art's top).
		[[nodiscard]] double band_sway_offset(const band_sway& shape, double art_y, double frame_height, double time,
		                                      double phase)
		{
			constexpr double two_pi = 2.0 * std::numbers::pi;
			const double height_fraction =
				frame_height > 0.0 ? std::clamp(1.0 - art_y / frame_height, 0.0, 1.0) : 0.0;
			const double amplitude = shape.max_pixels * std::pow(height_fraction, shape.pin_exponent);
			// the phase THIS band sits at: the art's own, less how far up the art the wave has had to travel to reach
			// it - subtracted, so the crest CLIMBS as time runs. waves 0 leaves exactly the one phase a tree has.
			const double band_phase = phase - two_pi * shape.waves * height_fraction;
			const double wave_time = time * shape.speed;
			const double wave = tree_sway_weight_a * std::sin(wave_time * tree_sway_speed_a + band_phase)
			    + tree_sway_weight_b * std::sin(wave_time * tree_sway_speed_b + band_phase * tree_sway_phase_ratio_b);
			return amplitude * wave;
		}

		// THE BODY'S BAND DRAW (spells.md 4.80). The trees' bands, cut by a CLIP instead of by the source rect, because
		// a body is not one sheet: it is the body, every worn piece and any treatment stamped over them, and a
		// source-rect band of each layer would need every layer to agree on where its rows are. Clipping the whole
		// composite to one band and drawing it at that band's offset lands exactly the pixels a band of one flattened
		// sprite would. It costs one composite draw per band - about fifteen for a player-sized body - and only while a
		// body ripples.
		//
		// THE BANDS ARE COUNTED UP FROM THE FOOT, so a walk cycle that bobs the head never moves a band edge - only the
		// height the wave is measured over, which shifts an offset by a fraction of a pixel. The lowest band's clip runs
		// on down and the highest's on up (body_ripple_clip_reach), so no row of any layer falls outside every band.
		template <typename draw_at_x>
		void draw_body_in_bands(renderer& target, const band_sway& shape, int foot_x, int foot_y, double body_height,
		                        double time, double phase, const draw_at_x& draw)
		{
			const int band_count =
				std::max(1, static_cast<int>(std::ceil(body_height / static_cast<double>(body_ripple_band_pixels))));
			const double art_top = static_cast<double>(foot_y) - body_height;
			for (int band = 0; band < band_count; ++band)
			{
				const int band_bottom = foot_y - band * body_ripple_band_pixels;
				const int band_top = band_bottom - body_ripple_band_pixels;
				const int clip_top = band == band_count - 1 ? band_top - body_ripple_clip_reach : band_top;
				const int clip_bottom = band == 0 ? band_bottom + body_ripple_clip_reach : band_bottom;
				const double band_center = (band_top + band_bottom) / 2.0;
				const int offset = static_cast<int>(
					std::lround(band_sway_offset(shape, band_center - art_top, body_height, time, phase)));
				target.push_clip(rect{foot_x - body_ripple_clip_reach, clip_top, 2 * body_ripple_clip_reach,
				                      clip_bottom - clip_top});
				draw(foot_x + offset);
				target.pop_clip();
			}
		}

		// Fireflies: the drawn form of one bug - a bright head with a 1px trail of its own recent positions
		// (the stateless path lets the trail simply re-evaluate a few slices back in time).
		constexpr int firefly_head_pixels = 2;
		constexpr int firefly_trail_pixels = 1;
		constexpr int firefly_trail_samples = 2;
		constexpr double firefly_trail_step_seconds = 0.09;
		constexpr float firefly_trail_falloff = 0.45f;         // alpha multiplier per trail step
		constexpr color firefly_night_color{206, 255, 140, 235}; // warm green-gold, the classic firefly
		constexpr color firefly_day_color{84, 104, 66, 140};     // a faint dark mote in daylight
		// The light a bug throws. Small and weak on purpose - a firefly lights the leaf it is next to, and a
		// swarm should read as specks that touch what they pass rather than as a row of little lamps.
		constexpr float firefly_light_radius = 30.0f;
		constexpr double firefly_light_intensity = 0.55;
		constexpr float firefly_light_blink_floor = 0.42f; // dimmer than this and the bug does not emit at all
		constexpr double firefly_light_night_floor = 0.15; // the bugs are out before their glow tells
		constexpr int firefly_cull_margin = 96;            // px past the view a tree can still light into it

		// Pack a non-negative tile (x, y) into one key (tiles fit in 16 bits) - the streamed-teleport-tile set
		// and the debug tint lookups key off it.
		[[nodiscard]] std::uint32_t pack_tile(int x, int y)
		{
			return (static_cast<std::uint32_t>(x) << 16) | (static_cast<std::uint32_t>(y) & 0xffffu);
		}

		// The on-screen label shown briefly after the 'o' shadow-mode toggle, so the change is visible.
		constexpr double shadow_label_seconds = 2.0;      // total time the label stays up
		constexpr double shadow_label_fade_seconds = 0.5; // it fades out over the last part of that time

		[[nodiscard]] std::string_view shadow_mode_label(shadow_mode mode)
		{
			switch (mode)
			{
			case shadow_mode::off: return lang::get("world.shadow.off");
			case shadow_mode::crisp: return lang::get("world.shadow.crisp");
			case shadow_mode::crisp_soft: return lang::get("world.shadow.crisp_soft");
			case shadow_mode::soft: return lang::get("world.shadow.soft");
			default: return lang::get("world.shadow.crisp");
			}
		}

		// Cycles off -> crisp -> crisp_soft -> soft -> off, so the 'o' key visits every mode in turn.
		[[nodiscard]] shadow_mode next_shadow_mode(shadow_mode mode)
		{
			switch (mode)
			{
			case shadow_mode::off: return shadow_mode::crisp;
			case shadow_mode::crisp: return shadow_mode::crisp_soft;
			case shadow_mode::crisp_soft: return shadow_mode::soft;
			case shadow_mode::soft: return shadow_mode::off;
			default: return shadow_mode::crisp;
			}
		}

		// click-to-move pacing
		constexpr double repath_interval_seconds = 0.5; // while the mouse is held, re-path toward the cursor this often
		constexpr double facing_throttle_seconds = 0.1; // right-click facing turns at most ~10/s (the original cadence)
		constexpr double server_time_probe_interval_seconds = 3.0; // re-probe the server clock + round-trip this often
		// Most predicted steps that may be unconfirmed at once (the original's in-flight window). Prediction
		// pauses at this cap so a stalled/slow server cannot let the client run arbitrarily far ahead.
		constexpr int max_in_flight_moves = 6;

#ifdef DEF_CLAUDE_TESTING
		// how far one arrow-key press nudges the debug free-cam (two tiles per press)
		constexpr double free_cam_pan_pixels = tile_pixels * 2.0;
		// debug path overlay: planned path light green, the tile being stepped into darker green
		constexpr color path_planned_color{120, 230, 120, 110};
		constexpr color path_entering_color{40, 150, 40, 160};
		// debug tile tints (key 'h'), low alpha so the ground reads through. Per-tile precedence (one fill):
		// teleport > gameobject > non-walkable.
		constexpr color tint_teleport_color{120, 200, 255, 90};
		constexpr color tint_object_color{120, 255, 140, 90};
		constexpr color tint_blocked_color{255, 110, 110, 90};
		// creature spawn overlay (key 'h'): the home anchor tile tinted, the spawn rectangle outlined (opaque
		// edges, not a fill, so the area inside reads through).
		constexpr color tint_spawn_anchor_color{210, 120, 255, 120};
		constexpr color spawn_outline_color{255, 220, 90, 200};
#endif

		// Walkability oracle over the loaded map for the pathfinder: in-bounds AND not blocked AND not water
		// (our deviation - the 1999 model let water pass) AND not standing on a tile another entity occupies, so
		// the client never plans a step the server will reject as occupied. `occupied` is the set of packed tiles
		// the other streamed entities own this instant (the start tile is always standable - find_path forces it).
		class map_passability final : public game::passability
		{
		public:
			map_passability(const game::map_data& map, const std::unordered_set<std::uint32_t>& occupied)
				: m_map(map), m_occupied(occupied)
			{
			}

			[[nodiscard]] bool is_walkable(int x, int y) const override
			{
				return m_map.is_passable(x, y) && !m_occupied.contains(pack_tile(x, y));
			}

		private:
			const game::map_data& m_map;
			const std::unordered_set<std::uint32_t>& m_occupied;
		};

		// The server-streamed area-of-interest messages - the ones that fill the four per-map collections (remote
		// entities, static objects, ground items, teleport tiles). During a teleport fade-out these are buffered
		// and replayed at the midpoint swap so the old map stays visible until full black; every other message
		// (movement reconcile, combat, vitals, the warp itself, the server clock, inventory) applies live.
		[[nodiscard]] bool is_streamed_aoi(hb::shared::net::message_id id)
		{
			using msg = hb::shared::net::message_id;
			switch (id)
			{
			case msg::entity_appeared:
			case msg::entity_moved:
			case msg::entity_vanished:
			case msg::entity_stopped:
			case msg::entity_equipment_updated:
			case msg::entity_status_changed:
			case msg::object_appeared:
			case msg::object_vanished:
			case msg::ground_item_appeared:
			case msg::ground_item_vanished:
			// A FIELD CELL IS AOI-STREAMED TOO, and buffering it is not optional: the warp's midpoint swap calls
			// m_spells.clear(), so a cell for the DESTINATION map that arrived during the fade-out would be wiped
			// by the very clear that is emptying the old map - and nothing re-sends it, because the server has
			// already recorded it as known. Buffered here it is replayed after the clear, which is what the other
			// four streamed collections already rely on.
			case msg::ground_field_appeared:
			case msg::ground_field_vanished:
			case msg::teleport_tile_appeared:
			case msg::teleport_tile_vanished:
#ifdef DEF_CLAUDE_TESTING
			case msg::creature_spawn_region:
#endif
				return true;
			default:
				return false;
			}
		}

		// THE AURA GROUND LINE: how far BELOW an entity's render anchor a status aura's lowest ink has to reach
		// before that aura reads as something the entity is standing in. entity_render_center is the TILE CENTRE
		// (tile * 32 + 16), so half a tile down is the NEAR EDGE of the tile the entity occupies - the line an
		// aura asked to "sit under the player" has to touch. It is derived from the tile rather than measured off
		// any one sheet, so it does not encode a single piece of art's habits.
		constexpr int aura_ground_line = tile_pixels / 2;

		// THE AURA'S HORIZONTAL ANCHOR, and it is a CENTRE rather than a line: an aura is a ring around its
		// owner, so the one thing always true of it on this axis is that the entity stands in the MIDDLE of its
		// ink. There is no "x floor" to state - nothing about an aura is ever correct hanging off to one side -
		// which is why the two axes get different rules rather than one shared one.
		constexpr int aura_center_divisor = 2;

		// THE DEPTH TIES within one tile, shared by build_draw_items and push_status_auras. On a tile tie the
		// larger number draws later, so: 0 is the ground/decal layer, 1 is an entity standing on it, and 2 is
		// anything in the AIR over it - a rain streak, a projectile, and an OVERHEAD status aura, which is the
		// only aura at this tie. A ground aura keeps tie 0 so the entity stands in front of its own ring; a
		// cloud on the head has to cover the entity for the same reason 1999 drew it last, after the whole body
		// and gear stack (CheckActiveAura2 is the final call of the character draw, Client/Game.cpp:8840).
		constexpr int ground_draw_tie = 0;
		constexpr int air_draw_tie = 2;

		// The shortest a status overlay's fade may be (status_overlays.h authors the real values). The ramp
		// rate is step / duration, so this is the guard that keeps the divisor off zero as well as the floor
		// the loader already clamps authored values to - stated in both places because either one alone would
		// leave the other free to divide by nothing.
		constexpr double min_status_fade_seconds = 0.016;

	} // namespace

	in_game_screen::in_game_screen(screen_context& context, std::string world_host,
	                               std::uint16_t world_port, std::string ticket, std::string character)
		: screen(context), m_character(std::move(character)),
		  m_camera(view_width, view_height, character_anchor_x, character_anchor_y, tile_pixels),
		  m_hitmask(context.archives, context.entity_registry), m_effects(context.effects)
	{
		m_context.audio.play_ambiance_bed(""); // entering the world ends the shared menu ambiance bed
		m_camera.follow(m_player); // the view tracks the local player by default
		reset_session_view_state(); // a clean dev view-state + run latch for this enter
		apply_camera_zoom(default_camera_zoom); // seat the hard-coded zoom (view size + radii); not a user setting
		register_dialogs();        // before any open() (load_world_map opens the minimap, capture hooks open more)
		m_dialogs.open(dialog_id::entering); // the "entering the world" popup, shown until we spawn (or entry fails)
		m_networked = true;        // connected play: predicted steps are validated by the world server
		// the conversation bar's buttons route straight to the wire senders; a SHOP offering opens the shop and a
		// SPELL SHOP offering opens the spell book studying, instead of entering the talk tree (the kind resolves
		// from the dialogue cache)
		m_npc_bar.on_offering = [this](std::uint32_t guid, std::uint32_t id)
		{
			const game::offering_kind kind = offering_kind_of(guid, id);
			if (kind == game::offering_kind::shop)
			{
				send_shop_open_request(guid, id);
				return;
			}
			if (kind == game::offering_kind::spell_shop)
			{
				send_spell_shop_open_request(guid, id);
				return;
			}
			send_npc_offering_request(guid, id);
		};
		m_npc_bar.on_choice = [this](std::uint32_t guid, std::uint32_t id)
		{ send_npc_choice_request(guid, id); };
		m_npc_bar.on_leave = [this](std::uint32_t guid) { send_npc_leave_request(guid); };
		// the chat input line goes straight to the wire; nothing is echoed locally, so a sent line only
		// appears once the server broadcasts it back (.claude/design/plans/completed/chat_system.md)
		m_chat.on_send = [this](hb::shared::net::chat_channel channel, const std::string& text)
		{ send_chat_request(channel, text); };
		// say never enters the log - it goes over the speaker's head instead, anchored to their entity
		m_chat.on_say = [this](const hb::shared::net::chat_message& line) { m_say.speak(line); };
		// the dead speak on neither channel: the server refuses it outright, so the input line's chip says so
		// and Enter is refused locally rather than starting a cooldown on a line nobody will ever receive.
		// A predicate rather than a pushed flag - death and revive are set in a dozen places here, and a chip
		// that missed one of them would be worse than no chip at all.
		m_chat.viewer_dead = [this]() { return m_player_dead; };
		if (!m_connection.begin(world_host, world_port))
		{
			mark_enter_failed();
			return;
		}
		// prime the world-enter content cache FIRST, before the world_enter claim (.claude/design/plans/partial/cache-system.md):
		// the server processes messages in order, so answering the cache handshake before world entry guarantees
		// the items/creatures caches (and localization) are applied on this client BEFORE the inventory snapshot
		// and the entity stream arrive - both now resolve their definitions (display/name) from those caches by
		// id. Buffers until the connect handshake settles, like the claim below.
		m_connection.queue(m_context.content
		                       .build_request(std::string(hb::shared::net::cache_default_locale),
		                                      cache_resources::world_enter)
		                       .serialize());
		// then the world-entry claim
		hb::shared::net::world_enter_request request;
		request.character = m_character;
		request.ticket = std::move(ticket);
		m_connection.queue(request.serialize());
	}

	in_game_screen::~in_game_screen()
	{
		// a burning ground field's crackle is a LOOP the mixer holds by handle, and the spell layer is what
		// stops it - so clear that first, or the fire would play on under the menu
		m_spells.clear();
		// leaving the world: positional sounds lose their reference point, so they play flat again
		// (menus never trigger world audio; the next in-world screen re-seats the listener)
		m_context.audio.clear_listener();
		// fade the time-of-day ambiance bed out so it does not linger under the menu ambiance
		m_ambient.stop(m_context.audio);
	}

	void in_game_screen::apply_camera_zoom(float zoom)
	{
		// The world view is the 640x480 view scaled by the linear zoom factor: it stays 4:3 (so it fills
		// the window with no extra bars and the mouse maps by a uniform scale), tiles render at native 32px
		// (seamless), and the ORIGINAL anchor scaled by the zoom keeps the player tile centered. Partial
		// tiles at the edges are fine. The camera transform stays 1:1; end_world_layer composites the larger
		// view to the window (an exact integer magnify at zoom 1.0/2.0, sharp-bilinear in between). The
		// UI/HUD/minimap never zoom (they keep the fixed 640x480 logical space). Render radii scale with the
		// zoom so the larger view's corners stay covered.
		m_camera_zoom = zoom;
		const int view_w = static_cast<int>(std::lround(view_width * zoom));
		const int view_h = static_cast<int>(std::lround(view_height * zoom));
		const int anchor_x = static_cast<int>(std::lround(character_anchor_x * zoom));
		const int anchor_y = static_cast<int>(std::lround(character_anchor_y * zoom));
		m_camera.set_viewport(view_w, view_h, anchor_x, anchor_y);
		m_render_radius_tiles = static_cast<int>(std::ceil(base_render_radius_tiles * zoom));
		m_object_render_radius_tiles = static_cast<int>(std::ceil(base_object_render_radius_tiles * zoom));
	}

	void in_game_screen::reset_session_view_state()
	{
		// these are session-only game_settings (never persisted): the dev diagnostic overlays, the free-cam, the
		// camera/minimap zoom, and the run latch. The Settings Debug tab and the keyboard shortcuts drive them
		// during play; a fresh enter starts clean, the way the old per-screen members did. The performance
		// overlay (debug_perf) is a deliberate exception - it persists across enters within a session.
		game_settings& g = m_context.game;
		g.debug_grid = false;
		g.debug_path = false;
		g.debug_tints = false;
		g.debug_overview = false;
		g.debug_free_cam = false;
		g.debug_camera_zoom = default_camera_zoom;
		g.debug_minimap_zoom = default_minimap_zoom;
		g.run_toggle = false;
	}

	void in_game_screen::mark_enter_failed()
	{
		m_phase = phase::failed;
		// swap the still-open "entering" popup to the failure notice; handle_event's phase::failed gate sends
		// Escape (which a non-modal popup lets through) to switch_character() - back to character select,
		// still logged in, so the player can retry at once.
		if (auto* entering = m_dialogs.find_as<entering_dialog>(dialog_id::entering))
		{
			entering->set_message(std::string(lang::get("world.enter_failed")));
		}
	}

	void in_game_screen::mark_connection_lost()
	{
		m_phase = phase::disconnected;
		// The same popup mark_enter_failed swaps to a notice, re-opened: it was closed on entry (apply_spawn)
		// and there is nothing else on screen fit to announce this. open() mints a fresh instance (today's
		// dialog_manager semantics), so it starts on the default "entering the world" text; set_message swaps
		// it to the drop notice the same way mark_enter_failed does for a failed entry.
		m_dialogs.open(dialog_id::entering);
		if (auto* entering = m_dialogs.find_as<entering_dialog>(dialog_id::entering))
		{
			entering->set_message(std::string(lang::get("world.connection_lost")));
		}
		hb::log::warning("world connection dropped after entry (map '{}')", m_map_name);
	}

	std::string in_game_screen::localized_map_name() const
	{
		return m_context.content.localization().resolve(hb::shared::game::localization::ns_map, m_map_name,
		                                                hb::shared::game::localization::field_name, m_map_name);
	}

	void in_game_screen::apply_spawn(const hb::shared::net::world_enter_response& spawn)
	{
		m_player.look() = spawn.look;
		// publish the player's sex so the shared item tooltip can flag un-wearable (sex-locked) garments in red
		m_context.wearer_sex = m_player.look().sex;
		m_player.set_id(spawn.object_id);
		m_player.set_direction(spawn.direction);
		m_player.set_tile(static_cast<std::int16_t>(spawn.x), static_cast<std::int16_t>(spawn.y));
		m_player.start_action(game::entity_action::stand_peace);
		m_vitals = {spawn.hp,          spawn.max_hp,           spawn.mp,
		            spawn.max_mp,      spawn.sp,               spawn.max_sp,
		            spawn.hunger,      spawn.max_hunger,       spawn.experience,
		            spawn.experience_next, static_cast<int>(spawn.level)};
		// the seven primary attributes, the unspent point pool, and the allocation limits (server config)
		for (std::size_t i = 0; i < m_stats.attributes.size(); ++i)
		{
			m_stats.attributes[i] = static_cast<int>(spawn.stats[i]);
		}
		// the spell book's tooltips quote ranges computed from these stats (build_spell_book_rows), so a book built
		// before they arrived re-binds against the real ones
		m_spell_book_dirty = true;
		m_stats.unspent_points = static_cast<int>(spawn.unspent_stat_points);
		m_stats.base = static_cast<int>(spawn.stat_base);
		m_stats.cap = static_cast<int>(spawn.stat_cap);
		m_stats.points_per_level = static_cast<int>(spawn.stat_points_per_level);
		m_stats.max_level = static_cast<int>(spawn.stat_max_level);
		m_stats.hand_damage_min = static_cast<int>(spawn.hand_damage_min);
		m_stats.hand_damage_max = static_cast<int>(spawn.hand_damage_max);
		m_stats.str_damage_bonus_bp = static_cast<int>(spawn.str_damage_bonus_bp);
		m_stats.attack_swing_ms = static_cast<int>(spawn.attack_swing_ms);
		m_stats.defense_k = static_cast<int>(spawn.defense_k);
		m_stats.defense_cap_pct = static_cast<int>(spawn.defense_cap_pct);
		// WARM THE WIND-UP CLIP. An ogg is decoded whole on first use, so leaving it to the first cast pays
		// that decode exactly when the sound is supposed to start - which is the late start. Asking for its
		// length forces and caches the decode. The length itself is not needed: the clip plays at its natural
		// speed, not stretched to the wind-up (spells.md 4.82).
		static_cast<void>(m_context.audio.sound_length_seconds(
			sound_bindings::character(sound_bindings::character_sound::cast, m_player.look().sex)));
		// time the player's swing animation + pacing to the server's authoritative swing speed, so the
		// animation lasts exactly one swing and the client never swings faster than a hit can land
		m_player.set_attack_swing_seconds(static_cast<double>(spawn.attack_swing_ms) / 1000.0);
		// mirror the server's critical reach (basic hand reach + dash distance are fixed constants)
		m_crit_attack_range = spawn.crit_attack_range;
		// our own identity, so relationship() against other entities (cursor + nameplate) reads correctly
		m_player.set_faction(static_cast<game::faction>(spawn.faction));
		m_player.set_engagement(static_cast<game::engagement>(spawn.engagement));
		m_player.set_criminal_count(spawn.criminal_count);
		// the chat log needs the same identity: the id/name decide which lines are OURS, and the side
		// decides whether a faction line carries the traveler's "[Aresden]" / "[Elvine]" tag at all
		m_chat.set_viewer(m_player.id(), m_character, m_player.get_faction());
		m_map_damage_allowed = spawn.damage_allowed != 0;
#ifdef DEF_CLAUDE_TESTING
		const std::string previous_map = m_map_name;
#endif
		m_map_name = spawn.map_name;
		apply_pending_weather_for_current_map(); // the entry weather rides the same flush as this response
		m_phase = phase::entered;
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_map, "map_changed", [&](journal_fields& fields)
		{
			fields.add("from", previous_map)
				.add("to", m_map_name)
				.add("x", spawn.x)
				.add("y", spawn.y)
				.add("reason", "entry");
		});
#endif
		m_dialogs.close(dialog_id::entering); // we are in the world now: dismiss the "entering" popup
		hb::log::info("entered world '{}' as '{}' (object {}) at ({},{})", spawn.map_name, spawn.name,
		              spawn.object_id, spawn.x, spawn.y);
		// fresh entry: no streamed world state yet (the server streams the spawn AOI right after this). This
		// screen enters once, so these are empty already - but it keeps the invariant that the streamed object/
		// teleport/entity sets are owned by the spawn/warp reset, since load_map_objects no longer clears them.
		m_map_objects.clear();
		m_teleport_tiles.clear();
		m_remote_entities.clear();
		// the inventory is character-wide (not map state): cleared on a fresh entry, then filled by the
		// inventory_update the server sends right after this enter. It is NOT cleared on a warp (the server does
		// not re-send it), so the bag persists across maps.
		m_owned_items.clear();
		m_ground_items.clear();
		// same invariant as apply_warp's queued-intent reset just below in this file: a fresh entry cannot have a
		// pending walk-to-talk/walk-to-attack or an in-flight path queued yet (there was no world to click on
		// before this), so these already hold their construction defaults - set explicitly anyway so the
		// no-stale-intent-crosses-a-map-boundary invariant holds here too, not just on a warp.
		m_pending_interact_id = 0;
		m_pending_attack_id = 0;
		m_attack_target_id = 0;
		m_path.clear();
		m_path_index = 0;
		m_has_move_goal = false;
#ifdef DEF_CLAUDE_TESTING
		m_creature_spawns.clear();
#endif
		load_world_map();
	}

	void in_game_screen::apply_warp(const hb::shared::net::world_warp& warp)
	{
		// Snap the player to the destination (no slide) facing the warp direction, standing. The server is
		// authoritative. This runs at the fade-out midpoint, behind full black, so the swap is hidden.
		//
		// Drop the OLD map's streamed AOI NOW (deferred from begin_warp so those objects stayed visible through
		// the fade-out instead of popping out while the screen was still bright). The NEW map's AOI that streamed
		// in during the fade was buffered in m_warp_aoi_buffer; flag it for replay so it is reapplied AFTER this
		// clear (clearing it here would wipe the new streams too). The frame loop runs update() (this) then
		// poll_network() then render(), so the replay drains in this SAME frame's pump, before the frame is drawn
		// - the sets are repopulated the instant the swap becomes visible (no empty-map flash).
		m_map_objects.clear();
		m_teleport_tiles.clear();
		m_remote_entities.clear();
		m_ground_items.clear();
		// Any QUEUED intent waiting to fire on arrival is anchored to a target guid and to the entity map just
		// cleared above. Creature guids are global (not per-map), so leaving these set risks the per-tick pump
		// (update()) resolving them again later against a same-guid NPC/creature met on THIS destination map,
		// opening a conversation or swinging with no click behind it - the reported "a talk survives a warp" bug.
		// The player did not ask for either on the map they are arriving on, so both are abandoned here, same as
		// a plain ground click already abandons them on the CURRENT map (see the mouse-up handler).
		m_pending_interact_id = 0;
		m_pending_attack_id = 0;
		m_attack_target_id = 0;
		// ...and the queued path/move-goal with it: it was plotted over the OLD map's tile grid, so resuming it
		// against the new map could walk the player through walls or off the edge. A warp IS the arrival - there
		// is nothing left to walk toward here, only wherever the player clicks next on the new map.
		m_path.clear();
		m_path_index = 0;
		m_has_move_goal = false;
		// The held-BUTTON flags (m_mouse_held, m_left_held, m_right_held, m_pickup_held) are deliberately left
		// alone: they mirror the actual physical state of the mouse, not a map-anchored target, and the per-frame
		// handlers already re-resolve them against whatever is under the cursor once the new map's AOI streams in
		// (the same self-healing check the hover/attack-target code already relies on) - clearing them here would
		// fight real input state instead of stale intent.
		// Floating combat overlays are anchored to entities/tiles that do not exist on the new map. Drop any that
		// were in flight (a heal "+N" or a queued strike number spawned during the fade-out) so they do not bleed
		// across the teleport and float over the destination when it fades in - the swap must reveal a clean scene.
		m_damage_numbers.clear();
		m_pending_impacts.clear();
		m_pending_hit_sounds.clear(); // the recoils they would sound belong to bodies on the map being left
		// ...and the beat schedules they were being anchored onto: the casts they describe happened on the map
		// being left, and a hit for one of them can no longer arrive.
		m_resolved_casts.clear();
		// Same reasoning for the overhead say lines: every one of them is anchored to an entity on the map
		// being left, and m_remote_entities has just been emptied out from under them.
		m_say.clear();
		// Same reasoning for live spell/effect instances: they are anchored to ABSOLUTE world pixels on the
		// map being left, and they light the scene and claim casters' shadows while they run. A short burst
		// hid this (the longest is about a second, inside the warp fade), but a sustained effect would keep
		// burning at the old map's coordinates for the rest of its life after the swap.
		m_spells.clear();
		m_effects.clear();
		// ...and the wind-up whose circle was among them: a warp interrupts a cast (the server says so with
		// cast_interrupted), and the effect handle just cleared above no longer names anything. The voice IS
		// stopped, since a clip is not held by the effect player and would otherwise follow us across.
		m_server_cast_seconds = 0.0;
		m_charge_effect = invalid_effect_handle;
		m_context.audio.stop(m_charge_voice);
		m_charge_voice = invalid_voice_handle;
		// ...and the ARM behind it. The server cancelled the cast on its side, so leaving the book's row lit
		// on the new map would offer a click that has nothing armed behind it any more.
		disarm_spell();
#ifdef DEF_CLAUDE_TESTING
		m_creature_spawns.clear();
#endif
		m_warp_replay_ready = true;

		m_player.set_tile(warp.x, warp.y);
		m_player.set_direction(warp.direction);
		// settle into the STANCE-AWARE stand pose (combat keeps combat), not a forced peace stand - otherwise a
		// teleport dropped a held combat stance until the next move re-derived it. start_rest() picks stand_combat
		// when the combat stance is toggled on, stand_peace otherwise.
		m_player.start_rest();
		// a warp is the resurrection for a dead player: clear the dead state and close the "You have died" window
		// (the revive server-warps us home). A normal (non-death) teleport clears an already-false flag - harmless.
		if (m_player_dead)
		{
			m_player_dead = false;
			m_dialogs.close(dialog_id::revive);
			// A STANDING RESURRECTION OFFER GOES WITH IT. The server clears the offer when the player revives by
			// their own hand and says nothing about it (there is no "your offer is gone" message and there
			// should not be), so this close is the only thing that takes a Yes/No off the screen of a player
			// who is already back on their feet. close() on an unopened dialog is a no-op, so this costs
			// nothing on an ordinary teleport.
			m_dialogs.close(dialog_id::resurrect_offer);
		}
#ifdef DEF_CLAUDE_TESTING
		const std::string previous_map = m_map_name;
#endif
		m_map_name = warp.map_name;
		apply_pending_weather_for_current_map(); // the destination's weather rides the same flush as this warp
		m_map_damage_allowed = warp.damage_allowed != 0;
#ifdef DEF_CLAUDE_TESTING
		// recorded at the fade MIDPOINT, where the swap actually happens - the same instant the
		// player's authoritative tile moves, so the event and the visible world agree
		journal_record(journal_channel::state_map, "map_changed", [&](journal_fields& fields)
		{
			fields.add("from", previous_map)
				.add("to", m_map_name)
				.add("x", warp.x)
				.add("y", warp.y)
				.add("reason", "warp");
		});
#endif

		load_world_map(); // loads m_map + tile atlas + minimap + objects.pak art for the new map
		hb::log::info("warped to '{}' at ({},{})", m_map_name, warp.x, warp.y);
	}

	void in_game_screen::begin_warp(const hb::shared::net::world_warp& warp)
	{
		// Teleport transition: fade to black, switch maps at full black (apply_warp), fade back in - so the
		// map swap is hidden and the whole teleport reads as a clean ~0.5s fade. Input is locked for the
		// duration (the movement blocks and issue_move_to gate on m_warp_fade). The server has already warped
		// us authoritatively and is streaming the new map's AOI; this is purely the visual transition.
		m_pending_warp = warp;
		m_warp_fade = warp_fade::out;
		m_warp_fade_seconds = 0.0;
		// a revive is a warp: hold the dying pose through the fade-out (do NOT pop upright) and close the "You have
		// died" window now so it is not drawn over the fading screen; apply_warp clears m_player_dead + stands the
		// revived body up on the destination tile at the fade midpoint. A normal teleport (not dead) just idles.
		if (m_player_dead)
		{
			m_dialogs.close(dialog_id::revive);
			m_dialogs.close(dialog_id::resurrect_offer); // the offer dies with the death, at the fade's start
		}
		else
		{
			m_player.start_rest(); // idle on the tile while the screen fades out - stance-aware (combat keeps combat)
		}
		// start this warp's AOI buffer clean: a second (server-forced) warp arriving mid-fade restarts the fade
		// here, and any AOI buffered for the abandoned destination must not bleed into the new one's replay.
		m_warp_aoi_buffer.clear();
		m_warp_replay_ready = false;

		// The OLD map's streamed AOI (objects, teleport tiles, remote entities) is deliberately NOT cleared here:
		// it stays on screen so the old map looks normal until the fade reaches full black. The new map's AOI,
		// which the server streams during the fade, is buffered (poll_network) and the swap + replay happen
		// together at the fade-out midpoint (apply_warp). Movement/path DO go now: input is locked while fading,
		// but a held mouse or a pending goal would otherwise re-path the moment we land.
		m_path.clear();
		m_path_index = 0;
		m_has_move_goal = false;
		m_mouse_held = false;
		m_unconfirmed_moves = 0;
	}

	void in_game_screen::load_world_map()
	{
		// The static tile layout is a local asset (the original client carried its maps too); the
		// server stays authoritative for positions. A missing or broken map is non-fatal - the player
		// still stands, just without ground - so this never throws out of the spawn path.
		try
		{
			// Tile sheet pixels are decoded lazily, per sheet, and this is the one place that is allowed to
			// happen: everything the atlas needs is decoded inside this scope, so the saving is decoding
			// FEWER sheets during the load rather than deferring any of them into a frame. A decode that
			// escapes this scope is reported as a fault (tile_sheet_set.h).
			const tile_sheet_load_scope load_scope;

			const std::filesystem::path map_path =
				m_context.asset_root / "data" / "maps" / (m_map_name + ".map");
#ifdef DEF_CLAUDE_TESTING
			const auto load_t0 = std::chrono::steady_clock::now();
#endif
			m_map = hb::shared::game::load_map(map_path);
			// the tile sheet group's directory for the atlas: frames + dimensions, no pixels yet (the minimap
			// loads its own pre-baked group separately)
			tile_sheet_set sheets(m_context.archives, "sprites/tiles");

			// the active holiday (server-driven later; off by default) re-skins the building-interior ground.
			// Load that holiday's small overlay once - lazily, only when one is active - and reuse it across
			// maps; the atlas draws from it only on maps that use the covered tiles.
			if (m_active_holiday != hb::shared::game::holiday::none && m_loaded_holiday != m_active_holiday)
			{
				const std::string tag(hb::shared::game::holiday_tag(m_active_holiday));
				m_holiday_tiles.load(m_context.archives, tag);
				m_loaded_holiday = m_active_holiday;
			}
			tile_sheet_set* overlay_sheets = nullptr;
			const std::unordered_map<std::uint16_t, hb::shared::game::tile_sheet_cell>* overlay_cells = nullptr;
			if (m_active_holiday != hb::shared::game::holiday::none && m_holiday_tiles.is_loaded())
			{
				overlay_sheets = &m_holiday_tiles.sheets();
				overlay_cells = &m_holiday_tiles.cells();
			}
#ifdef DEF_CLAUDE_TESTING
			const auto load_t1 = std::chrono::steady_clock::now();
#endif
			m_map_ready = m_tiles.build(m_context.target, sheets, m_map.tile_id, overlay_sheets, overlay_cells);
#ifdef DEF_CLAUDE_TESTING
			const auto load_t2 = std::chrono::steady_clock::now();
			const auto as_ms = [](auto from, auto to)
			{ return std::chrono::duration<double, std::milli>(to - from).count(); };
			// The two spans mean what they say now: sheet decode used to hide inside the first one (the
			// group loaded eagerly), and since it is per sheet it belongs to the atlas build that asks for it.
			hb::log::info("map load timing: map read + sheet directory {:.1f} ms, atlas build (incl. sheet "
			              "decode) {:.1f} ms",
			              as_ms(load_t0, load_t1), as_ms(load_t1, load_t2));
#endif
			if (!m_map_ready)
			{
				hb::log::warning("map '{}' tiles unavailable - drawing the player without ground", m_map_name);
			}
			// the world light's normalized parameters resolve against this map's pixel size
			m_light.set_map_size(m_map.width * tile_pixels, m_map.height * tile_pixels);
			// the map's lighting environment: interiors pin to noon, underground maps to full night;
			// update() applies the pin every frame, so warping between environments just works
			m_map_light = map_environment::light_of(m_map_name);
			// point the minimap at this map's pre-baked LOD pyramid group (missing -> empty, no-op draw)
			m_minimap.load(m_context.target, m_context.archives, "sprites/minimaps/" + m_map_name, m_map);
			// this map's theme, matched on the .map INTERNAL NAME by prefix (first match wins, then the
			// fallback track) - the original's rule. play_music no-ops when the track is already playing,
			// so warping between two maps that share a theme does not restart it.
			m_context.audio.play_music(sound_bindings::music_for_map(m_map_name));
		}
		catch (const std::exception& error)
		{
			hb::log::warning("could not load map '{}': {}", m_map_name, error.what());
			m_map_ready = false;
		}

		load_map_objects();
		// the minimap is a draggable corner dialog now; update() reconciles it open/closed each frame against the
		// Game "Show minimap" setting AND whether this map actually has minimap data, so it survives warps (it
		// stays open + keeps its corner) and respects the toggle uniformly however it was flipped.
	}

	std::size_t in_game_screen::draw_map(renderer& target)
	{
		const int player_x = m_player.tile_x();
		const int player_y = m_player.tile_y();
		// Screen position of a tile's top-left comes from the camera's single integer shift (origin):
		// the center world pixel lands on the anchor, every tile steps out by whole tiles, and the
		// shift moves sub-tile with the slide so the ground scrolls smoothly while staying seamless.
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		const int radius_squared = m_render_radius_tiles * m_render_radius_tiles;

		std::size_t drawn = 0;
		for (int tile_y = player_y - m_render_radius_tiles; tile_y <= player_y + m_render_radius_tiles; ++tile_y)
		{
			for (int tile_x = player_x - m_render_radius_tiles; tile_x <= player_x + m_render_radius_tiles; ++tile_x)
			{
				const int offset_x = tile_x - player_x;
				const int offset_y = tile_y - player_y;
				if (offset_x * offset_x + offset_y * offset_y > radius_squared)
				{
					continue; // outside the circular radius
				}
				if (!m_map.in_bounds(tile_x, tile_y))
				{
					continue; // past the edge of the world
				}
				const std::uint16_t id = m_map.tile_id[m_map.index(tile_x, tile_y)];
				if (id == hb::shared::game::tile_registry::none)
				{
					continue; // no ground tile here
				}
				m_tiles.draw(target, id, origin_x + tile_x * tile_pixels, origin_y + tile_y * tile_pixels);
				++drawn;
			}
		}
		return drawn;
	}

	void in_game_screen::load_map_objects()
	{
		// objects.pak is ONE GLOBAL, map-independent file (art for any streamed display_id) with a projected-shadow
		// cache that stays valid across maps. It is PRELOADED once at the loading screen into the session-scoped
		// object collections (screen_context), so on the normal boot path this is a no-op. It stays here as a
		// FALLBACK for boot paths that skip the loading screen (debug start screens): if the art is not resident
		// yet, decode + upload it once. Object PLACEMENTS are SERVER-OWNED - they arrive as object_appeared streams
		// into m_map_objects, reset by the spawn/warp reset, never loaded here.
		if (m_context.object_shadows.is_loaded())
		{
			return;
		}
		static_cast<void>(
			m_context.object_sprites.load_group(m_context.target, m_context.archives, "sprites/objects"));
		static_cast<void>(m_context.object_shadows.load(m_context.archives, "sprites/objects"));
	}

	void in_game_screen::draw_swaying_tree(renderer& target, sprite& sheet, std::size_t frame_index,
	                                       const hb::shared::sprite_sheet::sprite_frame& frame, float art_left,
	                                       float art_top, double time, double phase)
	{
		// full-width bands, each blitted 1:1 at its own WHOLE-PIXEL offset: integer positions never
		// resample (no blur), horizontal shifts of stacked bands never open gaps, and the rounded
		// offsets of neighbouring bands differ by at most a pixel - a clean stepped bend. The bottom
		// band's offset rounds to 0 (the trunk is pinned to the ground).
		const int base_x = static_cast<int>(std::lround(art_left));
		const int base_y = static_cast<int>(std::lround(art_top));
		for (int band_top = 0; band_top < frame.height; band_top += tree_sway_band_pixels)
		{
			const int band_bottom =
				std::min(band_top + tree_sway_band_pixels, static_cast<int>(frame.height));
			const double band_center = (band_top + band_bottom) / 2.0;
			const int offset = static_cast<int>(
				std::lround(band_sway_offset(tree_sway_shape, band_center, frame.height, time, phase)));
			sheet.draw_region_tinted(target, frame_index,
			                         rect{0, band_top, frame.width, band_bottom - band_top},
			                         base_x + offset, base_y + band_top, color{255, 255, 255, 255});
		}
	}

	void in_game_screen::draw_firefly(renderer& target, float art_left, float art_top, double tree_phase,
	                                  int bug, double time, const hb::shared::sprite_sheet::sprite_frame& frame,
	                                  const fireflies::spot& head)
	{
		// the bug's look blends between its day form (a faint dark mote) and its night form (the warm
		// green-gold ember) on the same curve as the rest of the night lighting
		const double night = 1.0 - m_light.time_strength();
		const auto blend = [&](std::uint8_t day_channel, std::uint8_t night_channel)
		{
			return static_cast<std::uint8_t>(
				std::lround(day_channel + (night_channel - day_channel) * night));
		};
		const color body{blend(firefly_day_color.r, firefly_night_color.r),
		                 blend(firefly_day_color.g, firefly_night_color.g),
		                 blend(firefly_day_color.b, firefly_night_color.b),
		                 blend(firefly_day_color.a, firefly_night_color.a)};
		// the trail first (dimmer, 1px), sampled back along the bug's own path - stateless re-evaluation
		for (int sample = firefly_trail_samples; sample >= 1; --sample)
		{
			const fireflies::spot past = fireflies::evaluate(
				tree_phase, bug, time - sample * firefly_trail_step_seconds, frame.width, frame.height);
			float fade = 1.0f;
			for (int step = 0; step < sample; ++step)
			{
				fade *= firefly_trail_falloff;
			}
			target.fill_rect(rect{static_cast<int>(std::lround(art_left + past.x)),
			                      static_cast<int>(std::lround(art_top + past.y)), firefly_trail_pixels,
			                      firefly_trail_pixels},
			                 color{body.r, body.g, body.b,
			                       static_cast<std::uint8_t>(body.a * fade * head.brightness)});
		}
		// then the head, its alpha breathing with the blink
		target.fill_rect(rect{static_cast<int>(std::lround(art_left + head.x)),
		                      static_cast<int>(std::lround(art_top + head.y)), firefly_head_pixels,
		                      firefly_head_pixels},
		                 color{body.r, body.g, body.b,
		                       static_cast<std::uint8_t>(body.a * head.brightness)});
	}

	shadow_projection in_game_screen::combined_projection_at(double world_x, double world_y) const
	{
		// THE DOMINANT LIGHT WINS LOCALLY (.claude/design/plans/partial/lighting-rework.md 6). Every emitter is scored at the
		// CASTER's own position - the celestial claim against each local one falling off with distance - and
		// the strongest casts. So standing under a lamp at night genuinely swings your shadow away from it,
		// and walking out of its pool hands you back to the moon.
		//
		// One shadow per caster, the same rule the sun/moon handover already used. At every crossover both
		// claimants are weak by construction (a lamp only out-claims the moon well inside its own pool, and
		// its claim is still falling as it wins), so the direction change arrives faint rather than snapping.
		//
		// THE PLAYER'S FOCUS LIGHT STAYS OUT, and now by DECLARATION rather than by absence: it carries
		// produces_shadows = false, which the filter below reads. It is an ARTIFICIAL light marking where the
		// player is, not a lamp in the world. Letting it in would break the player twice over - a claim
		// centred on them would beat the celestial one at their own position, ERASING their moon shadow, and
		// would then re-aim what was left at their own feet.
		return shadow_claim_at(world_x, world_y).projection;
	}

	in_game_screen::shadow_claim in_game_screen::shadow_claim_at(double world_x, double world_y) const
	{
		shadow_claim winner;
		winner.projection = m_light.projection_at(world_x, world_y);
		auto best_claim = static_cast<double>(winner.projection.strength);
		const std::span<const light_emitter> emitters = m_lights.emitters();
		for (std::size_t index = 0; index < emitters.size(); ++index)
		{
			const light_emitter& emitter = emitters[index];
			// fills have no position to cast from, and a light at ground level has no height to cast by
			if (!emitter.produces_shadows || emitter.shape != light_shape::radial || emitter.height <= 0.0
			    || emitter.radius <= 0.0 || emitter.radius_y <= 0.0)
			{
				continue;
			}
			const double claim = local_shadow_claim(emitter, world_x, world_y);
			if (claim <= best_claim)
			{
				continue;
			}
			// project_from is THE shared rule, so a lamp's shadow bends and stretches by exactly the geometry
			// the sun's does - and because a lamp's altitude is a head-height rather than a sky, the same rule
			// gives the long, fast-fanning cast a low nearby light should. "Distorted shadows" fall out of the
			// geometry; there is no distortion feature.
			winner.projection = light_source::project_from(emitter.world_x, emitter.world_y, emitter.height,
			                                              claim, world_x, world_y);
			winner.source = static_cast<int>(index);
			best_claim = claim;
		}
		return winner;
	}

	// The point a renderable casts its shadow FROM. Ground items and rain streaks cast nothing and return
	// false. Split out so the caster position is derived in exactly one place - the shadow pass needs it to
	// pick a light, and the draw needs its own per-type anchor, and those two drifting apart would aim a
	// shadow from a point the sprite is not standing on.
	bool in_game_screen::caster_world_point(const draw_item& item, double extra_seconds, double& world_x,
	                                        double& world_y)
	{
		if (item.effect_index >= 0)
		{
			const auto effect = static_cast<std::size_t>(item.effect_index);
			// AN EFFECT THAT WILL DRAW NO SHADOW MUST NOT CLAIM ONE, exactly as a flat decal object does not.
			// This said true unconditionally, and it stopped being harmless the moment effect_player resolved
			// "a lit effect casts no shadow" at load: draw_effect_shadow then drew nothing while everything
			// upstream still believed a shadow existed. The item got a shadow_source and a non-zero
			// shadow_cast.strength, so has_shadow_casters answered true for whichever lamp claimed it, and
			// that lamp paid begin_light_merge, a full-size clear, begin_shadow_mask, a second full-size clear
			// and a multiply by an all-white identity - every frame, for a mask that could only ever be empty.
			// A fireball drifting through a lit street did that to every lamp it passed.
			if (!m_effects.world_sprite_casts_shadow(effect))
			{
				return false;
			}
			m_effects.world_sprite_anchor(effect, world_x, world_y);
			return true;
		}
		if (item.spell_index >= 0)
		{
			// The same question, asked of the spell side: a spell layer draws its shadow through the effect it
			// names, so an instance whose layer casts nothing must not claim a light either - see the effect
			// branch above for what that claim costs a lamp. This said true unconditionally only because
			// spell_player had no per-instance predicate to ask; it has one now, and it answers with
			// draw_world_shadow's own structural tests plus the flag that draw ends in.
			//
			// It answers the LAYER rather than this instant (its header says why): an instance still inside
			// its start_delay, or past the end of its own flight or frame list, answers true here on a frame
			// whose draw returns early. That costs at most the empty pass we pay today, while the reverse -
			// false for a frame that does draw - would silently delete a real shadow.
			const auto spell = static_cast<std::size_t>(item.spell_index);
			if (!m_spells.world_sprite_casts_shadow(spell))
			{
				return false;
			}
			m_spells.world_sprite_anchor(spell, world_x, world_y);
			return true;
		}
		if (item.object != nullptr)
		{
			if (!object_casts_shadow(item.object->display_id))
			{
				return false; // decals, building parts and flat walk-on structures cast none
			}
			world_x = item.object->tile_x * tile_pixels + tile_pixels / 2.0;
			world_y = item.object->tile_y * tile_pixels + tile_pixels / 2.0;
			return true;
		}
		if (item.entity != nullptr)
		{
			const world_point center = entity_render_center(*item.entity, extra_seconds, tile_pixels);
			world_x = center.x;
			world_y = center.y;
			return true;
		}
		return false;
	}

	void in_game_screen::gather_object_lights()
	{
		// Object-mounted lights (light_emitters.json - lamp posts, wall torches). The DATA survived the reset
		// untouched; only the drawing went. What changed is that a lamp now DECLARES itself as one emitter
		// rather than drawing its own floor pool, source halo and flame core through three bespoke passes -
		// "relatively what we had before, but better" is mostly this: one declaration instead of three draws.
		//
		// Positions are WORLD pixels, never screen. The field is world-anchored and the controller sorts by
		// depth, so a camera-relative position would be meaningless to both of them.
		//
		// THROWING THE SWITCH. An object's light is ON or OFF, never a brightness that tracks the hour (user,
		// 2026-07-29: "light emissions on objects should have an on and off switch, regardless of the day or
		// night time"). It used to ride the night ramp, which meant every lamp in town swelled in unison over
		// minutes - an effect being animated, rather than dusk arriving and somebody lighting the lamps.
		//
		// NIGHTFALL is what throws it, and that is all this block is: the switch's current source, not part of
		// what being lit means. It reads the night RAMP rather than a clock hour so it keeps tracking whatever
		// the sky does - a longer cycle, a server retune, an eclipse later - without a second definition of
		// "dark" to keep in step with the first. Nothing downstream knows the hour was involved, so a quest, a
		// server order or a player could throw the same switch later without an emitter changing.
		//
		// The two thresholds are HYSTERESIS, not a typo. The sky clock is server-driven and correctable, and a
		// checkpoint that nudged the time back across a single threshold would blink every lamp in the world
		// off and on - far more noticeable than the fade this replaces. Once lit they stay lit until the night
		// has clearly receded.
		constexpr double lamp_light_night = 0.35; // dark enough that the lamps are struck
		constexpr double lamp_douse_night = 0.28; // and light enough, again, that they are put out
		const double night = 1.0 - m_light.time_strength();
		m_object_lights_on = m_object_lights_on ? night > lamp_douse_night : night >= lamp_light_night;
		if (!m_object_lights_on)
		{
			return;
		}
		for (const auto& [object_id, object] : m_map_objects)
		{
			const light_emitters::object_lights* lights = light_emitters::find(object.display_id);
			if (lights == nullptr)
			{
				continue;
			}
			const game::object_sheet_cell cell = game::object_sheet_cell_of(object.display_id);
			const hb::shared::sprite_sheet::sprite_frame frame =
				m_context.object_sprites[cell.sprite].get_frame(cell.frame);
			// the art's top-left = tile anchor + the frame's own pivot; the emitter and the authored pool
			// centre are both art-local from there
			const double art_left = object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x;
			const double art_top = object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y;
			for (const light_emitters::light_source_def& light : lights->sources)
			{
				light_emitter emitter;
				emitter.world_x = art_left + light.ambient_x;
				emitter.world_y = art_top + light.ambient_y;
				// how far the flame sits above the pool it casts - the authored gap between the emitter and
				// its ground centre, which is what a lamp's shadow length is derived from
				emitter.height = static_cast<double>(light.ambient_y - light.y);
				// A multi-tile object still sorts on its own tile, so all of its heads share one depth. That
				// is correct: they are one lamp post, and splitting them would let a sprite pass BETWEEN two
				// lanterns of the same post.
				emitter.depth_tile_y = object.tile_y;
				emitter.depth_tile_x = object.tile_x;
				emitter.shape = light_shape::radial;
				// BOTH axes. The pool is authored as an ellipse (15 x 7.5 tiles for the glass post) because it
				// lies on the ground and the ground is seen at an angle; taking only the x radius drew it as a
				// 15-tile CIRCLE - twice the area, and washing the street rather than pooling on it.
				emitter.radius = light.ambient_radius_x;
				emitter.radius_y = light.ambient_radius_y;
				emitter.tint = light.tint;
				// The emitter's ACTUAL strength - how much of it each tier spends is that tier's business.
				// Scaling it here was a mistake worth recording: the pool wanted halving, so it was halved
				// HERE, and the visible-source core silently inherited the halved value and drew at half the
				// alpha it was designed for. Tiers take their own share at their own draw.
				// no night term: a lit lamp burns at its authored brightness whatever the sky is doing, and
				// the switch above is the only thing that decides whether it burns at all. Multiplying by
				// the ramp here is exactly what made a lamp a dimmer rather than a light with a switch.
				emitter.intensity = light.brightness;
				emitter.visible_source = true; // there is a flame in the glass, and it should show
				// THE FITTING, not just the flame: which way it throws, how tight its own glow is, and how it
				// sways. All authored, all optional, all defaulting to what a bare flame did before.
				emitter.cone_degrees = light.cone_degrees;
				emitter.cone_facing_degrees = light.cone_facing_degrees;
				emitter.cone_softness = light.cone_softness;
				emitter.halo_radius = light.halo_radius;
				if (light.halo_tint_authored)
				{
					emitter.halo_tint = light.halo_tint;
				}
				// THE FLAME GUTTERS. The emitter itself does NOT move - every one of these fittings is fixed to
				// a post or a wall and none of them swing (user). What varies is the light: a flame burns a
				// little brighter and dimmer, and the direction it favours drifts a little around its aim.
				//
				// Phase-shifted by the lamp's own position so a row of torches burns out of step instead of
				// pulsing in unison, which is what would read as an animation rather than as fire. The two
				// halves take DIFFERENT phases too - a flame that dimmed exactly as it leaned would look
				// mechanical, where the real thing does both independently.
				if (light.flicker > 0.0f || light.flicker_sway_degrees > 0.0f)
				{
					const double t = m_ambient_life_seconds / light.flicker_seconds;
					const double seed = emitter.world_x * 0.017 + emitter.world_y * 0.011;
					// BRIGHTNESS ONLY - see light_emitter::flicker_scale. Multiplying `intensity` here is what
					// made the beam's quantised plateau hop rungs and the pool appear to change size.
					emitter.flicker_scale = static_cast<float>(1.0 + light.flicker * flame_noise(t + seed));
					emitter.cone_facing_degrees += static_cast<float>(
						light.flicker_sway_degrees * flame_noise(t * 0.83 + seed + flame_sway_phase));
				}
				m_lights.push(emitter);
			}
		}
	}

	void in_game_screen::gather_status_lights(double extra_seconds)
	{
		// A TREATED BODY THAT SHINES (user, 2026-09-10, confirming that the light layer swallows Berserk at night:
		// "It might be wise to actually add a light source to the berserk effect so it shines through"). The glow
		// is drawn in the world pass and the light layer then multiplies the whole frame, so at night the glow is
		// darkened along with the body under it and no strength can push it past the dark. An emitter raises that
		// ceiling where the body stands: the pool lifts the night round the berserker and the glow reads on top.
		// By day the sun has already filled the light layer to the top, so the pool adds nothing.
		//
		// AN EMITTER LIKE EVERY OTHER, declared to the one list: no bespoke pass and no compositing rules of its
		// own. It rides the body's FADE (status_overlay_fade::light), so only the light of the record that wins its
		// LAYER shines, and it blooms on and ebbs off with the glow, its intensity scaled by the same level.
		// BOTH LAYERS ARE ASKED (spells.md 4.76), which is what lets an invisible berserker's pool shine: Berserk
		// wins the treatment layer under Invisibility's veil. The veil does not dim the pool - it lights the ground
		// round the body, not the body - so at night the faint glow still has the light it needs to read.
		//
		// EVERY BODY IS WALKED - other players, creatures and the local player alike - so every observer sees it.
		//
		// THE FLAGS ARE THE CONTRACT, stated rather than implied:
		//   produces_shadows false - a glow round a body lights it; nothing should fall from it, and a light that
		//                            walks with a player would swing every nearby shadow as they moved.
		//   occludable true        - the pool takes the depth compare at the body's own row, so something standing
		//                            IN FRONT of the berserker is not lit from behind - the reason the stamp exists.
		//   weather_dimmed false   - it is not in the sky; an overcast does not reach it.
		//   hard_edged false       - a soft wash with no rim; a hardened falloff would draw a disc round the body.
		// The pool is centred `lift` px UP the body rather than at the feet, because the ellipse lies flat on the
		// screen and a pool at the feet lights the boots and leaves the face dark - but it still COMPARES at the
		// foot's row (depth_row_override), which is where the body stands in the sort.
		//
		// Phase-shifted by entity id, as the lamps are by position, so two berserkers side by side do not breathe
		// in unison.
		constexpr double flicker_phase_per_id = 0.37;
		//
		// A RETIRED CORPSE'S FADE DOES REACH IT (spells.md 4.79). The veil must not dim the pool - that light is the
		// ground's - but a body dissolving away takes its light with it, or the last thing on the tile would be a
		// pool round nothing. It matters only for a status that survives death, and none does today.
		const auto push_status_light = [&](const game::entity& subject, const status_overlay_fade& fade,
		                                   std::uint8_t corpse_alpha)
		{
			const status_light& light = fade.light;
			if (!light.enabled || fade.level <= 0.0f || corpse_alpha == 0)
			{
				return;
			}
			const world_point foot = entity_render_center(subject, extra_seconds, tile_pixels);
			light_emitter emitter;
			emitter.world_x = foot.x;
			emitter.world_y = foot.y - light.lift;
			emitter.depth_row_override = foot.y / tile_pixels;
			emitter.depth_tile_y = subject.tile_y();
			emitter.depth_tile_x = subject.tile_x();
			emitter.shape = light_shape::radial;
			emitter.radius = light.radius;
			emitter.radius_y = light.radius_y;
			emitter.tint = light.tint;
			emitter.intensity = static_cast<float>(light.intensity * static_cast<double>(fade.level) *
			                                       (static_cast<double>(corpse_alpha) / entity_opaque_alpha));
			if (light.flicker > 0.0)
			{
				// BRIGHTNESS ONLY - light_emitter::flicker_scale, never `intensity`, exactly as the lamps do it
				const double phase = static_cast<double>(subject.id()) * flicker_phase_per_id;
				emitter.flicker_scale = static_cast<float>(
					1.0 + light.flicker * flame_noise(m_ambient_life_seconds / light.flicker_seconds + phase));
			}
			emitter.produces_shadows = false;
			emitter.occludable = true;
			emitter.weather_dimmed = false;
			emitter.hard_edged = false;
			m_lights.push(emitter);
		};
		for (const auto& remote : m_remote_entities)
		{
			if (remote.second.sim != nullptr)
			{
				const std::uint8_t corpse_alpha = corpse_alpha_of(remote.second.fade_elapsed);
				push_status_light(*remote.second.sim, remote.second.status_fade, corpse_alpha);
				push_status_light(*remote.second.sim, remote.second.status_veil_fade, corpse_alpha);
			}
		}
		// the local body is never a retired corpse - it holds its dying pose until the revive warp
		push_status_light(m_player, m_player_status_fade, entity_opaque_alpha);
		push_status_light(m_player, m_player_status_veil_fade, entity_opaque_alpha);
	}

	void in_game_screen::gather_firefly_lights(double extra_seconds)
	{
		// FIREFLIES EMIT. They have been DRAWN since long before the lighting rework - a bright head and a
		// short trail, in the object pass - but they have thrown no light since the reset deleted every
		// bespoke emitter, so the swarm was a handful of bright motes over a tree that stayed dark.
		//
		// A bug rides the NIGHT RAMP and not the lamp switch. A lamp is a fitting somebody lights, which is
		// why it snaps on with hysteresis; a firefly is an animal that comes out as the light goes, and its
		// drawn form already blends across this same curve.
		const double night = 1.0 - m_light.time_strength();
		if (night <= firefly_light_night_floor)
		{
			return;
		}
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		// view_w / view_h, not view_width / view_height: those two names are already taken at file scope by the
		// 640x480 AUTHORING constants, and the camera's are the ZOOMED pixel extents - a different number, not
		// a synonym. Shadowing them compiled and behaved correctly, but it put a reader two lines of context
		// away from silently reading 640 here, and it is the only warning this file's own code raises. Every
		// other camera-extent local in this file is spelled view_w / view_h for exactly that reason.
		const int view_w = m_camera.view_width();
		const int view_h = m_camera.view_height();
		for (const auto& [object_id, object] : m_map_objects)
		{
			if (!object_is_tree(object.display_id))
			{
				continue;
			}
			// CULLED TO THE VIEW, unlike the lamps above, and it has to be: lamps are sparse enough that
			// pushing every streamed one costs nothing, where trees are not - a wood would put hundreds of
			// emitters into the field for bugs nobody can see.
			const int anchor_x = origin_x + object.tile_x * tile_pixels - object_anchor_offset;
			const int anchor_y = origin_y + object.tile_y * tile_pixels - object_anchor_offset;
			if (anchor_x < -firefly_cull_margin || anchor_x > view_w + firefly_cull_margin
			    || anchor_y < -firefly_cull_margin || anchor_y > view_h + firefly_cull_margin)
			{
				continue;
			}
			const game::object_sheet_cell cell = game::object_sheet_cell_of(object.display_id);
			const hb::shared::sprite_sheet::sprite_frame frame =
				m_context.object_sprites[cell.sprite].get_frame(cell.frame);
			// the SAME phase and clock the drawn bugs use, so the light is on the bug rather than near it -
			// this is the whole point of fireflies::evaluate being a pure function of (tree, bug, time)
			const double tree_phase =
				object.tile_x * tree_phase_per_tile_x + object.tile_y * tree_phase_per_tile_y;
			const double art_left = object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x;
			const double art_top = object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y;
			const double time = m_ambient_life_seconds + extra_seconds;
			const int bug_count = fireflies::count_for(frame.width);
			for (int bug = 0; bug < bug_count; ++bug)
			{
				const fireflies::spot head =
					fireflies::evaluate(tree_phase, bug, time, frame.width, frame.height);
				// a bug spends most of its cycle dim (the blink is a cubed sine); below this it is not worth
				// an emitter, which is what keeps a wood affordable
				if (head.brightness < firefly_light_blink_floor)
				{
					continue;
				}
				light_emitter emitter;
				emitter.world_x = art_left + head.x;
				emitter.world_y = art_top + head.y;
				emitter.depth_tile_y = object.tile_y;
				emitter.depth_tile_x = object.tile_x;
				// A BUG SORTS AS ITS OWN SUB-TILE POSITION (user), which is what makes its own tree swallow
				// it and let it go again. The orbit carries the bug toward and away from the viewer, so its
				// depth is a FRACTION of a row either side of the trunk it circles - and the stamp has
				// carried a fractional row since the day the whole-row version made occlusion snap. Behind
				// the trunk the canopy takes the glow, in front of it the canopy does not, and the swing
				// between is continuous because the number is.
				//
				// So the bug declares where it is and the depth compare decides what that means. Nothing here
				// knows what a canopy is.
				//
				// CENTRED ON THE TREE'S OWN STAMPED ROW, which is now tile_y + half a row. The orbit has to
				// cross from behind the trunk to in front of it at exactly the row the trunk is stamped at -
				// fireflies::evaluate puts that crossing at depth_offset == 0, the same instant the drawn bug
				// swaps sides (its in_front is sin(angle) > 0) - so this term tracks whatever the stamp uses
				// for an object. It was the bare tile_y, and it was correct while draw_world_depth wrote
				// objects at the bare tile_y too; that pass moved onto the tile CENTRE (depth_tile_center_row,
				// so entities and objects finally share one origin) and this had to move with it, or every
				// bug would read as half a row behind the tree it circles and spend most of its orbit in the
				// canopy's shadow.
				//
				// depth_row_override is a std::optional<double>: assigning a plain double engages it, which is
				// the point of the type - it used to be a double whose "unset" was any negative value, and
				// depth_offset reaches -0.55 rows, so on a row-0 tree the far half of every orbit wrote a
				// meaningful row that the reader threw away as unset.
				emitter.depth_row_override = object.tile_y + depth_tile_center_row
				    + static_cast<double>(head.depth_offset) / tile_pixels;
				emitter.shape = light_shape::radial;
				emitter.radius = firefly_light_radius;
				emitter.radius_y = firefly_light_radius; // round: it hangs in the air, it is not a ground pool
				emitter.tint = firefly_night_color;
				// brightness follows the blink the drawn bug is already doing, and fades out with the night
				emitter.intensity =
					static_cast<float>(firefly_light_intensity * head.brightness * std::min(1.0, night));
				emitter.visible_source = false; // the ember itself is drawn in the object pass, not here
				m_lights.push(emitter);
			}
		}
	}

	void in_game_screen::build_draw_items(double extra_seconds)
	{
		const int player_x = m_player.tile_x();
		const int player_y = m_player.tile_y();
		const int radius_squared = m_object_render_radius_tiles * m_object_render_radius_tiles;

		// draw_item and the sort rule now live in the header - the list is shared by the shadow pass and the
		// sprite pass, which is the whole reason it stopped being a local. The tie values themselves moved to
		// file scope when the overhead status aura needed the air tie too (see the constants there).
		constexpr int streak_draw_tie = air_draw_tie; // a streak draws after the object/entity on its tile
		std::vector<draw_item>& items = m_draw_items;
		items.clear(); // keeps the capacity: the steady state allocates nothing
		items.reserve(m_map_objects.size() + m_remote_entities.size() + 1);

		for (const auto& entry : m_map_objects)
		{
			const map_object& object = entry.second;
			const int offset_x = object.tile_x - player_x;
			const int offset_y = object.tile_y - player_y;
			if (offset_x * offset_x + offset_y * offset_y > radius_squared)
			{
				continue; // outside the object render radius
			}
			items.push_back({live_draw_band, object.tile_y, object.tile_x, 0, &object, nullptr});
		}
		// ILLUSION'S APPEARANCE SWAP, resolved once for the frame (world.db 0106 `masks_identity`;
		// working/reference/original/Client/Game.cpp:2097-2106). Read here rather than per entity because it is a
		// property of the VIEWER, not of the thing being drawn - it cannot differ between two entities in one
		// frame, and local_status_flag_active walks the local status set on every call.
		const bool mask_identity = illusion_masks_identity();
		std::size_t disguise_slot = 0;
		for (const auto& remote : m_remote_entities)
		{
			const game::entity& other = *remote.second.sim;
			// A CORPSE JOINS THE BAND UNDER EVERYTHING (draw_item, header). `dead` is the marker, not the
			// fade clock: fade_elapsed only starts once the SERVER retires the body, so a player killed and
			// left lying - the case the report was shot from - holds its dying pose with no fade running at
			// all. `dead` is set on every path a body arrives by (the killing attack_event, an entity_status
			// the observer catches up on, and an entity_appeared already flagged dead) and cleared on revive.
			items.push_back({remote.second.dead ? corpse_draw_band : live_draw_band, other.tile_y(),
			                 other.tile_x(), 1, nullptr, &other, remote.second.is_creature,
			                 remote.second.fade_elapsed});
			// the status TINT rides on the body's own renderable (unlike the aura, which is a renderable of
			// its own at tie 0): it draws over the sprite, so it belongs to the sprite's draw. Read, never
			// resolved, here - update() advanced both layers' fades once for the whole frame.
			resolve_status_body(items.back(), remote.second.status_fade, remote.second.status_veil_fade);
			// EVERY OTHER PLAYER WEARS YOUR FACE. 1999 gated the substitution on
			// `strcmp(_tmp_cName, m_cPlayerName) != 0 && _tmp_sOwnerType < 10` - "not me, and a player" - and
			// owner type 10 is where GetNpcName's table STARTS (Game.cpp:30008, case 10 = Slime), so `< 10`
			// is exactly "is a player". CREATURES ARE EXCLUDED, which is also the user's own wording for the
			// spell ("makes other players look like the affected user"): a cyclops redrawn as a human would
			// not be a disguise, it would be a different monster.
			//
			// "NOT ME" NEEDS NO TEST HERE. m_remote_entities holds only OTHER entities - the local body is
			// pushed separately below - so the viewer keeps their own appearance for free, where 1999 had to
			// compare names for it.
			//
			// A CORPSE IS DISGUISED TOO. 1999 swapped on the drawn tile with no regard for the dying pose,
			// and the reason survives the port: a body on the ground is exactly as identifying as a standing
			// one, and leaving corpses honest would let a victim read the field by counting the dead.
			if (mask_identity && !remote.second.is_creature)
			{
				items.back().entity =
					disguised_body(static_cast<const game::player&>(other), disguise_slot);
				items.back().disguised = true;
				++disguise_slot;
			}
		}
		// the local body follows the same rule - m_player_dead is its own dead marker (mark_local_player_dead
		// sets it; the revive warp clears it)
		items.push_back({m_player_dead ? corpse_draw_band : live_draw_band, m_player.tile_y(),
		                 m_player.tile_x(), 1, nullptr, &m_player});
		resolve_status_body(items.back(), m_player_status_fade, m_player_status_veil_fade);
		// STATUS AURAS, one renderable per drawn status per entity. They are gathered here rather than drawn
		// with the body because each needs a tie of its OWN: a ground aura takes tie 0 - the ground/decal
		// layer an entity (tie 1) stands in FRONT of - which is what puts the ring under the player's feet
		// instead of over the character, while an overhead one takes the air tie so the cloud covers the head
		// it sits on. push_status_auras picks per status.
		m_status_auras.clear();
		m_status_statics.clear();
		for (const auto& remote : m_remote_entities)
		{
			if (remote.second.sim == nullptr)
			{
				continue;
			}
			// HOW MUCH OF THE BODY IS THERE for its rings and sparks (spells.md 4.79): the veil's alpha, exactly as the
			// veil scales the body's treatment, times a retired corpse's fade
			const std::uint8_t fade_alpha = static_cast<std::uint8_t>(
				(static_cast<int>(status_body_alpha_of(remote.second.status_veil_fade)) *
				 static_cast<int>(corpse_alpha_of(remote.second.fade_elapsed))) /
				static_cast<int>(entity_opaque_alpha));
			push_status_auras(*remote.second.sim, !remote.second.is_creature, remote.second.statuses,
			                  remote.second.dead ? corpse_draw_band : live_draw_band, fade_alpha, items);
		}
		push_status_auras(m_player, true, m_player_statuses, m_player_dead ? corpse_draw_band : live_draw_band,
		                  status_body_alpha_of(m_player_status_veil_fade), items);
		// ground items: only the TOP (highest z) item per tile is drawn; the rest are buried under it. tie 0
		// (like a ground decal) so an entity (tie 1) on the same tile stands in front of it.
		std::unordered_map<std::uint32_t, const ground_item*> ground_tops; // packed (x<<16|y) -> top item
		for (const auto& entry : m_ground_items)
		{
			const ground_item& gi = entry.second;
			const int offset_x = gi.tile_x - player_x;
			const int offset_y = gi.tile_y - player_y;
			if (offset_x * offset_x + offset_y * offset_y > radius_squared)
			{
				continue; // outside the object render radius
			}
			const std::uint32_t key = pack_tile(gi.tile_x, gi.tile_y);
			const auto found = ground_tops.find(key);
			if (found == ground_tops.end() || gi.z > found->second->z)
			{
				ground_tops[key] = &gi;
			}
		}
		for (const auto& [key, gi] : ground_tops)
		{
			draw_item d;
			d.tile_y = gi->tile_y;
			d.tile_x = gi->tile_x;
			d.tie = ground_draw_tie;
			d.ground = gi;
			items.push_back(d);
		}
		// falling rain streaks: each is keyed by the WORLD point it lands on, converted to that tile, so
		// draw_falling_streak interleaves with the objects/entities above by depth (a drop in front of a
		// prop draws over it, one behind is occluded). The ground splashes stay under everything, drawn
		// already in draw_ground_splashes; only the airborne streaks join this sorted pass.
		const std::size_t streak_count = m_weather.falling_streak_count();
		for (std::size_t s = 0; s < streak_count; ++s)
		{
			float impact_world_x = 0.0f;
			float impact_world_y = 0.0f;
			if (!m_weather.falling_streak_impact(s, impact_world_x, impact_world_y))
			{
				continue;
			}
			draw_item d;
			d.tile_y = static_cast<int>(std::floor(impact_world_y / tile_pixels));
			d.tile_x = static_cast<int>(std::floor(impact_world_x / tile_pixels));
			d.tie = streak_draw_tie;
			d.streak_index = static_cast<int>(s);
			items.push_back(d);
		}
		// live effect-preview instances and spell projectiles/impacts: each joins the sorted pass keyed by the
		// tile under its current world point, so an effect is occluded by nearer objects and draws over farther
		// ones (a bolt passes behind a tree one row ahead) instead of drawing as a flat overlay on top.
		for (std::size_t e = 0; e < m_effects.world_sprite_count(); ++e)
		{
			double world_x = 0.0;
			double world_y = 0.0;
			m_effects.world_sprite_anchor(e, world_x, world_y);
			draw_item d;
			d.tile_y = static_cast<int>(std::floor(world_y / tile_pixels));
			d.tile_x = static_cast<int>(std::floor(world_x / tile_pixels));
			// a ground-level instance sorts with the decals (tie 0) so the entity standing on the tile draws
			// IN FRONT of it - an effect at a caster's own feet must not cover the caster
			d.tie = m_effects.world_sprite_ground_level(e) ? ground_draw_tie : air_draw_tie;
			d.effect_index = static_cast<int>(e);
			items.push_back(d);
		}
		for (std::size_t s = 0; s < m_spells.world_sprite_count(); ++s)
		{
			double world_x = 0.0;
			double world_y = 0.0;
			m_spells.world_sprite_anchor(s, world_x, world_y);
			draw_item d;
			d.tile_y = static_cast<int>(std::floor(world_y / tile_pixels));
			d.tile_x = static_cast<int>(std::floor(world_x / tile_pixels));
			d.tie = air_draw_tie;
			d.spell_index = static_cast<int>(s);
			d.layer_order = m_spells.world_sprite_order(s);
			items.push_back(d);
		}

		// layer_order is an EXPLICIT key, not a reliance on sort stability. Co-located spell layers share
		// tile_y/tile_x/tie, and with mixed blends their order is visible - an opaque layer swapping above and
		// below its additive siblings flickers (the four-layer worm-bite found this). Push order alone does
		// not encode it: a volley pushes shot-major, so layers interleave by shot, and a one_per_tile refresh
		// reuses an existing slot while its siblings append. Sorting on the authored index fixes both.
		// Still stable, so equal-order items (everything that is not a spell layer) keep their gather order.
		//
		// draw_band leads, and it is the ONLY key that outranks the row: a dead entity draws behind every
		// other renderable in the pass, on any row (user rule). Corpses still sort against EACH OTHER by
		// row inside their own band, and the depth stamp and the shadow field walk this same list in this
		// same order, so all three passes agree without either of them learning what a corpse is.
		std::ranges::stable_sort(items, [](const draw_item& a, const draw_item& b)
		{
			if (a.draw_band != b.draw_band) return a.draw_band < b.draw_band;
			if (a.tile_y != b.tile_y) return a.tile_y < b.tile_y;
			if (a.tile_x != b.tile_x) return a.tile_x < b.tile_x;
			if (a.tie != b.tie) return a.tie < b.tie;
			return a.layer_order < b.layer_order;
		});

		// RESOLVE EACH PLAYER'S WORN GEAR ONCE, for the same reason the shadow claim below is resolved once:
		// three passes read it now. It used to be built inside the sprite pass, which was fine while the
		// sprite pass was the only reader - but the DEPTH STAMP runs before it and needs the same list, so a
		// list that only exists inside the later pass cannot be reached from the earlier one. Building it
		// twice would mean re-walking item_catalog and reallocating a second time per player per frame.
		//
		// The pool reuses its vectors: clear() keeps capacity, so a screen full of players settles into
		// allocating nothing here after the first frame that holds them.
		std::size_t worn_slot = 0;
		for (draw_item& item : items)
		{
			if (item.entity == nullptr || item.is_creature)
			{
				continue; // only a player wears anything separable from its own art
			}
			const std::vector<panel_item>* equipped = nullptr;
			// THE DISGUISE BRANCH COMES FIRST, and it has to: a stand-in body keeps the real player's id (the
			// pose was copied wholesale), so the lookup below would find them and hand back the very gear the
			// swap exists to hide - a crowd with your face wearing their own armour. 1999 had this for free,
			// because its four packed appearance values WERE the equipment; ours are two systems and both
			// halves have to be replaced.
			//
			// LIVE, like the look - see disguised_body for why we do not snapshot. A victim who swaps armour
			// mid-illusion re-dresses the whole crowd on the next frame.
			if (item.disguised || item.entity == &m_player)
			{
				equipped = &m_equipped_items;
			}
			else if (const auto found = m_remote_entities.find(item.entity->id());
			         found != m_remote_entities.end())
			{
				equipped = &found->second.worn;
			}
			if (equipped == nullptr || equipped->empty())
			{
				continue;
			}
			if (worn_slot >= m_worn_pool.size())
			{
				m_worn_pool.emplace_back();
			}
			m_worn_pool[worn_slot] = build_worn(*equipped);
			if (m_worn_pool[worn_slot].empty())
			{
				continue; // every piece resolved to no model - leave worn_index at -1 and reuse the slot
			}
			item.worn_index = static_cast<int>(worn_slot);
			++worn_slot;
		}

		// Resolve each caster's shadow ONCE - which light wins it, and the projection that light gives. It
		// happens here rather than in the shadow pass because that pass now runs once per LIGHT SOURCE (a
		// light's shadows have to mask that light's own pool), so scoring every emitter against every caster
		// inside it would compute the same answer a dozen times per frame.
		if (m_context.graphics.shadow != shadow_mode::off)
		{
			for (draw_item& item : items)
			{
				double caster_x = 0.0;
				double caster_y = 0.0;
				if (!caster_world_point(item, extra_seconds, caster_x, caster_y))
				{
					continue; // casts nothing - shadow_cast keeps its zero strength
				}
				const shadow_claim claim = shadow_claim_at(caster_x, caster_y);
				item.shadow_source = claim.source;
				item.shadow_cast = claim.projection;
			}
		}
	}

	//=============================================================================
	// STATUS AURAS (.claude/design/plans/spells.md 4.39, spell_rendering.md D.4)
	//
	// The 1999 successor's idiom, copied deliberately: CheckActiveAura is stateless - no instance, no
	// registry, no lifetime - and blits at the entity's CURRENT position from a global frame counter. Three
	// consequences fall out of that shape rather than being handled:
	//
	//   - it follows a walking entity for free, because there is nothing to move;
	//   - warp, death and leaving view need no code at all, because the status set is a field of the entity
	//     record and dies with it (the aura leak D.4 exists to design out cannot happen);
	//   - it loops for as long as the server says the status is on, with no "loop until stopped" lifetime
	//     to invent - the only thing that ends it is the next entity_status_effects.
	//
	// The counter being GLOBAL is also deliberate: ten shielded players pulse in unison, which reads as one
	// status rather than ten and costs nothing.
	//=============================================================================

	const in_game_screen::status_aura_art* in_game_screen::aura_art_of(const std::string& display_id,
	                                                                   std::string_view& out_key)
	{
		if (const auto found = m_status_aura_art.find(display_id); found != m_status_aura_art.end())
		{
			out_key = found->first;
			// frame_count 0 is the NEGATIVE memo (see below) - a key effects.json does not carry, remembered
			// so the failed lookup and its warning happen once rather than sixty times a second
			return found->second.frame_count > 0 ? &found->second : nullptr;
		}
		// FIRST SIGHT OF THIS AURA. Everything about it is read out of effects.json exactly once - the frame
		// window, the pace and the blend - because every one of those lookups is keyed by string and
		// allocates, and this would otherwise run per aura per entity per frame.
		status_aura_art art;
		int frame_start = -1;
		int frame_count = -1;
		m_effects.window_of(display_id, frame_start, frame_count);
		if (frame_start < 0 || frame_count <= 0)
		{
			// effects.json does not carry this key. Draw nothing rather than guess at a sheet - but SAY SO
			// once: a status whose art key is mis-authored is otherwise indistinguishable on screen from a
			// status that correctly has no aura, and that is exactly the silent-content failure to avoid.
			hb::log::warning("status aura: no effect '{}' in effects.json - that status draws no aura",
			                 display_id);
			art.frame_count = 0;
			const auto refused = m_status_aura_art.emplace(display_id, art);
			out_key = refused.first->first;
			return nullptr;
		}
		art.frame_start = frame_start;
		art.frame_count = frame_count;
		art.frame_ms = std::max(1.0, m_effects.frame_ms(display_id));
		art.blend = m_effects.default_blend(display_id);
		// The sheet itself, loaded once. preload_lights already pulled in every effect that authors a light
		// block (which today is every aura sheet), but an aura on an unlit sheet would otherwise never draw:
		// draw_frame is a silent no-op for art that was never loaded.
		m_effects.preload(display_id, m_context.target, m_context.archives);
		// WHERE IT SITS, and it is a FLOOR rather than a re-placement: a sheet whose ink already reaches the
		// ground line keeps its authored height exactly, and only one that floats entirely above it is pulled
		// down onto it. Measured here, once, for the same reason the frame window is - it walks the sheet's
		// frame table, and this function is the only place that is not per aura per entity per frame.
		//
		// WHY A FLOOR AND NOT AN ALIGNMENT. These pivots are 1999's, recovered verbatim, and the original
		// applied a SECOND per-sheet offset on top of them at aura draw time (CheckActiveAura,
		// working/reference/original/Client/Game.cpp:42095). Deriving that offset beats transcribing it, and the
		// original's own numbers are what says so - measured against all three sheets it names, the floor
		// lands the ring within a few pixels of where 1999 put it (.claude/design/plans/spells.md 4.43).
		//
		// A FLOOR rather than an alignment because the two are not the same claim. An alignment asserts where
		// every aura belongs and would sink a sheet that already reaches the ground; a floor asserts only that
		// no aura may hover entirely ABOVE the tile its owner stands on, which is the one thing that is always
		// wrong. So a sheet authored to stand on the ground keeps its height untouched and a sheet that floats
		// is pulled down to it - which is exactly the split the reported fault had: summon_swirl's ink ran
		// -65..-18, never reaching the ground at all, and read as the "one tile up, behind the player" the
		// user saw on Arrow Protection.
		int ink_top = 0;
		int ink_bottom = 0;
		if (m_effects.frame_extent_y(display_id, art.frame_start, art.frame_count, ink_top, ink_bottom))
		{
			art.ink_bottom = ink_bottom;
			art.ground_offset_y = std::max(0, aura_ground_line - ink_bottom);
			hb::log::debug("status aura '{}': ink {}..{} in anchor space, ground offset +{}", display_id,
			               ink_top, ink_bottom, art.ground_offset_y);
		}
		// AND WHERE IT SITS ACROSS, which the ground line alone could never fix: the floor above solved one
		// axis and left every sheet exactly where its pivots put it horizontally, which for two of these three
		// is a long way off to the left of the entity. Same method as the floor - derive it, then check the
		// derivation against the numbers 1999 authored by hand (CheckActiveAura,
		// working/reference/original/Client/Game.cpp:42095, which adds a per-sheet (x, y) to the SAME anchor our
		// entity_render_center is):
		//
		//   sheet          ink x, anchor space   derived   1999's authored x
		//   fire_ring         -100 .. -51          +75            +75
		//   spin_slash        -120 .. -81         +100           +101
		//   summon_swirl       -22 ..  21           +0             +0
		//
		// Three sheets, and the worst disagreement is a single pixel - so the rule IS what the original was
		// doing by hand, and summon_swirl is the control that proves it: the one sheet 1999 gave no x offset
		// is the one this derives nothing for, and it is the one the user confirmed already looked right.
		// (Truncating division, deliberately: it lands 75/100/0 against 75/101/0, where rounding away from
		// zero would land 76/101/1 and miss two of the three instead of one.)
		int ink_left = 0;
		int ink_right = 0;
		if (m_effects.frame_extent_x(display_id, art.frame_start, art.frame_count, ink_left, ink_right))
		{
			art.center_offset_x = -(ink_left + ink_right) / aura_center_divisor;
			hb::log::debug("status aura '{}': ink {}..{} across in anchor space, centre offset {:+}", display_id,
			               ink_left, ink_right, art.center_offset_x);
		}
		const auto inserted = m_status_aura_art.emplace(display_id, art);
		out_key = inserted.first->first;
		return &inserted.first->second;
	}

	void in_game_screen::push_status_auras(const hb::shared::game::entity& subject, bool is_player,
	                                       std::span<const hb::shared::net::active_status_entry> statuses,
	                                       int band, std::uint8_t fade_alpha, std::vector<draw_item>& items)
	{
		for (const hb::shared::net::active_status_entry& live : statuses)
		{
			// THE WHOLE REASON THE STATUS CACHE EXISTS. entity_status_effects carries a bare integer; only
			// the cache can say what it is, and a miss means the resource has not been delivered yet - so
			// nothing is drawn rather than a guessed sheet.
			const hb::shared::net::status_effect_cache_row* row = m_context.content.status_effect_of(
				live.status_effect_id);
			if (row == nullptr)
			{
				continue; // unknown to the cache - the resource has not been delivered yet
			}
			// THE AUTHORED PRESENTATION, read from data/statuses.json by the SAME internal_name the tint and
			// the loc strings use. It is looked up BEFORE the sheet is chosen rather than after, because it
			// can now decide WHICH sheet as well as where that sheet hangs.
			const status_overlay* authored = m_status_overlays.find(row->internal_name);
			// STATIC ELECTRICITY rides the same record and is gathered in this same walk rather than a second pass
			// over the status set - but it is not an aura and takes no draw_item: it draws after the light layer
			// (draw_status_statics). A corpse carries none; a body that has stopped moving has stopped crackling.
			if (authored != nullptr && authored->has_static && band != corpse_draw_band)
			{
				m_status_statics.push_back(status_static_draw{&subject, is_player, &authored->static_charge,
				                                              static_cast<double>(fade_alpha) / entity_opaque_alpha});
			}
			// THE SERVER'S SHEET WINS AND THE CLIENT'S ONLY FILLS A BLANK - see status_overlay::aura_effect.
			// `status_effects.display_id` stays authoritative: an authored sheet is consulted ONLY where that
			// column is empty, so no client record can ever move an aura the server named. It exists because
			// SQL deliberately seeded five statuses blank and recorded that picking a sheet for them was a
			// client question (spells.md 4.53), and this is the line where the client answers it.
			const std::string& sheet_id = !row->display_id.empty() ? row->display_id
			                              : authored != nullptr   ? authored->aura_effect
			                                                      : row->display_id;
			if (sheet_id.empty())
			{
				continue; // a status that authors no aura on either side - still the common case
			}
			std::string_view key;
			const status_aura_art* art = aura_art_of(sheet_id, key);
			if (art == nullptr)
			{
				continue;
			}
			// GROUND, OVERHEAD OR BODY. A status with no record is ground, so nothing that already worked
			// moves. GROUND and BODY resolve to the SAME position and differ only in the tie below - see
			// status_aura_anchor.
			const status_aura_anchor anchor = authored != nullptr ? authored->aura_anchor
			                                                     : status_aura_anchor::ground;
			const bool overhead = anchor == status_aura_anchor::overhead;
			const bool over_entity = anchor != status_aura_anchor::ground;
			draw_item d;
			d.draw_band = band; // the body's own plane, so the ring never floats out from under a corpse
			d.tile_y = subject.tile_y();
			d.tile_x = subject.tile_x();
			// a ring is a decal the entity (tie 1) stands in FRONT of; a cloud on the head is in the air over
			// the tile and covers it, exactly as 1999 drew it last in the character pass. BODY takes the air
			// tie too, and that tie is the ONLY thing it takes: sparks and flames are placed exactly where a
			// ring would be and simply draw over the entity rather than behind it.
			d.tie = over_entity ? air_draw_tie : ground_draw_tie;
			d.aura_index = static_cast<int>(m_status_auras.size());
			items.push_back(d);
			// WHERE IT HANGS, resolved here rather than in aura_art_of because only the overhead rule needs
			// the entity: it puts the sheet's lowest ink on the top of THIS entity's own silhouette, so one
			// sheet lands at a different height on a player and on something twice its size. That is our
			// derivation of what 1999 hand-typed - it hung the cloud at sY + 120 - _iAttackerHeight[type]
			// (CheckActiveAura2, Client/Game.cpp:42148-42152), a per-owner-type height table. Measured
			// against it: the player body is pivot_y -56 (Wm.pak sprite 0), the cloud's lowest ink is -136,
			// so this derives +80 where the original authored +85 - a 5 px disagreement, the same order as
			// the ground floor's worst (it derives 34/137/103 against 1999's 35/135/107 on the three ward
			// sheets). Measured off the CURRENT animation frame, so the cloud rides the head as the entity
			// moves rather than hovering at a fixed height above a bobbing body.
			//
			// BODY TAKES THE GROUND BRANCH, which is the whole of what makes it cheap: it is a ground aura in
			// every respect except the tie above, so `overhead` and not `over_entity` is the right test here
			// and the two must not be collapsed. `fire_flames_smoke` is the case that exercises it - 1999's
			// pivots float its ink at -140..-44, entirely clear of the tile, so the ground FLOOR pulls it down
			// +60 to -80..+16 and the flames stand on the ground and rise past the head. The floor was written
			// for the ward rings and this is the first new sheet to need it since.
			const int offset_y = overhead ? m_hitmask.silhouette_top(subject, is_player) - art->ink_bottom
			                              : art->ground_offset_y;
			// AND ITS COLOUR-MOD, from the same authored record. Absent on all but the ward that shares its
			// sheet with another (statuses.json `aura_tint`), so nothing that already drew moves a pixel.
			std::optional<color> tint;
			if (authored != nullptr && authored->has_aura_tint)
			{
				tint = authored->aura_tint;
			}
			m_status_auras.push_back(status_aura_draw{&subject, art, key, offset_y, tint, fade_alpha});
		}
	}

	void in_game_screen::draw_status_aura(renderer& target, const draw_item& item, double extra_seconds)
	{
		const status_aura_draw& aura = m_status_auras[static_cast<std::size_t>(item.aura_index)];
		if (aura.subject == nullptr || aura.art == nullptr || aura.alpha == 0)
		{
			return;
		}
		// THE GLOBAL CLOCK, not a per-entity one - see m_status_aura_seconds. The modulo is taken in 64-bit
		// because this counter runs for the whole session and a 32-bit millisecond count is only 24 days.
		const auto elapsed_ms = static_cast<std::int64_t>(m_status_aura_seconds * milliseconds_per_second);
		const auto step = static_cast<std::int64_t>(elapsed_ms / aura.art->frame_ms);
		const int frame = aura.art->frame_start +
		                  static_cast<int>(step % static_cast<std::int64_t>(aura.art->frame_count));
		// the entity's LIVE interpolated foot point, the same one its body is drawn at, so the ring slides
		// with a walking player instead of snapping tile to tile
		const world_point center = entity_render_center(*aura.subject, extra_seconds, tile_pixels);
		// PLACED AND CENTRED ON THE ENTITY, by the horizontal offset measured for this sheet (aura_art_of)
		// and the vertical one resolved for this entity (push_status_auras) - both applied to every frame
		// alike, so the sheet's per-frame pivots, which ARE its animation path, still play unaltered and only
		// the whole animation has moved. The camera transform is strictly 1:1 world px to target px (camera.h
		// set_viewport), so these world nudges are exactly that many screen pixels at every zoom.
		// The authored colour-mod rides as draw_frame's own tint_override - the same argument a spell layer
		// uses to tint a shared effect, which is exactly this case: two wards, one ring, told apart by hue.
		// An unset optional is "the sheet's own colour", so every other aura takes the untouched path.
		// AT THE BODY'S OWN FADE (status_aura_draw::alpha, spells.md 4.79): an invisible body's ring dissolves with
		// the body instead of standing at full strength round a figure the eye can barely find.
		m_effects.draw_frame(target, m_camera, aura.effect_id, frame, center.x + aura.art->center_offset_x,
		                     center.y + aura.offset_y, aura.art->blend, aura.tint, aura.alpha);
	}

	//=============================================================================
	// STATIC ELECTRICITY ON A BODY (statuses.json "static"; static_electricity.h for the shape itself)
	//
	// WHY IT DRAWS AFTER THE LIGHT LAYER AND NOT IN THE DEPTH-SORTED PASS. The world pass is multiplied by the
	// light layer once it is finished, so anything drawn in it comes out only as bright as the light over it
	// allows: a gold spark under the moon's fill (about 56, 68, 100) lands near (56, 53, 18), a dull olive smear
	// on a dark body. Drawn AFTER that multiply it is added to the finished frame at full strength, at noon and
	// at midnight alike - and nothing else moves: the body under it stays exactly as dark as the night made it.
	// The opposite trap is the weather strike's: light drawn INTO the light layer is capped by a daylit frame
	// that is already full, and vanishes at noon. This is neither of those.
	//
	// WHAT LEAVING THE SORTED PASS COSTS, and how it is paid. That pass is what occludes, so a spark drawn over
	// the finished frame would draw over a wall standing in front of the body. The depth stamp answers exactly
	// that question, so each body's sparks run through the same depth compare the lit effects' cores use, at
	// the body's own row: a nearer sprite cuts them and the body itself does not. On a backend with no depth
	// compare they draw uncut, which is the degradation every effect core already takes there.
	//=============================================================================

	void in_game_screen::draw_status_statics(renderer& target, double extra_seconds, bool depth_lit_wanted,
	                                         int depth_view_tile_y)
	{
		// A floor on the measured height, for art the hit masks cannot resolve - silhouette_top then returns a
		// safe default that can sit at the foot, and static over a body with no height would draw nothing at all.
		constexpr double min_body_height = tile_pixels;
		const double seconds = m_status_aura_seconds + extra_seconds;
		for (const status_static_draw& crackle : m_status_statics)
		{
			if (crackle.subject == nullptr || crackle.spec == nullptr || crackle.strength <= 0.0)
			{
				continue;
			}
			const world_point foot = entity_render_center(*crackle.subject, extra_seconds, tile_pixels);
			// silhouette_top is NEGATIVE above the foot, so the height is its negation - measured off the current
			// animation frame, so the web follows a body that crouches or rears
			const double body_height =
				std::max(min_body_height,
				         -static_cast<double>(m_hitmask.silhouette_top(*crackle.subject, crackle.is_player)));
			const bool depth_lit =
				depth_lit_wanted
				&& target.begin_depth_lit(
					static_cast<float>(depth_row_biased(foot.y / tile_pixels, depth_view_tile_y)), pool_depth_softness);
			m_static_electricity.draw(target, m_camera, *crackle.spec, foot, body_height, crackle.subject->id(),
			                          seconds, crackle.strength);
			if (depth_lit)
			{
				target.end_depth_lit();
			}
		}
	}

	//=============================================================================
	// STATUS BODY OVERLAYS (.claude/design/plans/spells.md 4.47 for the tint, 4.50 items 18 and 20 for the
	// additive treatments, 4.53 for the rule that every status must author one)
	//
	// The aura above draws a ring UNDER the entity; this tints the entity itself. The two are different
	// mechanisms and coexist deliberately: a warded, chilled player carries a ring at their feet and a blue
	// cast over their armour.
	//
	// ONE PATH, A HANDFUL OF KNOBS. A record in statuses.json authors a DRAW MODEL, its numbers, a body
	// alpha and a ripple, and every treatment built so far is a point in that space rather than its own
	// mechanism (status_overlays.h has the models; this note is stale the moment it disagrees with them):
	//
	//   chilled / poisoned      `replace`, opaque body      an affliction the body has GONE, by per-channel
	//   inhibited / holds                                   offsets applied to its own pixels
	//   berserk                 `composite`, opaque body    a power-up glowing out of the armour, the art's
	//                                                       own light added back over itself
	//   invisible               `translucent`, FAINT body   no colour at all - a body held steady at 120/255,
	//                                                       its rows rippling (4.80), and no shadow
	//
	// TWO LAYERS, AND ONLY ONE OF THEM BLENDS (spells.md 4.76; status_overlays.h, status_body_layer). The first
	// four resolve ONE winner by priority, exactly as 4.53 built it - Berserk against Chilled is still one look.
	// `translucent` is resolved apart, as a VEIL over whichever of them won, because Invisibility is the one
	// treatment with no colour to fight over: an ally watching an invisible berserker sees the glow, the pool
	// of light and any static or aura, all of it faint. Enemies see none of it because the server never streams
	// them the body (concealed_from_viewer); the client's whole part is the layering.
	//
	// HOW THE VEIL MEETS A TREATMENT: IT DISSOLVES THE TREATED BODY AS A WHOLE. The body is drawn at the veil's
	// alpha and the treatment is scaled by the SAME alpha - the self-composite's added sheen, the `replace`
	// offsets, a flat colour - so on screen it is ground * (1 - a) + a * (treated body): the berserk look at
	// exactly the faintness Invisibility gives any body. The alternative, a sheen left at
	// full over a faint body, adds the armour's own highlights straight on to the ground - an invisible
	// berserker would read almost as solid as a visible one, and stacking a buff would quietly undo the
	// translucency the user signed off at 120. The status LIGHT is the deliberate exception and stays at full:
	// it lights the ground round the body rather than the body, and at night it is what keeps the faint glow
	// readable. The body's RINGS AND SPARKS are no exception (4.79): they are the body's, and fade with it too.
	// (A treatment's OWN body_alpha, which no record authors today, still does not scale its own
	// treatment - see the body draw. Only the veil does.)
	//
	// TWO ADDITIONS RIDE A RECORD WITHOUT BEING A MODEL. A LIGHT (berserk) is declared as an emitter by
	// gather_status_lights, so its glow is not buried by the light layer's multiply at night; STATIC ELECTRICITY
	// (electrocuted) is procedural bolts drawn after that multiply by draw_status_statics. Neither touches the
	// body's own pixels, and electrocuted no longer authors a model at all.
	//
	// The additive blend is why Berserk reaches "armor included" convincingly: an ALPHA wash strong enough
	// to read as orange on dark plate also flattens the plate, because it replaces the sprite's own pixels
	// in proportion to its alpha. An additive one adds to them, so every highlight the armour art carries
	// survives and the whole piece simply moves toward the hue. Same silhouette bake, same call, one flag.
	//
	// It is one extra draw_silhouette per afflicted entity - the primitive already stamps the body AND every
	// worn piece in one flat colour, from a white coverage-alpha bake, which is a colour OVERLAY and not a
	// multiply. The depth stamp calls it every frame already, so the bakes are warm and this is a second
	// call into a hot cache rather than new work.
	//
	// WHAT IT COVERS, and the one thing it does not: body + every worn piece. HAIR IS NOT IN IT - the
	// silhouette is baked off the body sheet and the equipment paks, and hair is a third layer with no bake
	// of its own. That happens to match 1999, which recoloured the body sprite alone (Game.cpp:8630-8632)
	// and left mantle, hair, boots and hands untouched. Reaching the gear at all is our own improvement, so
	// the divergence runs the other way from the usual one.
	//=============================================================================

	void in_game_screen::advance_status_overlay(
		std::span<const hb::shared::net::active_status_entry> statuses, std::uint32_t revision,
		std::chrono::steady_clock::time_point received_at, status_body_layer layer, bool dead,
		status_overlay_fade& fade, double step_seconds) const
	{
		const status_overlay* winner = nullptr;
		const hb::shared::net::active_status_entry* winning_entry = nullptr;
		for (const hb::shared::net::active_status_entry& live : statuses)
		{
			// the same resolution the aura makes, and for the same reason: the wire carries a bare integer,
			// and a cache miss means the resource has not arrived yet - so draw nothing rather than guess
			const hb::shared::net::status_effect_cache_row* row =
				m_context.content.status_effect_of(live.status_effect_id);
			if (row == nullptr || row->internal_name.empty())
			{
				continue;
			}
			const status_overlay* authored = m_status_overlays.find(row->internal_name);
			if (authored == nullptr || !authored->treats_body() || authored->layer() != layer)
			{
				// the common case: a status that leaves the entity's own pixels alone. TREATS_BODY rather
				// than a bare alpha test, so a status that only makes the body translucent still competes. And a
				// record on the OTHER layer is no rival at all (status_body_layer): Invisibility never takes the
				// treatment from Berserk, and Berserk never takes the veil from Invisibility.
				continue;
			}
			// HIGHEST PRIORITY WINS OUTRIGHT - see status_overlays.h. Strictly greater, so a tie keeps the
			// one the server listed first rather than the last one scanned.
			if (winner == nullptr || authored->priority > winner->priority)
			{
				winner = authored;
				winning_entry = &live;
			}
		}

		// WHERE THE FADE IS HEADING. 1 while a tinting status is on the entity, 0 once none is - and, while
		// one is, the tail of its own countdown, so a status that runs out has already ebbed to nothing by
		// the time it ends instead of starting to ebb afterwards.
		double target = 0.0;
		if (winner != nullptr && winning_entry != nullptr)
		{
			// ADOPT THE WINNER'S COLOUR AND ITS RAMPS. On a swap the level is deliberately NOT reset: two
			// statuses handing over should change hue, not blink through transparent.
			fade.overlay = winner->overlay;
			// AND ITS BLEND AND ITS TRANSLUCENCY. The whole body treatment travels together, because they are
			// one look: an additive glow at an alpha record's translucency, or the reverse, is neither status.
			// ONE record wins EACH LAYER. 4.53 accepted that an invisible berserker read as invisible and not as
			// a blend ("more of a trade off instead of a real issue"); 4.76 took that back for Invisibility alone,
			// which is why the veil is resolved by a second call rather than competing here. Within a layer the
			// priorities still pick the winner.
			fade.model = winner->model;
			fade.offset_r = winner->offset_r;
			fade.offset_g = winner->offset_g;
			fade.offset_b = winner->offset_b;
			fade.casts_shadow = winner->casts_shadow;
			fade.body_alpha = winner->body_alpha;
			// AND ITS RIPPLE (spells.md 4.80). It carries no phase to disturb on a swap - it waves on the ambient
			// clock - so a veil handing over changes how far the rows move and never jumps them to a new point.
			fade.ripple = winner->ripple;
			// AND ITS LIGHT, for the same reason: it is part of the look, and it has to outlive the status so the
			// pool ebbs with the glow rather than going out under it.
			fade.light = winner->light;
			fade.priority = winner->priority;
			fade.fade_in_seconds = winner->fade_in_seconds;
			fade.fade_out_seconds = winner->fade_out_seconds;
			// RE-SEED THE DEADLINE ONLY WHEN THE SERVER SPOKE, or when a different status took over. Any
			// other frame just READS it - which is the whole reason a copy exists: entity_status_effects
			// arrives on CHANGE, so its remaining_ms is a snapshot and re-reading it every frame would freeze
			// the tail at whatever it said when it landed.
			//
			// AN ABSOLUTE DEADLINE, not a per-frame subtraction. This used to be `-= step_seconds`, and that
			// is the hang bug status_icon_bar.h documents: `step_seconds` is the FIXED 60 Hz simulation step
			// and application.cpp caps the catch-up at 5 of them per rendered frame, then throws the rest of
			// the accumulator away - so a 5-second stall advanced this tail by 83 ms and a chill would fade
			// late by nearly the whole stall. The deadline does not notice a stall at all.
			if (fade.seeded_revision != revision || fade.status_id != winning_entry->status_effect_id)
			{
				fade.seeded_revision = revision;
				fade.status_id = winning_entry->status_effect_id;
				// 0 on the wire means "no duration" - a status that holds until it is removed
				fade.timed = winning_entry->remaining_ms > 0;
				fade.expires_at = received_at + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
					std::chrono::duration<double>(static_cast<double>(winning_entry->remaining_ms) /
				                                  milliseconds_per_second));
			}
			const double remaining_seconds =
				fade.timed ? std::max(0.0, std::chrono::duration<double>(
				                               fade.expires_at - std::chrono::steady_clock::now())
				                               .count())
				           : -1.0;
			target = remaining_seconds < 0.0
				         ? 1.0 // no countdown: hold at full and let the removal drive the ebb
				         : std::min(1.0, remaining_seconds / std::max(min_status_fade_seconds,
				                                                     fade.fade_out_seconds));
		}

		// ONE LINE FOR BOTH ENDINGS. A scheduled expiry walks `target` down at exactly the fall rate, so the
		// level tracks it; an early removal drops `target` to 0 in one frame and the level eases down at the
		// same rate from wherever it had reached. Neither needs a case of its own.
		const double rate_seconds = target > static_cast<double>(fade.level)
			                            ? std::max(min_status_fade_seconds, fade.fade_in_seconds)
			                            : std::max(min_status_fade_seconds, fade.fade_out_seconds);
		const double step = step_seconds / rate_seconds;
		const double level = static_cast<double>(fade.level);
		fade.level = static_cast<float>(std::clamp(
			level + std::clamp(target - level, -step, step), 0.0, 1.0));
		// A DEAD BODY SHOWS ONLY WHAT IT WAS SENT (spells.md 4.79: "statuses should all clear on death"). The server
		// sheds every status at death except one flagged to persist, and announces the set that survives - so on a
		// corpse a layer whose status has left that set is dropped HERE, at once, rather than ebbing: no tint, veil,
		// ripple or light is left standing on a body through a fade the server never asked for. A status that
		// survived is still in the set, still wins, and draws as it did; nothing here needs to know which ones may.
		if (winner == nullptr && (dead || fade.level <= 0.0f))
		{
			fade = status_overlay_fade{}; // ebbed out, or on a corpse, with nothing on the entity: "never had one"
		}
	}

	color in_game_screen::status_tint_of(const status_overlay_fade& fade)
	{
		if (fade.overlay.a == 0 || fade.level <= 0.0f)
		{
			return color{0, 0, 0, 0};
		}
		color tint = fade.overlay;
		tint.a = static_cast<std::uint8_t>(std::lround(static_cast<float>(fade.overlay.a) * fade.level));
		return tint;
	}

	void in_game_screen::status_offsets_of(const status_overlay_fade& fade, int& out_r, int& out_g,
	                                       int& out_b)
	{
		if (fade.level <= 0.0f)
		{
			out_r = 0;
			out_g = 0;
			out_b = 0;
			return;
		}
		// the same arithmetic status_overlay::scaled_offsets does, against the FADE's copy of the triple -
		// the record is gone by the time an ebb finishes, which is exactly why the fade holds its own copy
		const float scale = fade.level * static_cast<float>(fade.overlay.a) / 255.0f;
		out_r = static_cast<int>(std::lround(static_cast<float>(fade.offset_r) * scale));
		out_g = static_cast<int>(std::lround(static_cast<float>(fade.offset_g) * scale));
		out_b = static_cast<int>(std::lround(static_cast<float>(fade.offset_b) * scale));
	}

	std::uint8_t in_game_screen::status_body_alpha_of(const status_overlay_fade& fade)
	{
		if (fade.body_alpha >= opaque_body_alpha || fade.level <= 0.0f)
		{
			return opaque_body_alpha;
		}
		// OPAQUE EASED TOWARD THE AUTHORED VALUE by the fade level - level 0 is a solid body, level 1 the
		// authored translucency. It rides the SAME ramp the colour does rather than a second one, so a status
		// arriving dissolves the body in step with its glow blooming on; two clocks would let one finish
		// first and the body would flicker solid under a half-faded glow.
		//
		// AND THEN IT HOLDS (spells.md 4.80: "Invisibility should be a steady fade"). Nothing modulates it once the
		// fade has landed. The alpha shimmer that rode this value read as the body fading in and out however it was
		// tuned; the shimmer is now a ripple of the body's rows (status_ripple), and visibility never moves.
		const double faded = static_cast<double>(opaque_body_alpha) -
		                     static_cast<double>(opaque_body_alpha - fade.body_alpha) * static_cast<double>(fade.level);
		return static_cast<std::uint8_t>(
			std::lround(std::clamp(faded, 0.0, static_cast<double>(opaque_body_alpha))));
	}

	void in_game_screen::resolve_status_body(draw_item& item, const status_overlay_fade& treatment,
	                                         const status_overlay_fade& veil)
	{
		// THE TREATMENT'S LOOK: colour, model and offsets come from the winning treatment alone - the veil authors
		// no colour, by the definition of its model.
		item.status_tint = status_tint_of(treatment);
		item.status_tint_mode = treatment.model;
		status_offsets_of(treatment, item.status_offset_r, item.status_offset_g, item.status_offset_b);
		// EITHER LAYER CAN TAKE THE SHADOW AWAY. An invisible berserker casts none, exactly as an invisible body
		// does: the shadow is the one part of a character that a translucency cannot fade.
		item.status_casts_shadow = treatment.casts_shadow && veil.casts_shadow;
		// BOTH LAYERS' ALPHAS MULTIPLY into the body's, and the veil's share rides apart - it is the one that
		// also scales the treatment at the draw, so the treated body dissolves as a whole (the note above
		// advance_status_overlay).
		item.status_veil_alpha = status_body_alpha_of(veil);
		item.status_body_alpha = static_cast<std::uint8_t>(
			(static_cast<int>(status_body_alpha_of(treatment)) * static_cast<int>(item.status_veil_alpha)) /
			static_cast<int>(opaque_body_alpha));
		// THE VEIL'S RIPPLE, grown in on the veil's own level (spells.md 4.80), so it waves a body only as far as the
		// body has dissolved. Level 0 leaves a reach of 0, which is disabled.
		item.status_veil_ripple = veil.ripple;
		item.status_veil_ripple.pixels = veil.ripple.pixels * veil.level;
	}

	//=============================================================================
	// THE STATUS KEY AUDIT (see in_game_screen.h, audit_status_key_bindings).
	//
	// TWO CLIENT TABLES ARE KEYED ON A STATUS'S internal_name and neither can detect its own typo:
	//
	//   data/statuses.json  the body treatment - what the status does to the entity's pixels.
	//   status_icon_bar     the icon binding  - which symbol the owner's own plate carries.
	//
	// Both are LOOKUPS BY NAME, and in both a miss is a legitimate answer. It stays legitimate even now that
	// the icon table is complete: ten of the eighteen statuses author no body treatment (measured off this
	// very audit's boot line, 2026-09-08 - 8 authored treatments against 18 cached statuses), so a key that
	// matches nothing produces exactly the pixels a status nobody has authored produces, and no amount of
	// care at the lookup site can tell the two apart. The check has to run the other way round, and it has
	// to be told what the real names are - which is what the content cache holds.
	//
	// The icon half of that sentence used to read "two deliberately carry no icon" and no longer holds -
	// every status world.db seeds is bound (status_icon_bar's table). That makes the audit MORE useful, not
	// less: with no legitimate icon gaps left, any icon miss it reports is now unambiguously a fault.
	//
	// THIS IS NOT HYPOTHETICAL. statuses.json authored invisibility's translucency under `invisibility`; the
	// status is `invisible`. The `translucent` model, the alpha, the dropped shadow and the fades were all
	// correct and it shipped drawing a completely solid body, because nothing ever reached the record. One
	// warning at boot would have ended that on the first run.
	//=============================================================================

	void in_game_screen::audit_status_key_bindings()
	{
		// THE CACHE IS THE AUTHORITY and it arrives over the wire, so this waits for it rather than assuming
		// it. An empty catalogue is "not delivered yet", not "no statuses exist", and auditing against one
		// would report every key in both tables as broken - the loudest possible way to be wrong.
		if (m_context.content.status_effect_count() == 0)
		{
			return;
		}
		m_status_key_audit_generation = m_context.content.generation();
		int unmatched = 0;
		for (const std::string_view key : m_status_overlays.authored_keys())
		{
			if (!m_context.content.has_status_named(key))
			{
				// NAMED, and named as INERT rather than as an error, because that is the actual consequence:
				// the file is well-formed, the record parsed, and it simply never draws. An author reading
				// "unknown key" would go looking for a parse fault that is not there.
				hb::log::warning("statuses: '{}' matches no status in the cache - its body treatment is inert",
				                 key);
				++unmatched;
			}
		}
		for (const std::string_view key : status_icon_bar::bound_status_names())
		{
			if (!m_context.content.has_status_named(key))
			{
				hb::log::warning("status icons: '{}' matches no status in the cache - its binding is inert",
				                 key);
				++unmatched;
			}
		}
		// The clean result is logged too, and deliberately: a guard that only ever speaks when something is
		// wrong is a guard nobody can tell apart from one that was never wired up. This line is the proof it
		// ran, and the count is the proof of what it looked at.
		hb::log::info("status keys audited: {} authored treatment(s) + {} icon binding(s) against {} cached "
		              "status(es), {} unmatched",
		              m_status_overlays.authored_keys().size(), status_icon_bar::bound_status_names().size(),
		              m_context.content.status_effect_count(), unmatched);
	}

#ifdef DEF_CLAUDE_TESTING
	void in_game_screen::advance_status_preview(status_overlay_fade& fade, double step_seconds) const
	{
		if (m_agent_preview_overlay == nullptr)
		{
			return;
		}
		// THE SAME SEEDING advance_status_overlay does for a winner, minus the countdown: a preview has no
		// remaining_ms because it has no status behind it, so it holds at full rather than anticipating an
		// expiry. Everything downstream - the tint, the blend, the body alpha, the draw - is untouched.
		fade.overlay = m_agent_preview_overlay->overlay;
		fade.model = m_agent_preview_overlay->model;
		fade.offset_r = m_agent_preview_overlay->offset_r;
		fade.offset_g = m_agent_preview_overlay->offset_g;
		fade.offset_b = m_agent_preview_overlay->offset_b;
		fade.casts_shadow = m_agent_preview_overlay->casts_shadow;
		fade.body_alpha = m_agent_preview_overlay->body_alpha;
		fade.ripple = m_agent_preview_overlay->ripple;
		fade.light = m_agent_preview_overlay->light;
		fade.priority = m_agent_preview_overlay->priority;
		fade.fade_in_seconds = m_agent_preview_overlay->fade_in_seconds;
		fade.fade_out_seconds = m_agent_preview_overlay->fade_out_seconds;
		fade.timed = false;
		// eased at the record's own fade_in, so a preview blooms on exactly as the real status would
		const double rate_seconds = std::max(min_status_fade_seconds, fade.fade_in_seconds);
		const double level = static_cast<double>(fade.level);
		fade.level = static_cast<float>(std::min(1.0, level + step_seconds / rate_seconds));
	}

	bool in_game_screen::agent_preview_status(std::string_view internal_name)
	{
		if (internal_name.empty())
		{
			// RELEASE. The pointer is dropped and nothing else is touched, so the next frame's ordinary
			// advance_status_overlay finds no winner and walks the held colour off at its own fade_out.
			hb::log::info("status preview released (was '{}')",
			              m_agent_preview_status_name.empty() ? "none" : m_agent_preview_status_name);
			m_agent_preview_overlay = nullptr;
			m_agent_preview_status_name.clear();
			return true;
		}
		if (m_phase != phase::entered)
		{
			return false; // no local body on screen to paint
		}
		const status_overlay* authored = m_status_overlays.find(internal_name);
		if (authored == nullptr || !authored->treats_body())
		{
			// An unknown name and a name that authors only an aura are the same answer: there is no body
			// treatment to preview. Reported as a failure rather than a silent no-op, because "I asked for
			// the tint and saw nothing" is exactly the ambiguity this command exists to remove.
			return false;
		}
		m_agent_preview_overlay = authored;
		m_agent_preview_status_name.assign(internal_name);
		const char* model_name = "alpha";
		switch (authored->model)
		{
		case status_tint_model::additive:
			model_name = "additive";
			break;
		case status_tint_model::replace:
			model_name = "replace";
			break;
		case status_tint_model::composite:
			model_name = "composite";
			break;
		case status_tint_model::translucent:
			model_name = "translucent";
			break;
		case status_tint_model::alpha:
			break;
		}
		hb::log::info("status preview '{}': {} rgba({},{},{},{}) offset({},{},{}) body_alpha {} shadow {} "
		              "ripple {:.2f} px x{:.2f} over {:.2f} wave(s)",
		              m_agent_preview_status_name, model_name, authored->overlay.r, authored->overlay.g,
		              authored->overlay.b, authored->overlay.a, authored->offset_r, authored->offset_g,
		              authored->offset_b, authored->body_alpha, authored->casts_shadow, authored->ripple.pixels,
		              authored->ripple.speed, authored->ripple.waves);
		return true;
	}
#endif

	// THE SHADOW FIELD. It draws into the LIGHT BUFFER, not into the world, and that relocation is the whole
	// point: a shadow is the ABSENCE of light, not dark paint on the ground. Painted onto the world it was
	// just dark pixels by the time the light layer arrived - indistinguishable from dark cobblestone, and
	// carrying no record of WHICH light it was blocking, so nothing could ever fill it back in.
	//
	// Moving it is safe by arithmetic rather than by eye. It used to give
	//     world x (1 - shadow) x light
	// and now gives
	//     world x light x (1 - shadow)
	// which is the same product: multiplication commutes, so every ground pixel is identical. What the move
	// BUYS is the ordering - it lands after the celestial fills and before the local pools, so a lamp's light
	// is added on top of the shadow rather than under it, and a lamp standing over the moon's shadow fills it
	// in. That is the same structural argument the cloud pass already relies on.
	//
	// Drawing every shadow as one field first (rather than each caster's right before its own sprite, as the
	// original did) is kept: it stops a nearer caster's band painting OVER an already-drawn effect - a tree's
	// shadow cutting across a spell burst's glow (user report).
	void in_game_screen::draw_world_shadows(renderer& target, double extra_seconds, int source)
	{
		// the shadow style, read live so the 'o' toggle takes effect immediately.
		const shadow_mode shadow = m_context.graphics.shadow;
		if (shadow == shadow_mode::off)
		{
			return;
		}
		constexpr color unshadowed{255, 255, 255, 255};
		for (const draw_item& item : m_draw_items)
		{
			// INTERLEAVED, in depth order, exactly as the original did it: each caster's band goes down and
			// then that caster's own footprint is stamped back to white over it. The list is already sorted
			// nearest-last, so the ordering reproduces the 1999 behaviour rather than approximating it -
			// PutShadowSprite darkened the back buffer in place and the sprite was drawn immediately after,
			// so a shadow fell on whatever was already there and was covered by whatever came next.
			//   - a caster never wears its own shadow: its stamp lands on its own band
			//   - a NEARER object's shadow DOES fall across an already-drawn character (a tree over the
			//     player), because its band is drawn after that character's stamp
			//   - a FURTHER object's shadow does not, because the character's stamp covers it
			// Two blocks (all bands, then all stamps) would have lost every one of those distinctions and
			// left sprites immune to shadows entirely.
			if (item.shadow_source == source && item.shadow_cast.strength > 0.0f)
			{
				// HOW MUCH OF THE LIGHT THIS BLOCKS. One band removes shadow_darkness - the 1999 ~25% - which
				// is right for the SKY, where it stands in for the ambient bounce that fills a real shadow.
				// It is wrong for a lamp: this mask lands on that lamp's pool ALONE, and a solid object
				// standing in a beam blocks essentially all of it, not a quarter. At 25% of a pool that is
				// already a fraction of the scene's light the shadow came out barely visible (user report),
				// which read as the lamp not casting at all even though it had won the arbitration.
				// Stacking the band is how the alpha gets there: one pass caps at the baked darkness, so the
				// depth has to come from repetition (1 - 0.8^5 is about two thirds of the lamp removed).
				const int passes = source == celestial_shadow_source ? 1 : local_shadow_occlusion_passes;
				for (int pass = 0; pass < passes; ++pass)
				{
					draw_caster_shadow(target, item, extra_seconds, shadow);
				}
			}
			// BODY ONLY, deliberately: this mask exists to keep a lamp's shadow band off the caster standing
			// on it, and the band itself is cast from the body sprite alone for 1999 fidelity. A mask that
			// covered the gear too would punch a hole wider than the shadow it is protecting against.
			stamp_caster_silhouette(target, item, extra_seconds, {}, unshadowed);
		}
	}

	// Whether any caster on screen is claimed by this light. A lamp with nobody standing in its pool needs no
	// mask and no scratch, which is what keeps exact per-light shadowing cheap: a town has a dozen lamps and
	// almost never more than one or two with someone under them.
	bool in_game_screen::has_shadow_casters(int source) const
	{
		for (const draw_item& item : m_draw_items)
		{
			if (item.shadow_source == source && item.shadow_cast.strength > 0.0f)
			{
				return true;
			}
		}
		return false;
	}

	// One caster's band into the shadow mask.
	void in_game_screen::draw_caster_shadow(renderer& target, const draw_item& item, double extra_seconds,
	                                        shadow_mode shadow)
	{
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		{
			if (item.effect_index >= 0)
			{
				m_effects.draw_world_shadow(static_cast<std::size_t>(item.effect_index), target, m_camera,
				                            item.shadow_cast);
			}
			else if (item.spell_index >= 0)
			{
				m_spells.draw_world_shadow(static_cast<std::size_t>(item.spell_index), target, m_camera,
				                           item.shadow_cast);
			}
			else if (item.object != nullptr)
			{
				const game::object_sheet_cell cell = game::object_sheet_cell_of(item.object->display_id);
				const int anchor_x = origin_x + item.object->tile_x * tile_pixels - object_anchor_offset;
				const int anchor_y = origin_y + item.object->tile_y * tile_pixels - object_anchor_offset;
				m_context.object_shadows.draw(target, shadow, cell.sprite, cell.frame, anchor_x, anchor_y,
				                              item.shadow_cast);
			}
			else if (item.entity != nullptr && item.status_casts_shadow)
			{
				// AN INVISIBLE BODY CASTS NOTHING - 1999 guards the shadow draw with `!bInv`
				// (Game.cpp:8615), and the reason survives the port: a body half dissolved into the ground
				// with a crisp black shadow still under it reads as a rendering fault, because the shadow is
				// the one part of the character that did not fade. Authored per record (`casts_shadow`) rather
				// than implied by the model, so a future treatment can drop its shadow without also being
				// translucent.
				const world_point center = entity_render_center(*item.entity, extra_seconds, tile_pixels);
				entity_renderer& compositor = item.is_creature ? m_context.creatures : m_context.entities;
				compositor.draw_shadow(*item.entity, m_camera.to_screen_x(center.x),
				                       m_camera.to_screen_y(center.y), shadow, item.shadow_cast);
			}
		}
	}

	// One caster's UPRIGHT footprint, stamped into the shadow mask - "the shadows drawn so far do not reach
	// this pixel". A shadow lies on the GROUND, and the light layer multiplies over whatever a pixel holds, so
	// without this a caster's own band - anchored at its own contact row - darkened the caster standing on it
	// (user report, with a capture).
	//
	// Ground items and rain streaks have no footprint to stamp. Effects and spell layers are skipped too:
	// transient, mostly airborne, so their bands land away from their art rather than under it.
	// `worn` is what separates this function's two callers. The SHADOW MASK passes nothing, because the
	// projected shadow is cast from the body sprite alone (1999 fidelity) and a mask wider than the shadow
	// would punch a hole nothing fills. The DEPTH STAMP passes the gear, because there the stamp IS the
	// statement "a sprite is in front of you here" - and a shield or a drawn weapon reaching outside the
	// body's outline was light passing straight through it.
	void in_game_screen::stamp_caster_silhouette(renderer& target, const draw_item& item, double extra_seconds,
	                                             std::span<const equipped_visual> worn, const color& tint)
	{
		if (item.object != nullptr)
		{
			const game::object_sheet_cell cell = game::object_sheet_cell_of(item.object->display_id);
			m_context.object_shadows.draw_silhouette(
				target, cell.sprite, cell.frame,
				m_camera.origin_x() + item.object->tile_x * tile_pixels - object_anchor_offset,
				m_camera.origin_y() + item.object->tile_y * tile_pixels - object_anchor_offset, tint);
		}
		else if (item.entity != nullptr)
		{
			const world_point center = entity_render_center(*item.entity, extra_seconds, tile_pixels);
			entity_renderer& compositor = item.is_creature ? m_context.creatures : m_context.entities;
			// ALPHA-OVER, always: this stamp is a MASK (the shadow hole, the depth value), not a look. An
			// additive one would add its value to whatever the buffer held instead of replacing it.
			compositor.draw_silhouette(*item.entity, worn, m_camera.to_screen_x(center.x),
			                           m_camera.to_screen_y(center.y), tint, tint_blend::alpha);
		}
	}

	// One cone mask per (angle, softness, TIER SHAPE), baked on demand. The KEY folds all three into one int
	// because a town authors a handful of distinct fittings, not a continuum - and the facing is deliberately
	// NOT part of it, since that is applied by rotating the quad rather than by baking another texture.
	//
	// THE TIER IS IN THE KEY BECAUSE IT IS IN THE BAKE. make_cone_glow multiplies its angular mask over
	// glow_falloff at the plateau and power it is handed, and the field and the beam do not share those, so one
	// texture cannot serve both: whichever tier lost the argument would draw a curve that was never its own.
	// That is exactly what happened while this baked at no plateau on pool_field_power and the beam tier drew
	// through it - at 0.62 of the beam radius the top rung holds a flat 1.0 where the field's cubic is already
	// down to (1 - 0.62)^3 = 0.055, and the beam is the tier carrying pool_beam_share against the field's
	// pool_field_share.
	//
	// The cache is therefore up to cone_tier_buckets textures per authored (angle, softness) pair rather than
	// one - the same six rungs the radial path already keeps in m_beam_ladder, plus the field's own, held per
	// cone shape instead of once for the whole map. What gets baked is only what the lamps ask for: one field
	// mask per cone shape, plus one beam mask per distinct authored brightness at that shape - beam_rung_for
	// reads emitter.intensity, which the flicker deliberately does not move (it scales the pool's reach
	// instead, see pool_reach_scale), so a burning lamp does not walk the ladder. A town's handful of distinct
	// fittings is what makes that affordable; a continuum of authored angles would not be, hence the quantum.
	const texture* in_game_screen::cone_glow_for(renderer& target, const light_emitter& emitter, int tier_bucket)
	{
		if (emitter.cone_degrees >= full_circle_degrees)
		{
			return nullptr; // throws everywhere: that is the plain radial glow, not a cone
		}
		constexpr int cone_angle_quantum = 5;    // degrees per distinct bake
		constexpr int cone_softness_steps = 10;  // and softness to a tenth
		const int angle_key =
			std::clamp(static_cast<int>(emitter.cone_degrees) / cone_angle_quantum, 1,
			           static_cast<int>(full_circle_degrees) / cone_angle_quantum);
		const int soft_key = std::clamp(static_cast<int>(emitter.cone_softness * cone_softness_steps), 0,
		                                cone_softness_steps);
		const int shape_key = std::clamp(tier_bucket, 0, cone_field_bucket);
		const int key = (angle_key * (cone_softness_steps + 1) + soft_key) * cone_tier_buckets + shape_key;
		if (const auto found = m_cone_glows.find(key); found != m_cone_glows.end())
		{
			return found->second.get();
		}
		// A BUCKET BECOMES ITS TWO NUMBERS HERE AND NOWHERE ELSE, which is what keeps the key and the texture it
		// names describing the same shape. Resolving it at the call sites instead would put the curve and the
		// key in two places, and the failure that costs is silent: a cache hit handing back a mask baked to a
		// different tier's falloff, with nothing to report and no error to see.
		const bool is_field = shape_key == cone_field_bucket;
		const double plateau = is_field ? 0.0 : beam_plateau_for_rung(shape_key);
		const double power = is_field ? pool_field_power : pool_beam_power;
		auto baked = make_cone_glow(target, night_glow_texture_size,
		                            static_cast<double>(angle_key * cone_angle_quantum),
		                            static_cast<double>(soft_key) / cone_softness_steps, plateau, power);
		const texture* raw = baked.get();
		m_cone_glows.emplace(key, std::move(baked));
		return raw;
	}

	// One PATH emitter's light. A quad per segment, `emitter.radius` wide either side, drawn with the channel
	// strip so it is brightest on the axis and fades across - which is what a line source looks like and what
	// a radial glow can never be.
	//
	// `amount` is this TIER's share of the light, not the whole of it: the caller sends the part at or below
	// 1.0 into the multiply layer and the excess into the over-expose one. Splitting it here rather than
	// inside is what keeps the two from double-counting the same light.
	void in_game_screen::draw_channel_light(renderer& target, const light_emitter& emitter, double amount)
	{
		const std::span<const world_point> path = m_lights.path_of(emitter);
		if (path.size() < 2 || m_channel_glow == nullptr || amount <= 0.0)
		{
			return;
		}
		// spent as whole passes so a channel brighter than one 8-bit tint keeps its COLOUR rather than
		// clamping to white - the same overdrive every other light here uses
		const auto [channel_tint, channel_passes] = overdriven(emitter.tint, static_cast<float>(amount));
		if (channel_passes <= 0)
		{
			return;
		}
		const auto half = static_cast<double>(emitter.radius);

		// THIN THE PATH FIRST. A bolt's points are a few pixels apart while the ribbon is hundreds wide, so a
		// quad per raw segment is a slab far wider than it is long - and sixty of them fan out at every bend
		// into a starburst (user, with a capture). Dropping points closer together than a fraction of the
		// width makes each segment long enough to read as a length of ribbon.
		m_channel_spine.clear();
		const double min_step = half * channel_min_step_per_half_width;
		const auto to_screen = [this](const world_point& p)
		{
			return world_point{static_cast<double>(m_camera.to_screen_x(p.x)),
			                   static_cast<double>(m_camera.to_screen_y(p.y))};
		};
		m_channel_spine.push_back(to_screen(path.front()));
		for (std::size_t i = 1; i + 1 < path.size(); ++i)
		{
			const world_point candidate = to_screen(path[i]);
			if (std::hypot(candidate.x - m_channel_spine.back().x, candidate.y - m_channel_spine.back().y)
			    >= min_step)
			{
				m_channel_spine.push_back(candidate);
			}
		}
		m_channel_spine.push_back(to_screen(path.back()));
		if (m_channel_spine.size() < 2)
		{
			return;
		}

		// MITRED NORMALS, so consecutive quads SHARE their corners. Giving each segment its own perpendicular
		// leaves a wedge-shaped gap on the outside of every bend and an overlap on the inside; averaging the
		// normals of the segments either side of a vertex closes both and makes it one continuous ribbon.
		const rect strip{0, 0, night_glow_texture_size, night_glow_texture_size};
		const auto normal_between = [](const world_point& a, const world_point& b, double& nx, double& ny)
		{
			const double dx = b.x - a.x;
			const double dy = b.y - a.y;
			const double len = std::hypot(dx, dy);
			if (len <= 0.0)
			{
				nx = 0.0;
				ny = 0.0;
				return false;
			}
			nx = -dy / len;
			ny = dx / len;
			return true;
		};
		// A MEMBER, like the spine three lines up and for the identical reason: this was a fresh std::vector
		// per call, sitting directly under a buffer that exists precisely so a bolt allocates nothing. assign
		// reuses the capacity and still writes every element, so the zero-initialised default the loop below
		// relies on for a doubled-back vertex is preserved.
		m_channel_normals.assign(m_channel_spine.size(), world_point{0.0, 0.0});
		std::vector<world_point>& normals = m_channel_normals;
		for (std::size_t i = 0; i < m_channel_spine.size(); ++i)
		{
			double back_x = 0.0, back_y = 0.0, ahead_x = 0.0, ahead_y = 0.0;
			if (i > 0)
			{
				normal_between(m_channel_spine[i - 1], m_channel_spine[i], back_x, back_y);
			}
			if (i + 1 < m_channel_spine.size())
			{
				normal_between(m_channel_spine[i], m_channel_spine[i + 1], ahead_x, ahead_y);
			}
			double nx = back_x + ahead_x;
			double ny = back_y + ahead_y;
			const double len = std::hypot(nx, ny);
			if (len <= 0.0)
			{
				continue; // a doubled-back vertex has no meaningful side; it contributes no width
			}
			normals[i] = world_point{nx / len * half, ny / len * half};
		}

		for (std::size_t seg = 0; seg + 1 < m_channel_spine.size(); ++seg)
		{
			const world_point& a = m_channel_spine[seg];
			const world_point& b = m_channel_spine[seg + 1];
			const world_point& na = normals[seg];
			const world_point& nb = normals[seg + 1];
			const float xs[4] = {static_cast<float>(a.x - na.x), static_cast<float>(b.x - nb.x),
			                     static_cast<float>(b.x + nb.x), static_cast<float>(a.x + na.x)};
			const float ys[4] = {static_cast<float>(a.y - na.y), static_cast<float>(b.y - nb.y),
			                     static_cast<float>(b.y + nb.y), static_cast<float>(a.y + na.y)};
			for (int pass = 0; pass < channel_passes; ++pass)
			{
				target.draw_quad_additive(*m_channel_glow, strip, xs, ys, channel_tint);
			}
		}
	}

	// THE DEPTH STAMP. The same sorted list the sprites draw from, stamped a second time as flat footprints
	// carrying each item's own SORT ROW - so a light can ask "is this pixel in front of me?" of a buffer
	// rather than of a depth it does not have.
	//
	// It reuses stamp_caster_silhouette unchanged, which is the whole reason this is cheap: the upright white
	// footprint was already baked and memoized per (sheet, frame) for the shadow mask, and a tint MULTIPLIES,
	// so stamping white art with the row's colour writes the row exactly. Stamping the real sprite instead
	// would write dark rows wherever the art happens to be dark - the same trap the shadow mask hit.
	//
	// GROUND IS NOT DRAWN HERE and that is the design, not an omission: the tile under a screen pixel is a
	// pure function of that pixel and the camera origin, so the compare computes it. Walking every visible
	// tile to write a number that is already derivable would be the expensive half of this pass for nothing.
	//
	// Effects and spell layers are skipped by stamp_caster_silhouette itself - they are transient and mostly
	// airborne, and a burst is a light rather than a thing that blocks one.
	void in_game_screen::draw_world_depth(renderer& target, double extra_seconds)
	{
		// the row the encoding is relative to: the tile at the view's own origin
		const int view_tile_y = static_cast<int>(std::floor(m_camera.to_world_y(0) / tile_pixels));
		for (const draw_item& item : m_draw_items)
		{
			// AN ENTITY'S ROW IS ITS REAL POSITION, not its tile. It is the moving things whose occlusion has
			// to fade, and taking the tile would round exactly the sub-tile motion the fade is made of. A map
			// object never moves, so its tile IS its position - but its position is the tile's CENTRE, which
			// is the half row this used to drop.
			//
			// entity_render_center returns tile_y * tile_pixels + tile_pixels / 2, so an entity stamps at
			// tile_y + 0.5 while an object stamped at the bare tile_y. The two halves of one buffer disagreed
			// about where a row begins: a character standing on the SAME tile as a tree stamped half a row in
			// front of it, and with pool_depth_softness = 1.5 the shader read that as blocked = 0.33 - so the
			// character punched a third of the light back out of any pool at the tree's row, and no object
			// could ever fully occlude a light on its own row. depth_tile_center_row is the shared origin;
			// caster_world_point and depth_row_of were already on it.
			const double row = item.entity != nullptr
			                       ? entity_render_center(*item.entity, extra_seconds, tile_pixels).y / tile_pixels
			                       : static_cast<double>(item.tile_y) + depth_tile_center_row;
			// BACK TO FRONT, exactly as the sprites draw: a nearer item overwrites a farther one, so each pixel
			// ends up holding the row of whatever is actually visible there. The list is already in that order.
			// WITH THE GEAR, unlike the shadow mask above. What this buffer says is "a sprite is in front of
			// you here", so anything left out of it is something light passes through - and a shield or a
			// drawn weapon reaches well outside the body's outline (user report).
			stamp_caster_silhouette(target, item, extra_seconds, worn_of(item),
			                        depth_tint_for(row, view_tile_y));
		}
	}

	// The world itself, in depth order. It no longer draws over a shadow field - the shadows are in the light
	// buffer now - so this pass is purely the sprites.
	void in_game_screen::draw_world_sprites(renderer& target, double extra_seconds)
	{
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		for (const draw_item& item : m_draw_items)
		{
			if (item.aura_index >= 0)
			{
				// a status aura at the ground layer, under the entity that owns it (see draw_status_aura)
				draw_status_aura(target, item, extra_seconds);
			}
			else if (item.effect_index >= 0)
			{
				// a live effect-preview instance at its depth slot: the additive/alpha/none glow over the world
				const auto effect = static_cast<std::size_t>(item.effect_index);
				m_effects.draw_world_sprite(effect, target, m_camera);
			}
			else if (item.spell_index >= 0)
			{
				// a spell projectile in flight, or its impact burst
				const auto spell = static_cast<std::size_t>(item.spell_index);
				m_spells.draw_world_sprite(spell, target, m_camera);
			}
			else if (item.streak_index >= 0)
			{
				// a falling rain streak at its depth slot: the weather draws it (unchanged look), now
				// interleaved with the world by the tile it lands on instead of all under the objects
				m_weather.draw_falling_streak(target, static_cast<std::size_t>(item.streak_index));
			}
			else if (item.ground != nullptr)
			{
				// an item lying on the tile: its ground icon (item_atlases sprite 0), faded for non-owners during
				// the owner-protection window. Anchored at the tile pixel; the frame's own pivot positions it.
				const ground_item& gi = *item.ground;
				const item_catalog::item_display* disp = item_catalog::get(gi.display_id);
				const item_catalog::gendered_view* view = disp != nullptr ? disp->view_for(0) : nullptr;
				if (view != nullptr && view->ground_frame >= 0)
				{
					sprite& ground_icons = m_context.item_atlases[item_catalog::ground_atlas_sprite];
					const auto frame = static_cast<std::size_t>(view->ground_frame);
					// centre the icon's content on the tile's centre. sprite::draw places the frame top-left at
					// (anchor + pivot), so back the pivot and half the logical size out of the tile centre.
					const hb::shared::sprite_sheet::sprite_frame f = ground_icons.get_frame(frame);
					const int tile_cx = origin_x + gi.tile_x * tile_pixels + tile_pixels / 2;
					const int tile_cy = origin_y + gi.tile_y * tile_pixels + tile_pixels / 2;
					const int anchor_x = tile_cx - f.pivot_x - f.logical_width() / 2;
					const int anchor_y = tile_cy - f.pivot_y - f.logical_height() / 2;
					const std::uint8_t alpha = ground_item_alpha(gi);
					if (alpha >= 255)
					{
						ground_icons.draw(target, frame, anchor_x, anchor_y);
					}
					else
					{
						ground_icons.draw_tinted(target, frame, anchor_x, anchor_y, color{255, 255, 255, alpha});
					}
				}
			}
			else if (item.object != nullptr)
			{
				const game::object_sheet_cell cell = game::object_sheet_cell_of(item.object->display_id);
				// anchor like the original (tile screen pixel); the sprite's own per-frame pivot is added in draw
				// (the object's ground shadow is already down - PASS 1 laid the whole shadow field first)
				const int anchor_x = origin_x + item.object->tile_x * tile_pixels - object_anchor_offset;
				const int anchor_y = origin_y + item.object->tile_y * tile_pixels - object_anchor_offset;
				if (object_is_tree(item.object->display_id))
				{
					// trees live: the canopy sways (trunk pinned) and fireflies circle the crown - the
					// far half of each orbit draws UNDER the art here, the near half OVER it below
					const hb::shared::sprite_sheet::sprite_frame frame =
						m_context.object_sprites[cell.sprite].get_frame(cell.frame);
					const double time = m_ambient_life_seconds + extra_seconds;
					const double tree_phase = item.object->tile_x * tree_phase_per_tile_x
					    + item.object->tile_y * tree_phase_per_tile_y;
					const float art_left = static_cast<float>(anchor_x + frame.pivot_x);
					const float art_top = static_cast<float>(anchor_y + frame.pivot_y);
					const int bug_count = fireflies::count_for(frame.width);
					const auto draw_bug_pass = [&](bool front_pass)
					{
						for (int bug = 0; bug < bug_count; ++bug)
						{
							const fireflies::spot head = fireflies::evaluate(tree_phase, bug, time,
							                                                 frame.width, frame.height);
							if (head.in_front != front_pass)
							{
								continue;
							}
							draw_firefly(target, art_left, art_top, tree_phase, bug, time, frame, head);
						}
					};
					draw_bug_pass(false); // the far side of the orbits, behind the branches
					if (m_context.graphics.tree_sway)
					{
						draw_swaying_tree(target, m_context.object_sprites[cell.sprite], cell.frame,
						                  frame, art_left, art_top, time, tree_phase);
					}
					else
					{
						// sway disabled (Graphics toggle): the tree draws as plain static art
						m_context.object_sprites[cell.sprite].draw(target, cell.frame, anchor_x, anchor_y);
					}
					draw_bug_pass(true); // the near side (and any bug lifted above the crown)
				}
				else
				{
					m_context.object_sprites[cell.sprite].draw(target, cell.frame, anchor_x, anchor_y);
				}
			}
			else
			{
				// entity at its own interpolated position so it slides smoothly through the eased camera
				const world_point center = entity_render_center(*item.entity, extra_seconds, tile_pixels);
				const int screen_x = m_camera.to_screen_x(center.x);
				const int screen_y = m_camera.to_screen_y(center.y);
				// creatures composite from their entity pak (creature_renderer), players from the layered
				// body/hair/equipment (player_renderer); both behind the abstract entity_renderer interface
				// (the body shadow is already down - PASS 1 laid the whole shadow field first)
				entity_renderer& compositor = item.is_creature ? m_context.creatures : m_context.entities;
				// dash afterimage: draw the captured trail additively just UNDER the player, oldest faintest,
				// so a fading glow follows the lunge in (then the solid player draws on top)
				if (item.entity == &m_player && !m_ghost_trail.empty())
				{
					const std::size_t count = m_ghost_trail.size();
					for (std::size_t i = 0; i < count; ++i)
					{
						const ghost_sample& g = m_ghost_trail[i];
						// rank gradient: BRIGHTEST at the launch end (oldest, i = 0), lightest toward the player
						// (newest). As the trail collapses oldest-first, the bright launch burst snaps inward.
						const double rank = count > 1 ? static_cast<double>(i) / static_cast<double>(count - 1)
						                              : 0.0;
						const double intensity = 1.0 - (1.0 - ghost_min_alpha_fraction) * rank;
						const auto alpha = static_cast<std::uint8_t>(std::lround(ghost_base_alpha * intensity));
						if (alpha == 0)
						{
							continue;
						}
						m_context.entities.draw_ghost(m_player.look(), g.action, g.frame,
						                              m_camera.to_screen_x(g.world_x),
						                              m_camera.to_screen_y(g.world_y), alpha);
					}
				}
				// a corpse the server has retired fades out (alpha 1 -> 0 over corpse_fade_seconds) instead of
				// popping; no shadow past the start, since a fading body should not keep a crisp shadow.
				// THE GEAR FADES WITH IT. The fade used to be the `if` half of a branch whose `else` was the
				// only place equipment was drawn, so a slain player stripped naked the instant the server
				// retired them - and did it at full opacity, because player_renderer had no draw_with_alpha
				// and the base discarded the alpha. Both halves now run the same three passes, and the alpha
				// is the only difference between them.
				const std::uint8_t corpse_alpha = corpse_alpha_of(item.fade_elapsed);
				// THE STATUS TRANSLUCENCY FOLDS INTO THE BODY'S ALPHA, and MULTIPLIES with the corpse fade
				// rather than replacing it (spells.md 4.50 item 20). Two independent reasons for a body to be
				// less than solid - a status half-dissolving it and a corpse dissolving away - compose, so an
				// invisible player who is killed still fades all the way to nothing instead of stalling at the
				// status's own alpha. Every entity that carries neither is status_body_alpha 255 times 255,
				// which is exactly the value this used to be.
				const std::uint8_t alpha = static_cast<std::uint8_t>(
					(static_cast<int>(corpse_alpha) * static_cast<int>(item.status_body_alpha)) /
					entity_opaque_alpha);
				// the worn list was resolved once in build_draw_items - three passes read it now, and the
				// depth stamp runs before this one, so it could not be built here any more
				const std::span<const equipped_visual> worn = worn_of(item);
				// THE STATUS TREATMENT, resolved BEFORE the body draws rather than after it. The two flat
				// models still paint last, over the finished entity, but `composite` has to INTERLEAVE: it
				// re-draws the entity's own art per layer, and additive blending does not occlude, so a pass
				// run at the end would push a behind-the-body blade straight through the chest and the pants
				// through the armour (entity_renderer, the self-composite draws). Every model needs its
				// numbers in hand here, which is why this moved up from the bottom of the block.
				//
				// The strength is scaled by the CORPSE fade, so a fading corpse fades its treatment with it -
				// otherwise a frozen body dissolved out from under a tint that stayed at full strength, and the
				// last thing on the tile was a flat blue ghost of a sprite that had gone.
				//
				// AND BY THE VEIL (spells.md 4.76): the translucency Invisibility lays over the winning treatment
				// dissolves the TREATED body, so the sheen, the offsets and a flat colour all fade with the body they
				// sit on. An invisible berserker reads as a berserker at Invisibility's faintness rather than as a
				// full-strength glow standing on the ground with a ghost inside it, which would let a buff undo the
				// translucency the user signed off.
				//
				// IT IS NOT SCALED BY A TREATMENT'S OWN TRANSLUCENCY, and the two are kept apart on purpose: a
				// record authors "how faint the body is" and "how strongly it is treated" as two independent
				// numbers, so a treatment folded into its own translucency would fade in exact step with the thing
				// it is laid over and the entity would simply have got dimmer. No treatment record authors a
				// body_alpha today, but one that does depends on this - which is why status_veil_alpha rides apart
				// from status_body_alpha rather than being read back out of it.
				const int treatment_strength =
					(static_cast<int>(corpse_alpha) * static_cast<int>(item.status_veil_alpha)) / entity_opaque_alpha;
				color tint = item.status_tint;
				tint.a = (tint.a > 0 && treatment_strength > 0)
					         ? static_cast<std::uint8_t>((static_cast<int>(tint.a) * treatment_strength) / entity_opaque_alpha)
					         : static_cast<std::uint8_t>(0);
				// the `replace` offset rides the same two fades, for the same reasons and by the same factor
				const auto fade_offset = [&](int channel)
				{
					return (channel * treatment_strength) / entity_opaque_alpha;
				};
				const int offset_r = fade_offset(item.status_offset_r);
				const int offset_g = fade_offset(item.status_offset_g);
				const int offset_b = fade_offset(item.status_offset_b);
				const bool self_composite =
					tint.a > 0 && item.status_tint_mode == status_tint_model::composite;
				// THE BODY, EVERY PASS OF IT, AT A GIVEN X - the under-gear, the body or its self-composite, the gear
				// over it and the footprint stamps. Gathered into one call so the ripple (spells.md 4.80) can draw the
				// whole composite once per band at that band's offset, while a body with no ripple draws it once at its
				// own x exactly as before. The treatment rides inside it on purpose: a stamped tint left outside would
				// stand still over rows that had moved.
				const auto draw_body_at = [&](const int body_x)
				{
					// under-body layer (a back-facing cape) draws between the shadow and the body so the body
					// then occludes it; the rest of the gear draws over the body just below.
					if (!worn.empty())
					{
						draw_player_equipment_under(*item.entity, worn, body_x, screen_y, alpha,
						                            self_composite ? &tint : nullptr);
					}
					if (self_composite)
					{
						compositor.draw_self_composite(*item.entity, body_x, screen_y, alpha, tint);
					}
					else if (alpha == entity_opaque_alpha)
					{
						compositor.draw(*item.entity, body_x, screen_y);
					}
					else
					{
						compositor.draw_with_alpha(*item.entity, body_x, screen_y, alpha);
					}
					if (!worn.empty())
					{
						draw_player_equipment(*item.entity, worn, body_x, screen_y, alpha,
						                      self_composite ? &tint : nullptr);
					}
					// THE FOOTPRINT MODELS, last, over the finished entity. All three stamp the same white
					// coverage bake - body plus every worn piece - and differ only in how the stamp meets the
					// pixels under it. Outside the worn test on purpose: a creature wears nothing separable and
					// must still be treated, and the silhouette call takes the worn span as its "does gear count"
					// flag rather than requiring it.
					//
					// `replace` IS TWO STAMPS, NOT ONE, and that is the whole of 1999's PutSpriteRGB: a signed
					// per-channel offset is an ADD of the channels it pushes up and a SUBTRACT of the ones it pulls
					// down, and neither pass touches a channel the other one owns. Frozen's (-50, -15, +10) is
					// therefore a subtract of (50, 15, 0) and an add of (0, 0, 10) - red and green taken OUT of the
					// body, a little blue put in. The clamping at both ends is the model's artefact and is left to
					// happen: crushing every dark red texel to nothing is exactly what flattens a held or frozen
					// body into stone, and it is why this model and not `composite` belongs on an affliction.
					//
					// Unlike the composite pass these need no interleaving. A constant per channel does not care
					// what art is underneath it, so one stamp over the finished entity gives the same pixels as
					// stamping each layer as it is drawn - and the footprint bake already covers the gear.
					if (item.status_tint_mode == status_tint_model::replace)
					{
						if (offset_r > 0 || offset_g > 0 || offset_b > 0)
						{
							compositor.draw_silhouette(
								*item.entity, worn, body_x, screen_y,
								color{static_cast<std::uint8_t>(std::max(0, offset_r)),
							          static_cast<std::uint8_t>(std::max(0, offset_g)),
							          static_cast<std::uint8_t>(std::max(0, offset_b)), entity_opaque_alpha},
								tint_blend::additive);
						}
						if (offset_r < 0 || offset_g < 0 || offset_b < 0)
						{
							compositor.draw_silhouette(
								*item.entity, worn, body_x, screen_y,
								color{static_cast<std::uint8_t>(std::max(0, -offset_r)),
							          static_cast<std::uint8_t>(std::max(0, -offset_g)),
							          static_cast<std::uint8_t>(std::max(0, -offset_b)), entity_opaque_alpha},
								tint_blend::subtractive);
						}
					}
					// THE TWO FLAT MODELS. Nothing in the catalogue ships on either any more - every record is on
					// one of the three 1999 models - and they are kept working anyway, because a record may want a
					// flat colour and one authored before the others existed must keep the pixels it had.
					//
					// `translucent` falls through both tests and draws nothing here, which is the point of it: it
					// authors no colour, and the whole of its treatment is the body alpha above and the shadow it
					// does not cast.
					else if (tint.a > 0 && !self_composite)
					{
						compositor.draw_silhouette(*item.entity, worn, body_x, screen_y, tint,
						                           item.status_tint_mode == status_tint_model::additive
						                               ? tint_blend::additive
						                               : tint_blend::alpha);
					}
				};
				// THE RIPPLE, only where the veil carries one AND the Graphics toggle allows it (spells.md 4.80: "The
				// on/off switch turns the ripple on/off"). Off, the same body draws once, steady and translucent - the
				// toggle never touches the translucency, which is the status's. Everyone who can see the body sees the
				// ripple: the veil rides the status set the server streams to every viewer allowed the body at all, and
				// an enemy is never sent an invisible body.
				if (m_context.graphics.invisibility_ripple && item.status_veil_ripple.enabled())
				{
					const band_sway ripple_shape{item.status_veil_ripple.pixels, body_ripple_pin_exponent,
					                             item.status_veil_ripple.speed, item.status_veil_ripple.waves};
					// measured off the current animation frame, as the statics are, with the same one-tile floor for
					// art the hit masks cannot resolve
					const double body_height = std::max(
						static_cast<double>(tile_pixels),
						-static_cast<double>(m_hitmask.silhouette_top(*item.entity, !item.is_creature)));
					draw_body_in_bands(target, ripple_shape, screen_x, screen_y, body_height,
					                   m_ambient_life_seconds + extra_seconds,
					                   static_cast<double>(item.entity->id()) * body_ripple_phase_per_id, draw_body_at);
				}
				else
				{
					draw_body_at(screen_x);
				}
			}
		}
	}

	std::span<const equipped_visual> in_game_screen::worn_of(const draw_item& item) const
	{
		if (item.worn_index < 0 || static_cast<std::size_t>(item.worn_index) >= m_worn_pool.size())
		{
			return {};
		}
		return m_worn_pool[static_cast<std::size_t>(item.worn_index)];
	}

	std::vector<equipped_visual> in_game_screen::build_worn(std::span<const panel_item> equipped) const
	{
		std::vector<equipped_visual> worn;
		worn.reserve(equipped.size());
		for (const panel_item& eq : equipped)
		{
			const item_catalog::item_display* display = item_catalog::get(eq.display_id);
			if (display != nullptr && !display->model.empty())
			{
				worn.push_back(equipped_visual{display->model, eq.equip_position});
			}
		}
		return worn;
	}

	void in_game_screen::draw_player_equipment(const game::entity& subject, std::span<const equipped_visual> worn,
	                                           int x, int y, std::uint8_t alpha, const color* self_composite)
	{
		if (worn.empty())
		{
			return;
		}
		const auto action = static_cast<std::uint8_t>(subject.action());
		if (self_composite != nullptr)
		{
			m_context.entities.draw_equipment_self_composite(subject.look(), worn, action,
			                                                 subject.animation_frame(), x, y, subject.facing(),
			                                                 alpha, *self_composite);
			return;
		}
		m_context.entities.draw_equipment(subject.look(), worn, action, subject.animation_frame(), x, y,
		                                  subject.facing(), alpha);
	}

	void in_game_screen::draw_player_equipment_under(const game::entity& subject,
	                                                 std::span<const equipped_visual> worn, int x, int y,
	                                                 std::uint8_t alpha, const color* self_composite)
	{
		if (worn.empty())
		{
			return;
		}
		const auto action = static_cast<std::uint8_t>(subject.action());
		if (self_composite != nullptr)
		{
			m_context.entities.draw_equipment_under_body_self_composite(subject.look(), worn, action,
			                                                            subject.animation_frame(), x, y,
			                                                            subject.facing(), alpha,
			                                                            *self_composite);
			return;
		}
		m_context.entities.draw_equipment_under_body(subject.look(), worn, action, subject.animation_frame(), x,
		                                             y, subject.facing(), alpha);
	}

	void in_game_screen::register_dialogs()
	{
		// the registry is the explicit gate: only these ids can ever be opened, and each factory is the single
		// place an instance is built + wired. Registered once per screen entry, before any open().
		m_dialogs.register_dialog(dialog_id::inventory, [this]() { return make_inventory_dialog(); });
		m_dialogs.register_dialog(dialog_id::character_sheet, [this]() { return make_character_sheet_dialog(); });
		m_dialogs.register_dialog(dialog_id::minimap, [this]() { return make_minimap_dialog(); });
		m_dialogs.register_dialog(dialog_id::big_map, [this]() { return make_big_map_dialog(); });
		m_dialogs.register_dialog(dialog_id::settings, [this]()
		                          {
			                          auto settings = std::make_unique<settings_dialog>(m_context);
			                          // the System-tab session actions: Switch Character returns to character select
			                          // (still signed in), Logout returns to the main menu. Both drop the world link.
			                          settings->set_session_actions([this]() { switch_character(); },
			                                                         [this]() { leave_to_menu(); });
			                          return settings;
		                          });
		// "You have died" window: opened when the local player is killed, closed when the revive warp lands. Its
		// Revive button asks the server to revive us at the home-town spawn.
		m_dialogs.register_dialog(dialog_id::revive, [this]()
		                          { return std::make_unique<revive_dialog>([this]() { revive_character(); }); });
		// "<caster> offers to raise you": the dead player's Yes/No on a standing resurrection offer. Opened by
		// resurrect_offer, closed by its own answer, by its own lapse countdown, or by the revive warp landing
		// (a player who stood up by their own hand has nothing left to accept).
		m_dialogs.register_dialog(dialog_id::resurrect_offer, [this]()
		                          { return std::make_unique<resurrect_offer_dialog>(
		                                [this](bool accept) { send_resurrect_answer(accept); }); });
		// the Level-Up window: opened from the Character sheet, submits a staged stat-point batch to the server.
		m_dialogs.register_dialog(dialog_id::stat_allocate, [this]() { return make_stat_allocate_dialog(); });
		// the Shop window: opened by the server's shop_open (.claude/design/plans/completed/shop-dialog.md); its tabs follow the
		// shop's capability flags and every action routes back over the wire.
		m_dialogs.register_dialog(dialog_id::shop, [this]() { return make_shop_dialog(); });
		m_dialogs.register_dialog(dialog_id::spell_book, [this]() { return make_spell_book_dialog(); });
		// effects.hba -> the spell-book list + playback (dev preview). A failure here empties the whole
		// catalogue and every spell silently draws nothing, so say so rather than leaving it to be guessed.
		// The effect catalogue and its lightmaps are ALREADY loaded - the game owns them and bakes them on the
		// loading screen (helbreath_game, "loading.step_effects"). Do not load them here: that was the map-entry
		// placement the user ruled out, and re-loading would re-run the per-pixel bake on every map change.
		m_spells.load(m_context.archives);  // data/spells.json (inside effects.hba) -> the Magic tab + casting
		m_spells.preload(m_context.target, m_context.archives); // load the effects the spells compose, up front
		// data/statuses.json (the same archive): the colour each status casts over the entity carrying it.
		// Nothing to preload - the overlay reuses the silhouette bakes the depth stamp already keeps warm.
		static_cast<void>(m_status_overlays.load(m_context.archives));
		// general.hba -> the status icon row above the action bar. A failure leaves the row drawing nothing
		// (it warns for itself), which costs the icons but never the screen.
		static_cast<void>(m_status_icons.load());
		// a cast's sounds come back out here, at the world point that raised them, so they attenuate and pan
		// like any other world sound. The spell layer decides WHEN; the screen owns the mixer. A ground field's
		// loop is a voice handle the spell layer holds, moves and stops (spells.md 4.82).
		spell_player::sound_hooks spell_sounds;
		spell_sounds.play = [this](std::string_view sound_id, double world_x, double world_y,
		                           spell_player::sound_overlap overlap)
		{
			const voice_cap_policy cap_policy = overlap == spell_player::sound_overlap::restart_oldest_at_cap
			                                        ? voice_cap_policy::restart_oldest
			                                        : voice_cap_policy::refuse_newest;
			m_context.audio.play(sound_id, world_x, world_y, no_sound_source, cap_policy);
		};
		spell_sounds.start_loop = [this](std::string_view sound_id, double world_x, double world_y)
		{ return static_cast<spell_player::sound_loop>(m_context.audio.play_loop(sound_id, world_x, world_y)); };
		spell_sounds.move_loop = [this](spell_player::sound_loop loop, double world_x, double world_y)
		{ m_context.audio.set_voice_position(static_cast<voice_handle>(loop), world_x, world_y); };
		spell_sounds.stop_loop = [this](spell_player::sound_loop loop)
		{ m_context.audio.stop(static_cast<voice_handle>(loop)); };
		m_spells.set_sound_hooks(std::move(spell_sounds));
		m_dialogs.register_dialog(dialog_id::entering, []() { return std::make_unique<entering_dialog>(); });
		m_dialogs.register_dialog(dialog_id::drop_confirm, [this]()
		                          { return std::make_unique<drop_confirm_dialog>(
		                                [this](bool confirmed, bool dont_ask) { on_drop_confirm(confirmed, dont_ask); }); });
		// one amount-picker instance serves every use (drop / sell / future transfers); each open sets its own
		// result callback via set_on_result, so there is no need for a second registration or dialog_id.
		m_dialogs.register_dialog(dialog_id::quantity, [this]()
		                          { return std::make_unique<quantity_dialog>(m_context.dialog_font_regular); });
		// the world is the fallback drop target: a drop on no dialog lands on the player's tile (a future seam).
		m_dialogs.broker().set_world_drop_handler(
			[this](const drag_payload& payload) { return drop_item_on_player_tile(payload); });
	}

	std::unique_ptr<dialog> in_game_screen::make_inventory_dialog()
	{
		auto inv = std::make_unique<inventory_dialog>();
		inv->set_wearer_sex(m_player.look().sex);
		// a finished drag persists the new bag position; a double-click on a bag item equips it (server resolves
		// the slot). Both reach the screen through these handlers, the same way the Character window's unequip does.
		// Apply the move to our owned-items source FIRST (optimistic): the dialog is re-fed m_owned_items every
		// frame, so without this the next frame snaps the icon back to its old slot (the server's resnapshot may be
		// a round-trip away, and in the local test there is no server at all). The server stays authoritative - a
		// rejected move simply resnapshots the old position back over this.
		inv->set_move_handler([this](std::uint64_t guid, int x, int y, int z)
		                      {
			                      if (m_player_dead)
			                      {
				                      return; // no rearranging the bag while dead: skip the optimistic move so the
				                              // next frame's set_items snaps the icon back (the server rejects it too)
			                      }
			                      for (panel_item& owned : m_owned_items)
			                      {
				                      if (owned.guid == guid)
				                      {
					                      owned.pos_x = x;
					                      owned.pos_y = y;
					                      owned.pos_z = z;
					                      break;
				                      }
			                      }
			                      send_inventory_move(guid, x, y, z);
		                      });
		inv->set_equip_handler([this](std::uint64_t guid) { send_equip(guid); });
		// double-clicking a consumable uses it (drink a potion -> heal); the server runs the effect + consumes it.
		inv->set_use_handler([this](std::uint64_t guid) { send_use_item(guid); });
		// the bag is a drop target too: dropping a WORN item (dragged off the Character doll) here unequips it.
		inv->set_unequip_handler([this](std::uint64_t guid) { send_unequip(guid); });
		return inv;
	}

	std::unique_ptr<dialog> in_game_screen::make_character_sheet_dialog()
	{
		auto sheet = std::make_unique<character_sheet_dialog>();
		// taking a worn item off (double-click a slot, or drag it to the bag) sends an unequip; dragging a bag
		// item onto the window equips it; the live look / items / banner / stats are fed each frame from update().
		sheet->set_unequip_handler([this](std::uint64_t guid) { send_unequip(guid); });
		sheet->set_equip_handler([this](std::uint64_t guid) { send_equip(guid); });
		// the Level-Up button opens the allocate window (the manager mints + wires it via its factory)
		sheet->set_level_up_handler([this]() { m_dialogs.open(dialog_id::stat_allocate); });
		// persist the two stat-column category selections across close/open (the dialog is recreated each open): seed
		// it with the last choice and record every switch back onto the screen.
		sheet->set_selected_categories(m_sheet_cat_left, m_sheet_cat_right);
		sheet->set_category_change_handler([this](int left, int right)
		                                   { m_sheet_cat_left = left; m_sheet_cat_right = right; });
		sheet->center_in(m_context.target.ui_width(), 480);
		return sheet;
	}

	std::unique_ptr<dialog> in_game_screen::make_stat_allocate_dialog()
	{
		auto allocate = std::make_unique<stat_allocate_dialog>();
		// Apply submits the staged per-stat batch; the server validates + recomputes + re-sends the truth (stats_updated).
		allocate->set_apply_handler([this](const std::array<int, 7>& deltas) { send_allocate_stats(deltas); });
		return allocate;
	}

	spell_book_entry in_game_screen::make_spell_book_entry(const hb::shared::net::spell_cache_row& row) const
	{
		// ONE ROW FROM ITS CACHE ROW, and every number on it is the SERVER'S: what it costs, what it requires and
		// what its tooltip says all come from the spells cache row, which the server resolved from its own tables
		// at cache-build time. Nothing here invents a figure. BOTH BOOKS BUILD THROUGH HERE - the player's own rows
		// and a studying book's unknown ones (.claude/design/plans/completed/magic-shop.md sect. 5c.1) - so an unknown row's tooltip
		// quotes this character's scaled figures exactly as a known row's does.
		const int player_int = m_stats.attributes[stat_intelligence_index];
		const int player_spirit = m_stats.attributes[stat_spirit_index];
		spell_book_entry entry;
		// `id` is the INTERNAL name: the loc_spell entity ('spell.<name>.name') and the raw fallback the
		// house rule shows until that string arrives. display_id is the separate art key.
		entry.id = row.spell_name;
		entry.display_id = row.display_id;
		entry.spell_id = row.id;
		entry.circle = static_cast<int>(row.circle);
		entry.mana = static_cast<int>(row.mana_cost);
		entry.required_int = static_cast<int>(row.required_int);
		entry.required_spirit = static_cast<int>(row.required_spirit);
		entry.element = static_cast<hb::shared::game::damage_element>(row.element);
		// CASTABILITY IS DERIVED, never stored (4.17): losing the stat greys the row and unlearns nothing,
		// and restoring the points re-enables it with nothing to re-learn. The server enforces the same
		// gates at cast time (int_too_low), so this is display only.
		//
		// TWO GATES NOW, AND A ROW CAN ONLY CARRY ONE REASON. required_spirit joined the cache row because
		// the server has always gated on it and the book could not see it - a spirit-gated spell drew as
		// castable and was refused at the gate. INT is checked FIRST where both are violated: INT is the
		// stat that buys a spell in the first place, so it is the one a player is more likely to be able to
		// act on, and a single row cannot say "and also".
		entry.lock = spell_text::spell_lock::none;
		if (player_int < static_cast<int>(row.required_int))
		{
			entry.lock = spell_text::spell_lock::insufficient_int;
		}
		else if (player_spirit < static_cast<int>(row.required_spirit))
		{
			entry.lock = spell_text::spell_lock::insufficient_spirit;
		}
		// The description itself is server-authored prose and resolves through loc_spell at render time;
		// what the client supplies is the VALUES its named placeholders weave in.
		//
		// EVERY STAT-SCALED FIGURE IS THIS CHARACTER'S OWN (.claude/design/plans/spells.md 4.74). The cache row carries
		// each band as the server AUTHORED it - range, bonus, stat, floor and rate, never a finished number -
		// and the range is computed here against m_stats.attributes, the seven stats exactly as the server last
		// sent them, by the shared functions the server's own roll calls (shared/game/spell_magnitude.h). So
		// the tooltip and the roll cannot disagree by construction: a Spirit-200 Great Heal reads 109 to 291
		// where the unscaled band read 12 to 32, and a character with no stat above a band's floor reads the
		// base range, because that is what the formula pays them.
		//
		// RE-BOUND WHENEVER THE STATS MOVE: world entry and stats_updated mark the book dirty, so the hover
		// after a stat point is spent quotes the new range. A band is inputs, never a cached number.
		//
		// EACH PAIR BINDS ONLY WHEN ITS COMPUTED MAX IS ABOVE 0, and each duration only when it is above 0 -
		// the gate the old fields had, applied to the computed value. An unbound token prints VERBATIM and a
		// debug build names it once in the log (spell_text::weave), which is the visible failure the house
		// rule wants instead of a 0 that reads as content.
		const std::span<const int, game::primary_stat_count> stats(m_stats.attributes);
		const auto stat_for = [&stats](const game::magnitude_band& band)
		{ return game::primary_stat_of(band.scale_stat, stats); };
		const auto bind_range = [&entry](const char* min_token, const char* max_token, game::magnitude_range range)
		{
			if (range.max > 0)
			{
				entry.description_values.push_back({min_token, std::to_string(range.min)});
				entry.description_values.push_back({max_token, std::to_string(range.max)});
			}
		};
		const auto bind_duration = [&entry](const char* token, int milliseconds)
		{
			if (milliseconds > 0)
			{
				entry.description_values.push_back({token, spell_text::duration_text(milliseconds)});
			}
		};
		// THE SPELL'S OWN SET: its headline band - per CAST, and a heal's health or a drain's pool as much as
		// a strike's damage, still quoted as {damage_*} because the live descriptions already say so - and its
		// first status rider, whose duration and per-TICK band always describe the same status.
		bind_range("damage_min", "damage_max",
		           game::scaled_band(row.tooltip_magnitude, stat_for(row.tooltip_magnitude)));
		bind_duration("status_duration", row.tooltip_status_ms);
		bind_range("status_tick_min", "status_tick_max",
		           game::status_tick_range(row.tooltip_status_tick, stat_for(row.tooltip_status_tick)));
		// THE GROUND FIELD'S, deliberately SEPARATE tokens from the set above. A field spell's own outcome set
		// holds one `place_field` row carrying no magnitude, so its headline band is zero and {damage_min} never
		// quietly becomes a per-tick number; what a body standing in the field takes lives on the PAYLOAD set
		// that row names, and the server projects that set's first magnitude row and first status rider into
		// the tooltip_field_* bands (protocol.h, spell_cache_row). Poison Cloud and Cloud Kill have carried a
		// rider and no strike since world.db 0113 (4.74: the cloud applies, the status damages), so their
		// {field_damage_*} does not bind; Fire Wall and Fire Field carry both.
		//
		// THE FIELD AND TICK BANDS ARE PER TICK, NOT PER CAST AND NOT PER SECOND. Every authored field and
		// periodic status ticks at 1000 ms today, so per tick reads as per second, but the cadence deliberately
		// does not ride the wire - world.db 0078 refused a {tick_interval} token as "a transform, not a
		// column" - and a description states the cadence in its own prose. So there is no {field_tick} to
		// bind, and neither the token names nor this comment says "per second": the day one field ticks at
		// 500 ms the word would be a lie no data change could correct.
		bind_duration("field_duration", static_cast<int>(row.tooltip_field_duration_ms));
		bind_range("field_damage_min", "field_damage_max",
		           game::scaled_band(row.tooltip_field_magnitude, stat_for(row.tooltip_field_magnitude)));
		bind_duration("field_status_duration", row.tooltip_field_status_ms);
		bind_range("field_status_tick_min", "field_status_tick_max",
		           game::status_tick_range(row.tooltip_field_status_tick, stat_for(row.tooltip_field_status_tick)));
		return entry;
	}

	std::vector<spell_book_entry> in_game_screen::build_spell_book_rows() const
	{
		// THE PLAYER'S ROWS. A spell reaches the book by being learned (the spell_learned burst at world entry, plus
		// later acquisitions); make_spell_book_entry turns each into a row from the server's own numbers.
		std::vector<spell_book_entry> rows;
		for (const std::uint16_t spell_id : m_learned_spells)
		{
			const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(spell_id);
			if (row == nullptr)
			{
				continue; // learned, but the cache has not delivered its definition - draw nothing rather than a guess
			}
			rows.push_back(make_spell_book_entry(*row));
		}
		// STABLE ORDER. The learned set is a hash set, so its iteration order is an implementation detail that
		// may differ between runs; the book buckets rows by circle and then draws them in list order, so
		// without this two rows on one page could swap places between sessions for no reason a player could
		// see. Sorted by circle then id, which is the order the spell table itself is authored in.
		std::sort(rows.begin(), rows.end(), [](const spell_book_entry& a, const spell_book_entry& b)
		{
			return a.circle != b.circle ? a.circle < b.circle : a.spell_id < b.spell_id;
		});
		// NO FALLBACK ROWS. A book with nothing learned in it is EMPTY, in every build - the hand-written
		// fixtures that used to fill it read as real spells in a live session and were removed once Blizzard
		// existed to exercise the layout. An empty book is the honest answer to "what have I learned".
		return rows;
	}

	void in_game_screen::refresh_spell_book()
	{
		m_spell_book_dirty = false;
		// consumed here, whether or not a book is even open: a learn with no book open has nothing to advance
		const bool after_learn = m_spell_study_advance_pending;
		m_spell_study_advance_pending = false;
		if (dialog* book = m_dialogs.find(dialog_id::spell_book); book != nullptr)
		{
			// A STUDYING book re-seats its STUDY rows: a learn flips its row to known, and a gold or stat change
			// re-colours the figures - in place, still studying, on the same circle unless `after_learn` and the
			// auto-advance toggle move it on (magic-shop.md 5c.1, PM amendment 2026-09-15). The normal book
			// ignores `after_learn` entirely - set_spells only reads it while studying.
			auto* spell_book = static_cast<spell_book_dialog*>(book);
			spell_book->set_spells(spell_book->studying() ? build_spell_study_rows() : build_spell_book_rows(),
			                       after_learn);
		}
	}

	//=============================================================================
	// The magic shop - the spell book STUDYING (.claude/design/plans/completed/magic-shop.md sect. 5c.1)
	//=============================================================================

	std::vector<spell_book_entry> in_game_screen::build_spell_study_rows() const
	{
		// EVERY SPELL THE TEACHER LISTS PLUS EVERY SPELL THE PLAYER KNOWS, and every one of them carries a study
		// state: the player's own rows are `known`, and an unknown row is built by the same make_spell_book_entry
		// and then judged against the player's OWN INT, SPI and gold. That verdict is DISPLAY ONLY - the server
		// re-checks every gate on spell_learn_request and answers with the reason, so a stale figure here can
		// mislead a colour, never a purchase.
		std::vector<spell_book_entry> rows = build_spell_book_rows();
		const int player_int = m_stats.attributes[stat_intelligence_index];
		const int player_spirit = m_stats.attributes[stat_spirit_index];
		// EVERY ROW CARRIES A STUDY VERDICT, the player's own included: a studying book draws its state on every
		// row (magic-shop.md sect. 5), so a known row needs its unmet figures computed too - the row says "Known"
		// where a price would sit, and reddens a requirement the character no longer meets. The state itself is
		// already `known`, which is what spell_book_entry defaults to and what the normal book leaves it at.
		for (spell_book_entry& mine : rows)
		{
			mine.int_unmet = player_int < mine.required_int;
			mine.spirit_unmet = player_spirit < mine.required_spirit;
		}
		for (const hb::shared::net::spell_shop_row& offered : m_spell_shop_rows)
		{
			if (m_learned_spells.contains(offered.spell_id))
			{
				continue; // known: already among the player's rows above, carrying the `known` state and its figures
			}
			const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(offered.spell_id);
			if (row == nullptr)
			{
				continue; // the cache has not delivered this spell - draw nothing rather than a guess, as above
			}
			spell_book_entry entry = make_spell_book_entry(*row);
			// an unknown spell cannot be cast, so it carries no CAST lock; its gates are the study figures below
			entry.lock = spell_text::spell_lock::none;
			entry.price = offered.price;
			// not for sale is the wire's own constant (and anything below it is malformed, so it reads the same)
			if (offered.price <= hb::shared::net::spell_shop_price_not_for_sale)
			{
				entry.study = spell_study_state::not_for_sale;
			}
			else
			{
				entry.int_unmet = player_int < entry.required_int;
				entry.spirit_unmet = player_spirit < entry.required_spirit;
				entry.gold_unmet = m_player_gold < offered.price;
				entry.study = (entry.int_unmet || entry.spirit_unmet || entry.gold_unmet) ? spell_study_state::short_of
				                                                                          : spell_study_state::learnable;
			}
			rows.push_back(std::move(entry));
		}
		// THE BOOK'S ORDER, circle then id - the order build_spell_book_rows already keeps - so a learned row
		// stays exactly where it stood as an unknown one, and learning never reshuffles the page being read.
		std::sort(rows.begin(), rows.end(), [](const spell_book_entry& a, const spell_book_entry& b)
		{
			return a.circle != b.circle ? a.circle < b.circle : a.spell_id < b.spell_id;
		});
		return rows;
	}

	std::string in_game_screen::spell_study_title() const
	{
		// The teacher's NAME is server-authored content: it resolves through the content cache and shows RAW on a
		// miss. Only the frame of the sentence is ours, in lang.json.
		namespace loc = hb::shared::game::localization;
		std::string teacher;
		if (const auto remote = m_remote_entities.find(m_spell_shop_npc_guid); remote != m_remote_entities.end())
		{
			if (const hb::shared::net::creature_cache_row* creature = m_context.content.creature_of(remote->second.creature_id);
			    creature != nullptr)
			{
				teacher = m_context.content.localization().resolve(loc::ns_creature, creature->internal_name,
				                                                   loc::field_name, creature->internal_name);
			}
		}
		if (teacher.empty())
		{
			return std::string(lang::get("spellbook.title")); // no teacher to name: the book's own title
		}
		return std::vformat(lang::get("spellbook.study_title"), std::make_format_args(teacher));
	}

	void in_game_screen::begin_spell_study(const hb::shared::net::spell_shop_open& open)
	{
		// ONE SHOP AT A TIME INSIDE AN INTERACTION: the server closed an open item shop when it opened this one, so
		// its window goes too. The guid is cleared FIRST, so the per-frame "the player closed the shop" check does
		// not read this close as a leave; a shop confirm still up belongs to that shop and goes with it.
		if (m_shop_npc_guid != 0)
		{
			m_shop_npc_guid = 0;
			m_shop_stock.clear();
			m_shop_sold.clear();
			m_dialogs.close(dialog_id::shop_confirm);
			m_dialogs.close(dialog_id::shop);
		}
		const bool already_studying = m_spell_shop_npc_guid != 0;
		m_spell_shop_npc_guid = open.npc_guid;
		m_spell_shop_rows.assign(open.spells.begin(), open.spells.end());
		// the study REPLACES the conversation bar, as the item shop's window does (spell_shop_open sends no
		// npc_interact_end, so closing the bar is the client's job)
		if (m_npc_bar.active() && m_npc_bar.npc_guid() == open.npc_guid)
		{
			m_npc_bar.close();
		}
		// STUDYING DISARMS, AND NEVER ARMS: whatever was armed goes before the book turns into a shop
		disarm_spell();
		// Remember what the book WAS, so ending the study can put it back. A second spell_shop_open while already
		// studying keeps the first answer: the book the player had is the one from before the FIRST open.
		if (!already_studying)
		{
			m_study_opened_book = !m_dialogs.is_open(dialog_id::spell_book);
		}
		// MINT THE BOOK STUDYING, whether one is open or not. open() replaces an open instance in place and keeps
		// its position, and a freshly minted book builds no dev tabs (spell_book_dialog::begin_study). The factory
		// reads m_spell_shop_npc_guid, which is why it is set above.
		m_dialogs.open(dialog_id::spell_book);
		hb::log::info("spell shop: studying with npc {} (shop {}, {} spell(s), book {})", open.npc_guid,
		              open.spell_shop_id, open.spells.size(), m_study_opened_book ? "opened" : "switched");
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "spell_study_opened", [&](journal_fields& fields)
		{
			fields.add("npc", open.npc_guid)
				.add("shop", open.spell_shop_id)
				.add("spells", open.spells.size())
				.add("opened_book", static_cast<int>(m_study_opened_book));
		});
#endif
	}

	void in_game_screen::end_spell_study(bool book_already_closed)
	{
		if (m_spell_shop_npc_guid == 0)
		{
			return;
		}
		const std::uint32_t teacher = m_spell_shop_npc_guid;
		// cleared FIRST: the book factory reads it, so the re-mint below comes back in NORMAL mode
		m_spell_shop_npc_guid = 0;
		m_spell_shop_rows.clear();
		// m_pending_learn_spell_id is deliberately KEPT. A learn asked for out of range is answered with
		// npc_interact_end FIRST and spell_learned(not_available) second, and that refusal still has to be spoken
		// after the study is gone.
		//
		// A learn confirm still up belongs to a shop that no longer exists (its Yes would send nothing).
		m_dialogs.close(dialog_id::shop_confirm);
		// LEAVE THE PLAYER WITH WHAT THEY HAD: a book the study opened closes (if it is not already gone), and a
		// book that PREDATES the study always comes back in normal mode - re-minted in place, which brings its dev
		// tabs back and keeps its position. That holds whether the studying book is still open (npc_interact_end /
		// a walk out of range / another shop opening) or the player just dismissed it themselves
		// (book_already_closed): a book from before the study is never left closed just because the player closed
		// the STUDYING view of it. One path re-mints in both cases - m_dialogs.open() replaces an open instance in
		// place and mints a fresh one when there is none, so book_already_closed needs no separate branch here.
		if (m_study_opened_book)
		{
			if (!book_already_closed && m_dialogs.is_open(dialog_id::spell_book))
			{
				m_dialogs.close(dialog_id::spell_book);
			}
		}
		else
		{
			m_dialogs.open(dialog_id::spell_book);
		}
		m_study_opened_book = false;
		hb::log::info("spell shop: study with npc {} ended ({})", teacher,
		              book_already_closed ? "book closed" : "interaction ended");
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "spell_study_ended", [&](journal_fields& fields)
		{
			fields.add("npc", teacher).add("via", book_already_closed ? "book_closed" : "interaction_end");
		});
#endif
	}

	void in_game_screen::send_spell_shop_open_request(std::uint32_t npc_guid, std::uint32_t offering_id)
	{
		if (!m_networked)
		{
			return; // spell shops are server-run; a local test has no server to answer
		}
		hb::shared::net::spell_shop_open_request request;
		request.npc_guid = npc_guid;
		request.offering_id = offering_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_spell_learn_request(std::uint16_t spell_id)
	{
		if (!m_networked || m_spell_shop_npc_guid == 0 || spell_id == 0)
		{
			return; // the study ended under an open confirm (or a fixture row): nothing to ask anyone
		}
		hb::shared::net::spell_learn_request request;
		request.npc_guid = m_spell_shop_npc_guid;
		request.spell_id = spell_id;
		m_connection.queue(request.serialize());
		m_pending_learn_spell_id = spell_id;
		// NO SOUND HERE ON PURPOSE. 1999's request sound is E14, the interface click, and the confirm's Yes has
		// already played exactly that (ui_button_click, the kit click every button plays) - a second copy in the
		// same frame would only double it.
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "spell_learn_requested", [&](journal_fields& fields)
		{
			fields.add("spell", spell_id).add("npc", request.npc_guid);
		});
#endif
	}

	void in_game_screen::announce_spell_learn_result(std::uint16_t spell_id, game::spell_learn_result result)
	{
		// EVERY REFUSAL NAMES ITS REASON (magic-shop.md sect. 4), where 1999 printed one failure line for all of
		// them. `refused` stays generic on purpose: the server sends it when every gate passed and the write
		// failed, which is no fault the player can act on.
		std::string_view line_id;
		switch (result)
		{
		case game::spell_learn_result::learned: line_id = "spellbook.learn.learned"; break;
		case game::spell_learn_result::not_enough_gold: line_id = "spellbook.learn.not_enough_gold"; break;
		case game::spell_learn_result::int_too_low: line_id = "spellbook.learn.int_too_low"; break;
		case game::spell_learn_result::spirit_too_low: line_id = "spellbook.learn.spirit_too_low"; break;
		case game::spell_learn_result::already_known: line_id = "spellbook.learn.already_known"; break;
		case game::spell_learn_result::not_for_sale: line_id = "spellbook.learn.not_for_sale"; break;
		case game::spell_learn_result::not_available: line_id = "spellbook.learn.not_available"; break;
		case game::spell_learn_result::level_too_low: line_id = "spellbook.learn.level_too_low"; break;
		case game::spell_learn_result::refused:
		default: line_id = "spellbook.learn.refused"; break;
		}
		// the spell's NAME resolves through the content cache (raw internal name on a miss, the raw id when the
		// cache has not delivered the spell at all) - server content is never pre-resolved into lang.json
		namespace loc = hb::shared::game::localization;
		std::string name = std::to_string(spell_id);
		if (const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(spell_id); row != nullptr)
		{
			name = m_context.content.localization().resolve(loc::ns_spell, row->spell_name, loc::field_name,
			                                                row->spell_name);
		}
		show_notice_text(std::vformat(lang::get(line_id), std::make_format_args(name)), ground_notice_seconds);
		if (result == game::spell_learn_result::learned)
		{
			// 1999's E23, the success sting - bound as an event in sounds.hba, never named here
			m_context.audio.play(sound_bindings::event("spell_learned"));
		}
	}

	std::unique_ptr<dialog> in_game_screen::make_spell_book_dialog()
	{
		// A STUDY IN PROGRESS MINTS THE BOOK STUDYING (magic-shop.md 5c.1): begin_spell_study opens this factory
		// with m_spell_shop_npc_guid already set, and end_spell_study clears it before re-minting, so the player's
		// own book button - which only ever opens a book when no study is running - never enters study mode.
		const bool studying = m_spell_shop_npc_guid != 0;
		std::vector<spell_book_entry> rows = studying ? std::vector<spell_book_entry>{} : build_spell_book_rows();

		// the dev Magic page: every data-driven display entry, armed by its display_id. Its NAMES are gone -
		// spells.json no longer carries one - so the page lists the raw ids, which is what it always wanted to
		// be: an effect-authoring harness, not a player surface.
		std::vector<std::string> preview_spell_ids;
		for (const spell_player::spell_entry& entry : m_spells.spells())
		{
			preview_spell_ids.push_back(entry.id);
		}
		// arming an effect and arming a spell are mutually exclusive (only one thing casts on the next click)
		spell_book_callbacks callbacks;
		callbacks.on_select_effect = [this](const std::string& effect_id)
		{
			m_cast_effect_id = effect_id;
			m_cast_spell_id.clear();
			m_cast_spell_row_id = 0;
			m_cast_arm = spell_arm_state::none; // an effect and a spell are mutually exclusive arms
		};
		callbacks.on_select_spell = [this](const spell_arm& armed) { arm_spell(armed); };
		callbacks.on_clear = [this]()
		{
			m_cast_effect_id.clear();
			disarm_spell();
		};
		callbacks.on_set_blend = [this](std::optional<effect_player::blend_mode> blend)
		{ m_cast_blend_override = blend; };
		// Yes on a learnable row's confirm. send_spell_learn_request re-checks that the study is still open, so a
		// confirm that outlived its book sends nothing.
		callbacks.on_learn_spell = [this](std::uint16_t spell_id) { send_spell_learn_request(spell_id); };
		// STUDY MODE: the footer's auto-advance toggle (magic-shop.md 5c.1, PM amendment 2026-09-15). The book
		// holds only the session control's live value; persisting it here is what makes the choice survive a
		// restart, the same idiom shop_skip_sell_confirm's "skip this dialog" tick already uses.
		callbacks.on_set_study_auto_advance = [this](bool on)
		{
			m_context.game.spell_study_auto_advance = on;
			if (m_context.persist_game_settings)
			{
				m_context.persist_game_settings();
			}
		};
		auto book = std::make_unique<spell_book_dialog>(std::move(rows), m_effects.ids(),
		                                                std::move(preview_spell_ids), std::move(callbacks));
		if (studying)
		{
			// before its first draw: no dev tabs. The toggle seeds from the player's persisted choice - default
			// on - so a fresh study session (a new NPC, or re-opening this one) always starts where they left it.
			book->begin_study(spell_study_title(), build_spell_study_rows(), m_context.game.spell_study_auto_advance);
		}
		return book;
	}

	//=============================================================================
	// Casting - TWO CLICKS, and the wind-up starts on the first (spells.md 4.32, amended)
	//
	// A cast is: pick the spell in the book (ARM - spell_arm_request, and the server answers by starting the
	// wind-up), then click the target tile (RELEASE - spell_release_request carries the aim). The wind-up
	// runs BETWEEN the two clicks, which is the whole reason the request is split: the player is winding up
	// before they have pointed at anything, exactly as the original did (Client/Game.cpp:32491 sends the
	// motion command at SELECT time and only then enters pointing mode).
	//
	// Nothing here predicts. The wind-up, the root and the payload are all the server's, so
	// the player never sees a cast the server did not authorise and the client never roots a caster the
	// server has not rooted. The client's only decisions are WHICH spell and WHERE.
	//=============================================================================

	void in_game_screen::arm_spell(const spell_arm& armed)
	{
		// A RE-ARM REPLACES THE ARM (spells.md 4.35d), and this used to be a refusal: while a server spell was
		// armed the client returned here without sending, because the server dropped a second
		// spell_arm_request silently. Both halves are gone - the server now cancels the old cast
		// unconditionally and arms the new one - and a client that still refused would leave re-arm broken
		// from the other side: the book's highlight has ALREADY moved to the new row by the time this is
		// called, so refusing meant the screen said one spell and the server held another.
		//
		// The old arm's cancel comes back as spell_cast_cancelled BEFORE the new spell_cast_begin, and that
		// echo is what takes the old rune circle, pose, voice and overhead name down. Nothing is torn down
		// here: the wind-up is the server's, so its end is the server's too. What IS recorded is that an echo
		// is coming, so handle_spell_cast_cancelled does not read it as the world cancelling the NEW arm the
		// player just made (which would clear a selection the server is about to honour - the wedge this
		// whole section exists to avoid).
		const bool replacing_server_arm = m_networked && m_cast_spell_row_id != 0 &&
		                                  (m_cast_arm != spell_arm_state::none || is_charging_spell());
		if (replacing_server_arm && armed.spell_id == 0)
		{
			// THE NEW ARM IS LOCAL-ONLY (the dev Magic page, spell id 0), so no spell_arm_request follows to
			// displace the old one and the server would keep a rooted caster armed for a cast the player has
			// walked away from. Sent HERE, before the state below overwrites it, so the journal names the arm
			// being dropped rather than the one replacing it.
			send_spell_cancel();
		}
		if (replacing_server_arm)
		{
			m_cast_cancel_echo_pending = true;
		}
		// SELECTING A SPELL ARMS IT AND ASKS FOR THE WIND-UP - and does nothing else locally: no pose, no
		// rune circle, no voice, no movement root. Every one of those is the server's answer (spell_cast_begin),
		// so a refused arm looks like nothing happened rather than like a cast that fizzled halfway.
		m_cast_spell_id = armed.display_id;
		m_cast_spell_row_id = armed.spell_id;
		m_cast_effect_id.clear();
		m_cast_arm = spell_arm_state::armed;
		// the facing the caster already has: there is no aim to face yet, and the release will overwrite it.
		// This request is ALSO what cancels any previous arm - the server does that on arrival, before its own
		// gates (4.35d) - so a re-arm sends no separate cancel. A no-op for a local-only arm.
		send_spell_arm(m_cast_spell_row_id, static_cast<game::direction>(m_player.facing()));
	}

	void in_game_screen::cast_armed_spell(int screen_x, int screen_y)
	{
		if (m_cast_spell_id.empty())
		{
			return;
		}
		const game::tile_coord cursor_tile = tile_at_screen(screen_x, screen_y);
		// AIM IS ENTITY THEN TILE, FOR EVERY SPELL - "what was clicked, and if nothing was clicked, where".
		//
		// The pick used to run only for target_kind == entity, and that left every ground-aimed spell aiming at
		// the GROUND TILE UNDER THE CURSOR rather than at the body the player clicked. Those are not the same
		// tile: picking is a pixel-perfect hitmask test over the whole silhouette, so a standing humanoid's art
		// covers tiles one to two rows NORTH of the tile it occupies (measured: 45 of a male's 71 pickable rows
		// - 63% - resolve to the wrong tile, 65% female, 32% for a creature; only the bottom 26 px agree). A
		// ward resolves at radius 0, so one tile off was a total miss on a target the player had clicked dead on.
		//
		// So the pick runs unconditionally and the ENTITY'S OWN TILE becomes the aim. It is deliberately NOT
		// gated on the spell's targeting flags either: whether an entity is a LEGAL target is the server's
		// judgement (spells.md 4.56 - the tolerance here is bounded client trust), and this side's only job is
		// to report honestly what was under the click. The server resolves target_id against its own entity
		// list and uses the tile only as the fallback, so a client-supplied tile is never trusted for a named
		// entity.
		//
		// SAME ORDERING AS A CLICK-TO-ATTACK (self_pick_at): the entity under the pixel wins, and our own body
		// only wins where our art is what is actually drawn there - which is what makes a self-cast land on
		// ourselves instead of on the ground two tiles north of our feet. A pick that is not `identifiable` is
		// no pick at all (id 0), and falls through to the cursor's tile like bare ground.
		//
		// pointer_on_self's generous box is NOT consulted: it is a whole tile wide and swallows entities that
		// merely overlap it, and a click on our own foot TILE that misses our silhouette already carries that
		// tile as the cursor's own aim.
		const cursor_pick hit = pick_at(screen_x, screen_y);
		const self_pick self = self_pick_at(screen_x, screen_y, hit);
		const remote_entity* picked = (!self.hides_pick && hit.identifiable) ? remote_of(hit.id) : nullptr;
		std::uint32_t target_id = 0;
		game::tile_coord tile = cursor_tile;
		if (picked != nullptr && picked->sim != nullptr)
		{
			target_id = hit.id;
			tile.x = picked->sim->tile_x();
			tile.y = picked->sim->tile_y();
		}
		else if (self.on_sprite)
		{
			target_id = m_player.id();
			tile.x = m_player.tile_x();
			tile.y = m_player.tile_y();
		}
		// the cast launches from the caster's tile toward the aim; the facing is computed the same way the
		// player turns (direction_to) and rides the request, so the server composes from the same direction.
		// A SELF-CAST HAS NO DIRECTION - direction_to returns south for a zero delta - so the caster keeps the
		// facing it already has rather than snapping south the moment it targets itself.
		const bool aiming_at_own_tile = tile.x == m_player.tile_x() && tile.y == m_player.tile_y();
		game::direction dir = static_cast<game::direction>(m_player.facing());
		if (!aiming_at_own_tile)
		{
			dir = game::direction_to(m_player.tile_x(), m_player.tile_y(), tile.x, tile.y);
		}
		// THE AIM GOES TO THE SERVER. Everything the player sees of the cast comes back - the wind-up on every
		// observer (spell_cast_begin, already running by now), the tiles it covers and when
		// (spell_cast_resolved), and the numbers (spell_hit). The client composes none of it: a locally
		// invented footprint would draw ice on tiles the resolver never touched, which is the one thing a
		// renderer must not do.
		//
		// THE CASTER TURNS TO FACE THE AIM at the click. This is presentation, not authority - the server
		// sets the direction it composes from off the same request - and it is what stops the character
		// standing the wrong way for the remainder of the wind-up.
		m_player.set_direction(static_cast<std::uint8_t>(dir));
		send_spell_release(m_cast_spell_row_id, target_id, tile.x, tile.y, dir);
#ifdef DEF_CLAUDE_TESTING
		journal_cast_aim(target_id, tile, cursor_tile, picked == nullptr && self.on_sprite);
#endif

		if (m_cast_spell_row_id != 0)
		{
			// THE AIM IS ON THE WIRE AND THE ARM IS NOT SPENT. Two things follow from that, and they are the
			// heart of the two-step cast:
			//
			//  - The spell stays ARMED - the book keeps its row lit, the cursor keeps its cast frame - because
			//    an aim can be refused (out of range, no valid target, forbidden) and a refused aim leaves the
			//    cast armed and re-clickable. Disarming here would make every mis-click cost a whole wind-up.
			//  - Further world clicks are swallowed until the server answers, because the server DROPS a second
			//    release against one arm as an anti-cheat signal. `released` is what makes that click a
			//    recorded no-op instead of a packet that vanishes.
			m_cast_arm = spell_arm_state::released;
			return;
		}
		// NO SERVER SPELL BEHIND THIS ARM (the dev Magic page): nothing was sent, so nothing is coming back.
		// The local composition still runs, which is what keeps effect authoring possible against spells.json
		// entries no world.db row exists for - and it carries its own movement lock, since there is no
		// spell_cast_begin to root the caster. A real spell deliberately does NOT take this path: it would
		// draw the cast twice, once invented and once resolved.
		const double from_x = m_player.tile_x() * tile_pixels + tile_pixels / 2.0;
		const double from_y = m_player.tile_y() * tile_pixels + tile_pixels / 2.0;
		const double to_x = tile.x * tile_pixels + tile_pixels / 2.0;
		const double to_y = tile.y * tile_pixels + tile_pixels / 2.0;
		m_spells.cast(m_cast_spell_id, dir, from_x, from_y, to_x, to_y,
		              cast_launch_fraction * caster_body_height);
		m_cast_lock_seconds = m_spells.cast_length(m_cast_spell_id);
		if (m_cast_lock_seconds > 0.0)
		{
			m_has_move_goal = false;
			m_path.clear();
			m_path_index = 0;
		}
		// A LOCAL-ONLY CAST CONSUMES ITS ARM AT THE CLICK, because nothing is coming back to consume it later.
		// A SERVER spell returned above and is disarmed by its resolve (or by a refusal that ends it), which
		// is what lets a refused aim be re-clicked.
		disarm_spell();
	}

	void in_game_screen::disarm_spell()
	{
		m_cast_spell_id.clear();
		m_cast_spell_row_id = 0;
		m_cast_arm = spell_arm_state::none;
		// THE LOCAL CAST IS OVER, so no cancel echo is owed to anything any more. This is the one reset point
		// for the counter and it is why cancel_armed_cast disarms BEFORE it counts its own echo: every route
		// that ends a cast (the resolve, a refusal, a death, a warp, the book's clear) already comes through
		// here, so a counter left standing by a race cannot outlive the cast it was protecting.
		m_cast_cancel_echo_pending = false;
		if (dialog* book = m_dialogs.find(dialog_id::spell_book); book != nullptr)
		{
			static_cast<spell_book_dialog*>(book)->clear_selection();
		}
	}

	bool in_game_screen::has_cancellable_cast() const
	{
		// ANY cast the player can still call off, and after spells.md 4.35 point 4 that is all of them: armed
		// and unaimed, aimed and waiting for the resolve, or winding up with the arm already gone. The one
		// state that is NOT cancellable is a cast that has resolved, and by then there is nothing here to see.
		return !m_cast_spell_id.empty() || is_charging_spell();
	}

	void in_game_screen::cancel_armed_cast()
	{
		// THE PLAYER GAVE THIS CAST UP - the right-click, or a step they asked for. One helper for both,
		// because the two used to disagree: the right-click tore down locally and told nobody, so the server
		// kept a rooted caster armed and then dropped the player's NEXT spell as a duplicate arm, and moving
		// was refused outright (move_reject reason 5). Both are gone; this is the client half of 4.35c.
		// A local-only arm (the dev Magic page) never reached the server, so there is nothing there to release.
		const bool server_cast = m_networked && (m_cast_spell_row_id != 0 || is_charging_spell());
		if (server_cast)
		{
			send_spell_cancel(); // sent BEFORE the teardown, so its journal row still names the live cast
		}
		m_cast_lock_seconds = 0.0; // the LOCAL-only cast hold, if this was a dev-page cast
		// the wind-up's own output goes with the wind-up: pose, rune circle, charge voice, overhead name
		end_local_wind_up();
		m_say.clear_cast(m_player.id());
		disarm_spell(); // arm state + the book's row highlight, and it zeroes the echo counter
		if (server_cast)
		{
			// The echo is counted AFTER disarm_spell zeroed the counter, so the spell_cast_cancelled coming
			// back is recognised as our own doing rather than as the world taking a cast away.
			m_cast_cancel_echo_pending = true;
		}
	}

	void in_game_screen::apply_cast_notice(hb::shared::net::notice_code code)
	{
		// WHAT A REFUSAL DOES TO THE ARM, and the three groups are genuinely different (spells.md 4.32,
		// amended). A REFUSAL is what this handles and all it handles: a cast the WORLD took away arrives as
		// spell_cast_cancelled instead (4.35), a separate message with its own handler. The two overlap on
		// death and on a warp, where the server sends both - the cancel retracts the circle on every observer,
		// the notice explains it to the caster - and both are idempotent, so their order does not matter.
		// What no longer reaches here at all is a PLAYER'S own cancel: a right-click, a step or a re-arm
		// carries no notice by design, so cast_interrupted (15) now means strictly death or warp.
		switch (code)
		{
		case hb::shared::net::notice_code::out_of_range:
		case hb::shared::net::notice_code::no_valid_target:
		case hb::shared::net::notice_code::magic_forbidden:
		case hb::shared::net::notice_code::already_protected:
		case hb::shared::net::notice_code::safe_mode_forbids:
			// AN AIM REFUSAL REFUSES THE CLICK, NEVER THE CAST. The wind-up is real and either still running
			// or already over with the arm still held, so the spell goes back to ARMED and the next click
			// re-aims it for free. Making a mis-click cost another full wind-up would be a worse game and is
			// not what the server does - an arm ends when it is CAST or CANCELLED, and by nothing else (4.35a2).
			//
			// already_protected belongs HERE and not with the refused arms (4.46). The ward is refused at the
			// AIM gate, before a point of mana is spent, and the protections are tile-aimed - so the very next
			// tile may hold an unwarded ally. Dropping the arm would charge a second wind-up for pointing at
			// the one square that was already covered, which is the mis-click case this group exists for.
			//
			// safe_mode_forbids belongs here too, and it is the one member RE-AIMING DOES NOT FIX - the cast
			// is refused by the player's own attack mode, so every tile answers the same way. It is in this
			// group because of what the group actually protects: the arm, when the server refused before
			// arming anything and nothing was spent. The recovery is Ctrl+A and a second click, and charging
			// a full wind-up for a toggle is exactly the tax the group exists to avoid. Holding the arm also
			// keeps the book's lit row honest - the spell is still armed, because the server never took it.
			if (m_cast_arm == spell_arm_state::released)
			{
				m_cast_arm = spell_arm_state::armed;
			}
			break;
		case hb::shared::net::notice_code::cast_interrupted:
		case hb::shared::net::notice_code::cast_failed:
			// THE CAST IS OVER WITHOUT RESOLVING - a fizzled roll, a death, a warp. (There is no fourth case
			// any more: an arm no longer expires, so "the aim window ran out" cannot happen - 4.35a.) Release
			// the wind-up (otherwise the caster holds the charge pose, and the circle at their feet, until the
			// effect runs out on its own) and drop the arm with it. spell_cast_cancelled does the same work
			// and usually arrives first; both are idempotent, so whichever lands second is a no-op.
			m_cast_lock_seconds = 0.0;
			end_local_wind_up();
			m_say.clear_cast(m_player.id());
			disarm_spell();
			break;
		case hb::shared::net::notice_code::not_enough_mana:
		case hb::shared::net::notice_code::spell_on_cooldown:
		case hb::shared::net::notice_code::int_too_low:
		case hb::shared::net::notice_code::level_too_low:
		case hb::shared::net::notice_code::spirit_too_low:
			// A REFUSED ARM. No wind-up was ever started and no spell_cast_begin was broadcast, so there is
			// nothing to end - but the book lit a row the server never armed, and it has to stop saying so.
			//
			// The three stat codes (18/22/23) are ONE refusal split three ways for the WORDING alone: the
			// same gate, at the same moment, having armed the same nothing. They must never drift apart
			// here - what a stat shortfall does to the arm cannot depend on which stat it was.
			disarm_spell();
			break;
		case hb::shared::net::notice_code::status_forbids:
			// A STATUS ON US REFUSED THE ACTION, and it is the one code whose meaning depends on OUR OWN ARM
			// STATE (protocol.h notice_code 21). One value serves both cast gates because the server is exact
			// about which state each leaves behind, so the two can never disagree:
			//
			//   armed    - the ARM gate refused and the server armed NOTHING. Same as the refused-arm group
			//              above: no wind-up ran, but the book lit a row that does not exist. Drop it.
			//   released - the RELEASE gate refused. The server STILL HOLDS the arm and spent nothing, so this
			//              is an AIM refusal: walk back to armed and the next click re-aims for free. Losing
			//              the arm here would charge a second wind-up for a status the player has to wait out
			//              either way, and would also disagree with the server about what is armed.
			//   none     - an ATTACK or a PICKUP was refused. There is no cast to fix; the notice line is the
			//              whole of the client's answer.
			//
			// Written as one case rather than folded into either group because it belongs to NEITHER: both
			// groups act unconditionally, and the whole point of this code is that the correct action is not
			// knowable from the code alone.
			if (m_cast_arm == spell_arm_state::armed)
			{
				disarm_spell();
			}
			else if (m_cast_arm == spell_arm_state::released)
			{
				m_cast_arm = spell_arm_state::armed;
			}
			break;
		default:
			break; // every other notice is about something that is not a cast
		}
	}

	void in_game_screen::begin_server_wind_up(double charge_seconds, hb::shared::game::direction facing)
	{
		end_charge_output(); // a second begin replaces the first rather than stacking two circles
		m_server_cast_seconds = charge_seconds;
		// rooted for the wind-up, exactly as the server has us rooted: drop any walk in progress so the
		// caster stops where they stand rather than being rubber-banded back a step at a time
		m_has_move_goal = false;
		m_path.clear();
		m_path_index = 0;
		m_player.set_direction(static_cast<std::uint8_t>(facing));
		m_player.start_action(game::entity_action::spell_charge);

		// the feet effect, paced to fill the wind-up however the sheet was authored
		const double feet_x = m_player.tile_x() * tile_pixels + tile_pixels / 2.0;
		const double feet_y = m_player.tile_y() * tile_pixels + tile_pixels / 2.0;
		// ground_level: it plays at the caster's own feet, so it draws UNDER them - in the air it covers the
		// very character casting it. The HANDLE is kept because the wind-up has reasons to end before the art
		// does: a refusal, a death, a warp (IS-0011).
		m_charge_effect = m_effects.spawn_once(spell_charge_effect, feet_x, feet_y, m_context.target,
		                                       m_context.archives, charge_seconds, true);

		// The wind-up voice line, through the same character binding every other player sound uses (the
		// manifest binds `cast` -> char_spellcast for both sexes), at the clip's NATURAL SPEED - for our own
		// caster exactly as for everyone else's, which is what 1999 did (spells.md 4.82). It used to be
		// resampled to fill the wind-up, about 1.6x fast and high over a 1280 ms cast; the user reversed that.
		// The clip can therefore outlast the wind-up, so a cast that FIRES lets it finish (see
		// handle_spell_cast_resolved) and only an abandoned one cuts it.
		m_charge_voice = m_context.audio.play_stoppable(
			sound_bindings::character(sound_bindings::character_sound::cast, m_player.look().sex), feet_x,
			feet_y, m_player.id());
	}

	void in_game_screen::end_local_wind_up()
	{
		if (m_server_cast_seconds <= 0.0)
		{
			return;
		}
		m_server_cast_seconds = 0.0;
		// END THE WIND-UP'S OWN OUTPUT with the wind-up (IS-0011). Both stops are unconditional: a handle
		// whose instance/voice already finished on its own matches nothing, so there is nothing here to test
		// for. This matters beyond the local caster - the rune circle drawn for a REMOTE cast lives for the
		// server's whole cast_ms, and a caster who is refused, dies, warps or leaves view would otherwise
		// leave it burning on empty ground.
		end_charge_output();
		if (!m_player_dead)
		{
			m_player.start_rest(); // settle out of the charge pose
		}
	}

	void in_game_screen::end_charge_output()
	{
		m_effects.stop(m_charge_effect);
		m_context.audio.stop(m_charge_voice);
		m_charge_effect = invalid_effect_handle;
		m_charge_voice = invalid_voice_handle;
	}

	void in_game_screen::announce_cast_name(std::uint32_t caster_id, std::uint16_t spell_id)
	{
		// THE SPELL'S NAME, never the caster's (4.11): who cast it is answered by which character is playing
		// the animation, and the hover nameplate still answers "who is that" independently.
		const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(spell_id);
		if (row == nullptr || row->spell_name.empty())
		{
			return; // the cache has never delivered this spell: say nothing rather than invent a label
		}
		// server-authored content, resolved through the cache with the RAW internal name as the fallback, so
		// an un-localized spell reads `blizzard` over the caster on purpose (the house localization rule)
		namespace loc = hb::shared::game::localization;
		m_say.announce_cast(caster_id, m_context.content.localization().resolve(
		                                   loc::ns_spell, row->spell_name, loc::field_name, row->spell_name));
	}

	//=============================================================================
	// Spells on the wire (.claude/design/plans/spells.md; protocol.h 0x00BB-0x00BF + 0x00C6 inbound, 0x00C3-0x00C5
	// outbound)
	//
	// The whole slice in one sentence: the client asks, and renders exactly what comes back. It sends the arm
	// and the release (spell_arm_request / spell_release_request) and composes nothing of its own from them -
	// the wind-up on every observer, the tiles the cast covers and when, the numbers and the statuses are all
	// server-stated, and each of the five inbound messages below turns one of those statements into pixels.
	//
	// The aim is one of those statements: spell_cast_resolved carries aim_x / aim_y - the tile the resolver
	// centred its area outcome on - because a spell's authored climax has to land there and the beat list
	// cannot answer it (an area's farthest beat is its own corner, not the aim). It is NOT read from
	// spell_cast_begin, which is broadcast at ARM before any aim exists.
	//=============================================================================

	void in_game_screen::send_spell_arm(std::uint16_t spell_id, hb::shared::game::direction facing)
	{
		if (spell_id == 0 || !m_networked)
		{
			return; // an arm with no server spell behind it (the dev harness), or an offline screen
		}
		// STEP 1. This is what starts the wind-up, and it carries NO AIM because there is none yet - the
		// player has picked a spell and not yet pointed at anything. The server runs the aimless gates and
		// answers with spell_cast_begin, which is where the pose, the circle and the voice come from.
		hb::shared::net::spell_arm_request arm;
		arm.spell_id = spell_id;
		arm.direction = static_cast<std::uint8_t>(facing);
		m_connection.queue(arm.serialize());
	}

	void in_game_screen::send_spell_release(std::uint16_t spell_id, std::uint32_t target_id, int tile_x,
	                                        int tile_y, hb::shared::game::direction facing)
	{
		if (spell_id == 0 || !m_networked)
		{
			return; // an arm with no server spell behind it (the dev harness), or an offline screen
		}
		// STEP 2. It may arrive DURING the wind-up or after it: the server resolves at the moment its own
		// cast_ms elapses either way (protocol.h, spell_release_request), so this is never gated on the
		// wind-up having finished - gating it would put a click's worth of delay on every cast for nothing.
		hb::shared::net::spell_release_request release;
		release.spell_id = spell_id;
		release.target_id = target_id;
		// the aim ALWAYS rides, even for an entity-aimed spell: the fields are fixed-size and the server
		// validates whichever one the spell's target_kind makes meaningful
		release.tile_x = static_cast<std::uint16_t>(std::max(0, tile_x));
		release.tile_y = static_cast<std::uint16_t>(std::max(0, tile_y));
		release.direction = static_cast<std::uint8_t>(facing);
		// SAFE ATTACK MODE, sampled HERE and not at the arm (spells.md 4.36/4.58) - the release click is the
		// cast's swing, so the mode is read at the commit exactly as melee reads it per blow, and the server
		// snapshots it onto the cast so a toggle mid-flight cannot re-judge beats already in the air.
		//
		// 1 = protected (allies AND the caster are skipped), 0 = everything in the area is struck, the caster
		// included. This is the ONLY thing standing between a player and their own Blizzard now that every
		// spell is 1/1/1 on its targeting columns, so it is read through an accessor rather than recomputed
		// here.
		//
		// THE LATCH ALONE - spell_safe_attack_armed() does not consult a held Ctrl, and that is the whole
		// difference from the melee sampler beside it: CTRL IS PHYSICAL ALLIED COMBAT ONLY (user rule,
		// 2026-09-07). A player turns the mode off with Ctrl+A and then casts on themselves or an ally with
		// no modifier held; holding Ctrl while casting changes nothing about this byte.
		release.safe_attack = spell_safe_attack_armed() ? 1 : 0;
		m_connection.queue(release.serialize());
	}

	void in_game_screen::send_spell_cancel()
	{
		if (!m_networked)
		{
			return; // an offline screen: there is no server holding a cast to release
		}
		// NO PAYLOAD, and that is the contract's choice rather than an omission: the session names the caster
		// and the server drops whatever THAT caster has armed, so there is no spell id for the two sides to
		// disagree about. A cancel that races the resolve is a plain no-op server-side, never an error, which
		// is what lets this be sent on the player's intent instead of on a state the client has to be sure of.
		const hb::shared::net::spell_cancel_request cancel;
		m_connection.queue(cancel.serialize());
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "spell_cancel_sent", [&](journal_fields& fields)
		{
			fields.add("spell", m_cast_spell_id)
				.add("remaining_ms", static_cast<std::int64_t>(m_server_cast_seconds * 1000.0 + 0.5));
		});
#endif
	}

	void in_game_screen::handle_spell_cast_begin(const hb::shared::net::spell_cast_begin& begin)
	{
		// THE SERVER'S OWN cast_ms, and there is no client number to prefer over it any more. This is what a
		// haste effect will vary per cast, so pacing the circle to anything else would put the art and the
		// authority out of step the first time they differ - and today they already differ per spell.
		const double charge_seconds = std::max(0.0, begin.cast_ms / milliseconds_per_second);
		// NOTE begin.tile_x / begin.tile_y are NOT an aim and are deliberately unread here. This message is
		// broadcast at ARM, before the player has clicked anything, so those fields carry the CASTER'S OWN
		// tile. The aim arrives with the resolve, as spell_cast_resolved::aim_x / aim_y.
		// THE OVERHEAD SPELL NAME (4.11), on every caster alike - ours and everyone else's. It goes up here
		// rather than at the resolve because the original announced the cast as it BEGAN, which is what makes
		// a wind-up readable: you can see what is coming before it lands.
		announce_cast_name(begin.caster_id, begin.spell_id);
		if (begin.caster_id == m_player.id())
		{
			// OUR OWN cast, and this message starts the ONE wind-up it has. Nothing was predicted at arming
			// time on purpose (see the casting block above), so there is no local guess to reconcile against:
			// the pose, the circle, the voice and the movement root all begin here, paced to the server's own
			// cast_ms, and the caster reads as casting for exactly as long as the server has them rooted.
			//
			// NO AIM IS SENT FROM HERE. There used to be a self-cast auto-release on this line: a
			// spell_target::self spell has nothing to point at, so the client fired its own aim the moment the
			// arm was confirmed. Nothing is self-cast any more - world.db 0064 re-pointed the four protections
			// at the ground and no row carries target_kind 0 - so the branch could never run, and the aim now
			// always comes from the player's click, on every spell alike.
			if (charge_seconds <= 0.0)
			{
				return; // an instant cast has no wind-up to show
			}
			begin_server_wind_up(charge_seconds, static_cast<hb::shared::game::direction>(begin.direction));
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::visual_effect, "spell_cast_begin", [&](journal_fields& fields)
			{
				fields.add("caster", begin.caster_id).add("spell", begin.spell_id).add("cast_ms", begin.cast_ms);
			});
#endif
			return;
		}
		const auto found = m_remote_entities.find(begin.caster_id);
		if (found == m_remote_entities.end() || found->second.sim == nullptr)
		{
			return; // a caster outside our view: nothing to draw it on
		}
		remote_entity& caster = found->second;
		end_remote_charge(caster); // a second begin replaces the first rather than stacking two circles
		if (charge_seconds <= 0.0)
		{
			return; // an instant cast has no wind-up to show
		}
		caster.charge_seconds_left = charge_seconds;
		// face the caster at what they are aiming at, so the charge pose points the right way
		caster.sim->set_direction(begin.direction);
		caster.sim->start_action(static_cast<std::uint8_t>(game::entity_action::spell_charge));
		// THE RUNE CIRCLE, on someone else's feet. This is the message's whole reason for existing: without
		// it a remote caster stood still for a second and then ice appeared, with nothing to read as a cast.
		// ground_level (it would otherwise cover the character it belongs to), and paced to the server's
		// window - the same call the local wind-up makes.
		const double feet_x = caster.sim->tile_x() * tile_pixels + tile_pixels / 2.0;
		const double feet_y = caster.sim->tile_y() * tile_pixels + tile_pixels / 2.0;
		caster.charge_effect = m_effects.spawn_once(spell_charge_effect, feet_x, feet_y, m_context.target,
		                                            m_context.archives, charge_seconds, true);
		// the caster's voice, positional like every other character sound (a distant cast is quiet)
		play_sound_at(*caster.sim, sound_bindings::character(sound_bindings::character_sound::cast,
		                                                     caster.sim->look().sex));
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "spell_cast_begin", [&](journal_fields& fields)
		{
			fields.add("caster", begin.caster_id).add("spell", begin.spell_id).add("cast_ms", begin.cast_ms);
		});
#endif
	}

	void in_game_screen::handle_spell_cast_cancelled(const hb::shared::net::spell_cast_cancelled& cancelled)
	{
		// A WIND-UP ENDED WITHOUT FIRING, on any caster we can see. Every observer that got the matching
		// spell_cast_begin gets this, and it exists because - with the aim window deleted (4.35a) - a cancelled
		// cast has no natural end: the rune circle it started would otherwise burn on that caster forever.
		//
		// Everything the wind-up put out comes down together, ours and a stranger's alike: the circle, the
		// charge pose, the voice, and the spell name over the head. The name is chrome of the wind-up exactly
		// like the circle is, so it goes with it rather than sitting over someone who has visibly stopped.
		m_say.clear_cast(cancelled.caster_id);
#ifdef DEF_CLAUDE_TESTING
		const bool own_cast = cancelled.caster_id == m_player.id();
		journal_record(journal_channel::visual_effect, "spell_cast_cancelled", [&](journal_fields& fields)
		{
			fields.add("caster", cancelled.caster_id)
				.add("mine", own_cast)
				.add("echo", own_cast && m_cast_cancel_echo_pending);
		});
#endif
		if (cancelled.caster_id != m_player.id())
		{
			if (const auto found = m_remote_entities.find(cancelled.caster_id); found != m_remote_entities.end())
			{
				end_remote_charge(found->second);
			}
			return;
		}
		m_cast_lock_seconds = 0.0;
		end_local_wind_up();
		// WHOSE CANCEL WAS THIS? The message cannot say - it carries a caster id and nothing else - so the
		// client remembers whether it asked for one. There is exactly one case where clearing the arm here
		// would be WRONG, and it is the re-arm: the server cancels the old cast and arms the new one from a
		// single spell_arm_request, so this message arrives with the NEW selection already sitting in the arm
		// state. Clearing it would leave the player winding up a cast the book no longer shows and no click can
		// aim - the very wedge 4.35 exists to close.
		//
		// Every other cancel is news and disarms: death, a warp, a fizzle, and above all TAKING DAMAGE, which
		// is the route the user hit in live play and the reason handling this message at all is urgent.
		//
		// The flag is a single bool rather than a count, and it fails in the SAFE direction on purpose. Losing
		// it costs a re-pick; a stale one held over would cost a stranded character, so it is also dropped
		// whenever nothing local is left for it to protect, and reset by disarm_spell on every route that ends
		// a cast. A local abandon never depends on it either way (cancel_armed_cast tears down first and asks
		// second), so no dropped or unanswered packet can leave the player unable to free themselves.
		if (m_cast_arm == spell_arm_state::none)
		{
			m_cast_cancel_echo_pending = false; // nothing local left to protect: a pending echo is stale
		}
		if (m_cast_cancel_echo_pending)
		{
			m_cast_cancel_echo_pending = false; // one echo per local abandon; the next cancel is news again
			return;
		}
		disarm_spell();
	}

	void in_game_screen::end_remote_charge(remote_entity& caster)
	{
		m_effects.stop(caster.charge_effect);
		caster.charge_effect = invalid_effect_handle;
		if (caster.charge_seconds_left > 0.0 && caster.sim != nullptr && !caster.dead)
		{
			caster.sim->start_rest(); // settle out of the charge pose
		}
		caster.charge_seconds_left = 0.0;
	}

	void in_game_screen::handle_spell_cast_resolved(const hb::shared::net::spell_cast_resolved& resolved)
	{
		// the wind-up is over the moment the cast lands, for a remote caster as much as for us
		if (resolved.caster_id == m_player.id())
		{
			// THE CAST FIRED, so its cry plays out. The voice runs its natural length and can outlast the
			// wind-up (spells.md 4.82); only an ABANDONED cast cuts it, so the handle is let go here, before
			// end_local_wind_up stops what is left of the charge.
			m_charge_voice = invalid_voice_handle;
			end_local_wind_up();
			// AND THE ARM IS SPENT. This is the one place a server cast consumes it - the aim click deliberately
			// does not, so a refused aim can be re-clicked - and the book's row un-lights here, which is what
			// tells the player the spell has actually gone. Casting again means picking the row again, exactly
			// as the original did (Game.cpp:32499 resets the magic command the moment it fires).
			disarm_spell();
		}
		else if (const auto found = m_remote_entities.find(resolved.caster_id); found != m_remote_entities.end())
		{
			end_remote_charge(found->second);
		}
		const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(resolved.spell_id);
		if (row == nullptr || row->display_id.empty())
		{
			// the cache does not hold this spell: draw NOTHING rather than guess at a look. The hits and the
			// statuses still apply - they carry their own meaning - so the cast is felt, not seen.
			hb::log::warning("spell resolve for unknown spell id {} (cache miss) - no visual", resolved.spell_id);
			return;
		}
		const double origin_x = resolved.origin_x * tile_pixels + tile_pixels / 2.0;
		const double origin_y = resolved.origin_y * tile_pixels + tile_pixels / 2.0;
		const auto direction = static_cast<hb::shared::game::direction>(resolved.direction);

		// REMEMBER THE SCHEDULE, so the spell_hit messages that follow can be placed on it. A hit says WHO
		// and HOW MUCH and never WHEN; the beat that named that target is the when.
		resolved_cast& memory = m_resolved_casts.emplace_back();
		memory.cast_id = resolved.cast_id;

		// WHEN EACH BEAT PLAYS. The wire offsets state the order the storm sweeps in and how the tiles are
		// spaced relative to each other; the spell's AUTHORED volley states how long the whole thing takes
		// and how ragged it is. spell_player maps the one onto the other, so a corridor reads as the column
		// of falling ice it was composed as instead of a front crawling across the ground - and every number
		// it counts down still derives from what the server sent.
		std::vector<int> wire_offsets;
		wire_offsets.reserve(resolved.beats.size());
		for (const hb::shared::net::spell_beat& beat : resolved.beats)
		{
			wire_offsets.push_back(static_cast<int>(beat.offset_ms));
		}
		const std::vector<double> beat_delays = m_spells.beat_delays(row->display_id, wire_offsets);

		// ONE BEAT MEANS "THE ART IS THE WHOLE PICTURE" (spell_player::cast_volley_beat). On the wire sprites
		// equal beats, so a spell whose authored art multiplies itself - ice_strike's 21 shards, energy_strike's
		// 8 strikes - drew exactly one sprite when its outcome asked for a single beat at the aim
		// (spell_service.h, beat_mode_single_at_aim). A sweep still gets one shot per beat: many beats mean the
		// SERVER owns the footprint and a second one invented on top of it would double the picture.
		//
		// The test is the beat count and nothing else, which is why this needs no wire change - the distinction
		// the two spell_player paths were built for is already on the wire.
		const bool authored_volley = resolved.beats.size() == 1;

		// THE FOOTPRINT THE SERVER ACTUALLY DAMAGES, in whole tiles. area_x_tiles / area_y_tiles are
		// HALF-extents, so the box is 2n+1 tiles on each axis - the same arithmetic the resolver's own
		// rectangle uses, which is the point: retune the footprint in world.db and the picture moves with it
		// in one edit (spells.md 4.33). A row stating no area at all leaves both at 0 and whatever the spell
		// authored stands.
		//
		// BOTH the one-beat volley and the climax are sized by it. The climax already was; the volley was not,
		// so an authored `spread` decided where the shots landed while the resolver harmed a box of its own -
		// ice_strike drew 21 shards over 3.5 x 1.75 tiles inside a 5x5 it damaged, which is exactly the "ice
		// landing on people standing outside the visible burst" 4.33 was written against.
		const double block_width = row->area_x_tiles > 0 ? row->area_x_tiles * 2.0 + 1.0 : 0.0;
		const double block_height = row->area_y_tiles > 0 ? row->area_y_tiles * 2.0 + 1.0 : 0.0;

		bool sounded = false;
		std::size_t beat_index = 0;
		for (const hb::shared::net::spell_beat& beat : resolved.beats)
		{
			const double delay = beat_delays[beat_index++];
			const double to_x = beat.tile_x * tile_pixels + tile_pixels / 2.0;
			const double to_y = beat.tile_y * tile_pixels + tile_pixels / 2.0;
			// A BEAT IS A TILE, NOT A HIT. Its target_id is an ANCHOR for the numbers that arrive separately -
			// an id this viewer has never heard of is drawn at its tile with the id ignored, and a beat may
			// legitimately carry the CASTER's own id when his tile falls inside the footprint while he takes
			// no damage at all. So nothing here consults the entity map, and nothing here draws a number.
			if (authored_volley)
			{
				m_spells.cast_volley_beat(row->display_id, direction, origin_x, origin_y, to_x, to_y,
				                          cast_launch_fraction * caster_body_height, delay, beat.variant,
				                          !sounded, block_width, block_height, resolved.cast_id);
			}
			else
			{
				m_spells.cast_beat(row->display_id, direction, origin_x, origin_y, to_x, to_y,
				                   cast_launch_fraction * caster_body_height, delay, beat.variant, !sounded,
				                   resolved.cast_id);
			}
			sounded = true;
			if (beat.target_id != 0)
			{
				// the FIRST beat naming a target wins: a corridor may cross the same character twice, and the
				// flinch belongs with the first thing that reached them
				const auto already = std::find_if(memory.anchors.begin(), memory.anchors.end(),
				                                  [&](const std::pair<std::uint32_t, double>& anchor)
				                                  { return anchor.first == beat.target_id; });
				if (already == memory.anchors.end())
				{
					memory.anchors.push_back({beat.target_id, delay});
				}
			}
		}
		// THE CLIMAX, once, on the tile the cast was AIMED at. A beat schedule describes a sweep and stops;
		// the arrival is a separate authored thing (spell_player::burst_spec), and it is the only part of a
		// resolve the wire does not place, because the aim point is not one of the tiles the schedule names.
		//
		// It waits out the LAST beat, so it is the end of the cast rather than a second thing happening
		// during it - the beats are already scaled onto the spell's own rhythm, so this rides that same clock.
		// A spell with no authored burst never looks for an aim, and an aim we never saw plays nothing.
		if (m_spells.has_end_burst(row->display_id) && !beat_delays.empty())
		{
			const double last_beat = *std::max_element(beat_delays.begin(), beat_delays.end());
			const double aim_x = resolved.aim_x * tile_pixels + tile_pixels / 2.0;
			const double aim_y = resolved.aim_y * tile_pixels + tile_pixels / 2.0;
			// THE BLOCK IS THE ROW'S, not the spell file's - measured once above the beat loop, because the
			// volley is now sized by the same box and the two must not be able to disagree.
			m_spells.cast_end_burst(row->display_id, direction, origin_x, origin_y, aim_x, aim_y,
			                        cast_launch_fraction * caster_body_height, last_beat, block_width,
			                        block_height);
		}
		// PLACE ANY HITS THAT ARRIVED FIRST. With PER-BEAT resolution the server now sends spell_hit AFTER the
		// spell_cast_resolved that describes the schedule, so the ordinary case is timed in handle_spell_hit
		// against the schedule this client already holds - and this loop usually finds nothing. It stays because
		// the ordering is the server's to choose, not ours to depend on: an impact that DID arrive first was
		// queued with no schedule to be timed against, and this is the only place that can still time it. Such
		// an impact is also still un-ticked (the frame runs update() before poll_network(), so nothing queued
		// during this pump has aged yet), which is what makes placing it here exactly as good as having known
		// the offset when it arrived.
		for (pending_impact& impact : m_pending_impacts)
		{
			if (impact.cast_id != resolved.cast_id)
			{
				continue;
			}
			for (const std::pair<std::uint32_t, double>& anchor : memory.anchors)
			{
				if (anchor.first == impact.target_id)
				{
					impact.remaining_seconds = anchor.second;
					break;
				}
			}
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "spell_cast_resolved", [&](journal_fields& fields)
		{
			fields.add("cast", resolved.cast_id)
				.add("caster", resolved.caster_id)
				.add("spell", resolved.spell_id)
				.add("display", row->display_id)
				.add("beats", resolved.beats.size());
		});
#endif
	}

	void in_game_screen::handle_spell_hit(const hb::shared::net::spell_hit& hit)
	{
		const auto result = static_cast<hb::shared::game::spell_hit_result>(hit.result);
		const auto element = static_cast<hb::shared::game::damage_element>(hit.element);
		// WHEN it reads out: on the beat that anchored this target, so an ice corridor's numbers walk down the
		// corridor with the ice instead of all appearing at the resolve.
		//
		// THIS IS THE ORDINARY PATH NOW. With per-beat resolution the server sends spell_cast_resolved FIRST
		// and then the spell_hits as each beat lands, so the schedule is already here and the lookup below
		// normally succeeds. (It used to be the other way round - hits ahead of the resolve - which is why
		// handle_spell_cast_resolved still walks the impacts it finds already queued.) Nothing here had to
		// change with the ordering: for a hit arriving in the same pump as its resolve, age_seconds is 0 and
		// the subtraction yields the anchor unaltered, exactly what the old path produced. A miss here is
		// still legitimate - a cast with no beat naming this target must land at once rather than wait for a
		// schedule that will never mention it.
		double delay = 0.0;
		for (const resolved_cast& cast : m_resolved_casts)
		{
			if (cast.cast_id != hit.cast_id)
			{
				continue;
			}
			for (const std::pair<std::uint32_t, double>& anchor : cast.anchors)
			{
				if (anchor.first == hit.target_id)
				{
					delay = std::max(0.0, anchor.second - cast.age_seconds);
					break;
				}
			}
			break;
		}
		// WHO SEES A NUMBER: the same rule the melee readout follows - only a blow the local player dealt or
		// took reads out, so a passer-by does not get the whole damage log of a fight across the square. The
		// FLINCH is not gated: a bystander must still see the target recoil.
		const bool local_is_involved = hit.caster_id == m_player.id() || hit.target_id == m_player.id();
		pending_impact impact;
		impact.target_id = hit.target_id;
		impact.remaining_seconds = delay;
		// A SPELL, decided by spell_id and by nothing else (protocol.h, spell_hit.element). A periodic status
		// tick rides this same message with spell_id 0 and an element byte of 0 - which is MAGIC now, not "no
		// element" (.claude/design/plans/spells.md 4.73b) - so the element cannot tell the two apart, and neither can
		// cast_id, which a tick also leaves at 0.
		impact.from_spell = hit.spell_id != 0;
		impact.element = element;
		impact.cast_id = hit.cast_id;
		// DIRECT OR SPLASH, straight off the wire and never inferred. It rides the impact queue rather than
		// being re-derived at the readout, because by the time the strike lands the message is long gone -
		// and there is nothing left to derive it FROM in any case: an emits_beats 0 outcome draws no beats at
		// all and a corridor's direct set is its Bresenham path, so the beat list cannot answer it
		// (protocol.h, spell_hit.splash). It is a SEPARATE axis from `result` - a splash tile can be resisted
		// or immune just as a direct one can - so the switch below never touches it.
		impact.splash = hit.splash != 0;
		switch (result)
		{
		case hb::shared::game::spell_hit_result::resisted:
			// A RESIST IS NOT SILENCE. It carries no number - the payload did not apply at all, it was not
			// merely reduced - so it reads out as a word instead. Without this a resisted cast and a cast that
			// never fired look exactly alike, which is the confusion spell_hit_result exists to end.
			impact.label = std::string(lang::get("spell.hit.resisted"));
			impact.show_number = local_is_involved;
			impact.flinch = false;
			break;
		case hb::shared::game::spell_hit_result::immune:
			impact.label = std::string(lang::get("spell.hit.immune"));
			impact.show_number = local_is_involved;
			impact.flinch = false;
			break;
		case hb::shared::game::spell_hit_result::landed:
		default:
			// amount is damage, or HEALING as a NEGATIVE. A landed payload of 0 is legitimate (a status-only
			// outcome) and reads out as nothing rather than as "-0pts".
			impact.amount = std::abs(hit.amount);
			impact.is_heal = hit.amount < 0;
			// ONE READOUT PER POOL CHANGE, and the LOCAL player's belongs to the pool push, not to the spell.
			// A heal on yourself drew TWO identical figures (user, 2026-09-06): this one, and the green "+N"
			// the entity_hp handler floats for any HP GAIN. The pool push is the one that has to survive,
			// because it is the ONLY readout a regen tick or a drunk potion has - no spell_hit is sent for
			// either - and it is the one already sitting at the position the user picked.
			//
			// WHY THIS IS EXACT rather than a de-duplication window, which the arrival order rules out anyway
			// (the server calls apply_health_delta -> broadcast_entity_hp BEFORE broadcast_spell_hit, so the
			// pool push is always handled first, in the same pump): a landed spell heal on the local player
			// ALWAYS produces an entity_hp gain that reads out, one for one.
			//   - the amount is the same figure: spell_hit.amount is -(hp_after - hp_before), the applied
			//     delta, not the roll (world_runtime.cpp, the heal and restore_pool outcomes);
			//   - a heal of 0 (already full) shows nothing on either path - hit.amount == 0 fails the test
			//     below, and hp == prev_hp fails the entity_hp handler's;
			//   - the entity_hp handler's `prev_hp > 0` respawn guard can never bite a spell heal, because
			//     collect_tile_occupants skips a dead session outright, so a spell cannot reach one;
			//   - MP and SP never ride spell_hit at all (they are owner-private in vitals_update), so a
			//     negative amount here is always an HP heal and never some other pool.
			// A heal on ANYONE ELSE keeps its spell readout: entity_hp is only read out for the local player,
			// and creatures are never sent one at all, so the spell path is the only thing that would draw.
			impact.show_number =
				local_is_involved && hit.amount != 0 && !(impact.is_heal && hit.target_id == m_player.id());
			// ONLY DAMAGE STAGGERS. `amount` is the wire's own discriminator, not a guess from a sign bit:
			// protocol.h states the field as "damage, or healing as a NEGATIVE", and is_heal above already
			// reads it that way for the green readout. A heal landing on you played the recoil animation
			// (user, 2026-09-06: "Healing also causes the damage animation instead of doing nothing"), and so
			// did a landed payload of 0 - the status-only outcome the branch above already documents, which is
			// exactly what casting a protection on an ally is. Being helped is not being hit, and neither
			// staggers now; a resist and an immunity already cleared this for the same reason.
			impact.flinch = hit.amount > 0;
			// AND A HIT THE TARGET SURVIVES SOUNDS ITS RECOIL - the thud, then the target's own voice. 1999 broadcast
			// magic damage as the damage motion a blow uses (Effect_Damage_Spot, sV2 = 0) and its client voiced that
			// motion; a kill sent the dying motion instead, which the killed branch below voices. A resist, an
			// immunity, a heal and a status-only payload start no recoil, so none of them sounds one.
			impact.hit_sounds = impact.from_spell && hit.amount > 0 && hit.killed == 0;
			break;
		}
		m_pending_impacts.push_back(impact);

		// death: exactly as a killing swing is handled, so a spell kill and a melee kill retire a body the
		// same way (the corpse fades on the server's entity_vanished rather than popping)
		if (hit.killed != 0)
		{
			if (hit.target_id == m_player.id())
			{
				mark_local_player_dead();
				play_sound_at(m_player, sound_bindings::character(sound_bindings::character_sound::dying,
				                                                  m_player.look().sex));
			}
			else if (const auto found = m_remote_entities.find(hit.target_id); found != m_remote_entities.end())
			{
				remote_entity& target = found->second;
				end_remote_charge(target); // a caster killed mid-wind-up takes its circle with it
				target.dead = true;
				if (target.sim != nullptr)
				{
					target.sim->start_action(target.is_creature
					                             ? static_cast<std::uint8_t>(game::creature_action::dying)
					                             : static_cast<std::uint8_t>(game::entity_action::dying));
					if (target.is_creature)
					{
						play_creature_sound(target, sound_bindings::creature_sound::dying);
					}
					else
					{
						play_sound_at(*target.sim,
						              sound_bindings::character(sound_bindings::character_sound::dying,
						                                        target.sim->look().sex));
					}
				}
			}
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_damage, "spell_hit", [&](journal_fields& fields)
		{
			fields.add("cast", hit.cast_id)
				.add("caster", hit.caster_id)
				.add("target", hit.target_id)
				.add("spell", hit.spell_id)
				.add("element", static_cast<int>(hit.element))
				.add("result", static_cast<int>(hit.result))
				.add("killed", hit.killed != 0)
				.add("splash", hit.splash != 0)
				.add("amount", hit.amount)
				.add("delay", delay);
		});
#endif
	}

	void in_game_screen::handle_ground_field_appeared(const hb::shared::net::ground_field_appeared& appeared)
	{
		const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(appeared.spell_id);
		if (row == nullptr || row->display_id.empty())
		{
			// The cache does not hold this spell, so there is no look to draw. Say so once and draw NOTHING
			// rather than guess - the same rule handle_spell_cast_resolved follows, and for the same reason:
			// the hazard is still real and still ticking, and the hits it deals will read out on their own.
			hb::log::warning("ground field cell {} names unknown spell id {} (cache miss) - no visual",
			                 appeared.field_cell_id, appeared.spell_id);
			return;
		}
		// THE TILE CENTRE, exactly as a beat's is. A cell is one tile and nothing about it is sub-tile.
		const double world_x = appeared.x * tile_pixels + tile_pixels / 2.0;
		const double world_y = appeared.y * tile_pixels + tile_pixels / 2.0;
		m_spells.place_field_cell(appeared.field_cell_id, appeared.field_id, row->display_id, world_x, world_y,
		                          appeared.age_ms, appeared.remaining_ms);
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "ground_field_appeared", [&](journal_fields& fields)
		{
			fields.add("cell", appeared.field_cell_id)
				.add("field", appeared.field_id)
				.add("spell", appeared.spell_id)
				.add("display", row->display_id)
				.add("tile_x", static_cast<int>(appeared.x))
				.add("tile_y", static_cast<int>(appeared.y))
				.add("age_ms", appeared.age_ms)
				.add("remaining_ms", appeared.remaining_ms)
				.add("caster", appeared.caster_id);
		});
#endif
	}

	void in_game_screen::handle_ground_field_vanished(const hb::shared::net::ground_field_vanished& vanished)
	{
		const auto reason = static_cast<hb::shared::game::field_vanish_reason>(vanished.reason);
		// THE ONE THING THE REASON DECIDES. Expiry and an early removal are the hazard ENDING, so the art
		// dies down; leaving the interest area is the OBSERVER moving, and an outro there would show a wall
		// dying while it is still burning behind us - and the next step back would stream it in alive again.
		// An unknown code from a newer server errs toward the outro: a dying fire is a smaller lie than one
		// that keeps burning on a tile the server no longer holds.
		const bool play_outro = reason != hb::shared::game::field_vanish_reason::left_area;
		m_spells.retire_field_cell(vanished.field_cell_id, play_outro);
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "ground_field_vanished", [&](journal_fields& fields)
		{
			fields.add("cell", vanished.field_cell_id)
				.add("reason", static_cast<int>(vanished.reason))
				.add("outro", play_outro);
		});
#endif
	}

	void in_game_screen::handle_status_effects(const hb::shared::net::entity_status_effects& statuses)
	{
		// THE MESSAGE IS THE COMPLETE LIST. Assign, never merge: an empty list is the server saying nothing is
		// on them, and an accumulating client would then hold statuses that expired minutes ago. The
		// remaining_ms on each entry is a DISPLAY HINT for a countdown ring and never a timer that decides
		// anything - the next message is the truth, and a status is not dropped locally when its own countdown
		// reaches zero.
		// The revision bump beside each assignment is what tells the overlay fade that a FRESH remaining_ms
		// has landed, so it re-seeds its countdown copy instead of continuing to age the previous one
		// (status_overlay_fade). It is deliberately bumped on every message, including one that changes
		// nothing: an unchanged status set still carries a newer remaining_ms than the copy being aged.
		if (statuses.object_id == m_player.id())
		{
			m_player_statuses = statuses.statuses;
			++m_player_statuses_revision;
			// STAMPED HERE, at delivery, because the icon row and the overlay fade both turn remaining_ms into
			// an absolute deadline and the frame that consumes it is later than the frame that received it.
			m_player_statuses_received_at = std::chrono::steady_clock::now();
		}
		else if (const auto found = m_remote_entities.find(statuses.object_id); found != m_remote_entities.end())
		{
			found->second.statuses = statuses.statuses;
			++found->second.statuses_revision;
			found->second.statuses_received_at = std::chrono::steady_clock::now();
		}
#ifdef DEF_CLAUDE_TESTING
		// The set is now DRAWN (the aura, build_draw_items -> draw_status_aura) as well as held, so the journal
		// records what the client could RESOLVE the id into as well as the id itself: the internal name and the
		// aura art key both come from the status cache, and an empty pair here is the signature of a cache that
		// has not been delivered - which is otherwise indistinguishable on screen from a status with no aura.
		journal_record(journal_channel::state_entity, "status_effects", [&](journal_fields& fields)
		{
			fields.add("object", statuses.object_id).add("count", statuses.statuses.size());
			if (!statuses.statuses.empty())
			{
				const hb::shared::net::active_status_entry& first = statuses.statuses.front();
				fields.add("first_status", first.status_effect_id)
					.add("first_remaining_ms", first.remaining_ms)
					.add("first_stacks", first.stacks);
				const hb::shared::net::status_effect_cache_row* row =
					m_context.content.status_effect_of(first.status_effect_id);
				fields.add("first_name", row != nullptr ? row->internal_name : std::string{})
					.add("first_aura", row != nullptr ? row->display_id : std::string{});
			}
		});
#endif
	}

	std::unique_ptr<dialog> in_game_screen::make_shop_dialog()
	{
		auto shop = std::make_unique<shop_dialog>(dialog_id::shop);
		shop->set_wearer_sex(m_player.look().sex);
		shop->set_skip_sell_confirm(m_context.game.shop_skip_sell_confirm);
		// every action routes to a wire sender; the SERVER moves the money/items and answers with
		// inventory_update (+ shop_state for the buy-back pool), so nothing here mutates the bag optimistically
		shop->set_buy_handler([this](int stock_index, int quantity)
		                      {
			                      if (stock_index >= 0 && stock_index < static_cast<int>(m_shop_stock.size()))
			                      {
				                      send_shop_buy_request(m_shop_stock[static_cast<std::size_t>(stock_index)].item_id,
				                                            quantity);
			                      }
		                      });
		// selling a STACK opens the amount picker first (how many?); a single item sells at once. The shop's
		// own sell-confirm (when not skipped) has already run by the time this terminal handler fires.
		shop->set_sell_handler([this](std::uint64_t guid)
		                       {
			                       if (item_bag_quantity(guid) > 1)
			                       {
				                       open_sell_quantity(guid);
				                       return;
			                       }
			                       send_shop_sell_request(guid, 1);
		                       });
		shop->set_buyback_handler([this](int sold_index)
		                          {
			                          if (sold_index >= 0 && sold_index < static_cast<int>(m_shop_sold.size()))
			                          {
				                          send_shop_buyback_request(
					                          m_shop_sold[static_cast<std::size_t>(sold_index)].buyback_id);
			                          }
		                          });
		shop->set_repair_handler([this](std::uint64_t guid) { send_shop_repair_request(guid, false); });
		shop->set_repair_all_handler([this]() { send_shop_repair_request(0, true); });
		// the sell confirm shows the real dropped item + what the shop pays for the whole stack (the server
		// credits sell_price x quantity, so the display multiplies the same way)
		shop->set_sell_item_resolver(
			[this](std::uint64_t guid, panel_item& out, int& sale)
			{
				const panel_item* owned = find_owned_item_by_guid(guid);
				if (owned == nullptr)
				{
					return false;
				}
				out = *owned;
				sale = owned->sell_price * std::max(1, owned->quantity);
				return true;
			});
		// the repair slot reads the live instance wear; sell_price rides on the panel_item so the dialog's
		// shared-formula cost read-out is exactly what the server debits
		shop->set_repair_resolver(
			[this](std::uint64_t guid, panel_item& out, int& cur, int& max)
			{
				const panel_item* owned = find_owned_item_by_guid(guid);
				if (owned == nullptr)
				{
					return false;
				}
				out = *owned;
				cur = owned->current_durability;
				max = owned->max_durability;
				return true;
			});
		// the sell confirm's "skip this dialog" tick persists like the drop warning (client.json)
		shop->set_skip_change_handler([this](bool skip)
		                              {
			                              m_context.game.shop_skip_sell_confirm = skip;
			                              if (m_context.persist_game_settings)
			                              {
				                              m_context.persist_game_settings();
			                              }
		                              });
		return shop;
	}

	hb::shared::game::offering_kind in_game_screen::offering_kind_of(std::uint32_t npc_guid,
	                                                                 std::uint32_t offering_id) const
	{
		const auto remote = m_remote_entities.find(npc_guid);
		if (remote != m_remote_entities.end())
		{
			for (const hb::shared::net::npc_offering_row& offering :
			     m_context.content.offerings_of(remote->second.creature_id))
			{
				if (offering.id == offering_id)
				{
					return static_cast<game::offering_kind>(offering.kind);
				}
			}
		}
		return game::offering_kind::talk; // unresolvable: fall through to the talk path (server re-validates)
	}

	panel_item in_game_screen::make_shop_panel_item(std::uint32_t item_id, int quantity) const
	{
		panel_item entry;
		entry.item_id = static_cast<int>(item_id);
		entry.quantity = std::max(1, quantity);
		const hb::shared::net::item_cache_row* def = m_context.content.item_of(static_cast<std::uint16_t>(item_id));
		if (def == nullptr)
		{
			// a cache miss (an item authored after the last sync): a placeholder icon rather than a crash -
			// the same recovery the inventory stream uses
			hb::log::warning("shop: item_id {} not in the items cache (placeholder ware)", item_id);
			return entry;
		}
		apply_item_definition(entry, *def);
		// a shop ware displays whole: full durability of the definition's max (0/0 = indestructible)
		entry.max_durability = static_cast<int>(def->max_durability);
		entry.current_durability = static_cast<int>(def->max_durability);
		return entry;
	}

	void in_game_screen::refresh_shop_lists()
	{
		auto* shop = m_dialogs.find_as<shop_dialog>(dialog_id::shop);
		if (shop == nullptr)
		{
			return;
		}
		std::vector<shop_stock_entry> stock;
		stock.reserve(m_shop_stock.size());
		for (const hb::shared::net::shop_stock_row& row : m_shop_stock)
		{
			shop_stock_entry entry;
			entry.item = make_shop_panel_item(row.item_id, 1);
			entry.buy_price = row.buy_price;
			stock.push_back(std::move(entry));
		}
		shop->set_stock(stock);
		std::vector<shop_sold_entry> sold;
		sold.reserve(m_shop_sold.size());
		for (const hb::shared::net::shop_sold_row& row : m_shop_sold)
		{
			shop_sold_entry entry;
			entry.item = make_shop_panel_item(row.item_id, static_cast<int>(row.quantity));
			entry.sale_value = row.sale_value;
			sold.push_back(std::move(entry));
		}
		shop->set_sold(sold);
	}

	void in_game_screen::refresh_shop_wallet()
	{
		std::int64_t gold = 0;
		std::int64_t repair_total = 0;
		const auto tally = [&](const panel_item& item)
		{
			if (item.item_id == game::gold_item_id)
			{
				gold += item.quantity;
			}
			repair_total += game::shop_repair_cost(item.current_durability, item.max_durability, item.sell_price);
		};
		for (const panel_item& owned : m_owned_items)
		{
			tally(owned);
		}
		for (const panel_item& worn : m_equipped_items)
		{
			tally(worn);
		}
		constexpr std::int64_t display_cap = std::numeric_limits<int>::max();
		m_player_gold = static_cast<int>(std::min(gold, display_cap));
		m_repair_all_cost = static_cast<int>(std::min(repair_total, display_cap));
	}

	const panel_item* in_game_screen::find_owned_item_by_guid(std::uint64_t guid) const
	{
		for (const panel_item& owned : m_owned_items)
		{
			if (owned.guid == guid)
			{
				return &owned;
			}
		}
		for (const panel_item& worn : m_equipped_items)
		{
			if (worn.guid == guid)
			{
				return &worn;
			}
		}
		return nullptr;
	}

	std::unique_ptr<dialog> in_game_screen::make_minimap_dialog()
	{
		auto mm = std::make_unique<minimap_dialog>();
		mm->set_minimap(&m_minimap);
		// a wheel-zoom over the minimap mirrors into the Settings Debug tab's minimap-zoom control (one source).
		mm->set_zoom_changed_handler(
			[this]() { m_context.game.debug_minimap_zoom = static_cast<int>(m_minimap.zoom()); });
		return mm;
	}

	std::unique_ptr<dialog> in_game_screen::make_big_map_dialog()
	{
		auto bm = std::make_unique<bigmap_dialog>();
		bm->set_minimap(&m_minimap); // the near-full-screen map draws the same per-map LOD pyramid, zoomed + panned
		return bm;
	}

	bool in_game_screen::drop_item_on_player_tile(const drag_payload& payload)
	{
		if (m_player_dead)
		{
			return false; // no dropping while dead (the source snaps the icon back)
		}
		// drop the item on the LOCAL PLAYER's tile, but ONLY when the drag was released over the WORLD. A release
		// over an open window (e.g. a same-bag reposition the inventory deliberately refuses, which reaches the
		// broker as a "rejected" drop) must NOT drop on the ground - return not-handled so the source repositions.
		if (m_dialogs.point_over_any_open_window(m_context))
		{
			return false;
		}
		if (!m_networked)
		{
			return false; // no server to drop onto (the source snaps the icon back)
		}
		// the drop-warning setting applies to everything: when it is ON, the confirm modal comes FIRST, and for a
		// STACK the confirm chains into the amount picker on Yes (on_drop_confirm). When the warning is OFF, a stack
		// goes straight to the amount picker and a single item drops at once.
		if (m_context.game.warn_before_dropping)
		{
			m_pending_drop_guid = payload.guid;
			m_dialogs.open(dialog_id::drop_confirm);
			if (auto* confirm = m_dialogs.find_as<drop_confirm_dialog>(dialog_id::drop_confirm))
			{
				confirm->set_message(drop_confirm_message(payload.guid));
			}
			return true; // handled: the source clears its drag; the modal decides the item's fate
		}
		if (item_bag_quantity(payload.guid) > 1)
		{
			m_pending_drop_guid = payload.guid;
			open_drop_quantity(payload.guid);
			return true;
		}
		perform_drop(payload.guid, 1);
		return true; // handled: the drag does not snap back
	}

	void in_game_screen::open_drop_quantity(std::uint64_t guid)
	{
		m_dialogs.open(dialog_id::quantity);
		if (auto* picker = m_dialogs.find_as<quantity_dialog>(dialog_id::quantity))
		{
			picker->set_on_result([this](bool confirmed, int quantity) { on_drop_quantity(confirmed, quantity); });
			picker->configure(std::string(lang::get("world.quantity_drop_prompt")), item_bag_quantity(guid),
			                  std::string(lang::get("world.drop_confirm_yes")));
		}
	}

	int in_game_screen::item_bag_quantity(std::uint64_t guid) const
	{
		// one owned-then-equipped scan (equipped items never stack, but the lookup still covers them)
		const panel_item* item = find_owned_item_by_guid(guid);
		return item != nullptr ? item->quantity : 0;
	}

	void in_game_screen::perform_drop(std::uint64_t guid, int quantity)
	{
		if (!m_networked)
		{
			return;
		}
		hb::shared::net::drop_item_request request;
		request.guid = guid;
		request.quantity = static_cast<std::uint32_t>(std::max(0, quantity));
		m_connection.queue(request.serialize());
		// the thud of it landing, at the player's feet (it drops on our own tile). Positional, so another
		// player dropping something nearby is audible - unlike equip, which stays private.
		play_sound_at(m_player, sound_bindings::event("item_drop"));
		// optimistically reflect the change so the icon updates at once; the server's authoritative
		// inventory_update re-send corrects a rejected drop (a full tile). A partial drop decrements the stack;
		// dropping the whole stack (or an equipped item) removes it.
		const auto apply = [&](std::vector<panel_item>& items)
		{
			for (auto it = items.begin(); it != items.end(); ++it)
			{
				if (it->guid != guid)
				{
					continue;
				}
				if (quantity <= 0 || quantity >= it->quantity)
				{
					items.erase(it);
				}
				else
				{
					it->quantity -= quantity;
				}
				return;
			}
		};
		apply(m_owned_items);
		apply(m_equipped_items);
	}

	void in_game_screen::on_drop_quantity(bool confirmed, int quantity)
	{
		if (confirmed && m_pending_drop_guid != 0 && quantity > 0)
		{
			perform_drop(m_pending_drop_guid, quantity);
		}
		m_pending_drop_guid = 0;
	}

	void in_game_screen::open_sell_quantity(std::uint64_t guid)
	{
		m_pending_sell_guid = guid;
		m_dialogs.open(dialog_id::quantity);
		if (auto* picker = m_dialogs.find_as<quantity_dialog>(dialog_id::quantity))
		{
			picker->set_on_result([this](bool confirmed, int quantity) { on_sell_quantity(confirmed, quantity); });
			picker->configure(std::string(lang::get("shop.sell_quantity_prompt")), item_bag_quantity(guid),
			                  std::string(lang::get("shop.sell_quantity_confirm")));
		}
	}

	void in_game_screen::on_sell_quantity(bool confirmed, int quantity)
	{
		if (confirmed && m_pending_sell_guid != 0 && quantity > 0)
		{
			send_shop_sell_request(m_pending_sell_guid, quantity);
		}
		m_pending_sell_guid = 0;
	}

	void in_game_screen::on_drop_confirm(bool confirmed, bool dont_ask_again)
	{
		if (dont_ask_again)
		{
			m_context.game.warn_before_dropping = false; // future drops skip the confirm
			if (m_context.persist_game_settings)
			{
				m_context.persist_game_settings();
			}
		}
		if (!confirmed || m_pending_drop_guid == 0)
		{
			m_pending_drop_guid = 0;
			return;
		}
		// a confirmed STACK now goes to the amount picker (which keeps m_pending_drop_guid for on_drop_quantity);
		// a single confirmed item drops at once.
		if (item_bag_quantity(m_pending_drop_guid) > 1)
		{
			open_drop_quantity(m_pending_drop_guid);
			return; // leave m_pending_drop_guid set - the amount picker resolves it
		}
		perform_drop(m_pending_drop_guid, 1);
		m_pending_drop_guid = 0;
	}

	std::string in_game_screen::drop_confirm_message(std::uint64_t guid) const
	{
		namespace loc = hb::shared::game::localization;
		// name the item in the prompt when we can, localized through the content cache (key 'item.<name>.name') so
		// it matches the tooltip; the raw internal name is the key + the fallback. Else a generic prompt.
		const panel_item* item = find_owned_item_by_guid(guid);
		if (item != nullptr && !item->name.empty())
		{
			std::string display =
				m_context.content.localization().resolve(loc::ns_item, item->name, loc::field_name, item->name);
			return std::vformat(lang::get("world.drop_confirm"), std::make_format_args(display));
		}
		return std::string(lang::get("world.drop_confirm_generic"));
	}

	bool in_game_screen::zone_blocks_damage(const game::entity& target) const
	{
		// in a no-combat zone (the whole map, or a per-tile no-damage pad under either party) a swing does no
		// damage at all, so it is not a target. The server is the real authority that no-ops it; this keeps the
		// cursor from advertising a sword that would do nothing.
		return !m_map_damage_allowed || m_map.is_nodamage(m_player.tile_x(), m_player.tile_y()) ||
		       m_map.is_nodamage(target.tile_x(), target.tile_y());
	}

	bool in_game_screen::attackable_target(const remote_entity& remote) const
	{
		if (remote.sim == nullptr || remote.dead)
		{
			return false; // a corpse is identifiable (read who died) but never a target; the server refuses too
		}
		const game::entity& target = *remote.sim;
		if (zone_blocks_damage(target))
		{
			return false;
		}
		// THE KIND MATTERS, and this is where it used to be thrown away: the predicate took a bare entity and
		// flattened every target as a CREATURE, so compute_relationship took the creature rule instead of the
		// PvP one - a criminal same-faction player read FRIENDLY and a criminal traveler read NEUTRAL, silently
		// dropping the whole open-target mechanic. remote_entity knows the kind, so it is passed in.
		// identity_of AND NOT viewed_identity_of, deliberately: Illusion's faction lie stops at the
		// nameplate. This one predicate answers BOTH the cursor frame and the click routing (handle_event
		// sends the swing on `hit.attackable`), so a disguised entity reading friendly here would not merely
		// change a colour - it would take away the victim's ability to swing back at the thing deceiving
		// them. That is a gameplay ruling nobody has made, and a cursor that lied while the server still
		// accepted the attack would be the worst of both. Display may lie; an affordance may not.
		const game::combatant_identity target_identity = identity_of(target, !remote.is_creature);
		// the SHARED permission rule - the same function the server's damage gate calls, so the cursor's
		// affordance and the server's verdict cannot disagree (an invulnerable keeper, traveler immunity and
		// the civilian opt-out all resolve inside it).
		const game::attack_permission permission =
			game::attack_permission_of(identity_of(m_player, true), target_identity);
		if (permission == game::attack_permission::forbidden)
		{
			return false; // turning safe attack mode off does not open this one (a keeper, or a PvP immunity)
		}
		// THE CLIENT-ONLY RULE, ported from the original's own click gate (working/reference/original/Client/Game.cpp
		// :31884 - `if ((sObjectType>=1) && (sObjectType<=6) && (m_bForceAttack==false)) break;`, sitting right
		// after the `_iGetFOE(...) >= 0` foe test, where object types 1..6 are the player body types): ANY
		// PLAYER target needs SAFE ATTACK MODE OFF - an enemy-faction one and a criminal included. Not in
		// attack_permission_of - that answers "may this damage happen", which for enemy-faction PvP is still
		// yes, and the server must keep saying yes. This is an INPUT gate: it stops a mis-click during a mob
		// fight from opening PvP. The two stay in agreement because it only ever narrows - the client asks for
		// strictly fewer swings than the server would permit, never one the server would refuse - and because
		// send_attack_request carries the same sampled mode, so a swing that passes here also passes the
		// server's needs_force gate.
		//
		// `needs_force` KEEPS ITS NAME after 4.58 and its meaning is now "protectable - safe mode decides"
		// (relationship.h). The test inverts because the flag did: it used to ask "is force on", it now asks
		// "is protection off".
		// MELEE'S sampler, held Ctrl and all, and that is not an oversight left behind by the cast split: this
		// predicate has no reachable spell consumer to disagree with. With a spell armed, cursor_frame()
		// returns cursor_frame_cast well above the branch that reads the pick, and both mouse buttons leave
		// handle_event through cast_armed_spell() / cancel_armed_cast() before anything reads `attackable`. So
		// the affordance this drives is only ever the sword, and a held Ctrl must keep showing an ally as
		// meleeable or the momentary override loses its cursor.
		if (permission == game::attack_permission::needs_force || !remote.is_creature)
		{
			return !melee_safe_attack_armed();
		}
		return true;
	}

	bool in_game_screen::melee_safe_attack_armed() const
	{
		// SAFE ATTACK MODE for a SWING, sampled for this one blow (spells.md 4.58). The latch is the mode; a
		// held Ctrl is the momentary override that turns it off for the swing in flight, which is exactly what
		// Ctrl did before the inversion - so no melee gesture regresses.
		//
		// UNCHANGED BY THE DEFAULT MOVING OFF (2026-09-08), and worth stating because the override reads as if
		// it should have: with the latch off this returns false whatever Ctrl is doing, so holding it is a
		// no-op rather than a different answer. That is the same rule it always ran - Ctrl only ever REMOVED
		// protection, never added it - and it becomes useful again the moment the player latches the mode on.
		//
		// THE one reading of "am I protected" for physical combat: the cursor affordance, the click gate, the
		// hold-repeat and attack_request all come through here, so they cannot disagree about it (they did
		// once - see send_attack_request).
		return m_context.game.safe_attack && !m_context.ctrl_down;
	}

	bool in_game_screen::spell_safe_attack_armed() const
	{
		// SAFE ATTACK MODE for a CAST: THE LATCH ALONE. m_context.ctrl_down is deliberately not read here.
		//
		// CTRL IS PHYSICAL ALLIED COMBAT ONLY (user rule, 2026-09-07). Sharing the melee sampler made a
		// self-cast or an ally buff/heal demand a held Ctrl on top of the Ctrl+A latch, which is a modifier
		// the player has no reason to associate with casting and which the bridge cannot deliver at all. So
		// the cast reads the persistent mode and nothing else: Ctrl+A off, then click yourself or an ally with
		// no key held. Holding Ctrl while casting is now a no-op rather than the precondition.
		return m_context.game.safe_attack;
	}

	int in_game_screen::cursor_frame() const
	{
		// input locked during a teleport transition -> the hourglass
		if (m_warp_fade != warp_fade::none)
		{
			return cursor_frame_hourglass;
		}
		// AN ARMED SPELL STILL WAITING FOR ITS AIM keeps the cast cursor, wind-up or not. This has to be
		// tested BEFORE the wait cursor below, because in the two-step cast the aim click is expected to land
		// DURING the wind-up - a wait cursor there would tell the player to hold off at exactly the moment
		// they are supposed to click. A RELEASED cast falls through: from there they really are a spectator.
		if (!m_cast_spell_id.empty() && m_cast_arm != spell_arm_state::released)
		{
			return cursor_frame_cast;
		}
		// winding up a cast with nothing left to aim: the SERVER has the caster rooted and every world command
		// is swallowed, so show the same wait cursor a warp does.
		if (is_charging_spell())
		{
			return cursor_frame_hourglass;
		}
		if (m_phase != phase::entered)
		{
			return cursor_frame_default;
		}
		// dead: every world command is swallowed until revive, so never advertise an attack/pickup affordance -
		// the plain pointer (the Revive window + HUD are still clickable)
		if (m_player_dead)
		{
			return cursor_frame_default;
		}
		// an armed spell-book effect OR spell: show the casting cursor everywhere, so a click casts (not a move)
		if (!m_cast_effect_id.empty() || !m_cast_spell_id.empty())
		{
			return cursor_frame_cast;
		}
		// over a streamed entity - player or creature: the frame reads the FRAME'S PICK and re-derives nothing.
		// This used to re-run its own `is_creature && !dead` filter, a second copy of the hover pick's, which
		// is why relaxing the hover filter alone would still have left the attack cursor off a player.
		// ...unless OUR OWN body is what is drawn at that pixel (m_cursor_self), in which case the click is a
		// self-pickup and the cursor must say so. Cursor and click read the one verdict, so neither the sword
		// over an entity hidden behind us nor the plain pointer over one we can plainly see can come back.
		if (m_cursor_pick.identifiable && !m_cursor_self.hides_pick)
		{
			if (const remote_entity* hovered = remote_of(m_cursor_pick.id); hovered != nullptr)
			{
				// the sword shows exactly when a swing would land (the pick's target verdict); a keeper or a
				// talkable NPC shows the actionable frame; everything else passive shows the plain pointer. The
				// cursor, the click gate and the swing all read one verdict.
				if (m_cursor_pick.attackable)
				{
					return cursor_frame_sword;
				}
				if (m_cursor_pick.interactable)
				{
					return cursor_frame_actionable; // a talkable NPC: a click opens the conversation
				}
				if (hovered->sim != nullptr && hovered->sim->is_invulnerable())
				{
					return cursor_frame_actionable; // a keeper: interact, never attack
				}
				return cursor_frame_default; // passive (a corpse included): plain pointer
			}
		}
		// hovering a ground item (and not a creature): the grab hand, animating between its two frames
		if (is_hovering_ground_item())
		{
			return m_grab_anim_timer < grab_anim_frame_interval ? cursor_frame_grab_1 : cursor_frame_grab_2;
		}
		return cursor_frame_default;
	}

	bool in_game_screen::is_hovering_ground_item() const
	{
		if (m_phase != phase::entered)
		{
			return false;
		}
		if (m_dialogs.point_over_any_open_window(m_context))
		{
			return false; // the cursor is over a window, not the world - no grab affordance through it
		}
		const game::tile_coord tile = tile_at_screen(m_context.mouse_x, m_context.mouse_y);
		for (const auto& [instance_id, item] : m_ground_items)
		{
			if (item.tile_x == tile.x && item.tile_y == tile.y)
			{
				return true;
			}
		}
		return false;
	}

	bool in_game_screen::cursor_centered() const
	{
		// centre-anchor only the grab-hand frames (their two frames differ in size, so a top-left anchor would
		// make the hand jump between them); every other cursor keeps the pointer's top-left tip anchor.
		const int frame = cursor_frame();
		return frame == cursor_frame_grab_1 || frame == cursor_frame_grab_2;
	}

	float in_game_screen::overlay_scale() const
	{
		return static_cast<float>(m_context.target.ui_width()) / static_cast<float>(view_width);
	}

	float in_game_screen::world_text_scale() const
	{
		// One rule, one number, and it lives with the zoom it derives from (graphics_settings.h). Note it is
		// deliberately UNIFORM - the vertical world-px -> UI-px ratio, applied to both axes - while the x
		// POSITION still carries overlay_scale. In the stretch aspect the world is magnified further
		// horizontally than vertically, and a label that followed that anisotropy exactly would draw
		// horizontally stretched glyphs; a world object made of text stays square and only its anchor
		// follows the wider world.
		return hb::client::world_text_scale(m_camera_zoom);
	}

	bool in_game_screen::ground_names_visible() const
	{
		// hold mode: visible only while Alt is held. toggle mode: a latched flag flipped on each Alt press.
		return m_context.game.ground_names == ground_names_mode::toggle ? m_ground_names_toggled
		                                                                 : m_context.alt_down;
	}

	void in_game_screen::draw_ground_item_labels(renderer& target)
	{
		if (!ground_names_visible())
		{
			return;
		}
		const float zoom = m_camera_zoom;
		const float overlay_scale = this->overlay_scale();
		const float world_scale = world_text_scale();
		// the pinned face carries the LOGICAL metrics every measurement below is in; the atlas the glyphs are
		// actually pulled from is baked at the world scale, so a label reads native-sharp at every zoom.
		// Resolved ONCE here - nothing else in this function touches the cache, so the lazy reference stays
		// valid for the whole pass (font_cache.h).
		font& label_font = m_context.font_regular;
		font& draw_font = m_context.fonts.at(font_face::body, label_font.get_pixel_height(), world_scale);
		const int player_x = m_player.tile_x();
		const int player_y = m_player.tile_y();
		const int radius_squared = m_object_render_radius_tiles * m_object_render_radius_tiles;

		// the top item + the item count for each in-view tile: only the top item is named, and a tile holding a
		// stack appends an ellipsis hint that there is more underneath (Diablo-style).
		struct tile_label
		{
			const ground_item* top = nullptr;
			int count = 0;
		};
		std::unordered_map<std::uint32_t, tile_label> tiles;
		for (const auto& [instance_id, gi] : m_ground_items)
		{
			const int offset_x = gi.tile_x - player_x;
			const int offset_y = gi.tile_y - player_y;
			if (offset_x * offset_x + offset_y * offset_y > radius_squared)
			{
				continue;
			}
			const std::uint32_t key = pack_tile(gi.tile_x, gi.tile_y);
			tile_label& slot = tiles[key];
			slot.count += 1;
			if (slot.top == nullptr || gi.z > slot.top->z)
			{
				slot.top = &gi;
			}
		}
		for (const auto& [key, slot] : tiles)
		{
			if (slot.top == nullptr)
			{
				continue;
			}
			// the item name, localized through the content cache (key 'item.<internal>.name'); falls back to the
			// raw internal name until the cache delivers it (.claude/design/plans/partial/cache-system.md).
			std::string text = m_context.content.localization().resolve(
				hb::shared::game::localization::ns_item, slot.top->item_name,
				hb::shared::game::localization::field_name, slot.top->item_name);
			if (text.empty())
			{
				continue;
			}
			if (slot.count > 1)
			{
				text += ground_label_stack_ellipsis;
			}
			// anchor centred above the tile centre (the same camera / ui_width mapping the nameplate uses).
			// The lift off the tile is a WORLD distance, so the label keeps its place over the item at any
			// zoom rather than floating further away as the world shrinks under it.
			const int world_cx = slot.top->tile_x * tile_pixels + tile_pixels / 2;
			const int world_cy = slot.top->tile_y * tile_pixels + tile_pixels / 2;
			const float center_x = static_cast<float>(m_camera.to_screen_x(world_cx)) / zoom * overlay_scale;
			const float top_y = static_cast<float>(m_camera.to_screen_y(world_cy)) / zoom
			    - static_cast<float>(ground_label_gap_pixels) * world_scale;
			// measured through the atlas it is DRAWN from, so a centred label centres on exactly what lands
			const float x =
				center_x - static_cast<float>(draw_font.measure_text(text)) * world_scale / 2.0f;
			draw_font.draw_text_scaled(target, text, x + 1.0f, top_y + 1.0f, world_scale, creature_name_shadow);
			draw_font.draw_text_scaled(target, text, x, top_y, world_scale, ground_label_color);
		}
	}

	bool in_game_screen::say_anchor(std::uint32_t speaker_id, double extra_seconds, float& center_x,
	                                float& foot_y)
	{
		// The speaker has to be an entity we can actually see. The local player is not in
		// m_remote_entities - the server broadcasts a say line back to its speaker like anyone else, so
		// this is the path a player's own bubble takes.
		const game::entity* subject = nullptr;
		if (speaker_id != 0 && speaker_id == m_player.id())
		{
			subject = &m_player;
		}
		else if (const auto found = m_remote_entities.find(speaker_id); found != m_remote_entities.end())
		{
			subject = found->second.sim.get();
		}
		if (subject == nullptr)
		{
			return false; // we do not know this entity: no bubble (.claude/design/plans/completed/chat_system.md)
		}
		// the INTERPOLATED foot position, so the bubble slides with the sprite rather than snapping from
		// tile to tile; say_bubble_foot_offset lifts the text off it to where the original put it
		entity_overlay_anchor(*subject, extra_seconds, center_x, foot_y);
		return true;
	}

	void in_game_screen::entity_overlay_anchor(const game::entity& subject, double extra_seconds,
	                                           float& center_x, float& foot_y) const
	{
		// entity_render_center IS the expression draw_world_sprites places the SPRITE at, sampled at the same
		// instant - so an overlay anchored through here cannot drift from the art it belongs to during a
		// slide, a flinch, a stop or a death fade. It is one function rather than two identical copies for
		// exactly that reason: two call sites computing "where is this character drawn" separately is how a
		// nameplate or a say bubble ends up a tile behind its own character, and the copies read as correct
		// right up until one of them is changed.
		const world_point foot = entity_render_center(subject, extra_seconds, tile_pixels);
		// to_screen_x/zoom is a 640-logical x; the world fills the window, so scale it to the UI width to
		// keep the overlay over the entity in widescreen (identity at 4:3 / letterbox, ui_width == 640)
		center_x = static_cast<float>(m_camera.to_screen_x(foot.x)) / m_camera_zoom * overlay_scale();
		foot_y = static_cast<float>(m_camera.to_screen_y(foot.y)) / m_camera_zoom;
	}

	void in_game_screen::draw_entity_overlays(renderer& target, double extra_seconds)
	{
		const float zoom = m_camera_zoom;
		// Everything this function draws is anchored ON the world, so everything it draws is a world object:
		// the plate under the feet, the gap above the head, the rise of a damage number and the glyph sizes
		// of all of them multiply by this. Nothing here compensates for the zoom (world_text_scale()).
		const float world_scale = world_text_scale();

		// hover/target: the FRAME'S PICK (resolved once in update(), before anything reads it) - the topmost
		// streamed entity whose silhouette the cursor is on. Its name is the only one shown, and it is shown
		// for a player and for a corpse too: identifying is a different question from targeting, and reading
		// who died is exactly what a body answers in a game with no killfeed.

		// nameplate of the entity under the cursor (the original's hover-to-see behaviour), two lines drawn just
		// BELOW it: line 1 the NAME (white, red if a criminal player), line 2 the FACTION (Traveler / Neutral /
		// Aresden / Elvine (civilian|combatant) / Enemy) tinted by the relationship (green friend / red foe /
		// pale neutral). Players show their player name + side; creatures their kind name + faction.
		font& label_font = m_context.font_regular;
		if (m_hovered_creature_id != 0)
		{
			const auto found = m_remote_entities.find(m_hovered_creature_id);
			if (found != m_remote_entities.end())
			{
				const game::entity& subject = *found->second.sim;
				const bool subject_is_player = !found->second.is_creature;
				// line 1's text, masked or not. Resolved by the same helper the agent-bridge probe reports
				// through, so what a harness asserts and what a player reads cannot drift apart.
				const std::string name = plate_name_of(found->second);
				if (!name.empty())
				{
					const float line_height = static_cast<float>(label_font.get_line_height());
					const float name_scale =
						std::max(0.5f, (line_height - name_font_reduction_pixels) / line_height);
					// The plate is a WORLD OBJECT, so its own reduction is multiplied by the world's scale:
					// at the far zoom the name shrinks with the character it names instead of standing over a
					// half-size sprite at full size.
					const float plate_scale = name_scale * world_scale;
					// The plate is post-scaled by plate_scale, so it is drawn at a density the screen-pinned face
					// is not baked at and a NEAREST-sampled atlas resamples. Take the atlas baked at exactly that
					// density. The world overlay draws OUTSIDE any UI-scale scope, so plate_scale is the whole
					// chain (no effective_ui_scale here). The logical height is the pinned face's own, so the
					// metrics below still read in the same LOGICAL units and the plate measures where it did.
					font& plate_font =
						m_context.fonts.at(font_face::body, label_font.get_pixel_height(), plate_scale);
					const float scaled_line =
						line_height * plate_scale + static_cast<float>(nameplate_line_gap_pixels) * world_scale;
					// the SAME anchor the say bubble hangs from (entity_overlay_anchor) - the plate sits just
					// below the foot, the bubble well above the head, and neither may drift from the sprite.
					// The drop below the foot is a WORLD distance too, so the plate stays tucked under the
					// feet at every zoom rather than drifting off the character as the world shrinks.
					float center_x = 0.0f;
					float foot_y = 0.0f;
					entity_overlay_anchor(subject, extra_seconds, center_x, foot_y);
					const float top_y = foot_y + static_cast<float>(creature_name_gap_pixels) * world_scale;

					// a centered, shadowed line helper
					const auto draw_line = [&](const std::string& text, float y, color tint)
					{
						const float x =
							center_x - static_cast<float>(plate_font.measure_text(text)) * plate_scale / 2.0f;
						plate_font.draw_text_scaled(target, text, x + 1.0f, y + 1.0f, plate_scale,
						                            creature_name_shadow);
						plate_font.draw_text_scaled(target, text, x, y, plate_scale, tint);
					};

					// THE WHOLE PLATE IS DRAWN FROM ONE IDENTITY, and that is what makes Illusion (#80 / #90)
					// a two-line change rather than a bug farm. The colour, the faction line and the criminal
					// red were three independent reads of the entity - relationship(), get_faction() and
					// is_criminal() - so a lie applied to one of them produced a green plate reading "Elvine
					// Criminal" in red. viewed_identity_of is now the single answer all three take.
					const game::combatant_identity displayed = viewed_identity_of(subject, subject_is_player);

					// line 1: the name - white, or red for a flagged criminal player
					const bool is_criminal = subject_is_player && displayed.criminal_count > 0;
					draw_line(name, top_y, is_criminal ? name_line_criminal : name_line_color);

					// line 2: the allegiance.
					//
					// UNDER `disguises_factions` IT IS ONE FIXED STRING IN ONE FIXED GREY, and it asks
					// compute_relationship nothing at all. That is 1999's own answer -
					// `else if (m_bIsConfusion || (m_iIlusionOwnerH != 0))` writes "(Unknown)" at (150,150,150)
					// (working/reference/original/Client/Game.cpp:29124) - and it is what makes CONFUSION a spell:
					// Confusion carries no appearance swap and no name mask, so this line is the entirety of
					// what it does, and "impossible to determine player allegience" is a promise only a
					// refusal to answer can keep. Illusion carries the same flag, which is why it is a strict
					// superset of Confusion rather than a sibling.
					//
					// IT REPLACES THE OLD LIE rather than joining it. This line used to print the VIEWER'S OWN
					// faction on everything, so a field of enemies read friendly-green - a specific, confident
					// falsehood. A player who learns the tell reads a green plate as "that one is lying to me"
					// and has more information than before the spell landed; "(Unknown)" leaks nothing, and it
					// is the string the original chose.
					// The TEXT of both branches comes from one helper (the probe reads the same one); only the
					// COLOUR is decided here, because the honest line's colour is a relationship the withheld
					// line deliberately never computes.
					const std::string allegiance = plate_allegiance_of(subject, subject_is_player);
					if (illusion_disguises_factions())
					{
						draw_line(allegiance, top_y + scaled_line, name_color_unknown);
					}
					else
					{
						// the honest line: the faction, tinted by the relationship. The nameplate colour follows
						// the entity's FACTION, not the keeper rule - so an invulnerable shopkeeper (a neutral
						// NPC) reads BLUE like any other neutral, not friendly-green. (The cursor still treats a
						// keeper as interactable.)
						game::combatant_identity target_identity = displayed;
						target_identity.invulnerable = false;
						const game::relationship rel =
							game::compute_relationship(identity_of(m_player, true), target_identity);
						const color faction_color = rel == game::relationship::enemy      ? name_color_enemy
						                            : rel == game::relationship::friendly ? name_color_friendly
						                                                                  : name_color_neutral;
						draw_line(allegiance, top_y + scaled_line, faction_color);
					}
				}
			}
		}

		// floating damage numbers above the head: POP in (scale up with a slight overshoot), then SLIDE up
		// gracefully and FADE out. Bigger hits (>= the prominent threshold) use the chosen font (the decorative
		// script face or the default bold UI font); small hits use a smaller, plainer TTF (same color, less
		// prominent) in BOTH font modes - low damage should not shout.
		//
		// The decorative face is a pinned SCREEN-density binding, so the numbers rasterize on the display's own
		// pixel grid. The sprite bank it replaced was fixed-resolution art that magnified with the world, so it
		// was only ever crisp at one zoom.
		//
		// The number itself is a WORLD OBJECT: its size, its gap above the head and the distance it rises are
		// all world measurements, so a blow landed at the far zoom reads at the scale of the character that
		// took it. The pop and the rise are unchanged in shape - only their units are the world's now.
		for (const damage_number& number : m_damage_numbers)
		{
			const double age = number.age_seconds;
			const double life_t = std::clamp(age / damage_number_lifetime_seconds, 0.0, 1.0);

			// the face and the size come from the one helper the column's own measurements used at spawn, so
			// what is drawn is exactly what was measured (a SPLASH figure is the smaller of the two sizes)
			const readout_style style =
				damage_number_style(number.amount, !number.label.empty(), number.splash);
			const double value_scale = style.scale;

			// pop: scale up from small with a slight overshoot over the first instant, then hold at full size
			double scale = value_scale;
			if (age < damage_number_pop_seconds)
			{
				const double p = age / damage_number_pop_seconds;
				scale = value_scale * (damage_number_pop_start_scale +
				                       (1.0 - damage_number_pop_start_scale) * ease_out_back(p));
			}
			// slide: only once it has finished popping does it rise, gracefully (decelerating). The curve is
			// damage_number_rise_at, which the column's slot search reads too - the row a readout has vacated
			// is decided by exactly the distance drawn here.
			const double rise = damage_number_rise_at(age) * world_scale;
			// fade: hold near full (the original numbers were slightly alpha-blended), then fade over the tail
			double alpha_fraction = 1.0;
			if (life_t > damage_number_fade_start)
			{
				alpha_fraction = 1.0 - (life_t - damage_number_fade_start) / (1.0 - damage_number_fade_start);
			}
			const auto alpha = static_cast<std::uint8_t>(
				std::lround(damage_number_base_alpha * std::clamp(alpha_fraction, 0.0, 1.0)));

			// 640-logical x scaled to the UI width so the number sits over the entity in the filled widescreen
			// world (identity at 4:3 / letterbox); the vertical (480) is unchanged
			const float center_x = static_cast<float>(m_camera.to_screen_x(number.world_x)) / zoom * overlay_scale();
			const float head_y = static_cast<float>(m_camera.to_screen_y(number.world_y)) / zoom;
			// a LABEL ("Resisted") replaces the figure outright - a resisted payload has no number to show. A
			// heal (HP gain) reads green "+N"; damage reads the original "-Npts".
			const std::string text = !number.label.empty()
			                             ? number.label
			                             : damage_readout_text(number.amount, number.is_heal);
			// the world's scale folded into the animated one: the pop and the resting size are both world
			// measurements, so the whole readout is drawn at this
			const float draw_scale = static_cast<float>(scale) * world_scale;
			// The ATLAS is resolved at the RESTING density (value_scale x the world scale), never at the live
			// popping one - a per-frame density would mint an atlas per frame and thrash the cache for no
			// gain. So a number is native-sharp once it has settled and is only ever minified during the
			// fraction of a second it is growing, exactly as it was before the world scale existed.
			font& draw_font = m_context.fonts.at(style.face, style.base->get_pixel_height(),
			                                     static_cast<float>(value_scale) * world_scale);
			// measured through the atlas it is DRAWN from, so the readout centres on exactly what lands
			const float text_w = static_cast<float>(draw_font.measure_text(text)) * draw_scale;
			const float text_h = static_cast<float>(draw_font.get_line_height()) * draw_scale;
			// the number's BOTTOM sits a gap above the silhouette top (the head), then rises; it grows upward
			// as it pops, so it always reads ABOVE the head rather than over the body.
			//
			// ITS PLACE IN THE TARGET'S COLUMN is added to that gap - fixed at spawn, so several outcomes
			// landing in the same instant spill UPWARD as a legible column instead of piling on one line. A
			// world distance like every other measurement here, so the column holds together at any zoom.
			const float stack_rise = number.stack_offset * world_scale;
			const float bottom_y = head_y
			    - static_cast<float>(damage_number_head_gap_pixels) * world_scale
			    - stack_rise
			    - static_cast<float>(rise);
			// ITS COLUMN. A direct figure is centred on the anchor exactly as every figure was before splash
			// existed (side_offset is 0); a SPLASH figure is pushed clear to one side of that centre line.
			//
			// world_scale, NOT overlay_scale, for the same reason the size and the rise take it: this is a
			// displacement made of TEXT, not a world position. The anchor above already carries overlay_scale
			// so it follows the wider world in the stretch aspect; a text-shaped offset that followed the same
			// anisotropy would pull the cluster apart horizontally while the glyphs in it stayed square.
			const float side_shift =
				number.column == readout_column::centre
					? 0.0f
					: number.side_offset * world_scale * (number.column == readout_column::left ? -1.0f : 1.0f);
			const float draw_x = center_x + side_shift - text_w / 2.0f;
			const float draw_y = bottom_y - text_h;
			// A SPELL'S NUMBER TAKES ITS PAYLOAD'S ELEMENT (ui_colors::element_color - the same palette the
			// book row's element line draws from, which is why it lives in ui_colors and not in the book).
			// A melee blow and a status tick are not spells and keep the ordinary combat ink. WHICH IS WHICH IS
			// number.from_spell, never the element: 0 is Magic now (.claude/design/plans/spells.md 4.73b), and a test
			// on `element != none` would read a Magic Missile, which arrives as 0, as a melee blow.
			//
			// A HEAL IS TESTED FIRST AND IS ALWAYS GREEN, whatever element the spell carries (user,
			// 2026-09-06). The element ink is for DAMAGE: it says what hurt you. Heal was then authored element
			// `water` - which meant the SAME Heal read water-blue on the caster's screen (the spell path, which
			// carries the element) and green on the recipient's (the pool path, which does not). One heal, two
			// colours, decided by which side of it you were standing on. Testing is_heal first collapses that
			// to green on both, and it still has to: Heal is Magic since 4.73b and would otherwise read violet.
			//
			// A WORD IS TESTED NEXT AND IS ALWAYS NEUTRAL (spell_word_color, spells.md 4.75). "Resisted" and
			// "Immune" took the element ink until then - violet on every Magic spell once 4.73b made Magic an
			// element, orange on a resisted Fireball - which coloured the one readout that says nothing hurt you
			// in the colour of what would have. No label ever carries a heal, so the order of the first two tests
			// changes nothing; heal stays first because it is the older rule.
			const color base_col =
				number.is_heal ? heal_number_color
				               : (!number.label.empty() ? spell_word_color
				                                        : (number.from_spell ? ui_colors::element_color(number.element)
				                                                             : damage_number_color));
			const color fill{base_col.r, base_col.g, base_col.b, alpha};
			const color shadow{0, 0, 0, static_cast<std::uint8_t>(alpha / 2)};
			draw_font.draw_text_scaled(target, text, draw_x + 1.0f, draw_y + 1.0f, draw_scale, shadow);
			draw_font.draw_text_scaled(target, text, draw_x, draw_y, draw_scale, fill);
		}
	}

	void in_game_screen::update_damage_numbers(double step_seconds)
	{
		for (damage_number& number : m_damage_numbers)
		{
			number.age_seconds += step_seconds;
		}
		std::erase_if(m_damage_numbers, [](const damage_number& number)
		{
			return number.age_seconds >= damage_number_lifetime_seconds;
		});
	}

	in_game_screen::readout_style in_game_screen::damage_number_style(int amount, bool has_label,
	                                                                  bool splash) const
	{
		// THE ONE PLACE the face and the size are chosen. Three passes need the identical answer - the draw,
		// the column's height measurement, and the side column's width measurement - and the first two were
		// already two copies of this branch before splash arrived to make a third.
		//
		// a WORD ("Resisted") is prominent whatever the amount: there is no amount, and shrinking the one
		// readout a resisted cast produces would make it the quietest thing on screen
		const bool prominent = amount >= damage_number_prominent_threshold || has_label;
		readout_style style;
		style.base = prominent ? (m_context.graphics.damage_numbers_decorative ? &m_context.font_damage
		                                                                      : &m_context.font_bold)
		                       : &m_context.font_regular;
		style.face = prominent ? (m_context.graphics.damage_numbers_decorative ? font_face::damage
		                                                                      : font_face::body_bold)
		                       : font_face::body;
		style.scale = prominent ? 1.0 : damage_number_low_scale;
		if (!splash)
		{
			return style;
		}
		style.scale *= damage_number_splash_scale;
		// THE FLOOR, and the only place the splash reduction is allowed to be overruled. A splash figure
		// derived from an ALREADY-LOW direct figure would compound the two reductions (14 x 0.7 x 0.7 = 6.9)
		// and land well under the size the small numbers had to be RAISED to once already, for exactly this
		// complaint. Clamped up, a splash of a low hit draws at the low size - the same height as a direct low
		// hit, with the side column carrying the whole distinction. That is the deliberate trade: the position
		// is the primary signal, and a number too small to read is not a signal at all.
		//
		// The invariant this preserves is that a splash figure is never TALLER than the direct figure it
		// accompanies: the floor is the smallest direct size there is, so the clamp can only reach equality.
		const double floor_height =
			static_cast<double>(m_context.font_regular.get_line_height()) * damage_number_low_scale;
		const double line_height = static_cast<double>(style.base->get_line_height());
		if (line_height > 0.0 && line_height * style.scale < floor_height)
		{
			style.scale = floor_height / line_height;
		}
		return style;
	}

	float in_game_screen::damage_number_height(int amount, bool has_label, bool splash) const
	{
		// the same face-and-size choice the draw pass makes, so the height measured here is the height that
		// lands. get_line_height() is a LOGICAL measurement, independent of the atlas density the glyphs are
		// baked at, which is why it can be read off the base font rather than a per-density atlas.
		const readout_style style = damage_number_style(amount, has_label, splash);
		return static_cast<float>(static_cast<double>(style.base->get_line_height()) * style.scale);
	}

	float in_game_screen::damage_number_half_width(std::string_view text, const readout_style& style) const
	{
		// measured on the BASE face at density 1, so the result is a pre-world-scale logical measurement in
		// the same units as the height and the stack offset - and therefore holds at every zoom, rather than
		// being a width that only happens to be right at the density the atlas was last resolved for.
		return static_cast<float>(static_cast<double>(style.base->measure_text(text)) * style.scale * 0.5);
	}

	float in_game_screen::next_damage_stack_offset(std::uint32_t anchor_id, readout_column column,
	                                               float height) const
	{
		// THE LOWEST ROW THAT IS FREE ON SCREEN. Start at the head gap and walk up past anything a readout of
		// `height` would actually overlap where it stands THIS INSTANT - stack_offset is where a number
		// started, damage_number_rise_at says how far it has climbed since, and the two together are its live
		// extent in the same pre-world-scale units.
		//
		// A number that has risen clear of the base row frees it, which is what makes a run of blows a second
		// apart keep appearing at the same height instead of marching up the screen, while outcomes that land
		// together (all at rise 0) still separate into a column.
		float candidate = 0.0f;
		// Each pass can only push the candidate UP, and it never returns to a readout it has already cleared,
		// so one pass per live number is a hard bound on the sweep - and the live set is a handful.
		bool pushed = true;
		for (std::size_t pass = 0; pass < m_damage_numbers.size() && pushed; ++pass)
		{
			pushed = false;
			for (const damage_number& number : m_damage_numbers)
			{
				// SAME TARGET AND SAME COLUMN. The three columns are separated horizontally, so a splash
				// figure has no reason to climb over the direct figure beside it - and the centre column,
				// tested only against other centre readouts, behaves exactly as it did before the side
				// columns existed. Splash hits no longer push direct ones up the screen at all.
				if (number.anchor_id != anchor_id || number.column != column)
				{
					continue;
				}
				const float bottom =
					number.stack_offset + static_cast<float>(damage_number_rise_at(number.age_seconds));
				const float top = bottom + number.height;
				// a plain box overlap on the one axis a column has; the gap is the clearance applied when
				// moving up, never a widening of the test (see damage_number_stack_gap_pixels)
				if (candidate < top && bottom < candidate + height)
				{
					candidate = top + static_cast<float>(damage_number_stack_gap_pixels);
					pushed = true;
				}
			}
		}
		if (candidate <= 0.0f)
		{
			return 0.0f; // the base row was free: this readout sits at the head gap, exactly as before
		}
		// THE DEPTH CAP, expressed as the height an all-prominent column of damage_number_stack_max_rows would
		// reach. Past it the offset stops growing and the deepest numbers share the top of the column.
		//
		// EACH COLUMN IS CAPPED IN ITS OWN ROWS: the tallest thing a side column can hold is a splash-sized
		// prominent figure, so a side column reaches its four rows in less vertical space than the centre one
		// and can never overshoot it. Nothing is dropped and nothing is evicted early even past the cap - the
		// deepest figures simply share the top row, which is a better fault than a column running off the top
		// of the view. With four rows a side, EIGHT splash figures on one target stay separately legible; past
		// that a single victim is being struck more times in one instant than anyone could read anyway.
		const float tallest =
			damage_number_height(damage_number_prominent_threshold, false, column != readout_column::centre);
		const float cap = (damage_number_stack_max_rows - 1)
		                  * (tallest + static_cast<float>(damage_number_stack_gap_pixels));
		return std::min(candidate, cap);
	}

	void in_game_screen::place_splash_readout(std::uint32_t anchor_id, std::string_view text,
	                                          const readout_style& style, float height,
	                                          readout_column& column, float& side_offset) const
	{
		// WHICH SIDE, decided by the columns themselves rather than by a toggle. Ask both sides where a figure
		// this tall would have to start and take the side that answers LOWEST, ties to the left.
		//
		// Under simultaneous arrival that alternates exactly: the first splash finds both sides free at row 0
		// and takes the left, the second finds the left busy and the right free and takes the right, the third
		// finds both busy at row 0 and both free at row 1 and takes the left again - L, R, L, R. And because
		// the answer is occupancy rather than a stored turn, a run of splash hits a second apart keeps landing
		// on the left at the head (the previous one has risen clear) instead of ping-ponging for no reason,
		// and a side that has been vacated is re-used before a fresh row is opened on the other.
		//
		// There is no per-target state to allocate, invalidate when the target dies, or clean up - which is
		// what a "next side" toggle keyed by anchor id would have cost, for the same result.
		// (the caller then asks the CHOSEN column for its slot, exactly as the centre path does, so one place
		// still decides every readout's row. The repeat sweep is deterministic - nothing spawns in between -
		// and costs a pass over a handful of live numbers.)
		const float left_slot = next_damage_stack_offset(anchor_id, readout_column::left, height);
		const float right_slot = next_damage_stack_offset(anchor_id, readout_column::right, height);
		column = left_slot <= right_slot ? readout_column::left : readout_column::right;
		// HOW FAR OUT, centre-to-centre: half an assumed direct figure, the clearance, and half of this
		// figure's own width. Measuring the splash figure's own half-width is what stops a long one from
		// growing back into the centre column - it moves further out instead - and the two sides stay
		// symmetric whenever they carry figures of the same length, which for one spell's footprint they
		// nearly always do.
		const readout_style centre_style =
			damage_number_style(damage_number_centre_reference_amount, false, false);
		const float centre_half = damage_number_half_width(
			damage_readout_text(damage_number_centre_reference_amount, false), centre_style);
		side_offset = centre_half + static_cast<float>(damage_number_splash_side_gap_pixels)
		              + damage_number_half_width(text, style);
	}

	void in_game_screen::spawn_damage_number(std::uint32_t anchor_id, int amount, double foot_world_x,
	                                         double foot_world_y, bool is_heal)
	{
		damage_number number;
		number.amount = amount;
		number.world_x = foot_world_x;
		number.world_y = foot_world_y;
		number.is_heal = is_heal;
		number.anchor_id = anchor_id;
		// always the CENTRE column: a melee blow and a pool push have no splash footprint to be at the edge of
		number.height = damage_number_height(amount, false, false);
		number.stack_offset = next_damage_stack_offset(anchor_id, number.column, number.height);
		m_damage_numbers.push_back(number);
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_damage, "damage_number", [&](journal_fields& fields)
		{
			fields.add("amount", amount)
				.add("heal", is_heal)
				.add("x", foot_world_x)
				.add("y", foot_world_y)
				.add("anchor", anchor_id)
				.add("stack_offset", m_damage_numbers.back().stack_offset)
				.add("height", m_damage_numbers.back().height);
		});
#endif
	}

	void in_game_screen::spawn_spell_number(std::uint32_t anchor_id, int amount, double foot_world_x,
	                                        double foot_world_y, bool from_spell,
	                                        hb::shared::game::damage_element element, std::string label,
	                                        bool is_heal, bool splash)
	{
		damage_number number;
		number.amount = amount;
		number.world_x = foot_world_x;
		number.world_y = foot_world_y;
		number.from_spell = from_spell;
		number.element = element;
		// WHAT THE FIGURE SAYS. The draw tests this before any ink as well, so a heal is green whatever element
		// its spell carries - but the TEXT branch is why it is set here: without it a heal read out as "-17pts"
		// over the head of the player it had just healed
		// (measured 2026-09-06: spell_hit amount -17 drew the damage wording). The melee producer has always
		// passed this; this one dropped it, which is why only SPELL heals were affected.
		number.is_heal = is_heal;
		number.label = std::move(label);
		number.anchor_id = anchor_id;
		number.splash = splash;
		const bool has_label = !number.label.empty();
		number.height = damage_number_height(amount, has_label, splash);
		// A SPLASH FIGURE LEAVES THE CENTRE COLUMN, whatever it says and whoever it lands on. A resist or an
		// immunity on a splash tile is still a splash outcome and reads out beside the direct one; so is a
		// splash HEAL, which keeps the green "+N" wording and the pool anchor every heal readout uses and
		// simply takes a side column at that height instead of the head's. Nothing in the game emits splash
		// healing today - this is what it will do when something does, rather than an undefined case.
		//
		// The ONE exception, and it is the pool path's rather than this one's: a splash heal landing on the
		// LOCAL player is drawn by the entity_hp push (see the queue site in handle_spell_hit - it stands this
		// producer down for a self-heal so one gain cannot draw two figures), and entity_hp carries no splash
		// flag, so the player's own splash heal would read as an ordinary centred "+N".
		if (splash)
		{
			// the text the SIDE OFFSET is measured from is the text that will be drawn, so a wide word
			// ("Resisted") is pushed clear by its own width rather than by a figure's
			const std::string measured = has_label ? number.label : damage_readout_text(amount, is_heal);
			place_splash_readout(anchor_id, measured, damage_number_style(amount, has_label, true),
			                     number.height, number.column, number.side_offset);
		}
		number.stack_offset = next_damage_stack_offset(anchor_id, number.column, number.height);
		m_damage_numbers.push_back(number);
#ifdef DEF_CLAUDE_TESTING
		// the SAME journal event as a melee number, with the two spell-only fields added: an agent draining
		// visual.damage reads one stream for both, rather than having to know which kind of blow it was
		journal_record(journal_channel::visual_damage, "damage_number", [&](journal_fields& fields)
		{
			fields.add("amount", m_damage_numbers.back().amount)
				.add("heal", is_heal)
				.add("x", foot_world_x)
				.add("y", foot_world_y)
				.add("from_spell", from_spell)
				.add("element", static_cast<int>(element))
				.add("label", m_damage_numbers.back().label)
				.add("anchor", anchor_id)
				.add("stack_offset", m_damage_numbers.back().stack_offset)
				.add("height", m_damage_numbers.back().height)
				// the side columns' two measured outputs, so an agent draining visual.damage can check the
				// geometry (which side, how far out) without a screenshot
				.add("splash", splash)
				.add("column", m_damage_numbers.back().column == readout_column::left
				                   ? "left"
				                   : (m_damage_numbers.back().column == readout_column::right ? "right"
				                                                                              : "centre"))
				.add("side_offset", m_damage_numbers.back().side_offset);
		});
#endif
	}

	const remote_entity* in_game_screen::remote_of(std::uint32_t object_id) const
	{
		const auto found = m_remote_entities.find(object_id);
		return found != m_remote_entities.end() ? &found->second : nullptr;
	}

	cursor_pick in_game_screen::pick_at(int logical_x, int logical_y)
	{
		// re-fit the cursor from the UI's 4:3 letterbox into the world's aspect (a no-op unless widescreen),
		// then scale into the world view (native pixels) the entities draw in
		m_context.target.map_ui_to_world(logical_x, logical_y, logical_x, logical_y);
		const int cursor_view_x = static_cast<int>(std::lround(logical_x * m_camera_zoom));
		const int cursor_view_y = static_cast<int>(std::lround(logical_y * m_camera_zoom));

		// IDENTIFY: every streamed entity is a candidate - player or creature, living or dead. There is no
		// filter in front of the hit test, exactly as the 1999 client contact-tested every drawn object and
		// captured one focus record from it. Whether the thing may be SWUNG AT is a separate verdict, resolved
		// once below on whatever the cursor actually landed on.
		const remote_entity* best = nullptr;
		int best_depth = std::numeric_limits<int>::min();
		std::uint32_t best_id = 0;
		for (const auto& entry : m_remote_entities)
		{
			const remote_entity& remote = entry.second;
			if (remote.sim == nullptr)
			{
				continue;
			}
			const game::entity& subject = *remote.sim;
			// hit-test against the position the entity is drawn at (sub-frame interpolation off is close
			// enough - the >= 5px margin absorbs the sub-pixel lag even for a running player)
			const world_point foot = entity_render_center(subject, 0.0, tile_pixels);
			const int rel_x = cursor_view_x - m_camera.to_screen_x(foot.x);
			const int rel_y = cursor_view_y - m_camera.to_screen_y(foot.y);
			// the KIND picks the art the mask is built from: a player has no registry display_id (it is 0, and
			// 0 is a real creature id rather than a sentinel), so a player tested against the creature masks
			// resolved another creature's silhouette and was unpickable with nothing logged.
			if (!m_hitmask.hit_test(subject, !remote.is_creature, rel_x, rel_y, creature_hit_margin_pixels))
			{
				continue;
			}
			// the topmost in draw order (greater tile y, then x, draws last / on top) wins an overlap
			const int depth = subject.tile_y() * depth_tile_stride + subject.tile_x();
			if (depth > best_depth)
			{
				best_depth = depth;
				best = &remote;
				best_id = entry.first;
			}
		}

		cursor_pick pick;
		if (best == nullptr)
		{
			return pick;
		}
		pick.id = best_id;
		pick.is_player = !best->is_creature;
		pick.dead = best->dead;
		pick.identifiable = true;
		pick.attackable = attackable_target(*best);
		pick.interactable = npc_interactable(*best);
		return pick;
	}

	void in_game_screen::update_cursor_pick()
	{
		m_cursor_pick = pick_at(m_context.mouse_x, m_context.mouse_y);
		m_cursor_self = self_pick_at(m_context.mouse_x, m_context.mouse_y, m_cursor_pick);
		m_hovered_creature_id = m_cursor_pick.id;
	}

	bool in_game_screen::tile_walkable(int tile_x, int tile_y) const
	{
		// terrain rule (shared with the server) AND not occupied by another entity, so a per-step re-validate
		// never marches the player onto a tile the server would reject as occupied
		return m_map.is_passable(tile_x, tile_y) && !tile_entity_occupied(tile_x, tile_y);
	}

	ground_probe in_game_screen::rain_ground_probe() const
	{
		// TERRAIN passability only (not entity occupancy - rain falls on tiles creatures stand on):
		// walls/rooftops/water-blocked tiles are where the drops must not show
		return [this](float world_x, float world_y)
		{
			return m_map.is_passable(static_cast<int>(std::floor(world_x / tile_pixels)),
			                         static_cast<int>(std::floor(world_y / tile_pixels)));
		};
	}

	bool in_game_screen::tile_entity_occupied(int tile_x, int tile_y) const
	{
		// any OTHER LIVE streamed entity (remote player or creature) standing on this tile - the same occupancy
		// the server's move validation uses. The local player is never in m_remote_entities, so its own tile
		// reads as free here (and find_path treats the start tile as standable regardless).
		for (const auto& entry : m_remote_entities)
		{
			if (entry.second.sim == nullptr || entry.second.dead)
			{
				continue; // a corpse does not block the tile - the server says so too (1999 behavior), and a
				          // client that disagreed made the ground where someone just died impassable to itself
				          // alone, which is the client deciding an outcome the server had already decided.
			}
			const game::entity& other = *entry.second.sim;
			if (other.tile_x() == tile_x && other.tile_y() == tile_y)
			{
				return true;
			}
		}
		return false;
	}

	game::tile_coord in_game_screen::tile_at_screen(int screen_x, int screen_y) const
	{
		// the mouse arrives in 640x480 UI-logical space; re-fit it into the world's aspect first (a no-op
		// unless widescreen, where the world fills the output but the UI stays letterboxed), then scale by the
		// zoom into the world-view space the camera expects.
		m_context.target.map_ui_to_world(screen_x, screen_y, screen_x, screen_y);
		const double world_x = m_camera.to_world_x(static_cast<int>(std::lround(screen_x * m_camera_zoom)));
		const double world_y = m_camera.to_world_y(static_cast<int>(std::lround(screen_y * m_camera_zoom)));
		return game::tile_coord{static_cast<int>(std::floor(world_x / tile_pixels)),
		                        static_cast<int>(std::floor(world_y / tile_pixels))};
	}

	void in_game_screen::face_cursor(int screen_x, int screen_y)
	{
		if (m_player_dead)
		{
			return; // dead: the corpse holds its dying pose until revive, and the server refuses a turn too
		}
		// turn to face the tile under the cursor, but only when it differs from the player's own tile
		const game::tile_coord at = tile_at_screen(screen_x, screen_y);
		if (at.x == m_player.tile_x() && at.y == m_player.tile_y())
		{
			return;
		}
		const auto facing = static_cast<std::uint8_t>(
			game::direction_to(m_player.tile_x(), m_player.tile_y(), at.x, at.y));
		if (facing == m_player.facing())
		{
			return; // already facing that way: nothing to turn, and nothing to tell the server. A held right
			        // button ticks this ten times a second, and re-sending the same facing every tick would be
			        // pure fan-out - every observer would get a broadcast saying nothing changed.
		}
		// LOCAL ADOPTION, unlike the stance toggle: turn NOW and let the server's broadcast correct us. A turn is
		// frequent and throttled, so a round trip before the sprite moves would put ~one RTT of lag on the single
		// most twitch-responsive input in the game; a stance toggle is rare enough to afford the wait, this is not.
		// Authority is not given up - a facing the server refuses (its own rate limit) is re-asserted by the
		// entity_facing_changed it sends us, which poll_network applies over the local value.
		m_player.set_direction(facing);
		send_facing_change(facing);
	}

	// ============================ ILLUSION (spells.md 4.50 items 25-28) ============================
	//
	// Four spells, one mechanism: a status on the VICTIM that changes what the VICTIM sees. Illusion (#80)
	// and Mass Illusion (#90) share `disguises_factions`; Illusion Movement (#77) and Mass Illusion
	// Movement (#95) share `inverts_movement`. A "mass" form is the SAME status applied over a 5x5 from the
	// aim, so it needs nothing here at all - the server's wider footprint is the whole difference.
	//
	// WHY THE CLIENT AND NOT THE WIRE: the deception is per-viewer, and the viewer is the one holding the
	// status. Reading it off the local player's own set costs no packet, no per-observer fan-out and no
	// refresh problem - see protocol.h status_effect_cache_row for the full argument and for the one case
	// (an entity that looks friendly to EVERYONE) this shape deliberately cannot express.

	bool in_game_screen::local_status_flag_active(
		std::uint8_t hb::shared::net::status_effect_cache_row::* flag) const
	{
		for (const hb::shared::net::active_status_entry& live : m_player_statuses)
		{
			// A status the cache has not delivered yet resolves to nullptr and contributes NOTHING. That is
			// the safe direction and the same rule the sheet's defence sum takes: an undelivered catalog
			// must never invent a deception, because a player fooled by a cache miss could never be told why.
			if (const hb::shared::net::status_effect_cache_row* row =
			        m_context.content.status_effect_of(live.status_effect_id);
			    row != nullptr && (row->*flag) != 0)
			{
				return true;
			}
		}
		return false;
	}

	game::combatant_identity in_game_screen::viewed_identity_of(const game::entity& subject,
	                                                            bool is_player) const
	{
		game::combatant_identity id = identity_of(subject, is_player);
		if (!illusion_disguises_factions())
		{
			return id;
		}
		// THE LIE. The allegiance LINE itself is not computed from this identity any more - under the flag the
		// plate prints 1999's own "(Unknown)" in grey and never asks compute_relationship at all (see
		// draw_entity_overlays) - so what is left here is the part of the deception that lives on the NAME
		// line: the criminal brand is dropped, because a plate whose allegiance reads "(Unknown)" over a name
		// burning red is not a partial disguise, it is a broken one. `team` is still overridden so that
		// anything reading the DISPLAYED identity (the agent-bridge probe's plate_faction, and any future
		// plate element) sees one consistent answer rather than the honest faction the line refuses to print.
		id.team = m_player.get_faction();
		id.criminal_count = 0;
		//
		// IT COVERS CREATURES AS WELL AS PLAYERS. That is 1999 read exactly: "(Unknown)" is written by
		// DrawNpcName (Game.cpp:29124), which is the CREATURE plate - the player plate got its lie from the
		// swapped status word instead. Applying the one string to both is the only reading under which
		// Confusion, which does no appearance swap at all, does what its own notify string claims
		// ("impossible to determine player allegience").
		//
		// THE LOCAL PLAYER NEVER REACHES HERE. The plate is drawn only for the hovered entry of
		// m_remote_entities, which the local player is not in - so a victim's own criminal brand is never
		// hidden from them by their own illusion.
		//
		// RULE 0 NO LONGER LEAKS THROUGH THE PLATE, and that is a side effect of the "(Unknown)" line worth
		// recording. compute_relationship's first line is `if (viewer.criminal_count > 0) return enemy`
		// (relationship.cpp), consulted before the target is looked at at all - so while the VIEWER was a
		// flagged criminal the old faction-colour lie was a complete no-op on them: every plate already read
		// enemy-red and nothing done to the target could change it. A line that prints one fixed string in one
		// fixed grey asks compute_relationship nothing, so the viewer's own brand cannot colour it. The
		// gameplay question underneath ("may a spell talk a criminal out of seeing the world as hostile?")
		// is still unanswered and still belongs to the CURSOR, which stays honest either way.
		return id;
	}

	std::string in_game_screen::plate_name_of(const remote_entity& remote) const
	{
		if (!remote.is_creature)
		{
			// AND THE NAME IS THE HALF THAT ACTUALLY DELIVERS THE SPELL (world.db 0106 `masks_identity`;
			// working/reference/original/Client/Game.cpp:29232, whose whole name block is guarded by
			// `if (m_iIlusionOwnerH == 0)` and whose else branch writes "?????"). A field of identical bodies
			// with their real names floating over them is not a disguise at all - the appearance swap on its
			// own would ship a spell that fails its own description.
			if (illusion_masks_identity())
			{
				return std::string(lang::get("world.nameplate_masked"));
			}
			return remote.display_name;
		}
		// PLAYERS ONLY, matching the swap and matching 1999: the masked string is written by DrawObjectName,
		// while DrawNpcName goes on printing the creature's kind. A creature's plate names WHAT it is rather
		// than WHO, its body was never disguised, and hiding "Cyclops" over a cyclops conceals nothing that is
		// not already on screen.
		//
		// The creature's kind name, localized through the content cache. Prefer the TEMPLATE id from the wire
		// (creatures cache -> the exact template internal_name), which disambiguates shared art like the three
		// guard templates; fall back to the entity_registry ART name when the template is not cached (still
		// localizes 1:1 art, e.g. slime). A missing creature.<name>.name key shows the raw internal name.
		namespace loc = hb::shared::game::localization;
		std::string internal;
		if (const hb::shared::net::creature_cache_row* tmpl = m_context.content.creature_of(remote.creature_id))
		{
			internal = tmpl->internal_name;
		}
		else if (remote.sim != nullptr)
		{
			if (const game::entity_entry* registered =
			        m_context.entity_registry.entry_of(remote.sim->display_id()))
			{
				internal = registered->internal_name;
			}
		}
		if (internal.empty())
		{
			return {};
		}
		return m_context.content.localization().resolve(loc::ns_creature, internal, loc::field_name, internal);
	}

	std::string in_game_screen::plate_allegiance_of(const game::entity& subject, bool is_player) const
	{
		if (illusion_disguises_factions())
		{
			return std::string(lang::get("world.faction.unknown"));
		}
		const game::combatant_identity displayed = viewed_identity_of(subject, is_player);
		const game::engagement eng = is_player
		                                 ? static_cast<const game::player&>(subject).get_engagement()
		                                 : game::engagement::civilian;
		return faction_label(displayed.team, is_player, eng, is_player && displayed.criminal_count > 0);
	}

	const game::entity* in_game_screen::disguised_body(const game::player& subject, std::size_t slot)
	{
		while (slot >= m_disguise_pool.size())
		{
			m_disguise_pool.push_back(std::make_unique<game::player>());
		}
		game::player& body = *m_disguise_pool[slot];
		// THE POSE IS THEIRS, THE LOOK IS YOURS. Everything the compositor reads other than the appearance -
		// tile, slide origin and clock, facing, action, animation phase, stance - comes from the entity they
		// really are, so a disguised player still walks where they walk and swings when they swing. Only
		// look() is replaced, which is the whole of 1999's substitution once its four packed appearance values
		// and its appearance colour are expressed as our appearance struct.
		//
		// THE STATUS WORD IS DELIBERATELY NOT COPIED, unlike 1999's `_tmp_iStatus = m_iStatus_IE`. Half of
		// that word was the FOE/citizen/criminal bits, which are the FACTION lie and are handled by
		// viewed_identity_of; the other half drove the body treatments, and ours are a far richer system than
		// 1999's flat bits (status_overlays.h). Copying the viewer's treatment onto everyone would push an
		// invisible player back to opaque and un-freeze a frozen one - a disguise that REVEALS is worse than
		// no disguise, so the treatment stays with the body wearing it.
		body = subject;
		body.look() = m_player.look();
		return &body;
	}

	game::tile_coord in_game_screen::illusion_mirror_goal(game::tile_coord goal) const
	{
		if (!illusion_inverts_movement())
		{
			return goal;
		}
		// REFLECT THROUGH THE PLAYER: goal' = p + (p - goal). Click north-east and walk south-west, by the
		// same number of tiles - which is what "inverts the players movements" means for a click-to-move
		// game that has no movement keys to swap. Nothing is clamped here: issue_move_to re-reads
		// walkability and occupancy from the mirrored tile and simply finds no path when the reflection
		// lands off the map or inside a wall, which is the same outcome as clicking a wall honestly.
		//
		// THE REFLECTION MOVES WITH THE PLAYER, and on the HELD drag that is a real behaviour rather than a
		// bug to file later. A single click mirrors ONCE and walks to a fixed tile, so it arrives and stops.
		// The held drag re-mirrors every repath tick from the player's NEW tile, so the goal recedes by a
		// tile for every tile walked and a victim holding the button toward somewhere flees from it for as
		// long as they hold. That is the honest reading of the held drag (which already tracks the cursor
		// continuously) run backwards, and it is a good deal more disorienting than a fixed inversion.
		const int player_x = m_player.tile_x();
		const int player_y = m_player.tile_y();
		return game::tile_coord{player_x + (player_x - goal.x), player_y + (player_y - goal.y)};
	}

	void in_game_screen::issue_move_to(int tile_x, int tile_y)
	{
		if (m_player_dead)
		{
			return; // dead: immovable until revive
		}
		if (m_warp_fade != warp_fade::none)
		{
			return; // locked during a teleport fade (covers click-to-move, which calls this directly)
		}
		// MOVING CANCELS THE CAST (spells.md 4.35b), and this used to be the opposite: the wind-up rooted the
		// caster here and the server refused the step too (move_reject reason 5), so a player who changed
		// their mind mid-cast was simply stuck. The 1999 convention is the other one - you move, you lose the
		// cast - and nothing is spent by losing it, because mana goes at resolution.
		//
		// It fires on the player's INTENT, which is what the server matches: it cancels when the move REQUEST
		// arrives, before validating the step, so a step then refused for terrain or a lost tile race still
		// ends the cast on both sides. A client that waited for move_confirm would hold a cast the server had
		// already dropped.
		if (has_cancellable_cast())
		{
			cancel_armed_cast();
		}
		if (m_cast_lock_seconds > 0.0)
		{
			return; // locked while a purely LOCAL cast (the dev Magic page) streams its visuals out
		}
		// a move onto the tile we already stand on is a STOP, not a move: clear the goal + path so a held repath
		// that lands on the player's own tile (after arriving under the cursor) settles cleanly instead of leaving a
		// lingering empty-path goal that pins the walk pose. (Fixes the 1-tile "walk animation never ends".)
		if (tile_x == m_player.tile_x() && tile_y == m_player.tile_y())
		{
			m_has_move_goal = false;
			m_path.clear();
			m_path_index = 0;
			if (m_player.is_moving())
			{
				m_player.start_rest();
			}
			return;
		}
		m_move_goal = game::tile_coord{tile_x, tile_y};
		m_has_move_goal = true;
		// the tiles other LIVE entities occupy this instant, so the pathfinder routes AROUND them and never
		// plans a step onto one (clicking an occupied tile walks the player as close as it can via the partial
		// path). A corpse is skipped for the same reason tile_entity_occupied skips it - the server walks over
		// one, so a path that detoured around it disagreed with the authority for no gain.
		std::unordered_set<std::uint32_t> occupied;
		occupied.reserve(m_remote_entities.size());
		for (const auto& entry : m_remote_entities)
		{
			if (entry.second.sim == nullptr || entry.second.dead)
			{
				continue;
			}
			occupied.insert(pack_tile(entry.second.sim->tile_x(), entry.second.sim->tile_y()));
		}
		const map_passability map(m_map, occupied);
		m_path = game::find_path(map, game::tile_coord{m_player.tile_x(), m_player.tile_y()}, m_move_goal);
		m_path_index = 0;
	}

	void in_game_screen::advance_along_path()
	{
		// dead: no stepping until revive (the body holds its dying pose; the server also rejects moves)
		if (m_player_dead)
		{
			return;
		}
		// staggered by a hit: no stepping while the flinch plays (the queued path resumes once it ends; the
		// server also rejects moves during this window)
		if (m_player_flinch_seconds > 0.0)
		{
			return;
		}
		// casting: no stepping while a spell cast streams out - the caster stays put for its cast_length
		if (m_cast_lock_seconds > 0.0)
		{
			return;
		}
		// nor while a cast is winding up - the caster is committed until the charge completes
		if (is_charging_spell())
		{
			return;
		}
		// A step is ready to start once the current RENDER SLIDE has finished. The slide's own clock is the
		// gate, not the action: a STANDING player can still have a slide in flight - the authoritative
		// correction after a rejected step glides back over one (reconcile_reject) - and this used to read
		// "not moving" as "ready", which both cut that glide short and turned a rejected step into a fresh
		// request every round trip instead of one per step-time. move_progress() returns 1.0 when there is no
		// slide at all, so a genuinely idle player is still ready immediately.
		const bool slide_done = m_player.move_progress() >= 1.0;
		if (m_path_index >= m_path.size())
		{
			// arrived: stop walking once the final slide of a commanded move completes. Gated on an active
			// move goal so this never interferes with other drivers of the player (e.g. the autowalk test).
			if (m_has_move_goal && slide_done && m_player.is_moving())
			{
				m_player.start_rest(); // settle into the current stance's stand pose (combat keeps combat)
				m_has_move_goal = false;
			}
			return;
		}
		if (!slide_done)
		{
			return;
		}
		// AUTHENTIC right-click stop: the original asks "is the right button down?" at every tile while
		// moving. If it is, halt at this tile boundary (direction is only changed once stopped - see
		// update()); if not, keep walking and never turn mid-move.
		if (m_right_held)
		{
			m_player.start_rest(); // settle into the current stance's stand pose (combat keeps combat)
			m_path.clear();
			m_path_index = 0;
			m_has_move_goal = false;
			return;
		}
		// networked: do not predict further ahead than the in-flight window allows
		if (m_networked && m_unconfirmed_moves >= max_in_flight_moves)
		{
			return;
		}

		const game::tile_coord next = m_path[m_path_index];
		if (!tile_walkable(next.x, next.y))
		{
			// proactive re-validate: the next tile is no longer walkable - re-path from here to the goal
			if (m_has_move_goal)
			{
				issue_move_to(m_move_goal.x, m_move_goal.y);
			}
			else
			{
				m_path.clear();
				m_path_index = 0;
			}
			return;
		}

		const int from_x = m_player.tile_x();
		const int from_y = m_player.tile_y();
		const game::direction dir = game::direction_from_delta(next.x - from_x, next.y - from_y);
		// running is decided here, at the tile boundary: hold shift OR the Ctrl+R toggle. Reading it only at
		// step start means a mid-slide change never alters the tile currently in progress. A character out of
		// stamina is forced to walk: in connected play the server downgrades a 0-SP run to a walk, so we predict
		// the walk too (gating on the mirrored SP) to avoid a run/walk animation mismatch. Offline test modes have
		// no server and no live SP, so they are never gated (autorun keeps running).
		const bool running = (m_context.shift_down || m_context.game.run_toggle) &&
		                     (!m_networked || m_vitals.sp > 0);
		m_player.start_move(dir, running); // predict immediately (optimistic)
		if (running)
		{
			// a run kicks dust off the tile being LEFT (the foot pushing off), one puff per step; walking
			// raises none - the 1999 client drew this sprite only for a run or a tremor
			// (working/reference/original/Client/Game.cpp:5787, "Traces de pas ou Tremor"). The puff alternates a few
			// px to either side so consecutive steps read as left/right footfalls instead of one dead-centre
			// trail; the offset matches the run sheet's own planted foot, which alternates about +/-4 px.
			//
			// NO STATUS SUPPRESSES THIS PUFF, deliberately - see the note above update_footstep_sounds. The
			// user's Invisibility spec is explicit that footstep PARTICLES and sounds keep playing, because
			// they are the spell's counterplay. Leave this unconditioned.
			m_run_dust_left_foot = !m_run_dust_left_foot;
			const double foot = m_run_dust_left_foot ? -run_dust_foot_offset : run_dust_foot_offset;
			const std::string_view kicked = m_weather.weather01() > run_wet_ground_threshold
			                                    ? run_splash_effect  // wet ground splashes instead
			                                    : run_dust_effect;
			m_effects.spawn_once(kicked, from_x * tile_pixels + tile_pixels / 2.0 + foot,
			                     from_y * tile_pixels + tile_pixels / 2.0, m_context.target,
			                     m_context.archives);
		}
		++m_path_index;
#ifdef DEF_CLAUDE_TESTING
		// a DELTA, at the tile boundary where the step is decided - not a per-frame position snapshot,
		// which would fill the ring in seconds and say nothing get_state cannot
		journal_record(journal_channel::state_player, "player_moved", [&](journal_fields& fields)
		{
			fields.add("from_x", from_x)
				.add("from_y", from_y)
				.add("to_x", next.x)
				.add("to_y", next.y)
				.add("direction", static_cast<int>(dir))
				.add("running", running)
				.add("predicted", true);
		});
#endif
		if (m_networked)
		{
			send_move_request(from_x, from_y, next.x, next.y, dir, running);
		}

		// stepping onto a teleport tile: this is the last step we may take. The server locks us the instant
		// this step lands and would reject anything further, so truncate the queued path here. The player
		// slides fully onto the tile and comes to rest; the warp (and fade) resolve a slide-length later, with
		// no rejected step or snap-back jitter in between. (Teleport decisions stay server-side; this only
		// keeps the predicted path from running past a tile we already know teleports.)
		if (m_teleport_tiles.contains(pack_tile(next.x, next.y)))
		{
			m_path.clear();
			m_path_index = 0;
			m_has_move_goal = false;
		}
	}

	void in_game_screen::send_move_request(int from_x, int from_y, int to_x, int to_y,
	                                       game::direction step_dir, bool running)
	{
		hb::shared::net::move_request request;
		request.sequence = m_move_sequence++;
		request.from_x = static_cast<std::int16_t>(from_x);
		request.from_y = static_cast<std::int16_t>(from_y);
		request.to_x = static_cast<std::int16_t>(to_x);
		request.to_y = static_cast<std::int16_t>(to_y);
		request.direction = static_cast<std::uint8_t>(step_dir);
		request.running = running ? 1 : 0;
		m_connection.queue(request.serialize());
		++m_unconfirmed_moves;
	}

	void in_game_screen::send_attack_request(std::uint32_t target_id, std::uint8_t attack_type,
	                                         std::uint8_t stance)
	{
		hb::shared::net::attack_request request;
		request.target_id = target_id;
		request.attack_type = attack_type;
		request.stance = stance;
		// SAFE ATTACK MODE, sampled at the swing (spells.md 4.58). 1 = protected, and a target the server
		// calls needs_force is refused; 0 opens the swing at a target that is not hostile. THE POLARITY IS
		// THE REVERSE of the ctrl_attack this field replaced, so it is read through the accessor and never
		// inverted by hand at a call site.
		//
		// THE MELEE sampler, so a held Ctrl still opens one blow at an ally. Read from the SAME value
		// attackable_target gates on. Reading only ctrl_down was a real split: with the latch armed and no key
		// held, the cursor advertised the swing, the click sent it, and the server dropped it at its
		// needs_force gate with nothing at all shown for the miss.
		request.safe_attack = melee_safe_attack_armed() ? 1 : 0;
		m_connection.queue(request.serialize());
#ifdef DEF_CLAUDE_TESTING
		journal_attack_request(target_id, attack_type, request.safe_attack != 0);
#endif
	}

	void in_game_screen::send_inventory_move(std::uint64_t guid, int pos_x, int pos_y, int pos_z)
	{
		if (m_player_dead)
		{
			return; // no item actions while dead (the icon snaps back; the server also rejects it)
		}
		if (!m_networked)
		{
			return; // local test: the drag is kept in memory only, nothing to persist to
		}
		hb::shared::net::inventory_move_request request;
		request.guid = guid;
		request.pos_x = static_cast<std::int16_t>(pos_x);
		request.pos_y = static_cast<std::int16_t>(pos_y);
		request.pos_z = static_cast<std::uint8_t>(pos_z);
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_equip(std::uint64_t guid)
	{
		if (m_player_dead || !m_networked)
		{
			return; // no equipping while dead
		}
		// gender gate: block a wrong-sex equip up front (a female-only Skirt on a male, say) so it never leaves the
		// bag - the server enforces the same rule as the authority/anti-cheat backstop. Equip only ever comes from
		// the bag, so the restriction rides the owned-item snapshot.
		for (const panel_item& item : m_owned_items)
		{
			if (item.guid == guid && !game::sex_can_wear(item.sex_restriction, m_player.look().sex))
			{
				hb::log::info("equip blocked: item '{}' is sex-restricted ({}) - wearer sex {}", item.name,
				              item.sex_restriction, static_cast<int>(m_player.look().sex));
				// world.LOCAL_notice.*, and through show_local_notice rather than by setting the two notice
				// fields by hand. It used to be `world.notice.wrong_sex`, which read exactly like one of the
				// server's notice_code strings and sat between two that are - but there has never been a
				// `wrong_sex` in the enum, because this refusal is decided here and never travels. The
				// namespace now says which kind it is without anyone having to check the enum to find out.
				show_local_notice("world.local_notice.wrong_sex");
				return;
			}
		}
		// broken gate: a 0-durability item is unusable until repaired (.claude/design/plans/completed/shop-dialog.md) - block it
		// up front like the sex restriction; the server enforces the same rule as the backstop.
		if (const panel_item* item = find_owned_item_by_guid(guid);
		    item != nullptr && item->max_durability > 0 && item->current_durability == 0)
		{
			hb::log::info("equip blocked: item '{}' is broken (0/{} durability)", item->name, item->max_durability);
			show_notice(hb::shared::net::notice_code::item_broken);
			return;
		}
		hb::shared::net::equip_request request;
		request.guid = guid;
		m_connection.queue(request.serialize());
		// Interface feedback for OUR OWN equip only - never for a remote player's. entity_equipment_updated
		// deliberately stays silent: you do not hear what other people put on.
		m_context.audio.play(sound_bindings::event("item_equip"));
	}

	void in_game_screen::send_unequip(std::uint64_t guid)
	{
		if (m_player_dead || !m_networked)
		{
			return; // no unequipping while dead
		}
		hb::shared::net::unequip_request request;
		request.guid = guid;
		m_connection.queue(request.serialize());
		m_context.audio.play(sound_bindings::event("item_place")); // ours only, as above
	}

	void in_game_screen::send_use_item(std::uint64_t guid)
	{
		if (m_player_dead || !m_networked)
		{
			return; // no using items while dead
		}
		// broken gate: a 0-durability item cannot be used until repaired (consumables are indestructible
		// today, so this future-proofs a wearable-with-use); the server enforces the same rule.
		if (const panel_item* item = find_owned_item_by_guid(guid);
		    item != nullptr && item->max_durability > 0 && item->current_durability == 0)
		{
			show_notice(hb::shared::net::notice_code::item_broken);
			return;
		}
		hb::shared::net::use_item_request request;
		request.guid = guid;
		m_connection.queue(request.serialize());
		// Consuming it: the character's own gulp, at the player so a nearby drinker is audible too. The
		// original only voiced DEF_ITEMTYPE_EAT, but the sample is a swallow and reads correctly for a
		// potion as well, so every consumable uses it rather than drinking in silence.
		if (const panel_item* item = find_owned_item_by_guid(guid);
		    item != nullptr && item->item_type == static_cast<int>(game::item_type::consumable))
		{
			play_sound_at(m_player, sound_bindings::character(sound_bindings::character_sound::consume,
			                                                  m_player.look().sex));
		}
	}

	void in_game_screen::send_pickup_request(std::uint32_t ground_instance_id)
	{
		if (!m_networked)
		{
			return;
		}
		hb::shared::net::pickup_request request;
		request.ground_instance_id = ground_instance_id;
		m_connection.queue(request.serialize());
		// Optimistic, like the equip click: the client already gates range and ownership, so a refusal is
		// rare, and waiting for the server would put the sound noticeably behind the grab.
		m_context.audio.play(sound_bindings::event("item_obtained"));
	}

	bool in_game_screen::pointer_on_self(int logical_x, int logical_y)
	{
		// the cursor over the player's own sprite box (approximate: ~one tile wide, body+head tall above the
		// foot), OR over the ground tile the player stands on. Either is a "click your own character" - a pickup,
		// never a move. The generous box catches clicks on the body/head (which map to a tile NORTH of the foot,
		// the cause of the click "passing through" to a move).
		const world_point foot = entity_render_center(m_player, 0.0, tile_pixels);
		// re-fit into the world's aspect for the sprite-box test (no-op unless widescreen); tile_at_screen below
		// re-fits on its own, so it keeps the original UI coords.
		int wx = logical_x, wy = logical_y;
		m_context.target.map_ui_to_world(wx, wy, wx, wy);
		const int sx = static_cast<int>(std::lround(wx * m_camera_zoom));
		const int sy = static_cast<int>(std::lround(wy * m_camera_zoom));
		const int fx = m_camera.to_screen_x(foot.x);
		const int fy = m_camera.to_screen_y(foot.y);
		if (sx >= fx - self_pick_half_width && sx <= fx + self_pick_half_width &&
		    sy >= fy - self_pick_height_up && sy <= fy + self_pick_height_down)
		{
			return true;
		}
		const game::tile_coord tile = tile_at_screen(logical_x, logical_y);
		return tile.x == m_player.tile_x() && tile.y == m_player.tile_y();
	}

	self_pick in_game_screen::self_pick_at(int logical_x, int logical_y, const cursor_pick& hit)
	{
		// PIXEL-PERFECT ON OURSELVES, exactly as pick_at tests every remote: re-fit the cursor out of the UI's
		// 4:3 letterbox into the world's aspect, scale into the world view, and offset from the foot anchor.
		// The generous self box is NOT used here - it is what swallowed overlapping entities in the first place.
		int wx = logical_x;
		int wy = logical_y;
		m_context.target.map_ui_to_world(wx, wy, wx, wy);
		const world_point foot = entity_render_center(m_player, 0.0, tile_pixels);
		const int rel_x = static_cast<int>(std::lround(wx * m_camera_zoom)) - m_camera.to_screen_x(foot.x);
		const int rel_y = static_cast<int>(std::lround(wy * m_camera_zoom)) - m_camera.to_screen_y(foot.y);
		self_pick result;
		result.on_sprite = m_hitmask.hit_test(m_player, true, rel_x, rel_y, creature_hit_margin_pixels);

		const remote_entity* other = hit.identifiable ? remote_of(hit.id) : nullptr;
		if (other == nullptr || other->sim == nullptr)
		{
			result.hides_pick = true; // nothing under the point contests us
			return result;
		}
		if (!result.on_sprite)
		{
			return result; // our art is not there at all: whatever was picked is what the player sees
		}
		// BOTH silhouettes cover the point, so the one drawn LATER is the one on screen. Same key
		// build_draw_items sorts entities by (row, then column); the draw BAND is deliberately left out - it
		// only ever demotes a corpse, and a corpse is neither attackable nor interactable, so every caller
		// already falls through to the same pickup either way.
		const int self_depth = m_player.tile_y() * depth_tile_stride + m_player.tile_x();
		const int other_depth = other->sim->tile_y() * depth_tile_stride + other->sim->tile_x();
		result.hides_pick = self_depth > other_depth;
		return result;
	}

	bool in_game_screen::resolve_held_cursor(bool& on_self, bool& on_enemy, std::uint32_t& enemy_id)
	{
		// Shared prologue for both held-action handlers: classify what the held cursor points at (self / an
		// attackable enemy / neither) and enforce NON-STICKY targeting - the instant the cursor is no longer on the
		// engaged target, drop the attack + its chase. Returns false when the player is dead (the caller takes no
		// held action); the three out-params are only meaningful when it returns true.
		if (m_player_dead)
		{
			return false;
		}
		// the frame's pick and its self verdict, not a second hit test: both were resolved once this step.
		// The HELD action takes the same ordering as the click (self_pick_at): an entity our own body does not
		// cover wins the cursor, so dragging a held left button over a creature standing north of us keeps
		// attacking instead of flipping to a pickup the moment its art touches our generous self box.
		enemy_id = m_cursor_self.hides_pick ? 0 : m_cursor_pick.id;
		on_enemy = enemy_id != 0 && m_cursor_pick.attackable;
		on_self = m_cursor_self.hides_pick
		          && (m_cursor_self.on_sprite || pointer_on_self(m_context.mouse_x, m_context.mouse_y));
		if (m_attack_target_id != 0 && !(on_enemy && enemy_id == m_attack_target_id))
		{
			m_attack_target_id = 0; // cursor left the engaged target: stop attacking it (no sticky targeting)
			m_pending_attack_id = 0;
		}
		return true;
	}

	void in_game_screen::update_held_left_action()
	{
		// re-select the held-left action from what is under the cursor RIGHT NOW, so dragging the cursor between
		// yourself, an enemy, and open ground switches the action live (self -> pickup, enemy -> attack, ground ->
		// move). This only flips the mode flags; the per-mode update blocks (pickup / attack-repeat / move-repath)
		// carry out the throttled work.
		bool on_self = false;
		bool on_enemy = false;
		std::uint32_t enemy_id = 0;
		if (!resolve_held_cursor(on_self, on_enemy, enemy_id))
		{
			return; // a dead player takes no held action
		}
		if (on_self)
		{
			// Do NOT flip to pickup while a move is in flight: tile_x/y jumps to the DESTINATION the instant a step
			// starts (entity.h), so a 1-tile move momentarily puts the cursor on our own tile - switching to pickup
			// here would wipe the move goal and the walk would never settle to a stand. Wait until settled.
			if (!m_pickup_held && !m_player.is_moving() && !m_has_move_goal)
			{
				m_mouse_held = false;
				m_pickup_held = true;
			}
			return;
		}
		if (on_enemy)
		{
			m_pickup_held = false;
			m_mouse_held = false;
			const remote_entity* enemy = remote_of(enemy_id);
			if (enemy != nullptr && enemy->sim != nullptr &&
			    m_attack_target_id != enemy_id) // engage a NEW target (abandons any prior chase inside engage_target)
			{
				engage_target(*enemy->sim, true);
			}
			return;
		}
		// over open ground -> walk toward the cursor. Coming FROM pickup / a just-cleared attack (or not yet moving),
		// start the move; the repath block then keeps walking to the cursor while held.
		if (m_pickup_held || !m_mouse_held)
		{
			m_pickup_held = false;
			m_mouse_held = true;
			m_repath_timer_seconds = repath_interval_seconds; // fire a repath immediately next tick
		}
	}

	void in_game_screen::update_held_right_action()
	{
		// the RIGHT button, held, follows the cursor like the left one but is ACTION-ONLY - it never moves or paths:
		// on an enemy it is a STATIONARY attack, on yourself a pickup, on open ground it just faces the cursor
		// (handled by the right-hold facing block in update). Non-sticky targeting is shared via resolve_held_cursor.
		bool on_self = false;
		bool on_enemy = false;
		std::uint32_t enemy_id = 0;
		if (!resolve_held_cursor(on_self, on_enemy, enemy_id))
		{
			return; // a dead player takes no held action
		}
		if (on_self)
		{
			if (!m_pickup_held && !m_player.is_moving())
			{
				m_pickup_held = true;
			}
			return;
		}
		if (on_enemy)
		{
			m_pickup_held = false;
			const remote_entity* enemy = remote_of(enemy_id);
			if (enemy != nullptr && enemy->sim != nullptr && m_attack_target_id != enemy_id)
			{
				engage_target(*enemy->sim, false); // stationary: right click never paths or dashes
			}
			return;
		}
		// over open ground / no target: no attack, no pickup. The right-hold facing block turns us to the cursor.
		m_pickup_held = false;
	}

	void in_game_screen::begin_pickup()
	{
		// settle / not-busy gate (the on-tile rule: pickup starts only when fully on a tile and not mid-action);
		// a dead player cannot pick up until revive
		if (m_player_dead || m_pickup_cooldown_seconds > 0.0 || m_swing_busy_seconds > 0.0 ||
		    m_player_flinch_seconds > 0.0 || m_player.is_moving())
		{
			return;
		}
		// a pickup cancels any walk command / queued attack
		m_has_move_goal = false;
		m_path.clear();
		m_path_index = 0;
		m_pending_attack_id = 0;
		m_attack_target_id = 0;
		// play the pickup animation; the busy timer holds it through to its end (then update() settles to stand)
		m_player.start_action(game::entity_action::pickup);
		m_swing_busy_seconds =
			m_player.action_duration(static_cast<std::uint8_t>(game::entity_action::pickup));
		m_pickup_cooldown_seconds = pickup_cooldown_seconds;
		// grab a ground item under us if one is there (inert until the item system drops items)
		std::uint32_t top_id = 0;
		int top_z = -1;
		for (const auto& [instance_id, item] : m_ground_items)
		{
			if (item.tile_x == m_player.tile_x() && item.tile_y == m_player.tile_y() && item.z > top_z)
			{
				top_z = item.z;
				top_id = instance_id;
			}
		}
		if (top_z >= 0)
		{
			send_pickup_request(top_id); // the server re-resolves the authoritative top
		}
	}

	std::uint64_t in_game_screen::server_now_ms() const
	{
		if (!m_context.session.has_server_time)
		{
			return 0; // the server clock has not synced yet
		}
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
		                         std::chrono::steady_clock::now() - m_context.session.server_synced_at)
		                         .count();
		return m_context.session.server_unix_seconds * 1000ull +
		       static_cast<std::uint64_t>(std::max<std::int64_t>(0, elapsed));
	}

	std::uint8_t in_game_screen::ground_item_alpha(const ground_item& item) const
	{
		// the owner, an unowned item, or one past its protection window all draw at full opacity; a non-owner
		// during the window draws faded (the live clock lifts the fade itself at expiry, no message needed).
		if (item.owner_id == 0 || item.owner_id == m_player.id())
		{
			return 255;
		}
		const std::uint64_t now = server_now_ms();
		if (now == 0 || now >= item.owner_protect_until)
		{
			return 255;
		}
		return ground_item_unowned_alpha;
	}

	void in_game_screen::show_notice(hb::shared::net::notice_code code)
	{
		std::string_view id;
		switch (code)
		{
		case hb::shared::net::notice_code::ground_tile_full: id = "world.notice.ground_tile_full"; break;
		case hb::shared::net::notice_code::inventory_full: id = "world.notice.inventory_full"; break;
		case hb::shared::net::notice_code::not_owner_yet: id = "world.notice.not_owner_yet"; break;
		case hb::shared::net::notice_code::too_far: id = "world.notice.too_far"; break;
		case hb::shared::net::notice_code::item_gone: id = "world.notice.item_gone"; break;
		case hb::shared::net::notice_code::on_cooldown: id = "world.notice.on_cooldown"; break;
		case hb::shared::net::notice_code::item_broken: id = "world.notice.item_broken"; break;
		case hb::shared::net::notice_code::cannot_afford: id = "world.notice.cannot_afford"; break;
		case hb::shared::net::notice_code::not_sellable: id = "world.notice.not_sellable"; break;
		// spell cast refusals. spell_not_known is authored even though the CAST path never sends it (a cast of
		// an unlearned spell is dropped silently, as an anti-cheat signal); the acquisition path can still
		// raise the code, and a code with no string would be a silent failure either way.
		case hb::shared::net::notice_code::spell_not_known: id = "world.notice.spell_not_known"; break;
		case hb::shared::net::notice_code::not_enough_mana: id = "world.notice.not_enough_mana"; break;
		case hb::shared::net::notice_code::spell_on_cooldown: id = "world.notice.spell_on_cooldown"; break;
		case hb::shared::net::notice_code::out_of_range: id = "world.notice.out_of_range"; break;
		case hb::shared::net::notice_code::no_valid_target: id = "world.notice.no_valid_target"; break;
		case hb::shared::net::notice_code::cast_interrupted: id = "world.notice.cast_interrupted"; break;
		case hb::shared::net::notice_code::cast_failed: id = "world.notice.cast_failed"; break;
		case hb::shared::net::notice_code::magic_forbidden: id = "world.notice.magic_forbidden"; break;
		// THE CAST GATE'S STAT BACKSTOP, THREE CODES SINCE 2026-09-09 (protocol.h 18 / 22 / 23). One gate
		// tests INT, level and SPI and it answered all three with int_too_low, so the string had to stay
		// vague enough to cover them ("you are not wise enough"). Resurrection (INT 100 / SPI 200) made that
		// absurd rather than merely imprecise - a caster with INT 200 was told their intelligence was too
		// low - so each requirement now carries its own code and its own line, and int_too_low's line
		// NARROWED to INT alone. The server sends the first unmet one only, so exactly one of these prints.
		case hb::shared::net::notice_code::int_too_low: id = "world.notice.int_too_low"; break;
		case hb::shared::net::notice_code::level_too_low: id = "world.notice.level_too_low"; break;
		case hb::shared::net::notice_code::spirit_too_low: id = "world.notice.spirit_too_low"; break;
		case hb::shared::net::notice_code::already_protected: id = "world.notice.already_protected"; break;
		// SAFE ATTACK MODE refused the cast (protocol.h notice_code 20). Only the attack-mode half of the
		// rule arrives here: a field spell cast inside a no-damage zone is refused by the ordinary offensive
		// gate and answers magic_forbidden (17) above, so this string must not mention safe zones.
		case hb::shared::net::notice_code::safe_mode_forbids: id = "world.notice.safe_mode_forbids"; break;
		// A STATUS EFFECT ON US REFUSED THE ACTION (protocol.h notice_code 21) - one code for all three gates
		// (blocks_cast / blocks_attack / blocks_pickup), so the string must NOT name a status or an action. It
		// cannot: the player already knows which action they attempted, and WHICH status is answered by their
		// own icon bar and its pie timer, which is where they have to look to find out how long it lasts.
		case hb::shared::net::notice_code::status_forbids: id = "world.notice.status_forbids"; break;
		case hb::shared::net::notice_code::none:
		default: return; // nothing to show
		}
		show_local_notice(id);
	}

	void in_game_screen::show_local_notice(std::string_view lang_id)
	{
		m_notice_text = std::string(lang::get(lang_id));
		m_notice_seconds = ground_notice_seconds;
	}

	void in_game_screen::show_notice_text(std::string text, double seconds)
	{
		m_notice_text = std::move(text);
		m_notice_seconds = seconds;
	}

	void in_game_screen::handle_spell_scan_result(const hb::shared::net::spell_scan_result& result)
	{
		// THE SCAN ANSWER (spells.md 4.60), caster-only and never broadcast. It is a SNAPSHOT taken when the
		// beat resolved, so it is drawn as a READING and not as a bar: nothing re-sends it when the target's
		// hp moves afterwards, and a bar the client kept on screen would go on asserting a number that stopped
		// being true the moment the next blow landed. A line that says what was true, and then goes, cannot
		// lie about when it was true.
		//
		// THE STRING IS COMPOSED HERE, and that is the localization rule rather than a convenience. The server
		// sends the VALUES because the alternative - " Player: %s HP:%d MP:%d." assembled server-side, which
		// is what 1999 did down its chat channel - is a pre-resolved localized string on the wire.
		//
		// THE NAME RESOLVES THROUGH THE CONTENT CACHE, or shows RAW. target_name is either a character's name
		// or a creature's internal_name; a character has no localization entry and correctly misses, and an
		// un-localized creature shows its internal name, which is the house rule working rather than a gap.
		namespace loc = hb::shared::game::localization;
		const std::string display_name = m_context.content.localization().resolve(
			loc::ns_creature, result.target_name, loc::field_name, result.target_name);
		show_notice_text(std::vformat(lang::get("world.spell_scan_result"),
		                              std::make_format_args(display_name, result.hp, result.max_hp, result.mp,
		                                                    result.max_mp)),
		                 spell_scan_notice_seconds);
		hb::log::debug("scan: target {} ({}) hp {}/{} mp {}/{}", result.target_id, result.target_name, result.hp,
		               result.max_hp, result.mp, result.max_mp);
	}

	void in_game_screen::begin_attack(std::uint32_t target_id, std::uint8_t attack_type)
	{
		// face the target so the swing points at it (look it up in the streamed remotes)
		const auto found = m_remote_entities.find(target_id);
		if (found != m_remote_entities.end())
		{
			const game::entity& target = *found->second.sim;
			const game::direction face = game::direction_from_delta(target.tile_x() - m_player.tile_x(),
			                                                        target.tile_y() - m_player.tile_y());
			m_player.set_direction(static_cast<std::uint8_t>(face));
		}
		// predict the swing: the STANCE picks the pose for EVERY attack type - peace stance uses the restrained
		// peace motion (and deals no damage, enforced server-side); combat stance uses the melee swing. A
		// critical is a plain swing either way (it differs only in reach + bonus).
		const bool combat_swing = m_player.is_combat_stance();
		m_player.start_action(combat_swing ? game::entity_action::attack_combat
		                                   : game::entity_action::attack_peace);
		// busy for the swing duration; the next swing / settle-to-stand waits it out (a plain swing has no
		// extra hold - only the dash adds an impact hold, set in engage_target)
		m_swing_busy_seconds = m_player.action_duration(m_player.action());
		if (m_networked)
		{
			send_attack_request(target_id, attack_type,
			                    m_player.is_combat_stance() ? stance_combat : stance_peace);
		}
	}

	void in_game_screen::engage_target(const game::entity& target, bool allow_move)
	{
		if (m_player_dead)
		{
			return; // dead: cannot attack until revive
		}
		m_pending_interact_id = 0; // choosing a fight abandons any walk-to-talk intent
		const std::uint32_t target_id = target.id();
		const int reach = game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(), target.tile_x(),
		                                           target.tile_y());

		// attack type from held modifiers. A dash is a movement, so it is only a left-click option (allow_move)
		// and only from exactly the dash distance; Alt = critical (the long-reach strike); else basic.
		std::uint8_t type = attack_type_basic;
		if (m_context.alt_down)
		{
			type = attack_type_critical;
		}
		else if (allow_move && m_context.shift_down && reach == dash_distance_tiles)
		{
			type = attack_type_dash;
		}

		const bool busy = m_swing_busy_seconds > 0.0; // mid-swing or in the recovery hold: cannot start a new one

		// DASH: the two-tile lunge (move + attack in one). Predict it locally - slide one tile toward the target
		// WHILE swinging (start_lunge) - and send the dash request; the server moves + strikes. A one-shot (no
		// hold-repeat). Only when settled, not busy, and the step tile is clear; otherwise fall to a basic.
		if (type == attack_type_dash)
		{
			const int dx = (target.tile_x() > m_player.tile_x()) - (target.tile_x() < m_player.tile_x());
			const int dy = (target.tile_y() > m_player.tile_y()) - (target.tile_y() < m_player.tile_y());
			if (!m_player.is_moving() && !busy &&
			    tile_walkable(m_player.tile_x() + dx, m_player.tile_y() + dy) &&
			    !tile_entity_occupied(m_player.tile_x() + dx, m_player.tile_y() + dy))
			{
				m_has_move_goal = false;
				m_path.clear();
				m_path_index = 0;
				m_pending_attack_id = 0;
				m_attack_target_id = 0; // a dash does not auto-repeat (it would need a fresh 2-tile gap)
				// the lunge uses the stance's pose: a peace-stance dash slides in with the restrained peace motion
				// and deals no damage (server-enforced); combat lunges with the melee swing. Everything else (the
				// slide, the impact hold) is identical.
				m_player.start_lunge(game::direction_from_delta(dx, dy),
				                     static_cast<std::uint8_t>(m_player.is_combat_stance()
				                                                   ? game::entity_action::attack_combat
				                                                   : game::entity_action::attack_peace));
				// hold the down-strike frame so the lunge lands with impact (the original's attack-move beat)
				m_player.hold_action_frame(dash_strike_frame, dash_strike_hold_extra);
				m_swing_busy_seconds = m_player.action_duration(m_player.action()); // includes the impact hold
				if (m_networked)
				{
					send_attack_request(target_id, attack_type_dash,
					                    m_player.is_combat_stance() ? stance_combat : stance_peace);
				}
				return;
			}
			type = attack_type_basic; // could not dash right now: treat as a basic approach/strike
		}

		// BASIC / CRITICAL: strike now if within this type's reach (basic = 1 tile, critical = crit reach);
		// else engage + (left click only) walk/run in, queuing the swing to fire on arrival.
		const int max_reach = (type == attack_type_critical) ? m_crit_attack_range : hand_reach_tiles;
		const bool in_range = reach >= hand_reach_tiles && reach <= max_reach;
		m_attack_target_id = target_id; // engage for the hold-to-attack repeat (cleared on button-up)
		m_attack_target_type = type;
		if (in_range && !m_player.is_moving() && !busy)
		{
			m_has_move_goal = false; // a swing cancels any walk command
			m_path.clear();
			m_path_index = 0;
			m_pending_attack_id = 0;
			begin_attack(target_id, type);
		}
		else
		{
			m_pending_attack_id = target_id;
			m_pending_attack_type = type;
			if (reach > max_reach && allow_move)
			{
				m_mouse_held = false; // a chase-to-attack is a one-shot approach, not a held drag-repath
				m_repath_timer_seconds = 0.0;
				issue_move_to(target.tile_x(), target.tile_y());
			}
			// right click (no allow_move) out of reach: nothing moves; the pending self-cancels next update
		}
	}

	bool in_game_screen::npc_interactable(const remote_entity& remote) const
	{
		if (!remote.is_creature || remote.dead || remote.creature_id == 0)
		{
			return false;
		}
		// "interactable" reaches the client as authored dialogue content: a creature template with offerings
		// in the npc_dialogue cache is talkable (the server's creatures.interactable flag gates its side).
		if (m_context.content.offerings_of(remote.creature_id).empty())
		{
			return false;
		}
		// never talk to a hostile - the same shared relationship verdict the server enforces
		const game::relationship rel =
			game::compute_relationship(identity_of(m_player, true), identity_of(*remote.sim, false));
		return rel != game::relationship::enemy;
	}

	void in_game_screen::begin_npc_interact(const game::entity& target)
	{
		if (m_player_dead)
		{
			return; // dead: no chatting until revive
		}
		// talking replaces any combat intent (the click chose conversation, not a swing) and is a ONE-SHOT
		// action, so clear the held-mouse flags NOW: once the conversation bar opens it consumes every button
		// event, so the normal mouse-up reset never runs - a still-armed held-follow would then drag the player
		// toward the cursor the moment they move the mouse (the reported "stuck mouse button" after talking).
		m_pending_attack_id = 0;
		m_attack_target_id = 0;
		m_left_held = false;  // not a held action-follow (update_held_left_action)
		m_mouse_held = false; // not a held repath-to-cursor
		const int reach = game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(), target.tile_x(),
		                                           target.tile_y());
		if (reach <= game::npc_interaction_range_tiles)
		{
			m_pending_interact_id = 0;
			send_npc_interact_request(target.id());
			return;
		}
		// out of range: walk toward the NPC and let update() fire the request on arrival (the click-to-
		// approach shape the queued attack uses)
		m_pending_interact_id = target.id();
		m_repath_timer_seconds = 0.0;
		issue_move_to(target.tile_x(), target.tile_y());
	}

	void in_game_screen::send_npc_interact_request(std::uint32_t npc_guid)
	{
		if (!m_networked)
		{
			return; // conversations are server-run; a local test has no server to answer
		}
		hb::shared::net::npc_interact_request request;
		request.npc_guid = npc_guid;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_npc_offering_request(std::uint32_t npc_guid, std::uint32_t offering_id)
	{
		if (!m_networked)
		{
			return;
		}
		hb::shared::net::npc_offering_request request;
		request.npc_guid = npc_guid;
		request.offering_id = offering_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_npc_choice_request(std::uint32_t npc_guid, std::uint32_t choice_id)
	{
		if (!m_networked)
		{
			return;
		}
		hb::shared::net::npc_choice_request request;
		request.npc_guid = npc_guid;
		request.choice_id = choice_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_npc_leave_request(std::uint32_t npc_guid)
	{
		if (!m_networked)
		{
			return;
		}
		hb::shared::net::npc_leave_request request;
		request.npc_guid = npc_guid;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_chat_request(hb::shared::net::chat_channel channel, const std::string& text)
	{
		if (!m_networked)
		{
			return; // chat is server-routed; a local test has nobody to broadcast it
		}
		hb::shared::net::chat_send_request request;
		request.channel = channel;
		request.text = text;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_shop_open_request(std::uint32_t npc_guid, std::uint32_t offering_id)
	{
		if (!m_networked)
		{
			return; // shops are server-run; a local test has no server to answer
		}
		hb::shared::net::shop_open_request request;
		request.npc_guid = npc_guid;
		request.offering_id = offering_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_shop_buy_request(std::uint32_t item_id, int quantity)
	{
		if (!m_networked || m_shop_npc_guid == 0)
		{
			return;
		}
		hb::shared::net::shop_buy_request request;
		request.npc_guid = m_shop_npc_guid;
		request.item_id = item_id;
		request.quantity = static_cast<std::uint32_t>(std::clamp(quantity, 1, game::shop_max_buy_quantity));
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_shop_sell_request(std::uint64_t guid, int quantity)
	{
		if (!m_networked || m_shop_npc_guid == 0)
		{
			return;
		}
		hb::shared::net::shop_sell_request request;
		request.npc_guid = m_shop_npc_guid;
		request.guid = guid;
		request.quantity = static_cast<std::uint32_t>(std::max(0, quantity)); // 0 = the whole stack
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_shop_buyback_request(std::uint64_t buyback_id)
	{
		if (!m_networked || m_shop_npc_guid == 0)
		{
			return;
		}
		hb::shared::net::shop_buyback_request request;
		request.npc_guid = m_shop_npc_guid;
		request.buyback_id = buyback_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_shop_repair_request(std::uint64_t guid, bool repair_all)
	{
		if (!m_networked || m_shop_npc_guid == 0)
		{
			return;
		}
		hb::shared::net::shop_repair_request request;
		request.npc_guid = m_shop_npc_guid;
		request.guid = guid;
		request.repair_all = repair_all ? 1 : 0;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::reconcile_reject(int x, int y, std::uint8_t direction,
	                                      hb::shared::net::move_reject_reason reason)
	{
		// The server refused a predicted step. Three separate decisions, and they used to be one:
		//
		// 1. WHERE. The authoritative tile is not negotiable. But how we GET there is: a correction under one
		//    tile is glided back over a step-time, because set_tile ends the slide outright and teleported the
		//    sprite mid-stride. Anything larger is a warp and still snaps.
		// 2. THE POSE. start_rest(), not a forced stand_peace - a rejected step used to visibly drop a player
		//    out of combat stance.
		// 3. THE JOURNEY. Only an OCCUPANCY loss authorizes keeping the goal: someone got to the tile first,
		//    the winner is now in our occupancy set, so a fresh path routes around them and the walk continues
		//    with a detour as the only thing the player notices. The common case is the follow stall - A
		//    walking one tile behind B is rejected on B's vacated tile and used to stop dead. Every other
		//    reason is an authority correction (bad origin, too fast, immobile, out of range, unclassified):
		//    accept it and re-plan nothing. The client decides nothing about the outcome here - only whether
		//    it still has a goal.
		using reject_reason = hb::shared::net::move_reject_reason;
		const bool occupancy_loss =
			reason == reject_reason::blocked_entity || reason == reject_reason::blocked_terrain;
#ifdef DEF_CLAUDE_TESTING
		const int rejected_from_x = m_player.tile_x();
		const int rejected_from_y = m_player.tile_y();
#endif
		// where the sprite is drawn RIGHT NOW, in fractional tiles - entity_render_center IS the expression the
		// draw places the sprite at, so this is exactly the pixel the correction starts from
		const world_point drawn = entity_render_center(m_player, 0.0, tile_pixels);
		const double drawn_tile_x = drawn.x / tile_pixels - 0.5;
		const double drawn_tile_y = drawn.y / tile_pixels - 0.5;
		const double correction_tiles =
			std::max(std::abs(drawn_tile_x - x), std::abs(drawn_tile_y - y));
		const bool glide = correction_tiles < move_correction_glide_max_tiles;

		m_player.set_direction(direction);
		m_player.start_rest(); // the stance-aware stand: a combat-stance player stays in combat stance
		if (glide)
		{
			// glide the rubber-band instead of teleporting it. glide_to re-seeds the slide from the drawn
			// position and leaves the pose alone; begin_slide underneath still snaps past its own distance
			// ceiling, so this can never turn a warp into a flight across the map.
			m_player.glide_to(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
			                  move_correction_glide_seconds);
		}
		else
		{
			m_player.set_tile(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
		}
		m_unconfirmed_moves = 0;
		m_path.clear();
		m_path_index = 0;
		if (occupancy_loss && m_has_move_goal)
		{
			// keep the goal and re-path from the authoritative tile (issue_move_to re-reads occupancy, so the
			// winner of the tile is routed around). issue_move_to re-sets m_has_move_goal itself.
			const game::tile_coord goal = m_move_goal;
			issue_move_to(goal.x, goal.y);
		}
		else
		{
			m_has_move_goal = false;
		}
		hb::log::info("move rejected by server (reason {}) - authoritative tile ({},{}){}",
		              static_cast<int>(reason), x, y, occupancy_loss ? ", re-pathing" : "");
#ifdef DEF_CLAUDE_TESTING
		// the same event type as a predicted step, flagged so an agent can tell a snap from a walk
		journal_record(journal_channel::state_player, "player_moved", [&](journal_fields& fields)
		{
			fields.add("from_x", rejected_from_x)
				.add("from_y", rejected_from_y)
				.add("to_x", x)
				.add("to_y", y)
				.add("direction", static_cast<int>(direction))
				.add("running", false)
				.add("predicted", false)
				.add("reason", "move_reject")
				.add("reject_reason", static_cast<int>(reason))
				.add("repathed", occupancy_loss && m_has_move_goal)
				.add("glided", glide);
		});
#endif
	}

#ifdef DEF_CLAUDE_TESTING
	void in_game_screen::draw_path_debug(renderer& target)
	{
		// the remaining planned steps (light green); the tile the player is sliding into shows darker below
		for (std::size_t i = m_path_index; i < m_path.size(); ++i)
		{
			const int sx = m_camera.origin_x() + m_path[i].x * tile_pixels;
			const int sy = m_camera.origin_y() + m_path[i].y * tile_pixels;
			target.fill_rect(rect{sx, sy, tile_pixels, tile_pixels}, path_planned_color);
		}
		// the tile currently being entered = the player's authoritative (destination) tile while moving
		if (m_player.is_moving())
		{
			const int sx = m_camera.origin_x() + m_player.tile_x() * tile_pixels;
			const int sy = m_camera.origin_y() + m_player.tile_y() * tile_pixels;
			target.fill_rect(rect{sx, sy, tile_pixels, tile_pixels}, path_entering_color);
		}
	}

	void in_game_screen::draw_tile_grid(renderer& target)
	{
		constexpr color grid_color{255, 255, 255, 64};         // faint white lattice on tile seams
		constexpr color player_tile_color{255, 80, 80, 170};   // the exact tile the player stands on

		const int player_x = m_player.tile_x();
		const int player_y = m_player.tile_y();
		// share the camera's transform so the lattice scrolls with the ground during the slide
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();

		// a 1px line on every tile boundary (boundaries sit at origin + k*tiles, normalized into view).
		// Span the full world-view size (which grows with the camera zoom), not the fixed 640x480 base, so
		// the lattice covers the whole zoomed-out view.
		const int view_w = m_camera.view_width();
		const int view_h = m_camera.view_height();
		for (int x = ((origin_x % tile_pixels) + tile_pixels) % tile_pixels; x < view_w; x += tile_pixels)
		{
			target.fill_rect(rect{x, 0, 1, view_h}, grid_color);
		}
		for (int y = ((origin_y % tile_pixels) + tile_pixels) % tile_pixels; y < view_h; y += tile_pixels)
		{
			target.fill_rect(rect{0, y, view_w, 1}, grid_color);
		}

		// outline the player's own tile so character-on-tile alignment is unambiguous
		const int tile_left = origin_x + player_x * tile_pixels;
		const int tile_top = origin_y + player_y * tile_pixels;
		target.fill_rect(rect{tile_left, tile_top, tile_pixels, 1}, player_tile_color);
		target.fill_rect(rect{tile_left, tile_top + tile_pixels - 1, tile_pixels, 1}, player_tile_color);
		target.fill_rect(rect{tile_left, tile_top, 1, tile_pixels}, player_tile_color);
		target.fill_rect(rect{tile_left + tile_pixels - 1, tile_top, 1, tile_pixels}, player_tile_color);
	}

	void in_game_screen::draw_tile_tints(renderer& target)
	{
		const int player_x = m_player.tile_x();
		const int player_y = m_player.tile_y();
		const int origin_x = m_camera.origin_x();
		const int origin_y = m_camera.origin_y();
		const int radius_squared = m_render_radius_tiles * m_render_radius_tiles;

		// gameobject tiles this frame (a tile is "object" if any streamed object stands on it)
		std::unordered_set<std::uint32_t> object_tiles;
		object_tiles.reserve(m_map_objects.size());
		for (const auto& entry : m_map_objects)
		{
			object_tiles.insert(pack_tile(entry.second.tile_x, entry.second.tile_y));
		}

		// one fill per tile over the same radial bounds + circular clip the ground uses; precedence per tile:
		// teleport (blue) > gameobject (green) > non-walkable (red). Out-of-bounds tiles are skipped (else the
		// non-walkable rule would paint the black void past the map edge).
		for (int tile_y = player_y - m_render_radius_tiles; tile_y <= player_y + m_render_radius_tiles; ++tile_y)
		{
			for (int tile_x = player_x - m_render_radius_tiles; tile_x <= player_x + m_render_radius_tiles; ++tile_x)
			{
				const int offset_x = tile_x - player_x;
				const int offset_y = tile_y - player_y;
				if (offset_x * offset_x + offset_y * offset_y > radius_squared) continue;
				if (!m_map.in_bounds(tile_x, tile_y)) continue;

				const std::uint32_t key = pack_tile(tile_x, tile_y);
				std::optional<color> tint;
				if (m_teleport_tiles.contains(key)) tint = tint_teleport_color;
				else if (object_tiles.contains(key)) tint = tint_object_color;
				else if (!m_map.is_passable(tile_x, tile_y)) tint = tint_blocked_color;
				if (!tint.has_value()) continue;

				target.fill_rect(rect{origin_x + tile_x * tile_pixels, origin_y + tile_y * tile_pixels,
				                      tile_pixels, tile_pixels},
				                 *tint);
			}
		}

		// creature spawn regions (server-streamed): tint each home anchor tile and outline its spawn rectangle
		// so spawn placement + roam area can be checked against the terrain. Drawn last so they sit on top.
		for (const spawn_region& spawn : m_creature_spawns)
		{
			target.fill_rect(rect{origin_x + spawn.anchor_x * tile_pixels, origin_y + spawn.anchor_y * tile_pixels,
			                      tile_pixels, tile_pixels},
			                 tint_spawn_anchor_color);

			const int left = origin_x + spawn.rect_x * tile_pixels;
			const int top = origin_y + spawn.rect_y * tile_pixels;
			const int width = spawn.rect_w * tile_pixels;
			const int height = spawn.rect_h * tile_pixels;
			target.fill_rect(rect{left, top, width, 1}, spawn_outline_color);
			target.fill_rect(rect{left, top + height - 1, width, 1}, spawn_outline_color);
			target.fill_rect(rect{left, top, 1, height}, spawn_outline_color);
			target.fill_rect(rect{left + width - 1, top, 1, height}, spawn_outline_color);
		}
	}

	std::size_t in_game_screen::draw_map_overview(renderer& target)
	{
		const int map_pixels_w = m_map.width * tile_pixels;
		const int map_pixels_h = m_map.height * tile_pixels;
		if (map_pixels_w <= 0 || map_pixels_h <= 0)
		{
			return 0;
		}

		// scale the whole map to fit the view (the whole WINDOW), centered
		const int overview_w = target.ui_width();
		const float scale = std::min(static_cast<float>(overview_w) / static_cast<float>(map_pixels_w),
		                             static_cast<float>(view_height) / static_cast<float>(map_pixels_h));
		// with the render scale applied, a logical coord L lands at device L*scale; choose a logical
		// origin so the scaled map is centered in the view
		const float origin_x = (static_cast<float>(overview_w) - map_pixels_w * scale) / 2.0f / scale;
		const float origin_y = (static_cast<float>(view_height) - map_pixels_h * scale) / 2.0f / scale;
		const int base_x = static_cast<int>(origin_x);
		const int base_y = static_cast<int>(origin_y);

		target.set_render_scale(scale, scale);
		std::size_t drawn = 0;
		for (int tile_y = 0; tile_y < m_map.height; ++tile_y)
		{
			for (int tile_x = 0; tile_x < m_map.width; ++tile_x)
			{
				const std::uint16_t id = m_map.tile_id[m_map.index(tile_x, tile_y)];
				if (id == hb::shared::game::tile_registry::none)
				{
					continue;
				}
				m_tiles.draw(target, id, base_x + tile_x * tile_pixels, base_y + tile_y * tile_pixels);
				++drawn;
			}
		}
		target.set_render_scale(1.0f, 1.0f);

		// a marker at the player's place on the overview (drawn at native scale)
		constexpr color marker_color{255, 80, 80, 255};
		const int marker_x =
			static_cast<int>((origin_x + (static_cast<float>(m_player.tile_x()) + 0.5f) * tile_pixels) * scale);
		const int marker_y =
			static_cast<int>((origin_y + (static_cast<float>(m_player.tile_y()) + 0.5f) * tile_pixels) * scale);
		target.fill_rect(rect{marker_x - 2, marker_y - 2, 5, 5}, marker_color);

		// the sun: the world light's ground position on the same overview scale. A far lamp usually sits
		// OUTSIDE the map, so clamp the marker to the overview's edge and let its off-edge side flatten -
		// the flattened side points at the true position.
		constexpr color sun_color{255, 216, 64, 255};
		constexpr color sun_core_color{255, 250, 210, 255};
		constexpr int sun_half = 4;
		const int sun_true_x = static_cast<int>((origin_x + m_light.world_x_pixels()) * scale);
		const int sun_true_y = static_cast<int>((origin_y + m_light.world_y_pixels()) * scale);
		const int overview_left = static_cast<int>(origin_x * scale);
		const int overview_top = static_cast<int>(origin_y * scale);
		const int overview_right = static_cast<int>((origin_x + map_pixels_w) * scale);
		const int overview_bottom = static_cast<int>((origin_y + map_pixels_h) * scale);
		const int sun_x = std::clamp(sun_true_x, overview_left, overview_right - 1);
		const int sun_y = std::clamp(sun_true_y, overview_top, overview_bottom - 1);
		target.fill_rect(rect{sun_x - sun_half, sun_y - sun_half, sun_half * 2 + 1, sun_half * 2 + 1}, sun_color);
		target.fill_rect(rect{sun_x - 1, sun_y - 1, 3, 3}, sun_core_color);
		return drawn;
	}

	void in_game_screen::draw_perf_overlay(renderer& target)
	{
		font& body = m_context.font_regular;
		const double draw_ms = m_smoothed_render_seconds * 1000.0;
		constexpr color text_color{120, 255, 140, 255};
		constexpr color shadow_color{6, 12, 6, 255};
		// FPS is now the user-facing counter (draw_fps_counter, Game settings) at (8,8); the debug overlay
		// keeps the dev-only diagnostics below it (draw cost, tiles, output/view).
		body.draw_text_shadowed(target, std::format("draw {:.2f} ms", draw_ms), readout_x, perf_readout_y,
		                        text_color, shadow_color);
		// WHAT THE FRAME IS ACTUALLY CARRYING, without which an A/B on the lighting toggles cannot be
		// trusted: effects expire and get recast, so "fps went down when I turned the layer off" is
		// indistinguishable from "there was more on screen the second time" unless the load is on screen
		// beside the cost. Emitters is the number the light passes iterate; lit is how many of those declared
		// one, which is the expensive kind.
		//
		// `lit` is RECORDED WHERE THE WORK HAPPENS, not recomputed here. The first cut counted it by asking
		// each effect whether it emits - a string-keyed lookup per effect - so switching the overlay on to
		// measure a screen full of effects added hundreds of map lookups a frame to the thing being measured.
		// An instrument that costs what it is trying to weigh reports its own weight.
		//
		// `emitters` is the opposite case and used to be recorded the same way for no reason: the controller
		// is not cleared until the NEXT frame's begin_frame, so this frame's list is still there to be counted
		// when the overlay draws. Asking it costs one member read and cannot go stale; the cached copy could,
		// silently, if anything ever pushed an emitter after the snapshot was taken.
		body.draw_text_shadowed(
			target,
			std::format("tiles {}  fx {}+{}  lit {}  emitters {}", m_last_tiles_drawn,
		                m_effects.world_sprite_count(), m_spells.world_sprite_count(), m_last_lit_effects,
		                m_lights.count()),
			readout_x, perf_readout_y + readout_line_height, text_color, shadow_color);
		// window output + the zoomed logical view + tile span, condensed onto one line below the counters
		int out_w = 0;
		int out_h = 0;
		target.get_output_size(out_w, out_h);
		const int view_w = m_camera.view_width();
		const int view_h = m_camera.view_height();
		const int tiles_w = (view_w + tile_pixels - 1) / tile_pixels;
		const int tiles_h = (view_h + tile_pixels - 1) / tile_pixels;
		body.draw_text_shadowed(target,
		                        std::format("{}x{} @{:.2f}x  view {}x{} ({}x{}t)", out_w, out_h, m_camera_zoom,
		                                    view_w, view_h, tiles_w, tiles_h),
		                        readout_x, perf_readout_y + readout_line_height * 2, text_color, shadow_color);
	}

	void in_game_screen::draw_light_overlay_world(renderer& target)
	{
		constexpr color bearing_color{255, 216, 64, 210};      // dotted ray: player toward the lamp
		constexpr color shadow_ray_color{110, 90, 255, 230};   // solid ray: the player's shadow direction
		constexpr int ray_dot = 2;                             // dot size (and the dotted ray's on/off unit)
		constexpr int bearing_reach = 480;                     // how far the bearing ray extends, in view px
		constexpr int shadow_reference_height = 56;            // a body-height pole, so the ray length IS the cast
		constexpr int sun_half = 5;

		const double player_wx = m_player.tile_x() * tile_pixels + tile_pixels / 2.0;
		const double player_wy = m_player.tile_y() * tile_pixels + tile_pixels / 2.0;
		const double light_wx = m_light.world_x_pixels();
		const double light_wy = m_light.world_y_pixels();
		const int px = m_camera.to_screen_x(player_wx);
		const int py = m_camera.to_screen_y(player_wy);

		const double toward_x = light_wx - player_wx;
		const double toward_y = light_wy - player_wy;
		const double distance = std::hypot(toward_x, toward_y);
		if (distance > 0.0)
		{
			// dotted bearing ray (every other dot) toward the lamp, clipped to its true distance
			const double unit_x = toward_x / distance;
			const double unit_y = toward_y / distance;
			const int reach = static_cast<int>(std::min<double>(distance, bearing_reach));
			for (int step = 0; step < reach; step += ray_dot * 2)
			{
				target.fill_rect(rect{px + static_cast<int>(std::lround(unit_x * step)),
				                      py + static_cast<int>(std::lround(unit_y * step)), ray_dot, ray_dot},
				                 bearing_color);
			}
		}

		// the player's own shadow ray: the live projection applied to a body-height pole, so the solid ray
		// lands exactly where the player's shadow tip lands (direction, stretch, and the dusk fade all
		// show) - the combined projection, which is the celestial light alone until local emitters return
		const shadow_projection projection = combined_projection_at(player_wx, player_wy);
		const double tip_dx = static_cast<double>(projection.x_per_height) * shadow_reference_height;
		const double tip_dy = static_cast<double>(projection.y_per_height) * shadow_reference_height;
		const double tip_distance = std::hypot(tip_dx, tip_dy);
		const int tip_steps = static_cast<int>(tip_distance / ray_dot);
		for (int step = 0; step <= tip_steps; ++step)
		{
			const double along = tip_steps > 0 ? static_cast<double>(step) / tip_steps : 0.0;
			target.fill_rect(rect{px + static_cast<int>(std::lround(tip_dx * along)),
			                      py + static_cast<int>(std::lround(tip_dy * along)), ray_dot, ray_dot},
			                 color{shadow_ray_color.r, shadow_ray_color.g, shadow_ray_color.b,
			                       static_cast<std::uint8_t>(shadow_ray_color.a * projection.strength)});
		}

		// the lamp's ground marker, when its ground position is actually inside the view
		const int sun_x = m_camera.to_screen_x(light_wx);
		const int sun_y = m_camera.to_screen_y(light_wy);
		if (sun_x >= -sun_half && sun_x < m_camera.view_width() + sun_half && sun_y >= -sun_half &&
		    sun_y < m_camera.view_height() + sun_half)
		{
			target.fill_rect(rect{sun_x - sun_half, sun_y - 1, sun_half * 2 + 1, 3}, bearing_color);
			target.fill_rect(rect{sun_x - 1, sun_y - sun_half, 3, sun_half * 2 + 1}, bearing_color);
		}
	}

	void in_game_screen::draw_light_overlay_readout(renderer& target)
	{
		font& body = m_context.font_regular;
		constexpr color text_color{255, 220, 120, 255};
		constexpr color shadow_color{24, 16, 4, 255};
		constexpr double degrees_per_radian = 57.29577951308232;

		const double player_wx = m_player.tile_x() * tile_pixels + tile_pixels / 2.0;
		const double player_wy = m_player.tile_y() * tile_pixels + tile_pixels / 2.0;
		const double toward_x = m_light.world_x_pixels() - player_wx;
		const double toward_y = m_light.world_y_pixels() - player_wy;
		// screen-compass bearing toward the lamp: 0 = up/north, clockwise positive
		const double bearing =
			std::fmod(std::atan2(toward_x, -toward_y) * degrees_per_radian + 360.0, 360.0);
		const double wobble_pct =
			m_light.base_altitude_pixels() > 0.0
				? (m_light.effective_altitude_pixels() / m_light.base_altitude_pixels() - 1.0) * 100.0
				: 0.0;
		const shadow_projection projection = combined_projection_at(player_wx, player_wy);
		const double stretch = std::hypot(projection.x_per_height, projection.y_per_height);

		// the cycle phase, named from the model's own time (noon = 0.5) and the day strength (0 = faded
		// night). It reads the LIGHT MODEL, not the relayed server clock: indoor maps stand pinned at noon
		// and always-night maps at midnight while that clock keeps turning, so the clock would describe an
		// hour this scene is not lit at. (It formerly read a settings field that nothing had written since
		// the server took the sky over, so it reported a fixed 0.50 / "midday" at every real hour.)
		constexpr double morning_until = 0.4;
		constexpr double midday_until = 0.6;
		const double time = m_light.time_of_day();
		const double day_strength = m_light.time_strength();
		const char* phase = "midday";
		if (day_strength <= 0.0) phase = "night";
		else if (day_strength < 1.0) phase = time < 0.5 ? "dawn" : "dusk";
		else if (time < morning_until) phase = "morning";
		else if (time > midday_until) phase = "evening";
		body.draw_text_shadowed(target,
		                        std::format("time {:.2f} ({})  sun map ({:.2f}, {:.2f})  height {:.2f} ({:+.1f}% wobble)",
		                                    time, phase, m_light.normalized_x(), m_light.normalized_y(),
		                                    m_light.normalized_altitude(), wobble_pct),
		                        readout_x, light_readout_y, text_color, shadow_color);
		// the sun's elevation ABOVE THE HORIZON as seen from the player - the intuitive "how high is the
		// sun" number (90 = overhead, 0 = on the horizon); shadow stretch is exactly cot(elevation)
		const double elevation =
			std::atan2(m_light.effective_altitude_pixels(), std::hypot(toward_x, toward_y)) * degrees_per_radian;
		body.draw_text_shadowed(
			target,
			std::format("elev {:.0f} deg  bearing {:.0f} deg  dist {:.0f}t  shadow x{:.2f}  strength {:.0f}%",
		                elevation, bearing, std::hypot(toward_x, toward_y) / tile_pixels, stretch,
		                projection.strength * 100.0f),
			readout_x, light_readout_y + readout_line_height, text_color, shadow_color);

		// THE CELESTIAL FIELD, BOTH MODELS, ON ONE FRAME. The light layer now starts black and the sun and
		// the moon fill it; "field" is their sum, which is exactly the single colour the layer used to be
		// CLEARED to, and "legacy" is that old colour computed right here from the same hour and the same
		// sky. Printing both is the acceptance instrument for the inversion, and it has to be BOTH: a
		// read-out of the new model alone cannot move when the legacy toggle is flipped, so it would be
		// blind to the very thing it exists to measure. Flipping and comparing two captures cannot stand in
		// for it either - the server clock, the flame flicker and the cloud drift all move between frames,
		// by more than the error under test - whereas these two numbers are computed from one instant.
		// EXPECT delta 0 at noon and at midnight for every weather state (provably identical there) and at
		// most 1 through dawn and dusk, where the new path rounds twice and the old rounded once. A delta
		// of 2 or more is a mapping bug, not an improvement.
		// It prints in the map-overview view too, where no light layer is built at all - the numbers are
		// pure model state, so they stay truthful, but they describe a buffer that frame never had.
		const double sky_keep = 1.0 - m_weather.ambient_gloom();
		const color sun_fill = m_light.sun_fill_color(sky_keep);
		const color moon_fill = m_light.moon_fill_color(sky_keep);
		const color legacy = m_light.legacy_ambient_color(sky_keep);
		const int field_r = sun_fill.r + moon_fill.r;
		const int field_g = sun_fill.g + moon_fill.g;
		const int field_b = sun_fill.b + moon_fill.b;
		const int delta = std::max({std::abs(field_r - legacy.r), std::abs(field_g - legacy.g),
		                            std::abs(field_b - legacy.b)});
		body.draw_text_shadowed(target,
		                        std::format("sun {},{},{}  moon {},{},{}  sky keep {:.2f}",
		                                    static_cast<int>(sun_fill.r), static_cast<int>(sun_fill.g),
		                                    static_cast<int>(sun_fill.b), static_cast<int>(moon_fill.r),
		                                    static_cast<int>(moon_fill.g), static_cast<int>(moon_fill.b),
		                                    sky_keep),
		                        readout_x, light_readout_y + readout_line_height * 2, text_color, shadow_color);
		// THE LIGHT ACTUALLY REACHING THE PLAYER, which is a different question from the one the line below
		// answers and was being confused with it. That line reports the CELESTIAL sum - sun plus moon - as an
		// A/B against the pre-inversion ambient; it knows nothing about lamps. This one samples the light
		// field at the player's own feet, so it includes every emitter that reaches them. When a character
		// standing in a lamp pool looks brighter than the night should allow, this is the number that says
		// whether that is the lamp working or a bug.
		const world_point lit_at = entity_render_center(m_player, 0.0, tile_pixels);
		const color at_player = m_light_field.empty() ? color{0, 0, 0, 255}
		                                              : m_light_field.sample(lit_at.x, lit_at.y);
		body.draw_text_shadowed(
			target,
			std::format("light at player {},{},{}  (sky alone {},{},{})", static_cast<int>(at_player.r),
			            static_cast<int>(at_player.g), static_cast<int>(at_player.b), field_r, field_g, field_b),
			readout_x, light_readout_y + readout_line_height * 4, text_color, shadow_color);
		body.draw_text_shadowed(target,
		                        std::format("sky {},{},{}  legacy {},{},{}  delta {}  drawn: {}", field_r,
		                                    field_g, field_b, static_cast<int>(legacy.r),
		                                    static_cast<int>(legacy.g), static_cast<int>(legacy.b), delta,
		                                    m_context.game.debug_legacy_ambient ? "legacy" : "field"),
		                        readout_x, light_readout_y + readout_line_height * 3, text_color, shadow_color);
	}

	void in_game_screen::draw_object_id_labels(renderer& target)
	{
		constexpr int ui_view_height = 480; // the UI view is always 480 tall (renderer: ui_width() x 480)

		const float zoom = m_camera_zoom;
		const float overlay_scale = this->overlay_scale();
		font& label_font = m_context.font_label;
		const int line_height = label_font.get_line_height();
		// world px -> the crisp UI layer, the same mapping the nameplates use
		const auto to_ui_x = [&](double world_x)
		{
			return static_cast<float>(m_camera.to_screen_x(world_x)) / zoom * overlay_scale;
		};
		const auto to_ui_y = [&](double world_y)
		{
			return static_cast<float>(m_camera.to_screen_y(world_y)) / zoom;
		};
		// a dark plate under a bright value, clipped away when fully off-view
		const auto draw_plated_text = [&](std::string_view text, float x, float y)
		{
			const int text_width = label_font.measure_text(text);
			const rect plate{static_cast<int>(std::lround(x)) - object_id_label_padding,
			                 static_cast<int>(std::lround(y)) - object_id_label_padding,
			                 text_width + object_id_label_padding * 2,
			                 line_height + object_id_label_padding * 2};
			if (plate.x + plate.width < 0 || plate.y + plate.height < 0 || plate.x > target.ui_width()
			    || plate.y > ui_view_height)
			{
				return;
			}
			target.fill_rect(plate, object_id_plate_color);
			label_font.draw_text_scaled(target, text, x, y, 1.0f, object_id_text_color);
		};

		// each streamed object's display id, hugging the bottom-right corner of its art bounds
		for (const auto& [object_id, object] : m_map_objects)
		{
			const game::object_sheet_cell cell = game::object_sheet_cell_of(object.display_id);
			const hb::shared::sprite_sheet::sprite_frame frame =
				m_context.object_sprites[cell.sprite].get_frame(cell.frame);
			const double art_left = object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x;
			const double art_top = object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y;
			const std::string text = std::to_string(object.display_id);
			const float x = to_ui_x(art_left + frame.width)
			    - static_cast<float>(label_font.measure_text(text) + object_id_label_padding);
			const float y =
				to_ui_y(art_top + frame.height) - static_cast<float>(line_height + object_id_label_padding);
			draw_plated_text(text, x, y);
		}

		// the middle-click target: outline its art bounds, then probe the cursor's ART-LOCAL pixel
		// position (pixels from the drawn frame's top-left - the convention any art-mounted authoring
		// uses), shown only while the cursor is actually inside the bounds
		if (m_debug_target_object == 0)
		{
			return;
		}
		const auto found = m_map_objects.find(m_debug_target_object);
		if (found == m_map_objects.end())
		{
			m_debug_target_object = 0; // the target streamed out of the interest area
			return;
		}
		const auto& object = found->second;
		const game::object_sheet_cell cell = game::object_sheet_cell_of(object.display_id);
		const hb::shared::sprite_sheet::sprite_frame frame =
			m_context.object_sprites[cell.sprite].get_frame(cell.frame);
		const double art_left = object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x;
		const double art_top = object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y;
		const int left = static_cast<int>(std::lround(to_ui_x(art_left)));
		const int top = static_cast<int>(std::lround(to_ui_y(art_top)));
		const int right = static_cast<int>(std::lround(to_ui_x(art_left + frame.width)));
		const int bottom = static_cast<int>(std::lround(to_ui_y(art_top + frame.height)));
		target.fill_rect(rect{left, top, right - left, 1}, object_target_outline_color);
		target.fill_rect(rect{left, bottom - 1, right - left, 1}, object_target_outline_color);
		target.fill_rect(rect{left, top, 1, bottom - top}, object_target_outline_color);
		target.fill_rect(rect{right - 1, top, 1, bottom - top}, object_target_outline_color);

		// the cursor -> world mapping the click-to-move picker uses, then into the frame's own pixels
		int world_ui_x = m_context.mouse_x;
		int world_ui_y = m_context.mouse_y;
		m_context.target.map_ui_to_world(world_ui_x, world_ui_y, world_ui_x, world_ui_y);
		double world_x = m_camera.to_world_x(static_cast<int>(std::lround(world_ui_x * zoom)));
		double world_y = m_camera.to_world_y(static_cast<int>(std::lround(world_ui_y * zoom)));
		const float probe_anchor_x = static_cast<float>(m_context.mouse_x);
		const float probe_anchor_y = static_cast<float>(m_context.mouse_y);
		const int art_x = static_cast<int>(std::floor(world_x - art_left));
		const int art_y = static_cast<int>(std::floor(world_y - art_top));
		if (art_x < 0 || art_x >= frame.width || art_y < 0 || art_y >= frame.height)
		{
			return; // the readout only exists while the cursor is inside the object
		}
		// clear the cursor sprite's own footprint (it draws over everything in a final overlay pass, so
		// a label at the tip would hide behind it): drop below its scaled bottom edge
		const auto cursor_piece =
			m_context.ui_widgets[ui_widgets::cursor].get_frame(static_cast<std::size_t>(cursor_frame()));
		const float cursor_clearance = static_cast<float>(cursor_piece.logical_height())
		    * effective_cursor_scale(m_context.graphics.cursor_scale)
		    + static_cast<float>(object_probe_gap_y);
		draw_plated_text(std::format("{}, {}", art_x, art_y),
		                 probe_anchor_x + static_cast<float>(object_probe_gap_x),
		                 probe_anchor_y + cursor_clearance);
	}

	std::uint32_t in_game_screen::object_at_cursor(int ui_x, int ui_y) const
	{
		// the same UI -> world mapping the click-to-move picker uses
		m_context.target.map_ui_to_world(ui_x, ui_y, ui_x, ui_y);
		const double world_x = m_camera.to_world_x(static_cast<int>(std::lround(ui_x * m_camera_zoom)));
		const double world_y = m_camera.to_world_y(static_cast<int>(std::lround(ui_y * m_camera_zoom)));
		std::uint32_t best = 0;
		int best_tile_y = 0;
		int best_tile_x = 0;
		for (const auto& [object_id, object] : m_map_objects)
		{
			const game::object_sheet_cell cell = game::object_sheet_cell_of(object.display_id);
			const hb::shared::sprite_sheet::sprite_frame frame =
				m_context.object_sprites[cell.sprite].get_frame(cell.frame);
			const double art_left = object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x;
			const double art_top = object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y;
			if (world_x < art_left || world_x >= art_left + frame.width || world_y < art_top
			    || world_y >= art_top + frame.height)
			{
				continue;
			}
			// the topmost hit = the one drawn LAST (greater tile y, then greater tile x)
			if (best == 0 || object.tile_y > best_tile_y
			    || (object.tile_y == best_tile_y && object.tile_x > best_tile_x))
			{
				best = object_id;
				best_tile_y = object.tile_y;
				best_tile_x = object.tile_x;
			}
		}
		return best;
	}
#endif

	void in_game_screen::update_fps_counter(double frame_seconds)
	{
		if (frame_seconds <= 0.0)
		{
			return;
		}
		constexpr std::size_t fps_window_cap = 2048; // ~14s at 144 fps
		constexpr double fps_refresh_seconds = 1.0;
		m_fps_window.push_back(frame_seconds);
		while (m_fps_window.size() > fps_window_cap)
		{
			m_fps_window.pop_front();
		}
		m_fps_accum_seconds += frame_seconds;
		++m_fps_accum_frames;
		if (m_fps_accum_seconds < fps_refresh_seconds)
		{
			return;
		}
		m_fps_current = static_cast<double>(m_fps_accum_frames) / m_fps_accum_seconds;
		double total = 0.0;
		for (const double seconds : m_fps_window)
		{
			total += seconds;
		}
		m_fps_average = total > 0.0 ? static_cast<double>(m_fps_window.size()) / total : 0.0;
		// 1% low = the mean framerate over the slowest 1% of recent frames
		std::vector<double> sorted(m_fps_window.begin(), m_fps_window.end());
		std::sort(sorted.begin(), sorted.end());
		const std::size_t worst = std::max<std::size_t>(1, sorted.size() / 100);
		double low_total = 0.0;
		for (std::size_t i = sorted.size() - worst; i < sorted.size(); ++i)
		{
			low_total += sorted[i];
		}
		m_fps_low = low_total > 0.0 ? static_cast<double>(worst) / low_total : 0.0;
		m_fps_accum_seconds = 0.0;
		m_fps_accum_frames = 0;
	}

	void in_game_screen::draw_fps_counter(renderer& target)
	{
		const fps_display mode = m_context.game.fps;
		if (mode == fps_display::none)
		{
			return;
		}
		constexpr color fps_color{120, 255, 140, 255};
		constexpr color fps_shadow{6, 12, 6, 255};
		std::string line;
		const auto append = [&line](const std::string& part) {
			if (!line.empty())
			{
				line += "  ";
			}
			line += part;
		};
		if (fps_shows_current(mode))
		{
			append(std::format("fps {:.0f}", m_fps_current));
		}
		if (fps_shows_average(mode))
		{
			append(std::format("avg {:.0f}", m_fps_average));
		}
		if (fps_shows_one_percent(mode))
		{
			append(std::format("1% {:.0f}", m_fps_low));
		}
		if (!line.empty())
		{
			m_context.font_regular.draw_text_shadowed(target, line, 8, 8, fps_color, fps_shadow);
		}
	}

	in_game_screen::hud_transform in_game_screen::hud_bg_transform() const
	{
		// The HUD's single hud_width x hud_height background frame mapped to its on-screen rect, scaled about
		// the window's bottom-centre by the action-bar scale. Everything else on the HUD anchors INSIDE this
		// rect (see hud_scale_rect) so it tracks the background's baked grooves instead of drifting off them.
		const float s = effective_action_bar_scale(m_context.graphics.action_bar_scale);
		const float cx = view_width / 2.0f;                                          // the bar is authored around the 640 centre...
		const float win_cx = static_cast<float>(m_context.target.ui_width()) / 2.0f; // ...and re-centred on the
		const float cy = static_cast<float>(view_height);                           // window's bottom-centre
		const float bg_left = win_cx + (static_cast<float>(hud_x) - cx) * s;
		const float bg_top = cy + (static_cast<float>(hud_y) - cy) * s;
		// round the far edges too, then take the REAL scale as (rounded dest size / authored size): the
		// background bitmap is drawn at exactly this size, so children sized by this same scale line up with
		// its grooves. Using the ideal `s` instead drifts them a pixel apart at reduced scale.
		const int bg_x0 = static_cast<int>(std::lround(bg_left));
		const int bg_y0 = static_cast<int>(std::lround(bg_top));
		const int bg_x1 = static_cast<int>(std::lround(bg_left + static_cast<float>(hud_width) * s));
		const int bg_y1 = static_cast<int>(std::lround(bg_top + static_cast<float>(hud_height) * s));
		hud_transform t;
		t.origin_x = bg_x0;
		t.origin_y = bg_y0;
		t.scale_x = static_cast<float>(bg_x1 - bg_x0) / static_cast<float>(hud_width);
		t.scale_y = static_cast<float>(bg_y1 - bg_y0) / static_cast<float>(hud_height);
		return t;
	}

	rect in_game_screen::hud_scale_rect(const hud_transform& t, const rect& r) const
	{
		// Map a HUD-local rect INSIDE the background's on-screen rect, by the background's real scale. Snap by
		// EDGE, not by size: round each edge's absolute position and take the size as the difference, so rects
		// that share an authored edge still share a screen edge (a vertical fill's clip keeps a common bottom
		// edge with its bar; adjacent pieces do not seam) - and, because the scale matches the background, a
		// fill lands squarely in its baked groove at any action-bar scale.
		const float left = t.origin_x + (static_cast<float>(r.x) - static_cast<float>(hud_x)) * t.scale_x;
		const float top = t.origin_y + (static_cast<float>(r.y) - static_cast<float>(hud_y)) * t.scale_y;
		const int x0 = static_cast<int>(std::lround(left));
		const int y0 = static_cast<int>(std::lround(top));
		const int x1 = static_cast<int>(std::lround(left + static_cast<float>(r.width) * t.scale_x));
		const int y1 = static_cast<int>(std::lround(top + static_cast<float>(r.height) * t.scale_y));
		return rect{x0, y0, std::max(1, x1 - x0), std::max(1, y1 - y0)};
	}

	rect in_game_screen::hud_scale_rect(const rect& r) const
	{
		// one-off callers: recompute the frame-constant transform, then map through the overload
		return hud_scale_rect(hud_bg_transform(), r);
	}

	void in_game_screen::draw_hud_number(renderer& target, const hud_transform& t, const rect& anchor,
	                                     hud_number_align align, std::string_view text, float px,
	                                     const color& tint, bool additive) const
	{
		const float base_height = m_context.font_regular.get_pixel_height();
		// size the glyphs so their pixel height is `px` HUD-local px (guard a zero-height font)
		const float glyph_scale = base_height > 0.0f ? px / base_height : 1.0f;
		const float hud_scale = effective_action_bar_scale(m_context.graphics.action_bar_scale);
		// A glyph atlas is NEAREST-sampled, so text is only crisp where the BAKE density equals the DRAW density.
		// These numbers are post-scaled twice over (the glyph fit to `px`, then the action-bar scale), so their
		// true draw density is neither's alone - and the HUD is drawn OUTSIDE any UI-scale scope, so those two
		// factors are the whole chain and effective_ui_scale must NOT appear in it. Take the atlas at that density
		// instead of resampling the screen-pinned face. The logical height stays the pinned face's own, so
		// font_cache reports metrics in the same LOGICAL units and every measurement below is unchanged.
		//
		// The atlas is asked for at a SNAPPED bar scale while the draw below stays exact - see
		// hud_number_atlas_scale_quantum for why (an exact per-step request thrashed the cache mid-drag).
		const float draw_scale = glyph_scale * hud_scale;
		const float snapped_bar_scale =
			hud_number_atlas_scale_quantum
			* std::round(m_context.graphics.action_bar_scale / hud_number_atlas_scale_quantum);
		const float atlas_scale = glyph_scale * effective_action_bar_scale(snapped_bar_scale);
		font& num_font = m_context.fonts.at(font_face::body, base_height, atlas_scale);
		const int text_w = static_cast<int>(std::lround(num_font.measure_text(text) * glyph_scale));
		const int text_h = static_cast<int>(std::lround(num_font.get_line_height() * glyph_scale));
		// place the text box inside the anchor per the alignment (each branch mirrors its call site's rounding)
		int local_x = anchor.x + (anchor.width - text_w) / 2;
		int local_y = anchor.y + (anchor.height - text_h) / 2;
		switch (align)
		{
		case hud_number_align::right:
			local_x = anchor.x + anchor.width - text_w; // hug the right end (vertical stays span-centred)
			break;
		case hud_number_align::badge_centred:
			local_x = anchor.x + anchor.width / 2 - text_w / 2; // centre on the mid-point (rounds independently)
			local_y = anchor.y + anchor.height / 2 - text_h / 2;
			break;
		case hud_number_align::centred:
		default:
			break; // the span-centre computed above
		}
		const rect on = hud_scale_rect(t, rect{local_x, local_y, text_w, text_h});
		if (additive)
		{
			// a soft additive glow over the bar / medallion
			num_font.draw_text_scaled_additive(target, text, static_cast<float>(on.x), static_cast<float>(on.y),
			                                   draw_scale, tint);
			return;
		}
		// a flat label with a 1px drop shadow (only the map-name band takes this path)
		num_font.draw_text_scaled(target, text, static_cast<float>(on.x) + hud_number_shadow_offset,
		                          static_cast<float>(on.y) + hud_number_shadow_offset, draw_scale,
		                          hud_number_shadow_color);
		num_font.draw_text_scaled(target, text, static_cast<float>(on.x), static_cast<float>(on.y), draw_scale,
		                          tint);
	}

	void in_game_screen::hud_local_point(int screen_x, int screen_y, int& local_x, int& local_y) const
	{
		// inverse of hud_scale_rect: screen point back into unscaled HUD-local space for hit-testing.
		const hud_transform t = hud_bg_transform();
		local_x = static_cast<int>(
			std::lround(static_cast<float>(hud_x) + (static_cast<float>(screen_x) - t.origin_x) / t.scale_x));
		local_y = static_cast<int>(
			std::lround(static_cast<float>(hud_y) + (static_cast<float>(screen_y) - t.origin_y) / t.scale_y));
	}

	void in_game_screen::leave_to_menu()
	{
		m_connection.close();
		m_context.manager.set_screen<main_menu_screen>();
	}

	void in_game_screen::switch_character()
	{
		// drop the world link and return to character selection (still signed in - the account's character list is
		// held in the session). A player who does this while dead auto-revives at their next login (no death state
		// is persisted server-side).
		m_connection.close();
		m_context.manager.set_screen<character_select_screen>();
	}

	void in_game_screen::mark_local_player_dead()
	{
		if (m_player_dead)
		{
			return; // idempotent: the killing attack_event and an hp<=0 update can both report the same death
		}
		m_player_dead = true;
		// play the death animation (one-shot: it runs then holds its final frame) and drop every in-flight intent
		// so the body holds still - no queued path, no queued/held attack, no held pickup, no lingering flinch.
		m_player.start_action(game::entity_action::dying);
		m_path.clear();
		m_path_index = 0;
		m_has_move_goal = false;
		m_mouse_held = false;
		m_right_held = false;
		m_pickup_held = false;
		m_pending_attack_id = 0;
		m_pending_interact_id = 0; // a dying click-to-talk intent dies with us
		m_attack_target_id = 0;
		m_swing_busy_seconds = 0.0;
		m_player_flinch_seconds = 0.0;
		// ...including a cast: dying breaks off the wind-up and takes the rune circle with it (IS-0011). The
		// state is dropped inline rather than through end_local_wind_up(), which settles the caster to a STAND
		// pose - that would overwrite the dying animation started three lines above, so the pose is left
		// exactly as death set it.
		m_server_cast_seconds = 0.0;
		m_cast_lock_seconds = 0.0;
		end_charge_output();
		m_say.clear_cast(m_player.id()); // the announcement is wind-up chrome and goes with it
		disarm_spell();
		// the "You have died" window: its Revive button is the way back (or leaving the world, which auto-revives
		// at the next login).
		m_dialogs.open(dialog_id::revive);
		hb::log::info("local player died - awaiting revive");
	}

	void in_game_screen::mark_local_player_revived()
	{
		if (!m_player_dead)
		{
			return; // idempotent: a re-broadcast status and the warp path can both report the same revive
		}
		m_player_dead = false;
		// stand the body back up. The dying one-shot holds its last frame and player::can_start refuses to leave
		// it until it has finished - which it has, long before any resurrection can be cast on the corpse and
		// answered. start_rest() rather than a forced peace stand: the combat stance decides the pose.
		m_player.start_rest();
		// the "You have died" window goes, and so does a standing resurrection offer. The server clears its own
		// offer the moment the player stops being dead and says nothing about it (there is no "your offer is
		// gone" message and there should not be), so this close is the only thing that takes a Yes/No off the
		// screen of a player who is already back on their feet - the same pairing apply_warp makes.
		m_dialogs.close(dialog_id::revive);
		m_dialogs.close(dialog_id::resurrect_offer);
		hb::log::info("local player revived in place - dead state cleared by the server's status");
	}

	//=============================================================================
	// Combat / world audio
	//=============================================================================

	void in_game_screen::play_sound_at(const game::entity& subject, std::string_view sound_id)
	{
		if (sound_id.empty())
		{
			return; // an unbound event is silent, not an error - seams may land before their bindings
		}
		const double world_x = subject.tile_x() * tile_pixels + tile_pixels / 2.0;
		const double world_y = subject.tile_y() * tile_pixels + tile_pixels / 2.0;
		// tag the trigger with the entity that raised it: the mixer counts its per-sound voice cap per
		// emitter, so every character's footfalls get their own allowance instead of the whole world
		// sharing one (sound_manager::sound_source_id).
		m_context.audio.play(sound_id, world_x, world_y, subject.id());
	}

	void in_game_screen::play_creature_sound(const remote_entity& remote, sound_bindings::creature_sound action)
	{
		if (!remote.is_creature || remote.sim == nullptr)
		{
			return;
		}
		// creature_id -> internal_name is the join: monster_sounds.json is keyed on the world.db name, not
		// the template id, so a re-seeded database does not silently re-point every creature's voice.
		const hb::shared::net::creature_cache_row* row = m_context.content.creature_of(remote.creature_id);
		if (row == nullptr)
		{
			return;
		}
		play_sound_at(*remote.sim, sound_bindings::creature(row->internal_name, action));
	}

	sound_bindings::weapon_class in_game_screen::weapon_class_of(std::uint32_t object_id) const
	{
		// the worn list to read: our own equipped items, or the streamed overlay of a remote player
		const std::vector<panel_item>* worn = nullptr;
		if (object_id == m_player.id())
		{
			worn = &m_equipped_items;
		}
		else
		{
			const auto found = m_remote_entities.find(object_id);
			if (found == m_remote_entities.end())
			{
				return sound_bindings::weapon_class::none;
			}
			worn = &found->second.worn;
		}
		for (const panel_item& piece : *worn)
		{
			const bool is_weapon_slot =
				piece.equip_position == static_cast<int>(game::equip_position::right_hand) ||
				piece.equip_position == static_cast<int>(game::equip_position::two_hand);
			if (!is_weapon_slot)
			{
				continue;
			}
			// The model pak name is the interim key. A remote's worn entry carries no item_sub_type (it is
			// not on the wire), and our sub_type enum has no weapon values yet, so the model is the only
			// weapon identity available for anyone but ourselves - see sound_bindings.h.
			const item_catalog::item_display* display = item_catalog::get(piece.display_id);
			if (display != nullptr && !display->model.empty())
			{
				return sound_bindings::weapon_class_for_model(display->model);
			}
		}
		return sound_bindings::weapon_class::none; // unarmed: no swing, only the hand-attack impact
	}

	void in_game_screen::play_attack_sounds(const hb::shared::net::attack_event& event,
	                                        const game::entity* attacker, const game::entity* target,
	                                        const remote_entity* attacker_remote,
	                                        const remote_entity* target_remote)
	{
		// A CREATURE attacking plays its own voice; a player swings their weapon. Both fire whether or
		// not the blow lands - the swing happens either way.
		// (attack_type_critical / stance_peace are the file-scope wire constants near the top.)
		if (attacker != nullptr)
		{
			if (attacker_remote != nullptr && attacker_remote->is_creature)
			{
				play_creature_sound(*attacker_remote, sound_bindings::creature_sound::attack);
			}
			else if (event.stance != stance_peace)
			{
				// PEACE STANCE HAS NO SWING TO HEAR. The peace attack is a restrained bow, not a weapon
				// motion, so a wielded weapon must stay silent through it - the pose never swings the thing.
				// Gated on the STANCE the event carries, not on `hit`: a combat swing inside a no-damage zone
				// also reports hit 0, and that one is a real swing that should still be heard.
				play_sound_at(*attacker, sound_bindings::weapon_swing(weapon_class_of(event.attacker_id)));
				// a critical adds the attacker's exertion voice OVER the swing (the original layered it
				// the same way) rather than replacing it
				if (event.attack_type == attack_type_critical)
				{
					play_sound_at(*attacker, sound_bindings::character(
						sound_bindings::character_sound::critical, attacker->look().sex));
				}
			}
		}
		if (event.hit == 0 || target == nullptr)
		{
			return; // a miss has no impact and no pain
		}
		// BOTH sound, and in this order - the original runs the weapon impact first and then adds the
		// victim's own voice (MapData.cpp: the DEF_OBJECTDAMAGE branch computes iSoundIndex for players
		// AND for the `default:` creature case, then a nested switch layers the creature's grunt on top).
		// Treating them as either/or left a struck monster grunting with no impact at all.
		//
		// The impact reads the ATTACKER's weapon, never the victim's gear - 1999's rule for a blow. Its server
		// put the attacker's weapon on a blow's damage motion as sV2 (iCalculateAttackEffect: a player's weapon
		// appearance, or 1 for a creature) and its client resolved the hand, blade or arrow impact from that.
		// Only a SPELL's damage motion carried sV2 = 0 (Effect_Damage_Spot), which always resolved the
		// hand-attack thud - and a spell hit sounds from its recoil (restart_recoil_sounds), not from here.
		// Not yet matched: a creature's blow resolves to weapon_class::none below, the hand thud, where
		// 1999's 1 resolved the blade impact.
		play_sound_at(*target, sound_bindings::weapon_hit(weapon_class_of(event.attacker_id)));
		if (target_remote != nullptr && target_remote->is_creature)
		{
			play_creature_sound(*target_remote, sound_bindings::creature_sound::damage);
		}
		else
		{
			play_sound_at(*target, sound_bindings::character(sound_bindings::character_sound::damage,
			                                                target->look().sex));
		}
	}

	void in_game_screen::restart_recoil_sounds(const game::entity& target, bool target_is_creature, bool with_sounds)
	{
		const std::uint32_t target_id = target.id();
		// A NEW RECOIL RESTARTS THE CLOCK. 1999 set a motion's frame back to 0 whenever a new motion arrived
		// (MapData.cpp bSetOwner), so a recoil cut short by another never reached its frame 4 or 5: whatever the
		// previous one still had to play goes, whichever kind of blow started this one. That is what keeps a
		// strike sequence from machine-gunning a target - one thud and one voice per recoil, however many hits fed it.
		const auto previous = std::find_if(m_pending_hit_sounds.begin(), m_pending_hit_sounds.end(),
		                                   [target_id](const pending_hit_sounds& sounds)
		                                   { return sounds.target_id == target_id; });
		const bool restarted = previous != m_pending_hit_sounds.end();
		if (restarted)
		{
			m_pending_hit_sounds.erase(previous);
		}
		if (!with_sounds && !restarted)
		{
			return; // a swing's recoil with nothing waiting: its own sounds played at its attack_event
		}
		double thud_seconds = 0.0;
		double voice_seconds = 0.0;
		if (with_sounds)
		{
			// FRAMES OF THE TARGET'S OWN HIT ACTION: its kind's nominal frame count, spread over the duration this
			// instance plays. A creature re-keys its frames to its art but keeps that duration
			// (creature::set_sheet_frame_counts), so a frame here is the nominal one either way.
			const std::uint8_t hit_action = target_is_creature ? static_cast<std::uint8_t>(game::creature_action::hit)
			                                                   : static_cast<std::uint8_t>(game::entity_action::hit);
			const std::size_t nominal_frames =
				target_is_creature
					? game::creature_action_timings[static_cast<std::size_t>(game::creature_action::hit)].frames_per_direction
					: game::timing_of(game::entity_action::hit).frames_per_direction;
			const double frame_seconds = target.action_duration(hit_action) / static_cast<double>(nominal_frames);
			thud_seconds = recoil_thud_frame * frame_seconds;
			voice_seconds = recoil_voice_frame * frame_seconds;
			m_pending_hit_sounds.push_back(pending_hit_sounds{target_id, thud_seconds, voice_seconds, false});
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::audio_sound, "recoil_sounds", [&](journal_fields& fields)
		{
			fields.add("target", target_id)
				.add("scheduled", with_sounds)
				.add("restarted", restarted)
				.add("thud_ms", thud_seconds * game::ms_per_second)
				.add("voice_ms", voice_seconds * game::ms_per_second);
		});
#endif
	}

	void in_game_screen::update_recoil_sounds(double step_seconds)
	{
		for (auto it = m_pending_hit_sounds.begin(); it != m_pending_hit_sounds.end();)
		{
			it->thud_seconds -= step_seconds;
			it->voice_seconds -= step_seconds;
			// THE TARGET AS IT STANDS NOW. A kill since the recoil began plays the dying voice instead - 1999's dying
			// motion replaced the damage motion before it reached frame 4 - and a body gone from the stream has
			// nothing left to sound from.
			game::entity* target = nullptr;
			const remote_entity* remote = nullptr;
			bool target_dead = false;
			if (it->target_id == m_player.id())
			{
				target = &m_player;
				target_dead = m_player_dead;
			}
			else if (const auto found = m_remote_entities.find(it->target_id); found != m_remote_entities.end())
			{
				remote = &found->second;
				target = found->second.sim.get();
				target_dead = found->second.dead;
			}
			if (target == nullptr || target_dead)
			{
#ifdef DEF_CLAUDE_TESTING
				journal_record(journal_channel::audio_sound, "recoil_sounds_dropped", [&](journal_fields& fields)
				{
					fields.add("target", it->target_id).add("thud_played", it->thud_played);
				});
#endif
				it = m_pending_hit_sounds.erase(it);
				continue;
			}
			if (!it->thud_played && it->thud_seconds <= 0.0)
			{
				// the hand-attack impact: what 1999's sV2 = 0 resolved on a magic damage motion, and the binding an
				// unarmed blow's impact already uses
				play_sound_at(*target, sound_bindings::weapon_hit(sound_bindings::weapon_class::none));
				it->thud_played = true;
			}
			if (it->voice_seconds > 0.0)
			{
				++it;
				continue;
			}
			// the target's own voice, exactly as a blow's impact adds it: a creature's grunt, or a player's pain voice
			if (remote != nullptr && remote->is_creature)
			{
				play_creature_sound(*remote, sound_bindings::creature_sound::damage);
			}
			else
			{
				play_sound_at(*target, sound_bindings::character(sound_bindings::character_sound::damage,
				                                                target->look().sex));
			}
			it = m_pending_hit_sounds.erase(it);
		}
	}

	// FOOTFALLS ARE NEVER MUTED BY A STATUS, AND THAT IS DELIBERATE - DO NOT "FIX" IT.
	//
	// User, specifying Invisibility (.claude/design/plans/spells.md 4.50 item 20): "Footstep particles and sounds are
	// not muted or hidden." It is the counterplay to the spell, not an oversight: an invisible player is
	// heard, so a defender has something to react to and invisibility is an advantage rather than an erasure.
	//
	// So this function deliberately consults no status set at all - it looks exactly as it did before
	// Invisibility existed, and that IS the implementation. A future change that reaches in here to silence
	// a footfall for an invisible entity is reverting a design decision, not tightening a leak. The same
	// applies to the run-dust puff spawned in advance_along_path, which is likewise unconditioned.
	void in_game_screen::update_footstep_sounds()
	{
		// 1999 fired a footfall on specific frames of the move animation. Nothing in our client observes a
		// frame CHANGE (the renderer only reads the current frame), so this watches for one per entity.
		//
		// Compare against animation_STEP, not animation_frame: the latter is the direction-major SHEET
		// index (direction * frames_per_direction + step), so facing anything but north it never equals a
		// small step number and the footfall silently never fires.
		constexpr int footstep_step_a = 1;
		constexpr int footstep_step_b = 5;
		// `last` is the watched entity's OWN previous step - the local player's member, or the
		// remote_entity's field. It used to be a side map keyed by object id, which the entity outlived.
		const auto step = [&](const game::entity& subject, int& last, bool creature,
		                      const remote_entity* remote)
		{
			const int frame = static_cast<int>(subject.animation_step());
			const bool changed = frame != last;
			last = frame;
			if (!changed || !subject.is_moving())
			{
				return;
			}
			if (frame != footstep_step_a && frame != footstep_step_b)
			{
				return;
			}
			if (creature && remote != nullptr)
			{
				play_creature_sound(*remote, sound_bindings::creature_sound::move);
				return;
			}
			// a player's footfall: the run sound while running, else the walk
			const auto which = subject.is_running() ? sound_bindings::character_sound::run
			                                        : sound_bindings::character_sound::walk;
			play_sound_at(subject, sound_bindings::character(which, subject.look().sex));
		};
		step(m_player, m_player_last_animation_step, false, nullptr);
		for (auto& entry : m_remote_entities)
		{
			if (entry.second.sim != nullptr && !entry.second.dead)
			{
				step(*entry.second.sim, entry.second.last_animation_step, entry.second.is_creature,
				     &entry.second);
			}
		}
	}

	void in_game_screen::revive_character()
	{
		if (!m_player_dead)
		{
			return;
		}
		// ask the server to revive us at the home-town spawn. The authoritative warp home clears m_player_dead and
		// closes the window (apply_warp); nothing changes locally until it arrives.
		send_revive_request();
	}

	void in_game_screen::request_stance_change(bool combat)
	{
		if (m_player_dead)
		{
			return; // a corpse holds its pose until revive - the server refuses a dead player's request too
		}
		if (!m_networked)
		{
			// No authority to ask (no world server in a local session), so the pose is ours to set. This is
			// the ONLY path left that moves our own stance locally.
			m_player.set_combat_stance(combat);
			hb::log::info("stance {} (local)", combat ? "combat" : "peace");
#ifdef DEF_CLAUDE_TESTING
			journal_stance_changed();
#endif
			return;
		}
		if (m_phase != phase::entered)
		{
			return; // not in the world yet: nothing to ask, and the spawn seeds the pose anyway
		}
		// ASK, do not adopt. The server validates (dead, staggered, mid-swing against the FULL swing time,
		// and a short flood floor) and answers by broadcasting entity_status_changed - the same message every
		// observer gets, which apply()s our pose in one place for self and remotes alike. A refusal is SILENT
		// (there is no reject message for this), so a refused toggle leaves the pose exactly where it was and
		// reads as "nothing happened" - it cannot read as a stuck input, because no local latch was flipped
		// that the next toggle would have to undo.
		hb::shared::net::stance_change_request request;
		request.combat_stance = combat ? stance_combat : stance_peace;
		m_connection.queue(request.serialize());
		hb::log::info("stance change requested: {}", combat ? "combat" : "peace");
#ifdef DEF_CLAUDE_TESTING
		journal_stance_requested(combat);
#endif
	}

	void in_game_screen::send_facing_change(std::uint8_t direction)
	{
		if (!m_networked || m_phase != phase::entered)
		{
			return; // no authority to tell (a local session), or not in the world yet
		}
		// Facing only ever reached the wire as a field on move_request, so a turn that was not part of a step
		// went nowhere: every other client kept drawing this player facing the way they last walked. The caller
		// has already established that the facing actually CHANGED - this never re-sends a facing we hold.
		hb::shared::net::facing_change_request request;
		request.direction = direction;
		m_connection.queue(request.serialize());
		hb::log::debug("facing change requested: {}", static_cast<int>(direction));
#ifdef DEF_CLAUDE_TESTING
		journal_facing_requested(direction);
#endif
	}

	void in_game_screen::send_revive_request()
	{
		if (!m_networked)
		{
			return; // revive is a server action; a local test has no server to warp us home
		}
		hb::shared::net::revive_request request;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_resurrect_answer(bool accept)
	{
		if (!m_networked)
		{
			return; // the raise is a server action; a local test has nobody to answer
		}
		// THE MESSAGE NAMES NO OFFER, and it does not have to: the session says who is answering and the server
		// holds exactly one standing offer per dead player. An answer naming no standing offer is dropped and
		// logged there, which is also what makes a race with the lapse harmless - a Yes pressed a moment late
		// is refused by the authority rather than guessed at here.
		hb::shared::net::resurrect_answer answer;
		answer.accept = accept ? 1 : 0;
		m_connection.queue(answer.serialize());
	}

	void in_game_screen::handle_resurrect_offer(const hb::shared::net::resurrect_offer& offer)
	{
		// A SECOND OFFER REPLACES THE FIRST rather than queueing behind it, because that is what the server
		// does: the newest caster is the one most likely still standing over the body, and holding the first
		// offer would turn one cast on a corpse into a lock on it. open() on an already-open dialog is a no-op,
		// so this is one path for both the first offer and every replacement - set_offer restarts the countdown
		// and re-fits the panel to the new name.
		m_dialogs.open(dialog_id::resurrect_offer);
		if (auto* prompt = m_dialogs.find_as<resurrect_offer_dialog>(dialog_id::resurrect_offer))
		{
			prompt->set_offer(offer.caster_name, offer.caster_id, offer.expires_ms, m_context);
		}
		hb::log::info("resurrection offered by {} ({}), {} ms to answer", offer.caster_name, offer.caster_id,
		              offer.expires_ms);
	}

	void in_game_screen::send_allocate_stats(const std::array<int, 7>& deltas)
	{
		if (!m_networked)
		{
			return; // stat allocation is server-authoritative; a local test has no server to validate + persist it
		}
		hb::shared::net::allocate_stats_request request;
		for (std::size_t i = 0; i < request.deltas.size(); ++i)
		{
			request.deltas[i] = static_cast<std::int16_t>(deltas[i]);
		}
		m_connection.queue(request.serialize());
	}

	bool in_game_screen::handle_hud_press(const event& incoming)
	{
		// A press anywhere on the bottom HUD bar is consumed so it never falls through to a world
		// move/attack/face - or, since the ordering fix, to a window sitting underneath the bar. The stance
		// button toggles combat stance; an action-grid cell opens its window or just shows pressed feedback
		// (the unbound cells are a placeholder). Returns true when the bar took the press.
		if (incoming.type != event_type::mouse_button_down
		    || (incoming.button != mouse_button::left && incoming.button != mouse_button::right))
		{
			return false;
		}
		// map the cursor into the HUD's UNSCALED space (the bar scales about its bottom-centre) before
		// hit-testing, so clicks land on the bar wherever the user sized it.
		int hud_px = 0;
		int hud_py = 0;
		hud_local_point(incoming.x, incoming.y, hud_px, hud_py);
		if (!hud_bar_rect().contains(hud_px, hud_py))
		{
			return false;
		}
		if (incoming.button == mouse_button::left)
		{
			if (hud_stance_rect().contains(hud_px, hud_py))
			{
				if (!m_player_dead) // a dead player cannot change stance until revive
				{
					// the click sound is BUTTON feedback (the press did happen); the pose itself
					// waits on the server's entity_status_changed, as the Tab path does.
					m_context.audio.play_ui_click();
					request_stance_change(!m_player.is_combat_stance());
				}
			}
			else
			{
				const int cell = hud_action_cell_at(m_context.ui_widgets[ui_widgets::hud], hud_px, hud_py);
				if (cell >= 0)
				{
					m_context.audio.play_ui_click(); // every action-grid cell click clicks
				}
				if (cell == hud_settings_cell)
				{
					// the bottom-right action button is the ONLY way to open Settings (user rule)
					if (!m_dialogs.is_open(dialog_id::settings))
					{
						m_dialogs.open(dialog_id::settings);
					}
				}
				else if (cell == hud_inventory_cell)
				{
					// the (0,1) action button shows/hides the inventory window (now a dialog)
					m_dialogs.toggle(dialog_id::inventory);
				}
				else if (cell == hud_character_cell)
				{
					// the (0,0) action button toggles the Character window (equipment + stats)
					m_dialogs.toggle(dialog_id::character_sheet);
				}
				else if (cell == hud_spellbook_cell)
				{
					// the (0,2) action button opens the spell-book: the effect-preview list (.claude/design/effects.md)
					m_dialogs.toggle(dialog_id::spell_book);
				}
				else
				{
					m_hud_pressed_action = cell;
				}
			}
		}
		return true;
	}

	void in_game_screen::handle_event(const event& incoming)
	{
		if (m_phase == phase::failed || m_phase == phase::disconnected)
		{
			// Neither phase has a live world behind it (a failed ENTRY never had one; a connection lost AFTER
			// entry can no longer be trusted), so nothing below this point assumes anything but a live one -
			// same reasoning as update()'s early return for both. Escape is the one input the "entering" popup
			// promises (entering_dialog.h), and the two phases differ only in where it sends the player: a
			// failed entry returns to character select (switch_character - still logged in, so the player can
			// retry at once), while a mid-session drop goes all the way back to the login screen (leave_to_menu)
			// instead, since the account session itself is left suspect by a link that died out from under it.
			if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
			{
				if (m_phase == phase::failed)
				{
					switch_character();
				}
				else
				{
					leave_to_menu();
				}
			}
			return;
		}
		// a mouse click during an Alt hold marks it as Alt+click (not a clean tap), so the ground-label toggle
		// (toggle mode) is suppressed for that Alt - the same Alt is also the critical-attack modifier.
		if (incoming.type == event_type::mouse_button_down && m_context.alt_down)
		{
			m_alt_click_since_press = true;
		}
		// HIT-TEST ORDER FOLLOWS DRAW ORDER, and the HUD action bar is the case that had them disagreeing.
		// It renders BETWEEN the manager's two passes (render_under_hud, then the bar, then render_over_hud),
		// so it sits above every normal-tier window and below the modal tier - but its press used to be
		// offered AFTER the whole dialog stack. A window merely dragged over the bar then swallowed clicks on
		// buttons the player could plainly see drawn on top of it (measured 2026-09-06: with the spell book
		// moved down over the bar, a left click on the Settings button opened nothing at all).
		//
		// Three claims still outrank the bar, and all three are "something already owns the mouse": a modal
		// (it draws OVER the bar and dims the rest), a window mid-drag or with a popup open
		// (dialog::is_capturing - dragging a window ACROSS the bar must not be interrupted by it), and a live
		// item drag. Only the PRESS is taken here; move / release / wheel still go to the stack first, so a
		// drag released over the bar completes in the broker exactly as before.
		if (m_phase == phase::entered && !m_dialogs.has_modal() && !m_dialogs.any_capturing()
		    && !m_dialogs.broker().active() && handle_hud_press(incoming))
		{
			return;
		}
		// every window - the inventory now included - is a dialog in the manager, which owns focus / z-order
		// (click-to-raise) and the item-drag broker. A modal blocks everything (including Esc-to-leave); the
		// non-modal windows do not consume Esc, so Esc still leaves the world. The inventory's finished drags /
		// double-click equips reach us through its handlers (wired when it is opened), not a separate path.
		if (m_dialogs.handle_event(incoming, m_context))
		{
			return;
		}
		// chat comes next, BEFORE every world hotkey: an open input line owns the keyboard, so typing "map"
		// cannot toggle the big map, and Escape puts the line away instead of falling through to the world
		// hotkeys below (Escape cancels and does nothing else - .claude/design/plans/spells.md 4.50 item 6). Gated
		// on being in the world - there is nobody to talk to behind the "entering the world" popup.
		if (m_phase == phase::entered && m_chat.handle_event(incoming))
		{
			return;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::escape && m_npc_bar.active())
		{
			// an open NPC conversation owns Escape: leave it (nothing else is waiting to claim Escape once
			// the bar is closed - it cancels and does nothing else, see the note below)
			send_npc_leave_request(m_npc_bar.npc_guid());
			m_npc_bar.close();
			return;
		}
		// ESCAPE CANCELS AND DOES NOTHING ELSE (.claude/design/plans/spells.md 4.50 item 6, the user: "Once this is
		// implemented Escape should now do nothing except cancel things"). It used to warp the player to a random
		// town spawn as a debug convenience, standing in for a Recall the game did not have; Recall is now a real
		// spell, so the convenience has an owner and the key gives it up. Nothing is handled here on purpose - the
		// three things Escape cancels all consumed it ABOVE and returned: an open modal / window (the dialog
		// manager), the chat input line, and an NPC conversation. A press with none of those open now falls
		// through to the world hotkeys, where it matches nothing, which is exactly "do nothing".
		// Ctrl+R latches running on/off without holding shift (the original's run toggle). Like shift, it
		// only takes effect when the next tile step begins - never mid-slide.
		if (incoming.type == event_type::key_down && incoming.key == key_code::r && incoming.ctrl)
		{
			m_context.game.run_toggle = !m_context.game.run_toggle;
			hb::log::info("run toggle {}", m_context.game.run_toggle ? "on" : "off");
			return;
		}
		// Ctrl+A latches SAFE ATTACK MODE on/off - the original's safe-attack setting, toggled by the same
		// chord and announced by the same kind of on/off event line
		// (working/reference/original/Client/Game.cpp:25003-25011). It is a mode, not a held key: a chase across four
		// tiles with Ctrl held is not a real input, and the two "Ctrl released mid-approach" target drops in
		// update() were the scar it left. It starts OFF (user, 2026-09-08 - see game_settings::safe_attack), so
		// the chord's first press is what turns protection ON, and the mode reads like the force-attack toggle
		// it replaces rather than inverting it.
		if (incoming.type == event_type::key_down && incoming.key == key_code::a && incoming.ctrl)
		{
			m_context.game.safe_attack = !m_context.game.safe_attack;
			// PERSISTED AT THE TOGGLE, not at exit - the same shape Ctrl+M's minimap flag uses just below. The
			// client does not rewrite client.json on shutdown, only when a setting is applied, so saving here is
			// the difference between a choice that survives the next login and one that survives only a clean
			// one. That is the whole bug the user reported (2026-09-08): the latch was never written anywhere,
			// so every login handed back the default and read as the setting not being retained.
			if (m_context.persist_game_settings)
			{
				m_context.persist_game_settings();
			}
			// world.LOCAL_notice.*: the toggle is the client's own, so its two announcements are not wire
			// notices and are not named as if they were (lang.json, the CLIENT-LOCAL NOTICES block). The
			// REFUSAL this mode produces IS the server's, and stays world.notice.safe_mode_forbids.
			show_local_notice(m_context.game.safe_attack ? "world.local_notice.safe_attack_on"
			                                             : "world.local_notice.safe_attack_off");
			hb::log::info("safe attack mode {}", m_context.game.safe_attack ? "on" : "off");
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::state_player, "safe_attack_changed",
			               [this](journal_fields& fields)
			               { fields.add("safe_attack", m_context.game.safe_attack); });
#endif
			return;
		}
		// M (no Ctrl) toggles the near-full-screen big map (Ctrl+M, below, is the corner-minimap show/hide).
		if (incoming.type == event_type::key_down && incoming.key == key_code::m && !incoming.ctrl)
		{
			m_dialogs.toggle(dialog_id::big_map);
			return;
		}
		// Ctrl+M shows/hides the corner minimap (a persisted Game setting; update() reconciles the actual window).
		if (incoming.type == event_type::key_down && incoming.key == key_code::m && incoming.ctrl)
		{
			m_context.game.show_minimap = !m_context.game.show_minimap;
			if (m_context.persist_game_settings)
			{
				m_context.persist_game_settings();
			}
			hb::log::info("minimap {}", m_context.game.show_minimap ? "shown" : "hidden");
			return;
		}
		// Tab toggles the combat stance (peace <-> combat). Peace stance's basic swing is the attack_peace pose
		// and deals zero damage; combat stance lands real melee damage and walks/stands in the combat pose.
		// The pose is now SERVER STATE (it is broadcast to every observer), so this ASKS and renders whatever
		// comes back on entity_status_changed - it does not adopt the new pose on the strength of its own
		// request. The server may refuse (dead, staggered, mid-swing, or the flood floor) and says so by
		// simply not broadcasting, which is why nothing is latched here to get out of sync.
		if (incoming.type == event_type::key_down && incoming.key == key_code::tab && !m_player_dead)
		{
			request_stance_change(!m_player.is_combat_stance());
			return;
		}
#ifdef DEF_CLAUDE_TESTING
		// 'z' steps the camera zoom OUT by one quarter step, wrapping back to the close-up view past the
		// maximum. Camera zoom is hard-coded (default_camera_zoom) and NOT a user setting - this is a dev-only,
		// non-persisted runtime toggle for inspecting the world at other view sizes. Re-seats the camera
		// viewport + render radii; the next begin_world_layer recreates the world target at the new size.
		if (incoming.type == event_type::key_down && incoming.key == key_code::z)
		{
			float next = m_context.game.debug_camera_zoom + camera_zoom_step;
			if (next > max_camera_zoom + camera_zoom_step / 2.0f)
			{
				next = min_camera_zoom; // past 4x-area: wrap around to the close-up view
			}
			m_context.game.debug_camera_zoom = next; // applied by update()'s dev view-state sync
			hb::log::info("camera zoom {:.2f}x (dev, not persisted)", next);
			return;
		}
#endif
		// 'o' cycles the shadow style (off -> crisp -> crisp-soft -> soft), a persisted graphics setting. The
		// shadow casters notice the change on their next draw and rebuild lazily, so the toggle is immediate;
		// a brief on-screen label shows the new mode.
		if (incoming.type == event_type::key_down && incoming.key == key_code::o)
		{
			const shadow_mode next = next_shadow_mode(m_context.graphics.shadow);
			m_context.graphics.shadow = next;
			m_context.persist_graphics_settings();
			m_shadow_label_seconds = shadow_label_seconds;
			hb::log::info("{}", shadow_mode_label(next));
			return;
		}
		// NOTE: the floating damage-number face used to be flipped here by an undocumented 'u' key that
		// persisted the change the instant it was pressed, with only a log line to say so. It is now the
		// Settings > Graphics > Quality row "Ornate damage numbers" (settings_catalog), so the choice is
		// player-facing, labelled and reversible. Do not reintroduce a hidden key for a persisted setting.
#ifdef DEF_CLAUDE_TESTING
		// the dev view toggles flip the live game_settings (the Settings Debug tab drives the same fields); the
		// effects with side effects - free-cam attach/detach, camera/minimap zoom - are applied in update()'s sync.
		if (incoming.type == event_type::key_down && incoming.key == key_code::g)
		{
			m_context.game.debug_grid = !m_context.game.debug_grid;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::v)
		{
			m_context.game.debug_overview = !m_context.game.debug_overview;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::p)
		{
			m_context.game.debug_path = !m_context.game.debug_path;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::h)
		{
			m_context.game.debug_tints = !m_context.game.debug_tints; // teleport/object/non-walkable tile tints
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::c)
		{
			m_context.game.debug_free_cam = !m_context.game.debug_free_cam; // detach/attach applied in update()'s sync
		}
		if (m_free_cam && incoming.type == event_type::key_down)
		{
			switch (incoming.key)
			{
			case key_code::left: m_camera.pan_free(-free_cam_pan_pixels, 0.0); break;
			case key_code::right: m_camera.pan_free(free_cam_pan_pixels, 0.0); break;
			case key_code::up: m_camera.pan_free(0.0, -free_cam_pan_pixels); break;
			case key_code::down: m_camera.pan_free(0.0, free_cam_pan_pixels); break;
			default: break;
			}
		}
#endif
		// (the wheel-over-minimap zoom now lives in minimap_dialog, which consumes it before this point.)
		// the + / - keys zoom the minimap too (no cursor position needed); ignored when this map has no minimap
		if (incoming.type == event_type::key_down && incoming.key == key_code::plus && !m_minimap.is_empty())
		{
			m_minimap.cycle_zoom(1);
			m_context.game.debug_minimap_zoom = static_cast<int>(m_minimap.zoom());
			return;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::minus && !m_minimap.is_empty())
		{
			m_minimap.cycle_zoom(-1);
			m_context.game.debug_minimap_zoom = static_cast<int>(m_minimap.zoom());
			return;
		}

		if (m_phase != phase::entered)
		{
			return;
		}

		// (the HUD action bar's own press is offered BEFORE the dialog stack, at the top of this function -
		// it draws above every normal-tier window, so it must be hit-tested above them too.)

		// an open NPC conversation: the bar hit-tests its own buttons and CONSUMES every other world click
		// (the world stays visible but not clickable), while the HUD - handled above - keeps working.
		if (m_npc_bar.active() && m_npc_bar.handle_event(incoming))
		{
			return;
		}

		// an open shop window locks the player in place until it is closed (like the conversation bar): swallow
		// world move/attack/face clicks, while the shop window + HUD - handled above - keep working.
		if (m_shop_npc_guid != 0)
		{
			return;
		}

		// a full-screen window (the big map) covers the play field: swallow world move/attack/face clicks while it
		// is up (the action bar above still works - it is handled before this point). Closing it restores play.
		if (m_dialogs.blocks_world_input())
		{
			return;
		}
		// dead: a killed player is immovable and cannot act - swallow every world command until they revive (the
		// action bar / windows above still work, so the revive + Settings buttons stay reachable).
		if (m_player_dead)
		{
			return;
		}

		// left click sets a walk destination and paths to it; holding re-paths toward the cursor (handled in
		// update). A click on the minimap is consumed by its dialog (which drags / zooms) before this point, so a
		// left-click that reaches here is never on the minimap and always a world command.
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			// spell-book casting CONSUMES the click - no move, no held-follow (m_left_held stays clear), so the
			// character never budges while casting (user directive). A spell and a raw effect are mutually
			// exclusive; the spell wins if somehow both are set.
			//
			// THIS IS THE SECOND CLICK OF THE TWO. Picking the spell in the book armed it and started the
			// wind-up; this click carries the aim, which is the one thing the book click could not know.
			// It is deliberately NOT gated on the wind-up having finished - the aim is expected to arrive
			// during it, and the server resolves at its own cast_ms either way.
			if (!m_cast_spell_id.empty())
			{
				if (m_cast_arm == spell_arm_state::released)
				{
#ifdef DEF_CLAUDE_TESTING
					// the swallow is SILENT otherwise - no log line, no state change, nothing to observe - which
					// is what made a bridge-driven cast read as "clicking does not fire the spell" for months.
					// The click is still dropped (the aim is already on the wire and the server drops a second
					// release against one arm); it is only no longer invisible.
					journal_cast_click_ignored(incoming.x, incoming.y, cast_ignored_aim_sent);
#endif
					return; // aimed already: waiting for the resolve or a refusal (click swallowed)
				}
				cast_armed_spell(incoming.x, incoming.y);
				return;
			}
			if (is_charging_spell())
			{
#ifdef DEF_CLAUDE_TESTING
				// winding up with nothing armed - the arm was disarmed under a live wind-up (a right-click
				// abandon, a refusal racing the click). The caster is still rooted by the server, so the click
				// cannot become a move; recording it keeps "my click did nothing" one drain from its answer.
				journal_cast_click_ignored(incoming.x, incoming.y, cast_ignored_charging);
#endif
				return;
			}
			if (!m_cast_effect_id.empty())
			{
				const game::tile_coord tile = tile_at_screen(incoming.x, incoming.y);
				const double world_x = tile.x * tile_pixels + tile_pixels / 2.0;
				const double world_y = tile.y * tile_pixels + tile_pixels / 2.0;
				m_effects.spawn(m_cast_effect_id, world_x, world_y, m_cast_blend_override, m_context.target,
				                m_context.archives);
				return;
			}
			m_left_held = true; // arm the held-action follow (update_held_left_action re-selects the mode by cursor)
			// WHAT YOU CLICKED IS WHAT YOU SEE. The pick runs FIRST and the self-pickup only wins when our own
			// sprite is the thing actually drawn at that pixel. The order used to be the other way round, and
			// pointer_on_self's box is generous by design - so an entity that merely OVERLAPPED it (a creature
			// standing directly north, its head clear of ours) was swallowed into begin_pickup and could not be
			// attacked at all, while the cursor over the very same pixel still reported it as attackable.
			// The pick is taken at the EVENT's own point, not the cached one: a click carries its own position.
			const cursor_pick hit = pick_at(incoming.x, incoming.y);
			const self_pick self = self_pick_at(incoming.x, incoming.y, hit);
			// clicking an ATTACKABLE entity targets it: a LEFT click may path to it (or dash with Shift),
			// engaging it for the hold-to-attack repeat. Modifiers pick the type (Alt = critical, Shift = dash,
			// else basic). A non-attackable entity (a neutral without force-attack, a keeper, a corpse) is NOT
			// a target - the click falls through to a talk (an interactable NPC), the self-pickup below, or a
			// walk toward it. A corpse or a dropped stack under our own feet therefore still loots as before.
			if (!self.hides_pick)
			{
				const remote_entity* target = remote_of(hit.id);
				if (target != nullptr && target->sim != nullptr)
				{
					if (hit.attackable)
					{
						engage_target(*target->sim, true); // left click: movement (path + dash) allowed
						return;                            // consume the click: do not also issue a generic move
					}
					// a non-attackable INTERACTABLE NPC routes the click to TALK: approach + open the
					// conversation (.claude/design/decisions/npc-dialogue.md). Never falls through to a move.
					if (hit.interactable)
					{
						begin_npc_interact(*target->sim);
						return;
					}
				}
			}
			// clicking your OWN character (silhouette, sprite box or foot tile) initiates a pickup, never a move.
			if (self.on_sprite || pointer_on_self(incoming.x, incoming.y))
			{
				m_pickup_held = true; // hold to keep picking up (drains the tile's stack top-down)
				begin_pickup();
				return;
			}
			m_pending_attack_id = 0;   // a plain ground click clears any queued attack
			m_attack_target_id = 0;    // ...and disengages the hold-to-attack target
			m_pending_interact_id = 0; // ...and abandons a walk-to-talk intent (the player changed their mind)
			// A PLAIN GROUND CLICK IS PLAYER INTENT, so it is one of the two places Illusion Movement's
			// mirror applies (illusion_mirror_goal; a no-op when no inverting status is live).
			const game::tile_coord target = illusion_mirror_goal(tile_at_screen(incoming.x, incoming.y));
			m_mouse_held = true;
			m_repath_timer_seconds = 0.0;
			issue_move_to(target.x, target.y);
		}
		if (incoming.type == event_type::mouse_button_up && incoming.button == mouse_button::left)
		{
			m_left_held = false;
			m_mouse_held = false;
			m_pickup_held = false; // releasing ends a hold-to-pickup
			m_hud_pressed_action = -1; // release the action-grid press feedback
			// releasing the button ends a hold-to-attack sequence. A swing already queued (m_pending_attack_id)
			// still fires once, so even a quick click lands exactly one swing.
			m_attack_target_id = 0;
		}
		// right button: on a CREATURE it is a STATIONARY attack attempt (like a left click but it never paths
		// or dashes - it only strikes if the target is already in reach), engaging it for the hold-to-attack
		// repeat. On empty ground it keeps the authentic facing behaviour: while MOVING it is a stop command
		// (advance_along_path), while STOPPED it turns to face the cursor (held = keep facing, throttled in
		// update). The facing is suppressed while a target is engaged so the swing faces the target, not the cursor.
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::right)
		{
			m_right_held = true;
			m_facing_timer_seconds = 0.0;
			// A CAST IN FLIGHT OWNS THE RIGHT BUTTON, and it is now ONE case rather than three. The split used
			// to be the AIM - an aim not yet given could be thrown away locally, an aim already on the wire was
			// refused as "too early" - and both halves were wrong. The local throw-away told the server
			// nothing, so it kept a rooted caster armed and then dropped the player's next spell as a duplicate
			// arm; and the refusal made the most common fast-play moment the one moment a mis-click could not
			// be taken back (spells.md 4.35 point 4: until it is CAST means until spell_cast_resolved, not
			// until the aim is sent). It is also the escape from a released cast that never resolves, which
			// used to swallow every click for the rest of the session with no way out but Escape.
			//
			// Either way it never falls through to a facing turn or a stationary attack.
			if (has_cancellable_cast())
			{
				cancel_armed_cast();
				return;
			}
			// SAME ORDERING AS THE LEFT CLICK (self_pick_at): the entity under the pixel is tested first and the
			// self-pickup only wins where our own art is what is drawn there. The right button had the identical
			// early return, so a creature overlapping the generous self box could not be struck stationary either.
			const cursor_pick right_hit = pick_at(incoming.x, incoming.y);
			const self_pick right_self = self_pick_at(incoming.x, incoming.y, right_hit);
			const remote_entity* right_target =
				(!right_self.hides_pick && right_hit.attackable) ? remote_of(right_hit.id) : nullptr;
			if (right_target != nullptr && right_target->sim != nullptr)
			{
				engage_target(*right_target->sim, false); // right click: stationary - no path, no dash
				return;
			}
			// a right click on your own character also initiates a pickup (consumed, never a facing/move)
			if (right_self.on_sprite || pointer_on_self(incoming.x, incoming.y))
			{
				m_pickup_held = true; // hold to keep picking up (drains the tile's stack top-down)
				begin_pickup();
				return;
			}
			if (!m_player.is_moving())
			{
				face_cursor(incoming.x, incoming.y);
			}
		}
		if (incoming.type == event_type::mouse_button_up && incoming.button == mouse_button::right)
		{
			m_right_held = false;
			m_pickup_held = false; // releasing ends a hold-to-pickup
			m_attack_target_id = 0; // ending a right-hold stationary attack disengages too
		}
#ifdef DEF_CLAUDE_TESTING
		// middle click with the object-ids overlay on: target the object under the cursor (a click on
		// empty ground clears it) - the overlay outlines the target and the cursor probe then reads
		// art-local pixels off it for authoring (anything mounted at a point on an object's art)
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::middle
		    && m_context.game.debug_object_ids)
		{
			m_debug_target_object = object_at_cursor(incoming.x, incoming.y);
		}
#endif
	}

	void in_game_screen::advance_world_clock(double step_seconds)
	{
		// THE LOCAL ADVANCE - the sky's actual motion. t is walked phase by phase because the rate CHANGES
		// at each boundary: the day crosses day_phase_span over day_seconds of real time and the night
		// crosses night_phase_span over night_seconds, and the two durations are configured independently.
		// One averaged rate would run the sky fast through one phase and slow through the other, and would
		// arrive at each boundary at the wrong moment - visible as the sun still climbing after sunset.
		//
		// THE NIGHT SEGMENT IS DISCONTINUOUS IN t: it runs 0.75 -> 1.0 -> 0.25, so it is walked in the
		// UNWRAPPED coordinate as 0.75 -> 1.25 and folded back, exactly as the server walks it. Treating
		// night as two separate stretches ending at 1.0 and at 0.25 instead is what produces the classic
		// midnight fault - a stall at the wrap, or a jump straight to dawn.
		double remaining = step_seconds;
		int walk = clock_phase_walk_limit;
		while (remaining > 0.0 && walk-- > 0)
		{
			const bool in_day = game::is_day_phase(m_sky_time01);
			const double phase_seconds = in_day ? m_sky_day_seconds : m_sky_night_seconds;
			if (phase_seconds <= 0.0)
			{
				// no pace for this phase: either no push has arrived yet, or the phase genuinely has no
				// configured length (day_percent 0). HOLD rather than invent a rate - a phase with no
				// duration is the server's business to cross, and the next push says where we came out.
				break;
			}
			const double rate = (in_day ? game::day_phase_span : game::night_phase_span) / phase_seconds;
			// where the phase we are in ends, in the unwrapped coordinate. Each boundary belongs to the
			// phase it OPENS (is_day_phase is half-open the same way), so the distance is never zero and
			// the walk always makes progress.
			const double phase_end = in_day ? game::day_phase_end
			                                : (m_sky_time01 >= game::day_phase_end
			                                       ? clock_full_cycle + game::day_phase_start
			                                       : game::day_phase_start);
			const double distance = phase_end - m_sky_time01;
			const double step = remaining * rate;
			if (step < distance)
			{
				m_sky_time01 += step;
				remaining = 0.0;
			}
			else
			{
				// land exactly on the boundary and carry the leftover REAL time into the next phase, where
				// it is spent at that phase's own rate
				m_sky_time01 = phase_end;
				remaining -= distance / rate;
			}
			m_sky_time01 = clock_wrapped(m_sky_time01);
		}
		// THE CORRECTION still owed to the last push, handed over in slices across its window instead of
		// assigned. Linear because it is the one shape that can neither overshoot nor leave a tail: the
		// delta remaining and the time remaining reach zero together, whatever the frame rate.
		if (m_sky_correction_seconds > 0.0)
		{
			const double slice = std::min(step_seconds, m_sky_correction_seconds);
			const double applied = m_sky_time_correction * (slice / m_sky_correction_seconds);
			m_sky_time_correction -= applied;
			m_sky_correction_seconds -= slice;
			m_sky_time01 = clock_wrapped(m_sky_time01 + applied);
			if (m_sky_correction_seconds <= 0.0)
			{
				m_sky_time_correction = 0.0;
				m_sky_correction_seconds = 0.0;
			}
		}
	}

	void in_game_screen::apply_world_clock(std::uint16_t time_scaled, std::uint16_t day_seconds,
	                                       std::uint16_t night_seconds)
	{
		const double authoritative = time_scaled / game::clock_time_scale_max;
		// a pace we have never been told is a clock that has never run locally, so there is no drift to
		// ease - the first push simply says what time it is
		const bool had_pace = m_sky_day_seconds > 0.0 || m_sky_night_seconds > 0.0;
		m_sky_day_seconds = day_seconds;
		m_sky_night_seconds = night_seconds;
		// the disagreement, measured the only way two points on a circle can be
		const double delta = clock_shortest_delta(m_sky_time01, authoritative);
		// converted to REAL seconds through the rate of the phase the CLIENT believes it is in - that is
		// the phase whose pacing produced the disagreement, so it is the rate the disagreement is worth
		const bool in_day = game::is_day_phase(m_sky_time01);
		const double phase_seconds = in_day ? m_sky_day_seconds : m_sky_night_seconds;
		const double phase_span = in_day ? game::day_phase_span : game::night_phase_span;
		const double drift_seconds =
			phase_seconds > 0.0 ? std::abs(delta) * phase_seconds / phase_span : 0.0;
		// A PHASE DISAGREEMENT ALWAYS SNAPS, however small the delta. The local advance must never be
		// counting out a different phase than the server is in: it would then be pacing against the wrong
		// duration, so the error would GROW every frame instead of shrinking, and easing toward the right
		// time at the wrong speed is a lie that outlives the correction. Snapping costs nothing where it
		// fires harmlessly - two times either side of a boundary are a hair apart, so nothing visibly moves.
		const bool phase_disagrees = game::is_day_phase(authoritative) != in_day;
		const bool resync = !had_pace || phase_disagrees || phase_seconds <= 0.0
		    || drift_seconds >= clock_resync_seconds;
		if (resync)
		{
			if (had_pace && drift_seconds >= clock_resync_seconds)
			{
				hb::log::debug("sky: clock resync, t {:.4f} -> {:.4f} ({:.1f}s of world time)", m_sky_time01,
				               authoritative, drift_seconds);
			}
			m_sky_time01 = authoritative;
			m_sky_time_correction = 0.0;
			m_sky_correction_seconds = 0.0;
			return;
		}
		// drift: ease onto the server's value over the window. Replaces any correction still in flight -
		// that one was aimed at an older truth, and this push is the newer one.
		m_sky_time_correction = delta;
		m_sky_correction_seconds = clock_correction_seconds;
	}

	void in_game_screen::apply_pending_weather_for_current_map()
	{
		// map_weather rides the same flush as world_warp/world_enter_response (world_runtime.cpp
		// perform_warp), so the destination's levels are usually already cached here the moment m_map_name
		// catches up - no need to wait for the server to push again.
		const auto it = m_pending_weather_by_map.find(m_map_name);
		if (it == m_pending_weather_by_map.end())
		{
			return;
		}
		constexpr double level_scale_max = 255.0;
		m_sky_clouds01 = it->second.first / level_scale_max;
		m_sky_weather01 = it->second.second / level_scale_max;
	}

	void in_game_screen::update(double step_seconds)
	{
		// THE frame's cursor pick, resolved once and read by everything downstream - the hover nameplate, the
		// cursor frame, the held-action resolve. Taken FIRST so nothing this step reads last step's answer,
		// and taken once because the pick is an O(visible entities) per-pixel test that used to run up to
		// three times a frame - and a crowd is exactly the situation PvP creates.
		update_cursor_pick();
		// the positional-audio listener rides the camera center (the followed local player), so world
		// effect/ambiance sounds pan and attenuate exactly the way the 1999 client measured from its
		// view center. One frame of camera ease lag is inaudible.
		// Hearing range follows the VIEW: the camera's larger half-extent in tiles. Recomputed each frame,
		// so a zoom change moves it with no separate plumbing; the mixer adds its own edge margin.
		const double view_half_extent_tiles =
			std::max(m_camera.view_width(), m_camera.view_height()) / 2.0 / tile_pixels;
		m_context.audio.set_listener(m_camera.center_x(), m_camera.center_y(), view_half_extent_tiles);
		update_footstep_sounds(); // fires on animation-frame transitions, so it must run every frame
		// the action bar's top is the windows' drag floor: the bar is offered a press BEFORE them (it draws
		// above them), so a window whose grip came to rest under it could never be dragged back out. Set every
		// frame because the bar's height follows the action-bar scale setting, which the user can change live.
		m_dialogs.set_drag_floor(hud_scale_rect(hud_bar_rect()).y);
		m_dialogs.update(step_seconds, m_context);
		m_npc_bar.update(step_seconds); // typewriter reveal + caret clock + live localization refresh
		// the status row's hover dwell AND its per-status countdowns. It reads the hover the LAST render
		// resolved, which is the same one-frame lag the spell book's row tooltip runs on and is invisible
		// against the half-second dwell. It must run EVERY frame: the countdowns are aged here, not in the
		// draw, so an open tooltip and the pie both tick off a clock the render path does not own.
		m_status_icons.update(step_seconds, m_status_icon_hover);
		m_chat.update(step_seconds);    // line ages, the scrollbar's hover fade, the local send cooldown
		m_say.update(step_seconds);     // the overhead lines: ages the live one, then puts the next queued up
		// gentle brightness "breathe" for the action-bar Character button while stat points are unspent (mirrors
		// the Level-Up button pulse in the sheet); ~1.7s period, m_hud_pulse rides 0..1.
		constexpr double pulse_speed = 3.6; // rad/s
		m_hud_pulse_phase += step_seconds * pulse_speed;
		m_hud_pulse = 0.5 + 0.5 * std::sin(m_hud_pulse_phase);
		// the world light: advance the smooth altitude wobble AND the world clock, then steer the light
		// model with the clock. The clock RUNS HERE, every frame, at the day's own speed - the server's
		// world_clock pushes correct it, they do not animate it (advance_world_clock). Indoor maps pin to
		// plain noon and always-night maps to the moonlit dark - exempt from the clock entirely, though it
		// keeps turning underneath them so stepping back outside lands on the right hour.
		m_light.advance(step_seconds);
		advance_world_clock(step_seconds);
		m_ambient_life_seconds += step_seconds;  // the tree-sway / firefly clock
		m_status_aura_seconds += step_seconds;   // the ONE clock every status aura on screen takes its frame from
		if (m_map_light == map_environment::map_light::indoor)
		{
			m_light.set_time_of_day(light_default_time, 0.0);
		}
		else if (m_map_light == map_environment::map_light::night)
		{
			m_light.set_time_of_day(light_night_time, 0.0);
		}
		else
		{
			const double time = m_sky_time01;
			const double wobble = light_default_wobble;
			m_light.set_time_of_day(time, wobble);
		}
		// the weather: the server's per-map levels (map_weather pushes), with the same shelter rule -
		// anywhere without a sky (indoor buildings, underground night maps) sees no clouds or rain
		if (m_map_light == map_environment::map_light::cycle)
		{
			const double clouds = m_sky_clouds01;
			const double weather = m_sky_weather01;
			m_weather.set_levels(clouds, weather);
		}
		else
		{
			m_weather.set_levels(0.0, 0.0);
		}
		m_weather.set_view(m_camera.view_width(), m_camera.view_height());
		m_weather.set_view_origin(m_camera.to_world_x(0), m_camera.to_world_y(0));
		m_weather.set_day_strength(m_light.time_strength()); // warm day shadows, blue night ones
		m_weather.update(step_seconds, rain_ground_probe());
		// the in-world ambiance: the time-of-day nature bed rides the SAME server clock the light does
		// (crossfading dawn/day/night, rotating variations; indoor / perpetual-night maps duck it low), and
		// the rain / storm-rumble / thunderstrike weather layers ride the CURRENT map's precipitation. Driven
		// AFTER m_weather.update so weather01 and the lightning flash are this frame's values; the listener is
		// the camera center set at the top of update (the same point fed to audio.set_listener).
		const weather_system::flash_light ambient_flash = m_weather.current_flash_light();
		ambient_director::ambient_inputs ambient_in{};
		ambient_in.sky_time01 = m_sky_time01;
		// outdoor uses the visual weather (shelter-zeroed); indoor/underground uses the RAW server value (the
		// building's reference weather the server now sends) so indoor rain hears the outside without showing
		// rain particles indoors
		ambient_in.weather01 = (m_map_light == map_environment::map_light::cycle) ? m_weather.weather01()
		                                                                          : m_sky_weather01;
		ambient_in.map_kind = m_map_light;
		ambient_in.flash_active = ambient_flash.strength > 0.0; // a lit flash; a rising edge schedules a strike
		ambient_in.flash_x = ambient_flash.world_x;
		ambient_in.flash_y = ambient_flash.world_y;
		ambient_in.listener_x = m_camera.center_x();
		ambient_in.listener_y = m_camera.center_y();
		m_ambient.update(step_seconds, ambient_in, m_context.audio);
		m_effects.update(step_seconds); // advance + retire any live effect-preview instances
		m_spells.update(step_seconds);  // advance + retire any in-flight spell projectiles
		// feed the open Character window the live appearance + equipped items each frame.
		if (auto* sheet = m_dialogs.find_as<character_sheet_dialog>(dialog_id::character_sheet))
		{
			sheet->set_look(m_player.look());
			sheet->set_items(m_equipped_items);
			// the live banner: our character name, the real faction label (e.g. "Traveler" - no faction state yet),
			// and the current map + tile coordinates.
			sheet->set_identity(m_character, faction_label(m_player.get_faction(), true, m_player.get_engagement(),
			                                               m_player.is_criminal()));
			sheet->set_location(localized_map_name(), m_player.tile_x(), m_player.tile_y());
			character_sheet_dialog::sheet_stats sheet_stats{};
			sheet_stats.level = m_vitals.level;
			sheet_stats.exp = m_vitals.experience;
			sheet_stats.exp_next = m_vitals.experience_next;
			sheet_stats.hp = m_vitals.hp;
			sheet_stats.max_hp = m_vitals.max_hp;
			sheet_stats.mp = m_vitals.mp;
			sheet_stats.max_mp = m_vitals.max_mp;
			sheet_stats.sp = m_vitals.sp;
			sheet_stats.max_sp = m_vitals.max_sp;
			sheet_stats.attributes = m_stats.attributes;
			sheet_stats.unspent_points = m_stats.unspent_points;
			// combat-scaling inputs so the sheet can derive the potential Damage range (bare-hand/weapon roll scaled
			// by STR) and cap the STR ramp - the same formula the server rolls
			sheet_stats.stat_base = m_stats.base;
			sheet_stats.stat_cap = m_stats.cap;
			sheet_stats.hand_damage_min = m_stats.hand_damage_min;
			sheet_stats.hand_damage_max = m_stats.hand_damage_max;
			sheet_stats.str_damage_bonus_bp = m_stats.str_damage_bonus_bp;
			sheet_stats.attack_swing_ms = m_stats.attack_swing_ms;
			sheet_stats.defense_k = m_stats.defense_k;
			sheet_stats.defense_cap_pct = m_stats.defense_cap_pct;
			// FLAT DEFENCE FROM ACTIVE STATUSES. The status catalog carries the number (it is a DISPLAY copy of
			// a column the server alone applies, protocol.h status_effect_cache_row), so the sheet can fold a
			// live Defense Shield into the same total the server mitigates with instead of under-reporting for
			// the whole minute it is up. It SUMS across statuses because the server sums it; stacks multiply the
			// same way. A status the cache cannot resolve contributes nothing rather than a guess.
			int status_defense = 0;
			for (const hb::shared::net::active_status_entry& live : m_player_statuses)
			{
				if (const hb::shared::net::status_effect_cache_row* row =
				        m_context.content.status_effect_of(live.status_effect_id))
				{
					status_defense += row->defense_bonus * std::max<int>(1, live.stacks);
				}
			}
			sheet_stats.status_defense_bonus = status_defense;
			sheet->set_stats(sheet_stats);
		}
		// feed the open Level-Up window the live attributes + pool + cap each frame (staging is kept locally in the
		// dialog; a server stats_updated flows in through m_stats and re-syncs it).
		if (auto* allocate = m_dialogs.find_as<stat_allocate_dialog>(dialog_id::stat_allocate))
		{
			allocate->set_state(m_stats.attributes, m_stats.unspent_points, m_stats.cap);
		}
		// feed the open inventory window the live bag items + wearer sex each frame (it is a dialog now; its
		// double-click timer counts down in its own update via the manager).
		if (auto* inv = m_dialogs.find_as<inventory_dialog>(dialog_id::inventory))
		{
			inv->set_items(m_owned_items);
			inv->set_wearer_sex(m_player.look().sex);
		}
		// feed the open Shop window the live wallet + read-outs each frame (the stock and buy-back lists are
		// event-fed by shop_open / shop_state; affordability tints and the Repair-All total track the wallet).
		if (auto* shop = m_dialogs.find_as<shop_dialog>(dialog_id::shop))
		{
			shop->set_wearer_sex(m_player.look().sex);
			shop->set_gold(m_player_gold);
			shop->set_repair_all_cost(m_repair_all_cost);
			shop->set_skip_sell_confirm(m_context.game.shop_skip_sell_confirm);
		}
		else if (m_shop_npc_guid != 0)
		{
			// the USER closed the shop window (X / Escape / right-click): that leaves the keeper - the window
			// replaced the conversation bar, so nothing else remains to end the interaction. The server's own
			// end (range walk-off, npc_interact_end) clears m_shop_npc_guid before closing the window, so this
			// only ever fires for a local close.
			send_npc_leave_request(m_shop_npc_guid);
			m_shop_npc_guid = 0;
			m_shop_stock.clear();
			m_shop_sold.clear();
		}
		// the USER closed a STUDYING book (X / Escape / right click, or the book button): that leaves the teacher,
		// exactly as closing the shop window does (magic-shop.md 5c.1). end_spell_study still puts back a book that
		// predated the study (book_already_closed only means there is no STUDYING instance left to close; a
		// pre-existing one is re-minted regardless). Every other end - npc_interact_end, a walk out of range, an
		// item shop opening - clears m_spell_shop_npc_guid before it touches the book, so this only ever fires for
		// a local close.
		if (m_spell_shop_npc_guid != 0 && !m_dialogs.is_open(dialog_id::spell_book))
		{
			send_npc_leave_request(m_spell_shop_npc_guid);
			end_spell_study(true);
		}
		// reconcile the minimap's open/closed state with the Game "Show minimap" setting (only ever shown when the
		// map actually has minimap data). This is the single place the toggle takes effect, however it was flipped
		// (the Game tab, Ctrl+M, or a fresh map without a minimap), so all those paths stay consistent.
		const bool want_minimap = m_context.game.show_minimap && !m_minimap.is_empty();
		if (want_minimap != m_dialogs.is_open(dialog_id::minimap))
		{
			want_minimap ? m_dialogs.open(dialog_id::minimap) : m_dialogs.close(dialog_id::minimap);
		}
		// feed the minimap window the live player tile + facing each frame
		if (auto* mm = m_dialogs.find_as<minimap_dialog>(dialog_id::minimap))
		{
			mm->set_player(m_player.tile_x(), m_player.tile_y());
			mm->set_facing(static_cast<int>(m_player.facing()));
		}
		// feed the open big map the live player tile / facing / map name each frame (it draws the same LOD pyramid)
		if (auto* bm = m_dialogs.find_as<bigmap_dialog>(dialog_id::big_map))
		{
			bm->set_player(m_player.tile_x(), m_player.tile_y());
			bm->set_facing(static_cast<int>(m_player.facing()));
			bm->set_map_name(localized_map_name());
		}
		// the spawned player is a live entity: advance its animation clock so it idles like
		// any other entity. (Movement/input and the camera arrive with the full game loop.)
		m_player.advance(step_seconds);
		// swing busy window = the swing animation + a short end-of-swing recovery hold. While it runs, the swing
		// plays then holds its final frame; when it expires the player settles into the current stance's stand
		// pose (unless movement has since taken over - advance_along_path owns the moving-action reset). A new
		// swing cannot start until this clears (gated in engage_target / the queued + repeat fires below).
		m_player_flinch_seconds = std::max(0.0, m_player_flinch_seconds - step_seconds); // stagger timer (move lock)
		m_cast_lock_seconds = std::max(0.0, m_cast_lock_seconds - step_seconds); // spell cast hold (stationary lock)
		// THE WIND-UP on our own caster (spell_cast_begin -> spell_cast_resolved), and the only one there is.
		// The resolve normally ends it; this is the backstop for a cast that never resolves - a refusal, a
		// disconnect - so the caster cannot be left stuck in the charge pose with a circle burning at their
		// feet.
		if (m_server_cast_seconds > 0.0)
		{
			m_server_cast_seconds = std::max(0.0, m_server_cast_seconds - step_seconds);
			if (m_server_cast_seconds <= 0.0)
			{
				// dropped, not stopped: the circle was paced to this exact window and is finishing of its own
				// accord, and the voice plays its natural length whatever the window (spells.md 4.82), so
				// cutting either here would clip a completed wind-up
				m_charge_effect = invalid_effect_handle;
				m_charge_voice = invalid_voice_handle;
				if (!m_player_dead)
				{
					m_player.start_rest();
				}
			}
		}
		// REMOTE wind-ups, driven by spell_cast_begin: each runs for exactly the cast_ms the server named and
		// settles the caster's pose when it expires. The rune circle is paced to the same window by the effect
		// itself, so it ends on its own; this only owns the pose and the state.
		for (auto& [object_id, remote] : m_remote_entities)
		{
			if (remote.charge_seconds_left <= 0.0)
			{
				continue;
			}
			remote.charge_seconds_left = std::max(0.0, remote.charge_seconds_left - step_seconds);
			if (remote.charge_seconds_left <= 0.0 && remote.sim != nullptr && !remote.dead)
			{
				remote.sim->start_rest();
				remote.charge_effect = invalid_effect_handle; // paced to the window: it is finishing on its own
			}
		}
		// age the remembered beat schedules and retire the ones no hit can still refer to
		for (resolved_cast& cast : m_resolved_casts)
		{
			cast.age_seconds += step_seconds;
		}
		std::erase_if(m_resolved_casts, [](const resolved_cast& cast)
		{ return cast.age_seconds >= spell_cast_memory_seconds; });
		// the book's source changed - a spell was learned, or the spells cache was delivered/refreshed
		if (m_spell_book_dirty || m_context.content.generation() != m_spell_cache_generation)
		{
			m_spell_cache_generation = m_context.content.generation();
			refresh_spell_book();
		}
		m_pickup_cooldown_seconds = std::max(0.0, m_pickup_cooldown_seconds - step_seconds); // pickup anti-spam
		m_notice_seconds = std::max(0.0, m_notice_seconds - step_seconds); // action-rejection notice fade-out
		// while a button is held, the action FOLLOWS the cursor (re-selected each frame; the per-mode blocks below
		// then act). LEFT: self->pickup, enemy->attack, ground->walk. RIGHT (action-only, never moves): self->pickup,
		// enemy->stationary attack, ground->face. Right takes priority when both are down (it is the "stop/act" button).
		if (m_right_held)
		{
			update_held_right_action();
		}
		else if (m_left_held)
		{
			update_held_left_action();
		}
		if (m_pickup_held)
		{
			begin_pickup(); // self-gates on cooldown / busy; drains the tile's stack while the button is held
		}
		m_grab_anim_timer += step_seconds; // grab-hand cursor animation clock (wraps every two frame intervals)
		if (m_grab_anim_timer >= grab_anim_frame_interval * 2.0)
		{
			m_grab_anim_timer -= grab_anim_frame_interval * 2.0;
		}
		// ground-item name labels. In TOGGLE mode a clean Alt TAP (press+release with no click in between) flips
		// the labels; an Alt press that is part of a click - Alt+click to critical-attack, say - does NOT toggle,
		// so the shared Alt modifier never flips labels as a side effect. Hold mode reads alt_down live in
		// ground_names_visible(). The latch is reset outside toggle mode, so switching modes starts fresh. Alt is a
		// modifier flag (no key event), so the edges are detected here; m_alt_click_since_press is set in handle_event.
		const bool alt_now = m_context.alt_down;
		if (alt_now && !m_prev_alt_down)
		{
			m_alt_click_since_press = false; // Alt just pressed: start watching for a click during the hold
		}
		if (m_context.game.ground_names != ground_names_mode::toggle)
		{
			m_ground_names_toggled = false; // hold mode (or any non-toggle): the latch is dormant / reset
		}
		else if (!alt_now && m_prev_alt_down && !m_alt_click_since_press)
		{
			m_ground_names_toggled = !m_ground_names_toggled; // a clean Alt tap flips the labels
		}
		m_prev_alt_down = alt_now;

		// ease the vital bars toward their true fill so HP/MP/SP/hunger slide rather than snap on a hit/heal
		{
			const std::array<int, 4> cur{m_vitals.hp, m_vitals.mp, m_vitals.sp, m_vitals.hunger};
			const std::array<int, 4> max{m_vitals.max_hp, m_vitals.max_mp, m_vitals.max_sp, m_vitals.max_hunger};
			for (int i = 0; i < 4; ++i)
			{
				const double target =
					max[i] > 0 ? std::clamp(static_cast<double>(cur[i]) / max[i], 0.0, 1.0) : 0.0;
				if (m_vital_fill[i] < 0.0)
				{
					m_vital_fill[i] = target; // first frame: snap (no slide-in from empty)
				}
				else
				{
					m_vital_fill[i] += (target - m_vital_fill[i]) * std::min(1.0, step_seconds * vital_fill_ease_rate);
					if (std::abs(target - m_vital_fill[i]) < vital_fill_snap_epsilon)
					{
						m_vital_fill[i] = target; // the ease can never close the last ulp on its own
					}
				}
			}
		}
		if (m_swing_busy_seconds > 0.0)
		{
			m_swing_busy_seconds = std::max(0.0, m_swing_busy_seconds - step_seconds);
			if (m_swing_busy_seconds <= 0.0 && !m_player.is_moving())
			{
				const auto act = static_cast<game::entity_action>(m_player.action());
				// a finished swing, hit-flinch, OR pickup settles back into the stance's stand pose
				if (act == game::entity_action::attack_peace || act == game::entity_action::attack_combat ||
				    act == game::entity_action::hit || act == game::entity_action::pickup)
				{
					m_player.start_rest(); // settle into the current stance's stand pose (stance-aware)
				}
			}
		}

		// dash afterimage: while the player SLIDES in (before the down-strike frame), capture its moving pose
		// into the trail (oldest first, capped). The instant it reaches the down-strike frame - and once the
		// lunge ends - the trail COLLAPSES fast (drops its oldest sample on a quick timer) so the streak snaps
		// into the player before the recovery frames play, reading definitively rather than dimming as one.
		const auto collapse_oldest = [&]()
		{
			m_ghost_collapse_timer += step_seconds;
			if (m_ghost_collapse_timer >= ghost_collapse_interval_seconds && !m_ghost_trail.empty())
			{
				m_ghost_collapse_timer = 0.0;
				m_ghost_trail.erase(m_ghost_trail.begin());
			}
		};
		if (m_player.is_lunging() && m_player.animation_step() < dash_strike_frame)
		{
			// still sliding in (pre-strike): capture the moving pose
			m_ghost_capture_timer += step_seconds;
			m_ghost_collapse_timer = 0.0; // hold the collapse until the strike
			if (m_ghost_capture_timer >= ghost_capture_interval_seconds)
			{
				m_ghost_capture_timer = 0.0;
				const world_point p = entity_render_center(m_player, 0.0, tile_pixels);
				// only capture if the player actually moved since the last sample (so the trail spans the slide)
				const bool moved = m_ghost_trail.empty() ||
				                   std::abs(p.x - m_ghost_trail.back().world_x) > ghost_capture_min_move_pixels ||
				                   std::abs(p.y - m_ghost_trail.back().world_y) > ghost_capture_min_move_pixels;
				if (moved)
				{
					m_ghost_trail.push_back({p.x, p.y, m_player.action(), m_player.animation_frame()});
					if (m_ghost_trail.size() > ghost_max_samples)
					{
						m_ghost_trail.erase(m_ghost_trail.begin());
					}
				}
			}
		}
		else if (!m_ghost_trail.empty())
		{
			// reached the down-strike (or the lunge ended): collapse the trail fast into the player
			m_ghost_capture_timer = ghost_capture_interval_seconds; // next lunge captures immediately on start
			collapse_oldest();
		}
		// remote entities run the same clock so their slides and animations stay smooth between updates
		for (auto& remote : m_remote_entities)
		{
			remote.second.sim->advance(step_seconds);
			// a slain creature's corpse fades out once the server retired it (entity_vanished started the fade)
			if (remote.second.fade_elapsed >= 0.0)
			{
				remote.second.fade_elapsed += step_seconds;
				continue; // a corpse neither chases the swing-recovery below nor needs anything else
			}
			// An entity that finished a one-shot swing/flinch returns to standing, else it freezes on the last
			// frame until the next server update. This used to be gated on is_creature, and entity_action::hit
			// does not loop - so a remote PLAYER struck once held the flinch pose (and a swing held its last
			// frame) until they next happened to walk somewhere and stop. In a standing melee both fighters saw
			// the other locked mid-flinch for the whole fight.
			//
			// Dying is excluded while the entity is actually dead - a corpse holds its final frame until it
			// vanishes (and can_start blocks leaving dying before it finishes anyway). A REVIVED player is the
			// one case that leaves dying: entity_status_changed cleared the dead flag, and this is where the
			// body stands back up once the animation it was holding has finished.
			if (!remote.second.sim->is_moving() && remote.second.sim->action_finished())
			{
				if (remote.second.is_creature)
				{
					const auto act = static_cast<game::creature_action>(remote.second.sim->action());
					if (act == game::creature_action::attack || act == game::creature_action::hit)
					{
						remote.second.sim->start_action(
							static_cast<std::uint8_t>(game::creature_action::stand));
					}
				}
				else
				{
					const auto act = static_cast<game::entity_action>(remote.second.sim->action());
					const bool one_shot_over = act == game::entity_action::attack_peace ||
					                           act == game::entity_action::attack_combat ||
					                           act == game::entity_action::hit ||
					                           act == game::entity_action::pickup;
					const bool revived = act == game::entity_action::dying && !remote.second.dead;
					if (one_shot_over || revived)
					{
						// start_rest(), not a forced peace stand: the remote's own combat stance decides the
						// pose it settles into (entity_status_changed keeps that stance current)
						remote.second.sim->start_rest();
					}
				}
			}
		}
		// retire corpses whose fade-out has completed (separate pass: cannot erase during the range-for above)
		std::erase_if(m_remote_entities, [](const auto& entry)
		{
			return entry.second.fade_elapsed >= corpse_fade_seconds;
		});

		// fire a queued click-to-attack once the player is settled, in reach, and no longer mid-swing. This is
		// what turns "click a far/at-a-bad-moment target" into a clean swing instead of a dropped or stuttered
		// one, and what lets a chase-to-attack or a dash strike land on arrival.
		if (m_pending_attack_id != 0)
		{
			const auto found = m_remote_entities.find(m_pending_attack_id);
			if (found == m_remote_entities.end() || !attackable_target(found->second))
			{
				// target gone, dead, or no longer attackable. With force-attack a LATCH rather than a held key,
				// this no longer fires just because Ctrl came up somewhere during a four-tile approach.
				m_pending_attack_id = 0;
			}
			else
			{
				const int reach = game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(),
				                                           found->second.sim->tile_x(),
				                                           found->second.sim->tile_y());
				const int max_reach =
					(m_pending_attack_type == attack_type_critical) ? m_crit_attack_range : hand_reach_tiles;
				if (!m_player.is_moving() && m_swing_busy_seconds <= 0.0)
				{
					if (reach >= hand_reach_tiles && reach <= max_reach)
					{
						begin_attack(m_pending_attack_id, m_pending_attack_type);
						m_pending_attack_id = 0;
					}
					else if (m_path_index >= m_path.size() && !m_has_move_goal)
					{
						m_pending_attack_id = 0; // arrived as close as we could but still not in reach: give up
					}
				}
			}
		}

		// fire a queued click-to-talk once the player has walked within conversation range: send the interact
		// request and STOP walking (the player halts at speaking distance instead of crowding the NPC). The
		// pending intent self-cancels when the NPC dies, streams out, or the walk ends still out of range.
		if (m_pending_interact_id != 0)
		{
			const auto found = m_remote_entities.find(m_pending_interact_id);
			if (found == m_remote_entities.end() || !npc_interactable(found->second))
			{
				m_pending_interact_id = 0; // target gone or no longer talkable
			}
			else
			{
				const int reach = game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(),
				                                           found->second.sim->tile_x(),
				                                           found->second.sim->tile_y());
				if (!m_player.is_moving())
				{
					if (reach <= game::npc_interaction_range_tiles)
					{
						m_path.clear();
						m_path_index = 0;
						m_has_move_goal = false;
						send_npc_interact_request(m_pending_interact_id);
						m_pending_interact_id = 0;
					}
					else if (m_path_index >= m_path.size() && !m_has_move_goal)
					{
						m_pending_interact_id = 0; // walked as close as possible but still out of range: give up
					}
				}
			}
		}


		// hold-to-attack: while the left button stays down on an engaged creature, launch the next swing as soon
		// as the player is settled, in reach, and no longer mid-swing - so holding produces a steady sequence at
		// the swing cadence. m_attack_target_id is cleared on release (so a quick click lands exactly one swing,
		// via the pending fire above). Skipped while a swing is still queued so the two never double up.
		if (m_attack_target_id != 0 && m_pending_attack_id == 0)
		{
			const auto found = m_remote_entities.find(m_attack_target_id);
			if (found == m_remote_entities.end() || !attackable_target(found->second))
			{
				m_attack_target_id = 0; // target gone, dead, or no longer attackable
			}
			else
			{
				const int reach = game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(),
				                                           found->second.sim->tile_x(),
				                                           found->second.sim->tile_y());
				const int max_reach =
					(m_attack_target_type == attack_type_critical) ? m_crit_attack_range : hand_reach_tiles;
				if (reach >= hand_reach_tiles && reach <= max_reach && !m_player.is_moving() &&
				    m_swing_busy_seconds <= 0.0)
				{
					begin_attack(m_attack_target_id, m_attack_target_type);
				}
			}
		}

		// the recoil sounds already scheduled count down first, so a recoil the loop below starts begins next frame
		update_recoil_sounds(step_seconds);

		// impact-synced damage numbers: count each scheduled number down and spawn it when the swing's strike
		// lands, anchored to the target's CURRENT head (it may have shifted a tile during the wind-up)
		for (auto it = m_pending_impacts.begin(); it != m_pending_impacts.end();)
		{
			it->remaining_seconds -= step_seconds;
			if (it->remaining_seconds > 0.0)
			{
				++it;
				continue;
			}
			game::entity* target = nullptr;
			bool target_is_creature = false;
			bool target_dead = false;
			if (it->target_id == m_player.id())
			{
				target = &m_player;
				target_dead = m_player_dead;
			}
			else
			{
				const auto found = m_remote_entities.find(it->target_id);
				if (found != m_remote_entities.end())
				{
					target = found->second.sim.get();
					target_is_creature = found->second.is_creature;
					target_dead = found->second.dead;
				}
			}
			if (target != nullptr)
			{
				const world_point foot = entity_render_center(*target, 0.0, tile_pixels);
				// the KIND picks the mask: a player anchored through the creature masks fell back to a fixed
				// -32 (or measured some other creature's art), so the number appeared at a guessed height
				const double head_y = foot.y + m_hitmask.silhouette_top(*target, !target_is_creature);
				// THE TWO ANCHORS, and which kind of outcome owns each (user, 2026-09-06): above the head is
				// the DAMAGE position, and the entity's render centre is the POOL position - where the green
				// "+N" the entity_hp handler floats for the local player's own HP gains has always read. A
				// heal is a pool change, so it takes the pool anchor whoever it lands on, and a heal on an
				// ally now reads at exactly the height a heal on yourself does. Anything with a figure that
				// is not a heal - and a word like "Resisted", which reports no pool movement at all - keeps
				// the head.
				//
				// Only a heal on someone ELSE reaches this: the local player's own is drawn by the pool push
				// and never queued (see the queue site). The branch is written for the readout's KIND rather
				// than for the target, so it stays true if that ever changes.
				const double readout_y = it->is_heal ? foot.y : head_y;
				// only a blow the local player dealt or took reads out a number (see the queue site); the
				// flinch below is deliberately NOT gated, so a bystander still sees the target recoil
				if (it->show_number)
				{
					// a SPELL impact (from_spell: spell_hit.spell_id != 0) takes the spell readout - a figure in its
					// element's ink or, for a resist or an immunity, a word in the neutral ink (spells.md 4.75); a swing
					// and a status tick take the plain melee readout. The test is the flag and NEVER the element: 0 is
					// Magic now (.claude/design/plans/spells.md 4.73b), so a Magic Missile arriving as 0 would
					// otherwise read as a melee blow. It settles heals too: Heal and Great Heal both take
					// the spell readout, where Great Heal (then authored element none) used to fall through
					// to the melee one. The two draw alike - same column, anchor, "+N" and green - and the
					// anchor above is chosen ahead of the branch because it follows the readout's kind,
					// not which producer draws it.
					//
					// A LABEL or a SPLASH still opens the spell readout on its own. Neither arrives without a
					// spell today - a resist or an immunity names the spell that missed, and splash is scoped
					// to spell damage - but the melee readout knows neither a word nor a side column, so a
					// readout carrying one must never fall through to it and lose it silently.
					if (it->from_spell || it->splash || !it->label.empty())
					{
						spawn_spell_number(it->target_id, it->amount, foot.x, readout_y, it->from_spell,
						                   it->element, it->label, it->is_heal, it->splash);
					}
					else
					{
						spawn_damage_number(it->target_id, it->amount, foot.x, readout_y, it->is_heal);
					}
				}
				// flinch: the struck target plays its hit animation at the impact - but NEVER a DEAD target, so a
				// killing blow's own dying pose holds (can_start also refuses a hit mid-dying, but a corpse whose
				// death animation has finished must not twitch when the delayed number lands). For a surviving
				// local player it also stops any swing + locks movement until the flinch finishes. A spell that
				// did no DAMAGE clears `flinch` at the producer - a resist, an immunity, a heal, or a landed
				// status-only payload - because nothing hurt the target, so nothing staggers them.
				if (!target_dead && it->flinch)
				{
					if (target_is_creature)
					{
						target->start_action(static_cast<std::uint8_t>(game::creature_action::hit));
					}
					else if (target->start_action(static_cast<std::uint8_t>(game::entity_action::hit)) &&
					         target == &m_player)
					{
						m_player_flinch_seconds = m_player.action_duration(m_player.action());
						m_swing_busy_seconds = m_player_flinch_seconds; // also blocks attacks during the flinch
					}
					// ...and its sounds restart with it: a spell's recoil schedules the thud and the voice, and any recoil
					// drops what the target's previous one had still to play (restart_recoil_sounds).
					restart_recoil_sounds(*target, target_is_creature, it->hit_sounds);
				}
			}
			it = m_pending_impacts.erase(it);
		}
		update_damage_numbers(step_seconds); // age + retire the floating combat numbers
		// THE STATUS KEY AUDIT, gated on the content cache having been rebuilt since the last one. That is one
		// integer compare in the steady state and a full pass only when the status catalogue actually
		// changes - the world-enter handshake, a live push, or the startup disk load. It sits here, next to
		// the code that consumes those keys, rather than at world entry: the handshake answer and the enter
		// response arrive in the same burst and their order is the server's business, so anything keyed to
		// entry would be racing the delivery it depends on.
		if (m_status_key_audit_generation != m_context.content.generation())
		{
			audit_status_key_bindings();
		}
		// THE STATUS BODY OVERLAYS' FADES (spells.md 4.47). Advanced here rather than in build_draw_items
		// because a fade is state and the draw list is not: it must keep running for an entity whose tint is
		// already gone, so the ebb finishes, and it must run exactly once per frame however many passes read
		// the list. Every entity is stepped, not just the tinted ones - an entity with no status is the case
		// that costs a single float compare and then resets itself to "never had one".
		for (auto& remote : m_remote_entities)
		{
			// ONE CALL PER LAYER (status_body_layer, spells.md 4.76): the winning treatment, then the veil over it
			advance_status_overlay(remote.second.statuses, remote.second.statuses_revision,
			                       remote.second.statuses_received_at, status_body_layer::treatment, remote.second.dead,
			                       remote.second.status_fade, step_seconds);
			advance_status_overlay(remote.second.statuses, remote.second.statuses_revision,
			                       remote.second.statuses_received_at, status_body_layer::veil, remote.second.dead,
			                       remote.second.status_veil_fade, step_seconds);
		}
		// THE AGENT PREVIEW REPLACES the local body's own resolution while one is held, and only the local
		// body's - every remote entity above still reads the server's list. It is not merged with the real
		// statuses because a preview exists precisely for a status that has no server row to merge with.
		// Releasing it (an empty name) drops straight back to the ordinary call, and the fade's held colour
		// carries the ebb off, so a preview leaves exactly the way a real status does.
		//
		// IT REPLACES ONE LAYER - the one the previewed record resolves on - and the other keeps reading the
		// server's list, so a previewed Invisibility can be looked at over a real Berserk, which is the pairing
		// 4.76 is about.
		for (const status_body_layer layer : {status_body_layer::treatment, status_body_layer::veil})
		{
			status_overlay_fade& fade =
				layer == status_body_layer::veil ? m_player_status_veil_fade : m_player_status_fade;
#ifdef DEF_CLAUDE_TESTING
			if (m_agent_preview_overlay != nullptr && m_agent_preview_overlay->layer() == layer)
			{
				advance_status_preview(fade, step_seconds);
				continue;
			}
#endif
			advance_status_overlay(m_player_statuses, m_player_statuses_revision, m_player_statuses_received_at,
			                       layer, m_player_dead, fade, step_seconds);
		}
		// count down the brief "Shadows: <mode>" label shown after the 'o' toggle
		if (m_shadow_label_seconds > 0.0)
		{
			m_shadow_label_seconds = std::max(0.0, m_shadow_label_seconds - step_seconds);
		}
#ifdef DEF_CLAUDE_TESTING
		// apply the dev view-state the Settings Debug tab and the keyboard shortcuts drive (one source of truth in
		// game_settings): the camera zoom, the free-cam detach/attach, and the minimap LOD. The screen owns the
		// actual camera + minimap, so any change to the live setting is applied here, exactly once.
		if (std::abs(m_context.game.debug_camera_zoom - m_camera_zoom) > 0.001f)
		{
			apply_camera_zoom(m_context.game.debug_camera_zoom);
		}
		if (m_context.game.debug_free_cam != m_free_cam)
		{
			m_free_cam = m_context.game.debug_free_cam;
			if (m_free_cam)
			{
				m_camera.set_free_position(m_camera.center_x(), m_camera.center_y());
			}
			else
			{
				m_camera.follow(m_player);
			}
		}
		if (!m_minimap.is_empty() && m_context.game.debug_minimap_zoom != static_cast<int>(m_minimap.zoom()))
		{
			m_minimap.set_zoom(static_cast<minimap_zoom>(std::clamp(m_context.game.debug_minimap_zoom, 0, 2)));
			m_context.game.debug_minimap_zoom = static_cast<int>(m_minimap.zoom()); // reconcile to the applied mode
		}
#endif
		// Neither a pre-spawn failure nor a post-spawn drop has anything left to simulate: the world/warp/
		// click-to-move updates below all assume a live connection and an entered player.
		if (m_phase == phase::failed || m_phase == phase::disconnected)
		{
			return;
		}

		// teleport fade: drive the transition. At the fade-out midpoint (full black) the map is switched
		// (apply_warp); the fade-in then reveals the new map. Movement is locked while fading (the movement
		// blocks below and issue_move_to gate on m_warp_fade), so the player stays put for the whole teleport.
		if (m_warp_fade == warp_fade::out)
		{
			m_warp_fade_seconds += step_seconds;
			if (m_warp_fade_seconds >= warp_fade_out_seconds)
			{
				apply_warp(m_pending_warp); // swap maps hidden behind full black
				m_warp_fade = warp_fade::in;
				m_warp_fade_seconds = 0.0;
			}
		}
		else if (m_warp_fade == warp_fade::in)
		{
			m_warp_fade_seconds += step_seconds;
			if (m_warp_fade_seconds >= warp_fade_in_seconds)
			{
				m_warp_fade = warp_fade::none;
			}
		}

		// click-to-move: walk the planned path one tile per step, and while the button is held re-path
		// toward the cursor each interval; right-hold keeps the facing aimed at the cursor (throttled).
		// Skipped entirely while a teleport fade is playing - the player is locked in place.
		if (m_phase == phase::entered && m_warp_fade == warp_fade::none)
		{
			advance_along_path();

			// continuous move while the LEFT button is held - but a held right button (a stop command) wins,
			// so we never re-issue movement while the player is being told to stop/turn.
			if (m_mouse_held && !m_right_held)
			{
				m_repath_timer_seconds += step_seconds;
				if (m_repath_timer_seconds >= repath_interval_seconds)
				{
					m_repath_timer_seconds = 0.0;
					// MIRRORED FIRST, THEN COMPARED. The held drag is the second half of player intent, so
					// Illusion Movement applies here too - but m_move_goal holds the tile the player is
					// actually WALKING to, which is already the mirrored one. Comparing the raw cursor
					// against it would differ on every tick under the status and re-path continuously.
					const game::tile_coord cursor =
						illusion_mirror_goal(tile_at_screen(m_context.mouse_x, m_context.mouse_y));
					// reuse the current path when the goal tile is unchanged (cheap; the full prefix-splice
					// optimization is deferred - see decisions.md)
					if (!m_has_move_goal || cursor.x != m_move_goal.x || cursor.y != m_move_goal.y)
					{
						issue_move_to(cursor.x, cursor.y);
					}
				}
			}

			// right-hold turns to face the cursor, but ONLY while stopped and NOT engaging a target (a right-hold
			// on a creature is a stationary attack, which faces the target itself). A held right button during a
			// walk halts it (advance_along_path) and the turn happens after the player has come to rest.
			if (m_right_held && !m_player.is_moving() && m_attack_target_id == 0)
			{
				m_facing_timer_seconds += step_seconds;
				if (m_facing_timer_seconds >= facing_throttle_seconds)
				{
					m_facing_timer_seconds = 0.0;
					face_cursor(m_context.mouse_x, m_context.mouse_y);
				}
			}
		}
	}

	void in_game_screen::poll_network()
	{
		// probe the world server's clock + round-trip latency while connected. Sent here (per frame, just before
		// the flush below) so the request goes out this frame and its reply is read next frame - decoupled from
		// the 60Hz sim that used to gate it. m_server_time_sent_at both gates the re-probe and times the
		// round-trip (token 0 = no probe yet, so fire immediately).
		if (m_connection.is_established()
		    && (m_server_time_token == 0
		        || std::chrono::duration<double>(std::chrono::steady_clock::now() - m_server_time_sent_at).count()
		               >= server_time_probe_interval_seconds))
		{
			++m_server_time_token;
			hb::shared::net::server_time_request request;
			request.client_token = m_server_time_token;
			m_connection.queue(request.serialize());
			m_server_time_sent_at = std::chrono::steady_clock::now();
		}

		std::vector<hb::shared::net::message> received;
		const bool alive = m_connection.pump(received);
		// a teleport swap just completed (apply_warp): replay the new map's AOI that was buffered during the
		// fade-out, by prepending it ahead of this pump's fresh messages so it flows through the same handlers
		// below (in chronological order: the buffered streams first, then anything newer this frame).
		if (m_warp_replay_ready)
		{
			received.insert(received.begin(), m_warp_aoi_buffer.begin(), m_warp_aoi_buffer.end());
			m_warp_aoi_buffer.clear();
			m_warp_replay_ready = false;
		}
		for (const auto& incoming : received)
		{
			const auto id = hb::shared::net::peek_message_id(incoming);
			// content cache (.claude/design/plans/partial/cache-system.md): the world-enter handshake answer arrives during the
			// loading screen; a cache_update is a live server push while in-world. Applying it re-parses the loc_*
			// blobs into the shared localization table, so item/map/creature names re-localize on the next frame
			// (every render site resolves through m_context.content.localization()). Handled in any phase.
			if (id == hb::shared::net::message_id::cache_sync_response)
			{
				if (const auto response = hb::shared::net::cache_sync_response::deserialize(incoming))
				{
					m_context.content.apply(*response);
				}
				continue;
			}
			if (id == hb::shared::net::message_id::cache_update)
			{
				if (const auto update = hb::shared::net::cache_update::deserialize(incoming))
				{
					m_context.content.apply(*update);
				}
				continue;
			}
			// THE SPELL BOOK ARRIVES IN THE ENTRY BURST. The server queues one spell_learned per known spell
			// in the SAME flush as world_enter_response, so this is handled in any phase, ahead of the
			// connecting branch below - which consumes and discards everything that is not the enter
			// response. A handler that scanned for the enter response first would throw the whole book away
			// and the character would look as though it had learned nothing.
			//
			// It is ADDITIVE and never revokes (4.17): there is no "book cleared" signal because learning is
			// permanent. Learned is not the same as castable - castability is derived (learned AND the INT
			// requirement still met) and a spell whose requirement lapsed is still sent and still learned.
			if (id == hb::shared::net::message_id::spell_learned)
			{
				if (const auto learned = hb::shared::net::spell_learned::deserialize(incoming))
				{
					if (static_cast<hb::shared::game::spell_learn_result>(learned->result) ==
					    hb::shared::game::spell_learn_result::learned)
					{
						if (m_learned_spells.insert(learned->spell_id).second)
						{
							m_spell_book_dirty = true;
							// a studying book's auto-advance rule fires on THIS trigger only (magic-shop.md
							// 5c.1) - never on the stats_updated / inventory_update refreshes below, which set
							// m_spell_book_dirty through the same flag but must not page the book on their own
							m_spell_study_advance_pending = true;
						}
					}
#ifdef DEF_CLAUDE_TESTING
					journal_record(journal_channel::state_player, "spell_learned", [&](journal_fields& fields)
					{
						fields.add("spell", learned->spell_id)
							.add("result", static_cast<int>(learned->result))
							.add("known", m_learned_spells.size());
					});
#endif
					// THE ANSWER TO A LEARN WE ASKED FOR is spoken - learned or the refusal's reason - and nothing else
					// is: the entry burst and any other grant arrive with no request pending and stay silent. Matched
					// on the pending id rather than on an open study, because a learn asked for out of range is
					// answered npc_interact_end FIRST, so the study is already gone when its refusal lands.
					if (m_pending_learn_spell_id != 0 && learned->spell_id == m_pending_learn_spell_id)
					{
						m_pending_learn_spell_id = 0;
						announce_spell_learn_result(learned->spell_id,
						                            static_cast<hb::shared::game::spell_learn_result>(learned->result));
					}
				}
				continue;
			}
			if (m_phase == phase::connecting)
			{
				const auto spawn = hb::shared::net::world_enter_response::deserialize(incoming);
				if (!spawn.has_value())
				{
					continue;
				}
				if (spawn->result == hb::shared::net::world_enter_result::ok)
				{
					apply_spawn(*spawn);
				}
				else
				{
					hb::log::warning("world entry denied (result {})", static_cast<int>(spawn->result));
					mark_enter_failed();
				}
				continue;
			}
			if (m_phase == phase::entered)
			{
				// a teleport fade-out is playing: the new map's AOI streams in early (right after the world_warp).
				// buffer it and replay it through THESE SAME handlers right after the midpoint swap (apply_warp sets
				// m_warp_replay_ready, drained above), so the OLD map's objects stay visible until full black AND the
				// NEW map's streams survive the clear-on-swap. all other messages (movement, combat, vitals, the warp
				// itself, the clock, inventory) apply live.
				if (m_warp_fade == warp_fade::out && id && is_streamed_aoi(*id))
				{
					m_warp_aoi_buffer.push_back(incoming);
					continue;
				}
				// A teleport is under way (fade-out OR fade-in): drop movement reconciliation. begin_warp already
				// cleared the predicted path + in-flight step count, and apply_warp snaps us to the server's
				// authoritative destination at full black - so a move_reject/move_confirm arriving mid-fade refers to
				// a pre-warp step that no longer exists. Letting a move_reject through would call reconcile_reject and
				// SNAP the visible player to that stale tile ON THE OLD MAP, before the screen is black - the exact
				// "position moved before the fade midpoint" glitch. Every visible position change must wait for the
				// full-black midpoint (apply_warp), so these are discarded rather than applied or replayed.
				if (m_warp_fade != warp_fade::none &&
				    (id == hb::shared::net::message_id::move_confirm ||
				     id == hb::shared::net::message_id::move_reject))
				{
					continue;
				}
				// reconcile predicted movement against the server's verdict
				if (id == hb::shared::net::message_id::move_confirm)
				{
					if (m_unconfirmed_moves > 0)
					{
						--m_unconfirmed_moves; // the prediction held; retire one in-flight step
					}
				}
				else if (id == hb::shared::net::message_id::move_reject)
				{
					if (const auto reject = hb::shared::net::move_reject::deserialize(incoming))
					{
						reconcile_reject(reject->x, reject->y, reject->direction, reject->reason);
					}
				}
				// remote entities streamed from the server's interest area
				else if (id == hb::shared::net::message_id::entity_appeared)
				{
					if (const auto appeared = hb::shared::net::entity_appeared::deserialize(incoming))
					{
						const bool is_creature = appeared->kind == hb::shared::net::entity_kind::creature;
						remote_entity& remote = m_remote_entities[appeared->object_id];
						remote.is_creature = is_creature;
						if (is_creature)
						{
							// build the right shared subclass for this art (amphis -> amphis, else creature)
							remote.sim = game::make_entity(m_context.entity_registry, appeared->display_id);
							// key its animation clock to the real per-action frame counts of its pak, so
							// frame_index strides by the true sheet width (else the facing is wrong)
							m_context.creatures.configure_entity(*remote.sim);
							// NOTE: the attack ANIMATION keeps its authored speed - a slow creature must not
							// stretch its swing to fill the gap. The DELAY BETWEEN strikes is the creature's
							// ATime (attack_delay_ms), enforced server-side as the strike cadence, so a slow
							// monster swings normally then waits. (attack_delay_ms is streamed but unused here.)
							// a fresh creature already stands (action index 0); no appearance to apply
						}
						else
						{
							auto player = std::make_unique<game::player>();
							player->look() = appeared->look;
							player->start_action(game::entity_action::stand_peace);
							remote.sim = std::move(player);
							remote.worn = worn_to_panel_items(appeared->worn); // seed the worn-overlay cache
						}
						remote.display_name = appeared->name;      // the player's name (empty for creatures)
						remote.creature_id = appeared->creature_id; // creatures: keys the localized name in the cache
						remote.sim->set_id(appeared->object_id);
						remote.sim->set_tile(static_cast<std::int16_t>(appeared->x),
						                     static_cast<std::int16_t>(appeared->y));
						remote.sim->set_direction(appeared->direction);
						// identity for relationship() (nameplate color + cursor). faction + invulnerable live on
						// every entity; engagement + criminal are player-only (set on the player subclass).
						remote.sim->set_faction(static_cast<game::faction>(appeared->faction));
						remote.sim->set_invulnerable(appeared->invulnerable != 0);
						if (!is_creature)
						{
							auto* remote_player = static_cast<game::player*>(remote.sim.get());
							remote_player->set_engagement(static_cast<game::engagement>(appeared->engagement));
							remote_player->set_criminal_count(appeared->criminal_count);
						}
						// streamed in as a corpse (killed player awaiting revive, or a lingering creature body): flag
						// it dead and hold the dying pose, so an observer arriving after the killing blow sees a body,
						// not a standing entity - and a later entity_vanished fades the corpse instead of popping it.
						if (appeared->dead != 0)
						{
							remote.dead = true;
							remote.sim->start_action(is_creature
							                             ? static_cast<std::uint8_t>(game::creature_action::dying)
							                             : static_cast<std::uint8_t>(game::entity_action::dying));
						}
						hb::log::info("remote {} appeared: object {} (display {}) at ({},{})",
						              is_creature ? "creature" : "player", appeared->object_id,
						              appeared->display_id, appeared->x, appeared->y);
#ifdef DEF_CLAUDE_TESTING
						journal_record(journal_channel::state_entity, "entity_appeared", [&](journal_fields& fields)
						{
							fields.add("object_id", appeared->object_id)
								.add("kind", is_creature ? "creature" : "player")
								.add("display_id", appeared->display_id)
								.add("name", remote.display_name)
								.add("creature_id", remote.creature_id)
								.add("x", appeared->x)
								.add("y", appeared->y)
								.add("dead", appeared->dead != 0);
						});
#endif
					}
				}
				else if (id == hb::shared::net::message_id::entity_moved)
				{
					if (const auto moved = hb::shared::net::entity_moved::deserialize(incoming))
					{
						const auto found = m_remote_entities.find(moved->object_id);
						if (found != m_remote_entities.end())
						{
							found->second.sim->slide_to(static_cast<std::int16_t>(moved->x),
							                            static_cast<std::int16_t>(moved->y),
							                            static_cast<game::direction>(moved->direction),
							                            moved->running != 0);
							hb::log::debug("remote entity moved: object {} -> ({},{})", moved->object_id,
							               moved->x, moved->y);
#ifdef DEF_CLAUDE_TESTING
							journal_entity_moved(moved->object_id, moved->x, moved->y, moved->running != 0);
#endif
						}
					}
				}
				else if (id == hb::shared::net::message_id::entity_vanished)
				{
					if (const auto vanished = hb::shared::net::entity_vanished::deserialize(incoming))
					{
						const auto found = m_remote_entities.find(vanished->object_id);
						if (found != m_remote_entities.end() && found->second.dead &&
						    found->second.fade_elapsed < 0.0)
						{
							// a slain creature or player the server is retiring: fade the corpse out (update()
							// removes it when the fade completes) rather than popping it instantly
							found->second.fade_elapsed = 0.0;
							hb::log::info("remote entity {} retired (corpse fading)", vanished->object_id);
#ifdef DEF_CLAUDE_TESTING
							journal_record(journal_channel::state_entity, "entity_left", [&](journal_fields& fields)
							{
								fields.add("object_id", vanished->object_id).add("reason", "retired");
							});
#endif
						}
						else
						{
							// a live entity that simply left our interest area: drop it at once (no death fade).
							// Its footstep watch rides on the entity, so it goes with it - and so does its rune
							// circle, which would otherwise burn on the ground it left (IS-0011's rule, applied
							// to a caster who walks out of view mid-wind-up).
							if (found != m_remote_entities.end())
							{
								end_remote_charge(found->second);
							}
							m_remote_entities.erase(vanished->object_id);
							hb::log::info("remote entity vanished: object {}", vanished->object_id);
#ifdef DEF_CLAUDE_TESTING
							journal_record(journal_channel::state_entity, "entity_left", [&](journal_fields& fields)
							{
								fields.add("object_id", vanished->object_id).add("reason", "out_of_view");
							});
#endif
						}
					}
				}
				else if (id == hb::shared::net::message_id::entity_stopped)
				{
					if (const auto stopped = hb::shared::net::entity_stopped::deserialize(incoming))
					{
						const auto found = m_remote_entities.find(stopped->object_id);
						if (found != m_remote_entities.end())
						{
							found->second.sim->start_rest(); // movement ended: leave the walk animation
							hb::log::debug("remote entity stopped: object {}", stopped->object_id);
#ifdef DEF_CLAUDE_TESTING
							journal_entity_stopped(stopped->object_id, found->second.sim->tile_x(),
							                       found->second.sim->tile_y());
#endif
						}
					}
				}
				else if (id == hb::shared::net::message_id::entity_facing_changed)
				{
					// An entity turned IN PLACE. It is deliberately NOT entity_moved with an unchanged tile:
					// set_direction touches the facing and nothing else, so no walk animation starts and the
					// render slide of an entity still gliding into its tile is left running untouched.
					//
					// Not a streamed-AOI message (is_streamed_aoi): a turn is harmless applied live during a
					// teleport fade - the old map's entities are dropped at the swap anyway - and keeping it out
					// of the replay buffer means a facing echo can never land AFTER apply_warp and overwrite the
					// authoritative facing the warp just seated.
					if (const auto turned = hb::shared::net::entity_facing_changed::deserialize(incoming))
					{
						const bool is_self = turned->object_id == m_player.id();
						if (is_self)
						{
							// Our own turn, corrected. Adopted only while we are NOT driving the facing
							// ourselves: a held right button re-asserts a new facing up to ten times a second
							// and every echo of ours arrives a round trip late, so applying them mid-sweep
							// would fight the local prediction and read as a stutter. On release the echoes
							// still in flight apply in order and the last one - the server's truth - wins.
							if (!m_right_held)
							{
								m_player.set_direction(turned->direction);
							}
						}
						else if (const auto found = m_remote_entities.find(turned->object_id);
						         found != m_remote_entities.end())
						{
							found->second.sim->set_direction(turned->direction);
						}
						hb::log::debug("entity {} turned to face {}", turned->object_id,
						               static_cast<int>(turned->direction));
#ifdef DEF_CLAUDE_TESTING
						journal_entity_facing(turned->object_id, turned->direction, is_self);
#endif
					}
				}
				else if (id == hb::shared::net::message_id::entity_equipment_updated)
				{
					if (const auto changed = hb::shared::net::entity_equipment_updated::deserialize(incoming))
					{
						// a visible player equipped/unequipped: override its cached worn overlay (full replace)
						const auto found = m_remote_entities.find(changed->object_id);
						if (found != m_remote_entities.end())
						{
							found->second.worn = worn_to_panel_items(changed->worn);
							hb::log::debug("remote entity {} equipment updated ({} worn)", changed->object_id,
							               changed->worn.size());
#ifdef DEF_CLAUDE_TESTING
							journal_entity_equipment(changed->object_id, changed->worn.size());
#endif
						}
					}
				}
				else if (id == hb::shared::net::message_id::entity_status_changed)
				{
					// A visible entity's MUTABLE identity or combat stance moved after it was streamed in.
					// entity_appeared carried these same fields ONCE, at first sighting, and there was no
					// update channel at all - so a player who went criminal mid-fight kept the nameplate colour
					// they appeared with on every observer already watching them, a drawn weapon looked
					// unchanged, and a REVIVE was broadcast nowhere, leaving a revived player a corpse on every
					// other screen for the rest of the session. The whole mutable set arrives each time, so
					// applying it is an assignment rather than a merge and cannot desync.
					if (const auto status = hb::shared::net::entity_status_changed::deserialize(incoming))
					{
						const bool is_self = status->object_id == m_player.id();
						game::entity* subject = nullptr;
						remote_entity* remote = nullptr;
						if (is_self)
						{
							subject = &m_player;
						}
						else
						{
							const auto found = m_remote_entities.find(status->object_id);
							if (found != m_remote_entities.end())
							{
								remote = &found->second;
								subject = found->second.sim.get();
							}
						}
						if (subject != nullptr)
						{
							subject->set_faction(static_cast<game::faction>(status->faction));
							// engagement + criminal are player-only state; a creature carries neither, and
							// flattening one as a player would be the identity bug this whole pass exists to
							// remove. is_self is always a player.
							if (is_self || (remote != nullptr && !remote->is_creature))
							{
								auto& as_player = static_cast<game::player&>(*subject);
								as_player.set_engagement(static_cast<game::engagement>(status->engagement));
								as_player.set_criminal_count(status->criminal_count);
								// the peace/combat POSE (not the engagement flag - two different things called
								// "stance" here). set_combat_stance is mid-slide safe: it swaps the stand/walk
								// variant without restarting the gait, so a stance flip mid-walk does not hitch.
								const bool combat = status->combat_stance != 0;
								if (as_player.is_combat_stance() != combat)
								{
									as_player.set_combat_stance(combat);
								}
							}
							// DEAD / REVIVED. For a remote this is the only channel that carries either: an
							// observer who missed the killing attack_event never learned the player died, and
							// nothing at all announced a revive.
							const bool now_dead = status->dead != 0;
							if (remote != nullptr && now_dead != remote->dead)
							{
								remote->dead = now_dead;
								if (now_dead)
								{
									remote->fade_elapsed = -1.0; // a fresh body: not retired, so not fading
									subject->start_action(
										remote->is_creature
											? static_cast<std::uint8_t>(game::creature_action::dying)
											: static_cast<std::uint8_t>(game::entity_action::dying));
								}
								else
								{
									// revived: stop any corpse fade and stand the body back up. start_rest is
									// refused while the dying one-shot is still playing (can_start locks it),
									// and update()'s settle pass picks it up the frame that animation ends.
									remote->fade_elapsed = -1.0;
									subject->start_rest();
								}
							}
							else if (is_self && now_dead != m_player_dead)
							{
								// OUR OWN LIVE/DEAD STATE, AND IT IS AUTHORITATIVE IN BOTH DIRECTIONS NOW.
								// Death already was (the killing attack_event usually beats this here, and
								// mark_local_player_dead is idempotent). Revival was NOT: it was inferred from
								// the warp home, on the reasoning that the only way back up was the Revive
								// button. Resurrection broke that - it stands the target up WHERE THEY FELL,
								// with no warp at all - so the revived player kept the "You have died" window
								// over an hp bar that showed them alive, with nothing left to clear it.
								//
								// The message needed no change: revive_player_in_place already broadcasts this
								// status to the subject as well as to observers.
								if (now_dead)
								{
									mark_local_player_dead();
								}
								else if (m_warp_fade == warp_fade::none)
								{
									// NOT DURING A WARP, and that is what keeps the Revive button's path
									// exactly as it was: revive_player clears `dead`, warps, and only then
									// broadcasts, so this status lands mid-fade. Standing the body up here
									// would pop it upright before the screen went black - the glitch begin_warp
									// exists to avoid - and apply_warp clears the flag at the midpoint anyway,
									// so skipping it here loses nothing.
									mark_local_player_revived();
								}
							}
						}
#ifdef DEF_CLAUDE_TESTING
						journal_entity_status(*status, is_self);
#endif
					}
				}
				else if (id == hb::shared::net::message_id::attack_event)
				{
					if (const auto event = hb::shared::net::attack_event::deserialize(incoming))
					{
						// locate the attacker + target among the local player and the streamed remotes
						const auto find_remote = [&](std::uint32_t obj_id) -> remote_entity*
						{
							const auto found = m_remote_entities.find(obj_id);
							return found != m_remote_entities.end() ? &found->second : nullptr;
						};
						remote_entity* attacker_remote =
							event->attacker_id != m_player.id() ? find_remote(event->attacker_id) : nullptr;
						game::entity* attacker =
							event->attacker_id == m_player.id()
								? &m_player
								: (attacker_remote != nullptr ? attacker_remote->sim.get() : nullptr);
						remote_entity* target_remote =
							event->target_id != m_player.id() ? find_remote(event->target_id) : nullptr;
						game::entity* target =
							event->target_id == m_player.id()
								? &m_player
								: (target_remote != nullptr ? target_remote->sim.get() : nullptr);

						// play the attacker's swing - but NOT for the local player, whose swing was already
						// predicted on the click (re-triggering it would stutter the in-flight animation). Face the
						// attacker at its target so the swing points the right way, then play the kind-appropriate
						// swing: a creature plays its attack action; a remote PLAYER plays the combat swing (or the
						// restrained peace pose when the blow did no damage). A CRITICAL renders as a plain swing -
						// it is a basic swing with extra reach (the future visual difference is added particles). A
						// remote DASH is inferred from this event's attack_type (its lunge slide + ghost trail) and
						// is the PvP slice's job, when a second client can verify it; for now it shows as the
						// streamed step plus this swing.
						if (attacker != nullptr && event->attacker_id != m_player.id())
						{
							if (target != nullptr)
							{
								const game::direction face = game::direction_from_delta(
									target->tile_x() - attacker->tile_x(), target->tile_y() - attacker->tile_y());
								attacker->set_direction(static_cast<std::uint8_t>(face));
							}
							if (attacker_remote != nullptr && attacker_remote->is_creature)
							{
								attacker->start_action(static_cast<std::uint8_t>(game::creature_action::attack));
							}
							else
							{
								// the pose comes from the event's STANCE, not from whether the blow landed. The
								// two are different questions and the protocol says so outright: a combat swing
								// in a no-damage zone also reports hit 0, and that one is a real swing - it used
								// to play the restrained peace bow, so every miss looked like a peace attack.
								const bool combat_swing = event->stance == stance_combat;
								if (attacker_remote != nullptr && !attacker_remote->is_creature)
								{
									// and it is authoritative for the attacker's stance, so the pose they SETTLE
									// into after the swing matches the one they swung in
									auto& as_player = static_cast<game::player&>(*attacker);
									if (as_player.is_combat_stance() != combat_swing)
									{
										as_player.set_combat_stance(combat_swing);
									}
								}
								attacker->start_action(static_cast<std::uint8_t>(
									combat_swing ? game::entity_action::attack_combat
									             : game::entity_action::attack_peace));
							}
						}

						// the swing, the impact and the victim's voice - all bound in data, all positional so
						// the mixer pans them against the camera-centre listener
						play_attack_sounds(*event, attacker, target, attacker_remote, target_remote);

						// floating damage number on a landed hit - but scheduled to appear when the swing's
						// strike lands (a fraction of the attacker's attack-animation duration), not at the
						// swing's first frame, so the number reads as the blow connecting. update() spawns it.
						//
						// The number is shown ONLY when the local player is dealing or receiving the blow.
						// attack_event reaches uninvolved bystanders on purpose (they need the swing, the
						// sounds and the death), so without this test a passer-by read out the whole damage
						// log of a fight they are not in - creature vs creature, or a guard killing someone
						// across the square. The impact is still QUEUED for those fights, because the same
						// queue plays the target's flinch; only the readout is withheld.
						if (event->hit != 0 && event->damage > 0 && target != nullptr)
						{
							const bool local_is_involved = event->attacker_id == m_player.id() ||
							                               event->target_id == m_player.id();
							const double swing_duration =
								attacker != nullptr ? attacker->action_duration(attacker->action()) : 0.0;
							m_pending_impacts.push_back({event->target_id, event->damage,
							                             attack_impact_fraction * swing_duration,
							                             local_is_involved});
						}

						// killed: the target plays its dying animation. A creature is flagged dead so its corpse
						// fades (rather than pops) when the server retires it via entity_vanished; a remote PLAYER
						// likewise plays + holds the dying pose (it stays streamed as a corpse until it revives).
						// The LOCAL player's death opens the revive flow (immovable + the "You have died" window).
						if (event->killed != 0 && target != nullptr)
						{
							if (event->target_id == m_player.id())
							{
								mark_local_player_dead();
								play_sound_at(m_player, sound_bindings::character(
									sound_bindings::character_sound::dying, m_player.look().sex));
							}
							else if (target_remote != nullptr)
							{
								target_remote->dead = true;
								target->start_action(target_remote->is_creature
								                         ? static_cast<std::uint8_t>(game::creature_action::dying)
								                         : static_cast<std::uint8_t>(game::entity_action::dying));
								// the death cry: a creature's own, or the player voice for its sex
								if (target_remote->is_creature)
								{
									play_creature_sound(*target_remote, sound_bindings::creature_sound::dying);
								}
								else
								{
									play_sound_at(*target, sound_bindings::character(
										sound_bindings::character_sound::dying, target->look().sex));
								}
							}
						}
#ifdef DEF_CLAUDE_TESTING
						journal_attack_event(*event);
#endif
					}
				}
				// --- spells (protocol.h 0x00BB-0x00BF; spell_learned is handled above, in any phase) --------
				else if (id == hb::shared::net::message_id::spell_cast_begin)
				{
					if (const auto begin = hb::shared::net::spell_cast_begin::deserialize(incoming))
					{
						handle_spell_cast_begin(*begin);
					}
				}
				else if (id == hb::shared::net::message_id::spell_cast_cancelled)
				{
					if (const auto cancelled = hb::shared::net::spell_cast_cancelled::deserialize(incoming))
					{
						handle_spell_cast_cancelled(*cancelled);
					}
				}
				else if (id == hb::shared::net::message_id::spell_cast_resolved)
				{
					if (const auto resolved = hb::shared::net::spell_cast_resolved::deserialize(incoming))
					{
						handle_spell_cast_resolved(*resolved);
					}
				}
				else if (id == hb::shared::net::message_id::spell_hit)
				{
					if (const auto hit = hb::shared::net::spell_hit::deserialize(incoming))
					{
						handle_spell_hit(*hit);
					}
				}
				else if (id == hb::shared::net::message_id::entity_status_effects)
				{
					if (const auto statuses = hb::shared::net::entity_status_effects::deserialize(incoming))
					{
						handle_status_effects(*statuses);
					}
				}
				else if (id == hb::shared::net::message_id::entity_hp)
				{
					// A vitals push for the local player OR, now that the server broadcasts it, for a visible
					// remote. The local player's drives the HUD bar and the floating heal number; a remote's is
					// RECORDED on the entity and nothing more - 1999 drew no bar over another character's head
					// and damage numbers were the whole feedback, so this is state for the journal (and for
					// whatever reads HP next), never new chrome.
					if (const auto hp = hb::shared::net::entity_hp::deserialize(incoming))
					{
						if (hp->object_id != m_player.id())
						{
							const auto found = m_remote_entities.find(hp->object_id);
							if (found != m_remote_entities.end())
							{
								found->second.hp = hp->hp;
								found->second.max_hp = hp->max_hp;
#ifdef DEF_CLAUDE_TESTING
								journal_entity_hp(hp->object_id, hp->hp, hp->max_hp);
#endif
							}
						}
						else
						{
							const int prev_hp = m_vitals.hp;
							m_vitals.hp = hp->hp;
							m_vitals.max_hp = hp->max_hp;
							// an HP GAIN (regen tick, drunk potion, or a heal cast on us) floats a green "+N" up
							// from the player - the same style as damage numbers, at the POOL anchor (the render
							// centre) rather than over the head, which is the damage anchor.
							//
							// THIS IS THE LOCAL PLAYER'S ONLY HEAL READOUT. A spell heal landing on us used to
							// draw a second, identical figure over the head from the spell path as well (user,
							// 2026-09-06: "healing produces two identical numbers"); handle_spell_hit now stands
							// that one down for a heal whose target is us, precisely because this fires for the
							// same gain. It has to be this one that survives: regen and potions send no
							// spell_hit, so this is the only path that covers every HP gain there is.
							//
							// Guard prev > 0 so a respawn (0 -> full) does not spew one.
							// (The lateral x jitter this used to carry is gone: overlapping readouts now spill
							// UPWARD as a column like every other stack, which is the decided behaviour, and a
							// sideways scatter fought it by moving the number off the character it belonged to.)
							if (hp->hp > prev_hp && prev_hp > 0)
							{
								const world_point foot = entity_render_center(m_player, 0.0, tile_pixels);
								spawn_damage_number(m_player.id(), hp->hp - prev_hp, foot.x, foot.y, true);
							}
							// defensive: an hp update that drops us to 0 also opens the revive flow (the killing
							// attack_event is the usual trigger; this covers a death that arrives without one).
							if (hp->hp <= 0)
							{
								mark_local_player_dead();
							}
						}
					}
				}
				else if (id == hb::shared::net::message_id::vitals_update)
				{
					// the player's stamina + hunger changed (running spends SP; eating restores hunger). No other
					// message carries these incrementally, so mirror them here and let the HUD bars ease over.
					if (const auto v = hb::shared::net::vitals_update::deserialize(incoming))
					{
						m_vitals.mp = v->mp;
						m_vitals.max_mp = v->max_mp;
						m_vitals.sp = v->sp;
						m_vitals.max_sp = v->max_sp;
						m_vitals.hunger = v->hunger;
						m_vitals.max_hunger = v->max_hunger;
					}
				}
				else if (id == hb::shared::net::message_id::entity_experience)
				{
					// the player's level/experience changed (a kill granted exp, possibly a level-up). The exp bar
					// reads experience/experience_next directly; a level-up also carries the recomputed vital pools
					// (the maxes grow with level) which arrive full-healed, so refresh all of them here.
					if (const auto xp = hb::shared::net::entity_experience::deserialize(incoming))
					{
						if (xp->object_id == m_player.id())
						{
							const int new_level = static_cast<int>(xp->level);
							if (m_vitals.level > 0 && new_level > m_vitals.level)
							{
								// the local player gained a level: play the one-shot level-up burst at their feet
								const double px = m_player.tile_x() * tile_pixels + tile_pixels / 2.0;
								const double py = m_player.tile_y() * tile_pixels + tile_pixels / 2.0;
								m_effects.spawn_once("player_levelup", px, py, m_context.target, m_context.archives);
								// the level-up sting, plus the character's own cheer (the original layered both)
								m_context.audio.play(sound_bindings::event("stat_gain"));
								play_sound_at(m_player, sound_bindings::character(
									sound_bindings::character_sound::cheer, m_player.look().sex));
							}
							m_vitals.level = new_level;
							m_vitals.experience = xp->experience;
							m_vitals.experience_next = xp->experience_next;
							m_vitals.hp = xp->hp;
							m_vitals.max_hp = xp->max_hp;
							m_vitals.mp = xp->mp;
							m_vitals.max_mp = xp->max_mp;
							m_vitals.sp = xp->sp;
							m_vitals.max_sp = xp->max_sp;
						}
					}
				}
				else if (id == hb::shared::net::message_id::stats_updated)
				{
					// authoritative progression state, pushed after a level-up (new points + bigger pools) or an
					// allocate attempt (accepted -> new stats; rejected -> unchanged). Adopt it wholesale: it re-syncs
					// the Character sheet's attributes + unspent count and the vital pools (the open Level-Up window
					// reads m_stats each frame, so a rejected batch reverts and an accepted one shows the new totals).
					if (const auto update = hb::shared::net::stats_updated::deserialize(incoming))
					{
						bool attributes_moved = false;
						for (std::size_t i = 0; i < m_stats.attributes.size(); ++i)
						{
							const int value = static_cast<int>(update->stats[i]);
							attributes_moved = attributes_moved || m_stats.attributes[i] != value;
							m_stats.attributes[i] = value;
						}
						// THE BOOK'S TOOLTIPS QUOTE RANGES COMPUTED FROM THESE (build_spell_book_rows, spells.md 4.74), so a
						// spent point re-binds them - but only on a real change, because a rebuild drops the book's hover and
						// a level-up that moved only the point pool has nothing new to quote.
						if (attributes_moved)
						{
							m_spell_book_dirty = true;
						}
						m_stats.unspent_points = static_cast<int>(update->unspent_stat_points);
						m_vitals.hp = update->hp;
						m_vitals.max_hp = update->max_hp;
						m_vitals.mp = update->mp;
						m_vitals.max_mp = update->max_mp;
						m_vitals.sp = update->sp;
						m_vitals.max_sp = update->max_sp;
					}
				}
				else if (id == hb::shared::net::message_id::object_appeared)
				{
					// a static map object entered our interest area (server-streamed); store it for drawing
					if (const auto appeared = hb::shared::net::object_appeared::deserialize(incoming))
					{
						m_map_objects[appeared->object_id] =
							map_object{appeared->display_id, appeared->x, appeared->y};
					}
				}
				else if (id == hb::shared::net::message_id::object_vanished)
				{
					if (const auto vanished = hb::shared::net::object_vanished::deserialize(incoming))
					{
						m_map_objects.erase(vanished->object_id);
					}
				}
				else if (id == hb::shared::net::message_id::world_clock)
				{
					// the server's day-night clock. This is a periodic CORRECTION, not the animation: the
					// push cadence is a fixed few seconds regardless of how long the configured day is, so
					// assigning t here stepped the whole sky and left it still in between. update() walks t
					// every frame at the current phase's rate; this folds each push into that.
					if (const auto clock = hb::shared::net::world_clock::deserialize(incoming))
					{
						apply_world_clock(clock->time_scaled, clock->day_seconds, clock->night_seconds);
					}
				}
				else if (id == hb::shared::net::message_id::map_weather)
				{
					// a map's sky levels. This push can name a map we have not switched TO yet - it rides the
					// same flush as world_warp/world_enter_response, and m_map_name only catches up at the warp
					// fade's midpoint (apply_warp) or after apply_spawn - so every push is cached per map name
					// regardless of match; apply_warp/apply_spawn pull the destination's entry once the name
					// actually changes. Applied immediately too when it already matches, for the ordinary
					// (non-warp) case of the server changing the current map's weather live.
					if (const auto weather = hb::shared::net::map_weather::deserialize(incoming))
					{
						m_pending_weather_by_map[weather->map_name] = {weather->clouds, weather->weather};
						if (weather->map_name == m_map_name)
						{
							constexpr double level_scale_max = 255.0;
							m_sky_clouds01 = weather->clouds / level_scale_max;
							m_sky_weather01 = weather->weather / level_scale_max;
						}
					}
				}
				else if (id == hb::shared::net::message_id::ground_item_appeared)
				{
					// an item lying on the ground entered our interest area: track it (the renderer draws the top
					// of each tile's stack; begin_pickup grabs the top)
					if (const auto appeared = hb::shared::net::ground_item_appeared::deserialize(incoming))
					{
						ground_item gi;
						const hb::shared::net::item_cache_row* def = m_context.content.item_of(static_cast<std::uint16_t>(appeared->item_id)); // display_id + name are definitional (items cache)
						gi.display_id = def != nullptr ? def->display_id : 0;
						gi.tile_x = appeared->x;
						gi.tile_y = appeared->y;
						gi.z = appeared->z;
						gi.item_id = appeared->item_id;
						gi.owner_id = appeared->owner_id;
						gi.owner_protect_until = appeared->owner_protect_until;
						gi.quantity = appeared->quantity;
						gi.item_name = def != nullptr ? def->item_name : std::string{};
						m_ground_items[appeared->ground_instance_id] = std::move(gi);
					}
				}
				else if (id == hb::shared::net::message_id::ground_item_vanished)
				{
					if (const auto vanished = hb::shared::net::ground_item_vanished::deserialize(incoming))
					{
						m_ground_items.erase(vanished->ground_instance_id);
					}
				}
				else if (id == hb::shared::net::message_id::ground_field_appeared)
				{
					// one burning cell of a persistent hazard - placed just now, or streamed in already alight
					if (const auto appeared = hb::shared::net::ground_field_appeared::deserialize(incoming))
					{
						handle_ground_field_appeared(*appeared);
					}
				}
				else if (id == hb::shared::net::message_id::ground_field_vanished)
				{
					if (const auto vanished = hb::shared::net::ground_field_vanished::deserialize(incoming))
					{
						handle_ground_field_vanished(*vanished);
					}
				}
				else if (id == hb::shared::net::message_id::action_notice)
				{
					// a brief reason an action was rejected (drop onto a full tile, full bag, not-your-loot, ...)
					if (const auto notice = hb::shared::net::action_notice::deserialize(incoming))
					{
						const auto code = static_cast<hb::shared::net::notice_code>(notice->code);
						apply_cast_notice(code);
						show_notice(code);
					}
				}
				else if (id == hb::shared::net::message_id::resurrect_offer)
				{
					// someone cast Resurrection on our corpse: the question goes on OUR screen and nobody
					// else's, and the answer is ours (spells.md 4.50 item 8)
					if (const auto offer = hb::shared::net::resurrect_offer::deserialize(incoming))
					{
						handle_resurrect_offer(*offer);
					}
				}
				else if (id == hb::shared::net::message_id::spell_scan_result)
				{
					// the Scan answer, to the CASTER alone: a snapshot of the target's pools, composed here
					// from a lang.json template because the values ride and the sentence does not (4.60)
					if (const auto result = hb::shared::net::spell_scan_result::deserialize(incoming))
					{
						handle_spell_scan_result(*result);
					}
				}
				else if (id == hb::shared::net::message_id::world_warp)
				{
					// the server teleported us to another map: play the fade transition (the map switch
					// happens at full black, mid-fade), rather than snapping instantly
					if (const auto warp = hb::shared::net::world_warp::deserialize(incoming))
					{
						begin_warp(*warp);
					}
				}
				else if (id == hb::shared::net::message_id::teleport_tile_appeared)
				{
					// a teleport tile entered our interest area (server-authoritative; we only mark it)
					if (const auto appeared = hb::shared::net::teleport_tile_appeared::deserialize(incoming))
					{
						m_teleport_tiles.insert(pack_tile(appeared->x, appeared->y));
					}
				}
				else if (id == hb::shared::net::message_id::teleport_tile_vanished)
				{
					if (const auto vanished = hb::shared::net::teleport_tile_vanished::deserialize(incoming))
					{
						m_teleport_tiles.erase(pack_tile(vanished->x, vanished->y));
					}
				}
				else if (id == hb::shared::net::message_id::server_time_response)
				{
					// world-server clock + latency: store the server time + when we synced (the System tab
					// extrapolates a live value); if the token matches our last probe, record the round-trip.
					if (const auto reply = hb::shared::net::server_time_response::deserialize(incoming))
					{
						const auto reply_at = std::chrono::steady_clock::now();
						m_context.session.has_server_time = true;
						m_context.session.server_unix_seconds = reply->unix_seconds;
						m_context.session.server_synced_at = reply_at;
						if (reply->client_token == m_server_time_token)
						{
							m_context.session.has_server_ping = true;
							m_context.session.server_ping_ms =
								std::chrono::duration<double, std::milli>(reply_at - m_server_time_sent_at).count();
						}
					}
				}
				else if (id == hb::shared::net::message_id::inventory_update)
				{
					// the character's full owned-item snapshot: rebuild the bag view wholesale. Only the
					// inventory-located items free-float on the panel (worn / storage items are tracked elsewhere
					// later); each carries the server-resolved display_id the panel renders by.
					if (const auto update = hb::shared::net::inventory_update::deserialize(incoming))
					{
						m_owned_items.clear();
						m_equipped_items.clear();
						for (const auto& owned : update->items)
						{
							// the wire carries only per-instance state; resolve the DEFINITION (display/enum/effect +
							// the raw item + effect names) from the items cache by item_id (.claude/design/plans/partial/cache-system.md).
							// The tooltip localizes name/description/effect through loc_item/loc_effect at render, so
							// panel_item.name stays the RAW internal name (the localization key + fallback).
							const hb::shared::net::item_cache_row* def =
								m_context.content.item_of(static_cast<std::uint16_t>(owned.item_id));
							panel_item entry;
							entry.guid = owned.guid;
							entry.item_id = static_cast<int>(owned.item_id);
							entry.location = owned.location;
							entry.pos_x = owned.pos_x;
							entry.pos_y = owned.pos_y;
							entry.pos_z = owned.pos_z;
							entry.quantity = static_cast<int>(owned.quantity);
							// per-instance wear rides the wire (.claude/design/plans/completed/shop-dialog.md): 0 of a positive max =
							// broken (red icon, equip/use blocked, repairable at a blacksmith)
							entry.current_durability = static_cast<int>(owned.current_durability);
							entry.max_durability = static_cast<int>(owned.max_durability);
							if (def != nullptr)
							{
								apply_item_definition(entry, *def);
							}
							else
							{
								// a cache miss (fetch failure, or an item authored after the last sync): render a
								// placeholder icon with no tooltip metadata rather than crash. The hash handshake
								// normally keeps the cache current, so this is rare.
								hb::log::warning("inventory: item_id {} not in the items cache (placeholder)",
								                 owned.item_id);
							}
							// the description is resolved from loc_item at render (no interim wire placeholder now
							// that the loc cache is delivered); leave it empty as the fallback.
							entry.description.clear();
							if (owned.location == static_cast<std::uint8_t>(game::item_location::equipped))
							{
								m_equipped_items.push_back(std::move(entry));
							}
							else if (owned.location == static_cast<std::uint8_t>(game::item_location::inventory))
							{
								m_owned_items.push_back(std::move(entry));
							}
						}
						hb::log::info("inventory: received {} item(s) ({} in bag, {} equipped)",
						              update->items.size(), m_owned_items.size(), m_equipped_items.size());
						// gold and wear only ever change through a snapshot: refresh the shop wallet read-outs
						// and re-resolve the repair slot so an open shop tracks the new truth
						refresh_shop_wallet();
						if (auto* shop = m_dialogs.find_as<shop_dialog>(dialog_id::shop))
						{
							shop->refresh_repair_slot();
						}
						// a studying book colours its prices against this wallet: a learn's debit (sent BEFORE its
						// spell_learned) or any other gold move re-judges every unknown row on the next update
						if (m_spell_shop_npc_guid != 0)
						{
							m_spell_book_dirty = true;
						}
					}
				}
				else if (id == hb::shared::net::message_id::npc_interact_open)
				{
					// an NPC interaction opened: the server rolled the greeting; everything displayable
					// resolves from the dialogue cache by id (.claude/design/decisions/npc-dialogue.md)
					if (const auto open = hb::shared::net::npc_interact_open::deserialize(incoming))
					{
						hb::log::info("npc talk: opened with npc {} (greeting {})", open->npc_guid,
						              open->greeting_id);
						// the bar needs the creature TEMPLATE id (its cache key) - read it off the streamed remote
						if (const auto remote = m_remote_entities.find(open->npc_guid);
						    remote != m_remote_entities.end())
						{
							m_npc_bar.open_menu(open->npc_guid, remote->second.creature_id, open->greeting_id);
						}
					}
				}
				else if (id == hb::shared::net::message_id::npc_talk_state)
				{
					// the conversation moved to a talk node (tree entry or a branch)
					if (const auto state = hb::shared::net::npc_talk_state::deserialize(incoming))
					{
						hb::log::info("npc talk: npc {} at node {}", state->npc_guid, state->node_id);
						m_npc_bar.show_node(state->npc_guid, state->node_id);
					}
				}
				else if (id == hb::shared::net::message_id::npc_interact_end)
				{
					// the conversation is over (leave acknowledged, a close choice, or a server force-end)
					if (const auto end = hb::shared::net::npc_interact_end::deserialize(incoming))
					{
						hb::log::info("npc talk: ended with npc {}", end->npc_guid);
						if (m_npc_bar.active() && m_npc_bar.npc_guid() == end->npc_guid)
						{
							m_npc_bar.close();
						}
						// an open shop lives inside the interaction: ending it closes the window too
						if (m_shop_npc_guid == end->npc_guid)
						{
							m_shop_npc_guid = 0;
							m_shop_stock.clear();
							m_shop_sold.clear();
							m_dialogs.close(dialog_id::shop);
						}
						// ...and so does a study (magic-shop.md 5c.1): the book returns to what it was - a walk out of
						// range arrives here too, since the server answers it with npc_interact_end
						if (m_spell_shop_npc_guid == end->npc_guid)
						{
							end_spell_study(false);
						}
					}
				}
				else if (id == hb::shared::net::message_id::spell_shop_open)
				{
					// the picked Spell Shop offering was honoured: the player's own book opens STUDYING with the
					// teacher's list (.claude/design/plans/completed/magic-shop.md sect. 5c.1)
					if (const auto open = hb::shared::net::spell_shop_open::deserialize(incoming))
					{
						begin_spell_study(*open);
					}
				}
				else if (id == hb::shared::net::message_id::shop_open)
				{
					// the picked Shop offering was honoured: open the window with the shop's tabs, wares, and
					// the character's buy-back pool (.claude/design/plans/completed/shop-dialog.md, phase 3)
					if (const auto open = hb::shared::net::shop_open::deserialize(incoming))
					{
						// ONE SHOP AT A TIME INSIDE AN INTERACTION: the server closed a running study when it opened
						// this shop, so the book goes back to what it was before the study began
						end_spell_study(false);
						m_shop_npc_guid = open->npc_guid;
						m_shop_stock.assign(open->stock.begin(), open->stock.end());
						m_shop_sold.assign(open->sold.begin(), open->sold.end());
						// the window replaces the conversation bar (the bar's plate would cover the window's
						// bottom tab strip); closing the window leaves the keeper, like the bar's Leave
						if (m_npc_bar.active() && m_npc_bar.npc_guid() == open->npc_guid)
						{
							m_npc_bar.close();
						}
						if (!m_dialogs.is_open(dialog_id::shop))
						{
							m_dialogs.open(dialog_id::shop);
						}
						if (auto* shop = m_dialogs.find_as<shop_dialog>(dialog_id::shop))
						{
							shop->set_capabilities(open->can_buy != 0, open->can_sell != 0, open->can_repair != 0);
						}
						refresh_shop_lists();
						hb::log::info("shop: opened shop {} at npc {} ({} ware(s), {} buy-back row(s))",
						              open->shop_id, open->npc_guid, open->stock.size(), open->sold.size());
					}
				}
				else if (id == hb::shared::net::message_id::chat_message)
				{
					// a broadcast line, OUR OWN INCLUDED - the client never echoes locally, so this is the
					// single path every message renders through (.claude/design/plans/completed/chat_system.md)
					if (const auto line = hb::shared::net::chat_message::deserialize(incoming))
					{
						m_chat.receive(*line);
					}
				}
				else if (id == hb::shared::net::message_id::chat_rejected)
				{
					// the line WE sent was refused, and this says why - to the speaker only, never broadcast.
					// The log renders it as a muted notice; see chat_overlay::reject for why every reason is
					// shown even when the client believed it had already prevented that one.
					if (const auto notice = hb::shared::net::chat_rejected::deserialize(incoming))
					{
						m_chat.reject(notice->reason);
					}
				}
				else if (id == hb::shared::net::message_id::shop_state)
				{
					// the buy-back pool changed (a sell / buy-back landed): adopt the new list; the item and
					// gold moves themselves arrive on the accompanying inventory_update
					if (const auto state = hb::shared::net::shop_state::deserialize(incoming))
					{
						if (m_shop_npc_guid == state->npc_guid)
						{
							m_shop_sold.assign(state->sold.begin(), state->sold.end());
							refresh_shop_lists();
						}
					}
				}
#ifdef DEF_CLAUDE_TESTING
				else if (id == hb::shared::net::message_id::creature_spawn_region)
				{
					// DEBUG: a creature spawn region for the tint overlay (home anchor + spawn rectangle)
					if (const auto region = hb::shared::net::creature_spawn_region::deserialize(incoming))
					{
						m_creature_spawns.push_back({region->anchor_x, region->anchor_y, region->rect_x,
						                             region->rect_y, region->rect_w, region->rect_h});
					}
				}
#endif
			}
		}
#ifdef DEF_CLAUDE_TESTING
		// ONE place catches every path that can move a stat (entry, entity_hp, vitals_update,
		// entity_experience, an accepted allocate) instead of four hand-maintained emission sites
		journal_stat_deltas();
#endif
		if (!alive && m_phase == phase::connecting)
		{
			hb::log::warning("world connection dropped before entry");
			mark_enter_failed();
		}
		// The entered case (mid-warp included - a warp never changes m_phase away from entered, so this
		// catches a drop during the fade exactly like an ordinary one). Self-guarding: mark_connection_lost
		// moves m_phase off `entered`, so a connection that stays dead (it always does; nothing reconnects)
		// cannot re-fire this on a later frame.
		else if (!alive && m_phase == phase::entered)
		{
			mark_connection_lost();
		}
	}

	void in_game_screen::render(renderer& target)
	{
#ifdef DEF_CLAUDE_TESTING
		[[maybe_unused]] const auto render_start = std::chrono::steady_clock::now();
#endif
		// real time since the last render, for the camera's framerate-independent eased follow. Clamped so
		// a stall (debugger break, window drag) does not fling the view across the map in one frame.
		const auto render_time = std::chrono::steady_clock::now();
		double frame_seconds = m_has_render_time
		                           ? std::chrono::duration<double>(render_time - m_last_render_time).count()
		                           : 0.0;
		frame_seconds = std::min(frame_seconds, 0.1);
		m_last_render_time = render_time;
		m_has_render_time = true;
		update_fps_counter(frame_seconds);

		target.clear(m_phase == phase::entered ? world_void_color : background_color);
		font& body = m_context.font_regular;

		if (m_phase == phase::entered)
		{
			[[maybe_unused]] std::size_t tiles_drawn = 0;

#ifdef DEF_CLAUDE_TESTING
			if (m_context.game.debug_overview)
			{
				// the whole map zoomed to fit - a perf stress view; the entity and grid are skipped
				tiles_drawn = draw_map_overview(target);
			}
			else
#endif
			{
				// advance the eased follow: it tracks the player's interpolated position (or the free-cam
				// position when detached). extra_seconds samples sub-frame motion; frame_seconds (computed
				// at the top of render) sets the framerate-independent ease rate.
				const double extra_seconds = m_context.interpolation_alpha * simulation_step_seconds;
				m_camera.update(extra_seconds, frame_seconds);

				// Draw the scrolling world into an off-screen layer on the crisp integer grid, then
				// composite it shifted by the camera's sub-pixel remainder: smooth scrolling at ANY refresh
				// rate, crisp at a standstill (the remainder is 0 when the followed player is still). The UI
				// below draws straight to the window - never through this layer, or it would soften.
				target.begin_world_layer(m_camera.view_width(), m_camera.view_height());
				target.clear(world_void_color);

				// layer order: ground tiles -> [object shadows] -> objects + characters.
				if (m_map_ready)
				{
					tiles_drawn = draw_map(target);
				}
#ifdef DEF_CLAUDE_TESTING
				if (m_map_ready && m_context.game.debug_path)
				{
					draw_path_debug(target); // planned-path overlay sits on the ground, beneath objects
				}
				if (m_map_ready && m_context.game.debug_tints)
				{
					draw_tile_tints(target); // teleport/object/non-walkable tints, on the ground beneath objects
				}
#endif
				// the rain's ground SPLASHES lie at TILE LEVEL: ripples and specks draw over the bare
				// ground but BEFORE the objects/entities below, so the world occludes them and the light
				// layer shades them. The falling STREAKS are NOT drawn here - draw_world_sprites below
				// interleaves each one by its own impact tile, so a drop in front of a prop draws over
				// it and one behind is occluded (set_view_origin stays current for that pass too).
				m_weather.set_view_origin(m_camera.to_world_x(0), m_camera.to_world_y(0));
				m_weather.draw_ground_splashes(target);
				// Objects, the player, and other entities all draw in ONE depth-sorted pass (by tile y, then
				// x) so nearer-the-camera (greater y, then greater x) draws on top - the original's row-major
				// object order. Every caster's projected shadow lands FIRST as one ground-decal field (a
				// deliberate departure from the original's interleaved shadow-then-sprite order: a nearer
				// caster's band must never paint over a spell burst's glow), then the sprites draw over it.
				// effects + spell projectiles are depth-sorted INTO this pass (interleaved with objects/entities
				// by their tile), so they occlude and are occluded correctly instead of drawing as a flat overlay.
				// THE LIGHT FIELD is built HERE, before a single sprite goes down, and that ordering IS the
				// feature. The light layer below cannot answer "how lit is this spot" - it is a texture
				// composited over a finished frame, so it only ever scales pixels that are already drawn and
				// has no idea what stands where. Asking the question BEFORE the world draws is what will let
				// each sprite take the light at its own position and depth rather than the whole frame taking
				// one wash.
				//
				// Every value it accumulates is computed ONCE, here, and the light layer below is handed the
				// same locals rather than recomputing them. That is deliberate: the field and the layer are two
				// resolutions of ONE illumination, and the moment either derives its own numbers they can drift
				// apart and a sprite starts disagreeing with the ground beneath it.
				const double sky_keep = 1.0 - m_weather.ambient_gloom();
				const color sun_fill = m_light.sun_fill_color(sky_keep);
				const color moon_fill = m_light.moon_fill_color(sky_keep);
				const color focus_light = m_light.focus_light_color();
				const world_point focus_center = entity_render_center(m_player, extra_seconds, tile_pixels);
				// EVERY emitter is declared to the controller first, and BOTH consumers read that one list -
				// the field here, the light layer below. Before this each light was drawn wherever its own
				// feature happened to live, which is why the exemptions ended up enforced by draw order and
				// why every new emitter arrived with its own compositing rules.
				m_lights.begin_frame();
				m_lights.push({.shape = light_shape::fill, .tint = sun_fill});
				m_lights.push({.shape = light_shape::fill, .tint = moon_fill});
				// The player's focus light is ARTIFICIAL, so it is the one emitter that obeys none of the
				// physical rules - and those exemptions are DECLARED here rather than implied by where it
				// happens to be drawn. That is the entire reason the flags exist.
				m_lights.push({.world_x = focus_center.x,
				               .world_y = focus_center.y,
				               .shape = light_shape::radial,
				               .radius = light_focus_radius,
				               .radius_y = light_focus_radius_y,
				               .tint = focus_light,
				               .produces_shadows = false,
				               .occludable = false,
				               .weather_dimmed = false,
				               .hard_edged = false});
				gather_object_lights();
				// the SAME interpolated instant the bugs are drawn at (build_draw_items gets extra_seconds
				// too) - fireflies::evaluate is pure so both passes can land on the same bug, and that only
				// holds if both pass the same time. They did not, and the glow trailed the bug by an
				// interpolation step every frame.
				gather_firefly_lights(extra_seconds);
				// A TREATED BODY'S OWN LIGHT - berserk shining through the night. Declared here with every other
				// emitter so the light layer below draws it like a lamp (see gather_status_lights).
				gather_status_lights(extra_seconds);
				// THE WEATHER'S LIGHTNING STRIKE. Procedural geometry with no sheet, so it authors its light
				// rather than deriving it (.claude/design/effects.md 10c) - and current_flash_light already hands over
				// the world spot, the ground ellipse and the flash envelope, so the emitter is just a
				// restatement of what the strike already knows. This is the "lightning wash" the reset took
				// (.claude/design/plans/partial/lighting-rework.md 1a), back as a contributor to the one field.
				if (const auto flash = m_weather.current_flash_light(); flash.strength > 0.0)
				{
					const int strike_row = static_cast<int>(std::floor(flash.world_y / tile_pixels));
					const int strike_column = static_cast<int>(std::floor(flash.world_x / tile_pixels));
					const std::span<const world_point> channel = m_weather.strike_path();
					const double strike_height = strike_height_of(channel);
					// THE WORLD FLASHES. The broad half of a strike: everything around it lifts for an instant,
					// with real height behind it so the flash throws long shadows away from where it lands and
					// the shadow arbitration does not skip it for having none.
					light_emitter wash;
					wash.world_x = flash.world_x;
					wash.world_y = flash.world_y;
					wash.height = strike_height;
					wash.depth_tile_y = strike_row;
					wash.depth_tile_x = strike_column;
					wash.shape = light_shape::radial;
					wash.radius = flash.radius_x;
					wash.radius_y = flash.radius_y; // the strike authors its own ellipse; do not re-derive it
					wash.tint = lightning_strike_tint;
					wash.intensity = static_cast<float>(flash.strength * lightning_wash_gain);
					m_lights.push(wash);
					// AND THE BOLT ITSELF, which is what the wash alone was missing: a strike with no channel in
					// it is a white flash with no cause, and read exactly that way (user).
					//
					// THERE IS NO ART HERE, and none is needed. A lightning channel IS light - so declaring the
					// path twice, once wide and soft and once narrow and fierce, gets the glow AND the white-hot
					// core out of the same pass that already draws a spell's bolt. The alternative was a bespoke
					// ribbon draw for the one emitter in the game that has no sheet, which is the shape of thing
					// .claude/design/plans/partial/lighting-rework.md 1a exists to stop.
					if (channel.size() >= 2)
					{
						light_emitter glow;
						glow.world_x = flash.world_x;
						glow.world_y = flash.world_y;
						// NO height here, unlike the wash. It was set and never read: `height` is consumed by
						// the shadow arbitration (which skips anything that is not light_shape::radial), by the
						// visible-source bloom (which needs visible_source, false for both channel emitters),
						// and by nothing else - and draw_channel_light works purely from the path's own points.
						// The core below copies this emitter wholesale, so the dead store was two.
						glow.depth_tile_y = strike_row;
						glow.depth_tile_x = strike_column;
						glow.shape = light_shape::path;
						glow.radius = lightning_channel_glow_half_width;
						glow.tint = lightning_strike_tint;
						glow.intensity = static_cast<float>(flash.strength * lightning_channel_glow_gain);
						m_lights.set_path(glow, channel);
						m_lights.push(glow);
						// the core rides the SAME points - it is the same bolt seen at its centre, not a second
						// one, so any drift between the two would show as a glow with its bolt beside it
						light_emitter core = glow;
						core.radius = lightning_channel_core_half_width;
						core.intensity = static_cast<float>(flash.strength * lightning_channel_core_gain);
						m_lights.set_path(core, channel);
						m_lights.push(core);
					}
				}
				// EFFECT LIGHTS, through the same contract. A fireball declares an emitter and the pass below
				// draws it exactly as it draws a lamp - beam and field tiers, the isometric ground ellipse,
				// and a claim on nearby casters' shadows so a burst swings them away from itself while it
				// burns. That is the entire re-authoring the reset was for (.claude/design/plans/partial/lighting-rework.md
				// 1a): no effect-specific draw tier, no atlas, no per-effect compositing rules.
				// Nothing lights yet - every catalogue entry had its light block stripped when the old
				// implementation was retired (.claude/design/effects.md 11), so this reads what re-authoring puts
				// back. The PATH is what lands here; the DATA is the next step.
				// the lit count is TALLIED HERE, where each effect is being asked for its light anyway, so the
				// perf overlay can report the frame's load without paying to re-derive it (see draw_perf_overlay).
				// The tally is a TESTING capability and now compiles out with its reader: it was a plain member
				// written unconditionally while the only thing that ever read it sat inside this guard.
#ifdef DEF_CLAUDE_TESTING
				m_last_lit_effects = 0;
#endif
				for (std::size_t index = 0; index < m_effects.world_sprite_count(); ++index)
				{
					light_emitter emitter;
					if (m_effects.world_sprite_light(index, emitter))
					{
						m_lights.push(emitter);
#ifdef DEF_CLAUDE_TESTING
						++m_last_lit_effects;
#endif
					}
				}
				// the same for a live SPELL layer: spell_player owns its own instances, and its layers are
				// what a cast actually puts on screen
				for (std::size_t index = 0; index < m_spells.world_sprite_count(); ++index)
				{
					light_emitter emitter;
					if (m_spells.world_sprite_light(index, emitter))
					{
						// A BOLT LIGHTS ALONG ITS CHANNEL. Its points go into the controller's shared buffer and
						// the emitter carries a window onto them, so it stays a value the depth sort can move.
						// set_path before push - push copies.
						if (const std::span<const world_point> path = m_spells.world_sprite_path(index);
						    !path.empty())
						{
							m_lights.set_path(emitter, path);
						}
						m_lights.push(emitter);
#ifdef DEF_CLAUDE_TESTING
						++m_last_lit_effects;
#endif
					}
				}
				m_lights.finish();
				// (the emitter COUNT is no longer snapshotted here: m_lights still holds this frame's list when
				// the perf overlay draws, so the overlay reads m_lights.count() straight rather than a copy that
				// could quietly stop matching)

				// WHERE THE CLOUD DECK'S SHADOW LANDS. The same similar-triangles rule every object shadow
				// uses, with the cloud layer's altitude instead of a lamp post's - so this costs one projection
				// rather than a system. Sampled at the view centre because a cloud deck is one flat layer:
				// per-cluster projection would have clouds on opposite sides of the screen disagreeing about
				// where the sun is, which is only true for a light much closer than the sun.
				//
				// COMPUTED ONCE, here, because two passes need it and they MUST agree: a shaft has to come down
				// into the patch its own gap left unshaded. It was the same calculation written twice, 260 lines
				// apart under two names, with the requirement stated in a comment and enforced by nothing.
				const world_point deck_centre{m_camera.to_world_x(m_camera.view_width() / 2),
				                              m_camera.to_world_y(m_camera.view_height() / 2)};
				const shadow_projection deck = m_light.projection_at(deck_centre.x, deck_centre.y);
				const auto deck_offset_x =
					static_cast<float>(deck.x_per_height * weather_system::cloud_altitude_pixels());
				const auto deck_offset_y =
					static_cast<float>(deck.y_per_height * weather_system::cloud_altitude_pixels());

#ifdef DEF_CLAUDE_TESTING
				// THE FIELD IS A DEBUG INSTRUMENT AND NOTHING ELSE. Its one reader is the "light at player"
				// read-out, so building it in a shipping client walked every emitter, every frame, to answer a
				// question nobody was asking - and the project rule is that testing capabilities compile out
				// entirely. Guarded here rather than deleted because the read-out it feeds is the only way to
				// tell "the lamp is working" from "the lamp is a bug" without a screenshot and a pixel probe.
				m_light_field.begin(m_camera.to_world_x(0), m_camera.to_world_y(0), m_camera.view_width(),
				                    m_camera.view_height());
				for (const light_emitter& emitter : m_lights.emitters())
				{
					// intensity folds into the tint here rather than riding as a separate term: both the
					// field's screen accumulation and the layer's premultiplied blends read colour only, so
					// carrying it any further would just be two places to forget it
					if (emitter.shape == light_shape::fill)
					{
						m_light_field.add_fill(scaled_tint(emitter.tint, pool_intensity(emitter)));
					}
					else if (emitter.shape == light_shape::path)
					{
						// A PATH HAS NO CENTRE, so the radial sampler cannot describe it - fed through it, a
						// bolt would report as a small disc at the impact and the read-out would say the
						// opposite of what the layer draws. The field is vestigial (its only consumer is the
						// debug read-out, see .claude/design/plans/partial/lighting-rework.md 1c), so it abstains rather than
						// gaining a distance-to-segment sampler it has no reader for.
						continue;
					}
					else
					{
						// the field takes the SAME two tiers, at the SAME RADIAL shapes, the layer will draw
						// this emitter with: ground_light_for resolves the pair once and both consumers read
						// its answer, so neither can invent its own falloff. A sprite standing in the beam has
						// to read as standing in the beam.
						//
						// WHAT IT DOES NOT TAKE, stated because the sentence above claimed the whole draw and
						// only ever covered the falloff. add_radial samples an ellipse and nothing else, so a
						// coned fitting reports its full pool all the way round while the layer masks it to a
						// wedge: the angular term the mask multiplies in - full inside the solid angle,
						// smoothstepped across the rim, zero past it - has no counterpart here at all. And it
						// takes ONE pass' tint where the layer draws field_passes/beam_passes of them, so an
						// overdriven emitter reads dimmer here than it is drawn.
						// Neither is closed because the field is vestigial (see above): both would be
						// light_field changes made for one debug read-out. A reader who needs the number to be
						// exact needs to know that; a sentence promising it costs them far more.
						const ground_light lit = ground_light_for(emitter);
						m_light_field.add_radial(emitter.world_x, emitter.world_y, emitter.radius,
						                         emitter.radius_y, lit.field_lit, 0.0, pool_field_power);
						if (lit.has_beam)
						{
							m_light_field.add_radial(emitter.world_x, emitter.world_y,
							                         emitter.radius * pool_beam_fraction,
							                         emitter.radius_y * pool_beam_fraction, lit.beam_lit,
							                         beam_plateau_for_rung(lit.beam_rung), pool_beam_power);
						}
					}
				}
#endif
				// the depth-sorted list is built ONCE and read twice - the sprites here, the shadow field
				// down inside the light layer. Two builds would be both wasteful and a chance for the two to
				// disagree about what is on screen.
				build_draw_items(extra_seconds);
				// CAN ANYTHING READ THIS? The gate was a pure SETTINGS test, and the real question is a
				// CAPABILITY one. A fragment shader can only be attached through SDL_GPURenderState, which
				// exists on the GPU-backed renderer alone - so on any fallback backend begin_depth_lit refuses
				// per light and the stamp is produced for nobody: a full-screen clear plus one extra quad per
				// sprite, every frame, written into a buffer no draw will ever sample.
				//
				// depth_lit_available answers that up front rather than through a call that can only report
				// failure after the work is done, and it is deliberately a MACHINE question rather than a
				// per-frame one (see its contract in renderer.h) - which is what makes it safe to gate the
				// producer on it. A per-frame readiness answer here would be self-defeating: skip the stamp
				// because none is ready, and none can ever become ready.
				const bool depth_lit_wanted = m_context.game.debug_depth_lit && target.depth_lit_available();
				// the depth OVERLAY draws the buffer itself, so it needs the pass run even on a backend where
				// no light could ever consume it - that is the whole point of being able to look at it.
				if (depth_lit_wanted || m_context.game.debug_depth_overlay)
				{
					// DEPTH FIRST, from the same list and the same camera the sprites are about to use. It writes
					// to its own buffer and composites nothing, so the frame is untouched until a light reads it.
					//
					// GATED ON THE BEGIN, because its failure exits (no world layer, a texture create that
					// fails, a render-target bind that fails) leave the PREVIOUS target bound rather than
					// erroring. Stamping regardless writes the encoded red/green row silhouettes straight onto
					// the WORLD target, immediately before draw_world_sprites goes down over them - and that
					// pass hides only what it covers OPAQUE, so what a failed allocation would actually reach
					// the player as is row-coded colour bleeding around and between the scene's sprites, rather
					// than as light that quietly stops being occluded. The capability gate above removes the
					// common cause (a backend that was never going to consume the buffer) but can say nothing
					// about an allocation, which is why begin_depth_stamp reports at all - its contract in
					// renderer.h is a biconditional: true if and only if the depth buffer is now the target.
					//
					// end_depth_stamp is documented safe to call unconditionally, so gating the stamp alone
					// would also be correct. Both calls sit inside the branch because a begin that bound
					// nothing leaves nothing to restore, and keeping the pair together is what makes the scope
					// readable as one.
					if (target.begin_depth_stamp())
					{
						draw_world_depth(target, extra_seconds);
						target.end_depth_stamp();
					}
				}
				draw_world_sprites(target, extra_seconds);
				// THE FIELD STARTS BLACK and every source adds into it - world layer only, the UI above
				// stays bright. The sun and the moon are the first two emitters: full-view fills on
				// complementary ramps, so their sum reproduces the single ambient this layer used to be
				// CLEARED to - bit for bit at noon and at midnight, within one 8-bit step anywhere in
				// between (two roundings where there was one). They ADD rather than screen because the pair
				// is a HANDOVER, not two lights both shining; screening them would run dawn and dusk up to
				// 24/255 dark and warm while staying exact at the two moments a screenshot check would pick.
				// An overcast attenuates BOTH: the gloom has always pulled the night down as far as the day,
				// so dimming only the sun would leave a stormy night brighter than a clear one.
				// They stay TWO draws even though the sum provably never clips and one fill would be
				// bit-identical, because the occlusion phase masks the sun and the moon differently - a
				// cloud between us and the sun is not between us and the moon - and a summed fill cannot be
				// masked apart again.
				target.begin_light_layer();
#ifdef DEF_CLAUDE_TESTING
				if (m_context.game.debug_legacy_ambient)
				{
					// the pre-inversion model, for judging the old look on demand. One flat fill over black
					// IS a clear to that colour (0 + c = c, exactly), so the A/B needs no second code path -
					// and putting it INSIDE the branch, after begin, is what keeps the toggle isolating the
					// FILLS rather than also swapping the clear underneath them.
					target.add_light_fill(m_light.legacy_ambient_color(sky_keep));
				}
				else
#endif
				{
					// the SAME two values the field took above, passed rather than recomputed
					target.add_light_fill(sun_fill);
					target.add_light_fill(moon_fill);
				}
				if (m_beam_ladder.empty())
				{
					// one bake per rung on the first night frame - the beam's plateau is per emitter and
					// cannot ride as a uniform without a fragment shader, so the curve is quantised
					m_soft_glow = make_glow(target, night_glow_texture_size, 0.0, pool_field_power);
					// the channel strip a PATH emitter rides: falloff across the width, flat along the length
					m_channel_glow = make_beam_glow(target, night_glow_texture_size);
					m_beam_ladder.reserve(beam_ladder_steps);
					for (int rung = 0; rung < beam_ladder_steps; ++rung)
					{
						m_beam_ladder.push_back(make_glow(target, night_glow_texture_size,
						                                  beam_plateau_for_rung(rung), pool_beam_power));
					}
				}
				// Cloud shadows land on a buffer holding ONLY the celestial fills, so "a local light punches
				// through the overcast" stops being a convention held up by draw order and becomes
				// structural: by the time any local light draws, the clouds are already behind it, and the
				// only thing they were ever between is the sky. (World-anchored: refresh where the view sits
				// on the map before every weather draw.)
				//
				// THAT ORDERING IS THE BRANCH-INDEPENDENT PART, and saying so is the point of writing it here
				// rather than beside either arm: both operators below draw at this same spot, so neither one
				// can dim a lamp, and a lamp beneath an overcast keeps its full strength either way. Two
				// comment blocks used to sit on this call making opposite claims - one said the puffs still
				// only TINT and that a real occluder was a later phase, the other said occlusion had already
				// landed. The occlude path exists (it is the default), so the first was stale; but the second
				// credited the lamp-punch-through property to occlusion, which the ordering gives away for
				// free to both arms.
				//
				// Either operator attenuates the sun AND the moon together, deliberately: this pass runs at
				// every hour and blends toward a night blue, so touching only the sun would silently delete
				// every night cloud shadow the moment the sun's ramp reached zero.
				m_weather.set_view_origin(m_camera.to_world_x(0), m_camera.to_world_y(0));
				// WHAT THE A/B ACTUALLY COMPARES IS THE OPERATOR, and only that - same puffs, same places,
				// same alpha on both arms, so the pixels differ by the arithmetic alone. On (the shipping
				// default) the puffs go into a shadow mask and MULTIPLY, leaving S * (1 - a) of the sky's
				// light. Off, they alpha-blend a coloured shade over the light buffer: S * (1 - a) + T * a -
				// the identical fraction removed, plus a floor of the shade's authored colour. That floor is
				// the entire difference between the two, and losing it is the thing worth judging by eye:
				// with occlusion on, what remains under a cloud is whatever the moon and the skyglow give.
				//
				// Neither arm is the pre-rework frame. That one also carried a flat per-cover ambient dimming
				// (weather's cloud_tuning::gloom) which is now gone from BOTH - see game_settings.h.
				// deck_offset_x/y is computed once, up beside the emitter list - see the note there on why
				// this pass and the shafts must not each work it out for themselves.
				if (m_context.game.debug_cloud_occlusion)
				{
					target.begin_shadow_mask();
					m_weather.draw_cloud_shadows(target, weather_system::cloud_mode::occlude, deck_offset_x,
					                             deck_offset_y);
					target.end_shadow_mask();
				}
				else
				{
					m_weather.draw_cloud_shadows(target, weather_system::cloud_mode::tint, deck_offset_x,
					                             deck_offset_y);
				}
				// THE SKY'S SHADOWS, on the same buffer and for the same structural reason as the clouds: they
				// land AFTER the celestial fills and BEFORE any local pool, so what they remove is the SKY's
				// contribution alone. A lamp then adds its light on top, and a lamp shining across the moon's
				// shadow fills that shadow back in - which is what makes a shadow behave like absent light
				// instead of dark paint. Only the shadows the SKY casts belong here; a lamp's own go down
				// with that lamp, below.
				// through the MASK scratch, not straight onto the light buffer: the bands are collected on
				// white, the sprites are stamped back to white over them, and the result multiplies once. A
				// shadow lies on the ground, so it must not darken the thing standing on it.
				target.begin_shadow_mask();
				draw_world_shadows(target, extra_seconds, celestial_shadow_source);
				target.end_shadow_mask();
				// THE PLAYER'S FOCUS LIGHT - an emitter like any other now, but the only ARTIFICIAL one: a
				// soft radial lift carried by the player whose job is to draw the eye to where you are, not
				// to model anything in the world. It burns at full night and is gone through the day (the
				// tint is zero outside the night, which is what the guard below reads - "it is daytime", no
				// longer "the definition collapsed"), and the falloff is what makes the distance deepen.
				//
				// ITS PLACE IN THE ORDER IS A RULE, NOT A CONVENIENCE, and the whole exemption rests on it:
				// it goes down AFTER the cloud pass and OUTSIDE the merge scratch, so it is never routed
				// through the celestial fill and nothing that stands between the sky and the ground can
				// attenuate it. Move it above the clouds - or into the scratch, or through sky_keep - and the
				// player loses their focus light behind every overcast, which is precisely what an artificial
				// light must not do. That it takes no sky_keep is CORRECT: gloom occludes the sky, and this
				// light is not in the sky. It also casts no shadow, by deliberate absence from the shadow
				// pass's source list (see combined_projection_at).
				// EVERY radial emitter draws here, through ONE loop reading the controller's list - the
				// player's focus light and every lamp post alike. That is the point of the contract: a lamp
				// no longer brings its own floor pool, source halo and flame core, it declares itself and is
				// drawn by the same code as everything else. The list is already sorted by depth, which is
				// what the next step needs in order to lay each light down at its own place in the world
				// rather than washing the finished frame.
				// the SAME view origin draw_world_depth stamped against - the two have to agree on what row
				// zero means or every light compares against a shifted scale. Hoisted out of the pool loop
				// because the per-pixel effect light below now compares against the same buffer and must use
				// the same origin; two copies of this line would be two chances to shift one of them.
				const int depth_view_tile_y = static_cast<int>(std::floor(m_camera.to_world_y(0) / tile_pixels));
				{
					const rect glow_source{0, 0, night_glow_texture_size, night_glow_texture_size};
					const std::span<const light_emitter> pool_emitters = m_lights.emitters();
					for (std::size_t index = 0; index < pool_emitters.size(); ++index)
					{
						const light_emitter& emitter = pool_emitters[index];
						// A PATH LIGHTS ALONG ITS LINE, not from a point. One quad per segment, each stretched
						// between the segment's ends and `radius` wide either side, drawn with the channel strip
						// so it is brightest on the axis and fades across. That is what makes a bolt light its
						// own length instead of dropping a disc where it lands.
						if (emitter.shape == light_shape::path)
						{
							// THE SPILL SHARE ONLY. Whatever the channel throws past 1.0 is the over-expose
							// tier's, drawn after the composite - see the core pass. Capping here is what
							// keeps the two tiers from double-counting the same light.
							draw_channel_light(target, emitter, std::min(pool_intensity(emitter), 1.0f));
							continue;
						}
						if (emitter.shape != light_shape::radial)
						{
							continue; // the fills went down above, before the clouds
						}
						const ground_light lit = ground_light_for(emitter);
						if ((lit.field_lit.r | lit.field_lit.g | lit.field_lit.b | lit.beam_lit.r
						     | lit.beam_lit.g | lit.beam_lit.b) == 0)
						{
							continue; // fully faded out - daytime for a lamp, or the focus light by day
						}
						// Both tiers draw on the pool's ELLIPSE, so the baked circular falloff is squashed
						// onto the ground plane exactly as the field normalises it - light on a floor seen at
						// an angle is not a circle, and the beam has to foreshorten with the floor it lands on.
						// EXACT PER-LIGHT SHADOWING, for the lamps that need it. A lamp's shadow must remove
						// only THAT lamp's contribution - the whole of "per light, not per scene" - so when
						// this lamp actually casts something, its pool goes into the merge scratch alone, its
						// shadows mask the scratch, and the masked pool adds onto the light layer. Drawing
						// the shadow straight onto the light buffer instead would darken the sky term and
						// every other lamp's pool underneath it, which is per-SCENE wearing a per-light coat.
						// A lamp with nobody standing in its pool skips all of it and draws direct: a town
						// has a dozen lamps and rarely more than one or two with a caster under them, so the
						// exact path costs a round trip only where it changes a pixel.
						const bool lamp_casts = has_shadow_casters(static_cast<int>(index));
						if (lamp_casts)
						{
							target.begin_light_merge();
						}
						// DEPTH-AWARE from here to the end of this emitter's draws: the shader multiplies each
						// one down wherever the stamp says a sprite standing IN FRONT of this light occupies
						// the pixel. That is the defect a composited light layer cannot fix on its own - a
						// character between the camera and a lamp lit as though lit from the front.
						//
						// Gated on `occludable`, which the contract already declares for exactly this: the
						// player's focus light is artificial and says so, and it is also the one radial emitter
						// that carries no depth row, so the flag keeps it out on both counts.
						//
						// depth_lit_wanted folds in the BACKEND question, asked once per frame instead of
						// answered per emitter by a refusal: begin_depth_lit degrades correctly on its own, but
						// on a fallback backend that meant paying a refusal for every lamp, every firefly and
						// every burst on screen for a compare that can never happen.
						const bool depth_lit =
							depth_lit_wanted && emitter.occludable
							&& target.begin_depth_lit(depth_row_of(emitter, depth_view_tile_y),
							                          pool_depth_softness);
						// the pool breathes with the flame, smoothly - see pool_reach_scale
						const float reach = pool_reach_scale(emitter);
						const auto radius_x = static_cast<float>(emitter.radius) * reach;
						const auto radius_y = static_cast<float>(emitter.radius_y) * reach;
						const float glow_x = static_cast<float>(m_camera.to_screen_x(emitter.world_x));
						const float glow_y = static_cast<float>(m_camera.to_screen_y(emitter.world_y));
						// A FITTING THAT THROWS ITS LIGHT SOMEWHERE draws a cone instead of a disc. The mask is
						// baked facing +X, so the aim comes from rotating the quad - and the rotation happens in
						// GROUND space before the foreshortening, because squashing first and rotating after
						// would spin the floor's own perspective with the beam.
						//
						// ONE MASK PER TIER, not one per emitter: a cone mask carries the tier's radial curve
						// as well as the angle (see cone_glow_for), so the field asks for its own plateau-less
						// taper and the beam for its rung's. Both are fetched here so the draws below test
						// pointers instead of re-deriving which tiers this emitter has.
						const texture* field_cone = cone_glow_for(target, emitter, cone_field_bucket);
						// null for either reason a beam mask is not wanted: no beam tier, or no cone at all -
						// and in the second case field_cone is null too, so the disc path takes the emitter
						const texture* beam_cone =
							lit.has_beam ? cone_glow_for(target, emitter, lit.beam_rung) : nullptr;
						if (field_cone != nullptr)
						{
							const double facing = emitter.cone_facing_degrees * std::numbers::pi / 180.0;
							const double cos_f = std::cos(facing);
							const double sin_f = std::sin(facing);
							// HOW THE GROUND SQUARE LANDS ON THE FLOOR. It was the bare iso ratio, which threw
							// the emitter's authored radius_y away: a fitting authored 15 x 7.5 tiles changed
							// the SHAPE of its pool the moment it gained a cone, because both axes were built
							// from `radius` and y was then squashed by a constant. Taking the emitter's own
							// aspect reproduces the disc path exactly - that one stretches the baked circle to
							// (radius_x, radius_y), i.e. a uniform scale followed by radius_y / radius - and
							// collapses to the old constant for every lamp whose radius_y IS radius * the iso
							// ratio, which is all of them until one authors otherwise.
							const double ground_aspect = emitter.radius > 0.0
							                                 ? emitter.radius_y / emitter.radius
							                                 : static_cast<double>(light_ground_iso_ratio);
							// One tier's quad: a square of `half` in ground space, rotated to the facing, then
							// flattened onto the floor. A lambda because BOTH tiers need it, and the MASK is an
							// argument because the two tiers no longer share one - see the beam call below.
							const auto draw_cone_tier = [&](const texture& mask, double half, int passes,
							                                const color& tint)
							{
								const std::array<double, 4> corner_x{-half, half, half, -half};
								const std::array<double, 4> corner_y{-half, -half, half, half};
								float xs[4];
								float ys[4];
								for (int c = 0; c < 4; ++c)
								{
									const double rx = corner_x[c] * cos_f - corner_y[c] * sin_f;
									const double ry = corner_x[c] * sin_f + corner_y[c] * cos_f;
									xs[c] = static_cast<float>(glow_x + rx);
									ys[c] = static_cast<float>(glow_y + ry * ground_aspect);
								}
								for (int pass = 0; pass < passes; ++pass)
								{
									target.draw_quad_additive(mask, glow_source, xs, ys, tint);
								}
							};
							draw_cone_tier(*field_cone, radius_x, lit.field_passes, lit.field_lit);
							// the emitter is coned in here, so this pointer is null exactly when there is no
							// beam tier - the same question `lit.has_beam` asked before the mask was per tier
							if (beam_cone != nullptr)
							{
								// THE BEAM TIER TAKES THE CONE TOO. It used to sit outside this branch and always
								// draw the radial ladder, so authoring a cone reshaped only the faint spill and
								// left the bright core a full circle - and the beam carries pool_beam_share
								// against the field's pool_field_share, i.e. the majority of the light. A hooded
								// lamp read as a disc with a wedge of extra glow on one side.
								//
								// AND IT NOW TAKES ITS OWN CURVE WITH IT. This mask is baked at
								// beam_plateau_for_rung(lit.beam_rung) on pool_beam_power - the two numbers
								// m_beam_ladder[lit.beam_rung] is baked with in the disc path - so the ANGLE is
								// all a cone changes about this tier, which is what a mask should be. Until now it
								// drew through the FIELD's plateau-less cubic instead: at 0.62 of the beam
								// radius that reads (1 - 0.62)^3 = 0.055 where the top rung holds a flat 1.0, so
								// the bright bounded disc a hooded fitting exists to lay down came out as a point
								// taper sitting inside a wedge.
								draw_cone_tier(*beam_cone, radius_x * pool_beam_fraction, lit.beam_passes,
								               lit.beam_lit);
							}
						}
						else
						{
							// the FIELD first, wide and faint, then the BEAM over it - the bright part lands on
							// top of its own spill rather than being averaged into it
							// each tier spent as whole passes, so a light brighter than one 8-bit tint keeps its
							// COLOUR instead of clamping to white
							for (int pass = 0; pass < lit.field_passes; ++pass)
							{
								target.draw_tinted_scaled_additive(*m_soft_glow, glow_source, glow_x - radius_x,
								                                   glow_y - radius_y, radius_x * 2.0f,
								                                   radius_y * 2.0f, lit.field_lit);
							}
							if (lit.has_beam)
							{
								const auto beam_x = static_cast<float>(radius_x * pool_beam_fraction);
								const auto beam_y = static_cast<float>(radius_y * pool_beam_fraction);
								for (int pass = 0; pass < lit.beam_passes; ++pass)
								{
									target.draw_tinted_scaled_additive(*m_beam_ladder[lit.beam_rung], glow_source,
									                                   glow_x - beam_x, glow_y - beam_y,
									                                   beam_x * 2.0f, beam_y * 2.0f,
									                                   lit.beam_lit);
								}
							}
						}
						if (depth_lit)
						{
							// closed before the shadow mask: those draws are not this light's own pool and
							// must not be run through its depth compare
							target.end_depth_lit();
						}
						if (lamp_casts)
						{
							// the mask composites onto the SCRATCH (the target this scope opened over), so
							// what it removes is this pool and nothing else
							target.begin_shadow_mask();
							draw_world_shadows(target, extra_seconds, static_cast<int>(index));
							target.end_shadow_mask();
							target.end_light_merge();
						}
					}
				}
				// PER-PIXEL EFFECT LIGHT. Not a pool: each lit effect blits its baked LIGHTMAP - its own
				// bright pixels, blurred into a field - at the sprite's own anchor and pivot, so a fire column
				// lights the whole length of the flame instead of dropping a disc at its foot. The radial
				// emitter these same effects also push is the dimmed GROUND UNDERLAY beneath this, which is
				// what keeps the floor from staying black under something burning in the air, plus the claim
				// that lets a burst re-aim nearby shadows (.claude/design/effects.md 10c).
				//
				// AND THE ART ITSELF GOES IN HERE TOO, additively, which is what stops the night dimming it.
				// The sprite still draws in the DEPTH-SORTED pass, so a tree in front still covers a spell
				// behind it (user) - that must not be traded away. The problem was only that the light layer
				// multiplies over the finished frame, so a burning thing came out dimmed by the dark it was
				// lighting. Blitting the art into the LIGHT buffer as well drives the buffer toward white at
				// exactly the pixels the art occupies, so the multiply becomes an identity there and the
				// sprite passes through at full strength - at midnight and, since the buffer saturates, over-
				// exposed at noon. It is also just true: a thing that glows raises the light where it is.
				//
				// AND IT IS DEPTH-AWARE, like every pool above it. This loop walked m_effects directly and
				// opened no depth scope at all, so the brightest thing on screen was the ONE light in the game
				// exempt from the occlusion the stamp was built for: a fireball behind a wall had its faint
				// ground underlay (a radial emitter, drawn in the pool loop) correctly cut off at the wall while
				// its bright per-pixel tier lit the wall's near face through it. The row comes from the
				// instance's own world anchor - the same number build_draw_items sorts the sprite by and the
				// same one effect_player::light_emitter_for gives that instance's underlay emitter, so the two
				// tiers of one effect cannot be occluded at different depths.
				//
				// THE LIGHTMAP ONLY, NOT THE ART BLIT, and the scope closes between them on purpose. The
				// compare shader scales rgb and deliberately leaves alpha alone, which is sound precisely
				// because it was written for ADDITIVE draws (dst += src.rgb * src.a) - blocking one is then
				// adding nothing. The art blit carries the effect's own authored blend, and `blend` / `none`
				// are both authorable: run through the same shader, an occluded alpha-blended sprite would not
				// vanish, it would alpha-blend BLACK over the light buffer and cut an effect-shaped hole of
				// pure darkness into the wall in front of it. Trading an over-bright artifact for a black one
				// is not a fix.
				//
				// So the residual is stated rather than papered over: a wall standing in front of a burst still
				// gets that burst's ART whitening the light buffer behind it, which reads as a burst-shaped
				// patch of un-dimmed wall at night. Closing it needs the blend to be knowable here (a
				// per-instance query on effect_player / spell_player) so the additive case can go inside the
				// scope and the others keep the old path, or the deep fix below.
				//
				// This is the PROPORTIONATE fix, not the deep one: light_shape::lightmap - an emitter that
				// carries its blitted field, so the pool loop draws it and there is one light path rather than
				// two - is the real answer and a design change for another day.
				for (std::size_t index = 0; index < m_effects.world_sprite_count(); ++index)
				{
					double anchor_x = 0.0;
					double anchor_y = 0.0;
					m_effects.world_sprite_anchor(index, anchor_x, anchor_y);
					const bool depth_lit =
						depth_lit_wanted
						&& target.begin_depth_lit(
							static_cast<float>(depth_row_biased(anchor_y / tile_pixels, depth_view_tile_y)),
							pool_depth_softness);
					m_effects.draw_world_light(index, target, m_camera, effect_player::light_tier::spill);
					if (depth_lit)
					{
						target.end_depth_lit();
					}
					if (m_effects.world_sprite_emits_light(index))
					{
						m_effects.draw_world_sprite(index, target, m_camera);
					}
				}
				for (std::size_t index = 0; index < m_spells.world_sprite_count(); ++index)
				{
					double anchor_x = 0.0;
					double anchor_y = 0.0;
					m_spells.world_sprite_anchor(index, anchor_x, anchor_y);
					const bool depth_lit =
						depth_lit_wanted
						&& target.begin_depth_lit(
							static_cast<float>(depth_row_biased(anchor_y / tile_pixels, depth_view_tile_y)),
							pool_depth_softness);
					m_spells.draw_world_light(index, target, m_camera, effect_player::light_tier::spill);
					if (depth_lit)
					{
						target.end_depth_lit();
					}
					if (m_spells.world_sprite_emits_light(index))
					{
						m_spells.draw_world_sprite(index, target, m_camera);
					}
				}
				// (each lamp's own shadows went down with its own pool, inside the loop above - that is what
				// makes a lamp's shadow subtract that lamp's light rather than everything beneath it.)
				// EVERY CONTRIBUTOR ABOVE IS AN EMITTER IN THE ONE FIELD (m_lights). The placed lamps, the firefly
				// glows, a treated body's light and the weather's lightning wash each drew here once with their own
				// compositing, were deleted by .claude/design/plans/partial/lighting-rework.md 1a (user: "I do not want any
				// lights in the world that is not part of the 1 field"), and came back as declared emitters - and every
				// pool draws ADDITIVELY (draw_tinted_scaled_additive).
				// THE SCREEN AND MAX BLENDS ARE DORMANT: draw_tinted_scaled_screen and draw_tinted_scaled_max have no
				// caller. The "light screen blend" Graphics row meant to choose between them read nothing on this path
				// and was removed (.claude/design/plans/spells.md 4.79). They are kept, not deleted, as the accumulation model
				// the field may yet merge with. begin/end_light_merge is NOT dormant: it is the per-lamp shadow scope in
				// the loop above. (Until
				// 2026-09-10 this note said the field held only the sun, the moon and the focus light.)
				target.end_light_layer();
				// STATIC ELECTRICITY, over the lit frame and before the over-expose layer opens. A spark has to be
				// ADDED to the finished, already-darkened world to read at night; adding it here or inside the
				// over-expose buffer lands the same pixels (saturating addition is associative), and it is not put
				// inside that buffer because the buffer hangs off a debug toggle and a status must read with the
				// toggle off. draw_status_statics carries the reasoning and what it costs.
				draw_status_statics(target, extra_seconds, depth_lit_wanted, depth_view_tile_y);
				// THE SECOND LIGHT LAYER opens here, the moment the multiply has landed. Everything that needs
				// to exceed a pixel's painted colour accumulates into it and is ADDED once at the end - which is
				// the ceiling the multiply layer cannot break and the reason a strike could not flash.
				//
				// MOVING THE SOURCE CORES INTO IT IS A NO-OP, and that is the gate on this landing rather than a
				// hope: saturating addition is associative, so additive draws onto a black buffer that is then
				// added to the world land exactly where the same draws made directly onto the world would.
				// min(255, w + min(255, c1 + c2)) and min(255, min(255, w + c1) + c2) are the same number. The
				// frame must not move by a single bit until the derived split starts routing excess here.
				// THE A/B MEASURES MORE THAN ITS NAME, and this is the honest scope. Off skips the buffer, and
				// the LAMP source cores below still land straight on the composited world - arithmetically
				// where the layer would have put them anyway, since saturating addition is associative. But
				// three other things live inside this branch and vanish with it: the sun and moon SHAFTS, the
				// lightning channel's white-hot CORE, and every effect core tier. So the toggle is not the
				// one-feature pair it was written as; anyone A/B-ing "what does the over-expose layer cost"
				// is measuring four features at once and will attribute all of it to the buffer.
				//
				// Said here rather than fixed here because splitting them means four gates and four settings
				// rows, which is a change to what ships rather than to a comment. If that split ever happens,
				// this note is the list of what has to come out.
				const bool overexpose = m_context.game.debug_overexpose;
				if (overexpose)
				{
					target.begin_overexpose_layer();
					// SUN AND MOON SHAFTS, first thing on the layer so everything bright draws over them. They
					// belong here rather than in the light layer for a structural reason: a shaft is light
					// SCATTERED IN THE AIR between the camera and the world, so it brightens whatever it crosses
					// instead of lighting a surface, and it must be able to sit over a wall that the multiply
					// layer would otherwise cap it at.
					//
					// Same projection the cloud shadows use and for the same reason - a shaft has to land where
					// the sun says it lands, or the beam and its lit patch disagree about where the sun is.
					{
						// The DIRECTION is the deck offset the cloud shadows were drawn with - the SAME value,
						// not the same formula run again. The STRENGTH is not from that projection though: its
						// moon term carries how dark a moon shadow is, and how much moonlight there is to
						// scatter is a different question with a different answer. Taken from the day curve
						// directly, with the moon's own share.
						//
						// AND FROM WHETHER THIS MAP HAS A SKY AT ALL, which the blend alone cannot say:
						// moon_shaft_share is 0.70, so `day + (1 - day) * 0.70` FLOORS at 0.70 and can never
						// reach zero. draw_light_shafts documents `strength` as "0 indoors, 0 with no sun or
						// moon up" and early-outs on it, and that early-out could not fire from this caller -
						// the contract was being met by a different gate entirely (weather zeroes the cloud
						// level on a sheltered map, and no clouds means no holes to shaft through), which is a
						// dangerous way to be correct. Should indoor maps ever carry a reference cloud level -
						// the audio path already feeds them the RAW server weather so a building can be heard
						// to be rained on - sunbeams would come down through the ceiling with nothing in this
						// file having changed.
						//
						// The sky test is the SAME one update() pins the light model and the weather with -
						// only a `cycle` map is under the open sky; `indoor` is pinned to noon inside a
						// building and `night` is an always-dark underground. Stating it here makes the
						// documented zero reachable and keeps the day/moon blend for the outdoor case.
						//
						// The other half of that contract - zero with no sun or moon up - stays unreachable and
						// that is correct rather than an omission: the moon is always up in this light model,
						// so an outdoor midnight really does have 70% of a noon shaft's worth of light to
						// scatter. If a moonless night ever exists, its share belongs in that term.
						const bool map_has_sky = m_map_light == map_environment::map_light::cycle;
						const double day = m_light.time_strength();
						const auto sky_strength =
							map_has_sky
								? static_cast<float>(day + (1.0 - day) * weather_system::moon_shaft_share())
								: 0.0f;
						m_weather.draw_light_shafts(target, deck_offset_x, deck_offset_y, sky_strength);
					}
					// EVERY LIT EFFECT'S CORE, over the composited world. Same lightmaps as the spill pass inside
					// the multiply layer above, drawn at native size and carrying only what `level x gain` puts
					// PAST 1.0 - so an effect authored at or below 1.0 contributes nothing here and one authored
					// brighter blooms by exactly its overshoot. This is the pass the reset left with no
					// replacement, and the reason a burst could not read as brighter than the tiles under it.
					//
					// COST NOTE: this runs each lit effect's lightmap a SECOND time, and each run spends its
					// amount as whole additive passes. A screen full of high-gain effects therefore multiplies
					// the light draws rather than adding a fixed amount to them.
					//
					// DEPTH-AWARE ON THE SAME ROW as the spill tier above, and it matters more here: this is the
					// tier that can drive a pixel past its painted colour, so an unoccluded core is a wall
					// blowing out because of a fireball on the far side of it. The stamp is sampled by screen
					// position (see the shader), and the over-expose buffer is created at the world target's
					// size, so the two line up pixel for pixel exactly as they do inside the multiply layer.
					for (std::size_t index = 0; index < m_effects.world_sprite_count(); ++index)
					{
						double anchor_x = 0.0;
						double anchor_y = 0.0;
						m_effects.world_sprite_anchor(index, anchor_x, anchor_y);
						const bool depth_lit =
							depth_lit_wanted
							&& target.begin_depth_lit(
								static_cast<float>(depth_row_biased(anchor_y / tile_pixels, depth_view_tile_y)),
								pool_depth_softness);
						m_effects.draw_world_light(index, target, m_camera, effect_player::light_tier::core);
						if (depth_lit)
						{
							target.end_depth_lit();
						}
					}
					for (std::size_t index = 0; index < m_spells.world_sprite_count(); ++index)
					{
						double anchor_x = 0.0;
						double anchor_y = 0.0;
						m_spells.world_sprite_anchor(index, anchor_x, anchor_y);
						const bool depth_lit =
							depth_lit_wanted
							&& target.begin_depth_lit(
								static_cast<float>(depth_row_biased(anchor_y / tile_pixels, depth_view_tile_y)),
								pool_depth_softness);
						m_spells.draw_world_light(index, target, m_camera, effect_player::light_tier::core);
						if (depth_lit)
						{
							target.end_depth_lit();
						}
					}
					// EVERY CHANNEL'S CORE. A bolt drawn only into the multiply layer is capped at the
					// brightness of whatever it lights, so it can wash a wall but never blow one out - which is
					// the whole difference between the reference frame and a haze. This is the pass that lets
					// it exceed that, carrying only what `intensity` puts PAST 1.0, so the tier a channel
					// reaches is decided by its authored gain and nothing else.
					for (const light_emitter& emitter : m_lights.emitters())
					{
						if (emitter.shape == light_shape::path)
						{
							draw_channel_light(target, emitter, pool_intensity(emitter) - 1.0);
						}
					}
				}
				// THE VISIBLE SOURCES, over the composited world - the one pass that can OVER-EXPOSE. Anything
				// inside the light layer is a multiply, so it can only ever darken the art; a flame drawn there
				// can never be brighter than the pixels the lamp sprite was painted with, which is why a lamp
				// lit only by its pool spreads light convincingly and still looks unlit itself.
				//
				// It draws at the emitter's OWN HEIGHT, not at its ground pool - the flame is up in the glass
				// head, the pool is on the ground below it, and putting the bloom on the ground is what makes a
				// lamp look like a puddle of light with no lamp in it.
				// Both source tiers take the SOFT glow whatever the beam hardened to: they are blooms around a
				// point, not patches of lit ground, and the core gets its definition from the overdrive below
				// rather than from the curve - a plateaued core would read as a white disc painted on the head.
				if (m_soft_glow != nullptr)
				{
					const texture& core_glow = *m_soft_glow;
					const rect glow_source{0, 0, night_glow_texture_size, night_glow_texture_size};
					for (const light_emitter& emitter : m_lights.emitters())
					{
						if (!emitter.visible_source || emitter.intensity <= 0.0f)
						{
							continue;
						}
						// slide the tint toward white: a flame's centre reads hotter than its own colour,
						// and a purely tinted bloom looks like coloured paper rather than something burning
						const auto whiten = [](std::uint8_t channel)
						{
							return static_cast<std::uint8_t>(std::lround(
								channel + (255.0f - static_cast<float>(channel)) * source_core_whiten));
						};
						const float core_x = static_cast<float>(m_camera.to_screen_x(emitter.world_x));
						const float core_y =
							static_cast<float>(m_camera.to_screen_y(emitter.world_y - emitter.height));
						const color core_tint{whiten(emitter.tint.r), whiten(emitter.tint.g),
						                      whiten(emitter.tint.b), 255};
						// THE HALO first, under the core. It stays CIRCULAR while the ground pool is an
						// ellipse, and that difference is doing real work: the pool is flat on the floor and
						// foreshortens with it, the halo is a glow in the AIR around the head and does not.
						const auto halo_alpha = static_cast<std::uint8_t>(std::clamp<std::int32_t>(
							std::lround(source_halo_alpha * emitter.intensity * emitter.flicker_scale), 0, 255));
						if (halo_alpha > 0)
						{
							// AUTHORED PER FITTING, falling back to the built-ins. The halo and the pool were
							// sharing one tint, which tied a flame's own glow to the light it casts - warming
							// the head also warmed the whole street. A hooded lamp can now glow near-white in
							// its glass while throwing something much warmer on the ground.
							const float halo_radius =
								emitter.halo_radius > 0.0f ? emitter.halo_radius : source_halo_radius;
							const color halo_base =
								emitter.halo_tint.a > 0 ? emitter.halo_tint : emitter.tint;
							target.draw_tinted_scaled_additive(
								core_glow, glow_source, core_x - halo_radius, core_y - halo_radius,
								halo_radius * 2.0f, halo_radius * 2.0f,
								color{halo_base.r, halo_base.g, halo_base.b, halo_alpha});
						}
						// spend the total as whole additive passes plus the remainder - the centre receives
						// every pass and blows to white, the skirt receives only the last and stays tinted
						// the flame in the glass brightens with the light it throws - they are one thing, and a
						// steady core over a breathing pool reads as the pool being animated rather than as fire
						double core_total =
							source_core_alpha * source_core_overdrive * emitter.intensity * emitter.flicker_scale;
						while (core_total > source_core_min_pass)
						{
							const auto pass = static_cast<std::uint8_t>(
								std::clamp<std::int32_t>(std::lround(core_total), 0, 255));
							target.draw_tinted_scaled_additive(
								core_glow, glow_source, core_x - source_core_radius,
								core_y - source_core_radius, source_core_radius * 2.0f,
								source_core_radius * 2.0f,
								color{core_tint.r, core_tint.g, core_tint.b, pass});
							core_total -= 255.0;
						}
					}
				}
				if (overexpose)
				{
					target.end_overexpose_layer();
				}
#ifdef DEF_CLAUDE_TESTING
				if (m_map_ready && m_context.game.debug_grid)
				{
					draw_tile_grid(target);
				}
				if (m_context.game.debug_light_overlay)
				{
					draw_light_overlay_world(target); // the ray toward the lamp + its ground marker, in-world
				}
				if (m_context.game.debug_depth_overlay)
				{
					target.debug_blit_depth(); // the stamp itself, over the world it describes
				}
#endif

				target.end_world_layer(static_cast<float>(m_camera.subpixel_x()),
				                       static_cast<float>(m_camera.subpixel_y()));

				// combat-feedback overlay (creature names + floating damage numbers) on top of the composited
				// world, drawn crisp in the UI layer (positioned from the world view via the camera)
				draw_entity_overlays(target, extra_seconds);
				// Alt-revealed ground-item name labels, in the same crisp UI overlay layer
				draw_ground_item_labels(target);
				// the overhead SAY bubbles, anchored to their speakers and drawn here - in the world pass,
				// before the chat log, the HUD, the minimap and every dialog window - so a player who walks
				// their own speech under the chrome has it CLIPPED by whatever draws over it. Nothing dodges
				// the action bar: its height is a live 50-200% scale about its bottom-centre, so no gap rule
				// could be right at every setting (.claude/design/plans/completed/chat_system.md, draw order).
				m_say.render(target, [this, extra_seconds](std::uint32_t speaker_id, float& center_x,
				                                           float& foot_y)
				{ return say_anchor(speaker_id, extra_seconds, center_x, foot_y); },
				             world_text_scale());
#ifdef DEF_CLAUDE_TESTING
				if (m_context.game.debug_object_ids)
				{
					draw_object_id_labels(target); // per-object display ids, same crisp UI overlay layer
				}
#endif
			}

#ifdef DEF_CLAUDE_TESTING
			// draw cost = time spent in this render() (the real, uncapped cost of drawing the frame). The FPS
			// stats moved to the user-facing counter (update_fps_counter); this overlay keeps the dev-only
			// draw-cost + tile-count diagnostics.
			const auto frame_end = std::chrono::steady_clock::now();
			constexpr double smoothing = 0.1; // exponential moving average for the draw-cost readout
			const double render_seconds = std::chrono::duration<double>(frame_end - render_start).count();
			m_smoothed_render_seconds =
				m_smoothed_render_seconds == 0.0
					? render_seconds
					: m_smoothed_render_seconds + smoothing * (render_seconds - m_smoothed_render_seconds);
			m_last_tiles_drawn = tiles_drawn;
			if (m_context.game.debug_perf) // toggled from the Settings Debug tab (off by default)
			{
				draw_perf_overlay(target);
			}
			if (m_context.game.debug_light_overlay)
			{
				draw_light_overlay_readout(target); // the fixed light-state text block
			}
#endif
			draw_fps_counter(target); // user-facing FPS read-out (game_settings), independent of the debug overlay

			// a brief action-rejection notice (drop onto a full tile, full bag, not-your-loot, ...), centred
			// above the HUD; the wire code was mapped to a lang.json line in show_notice
			if (m_notice_seconds > 0.0 && !m_notice_text.empty())
			{
				font& notice_font = m_context.font_regular;
				const float width = static_cast<float>(notice_font.measure_text(m_notice_text));
				const float x = (static_cast<float>(target.ui_width()) - width) / 2.0f;
				notice_font.draw_text_scaled(target, m_notice_text, x + 1.0f, ground_notice_y + 1.0f, 1.0,
				                             color{0, 0, 0, 200});
				notice_font.draw_text_scaled(target, m_notice_text, x, ground_notice_y, 1.0,
				                             color{255, 210, 140, 255});
			}

			// the map name + coordinates now render in the action bar's middle band (with the HUD, below); the old
			// centred "Helbreath" title and "Esc to leave" hint have been removed. Only the transient shadow-mode
			// label still draws here, centred on the WINDOW (ui_width), not the 4:3 view.
			const int ui_w = m_context.target.ui_width();
			// brief shadow-mode label after the 'o' toggle (a shipping feature - the visual feedback for the
			// mode switch); it holds, then fades over the last shadow_label_fade_seconds
			if (m_shadow_label_seconds > 0.0)
			{
				const std::string_view shadow_text = shadow_mode_label(m_context.graphics.shadow);
				const double fade = std::clamp(m_shadow_label_seconds / shadow_label_fade_seconds, 0.0, 1.0);
				const auto alpha = static_cast<std::uint8_t>(std::lround(fade * 255.0));
				const color text{title_color.r, title_color.g, title_color.b, alpha};
				const color shade{label_shadow.r, label_shadow.g, label_shadow.b, alpha};
				const int label_x = (ui_w - body.measure_text(shadow_text)) / 2;
				body.draw_text_shadowed(target, shadow_text, label_x, location_y + body.get_line_height(), text,
				                        shade);
			}

			// the minimap is now a draggable dialog (minimap_dialog) drawn with the other windows below.

			// the chat overlay (top-left faction log + the input line under it) sits above the world and
			// BELOW the chrome - the draw order in .claude/design/plans/completed/chat_system.md is world, say bubbles, chat,
			// action bar / HUD / minimap, dialog windows, cursor and fades.
			m_chat.render(target);

			// all normal-tier windows (the Settings, Character, the inventory, and the minimap dialogs) render UNDER the
			// HUD so the action bar stays on top of them; modal dialogs render OVER the HUD afterwards. Focus /
			// z-order within this layer is the dialog manager's job (click-to-raise).
			m_dialogs.render_under_hud(target, m_context);
			// an item being dragged between windows floats above the dialog stack but below the HUD (where the
			// inventory's own floating icon used to sit) - the broker draws it at the live UI scale on the cursor.
			m_dialogs.broker().render_overlay(target, m_context);

			// in-game HUD bar across the bottom: the wooden background, the portrait + stat frame, the HP / MP /
			// stamina / hunger fills (each EASES toward its true value via m_vital_fill so a hit/heal slides
			// rather than snaps), the stance toggle, the action-button grid (a visual placeholder for now), and
			// the exp bar. Layout offsets are HUD-local constants derived from the reference composite.
			//
			// Cleared BEFORE the bar's own guard rather than in an else: the status row is drawn inside this
			// block, so a frame that draws no bar has no hovered icon, and the tooltip pass further down reads
			// this without having to know why the bar was skipped.
			m_status_icon_hover = -1;
			if (m_vitals.max_hp > 0)
			{
				sprite& hud = m_context.ui_widgets[ui_widgets::hud];
				// the HUD background transform is frame-constant (it reads ui_width + action_bar_scale and does
				// float/round work); compute it ONCE here and thread it through every hud_scale_rect in this block
				// instead of recomputing it in each of the ~20-30 calls per frame.
				const hud_transform t = hud_bg_transform();
				// the action bar scales about its bottom-centre (graphics.action_bar_scale), so it stays
				// centred. blit() draws a HUD frame into its scaled on-screen rect; clips scale the same way so
				// the partial vital fills still line up. (HUD frames are pivot-0, so draw_scaled is exact.)
				const auto blit = [&](std::size_t frame, int x, int y)
				{
					const auto piece = hud.get_frame(frame);
					hud.draw_scaled(target, frame,
					                hud_scale_rect(t, rect{x, y, piece.logical_width(), piece.logical_height()}));
				};
				blit(ui_widgets::hud_background, hud_x, hud_y);
				blit(ui_widgets::hud_portrait_frame, hud_x + hud_portrait_x, hud_y + hud_portrait_y);
				// the character's head portrait inside the ring (over the frame's dark disc, under the level badge)
				m_portrait.draw(target, m_context,
				                hud_scale_rect(t, rect{hud_x + hud_portrait_disc_cx - hud_portrait_disc_r,
				                                       hud_y + hud_portrait_disc_cy - hud_portrait_disc_r,
				                                       2 * hud_portrait_disc_r, 2 * hud_portrait_disc_r}),
				                m_player.look(), m_equipped_items); // worn set -> portrait reflects equipment live
				// the decorative scrollwork inset over the wooden middle (a translucent overlay)
				blit(ui_widgets::hud_status_area, hud_x + hud_status_x, hud_y + hud_status_y);

				// HP / MP horizontal fills, clipped left-to-right to the eased fraction
				const auto draw_hbar = [&](std::size_t frame, int local_y, double frac)
				{
					// round UP: any non-zero value keeps at least one pixel lit, so a sliver of health never
					// reads as empty. Safe only because the ease snaps to its target (see vital_fill_snap_epsilon)
					// - otherwise an emptying bar would stick just above zero and hold a phantom pixel.
					const int fw = static_cast<int>(std::ceil(std::clamp(frac, 0.0, 1.0) * hud_bar_h_w));
					if (fw <= 0)
					{
						return;
					}
					target.push_clip(hud_scale_rect(t, rect{hud_x + hud_hp_x, hud_y + local_y, fw, hud_bar_h_h}));
					blit(frame, hud_x + hud_hp_x, hud_y + local_y);
					target.pop_clip();
				};
				draw_hbar(ui_widgets::hud_health_fill, hud_hp_y, m_vital_fill[0]);
				draw_hbar(ui_widgets::hud_mana_fill, hud_mp_y, m_vital_fill[1]);

				// HP / MP value text: the TRUE value (not the eased fill), additively blended and right-aligned at
				// the bar's far right, so it reads as a soft highlight over the bar and stays put while the fill
				// slides. ~12px (scaled from the body font), re-seated through the same action-bar scale as the bars.
				if (m_context.game.show_stat_values)
				{
					const auto draw_bar_value = [&](int local_y, int current, int maximum)
					{
						if (maximum <= 0)
						{
							return;
						}
						const std::string text = format_stat_value(current, maximum, m_context.game.stat_format);
						const rect anchor{hud_x + hud_hp_x, hud_y + local_y, hud_bar_h_w - bar_number_right_margin,
						                  hud_bar_h_h};
						draw_hud_number(target, t, anchor, hud_number_align::right, text, bar_number_px,
						                bar_number_color, true);
					};
					draw_bar_value(hud_hp_y, m_vitals.hp, m_vitals.max_hp);
					draw_bar_value(hud_mp_y, m_vitals.mp, m_vitals.max_mp);
				}

				// stamina / hunger vertical fills, clipped bottom-to-top
				const auto draw_vbar = [&](std::size_t frame, int local_x, double frac)
				{
					const int fh = static_cast<int>(std::ceil(std::clamp(frac, 0.0, 1.0) * hud_bar_v_h));
					if (fh <= 0)
					{
						return;
					}
					target.push_clip(hud_scale_rect(
						t, rect{hud_x + local_x, hud_y + hud_bar_v_y + (hud_bar_v_h - fh), hud_bar_v_w, fh}));
					blit(frame, hud_x + local_x, hud_y + hud_bar_v_y);
					target.pop_clip();
				};
				draw_vbar(ui_widgets::hud_stamina_fill, hud_stamina_x, m_vital_fill[2]);
				draw_vbar(ui_widgets::hud_hunger_fill, hud_hunger_x, m_vital_fill[3]);

				// STANCE TOGGLE, and it now has all THREE of its authored faces. The sheet has carried a third
				// medallion since the HUD was baked (ui_widgets::hud_stance_safe, frame 9 of sprites/ui_widgets/01
				// - the same sword on an AMBER glow where peace is grey and combat is red), and nothing drew it;
				// the user found it (2026-09-08) and it is what safe attack mode was missing. It goes here rather
				// than anywhere new because the art is a button FACE, sized to this exact slot: it needs no
				// layout, and it keeps a client-side mode out of the status-icon row, which is for server-cached
				// status EFFECTS and splits positive left / negative right.
				//
				// THE THREE COLOURS ARE A SCALE OF HOW DANGEROUS THE PLAYER IS, which is what settles the
				// mapping - the state has two axes (stance, latch) and the art has three faces, so one
				// combination has to share:
				//   grey  peace                 - a swing deals no damage at all; the safest thing you can be
				//   amber combat + safe attack  - armed, but allies and yourself are protected
				//   red   combat, no protection - armed, nothing held back
				// Peace + safe therefore draws grey, and that is not a lie: peace is further UP the same scale
				// than safe-combat is. What it does not show is the latch's value while at peace, which a CAST
				// still reads (spell_safe_attack_armed ignores stance) - stated here rather than papered over,
				// because closing it means a fourth face and that is asset work, not a code change.
				const std::size_t stance_frame =
					!m_player.is_combat_stance() ? ui_widgets::hud_stance_peace
					: m_context.game.safe_attack ? ui_widgets::hud_stance_safe
					                             : ui_widgets::hud_stance_combat;
				blit(stance_frame, hud_x + hud_stance_x, hud_y + hud_stance_y);

				// action-button grid: each cell drawn from its own sliced frame; the hovered or pressed cell
				// swaps in its lit frame. Hover uses the cursor mapped back into unscaled HUD space.
				int hover_x = 0;
				int hover_y = 0;
				hud_local_point(m_context.mouse_x, m_context.mouse_y, hover_x, hover_y);
				const int hover_cell = hud_action_cell_at(hud, hover_x, hover_y);
				const int lit_cell = m_hud_pressed_action >= 0 ? m_hud_pressed_action : hover_cell;
				for (int i = 0; i < hud_grid_cols * hud_grid_rows; ++i)
				{
					std::size_t frame = ui_widgets::hud_action_first + static_cast<std::size_t>(i);
					if (i == lit_cell)
					{
						const std::size_t base = m_hud_pressed_action >= 0 ? ui_widgets::hud_action_pressed_first
						                                                    : ui_widgets::hud_action_hover_first;
						frame = base + static_cast<std::size_t>(i);
					}
					const rect cell = hud_action_cell_rect(hud, i);
					blit(frame, cell.x, cell.y);
				}
				// pulse the Character button while stat points are unspent (mirrors the sheet's Level-Up pulse), so
				// the player is nudged to spend them without a separate badge.
				if (m_stats.unspent_points > 0)
				{
					const rect cchar = hud_action_cell_rect(hud, hud_character_cell);
					const std::size_t char_frame =
						    ui_widgets::hud_action_first + static_cast<std::size_t>(hud_character_cell);
						const auto glow = static_cast<std::uint8_t>(std::lround(130.0 * m_hud_pulse));
					// re-draw the button's OWN icon additively (not a flat rect) so the glow is exactly the button
						// shape + size at any HUD scale, matching the sheet's Level-Up pulse.
						hud.draw_tinted_scaled_additive(target, char_frame, hud_scale_rect(t, cchar),
						                                color{255, 232, 168, glow});
				}

				// exp bar: the black background and the gloss are always drawn full; only the green fill
				// width-clips to progress. The fraction is experience / experience_next (both server-authoritative,
				// so no curve lives here); experience_next == 0 means the level cap (no more to earn) - draw it full.
				const double exp_fraction = m_vitals.experience_next > 0
				    ? static_cast<double>(m_vitals.experience) / static_cast<double>(m_vitals.experience_next)
				    : 1.0;
				const int exp_left = hud_x + hud_exp_x;
				const int layer_y = hud_y + hud_exp_y + hud_exp_layer_dy;
				blit(ui_widgets::hud_exp_back, exp_left, hud_y + hud_exp_y);
				// rounds UP like the vital bars: the first point of experience earned toward a level should
				// show, rather than sitting invisible until it crosses a whole pixel of a 600px bar
				const int green_w = static_cast<int>(std::ceil(std::clamp(exp_fraction, 0.0, 1.0) * hud_exp_w));
				if (green_w > 0)
				{
					const int gh = static_cast<int>(hud.get_frame(ui_widgets::hud_exp_fill).logical_height());
					target.push_clip(hud_scale_rect(t, rect{exp_left, layer_y, green_w, gh}));
					blit(ui_widgets::hud_exp_fill, exp_left, layer_y);
					target.pop_clip();
				}
				blit(ui_widgets::hud_exp_gloss, exp_left, layer_y);

				// exp value text: CENTERED over the bar (unlike the right-aligned HP/MP value), additively
				// blended so it reads as a soft highlight that stays put while the fill slides. Shows the true
				// experience (percentage / next-level requirement / current over next) per the chosen format.
				if (m_context.game.show_exp_value)
				{
					const std::string text = format_exp_value(m_vitals.experience, m_vitals.experience_next,
					                                          m_context.game.exp_format);
					const int gh = static_cast<int>(hud.get_frame(ui_widgets::hud_exp_fill).logical_height());
					const rect anchor{exp_left, layer_y, hud_exp_w, gh}; // centre on the bar's midline
					draw_hud_number(target, t, anchor, hud_number_align::centred, text, bar_number_px,
					                bar_number_color, true);
				}

				// level badge: the round medallion seated over the portrait disc's bottom-right, with the
				// player's level centered on its dark face. Drawn last so it sits above the portrait and bars;
				// the number is additively blended so it reads as a bright glyph on the dark medallion.
				{
					blit(ui_widgets::hud_level_holder, hud_x + hud_level_x, hud_y + hud_level_y);
					const auto badge = hud.get_frame(ui_widgets::hud_level_holder);
					constexpr color level_number_color{235, 225, 200, 255}; // warm near-white glow under ADD blend
					const std::string text = std::format("{}", m_vitals.level);
					const rect anchor{hud_x + hud_level_x, hud_y + hud_level_y, badge.logical_width(),
					                  badge.logical_height()};
					draw_hud_number(target, t, anchor, hud_number_align::badge_centred, text, hud_level_number_px,
					                level_number_color, true);
				}

				// map name + coordinates, centred in the action bar's decorative middle band (between the vital bars
				// and the action-button grid) - moved here from the old top-of-screen overlay. Drawn HUD-scaled +
				// shadowed so it reads over the wooden bar.
				{
					const std::string map_name = localized_map_name();
					const int mtx = m_player.tile_x();
					const int mty = m_player.tile_y();
					const std::string map_loc = std::vformat(std::string(lang::get("world.location")),
					                                         std::make_format_args(map_name, mtx, mty));
					constexpr float map_px = 12.0f;
					constexpr color map_text_color{224, 214, 188, 255}; // warm parchment label over the wooden bar
					const rect anchor{hud_x + hud_status_x, hud_y + hud_status_y, hud_stance_x - hud_status_x,
					                  hud_stance_size};
					// non-additive: draw_hud_number lays its own 1px drop shadow under the flat label
					draw_hud_number(target, t, anchor, hud_number_align::centred, map_loc, map_px, map_text_color,
					                false);
				}

				// The STATUS ICON ROW, riding just above the bar: positive statuses anchored to the bar's LEFT
				// edge, negative to its RIGHT edge, each side taking up to half the bar's width. Laid out in
				// HUD-LOCAL space and mapped through this frame's transform, so it follows the action-bar
				// scale and the window width for free.
				//
				// The layout is a measure pass over the live status set, so it runs when that set CHANGES, not
				// every frame. The second condition is the cache race: a status whose cache row had not been
				// delivered yet was skipped, and no further entity_status_effects is guaranteed to arrive to
				// bump the revision - so an empty row against a non-empty set retries until it resolves.
				{
					const bool cache_gap = m_status_icons.slots().empty() && !m_player_statuses.empty();
					if (m_status_icons_revision != m_player_statuses_revision || cache_gap)
					{
						// The RECEIPT time, not now: the row turns each remaining_ms into an absolute
						// deadline, and this call is a render-pass measure that can trail the packet by a
						// frame or two. Seeding from `now` here would bake that lag into every countdown.
						m_status_icons.layout(hud_bar_rect(), m_player_statuses, m_player_statuses_received_at);
						m_status_icons_revision = m_player_statuses_revision;
					}
					m_status_icons.render(target, [this, &t](const rect& r) { return hud_scale_rect(t, r); });
					int sx = 0;
					int sy = 0;
					hud_local_point(m_context.mouse_x, m_context.mouse_y, sx, sy);
					m_status_icon_hover = m_status_icons.slot_at(sx, sy);
				}

				// stamina / hunger hover tooltips: hovering either vertical bar shows its value (hunger as a
				// percentage), like an item tooltip. Hit-tested in the unscaled HUD space (hud_local_point inverts the
				// action-bar scale); drawn last so it sits above the bars + chrome.
				{
					int lx = 0;
					int ly = 0;
					hud_local_point(m_context.mouse_x, m_context.mouse_y, lx, ly);
					const rect stamina_bar{hud_x + hud_stamina_x, hud_y + hud_bar_v_y, hud_bar_v_w, hud_bar_v_h};
					const rect hunger_bar{hud_x + hud_hunger_x, hud_y + hud_bar_v_y, hud_bar_v_w, hud_bar_v_h};
					std::string tip;
					if (stamina_bar.contains(lx, ly))
					{
						tip = std::vformat(std::string(lang::get("world.tooltip.stamina")),
						                   std::make_format_args(m_vitals.sp, m_vitals.max_sp));
					}
					else if (hunger_bar.contains(lx, ly))
					{
						const int pct = m_vitals.max_hunger > 0 ? m_vitals.hunger * 100 / m_vitals.max_hunger : 0;
						tip = std::vformat(std::string(lang::get("world.tooltip.hunger")), std::make_format_args(pct));
					}
					if (!tip.empty())
					{
						font& f = m_context.font_regular;
						constexpr int pad = 4;
						const int bw = f.measure_text(tip) + 2 * pad;
						const int bh = f.get_line_height() + 2 * pad;
						const int bx = std::clamp(m_context.mouse_x + 14, 0, std::max(0, m_context.target.ui_width() - bw));
						const int by = std::max(0, m_context.mouse_y - bh - 4);
						const rect box{bx, by, bw, bh};
						constexpr color border{120, 108, 86, 255};
						target.fill_rect(box, color{18, 16, 14, 235});
						target.fill_rect(rect{box.x, box.y, box.width, 1}, border);
						target.fill_rect(rect{box.x, box.y + box.height - 1, box.width, 1}, border);
						target.fill_rect(rect{box.x, box.y, 1, box.height}, border);
						target.fill_rect(rect{box.x + box.width - 1, box.y, 1, box.height}, border);
						f.draw_text_shadowed(target, tip, box.x + pad, box.y + pad, color{235, 228, 210, 255},
						                     color{0, 0, 0, 255});
					}
				}

			}

			// the NPC conversation bar rides just ABOVE the HUD action bar (non-modal: the world stays
			// visible behind it). Anchored to the SCALED bar top so it holds at any HUD scale and width.
			if (m_npc_bar.active())
			{
				constexpr int npc_bar_hud_gap = 6; // breathing room between the panel and the action bar
				const int hud_top = hud_scale_rect(hud_bar_rect()).y;
				m_npc_bar.render(target, hud_top - npc_bar_hud_gap);
			}

			// modal dialogs (a confirm-revert) dim the screen and sit ON TOP of the HUD; the normal dialogs
			// and the inventory already rendered UNDER the HUD above
			m_dialogs.render_over_hud(target, m_context);
			// item tooltips draw LAST - after the HUD and modals - so a tooltip near the bottom of the screen sits
			// ABOVE the action bar instead of being painted over by it.
			m_dialogs.render_tooltip_overlay(target, m_context);
			// the status icon row's own tooltip, for the same reason and after the same modals: the row sits
			// against the bottom of the view, which is precisely where the bar would paint over it.
			m_status_icons.render_tooltip(target, m_status_icon_hover);

			// teleport fade: a black overlay over EVERYTHING (world, UI, minimap), drawn last. Alpha ramps
			// 0->1 fading out and 1->0 fading in, so the map switch at full black is hidden.
			if (m_warp_fade != warp_fade::none)
			{
				const double progress = (m_warp_fade == warp_fade::out)
				                            ? m_warp_fade_seconds / warp_fade_out_seconds
				                            : 1.0 - m_warp_fade_seconds / warp_fade_in_seconds;
				const auto alpha = static_cast<std::uint8_t>(std::clamp(progress, 0.0, 1.0) * 255.0);
				// the whole window, including any letterbox bars - not just the 640x480 logical view
				target.fill_output(color{0, 0, 0, alpha});
			}
			return;
		}

		// connecting / failed / disconnected: the "entering the world" popup (a normal-tier dialog) over the
		// dusk backdrop. It reads the entering notice, the failure text once mark_enter_failed swapped it in,
		// or the drop notice once mark_connection_lost did; a normal-tier dialog renders here (render_over_hud
		// is for modals, of which there are none on this screen).
		m_dialogs.render_under_hud(target, m_context);
	}

#ifdef DEF_CLAUDE_TESTING
	// The streamed-entity records. net_packet carries a message NAME and a byte count and nothing else, so an
	// attack_event could be timed and counted but never inspected - "B's client saw A land 7 damage" was
	// unassertable, and the only content-bearing evidence (damage_number) names neither attacker nor target
	// and does not fire at all on a MISS. These are what let a two-client test assert that two players
	// actually see each other.
	void in_game_screen::journal_entity_moved(std::uint32_t object_id, int x, int y, bool running)
	{
		journal_record(journal_channel::state_entity, "entity_moved", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("x", x).add("y", y).add("running", running);
		});
	}

	void in_game_screen::journal_entity_stopped(std::uint32_t object_id, int x, int y)
	{
		journal_record(journal_channel::state_entity, "entity_stopped", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("x", x).add("y", y);
		});
	}

	void in_game_screen::journal_entity_facing(std::uint32_t object_id, std::uint8_t direction, bool is_self)
	{
		journal_record(journal_channel::state_entity, "entity_facing_changed", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("direction", direction).add("self", is_self);
		});
	}

	void in_game_screen::journal_entity_hp(std::uint32_t object_id, int hp, int max_hp)
	{
		// remotes only - the local player's HP already reports through player_stat_changed on the state.player
		// channel, and emitting both would double a channel that regen alone keeps busy
		journal_record(journal_channel::state_entity, "entity_hp", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("hp", hp).add("max_hp", max_hp);
		});
	}

	void in_game_screen::journal_entity_equipment(std::uint32_t object_id, std::size_t worn_count)
	{
		journal_record(journal_channel::state_entity, "entity_equipment", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("worn", static_cast<int>(worn_count));
		});
	}

	void in_game_screen::journal_entity_status(const hb::shared::net::entity_status_changed& status, bool is_self)
	{
		journal_record(journal_channel::state_entity, "entity_status", [&](journal_fields& fields)
		{
			fields.add("object_id", status.object_id)
				.add("self", is_self)
				.add("faction", static_cast<int>(status.faction))
				.add("engagement", static_cast<int>(status.engagement))
				.add("criminal_count", status.criminal_count)
				.add("combat_stance", status.combat_stance != 0)
				.add("dead", status.dead != 0);
		});
	}

	void in_game_screen::journal_attack_event(const hb::shared::net::attack_event& event)
	{
		journal_record(journal_channel::state_entity, "attack_event", [&](journal_fields& fields)
		{
			fields.add("attacker_id", event.attacker_id)
				.add("target_id", event.target_id)
				.add("attack_type", static_cast<int>(event.attack_type))
				.add("stance", static_cast<int>(event.stance))
				.add("hit", event.hit != 0)
				.add("killed", event.killed != 0)
				.add("damage", static_cast<int>(event.damage));
		});
	}

	void in_game_screen::journal_attack_request(std::uint32_t target_id, std::uint8_t attack_type,
	                                            bool safe_attack)
	{
		// THE BYTE THIS SWING PUT ON THE WIRE, and the outgoing half attack_event could never supply: the
		// server's echo carries the outcome, never the mode the request asked for, so "did Ctrl reach the
		// packet" was unassertable from the journal at all. Its cast counterpart is spell_release_sent's
		// `safe_attack`, and the pair is what makes the melee/cast divergence provable without a screenshot.
		//
		// The two halves are broken out beside it for the same reason the probe breaks them out: the latch is
		// sticky and the held key is not, so "why was it unsafe" is answerable from one row.
		journal_record(journal_channel::state_player, "attack_request_sent", [&](journal_fields& fields)
		{
			fields.add("target_id", static_cast<std::int64_t>(target_id))
				.add("attack_type", static_cast<int>(attack_type))
				.add("safe_attack", safe_attack)
				.add("safe_attack_toggle", m_context.game.safe_attack)
				.add("ctrl_down", m_context.ctrl_down);
		});
	}

	void in_game_screen::journal_stance_changed()
	{
		journal_record(journal_channel::state_player, "stance_changed", [this](journal_fields& fields)
		{
			const bool combat = m_player.is_combat_stance();
			fields.add("stance", combat ? "combat" : "peace").add("combat", combat);
		});
	}

	void in_game_screen::journal_stance_requested(bool combat)
	{
		journal_record(journal_channel::state_player, "stance_requested", [&](journal_fields& fields)
		{
			fields.add("stance", combat ? "combat" : "peace").add("combat", combat);
		});
	}

	void in_game_screen::journal_facing_requested(std::uint8_t direction)
	{
		journal_record(journal_channel::state_player, "facing_requested", [&](journal_fields& fields)
		{
			fields.add("direction", direction);
		});
	}

	void in_game_screen::journal_stat_deltas()
	{
		agent_journal& journal = agent_journal::get();
		if (!journal.enabled(journal_channel::state_player))
		{
			// the mirror deliberately stays where it was: switching the channel back on then reports every
			// stat that moved while it was off, as one delta each, rather than losing them
			return;
		}
		// the seven primary attributes, in the wire order the server streams them
		static constexpr std::array<std::string_view, 7> attribute_names{"str", "vit", "dex", "int",
		                                                                 "mag", "spi", "agi"};
		const auto report = [](std::string_view stat, std::int64_t value, std::int64_t previous)
		{
			journal_record(journal_channel::state_player, "player_stat_changed", [&](journal_fields& fields)
			{
				fields.add("stat", stat).add("value", value).add("previous", previous);
			});
		};
		const auto compare_int = [&](std::string_view stat, int live, int& mirrored)
		{
			if (live != mirrored)
			{
				report(stat, live, mirrored);
				mirrored = live;
			}
		};
		compare_int("hp", m_vitals.hp, m_journal_vitals.hp);
		compare_int("max_hp", m_vitals.max_hp, m_journal_vitals.max_hp);
		compare_int("mp", m_vitals.mp, m_journal_vitals.mp);
		compare_int("max_mp", m_vitals.max_mp, m_journal_vitals.max_mp);
		compare_int("sp", m_vitals.sp, m_journal_vitals.sp);
		compare_int("max_sp", m_vitals.max_sp, m_journal_vitals.max_sp);
		compare_int("hunger", m_vitals.hunger, m_journal_vitals.hunger);
		compare_int("max_hunger", m_vitals.max_hunger, m_journal_vitals.max_hunger);
		compare_int("level", m_vitals.level, m_journal_vitals.level);
		compare_int("unspent_points", m_stats.unspent_points, m_journal_stats.unspent_points);
		if (m_vitals.experience != m_journal_vitals.experience)
		{
			report("experience", static_cast<std::int64_t>(m_vitals.experience),
			       static_cast<std::int64_t>(m_journal_vitals.experience));
			m_journal_vitals.experience = m_vitals.experience;
		}
		if (m_vitals.experience_next != m_journal_vitals.experience_next)
		{
			report("experience_next", static_cast<std::int64_t>(m_vitals.experience_next),
			       static_cast<std::int64_t>(m_journal_vitals.experience_next));
			m_journal_vitals.experience_next = m_vitals.experience_next;
		}
		for (std::size_t i = 0; i < attribute_names.size(); ++i)
		{
			compare_int(attribute_names[i], m_stats.attributes[i], m_journal_stats.attributes[i]);
		}
	}

	void in_game_screen::journal_cast_click_ignored(int screen_x, int screen_y, std::string_view reason)
	{
		// The whole event is self-explaining on purpose: it names the spell, how much wind-up is left, how
		// long the wind-up is, and the point that was clicked - so the answer to "why did my cast not fire"
		// is the one row, with no follow-up call.
		//
		// `spell` is the ARMED display id and is normally SET, because in the two-step cast the arm outlives
		// the aim click: `aim_sent` means this spell's aim is already on the wire and the server has not
		// answered yet. It is empty only for `charging`, which is the desync case - rooted with the arm
		// already thrown away. `remaining_ms` is what is left of the wind-up, and it no longer gates
		// anything: the aim click is accepted during the wind-up by design.
		const game::tile_coord tile = tile_at_screen(screen_x, screen_y);
		journal_record(journal_channel::client_warnings, "cast_click_ignored", [&](journal_fields& fields)
		{
			fields.add("spell", m_cast_spell_id)
				.add("reason", reason)
				.add("remaining_ms", static_cast<std::int64_t>(m_server_cast_seconds * 1000.0 + 0.5))
				.add("x", screen_x)
				.add("y", screen_y)
				.add("tile_x", static_cast<int>(tile.x))
				.add("tile_y", static_cast<int>(tile.y));
		});
	}

	void in_game_screen::journal_cast_aim(std::uint32_t target_id, game::tile_coord aim,
	                                      game::tile_coord cursor_tile, bool on_self)
	{
		// BOTH TILES, always, because the fault this exists to catch is invisible from either one alone: a
		// cast aimed at a body sends the BODY's tile while the cursor's own ground tile is one to two rows
		// north of it, and a cast on bare ground sends target 0 with the two tiles equal. `cursor_tile_x/y` is
		// therefore not redundant - it is the aim this click WOULD have sent before the entity was consulted.
		//
		// `safe_attack` is the BYTE THIS RELEASE PUT ON THE WIRE, re-sampled from the same accessor
		// send_spell_release read a moment earlier, because the mode is the only thing keeping a player out
		// of their own area spell (spells.md 4.58) and a wrong polarity is invisible from the aim alone.
		// `ctrl_down` rides beside it to make the melee/cast split provable rather than merely asserted: a
		// cast row with ctrl_down true and safe_attack still following the latch IS the evidence that a held
		// Ctrl no longer reaches the cast.
		journal_record(journal_channel::visual_effect, "spell_release_sent", [&](journal_fields& fields)
		{
			fields.add("spell", m_cast_spell_id)
				.add("spell_row_id", static_cast<std::int64_t>(m_cast_spell_row_id))
				.add("target_id", static_cast<std::int64_t>(target_id))
				.add("on_self", on_self)
				.add("safe_attack", spell_safe_attack_armed())
				.add("safe_attack_toggle", m_context.game.safe_attack)
				.add("ctrl_down", m_context.ctrl_down)
				.add("tile_x", aim.x)
				.add("tile_y", aim.y)
				.add("cursor_tile_x", cursor_tile.x)
				.add("cursor_tile_y", cursor_tile.y);
		});
	}

	std::string in_game_screen::agent_probe(int logical_x, int logical_y)
	{
		nlohmann::json probe;
		probe["logical"] = {logical_x, logical_y};
		probe["player_tile"] = {static_cast<int>(m_player.tile_x()), static_cast<int>(m_player.tile_y())};
		probe["combat_stance"] = m_player.is_combat_stance();
		probe["player_dead"] = m_player_dead;
		// SAFE ATTACK MODE, reported as the gates actually read it - and there are now TWO of them, because
		// Ctrl is physical allied combat only (user rule, 2026-09-07). `safe_attack` stays the MELEE value
		// (the Ctrl+A toggle MINUS a held Ctrl) so it keeps agreeing with `attackable` in the SAME reply,
		// which is a melee affordance and does account for the modifier; reporting the bare toggle there once
		// made the probe answer "on" while a held Ctrl was arming real same-faction PvP swings.
		// `safe_attack_spell` is the byte a cast would put on the wire - the latch alone - so a caller can see
		// the two diverge under a held Ctrl instead of inferring it. The halves are broken out beside them so
		// "why is it unsafe" is answerable without a second call: the toggle is sticky, the held key is not.
		//
		// The polarity is 4.58's: TRUE means allies and the caster are protected. This replaces the
		// `force_attack` / `force_attack_toggle` pair, which meant the opposite.
		probe["safe_attack"] = melee_safe_attack_armed();
		probe["safe_attack_spell"] = spell_safe_attack_armed(); // the cast's value: the latch, Ctrl ignored
		probe["safe_attack_toggle"] = m_context.game.safe_attack;            // the sticky Ctrl+A mode on its own
		probe["ctrl_down"] = m_context.ctrl_down;               // hardware Ctrl or the bridge's modifier latch

		// THE TWO ILLUSION STATES, because neither is answerable from a screenshot. A nameplate colour has to
		// be read out of pixels to be asserted, and the movement mirror has NO pixels at all - the only thing
		// it changes is which tile a click resolves to, which is invisible until the player has already
		// walked. Both are reported as the LOCAL PLAYER'S own state, which is where the statuses live.
		probe["illusion_disguises_factions"] = illusion_disguises_factions();
		probe["illusion_inverts_movement"] = illusion_inverts_movement();
		// THE THIRD ONE IS THE LEAST ANSWERABLE OF ALL FROM A PICTURE: under `masks_identity` every other
		// player is drawn wearing the viewer's own body and gear, so a screenshot of a successful disguise is
		// a screenshot of an ordinary crowd - the harness cannot tell it from "the spell did nothing" without
		// being told what the viewer is carrying.
		probe["illusion_masks_identity"] = illusion_masks_identity();

		// HUD hit-test first: a click on the bottom bar is consumed before any world command (see handle_event),
		// so report whether this point lands on the bar and specifically on the stance toggle.
		int hud_px = 0;
		int hud_py = 0;
		hud_local_point(logical_x, logical_y, hud_px, hud_py);
		const bool on_hud = hud_bar_rect().contains(hud_px, hud_py);
		probe["on_hud"] = on_hud;
		if (on_hud)
		{
			probe["on_stance_button"] = hud_stance_rect().contains(hud_px, hud_py);
		}
		else
		{
			// the world tile the point resolves to (the same tile_at_screen a real click uses), plus any
			// attackable creature whose silhouette it lands on - so the harness can aim a move/attack exactly.
			const game::tile_coord tile = tile_at_screen(logical_x, logical_y);
			probe["world_tile"] = {static_cast<int>(tile.x), static_cast<int>(tile.y)};
			// WHERE A GROUND CLICK HERE WOULD ACTUALLY SEND THE PLAYER. Equal to world_tile normally, and the
			// reflection through the player under Illusion Movement - so a harness asserts the mirror by
			// reading one field instead of clicking and watching where the character ends up.
			const game::tile_coord walk_to = illusion_mirror_goal(tile);
			probe["walk_goal_tile"] = {static_cast<int>(walk_to.x), static_cast<int>(walk_to.y)};
			// the same pick a real click resolves, reported with BOTH verdicts separately: identify admits a
			// player and a corpse, target does not, and a harness that only ever saw "attackable" could not
			// tell "nothing is there" from "there is a player there I may not swing at".
			const cursor_pick hit = pick_at(logical_x, logical_y);
			if (hit.identifiable)
			{
				// `entity_id` is THE id of whatever was picked, always present. `creature_id` is the older
				// name kept for the harnesses that read it, and it now appears only when the pick really is
				// a creature - a player used to be reported as a "creature_id", which reads as a mis-pick to
				// anyone who has not memorised that the key predates players being pickable at all.
				probe["entity_id"] = hit.id;
				if (!hit.is_player)
				{
					probe["creature_id"] = hit.id;
				}
				probe["is_player"] = hit.is_player;
				probe["dead"] = hit.dead;
				probe["identifiable"] = true;
				probe["attackable"] = hit.attackable;
				probe["interactable"] = hit.interactable;
				// AND WHETHER A CLICK WOULD REACH IT. `attackable` is the permission verdict alone, so a
				// harness reading it in isolation once concluded "attackable: true, twenty clicks, zero
				// swings" - the entity was behind our own sprite and the click became a self-pickup. This is
				// the missing half: `self_hides_pick` true means a click here picks up instead of striking.
				const self_pick self = self_pick_at(logical_x, logical_y, hit);
				probe["on_self_sprite"] = self.on_sprite;
				probe["self_hides_pick"] = self.hides_pick;
				if (const remote_entity* remote = remote_of(hit.id); remote != nullptr)
				{
					probe["name"] = remote->display_name;
					if (remote->sim != nullptr)
					{
						// WHAT THE NAMEPLATE WOULD SAY, resolved through the SAME viewed_identity_of the plate
						// itself draws from - so this cannot drift from what is on screen, and a harness never
						// has to read a colour out of a screenshot. `true_faction` sits beside it so the LIE is
						// the assertion: under Illusion the two differ and plate_relationship reads friendly.
						// faction values are shared/game/entity.h's enum (0 traveler, 1 neutral, 2 enemy,
						// 3 aresden, 4 elvine).
						const game::entity& subject = *remote->sim;
						const game::combatant_identity shown = viewed_identity_of(subject, hit.is_player);
						game::combatant_identity plate = shown;
						plate.invulnerable = false; // the plate's own rule: a keeper reads by faction, not green
						const game::relationship rel =
							game::compute_relationship(identity_of(m_player, true), plate);
						probe["true_faction"] = static_cast<int>(subject.get_faction());
						probe["plate_faction"] = static_cast<int>(shown.team);
						probe["plate_criminal"] = hit.is_player && shown.criminal_count > 0;
						probe["plate_relationship"] = rel == game::relationship::enemy      ? "enemy"
						                              : rel == game::relationship::friendly ? "friendly"
						                                                                    : "neutral";
						// AND THE TWO LINES AS TEXT, through the SAME helpers the plate draws from. The
						// numeric fields above cannot express either half of the identity mask: under
						// `masks_identity` the name line reads the masked placeholder and no faction number
						// changes at all, and under `disguises_factions` the second line is one fixed string
						// that `plate_relationship` - still computed, still reported - no longer describes.
						// `name` above stays the entity's TRUE display name, so a harness asserts the lie by
						// the two disagreeing.
						probe["plate_name"] = plate_name_of(*remote);
						probe["plate_allegiance"] = plate_allegiance_of(subject, hit.is_player);
					}
				}
			}
		}
		// EVERY LIVE GROUND-FIELD CELL, not just the one under the point. A field's correctness is invisible
		// to a screenshot - "it joined mid-loop instead of replaying the ignition" and "it is still in its
		// repeating stage" are statements about which frame of which stage is showing, and a picture of a
		// fire answers neither. The whole set rather than the probed tile because the tests that matter are
		// about the SET: walk out of view and back (the same cells, no replayed intro), overlap two fields
		// (one flame, or two), watch a wall die raggedly.
		nlohmann::json fields = nlohmann::json::array();
		for (const spell_player::field_cell_report& cell : m_spells.field_cells())
		{
			nlohmann::json row;
			row["cell"] = cell.cell_id;
			row["field"] = cell.field_id;
			row["effect"] = cell.effect;
			row["tile"] = {cell.tile_x, cell.tile_y};
			row["frame"] = cell.frame;
			row["stage"] = cell.stage_index;
			row["repeating"] = cell.repeating;
			row["life"] = cell.life_seconds;
			row["hold"] = cell.hold_seconds;
			fields.push_back(std::move(row));
		}
		probe["ground_fields"] = std::move(fields);
		return probe.dump();
	}

	screen::agent_identity in_game_screen::agent_local_identity() const
	{
		// m_character is what we asked to enter the world AS (the name the world server keyed the session
		// on); m_player.id() is the object id it answered with, and stays 0 until apply_spawn. Reported
		// separately so a pre-spawn client still names its character rather than looking like a menu.
		agent_identity identity;
		identity.character = m_character;
		identity.object_id = m_phase == phase::entered ? m_player.id() : 0;
		return identity;
	}

	bool in_game_screen::agent_debug_kill()
	{
		if (!m_networked || m_phase != phase::entered)
		{
			return false; // nobody to ask: a local test has no server, and a pre-entry session has no character yet
		}
		// Deliberately the whole implementation. Nothing local is set - not m_player_dead, not the dying
		// action, not the revive dialog - because the server answers this with the ordinary attack_event
		// (attacker 0, killed) and entity_hp (hp 0) a creature's lethal blow sends, and those already call
		// mark_local_player_dead. Anticipating the death here would test the half that already works while
		// hiding whether the server's gate was ever reached, and would put the client into a dead state the
		// server might not share.
		const hb::shared::net::debug_kill_request request;
		m_connection.queue(request.serialize());
		hb::log::info("testing kill requested - asking the server to kill the local player");
		return true;
	}

	std::vector<agent_widget> in_game_screen::agent_widgets()
	{
		// A modal window swallows every event, and the bar does nothing at all before the world is entered:
		// both are "drawn but dead", which is what enabled is for.
		const bool modal = m_dialogs.has_modal();
		const bool live = m_phase == phase::entered && !modal;

		// THE HUD ACTION BAR IS REPORTED BEFORE THE WINDOWS, because that is now the order handle_event
		// offers a press in: the bar renders between the manager's two passes, so it is above every
		// normal-tier window. A modal is the exception - it draws over the bar AND swallows everything - so
		// with one up the windows go first and every HUD entry reports disabled.
		//
		// The HUD is authored in a 638x80 space anchored to the window's bottom-centre and drawn through the
		// action-bar scale, so every rect goes out through hud_scale_rect - the same mapping hud_local_point
		// inverts for a real click. Reporting the authored rects would be right only at scale 1.0.
		const hud_transform transform = hud_bg_transform();
		sprite& hud = m_context.ui_widgets[ui_widgets::hud];
		std::vector<agent_widget> screen_widgets;

		add_widget_value(screen_widgets, "hud.stance", widget_kind::button, {},
		                 hud_scale_rect(transform, hud_stance_rect()),
		                 std::string(m_player.is_combat_stance() ? "combat" : "peace"),
		                 live && !m_player_dead); // a dead player cannot change stance until revive

		// The action grid, named by what each cell DOES rather than by its position, because the position is
		// the thing most likely to move. The two cells with no bound action yet keep an index-based id.
		const std::array<std::string_view, hud_grid_cols * hud_grid_rows> cell_ids{
			"hud.character", "hud.inventory", "hud.spellbook", "hud.action3", "hud.action4", "hud.settings"};
		for (int cell = 0; cell < hud_grid_cols * hud_grid_rows; ++cell)
		{
			// the icon cells carry no text of their own - the id is the handle here, which is exactly why the
			// widget record allows an empty label
			add_widget(screen_widgets, std::string(cell_ids[cell]), widget_kind::button, {},
			           hud_scale_rect(transform, hud_action_cell_rect(hud, cell)), live);
		}

		// The status icon row, mapped through the SAME transform the bar's own cells are: it is laid out in
		// HUD-local space, so a report of its authored rects would be right only at scale 1.0. The icons are
		// display-only - nothing clicks them - so they report as slots rather than buttons, and `live` still
		// gates them because a modal covers them like everything else on the bar.
		m_status_icons.agent_widgets(screen_widgets,
		                             [this, &transform](const rect& r) { return hud_scale_rect(transform, r); });

		// The NPC conversation bar comes after the HUD because handle_event reaches it later: the HUD press
		// returns before the bar is offered the click, so a bar button overlapped by the HUD would lose - and
		// the report has to read as "what a click would reach". Its rects are already in logical screen space
		// (it is not a scaled dialog), so nothing maps them.
		m_npc_bar.agent_widgets(screen_widgets, live);
		set_widget_owner(screen_widgets, 0, "screen:in_game"); // the dialog entries already name themselves

		std::vector<agent_widget> windows = m_dialogs.agent_widgets(m_context);
		std::vector<agent_widget> out;
		out.reserve(screen_widgets.size() + windows.size());
		std::vector<agent_widget>& first = modal ? windows : screen_widgets;
		std::vector<agent_widget>& second = modal ? screen_widgets : windows;
		out.insert(out.end(), std::make_move_iterator(first.begin()), std::make_move_iterator(first.end()));
		out.insert(out.end(), std::make_move_iterator(second.begin()), std::make_move_iterator(second.end()));
		return out;
	}
#endif

} // namespace hb::client
