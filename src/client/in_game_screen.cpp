#include "in_game_screen.h"

#include "asset_ids.h"
#include "content_cache.h"
#include "graphics_settings.h"
#include "entity_renderer.h"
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
#include "light_emitters.h"
#include "minimap_dialog.h"
#include "object_tree_table.h"
#include "portrait.h"
#include "revive_dialog.h"
#include "settings_dialog.h"
#include "shop_dialog.h"
#include "sound_manager.h" // the positional-audio listener rides the camera center
#include "sprite.h"
#include "stat_allocate_dialog.h"
#include "tile_sheet_set.h"
#include "ui_effects.h" // make_glow (the player's night-vision pool)

#include "shared/game/creature.h"
#include "shared/game/dialogue.h"
#include "shared/game/entity_registry.h"
#include "shared/game/item.h"
#include "shared/game/object_registry.h"
#include "shared/game/relationship.h"
#include "shared/game/shop.h" // the shared economy rules (the gold item id + the repair-cost formula)
#include "shared/game/tile_registry.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <memory>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <limits>
#include <optional>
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
// the NAME line (line 1): white, or red when the entity is a flagged criminal player (the original keeps the
// name white and shows the "Criminal" status on the faction line; we additionally redden the name itself).
constexpr color name_line_color{255, 255, 255, 255};
constexpr color name_line_criminal{255, 0, 0, 255};
constexpr int nameplate_line_gap_pixels = 1;             // vertical gap between the name and faction lines

// cursor sprite frames (ui_widgets::cursor) by intent, per design/combat_design.md section 7. The art is
// the original interface cursor sheet (frames 0-12); these are the meaningful ones for combat.
constexpr int cursor_frame_default = 0;     // plain pointer
constexpr int cursor_frame_grab_1 = 1;      // grab hand, animation frame A (over a ground item)
constexpr int cursor_frame_grab_2 = 2;      // grab hand, animation frame B
constexpr int cursor_frame_sword = 3;       // attack an attackable target
constexpr int cursor_frame_friendly = 4;    // a friendly ally (no attack)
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
// damage numbers: the original's distinct YELLOW, converted 1:1 from its source. The original authored
// colour-table entry [13] as RGB(85,85,8) "Yellow", packed to RGB565 (components R5=10, G6=21, B5=1),
// then drew the damage text at x2 brightness in 565-space (its colour "hack") -> components (20,42,2) ->
// bit-replicated back to RGBA8888 = (165,170,16). It was also slightly alpha-blended (peak alpha < full).
constexpr color damage_number_color{165, 170, 16, 255};
constexpr color heal_number_color{86, 222, 96, 255};   // green "+N" for an HP gain (regen / potion), same style
constexpr int damage_number_base_alpha = 224;          // peak alpha (slightly translucent, like the original)
constexpr int damage_number_head_gap_pixels = 6;       // gap between the silhouette top (head) and the number
constexpr int name_font_reduction_pixels = 3;          // shrink the name label by this many px (2-4 range)
constexpr double damage_number_lifetime_seconds = 1.1;
constexpr double damage_number_pop_seconds = 0.16;     // pop-in (scale overshoot) duration
constexpr double damage_number_pop_start_scale = 0.35; // initial size at the start of the pop
constexpr int damage_number_rise_pixels = 26;          // graceful slide distance over its life (logical px)
constexpr double damage_number_fade_start = 0.55;      // fraction of life before it begins fading out
constexpr int damage_number_prominent_threshold = 12;  // >= this uses the full/chosen font; below is small
constexpr double damage_number_low_scale = 0.7;        // size multiplier for low (< threshold) damage numbers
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
// corpse fade-out: once the server retires a slain creature (entity_vanished), its body fades over this
// long instead of popping. The server holds the corpse for combat.corpse_linger_seconds before that.
constexpr double corpse_fade_seconds = 0.5;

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

// the in-game HUD bar (ui_widgets::hud): a 640x82 strip flush across the bottom of the view. The
// element offsets are HUD-local and were derived from the reference composite (new_hud_bar.png).
constexpr int hud_width = 640;
constexpr int hud_height = 82;
constexpr int hud_x = 0;
constexpr int hud_y = view_height - hud_height + 1; // 399: nudged 1px down from flush (bottom edge clips)
// HUD element positions, measured from the official composited bar (working/HD_action_bar copy.png, 734px
// wide) and scaled into the 640px logical HUD by 640/734 = 0.872. The portrait_frame is now the WHOLE left
// cluster (portrait ring + HP/MP bar grooves), so it seats at the bar's left edge, not the old x=29.
// portrait_frame is the whole left cluster (portrait ring + the two empty HP/MP grooves). Its disc sits at
// design-offset x30/y30 inside the frame and its grooves at x64,y10(HP)/y34(MP); it must seat at x29 so the
// disc clears the fixed left end-cap (which lives in frame 0 at design x2-51) and lands at design center
// ~x59, and so the grooves register horizontally under the absolute-positioned HP/MP fills at hp_x. The
// fills are drawn at their own absolute hp_x/mp_y (NOT relative to this frame), so they do NOT move with it.
// All values measured from the official composite (working/HD_action_bar copy.png, 734px) * 640/734 = 0.872.
constexpr int hud_portrait_x = 29;
constexpr int hud_portrait_y = 12;
constexpr int hud_hp_x = 93; // nudged 1px left to seat the fill exactly inside the groove (HP + MP share this x)
constexpr int hud_hp_y = 24;
constexpr int hud_mp_y = 47;
constexpr int hud_bar_h_w = 143; // HP/MP fill width
constexpr int hud_bar_h_h = 15;  // HP/MP fill height
constexpr int hud_stamina_x = 241; // nudged 1px left to match the HP/MP groove seating
constexpr int hud_hunger_x = 248;  // nudged 1px left to match the HP/MP groove seating
constexpr int hud_bar_v_y = 21;
constexpr int hud_bar_v_w = 6;  // stamina/hunger fill width
constexpr int hud_bar_v_h = 44; // stamina/hunger fill height
constexpr int hud_stance_x = 472;
constexpr int hud_stance_y = 19;
constexpr int hud_stance_size = 45;
constexpr int hud_grid_x = 520;
constexpr int hud_grid_y = 22;
constexpr int hud_grid_cols = 3; // the action grid; cell sizes/positions come from the sliced cell frames
constexpr int hud_settings_cell = 5; // the bottom-right action cell opens the Settings window (user rule)
constexpr int hud_inventory_cell = 1; // the (row 0, col 1) action cell toggles the inventory window
constexpr int hud_character_cell = 0; // the (row 0, col 0) action cell opens the Character window
constexpr int hud_grid_rows = 2;
constexpr int hud_exp_x = 20; // nudged 1px left to sit centered in its groove
constexpr int hud_exp_y = 71; // the bottom strip of the HUD background (raised 2px to seat in its groove)
constexpr int hud_exp_w = 598;      // the full exp-bar width; the green fill clips within this
constexpr int hud_exp_layer_dy = 1; // the green + gloss sit this far inside the black background
constexpr int hud_status_x = 257; // the decorative scrollwork inset over the wooden middle
constexpr int hud_status_y = 21;
// the round level-badge medallion, seated over the portrait disc's bottom-right (the disc centers at hud-
// local ~(63,42) with radius ~29; this seats the 27px badge so its centre lands on the disc's lower-right rim)
constexpr int hud_level_x = 68;
constexpr int hud_level_y = 49;
// the character head portrait fills the portrait ring (disc centre ~(60,42)); a touch inside the ~29px
// ring so the head's silhouette sits within the chrome (cx nudged 3px left of the frame's geometric 63 to
// sit centred within the ring art; the level badge tracks the ring, not this disc, so it is unaffected)
constexpr int hud_portrait_disc_cx = 60;
constexpr int hud_portrait_disc_cy = 42;
constexpr int hud_portrait_disc_r = 26;
constexpr float hud_level_number_px = 11.0f; // the level digits centered on the medallion's dark face

// HUD value-text shared across the HP/MP + exp read-outs (drawn additively as a soft highlight over the bar)
constexpr float bar_number_px = 12.0f;                // HP/MP + exp value text height, in HUD-local pixels
constexpr color bar_number_color{205, 220, 235, 255}; // a cool near-white glow under ADD blend
constexpr int bar_number_right_margin = 4;            // gap from the HP/MP value to the bar's right end
// the map-name band is the one non-additive HUD label: a flat draw under a 1px drop shadow
constexpr color hud_number_shadow_color{0, 0, 0, 200};
constexpr float hud_number_shadow_offset = 1.0f;

[[nodiscard]] rect hud_bar_rect()
{
	return rect{hud_x, hud_y, hud_width, hud_height};
}

[[nodiscard]] rect hud_stance_rect()
{
	return rect{hud_x + hud_stance_x, hud_y + hud_stance_y, hud_stance_size, hud_stance_size};
}

// the screen rect of action-grid cell `index` (0..5, row-major), sized + placed from its sliced cell frame
[[nodiscard]] rect hud_action_cell_rect(sprite& hud, int index)
{
	const int col = index % hud_grid_cols;
	const int row = index / hud_grid_cols;
	int x = hud_x + hud_grid_x;
	for (int c = 0; c < col; ++c)
	{
		x += static_cast<int>(hud.get_frame(ui_widgets::hud_action_first + row * hud_grid_cols + c).logical_width());
	}
	const auto cell = hud.get_frame(ui_widgets::hud_action_first + index);
	return rect{x, hud_y + hud_grid_y + row * static_cast<int>(cell.logical_height()),
	            static_cast<int>(cell.logical_width()), static_cast<int>(cell.logical_height())};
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

// The player's night-vision pool (the atmospheric see-better-close-by falloff): the radial glow's
// reach in world pixels (user-tuned: doubled to 840 so the pool's soft reach spans the whole view,
// with the falloff carrying the edges into the far darkness) and the baked falloff's resolution.
constexpr float night_glow_radius = 840.0f;
constexpr int night_glow_texture_size = 256;

// Object-mounted light sources - real lights punched into the night layer. WHICH objects glow, where
// their emitters and ambient pool centers sit (both art-local), the pool radii, and the brightness all
// come from stage/client/data/light_emitters.json (light_emitters.h) - authored data, never code.
// Each light draws as: an ambient FLOOR POOL (lighten/max blend, so neighbouring pools merge like
// bubbles), a bright SOURCE HALO at the emitter, and a post-composite FLAME CORE - all breathing on one
// organic flame flicker, phase seeded per tile (and per head) so neighbours never pulse in sync.
// the floor pool's intensity multiplier at brightness 1.0 (headroom keeps the flicker peak unclipped);
// with the lighten blend the intensity rides the tint's RGB, not an alpha
constexpr float flame_floor_intensity = 0.9f;
// the compact bright halo around the emitter itself (the visible source) - shared art-scale radii,
// scaled by each light's brightness only through intensity, never size
constexpr float flame_halo_radius_x = 56.0f;
constexpr float flame_halo_radius_y = 44.0f;
// The source halo runs 50% brighter than one additive pass can express (user spec): the total is split
// across stacked passes - additive blending sums them, so the pair lands the exact overdriven intensity.
constexpr int flame_halo_alpha = 240;
constexpr float flame_halo_intensity = 1.5f;
// The flame CORE: a small near-white bloom added OVER the composited world at the emitter. The light
// layer MULTIPLIES the scene, so it can never push the glass head past its own art brightness - the
// glow reads as sitting behind the lamp. Only an additive pass on top can over-expose the glass and put
// the flame visibly INSIDE it (user spec). Sized as a fraction of the halo, tint slid toward white,
// faded out with daylight like every night light.
constexpr float flame_core_scale = 0.4f;   // core radii as a fraction of the halo radii
constexpr float flame_core_whiten = 0.65f; // how far the tint slides toward pure white
constexpr int flame_core_alpha = 235;
// A lamp's shadow strength right at the post (full night, brightness 1.0): clearly above the moon's
// 0.35, so up close the flame owns the caster. It falls off quadratically toward the pool edge,
// handing the caster back to the moon roughly two-thirds out.
constexpr double lamp_shadow_opacity = 0.55;
// Flicker phase seeds: tile-position multipliers (plus a per-head offset for multi-headed posts)
// spread every flame's phase so neighbours never pulse in sync.
constexpr double flame_phase_per_tile_x = 13.7;
constexpr double flame_phase_per_tile_y = 7.3;
constexpr double flame_phase_per_head = 5.1;

// One visible lamp light's per-frame glow placement - gathered once so the floor-pool, halo, and
// post-composite core passes all reuse the same math (and the same breathing flame).
struct lamp_glow
{
	const light_emitters::light_source_def* light;
	float emitter_x; // screen space
	float emitter_y;
	float pool_x; // the ambient pool's center (authored art-local, resolved to screen space)
	float pool_y;
	double flame;
};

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

// The sideways shear at a given art row (art-local y, 0 = the frame's top).
[[nodiscard]] double tree_sway_offset(double art_y, double frame_height, double time, double phase)
{
	const double height_fraction =
		frame_height > 0.0 ? std::clamp(1.0 - art_y / frame_height, 0.0, 1.0) : 0.0;
	const double amplitude =
		tree_sway_max_pixels * std::pow(height_fraction, tree_sway_trunk_exponent);
	const double wave = tree_sway_weight_a * std::sin(time * tree_sway_speed_a + phase)
	    + tree_sway_weight_b * std::sin(time * tree_sway_speed_b + phase * 1.7);
	return amplitude * wave;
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
constexpr float firefly_glow_radius = 14.0f; // the night light-layer pool around each bug
constexpr int firefly_glow_alpha = 90;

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
	case msg::object_appeared:
	case msg::object_vanished:
	case msg::ground_item_appeared:
	case msg::ground_item_vanished:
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

} // namespace

in_game_screen::in_game_screen(screen_context& context, std::string world_host,
                               std::uint16_t world_port, std::string ticket, std::string character)
	: screen(context), m_character(std::move(character)),
	  m_camera(view_width, view_height, character_anchor_x, character_anchor_y, tile_pixels),
	  m_hitmask(context.archives, context.entity_registry)
{
	m_context.audio.play_ambiance_bed(""); // entering the world ends the shared menu ambiance bed
	m_camera.follow(m_player); // the view tracks the local player by default
	reset_session_view_state(); // a clean dev view-state + run latch for this enter
	apply_camera_zoom(default_camera_zoom); // seat the hard-coded zoom (view size + radii); not a user setting
	register_dialogs();        // before any open() (load_world_map opens the minimap, capture hooks open more)
	m_dialogs.open(dialog_id::entering); // the "entering the world" popup, shown until we spawn (or entry fails)
	m_networked = true;        // connected play: predicted steps are validated by the world server
	// the conversation bar's buttons route straight to the wire senders; a SHOP offering opens the shop
	// instead of entering the talk tree (the kind resolves from the dialogue cache)
	m_npc_bar.on_offering = [this](std::uint32_t guid, std::uint32_t id)
	{
		if (offering_kind_of(guid, id) == game::offering_kind::shop)
		{
			send_shop_open_request(guid, id);
			return;
		}
		send_npc_offering_request(guid, id);
	};
	m_npc_bar.on_choice = [this](std::uint32_t guid, std::uint32_t id)
	{ send_npc_choice_request(guid, id); };
	m_npc_bar.on_leave = [this](std::uint32_t guid) { send_npc_leave_request(guid); };
#ifdef DEF_CLAUDE_TESTING
	m_auto_move_on_enter = m_context.auto_move_after_enter; // end-to-end move-protocol test hook
	// floating-number capture hook (std::getenv is portable; MSVC's C4996 is a false alarm here)
#pragma warning(suppress : 4996)
	m_damage_demo = std::getenv("HB_DAMAGE_DEMO") != nullptr;
#pragma warning(suppress : 4996)
	m_open_inventory_on_enter = std::getenv("HB_OPEN_INVENTORY") != nullptr; // auto-open the bag for capture
#pragma warning(suppress : 4996)
	m_open_charsheet_on_enter = std::getenv("HB_OPEN_CHARSHEET") != nullptr; // auto-open the Character window
#pragma warning(suppress : 4996)
	m_open_allocate_on_enter = std::getenv("HB_OPEN_ALLOCATE") != nullptr; // auto-open the Level-Up window
#pragma warning(suppress : 4996)
	m_auto_equip_on_enter = std::getenv("HB_AUTO_EQUIP") != nullptr; // equip the first bag item (equip-path test)
	// npc-dialogue hook: approach + open the nearest interactable NPC without a mouse ("menu" stops at
	// the greeting menu, "node" enters the talk tree, "tour" runs the full round trip incl. leave). An
	// optional ",<seconds>" delays the interact so a capture lands at a chosen reveal beat.
#pragma warning(suppress : 4996)
	if (const char* npc_talk = std::getenv("HB_NPC_TALK"))
	{
		m_npc_talk_demo = npc_talk;
		if (const std::size_t comma = m_npc_talk_demo.find(','); comma != std::string::npos)
		{
			m_npc_demo_delay_seconds = std::atof(m_npc_talk_demo.c_str() + comma + 1);
			m_npc_talk_demo.resize(comma);
		}
		hb::log::info("npc talk hook: mode '{}' (delay {:.1f}s)", m_npc_talk_demo, m_npc_demo_delay_seconds);
	}
	// shop round-trip hook: approach the named keeper, open its shop, run one action (see in_game_screen.h)
#pragma warning(suppress : 4996)
	if (const char* shop_demo = std::getenv("HB_SHOP"))
	{
		m_shop_demo_npc = shop_demo;
		m_shop_demo_action = "open";
		if (const std::size_t comma = m_shop_demo_npc.find(','); comma != std::string::npos)
		{
			m_shop_demo_action = m_shop_demo_npc.substr(comma + 1);
			m_shop_demo_npc.resize(comma);
		}
		hb::log::info("shop hook: npc '{}' action '{}'", m_shop_demo_npc, m_shop_demo_action);
	}
	// combat hook: keep attacking the nearest attackable creature (durability-wear round trip)
#pragma warning(suppress : 4996)
	m_auto_attack = std::getenv("HB_ATTACK") != nullptr;
	// light capture hook: HB_LIGHT=<time>[,<wobble>[,overlay]] poses the day-night cycle (0.5 = noon,
	// night at both ends - the Debug-tab slider's units) so headless screenshots can set the hour
#pragma warning(suppress : 4996)
	if (const char* light_spec = std::getenv("HB_LIGHT"))
	{
		double time = m_context.game.debug_light_time;
		double wobble = m_context.game.debug_light_wobble;
		char overlay[16] = {};
		const int parsed = sscanf_s(light_spec, "%lf,%lf,%15s", &time, &wobble, overlay,
		                            static_cast<unsigned>(sizeof overlay));
		if (parsed >= 1)
		{
			m_context.game.debug_light_time = time;
			m_context.game.debug_light_wobble = wobble;
			m_context.game.debug_light_overlay = overlay[0] != '\0';
			m_light_hook = true; // the posed hour overrides the server clock for this capture
			hb::log::info("light hook: time {:.2f} wobble {:.2f} overlay {}", time, wobble,
			              m_context.game.debug_light_overlay);
		}
	}
	// capture hook: label every streamed object with its display id; the value "probe" also targets
	// the object nearest the player and reads its art-center pixels (the middle-click flow, headless)
#pragma warning(suppress : 4996)
	if (const char* object_ids = std::getenv("HB_OBJECT_IDS"))
	{
		m_context.game.debug_object_ids = true;
		m_object_probe_demo = std::string_view(object_ids) == "probe";
	}
	// weather capture hook: HB_WEATHER=<clouds 0-3>,<weather 0-4>[,strobe] poses the sky (the
	// Debug-tab dropdowns' indices); "strobe" chains lightning back-to-back so any frame lands in one
#pragma warning(suppress : 4996)
	if (const char* weather_spec = std::getenv("HB_WEATHER"))
	{
		int clouds = m_context.game.debug_cloud_density;
		int weather = m_context.game.debug_weather;
		char strobe[16] = {};
		if (sscanf_s(weather_spec, "%d,%d,%15s", &clouds, &weather,
		             strobe, static_cast<unsigned>(sizeof strobe)) >= 1)
		{
			m_context.game.debug_cloud_density = clouds;
			m_context.game.debug_weather = weather;
			m_weather.set_lightning_strobe(strobe[0] != '\0');
			m_weather_hook = true; // the posed sky overrides the server weather for this capture
			hb::log::info("weather hook: clouds {} weather {} strobe {}", clouds, weather,
			              strobe[0] != '\0');
		}
	}
#endif
	if (!m_connection.begin(world_host, world_port))
	{
		mark_enter_failed();
		return;
	}
	// prime the world-enter content cache FIRST, before the world_enter claim (design/plans/cache-system.md):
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

#ifdef DEF_CLAUDE_TESTING
in_game_screen::in_game_screen(screen_context& context, local_test test)
	: screen(context), m_local_test(true), m_character("observer"),
	  m_camera(view_width, view_height, character_anchor_x, character_anchor_y, tile_pixels),
	  m_hitmask(context.archives, context.entity_registry)
{
	m_context.audio.play_ambiance_bed(""); // entering the world ends the shared menu ambiance bed
	m_camera.follow(m_player); // the view tracks the spawned player by default
	reset_session_view_state(); // a clean dev view-state + run latch for this enter (test modes set theirs below)
	apply_camera_zoom(default_camera_zoom); // seat the hard-coded zoom (view size + radii); not a user setting
	register_dialogs(); // before any open() (incl. load_world_map's minimap + the local-test seeding below)
	// no servers: load the named map locally, stand at its center, go straight to entered so the
	// renderer / minimap can be measured on any map (load_world_map builds the atlas + loads the
	// minimap's pre-baked LOD pyramid pak)
	m_active_holiday = test.season; // select a holiday overlay for a verification capture
	m_map_name = std::move(test.map_name);
	load_world_map();
	if (m_map.width > 0 && m_map.height > 0)
	{
		// spawn at the requested tile, or the map center when unspecified (negative)
		const int spawn_x =
			test.spawn_x >= 0 ? std::min(test.spawn_x, m_map.width - 1) : m_map.width / 2;
		const int spawn_y =
			test.spawn_y >= 0 ? std::min(test.spawn_y, m_map.height - 1) : m_map.height / 2;
		m_player.set_tile(static_cast<std::int16_t>(spawn_x), static_cast<std::int16_t>(spawn_y));
	}
	m_player.start_action(game::entity_action::stand_peace);
	// placeholder pools so the vital bars are visible in the server-less map/HUD test (incl. a partial exp bar)
	m_vitals = {51, 72, 27, 27, 30, 30, 100, 100, 40, 100, 1};
	m_phase = phase::entered;

#ifdef DEF_CLAUDE_TESTING
	// HB_VITALS=<hp>,<mp>,<sp>,<hunger> overrides the current vital pools (maxes stay at the placeholders
	// above) so the HUD-bar fills can be posed empty / partial / full for alignment captures.
#pragma warning(suppress : 4996)
	if (const char* vitals_spec = std::getenv("HB_VITALS"))
	{
		int hp = m_vitals.hp;
		int mp = m_vitals.mp;
		int sp = m_vitals.sp;
		int hunger = m_vitals.hunger;
		if (sscanf_s(vitals_spec, "%d,%d,%d,%d", &hp, &mp, &sp, &hunger) >= 1)
		{
			m_vitals.hp = hp;
			m_vitals.mp = mp;
			m_vitals.sp = sp;
			m_vitals.hunger = hunger;
		}
	}
#endif

	if (test.mode == "inventory")
	{
		// + a settings dialog first, then the inventory ON TOP (opened last = topmost), to confirm the HUD
		// sits over both and the manager's z-order works for the ported inventory.
		m_dialogs.open(dialog_id::settings);
		// seed a couple of bag items so the ported inventory shows real icons (the local test has no server)
		panel_item dagger;
		dagger.guid = 1;
		dagger.display_id = 1; // dirk
		dagger.pos_x = 24;
		dagger.pos_y = 24;
		dagger.equip_position = 8;
		dagger.name = "Dagger";
		panel_item shield;
		shield.guid = 2;
		shield.display_id = 22; // woodshield
		shield.pos_x = 70;
		shield.pos_y = 24;
		shield.equip_position = 7;
		shield.name = "Wooden Shield";
		m_owned_items = {dagger, shield};
		m_dialogs.open(dialog_id::inventory);
	}

	if (test.mode == "bigmap")
	{
		m_dialogs.open(dialog_id::big_map); // server-less screenshot of the big-map dialog
	}

	if (test.mode == "trees")
	{
		// a seeded grove + a lamp post around the spawn: server-less verification of the tree canopy
		// sway and the circling fireflies (placements are server-streamed, so the local test seeds
		// its own - the same pattern the inventory mode uses for items)
		const int center_x = m_player.tile_x();
		const int center_y = m_player.tile_y();
		constexpr std::uint16_t grove_trees[] = {20, 88, 212, 64};
		constexpr int grove_offsets[][2] = {{-6, -2}, {3, -4}, {6, 3}, {-2, 4}};
		std::uint32_t seeded_id = 1;
		for (std::size_t i = 0; i < std::size(grove_trees); ++i)
		{
			m_map_objects[seeded_id++] = map_object{grove_trees[i], center_x + grove_offsets[i][0],
			                                        center_y + grove_offsets[i][1]};
		}
		constexpr std::uint16_t glass_lamp_post = 1014;
		m_map_objects[seeded_id] = map_object{glass_lamp_post, center_x, center_y + 2};
		// the light + weather hooks work here too, so the grove can be captured at night / in rain
#pragma warning(suppress : 4996)
		if (const char* light_spec = std::getenv("HB_LIGHT"))
		{
			double time = m_context.game.debug_light_time;
			double wobble = m_context.game.debug_light_wobble;
			if (sscanf_s(light_spec, "%lf,%lf", &time, &wobble) >= 1)
			{
				m_context.game.debug_light_time = time;
				m_context.game.debug_light_wobble = wobble;
				m_light_hook = true;
			}
		}
#pragma warning(suppress : 4996)
		if (const char* weather_spec = std::getenv("HB_WEATHER"))
		{
			int clouds = m_context.game.debug_cloud_density;
			int weather = m_context.game.debug_weather;
			char strobe[16] = {};
			if (sscanf_s(weather_spec, "%d,%d,%15s", &clouds, &weather, strobe,
			             static_cast<unsigned>(sizeof strobe)) >= 1)
			{
				m_context.game.debug_cloud_density = clouds;
				m_context.game.debug_weather = weather;
				m_weather.set_lightning_strobe(strobe[0] != '\0');
				m_weather_hook = true;
			}
		}
	}

	if (test.mode == "settings")
	{
		m_dialogs.open(dialog_id::settings); // server-less screenshot of the Settings System-tab footer
	}

	if (test.mode == "settings_sound")
	{
		// server-less screenshot of the Settings Sound tab (volume sliders + per-channel mutes)
		m_dialogs.open(dialog_id::settings);
		if (auto* settings = m_dialogs.find_as<settings_dialog>(dialog_id::settings))
		{
			settings->select_tab(settings_dialog::page_sound);
		}
	}

	if (test.mode == "death")
	{
		// server-less screenshot of the death flow: the dying pose + the movable "You have died" window
		m_local_player_visible = true;
		mark_local_player_dead();
	}

	if (test.mode == "entering" || test.mode == "entering_failed")
	{
		// server-less screenshot of the "entering the world" popup (drawn over the loaded map here). The failed
		// variant swaps in the failure notice the real connect path shows on a denied / dropped entry.
		m_dialogs.open(dialog_id::entering);
		if (test.mode == "entering_failed")
		{
			if (auto* entering = m_dialogs.find_as<entering_dialog>(dialog_id::entering))
			{
				entering->set_message(std::string(lang::get("world.enter_failed")));
			}
		}
	}

	if (test.mode == "observer")
	{
		m_context.game.debug_overview = true; // debug whole-map overview (every tile)
	}
	else if (test.mode == "full")
	{
		m_minimap.cycle_zoom(-2); // full zoom-out (whole map, marker rides to the player)
		m_context.game.debug_minimap_zoom = static_cast<int>(m_minimap.zoom()); // keep the source of truth in step
	}
	else if (test.mode == "1chunk")
	{
		m_minimap.cycle_zoom(2); // max zoom-in (player-centered window)
		m_context.game.debug_minimap_zoom = static_cast<int>(m_minimap.zoom()); // keep the source of truth in step
	}
	else if (test.mode == "autowalk" || test.mode == "autorun")
	{
		m_autowalk = true; // step east a dozen tiles to verify the move state + slide
		m_autowalk_remaining = 12;
		m_autowalk_dir = game::direction::east;
		m_local_player_visible = true;
		m_context.game.run_toggle = (test.mode == "autorun"); // autorun exercises the run cadence
	}
	else if (test.mode == "pathto")
	{
		m_local_player_visible = true;
		// stand at the map center; the trailing x,y (if given) are the GOAL, else a diagonal offset.
		// Pathfind to it and walk the route, exercising the A* + path-follow + debug path overlay.
		const int center_x = m_map.width / 2;
		const int center_y = m_map.height / 2;
		m_player.set_tile(static_cast<std::int16_t>(center_x), static_cast<std::int16_t>(center_y));
		const int goal_x = test.spawn_x >= 0 ? std::min(test.spawn_x, m_map.width - 1) : center_x + 22;
		const int goal_y = test.spawn_y >= 0 ? std::min(test.spawn_y, m_map.height - 1) : center_y + 14;
		issue_move_to(goal_x, goal_y);
		hb::log::info("pathto: from ({},{}) to ({},{}) - {} step path", center_x, center_y, goal_x,
		              goal_y, m_path.size());
	}
	// "2x2" and "" use the default (two_by_two)
	// equipment-render check: HB_TEST_EQUIP=<display_id> wears that item on the local player (and makes the
	// player visible), so the in-world equipment overlay can be captured without a server/inventory.
#pragma warning(suppress : 4996)
	if (const char* equip_id = std::getenv("HB_TEST_EQUIP"))
	{
		panel_item worn;
		worn.guid = 1;
		worn.display_id = std::atoi(equip_id);
		worn.location = static_cast<int>(game::item_location::equipped);
		worn.equip_position = static_cast<int>(game::equip_position::left_hand);
		m_equipped_items.push_back(worn);
		m_local_player_visible = true;
	}
	hb::log::info("in_game local test: map '{}' mode '{}' at ({},{})", m_map_name, test.mode,
	              m_player.tile_x(), m_player.tile_y());
}
#endif

in_game_screen::~in_game_screen()
{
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
	// swap the still-open "entering" popup to the failure notice; Escape (which a non-modal popup lets through)
	// then bails back to character selection.
	if (auto* entering = m_dialogs.find_as<entering_dialog>(dialog_id::entering))
	{
		entering->set_message(std::string(lang::get("world.enter_failed")));
	}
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
	// time the player's swing animation + pacing to the server's authoritative swing speed, so the
	// animation lasts exactly one swing and the client never swings faster than a hit can land
	m_player.set_attack_swing_seconds(static_cast<double>(spawn.attack_swing_ms) / 1000.0);
	// mirror the server's critical reach (basic hand reach + dash distance are fixed constants)
	m_crit_attack_range = spawn.crit_attack_range;
	// our own identity, so relationship() against other entities (cursor + nameplate) reads correctly
	m_player.set_faction(static_cast<game::faction>(spawn.faction));
	m_player.set_engagement(static_cast<game::engagement>(spawn.engagement));
	m_player.set_criminal_count(spawn.criminal_count);
	m_map_damage_allowed = spawn.damage_allowed != 0;
	m_map_name = spawn.map_name;
	m_phase = phase::entered;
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
#ifdef DEF_CLAUDE_TESTING
	if (m_open_inventory_on_enter && !m_dialogs.is_open(dialog_id::inventory))
	{
		m_dialogs.open(dialog_id::inventory); // capture hook: open the bag so the streamed items are visible
	}
	if (m_open_charsheet_on_enter && !m_dialogs.is_open(dialog_id::character_sheet))
	{
		m_dialogs.open(dialog_id::character_sheet);
	}
	if (m_open_allocate_on_enter && !m_dialogs.is_open(dialog_id::stat_allocate))
	{
		m_dialogs.open(dialog_id::stat_allocate); // capture hook: open the Level-Up window
	}
#pragma warning(suppress : 4996)
	if (std::getenv("HB_TEST_ALLOCATE") != nullptr)
	{
		// round-trip hook: spend +2 STR / +1 VIT from the pool right after entering, so the server's
		// allocate handler + stats_updated reply can be verified end-to-end (the sheet then shows the change).
		send_allocate_stats({2, 1, 0, 0, 0, 0, 0});
	}
#pragma warning(suppress : 4996) // std::getenv is portable; MSVC's C4996 is a false alarm here
	if (std::getenv("HB_OPEN_QUANTITY") != nullptr && !m_dialogs.is_open(dialog_id::quantity))
	{
		// capture hook: open the amount picker configured with a sample stack so a screenshot can inspect it
		m_dialogs.open(dialog_id::quantity);
		if (auto* picker = m_dialogs.find_as<quantity_dialog>(dialog_id::quantity))
		{
			picker->configure(std::string(lang::get("world.quantity_drop_prompt")), 30,
			                  std::string(lang::get("world.drop_confirm_yes")));
		}
	}
#endif
	m_ground_items.clear();
#ifdef DEF_CLAUDE_TESTING
	m_creature_spawns.clear();
#endif
	load_world_map();

#ifdef DEF_CLAUDE_TESTING
	if (m_auto_move_on_enter && m_map_ready)
	{
		// path a short walk from the spawn so the predict -> request -> confirm loop runs against the
		// real server (A* routes around anything blocked, so every step should be accepted)
		constexpr int auto_move_tiles = 8;
		issue_move_to(spawn.x + auto_move_tiles, spawn.y);
		hb::log::info("auto-move on enter: {} step path queued", m_path.size());
	}
#endif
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
	// Floating combat overlays are anchored to entities/tiles that do not exist on the new map. Drop any that
	// were in flight (a heal "+N" or a queued strike number spawned during the fade-out) so they do not bleed
	// across the teleport and float over the destination when it fades in - the swap must reveal a clean scene.
	m_damage_numbers.clear();
	m_pending_impacts.clear();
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
	}
	m_map_name = warp.map_name;
	m_map_damage_allowed = warp.damage_allowed != 0;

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
		const std::filesystem::path map_path =
			m_context.asset_root / "data" / "maps" / (m_map_name + ".map");
#ifdef DEF_CLAUDE_TESTING
		const auto load_t0 = std::chrono::steady_clock::now();
#endif
		m_map = hb::shared::game::load_map(map_path);
		// decode the tile sheets for the atlas (the minimap loads its own pre-baked group separately)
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
		hb::log::info("map load timing: read+pak {:.1f} ms, atlas build {:.1f} ms", as_ms(load_t0, load_t1),
		              as_ms(load_t1, load_t2));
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
		// tile-mounted lights (wall/torch art baked into blocking ground tiles): one grid scan per
		// map load - tiles never move or stream, so the list stays valid until the next map
		m_tile_lamps.clear();
		if (light_emitters::any_tile_lights())
		{
			for (int tile_y = 0; tile_y < m_map.height; ++tile_y)
			{
				for (int tile_x = 0; tile_x < m_map.width; ++tile_x)
				{
					const std::uint16_t tile_id = m_map.tile_id[m_map.index(tile_x, tile_y)];
					if (const auto* lights = light_emitters::find_tile(tile_id))
					{
						m_tile_lamps.push_back(tile_lamp{lights, tile_x, tile_y});
					}
				}
			}
			if (!m_tile_lamps.empty())
			{
				hb::log::info("map '{}': {} tile light(s)", m_map_name, m_tile_lamps.size());
			}
		}
		// point the minimap at this map's pre-baked LOD pyramid group (missing -> empty, no-op draw)
		m_minimap.load(m_context.target, m_context.archives, "sprites/minimaps/" + m_map_name, m_map);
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

void in_game_screen::rebuild_world_lamps()
{
	m_world_lamps.clear();
	// lamp shadows exist only when the night does - like every local light, they fade with the day
	const double night = 1.0 - m_light.time_strength();
	if (night <= 0.0)
	{
		return;
	}
	// One placed light set (an object's or a tile's) melts into ONE shadow source: the emitters'
	// centroid over the widest pool, so a multi-headed post never stacks near-identical shadows
	// from heads a few pixels apart.
	const auto melt = [&](const light_emitters::object_lights& lights, double art_left, double art_top)
	{
		double sum_x = 0.0;
		double sum_ground_y = 0.0;
		double sum_altitude = 0.0;
		double radius_x = 0.0;
		double radius_y = 0.0;
		double brightness = 0.0;
		for (const light_emitters::light_source_def& light : lights.sources)
		{
			sum_x += art_left + light.ambient_x;
			sum_ground_y += art_top + light.ambient_y;
			sum_altitude += std::max(1, light.ambient_y - light.y); // emitter height above its pool center
			radius_x = std::max(radius_x, static_cast<double>(light.ambient_radius_x));
			radius_y = std::max(radius_y, static_cast<double>(light.ambient_radius_y));
			brightness = std::max(brightness, static_cast<double>(light.brightness));
		}
		const double head_count = static_cast<double>(lights.sources.size());
		// the shadow altitude: at least the emitters' true height, but raised until the projection's
		// stretch cap lands at the pool's rim - the shadow's stretch-out dissolve and the pool's own
		// falloff then end together, so every caster INSIDE the pool casts and none outside it does
		// (a true 79px lamp head would otherwise dissolve shadows barely two tiles out)
		const double altitude = std::max(sum_altitude / head_count,
		                                 radius_x / light_source::max_stretch);
		m_world_lamps.push_back(world_lamp{sum_x / head_count, sum_ground_y / head_count, altitude,
		                                   radius_x, radius_y,
		                                   lamp_shadow_opacity * brightness * night});
	};
	for (const auto& [object_id, object] : m_map_objects)
	{
		const light_emitters::object_lights* lights = light_emitters::find(object.display_id);
		if (lights == nullptr || lights->sources.empty())
		{
			continue;
		}
		const game::object_sheet_cell cell = game::object_sheet_cell_of(object.display_id);
		const hb::shared::sprite_sheet::sprite_frame frame =
			m_context.object_sprites[cell.sprite].get_frame(cell.frame);
		melt(*lights, object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x,
		     object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y);
	}
	// tile lamps are map-wide (no streaming), so cull to the neighbourhood whose pools could
	// possibly reach a visible caster
	constexpr int tile_lamp_shadow_range_tiles = 30;
	const int player_x = m_player.tile_x();
	const int player_y = m_player.tile_y();
	for (const tile_lamp& lamp : m_tile_lamps)
	{
		if (lamp.lights->sources.empty()
		    || std::abs(lamp.tile_x - player_x) > tile_lamp_shadow_range_tiles
		    || std::abs(lamp.tile_y - player_y) > tile_lamp_shadow_range_tiles)
		{
			continue;
		}
		// a tile's light positions are relative to its 32x32 cell's top-left (no pivot, no anchor)
		melt(*lamp.lights, lamp.tile_x * tile_pixels, lamp.tile_y * tile_pixels);
	}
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
			std::lround(tree_sway_offset(band_center, frame.height, time, phase)));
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
	// the light pass reads these after the world draws: at night each bug carries a tiny glow
	m_firefly_glows.push_back(firefly_glow{art_left + head.x, art_top + head.y, head.brightness});
}

shadow_projection in_game_screen::combined_projection_at(double world_x, double world_y) const
{
	// the celestial candidate first (the light model picks sun vs moon internally)...
	shadow_projection best = m_light.projection_at(world_x, world_y);
	// ...then every lamp pool the caster stands in. A lamp's claim falls off quadratically with the
	// caster's normalized elliptical distance from its ground point (zero at the pool edge), so up
	// close the flame owns the shadow and toward the rim the moon smoothly takes it back.
	for (const world_lamp& lamp : m_world_lamps)
	{
		if (lamp.radius_x <= 0.0 || lamp.radius_y <= 0.0)
		{
			continue;
		}
		const double distance = std::hypot((world_x - lamp.world_x) / lamp.radius_x,
		                                   (world_y - lamp.ground_y) / lamp.radius_y);
		if (distance >= 1.0)
		{
			continue;
		}
		const double claim = lamp.strength * (1.0 - distance * distance);
		if (claim <= best.strength)
		{
			continue; // cannot beat the current winner even before the stretch fade
		}
		const shadow_projection candidate = light_source::project_from(
			lamp.world_x, lamp.ground_y, lamp.altitude, claim, world_x, world_y);
		if (candidate.strength > best.strength)
		{
			best = candidate;
		}
	}
	// ...and the lightning: while a strike is running, every caster inside its wash casts away
	// from the bolt. The claim rides the flash envelope, so shadows snap out at the strike and the
	// moon/lamps smoothly take the casters back as the light dims; the same pool-rim altitude rule
	// as the lamps keeps every shadow inside the lit ellipse.
	const weather_system::flash_light flash = m_weather.current_flash_light();
	if (flash.strength > 0.0 && flash.radius_x > 0.0 && flash.radius_y > 0.0)
	{
		const double distance = std::hypot((world_x - flash.world_x) / flash.radius_x,
		                                   (world_y - flash.world_y) / flash.radius_y);
		if (distance < 1.0)
		{
			const double claim = flash.strength * (1.0 - distance * distance);
			if (claim > best.strength)
			{
				const shadow_projection candidate = light_source::project_from(
					flash.world_x, flash.world_y, flash.radius_x / light_source::max_stretch, claim,
					world_x, world_y);
				if (candidate.strength > best.strength)
				{
					best = candidate;
				}
			}
		}
	}
	return best;
}

void in_game_screen::draw_world_sorted(renderer& target, double extra_seconds)
{
	m_firefly_glows.clear(); // regathered by every tree drawn this frame (the light pass reads it)
	const int player_x = m_player.tile_x();
	const int player_y = m_player.tile_y();
	const int origin_x = m_camera.origin_x();
	const int origin_y = m_camera.origin_y();
	const int radius_squared = m_object_render_radius_tiles * m_object_render_radius_tiles;

	// One renderable: an object, an entity, a ground item, OR a falling rain streak, keyed by its
	// anchor TILE for depth. Greater tile_y (then greater tile_x) draws LAST = on top - the original's
	// row-major (y then x) object order. On a tie an entity (tie = 1) draws after a same-tile object
	// (tie = 0), so a character stands in front of a ground decal on its tile; a rain streak (tie = 2)
	// draws in front of both on its impact tile - rain is the frontmost thing in the air on the tile
	// it lands on. Tall objects sort by their BASE tile, so a character one row below a tree correctly
	// overdraws it.
	struct draw_item
	{
		int tile_y = 0;
		int tile_x = 0;
		int tie = 0;
		const map_object* object = nullptr;
		const game::entity* entity = nullptr;
		bool is_creature = false; // entities only: pick creature_renderer vs player_renderer
		double fade_elapsed = -1.0; // entities only: >= 0 = a fading corpse, drawn at decreasing alpha
		const ground_item* ground = nullptr; // a ground item lying on a tile (tie 0, under entities)
		int streak_index = -1; // >= 0 = a falling rain streak, drawn by the weather at this index
	};
	constexpr int streak_draw_tie = 2; // a streak draws after the object/entity on its impact tile
	std::vector<draw_item> items;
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
		items.push_back({object.tile_y, object.tile_x, 0, &object, nullptr});
	}
	for (const auto& remote : m_remote_entities)
	{
		const game::entity& other = *remote.second.sim;
		items.push_back({other.tile_y(), other.tile_x(), 1, nullptr, &other, remote.second.is_creature,
		                 remote.second.fade_elapsed});
	}
	bool draw_player = true;
#ifdef DEF_CLAUDE_TESTING
	// the server-less perf modes (observer/full/...) have no real character to place in the order
	draw_player = !m_local_test || m_local_player_visible;
#endif
	if (draw_player)
	{
		items.push_back({m_player.tile_y(), m_player.tile_x(), 1, nullptr, &m_player});
	}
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
		d.tie = 0;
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

	std::ranges::sort(items, [](const draw_item& a, const draw_item& b)
	{
		if (a.tile_y != b.tile_y) return a.tile_y < b.tile_y;
		if (a.tile_x != b.tile_x) return a.tile_x < b.tile_x;
		return a.tie < b.tie;
	});

	// the shadow style, read live so the 'o' toggle takes effect immediately. Each caster's shadow is
	// drawn right before the caster itself (the original's order), so it lands under its own sprite.
	const shadow_mode shadow = m_context.graphics.shadow;
	for (const draw_item& item : items)
	{
		if (item.streak_index >= 0)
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
			const int anchor_x = origin_x + item.object->tile_x * tile_pixels - object_anchor_offset;
			const int anchor_y = origin_y + item.object->tile_y * tile_pixels - object_anchor_offset;
			// the upright object's shadow (decals, building parts and flat walk-on structures cast none),
			// laid along this object's own line to the world light (its tile center vs the lamp)
			if (shadow != shadow_mode::off && object_casts_shadow(item.object->display_id))
			{
				const shadow_projection projection = combined_projection_at(
					item.object->tile_x * tile_pixels + tile_pixels / 2,
					item.object->tile_y * tile_pixels + tile_pixels / 2);
				m_context.object_shadows.draw(target, shadow, cell.sprite, cell.frame, anchor_x, anchor_y,
				                              projection);
			}
			if (object_is_tree(item.object->display_id))
			{
				// trees live: the canopy sways (trunk pinned) and fireflies circle the crown - the
				// far half of each orbit draws UNDER the art here, the near half OVER it below
				const hb::shared::sprite_sheet::sprite_frame frame =
					m_context.object_sprites[cell.sprite].get_frame(cell.frame);
				const double time = m_flame_seconds + extra_seconds;
				const double tree_phase = item.object->tile_x * flame_phase_per_tile_x
				    + item.object->tile_y * flame_phase_per_tile_y;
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
			entity_renderer& compositor = item.is_creature ? m_context.creatures : m_context.entities;
			compositor.draw_shadow(*item.entity, screen_x, screen_y, shadow,
			                       combined_projection_at(center.x, center.y)); // under the body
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
			if (item.fade_elapsed >= 0.0)
			{
				// a slain creature's corpse, fading out: alpha 1 -> 0 over corpse_fade_seconds, no shadow
				// past the start (a fading body should not keep a crisp shadow)
				const double t = std::clamp(item.fade_elapsed / corpse_fade_seconds, 0.0, 1.0);
				const auto alpha = static_cast<std::uint8_t>(std::lround((1.0 - t) * 255.0));
				compositor.draw_with_alpha(*item.entity, screen_x, screen_y, alpha);
			}
			else
			{
				// resolve a player's worn equipment ONCE (panel_items -> world models): the same list feeds
				// the under-body pass (a camera-facing cape hides behind the body) and the over-body pass, so
				// this avoids re-walking item_catalog + reallocating twice per player per frame. The local
				// player's gear comes from its inventory snapshot, a remote player's from its streamed cache.
				std::vector<equipped_visual> worn;
				if (!item.is_creature)
				{
					if (item.entity == &m_player)
					{
						worn = build_worn(m_equipped_items);
					}
					else if (const auto found = m_remote_entities.find(item.entity->id());
					         found != m_remote_entities.end())
					{
						worn = build_worn(found->second.worn);
					}
				}
				// under-body layer (a back-facing cape) draws between the shadow and the body so the body
				// then occludes it; the rest of the gear draws over the body just below.
				if (!worn.empty())
				{
					draw_player_equipment_under(*item.entity, worn, screen_x, screen_y);
				}
				compositor.draw(*item.entity, screen_x, screen_y);
				if (!worn.empty())
				{
					draw_player_equipment(*item.entity, worn, screen_x, screen_y);
				}
			}
		}
	}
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
                                           int x, int y)
{
	if (worn.empty())
	{
		return;
	}
	m_context.entities.draw_equipment(subject.look(), worn, static_cast<std::uint8_t>(subject.action()),
	                                  subject.animation_frame(), x, y, subject.facing());
}

void in_game_screen::draw_player_equipment_under(const game::entity& subject,
                                                 std::span<const equipped_visual> worn, int x, int y)
{
	if (worn.empty())
	{
		return;
	}
	m_context.entities.draw_equipment_under_body(subject.look(), worn,
	                                             static_cast<std::uint8_t>(subject.action()),
	                                             subject.animation_frame(), x, y, subject.facing());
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
	// the Level-Up window: opened from the Character sheet, submits a staged stat-point batch to the server.
	m_dialogs.register_dialog(dialog_id::stat_allocate, [this]() { return make_stat_allocate_dialog(); });
	// the Shop window: opened by the server's shop_open (design/plans/shop-dialog.md); its tabs follow the
	// shop's capability flags and every action routes back over the wire.
	m_dialogs.register_dialog(dialog_id::shop, [this]() { return make_shop_dialog(); });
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
	entry.display_id = static_cast<int>(def->display_id);
	entry.item_type = static_cast<int>(def->item_type);
	entry.item_sub_type = static_cast<int>(def->item_sub_type);
	entry.material_type = static_cast<int>(def->material_type);
	entry.equip_position = static_cast<int>(def->equip_position);
	entry.effect_id = static_cast<int>(def->effect_id);
	entry.effect_type = static_cast<int>(def->effect_type);
	entry.effect_value1 = def->effect_value1;
	entry.effect_value2 = def->effect_value2;
	entry.damage_min = static_cast<int>(def->damage_min);
	entry.damage_max = static_cast<int>(def->damage_max);
	entry.defense = static_cast<int>(def->defense);
	entry.sex_restriction = static_cast<int>(def->sex_restriction);
	entry.sell_price = def->sell_price;
	// a shop ware displays whole: full durability of the definition's max (0/0 = indestructible)
	entry.max_durability = static_cast<int>(def->max_durability);
	entry.current_durability = static_cast<int>(def->max_durability);
	entry.effect_name = def->effect_name;
	entry.name = def->item_name; // the raw internal name doubles as the loc key (localized at render)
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

bool in_game_screen::attackable_target(const game::entity& target) const
{
	if (target.is_invulnerable())
	{
		return false; // a keeper is never attackable (Ctrl does not override this)
	}
	const game::relationship rel =
		game::compute_relationship(identity_of(m_player, true), identity_of(target, false));
	if (rel == game::relationship::enemy)
	{
		return true; // a hostile target: attack freely
	}
	// neutral / same-faction: only with Ctrl held (the force-attack). Ctrl is REQUIRED for any swing at a
	// non-hostile target - Alt/Shift alone do not arm it.
	return m_context.ctrl_down;
}

int in_game_screen::cursor_frame() const
{
	// input locked during a teleport transition -> the hourglass
	if (m_warp_fade != warp_fade::none)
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
	// over a creature: the frame follows the relationship (the same computation as the nameplate color)
	if (m_hovered_creature_id != 0)
	{
		const auto found = m_remote_entities.find(m_hovered_creature_id);
		if (found != m_remote_entities.end() && found->second.is_creature && !found->second.dead)
		{
			// in a no-combat zone (the whole map, or a per-tile no-damage pad under the player or target) a
			// swing does no damage, so the attack cursor is suppressed (the server is the real authority that
			// no-ops it). The keeper/actionable + default cases below are unaffected.
			const game::entity& sim = *found->second.sim;
			const bool zone_no_damage = !m_map_damage_allowed ||
			                            m_map.is_nodamage(m_player.tile_x(), m_player.tile_y()) ||
			                            m_map.is_nodamage(sim.tile_x(), sim.tile_y());
			// the sword shows exactly when a swing would land (attackable_target): a hostile target, or a
			// neutral/same-faction one with Ctrl held. A keeper shows the actionable frame; everything else
			// passive shows the plain pointer. The cursor, the click gate, and the swing all share this rule.
			if (!zone_no_damage && attackable_target(sim))
			{
				return cursor_frame_sword;
			}
			if (npc_interactable(found->second))
			{
				return cursor_frame_actionable; // a talkable NPC: a click opens the conversation
			}
			if (sim.is_invulnerable())
			{
				return cursor_frame_actionable; // a keeper: interact, never attack
			}
			return cursor_frame_default; // passive: plain pointer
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
	font& label_font = m_context.font_regular;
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
		// raw internal name until the cache delivers it (design/plans/cache-system.md).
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
		// anchor centred above the tile centre (the same camera / ui_width mapping the nameplate uses)
		const int world_cx = slot.top->tile_x * tile_pixels + tile_pixels / 2;
		const int world_cy = slot.top->tile_y * tile_pixels + tile_pixels / 2;
		const float center_x = static_cast<float>(m_camera.to_screen_x(world_cx)) / zoom * overlay_scale;
		const float top_y =
			static_cast<float>(m_camera.to_screen_y(world_cy)) / zoom - ground_label_gap_pixels;
		const float x = center_x - static_cast<float>(label_font.measure_text(text)) / 2.0f;
		label_font.draw_text_scaled(target, text, x + 1.0f, top_y + 1.0f, 1.0f, creature_name_shadow);
		label_font.draw_text_scaled(target, text, x, top_y, 1.0f, ground_label_color);
	}
}

void in_game_screen::draw_entity_overlays(renderer& target, double extra_seconds)
{
	const float zoom = m_camera_zoom;

	// hover/target: the topmost creature whose silhouette the cursor is on (its name is the only one shown)
	m_hovered_creature_id = 0;
	if (const game::entity* hovered = creature_at_cursor(m_context.mouse_x, m_context.mouse_y))
	{
		m_hovered_creature_id = hovered->id();
	}
#ifdef DEF_CLAUDE_TESTING
	// capture hook: with no real cursor over a creature, target the first one so the name shows in a shot
	if (m_damage_demo && m_hovered_creature_id == 0)
	{
		for (const auto& entry : m_remote_entities)
		{
			if (entry.second.is_creature)
			{
				m_hovered_creature_id = entry.first;
				break;
			}
		}
	}
#endif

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
			// the name: a player's own name, or a creature's registered kind name
			std::string name;
			if (subject_is_player)
			{
				name = found->second.display_name;
			}
			else
			{
				// the creature's kind name, localized through the content cache. Prefer the TEMPLATE id from
				// the wire (creatures cache -> the exact template internal_name), which disambiguates shared
				// art like the three guard templates; fall back to the entity_registry ART name when the
				// template is not cached (still localizes 1:1 art, e.g. slime). A missing creature.<name>.name
				// key shows the raw internal name.
				namespace loc = hb::shared::game::localization;
				std::string internal;
				if (const hb::shared::net::creature_cache_row* tmpl =
				        m_context.content.creature_of(found->second.creature_id))
				{
					internal = tmpl->internal_name;
				}
				else if (const game::entity_entry* registered =
				             m_context.entity_registry.entry_of(subject.display_id()))
				{
					internal = registered->internal_name;
				}
				if (!internal.empty())
				{
					name = m_context.content.localization().resolve(loc::ns_creature, internal, loc::field_name,
					                                                internal);
				}
			}
			if (!name.empty())
			{
				const float line_height = static_cast<float>(label_font.get_line_height());
				const float name_scale =
					std::max(0.5f, (line_height - name_font_reduction_pixels) / line_height);
				const float scaled_line = line_height * name_scale + nameplate_line_gap_pixels;
				const world_point foot = entity_render_center(subject, extra_seconds, tile_pixels);
				// to_screen_x/zoom is a 640-logical x; the world fills the window, so scale it to the UI width
				// to keep the plate over the entity in widescreen (identity at 4:3 / letterbox, ui_width == 640)
				const float overlay_scale = this->overlay_scale();
				const float center_x = static_cast<float>(m_camera.to_screen_x(foot.x)) / zoom * overlay_scale;
				const float top_y = static_cast<float>(m_camera.to_screen_y(foot.y)) / zoom +
				                    creature_name_gap_pixels;

				// a centered, shadowed line helper
				const auto draw_line = [&](const std::string& text, float y, color tint)
				{
					const float x =
						center_x - static_cast<float>(label_font.measure_text(text)) * name_scale / 2.0f;
					label_font.draw_text_scaled(target, text, x + 1.0f, y + 1.0f, name_scale,
					                            creature_name_shadow);
					label_font.draw_text_scaled(target, text, x, y, name_scale, tint);
				};

				// line 1: the name - white, or red for a flagged criminal player
				const bool is_criminal =
					subject_is_player && static_cast<const game::player&>(subject).is_criminal();
				draw_line(name, top_y, is_criminal ? name_line_criminal : name_line_color);

				// line 2: the faction, tinted by the relationship. The nameplate colour follows the entity's
				// FACTION, not the keeper rule - so an invulnerable shopkeeper (a neutral NPC) reads BLUE like
				// any other neutral, not friendly-green. (The cursor still treats a keeper as interactable.)
				game::combatant_identity target_identity = identity_of(subject, subject_is_player);
				target_identity.invulnerable = false;
				const game::relationship rel =
					game::compute_relationship(identity_of(m_player, true), target_identity);
				const color faction_color = rel == game::relationship::enemy      ? name_color_enemy
				                            : rel == game::relationship::friendly ? name_color_friendly
				                                                                  : name_color_neutral;
				const game::engagement eng =
					subject_is_player ? static_cast<const game::player&>(subject).get_engagement()
					                  : game::engagement::civilian;
				draw_line(faction_label(subject.get_faction(), subject_is_player, eng, is_criminal),
				          top_y + scaled_line, faction_color);
			}
		}
	}

	// floating damage numbers above the head: POP in (scale up with a slight overshoot), then SLIDE up
	// gracefully and FADE out. Bigger hits (>= the prominent threshold) use the chosen font (original sprite
	// font or default bold UI font); small hits use a smaller, plainer TTF (same color, less prominent) in
	// BOTH font modes - low damage should not shout.
	for (const damage_number& number : m_damage_numbers)
	{
		const double age = number.age_seconds;
		const double life_t = std::clamp(age / damage_number_lifetime_seconds, 0.0, 1.0);

		const bool prominent = number.amount >= damage_number_prominent_threshold;
		font& number_font = prominent ? (m_context.graphics.damage_numbers_sprite_font
		                                     ? m_context.font_medieval
		                                     : m_context.font_bold)
		                              : m_context.font_regular;
		const double value_scale = prominent ? 1.0 : damage_number_low_scale;

		// pop: scale up from small with a slight overshoot over the first instant, then hold at full size
		double scale = value_scale;
		if (age < damage_number_pop_seconds)
		{
			const double p = age / damage_number_pop_seconds;
			scale = value_scale * (damage_number_pop_start_scale +
			                       (1.0 - damage_number_pop_start_scale) * ease_out_back(p));
		}
		// slide: only once it has finished popping does it rise, gracefully (decelerating)
		double rise = 0.0;
		if (age > damage_number_pop_seconds)
		{
			const double r = std::clamp((age - damage_number_pop_seconds) /
			                                (damage_number_lifetime_seconds - damage_number_pop_seconds),
			                            0.0, 1.0);
			rise = ease_out_cubic(r) * damage_number_rise_pixels;
		}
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
		// a heal (HP gain) reads green "+N"; damage reads the original "-Npts"
		const std::string text =
			number.is_heal ? "+" + std::to_string(number.amount) : "-" + std::to_string(number.amount) + "pts";
		const float text_w = static_cast<float>(number_font.measure_text(text)) * static_cast<float>(scale);
		const float text_h = static_cast<float>(number_font.get_line_height()) * static_cast<float>(scale);
		// the number's BOTTOM sits a gap above the silhouette top (the head), then rises; it grows upward
		// as it pops, so it always reads ABOVE the head rather than over the body
		const float bottom_y =
			head_y - static_cast<float>(damage_number_head_gap_pixels) - static_cast<float>(rise);
		const float draw_x = center_x - text_w / 2.0f;
		const float draw_y = bottom_y - text_h;
		const color& base_col = number.is_heal ? heal_number_color : damage_number_color;
		const color fill{base_col.r, base_col.g, base_col.b, alpha};
		const color shadow{0, 0, 0, static_cast<std::uint8_t>(alpha / 2)};
		number_font.draw_text_scaled(target, text, draw_x + 1.0f, draw_y + 1.0f,
		                             static_cast<float>(scale), shadow);
		number_font.draw_text_scaled(target, text, draw_x, draw_y, static_cast<float>(scale), fill);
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

void in_game_screen::spawn_damage_number(int amount, double foot_world_x, double foot_world_y, bool is_heal)
{
	m_damage_numbers.push_back(damage_number{amount, foot_world_x, foot_world_y, 0.0, is_heal});
}

const game::entity* in_game_screen::creature_at_cursor(int logical_x, int logical_y)
{
	// re-fit the cursor from the UI's 4:3 letterbox into the world's aspect (a no-op unless widescreen),
	// then scale into the world view (native pixels) the entities draw in
	m_context.target.map_ui_to_world(logical_x, logical_y, logical_x, logical_y);
	const int cursor_view_x = static_cast<int>(std::lround(logical_x * m_camera_zoom));
	const int cursor_view_y = static_cast<int>(std::lround(logical_y * m_camera_zoom));

	const game::entity* best = nullptr;
	int best_depth = std::numeric_limits<int>::min();
	for (const auto& entry : m_remote_entities)
	{
		const remote_entity& remote = entry.second;
		if (!remote.is_creature || remote.dead)
		{
			// not a creature, or a creature CORPSE: a dead creature is untargetable (no hover nameplate, no
			// attack cursor, no click-to-attack). The server also rejects attacks on a dead target. (Player
			// corpses are a separate kind and will stay targetable for resurrection when that slice lands.)
			continue;
		}
		const game::entity& creature = *remote.sim;
		// hit-test against the position the creature is drawn at (sub-frame interpolation off is close
		// enough for slow creatures, and the >= 5px margin absorbs the rest)
		const world_point foot = entity_render_center(creature, 0.0, tile_pixels);
		const int rel_x = cursor_view_x - m_camera.to_screen_x(foot.x);
		const int rel_y = cursor_view_y - m_camera.to_screen_y(foot.y);
		if (!m_hitmask.hit_test(creature, rel_x, rel_y, creature_hit_margin_pixels))
		{
			continue;
		}
		// the topmost in draw order (greater tile y, then x, draws last / on top) wins an overlap
		const int depth = creature.tile_y() * depth_tile_stride + creature.tile_x();
		if (depth > best_depth)
		{
			best_depth = depth;
			best = &creature;
		}
	}
	return best;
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
	// any OTHER streamed entity (remote player or creature) standing on this tile - the same occupancy the
	// server's move validation uses. The local player is never in m_remote_entities, so its own tile reads
	// as free here (and find_path treats the start tile as standable regardless).
	for (const auto& entry : m_remote_entities)
	{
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
	// turn to face the tile under the cursor, but only when it differs from the player's own tile
	const game::tile_coord at = tile_at_screen(screen_x, screen_y);
	if (at.x != m_player.tile_x() || at.y != m_player.tile_y())
	{
		m_player.set_direction(static_cast<std::uint8_t>(
			game::direction_to(m_player.tile_x(), m_player.tile_y(), at.x, at.y)));
	}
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
	// the tiles other entities occupy this instant, so the pathfinder routes AROUND them and never plans a
	// step onto one (clicking an occupied tile walks the player as close as it can via the partial path)
	std::unordered_set<std::uint32_t> occupied;
	occupied.reserve(m_remote_entities.size());
	for (const auto& entry : m_remote_entities)
	{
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
	// a step is ready to start once the current slide has finished (or the player is standing)
	const bool slide_done = !m_player.is_moving() || m_player.move_progress() >= 1.0;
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
	++m_path_index;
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
	// Ctrl held forces a friendly swing (attack a same-faction/neutral player). Inert until PvP - the
	// server still blocks travelers + invulnerable keepers - but plumbed so the flag is authoritative.
	request.ctrl_attack = m_context.ctrl_down ? 1 : 0;
	m_connection.queue(request.serialize());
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
			m_notice_text = std::string(lang::get("world.notice.wrong_sex"));
			m_notice_seconds = ground_notice_seconds;
			return;
		}
	}
	// broken gate: a 0-durability item is unusable until repaired (design/plans/shop-dialog.md) - block it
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

bool in_game_screen::resolve_held_cursor(bool& on_self, bool& on_enemy, const game::entity*& enemy)
{
	// Shared prologue for both held-action handlers: classify what the held cursor points at (self / an
	// attackable enemy / neither) and enforce NON-STICKY targeting - the instant the cursor is no longer on the
	// engaged target, drop the attack + its chase. Returns false when the player is dead (the caller takes no
	// held action); the three out-params are only meaningful when it returns true.
	if (m_player_dead)
	{
		return false;
	}
	const int mx = m_context.mouse_x;
	const int my = m_context.mouse_y;
	on_self = pointer_on_self(mx, my);
	enemy = on_self ? nullptr : creature_at_cursor(mx, my);
	on_enemy = enemy != nullptr && attackable_target(*enemy);
	if (m_attack_target_id != 0 && !(on_enemy && enemy->id() == m_attack_target_id))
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
	const game::entity* enemy = nullptr;
	if (!resolve_held_cursor(on_self, on_enemy, enemy))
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
		if (m_attack_target_id != enemy->id()) // engage a NEW target (abandons any prior chase inside engage_target)
		{
			engage_target(*enemy, true);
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
	const game::entity* enemy = nullptr;
	if (!resolve_held_cursor(on_self, on_enemy, enemy))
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
		if (m_attack_target_id != enemy->id())
		{
			engage_target(*enemy, false); // stationary: right click never paths or dashes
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
	case hb::shared::net::notice_code::none:
	default: return; // nothing to show
	}
	m_notice_text = std::string(lang::get(id));
	m_notice_seconds = ground_notice_seconds;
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

void in_game_screen::reconcile_reject(int x, int y, std::uint8_t direction)
{
	// the server refused a predicted step: snap to its authoritative tile/facing and stop predicting.
	// Snap (not lerp) so a reject/warp never drags the view across intervening tiles.
	m_player.set_tile(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
	m_player.set_direction(direction);
	m_player.start_action(game::entity_action::stand_peace);
	m_path.clear();
	m_path_index = 0;
	m_has_move_goal = false;
	m_unconfirmed_moves = 0;
	hb::log::info("move rejected by server - snapped to authoritative tile ({},{})", x, y);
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
	body.draw_text_shadowed(target, std::format("draw {:.2f} ms", draw_ms), 8, 24, text_color, shadow_color);
	body.draw_text_shadowed(target, std::format("tiles {}", m_last_tiles_drawn), 8, 40, text_color,
	                        shadow_color);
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
	                        8, 56, text_color, shadow_color);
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
	// show) - the COMBINED projection, so a nearby lamp claiming the shadow shows here too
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
	constexpr int readout_x = 8;
	constexpr int readout_y = 72; // below the perf overlay's three lines (24/40/56)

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

	// the cycle phase, named from the slider time (noon = 0.5) and the day strength (0 = faded night)
	constexpr double morning_until = 0.4;
	constexpr double midday_until = 0.6;
	const double time = m_context.game.debug_light_time;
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
	                        readout_x, readout_y, text_color, shadow_color);
	// the sun's elevation ABOVE THE HORIZON as seen from the player - the intuitive "how high is the
	// sun" number (90 = overhead, 0 = on the horizon); shadow stretch is exactly cot(elevation)
	const double elevation =
		std::atan2(m_light.effective_altitude_pixels(), std::hypot(toward_x, toward_y)) * degrees_per_radian;
	body.draw_text_shadowed(
		target,
		std::format("elev {:.0f} deg  bearing {:.0f} deg  dist {:.0f}t  shadow x{:.2f}  strength {:.0f}%",
	                elevation, bearing, std::hypot(toward_x, toward_y) / tile_pixels, stretch,
	                projection.strength * 100.0f),
		readout_x, readout_y + 16, text_color, shadow_color);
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

	// capture hook: with no real mouse, target the object nearest the player so the probe shows
	if (m_object_probe_demo && m_debug_target_object == 0)
	{
		int best_distance = 0;
		for (const auto& [object_id, object] : m_map_objects)
		{
			const int offset_x = object.tile_x - m_player.tile_x();
			const int offset_y = object.tile_y - m_player.tile_y();
			const int distance = offset_x * offset_x + offset_y * offset_y;
			if (m_debug_target_object == 0 || distance < best_distance)
			{
				m_debug_target_object = object_id;
				best_distance = distance;
			}
		}
	}

	// the middle-click target: outline its art bounds, then probe the cursor's ART-LOCAL pixel
	// position (the light_emitters.json authoring convention - pixels from the drawn frame's
	// top-left), shown only while the cursor is actually inside the bounds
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
	float probe_anchor_x = static_cast<float>(m_context.mouse_x);
	float probe_anchor_y = static_cast<float>(m_context.mouse_y);
	if (m_object_probe_demo)
	{
		// capture hook: pretend the cursor rests on the art's center
		world_x = art_left + frame.width / 2.0;
		world_y = art_top + frame.height / 2.0;
		probe_anchor_x = to_ui_x(world_x);
		probe_anchor_y = to_ui_y(world_y);
	}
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
	font& num_font = m_context.font_regular;
	// size the glyphs so their pixel height is `px` HUD-local px (guard a zero-height font)
	const float glyph_scale = num_font.get_pixel_height() > 0.0f ? px / num_font.get_pixel_height() : 1.0f;
	const float hud_scale = effective_action_bar_scale(m_context.graphics.action_bar_scale);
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
	const float draw_scale = glyph_scale * hud_scale;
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
	// the "You have died" window: its Revive button is the way back (or leaving the world, which auto-revives
	// at the next login).
	m_dialogs.open(dialog_id::revive);
	hb::log::info("local player died - awaiting revive");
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

void in_game_screen::send_revive_request()
{
	if (!m_networked)
	{
		return; // revive is a server action; a local test has no server to warp us home
	}
	hb::shared::net::revive_request request;
	m_connection.queue(request.serialize());
}

void in_game_screen::send_recall_request()
{
	constexpr double recall_cooldown_seconds = 1.0; // rate-limit Escape so it cannot be spammed
	if (!m_networked || m_recall_cooldown_seconds > 0.0)
	{
		return; // recall is a server warp; a local test has no server, and the cooldown blocks spam
	}
	m_recall_cooldown_seconds = recall_cooldown_seconds;
	hb::shared::net::recall_request request;
	m_connection.queue(request.serialize());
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

void in_game_screen::handle_event(const event& incoming)
{
	// a mouse click during an Alt hold marks it as Alt+click (not a clean tap), so the ground-label toggle
	// (toggle mode) is suppressed for that Alt - the same Alt is also the critical-attack modifier.
	if (incoming.type == event_type::mouse_button_down && m_context.alt_down)
	{
		m_alt_click_since_press = true;
	}
	// every window - the inventory now included - is a dialog in the manager, which owns focus / z-order
	// (click-to-raise) and the item-drag broker. A modal blocks everything (including Esc-to-leave); the
	// non-modal windows do not consume Esc, so Esc still leaves the world. The inventory's finished drags /
	// double-click equips reach us through its handlers (wired when it is opened), not a separate path.
	if (m_dialogs.handle_event(incoming, m_context))
	{
		return;
	}
	if (incoming.type == event_type::key_down && incoming.key == key_code::escape && m_npc_bar.active())
	{
		// an open NPC conversation owns Escape: leave it (the recall convenience below stays untouched
		// once the bar is closed)
		send_npc_leave_request(m_npc_bar.npc_guid());
		m_npc_bar.close();
		return;
	}
	if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
	{
		// Escape no longer leaves the world (use the Settings window for that). As a debug convenience it now
		// recalls the player to a random town spawn point.
		send_recall_request();
		return;
	}
	// Ctrl+R latches running on/off without holding shift (the original's run toggle). Like shift, it
	// only takes effect when the next tile step begins - never mid-slide.
	if (incoming.type == event_type::key_down && incoming.key == key_code::r && incoming.ctrl)
	{
		m_context.game.run_toggle = !m_context.game.run_toggle;
		hb::log::info("run toggle {}", m_context.game.run_toggle ? "on" : "off");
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
	// and deals zero damage; combat stance lands real melee damage and walks/stands in the combat pose. The
	// player class applies it IMMEDIATELY even mid-slide (swap_action preserves the tile slide + gait), so
	// there is no delay on the toggle.
	if (incoming.type == event_type::key_down && incoming.key == key_code::tab && !m_player_dead)
	{
		m_player.set_combat_stance(!m_player.is_combat_stance());
		hb::log::info("stance {}", m_player.is_combat_stance() ? "combat" : "peace");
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
	// 'u' toggles the floating damage-number font: the original-style sprite font <-> the default UI font.
	// A persisted graphics setting; the change shows on the next damage number drawn.
	if (incoming.type == event_type::key_down && incoming.key == key_code::u)
	{
		m_context.graphics.damage_numbers_sprite_font = !m_context.graphics.damage_numbers_sprite_font;
		m_context.persist_graphics_settings();
		hb::log::info("damage number font: {}",
		              m_context.graphics.damage_numbers_sprite_font ? "sprite" : "default");
		return;
	}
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

	// clicks anywhere on the bottom HUD bar are consumed so they never fall through to a world
	// move/attack/face. The stance button toggles combat stance; an action-grid cell just shows pressed
	// feedback for now (placeholder - no bound action yet).
	if (incoming.type == event_type::mouse_button_down
	    && (incoming.button == mouse_button::left || incoming.button == mouse_button::right))
	{
		// map the cursor into the HUD's UNSCALED space (the bar scales about its bottom-centre) before
		// hit-testing, so clicks land on the bar wherever the user sized it.
		int hud_px = 0;
		int hud_py = 0;
		hud_local_point(incoming.x, incoming.y, hud_px, hud_py);
		if (hud_bar_rect().contains(hud_px, hud_py))
		{
			if (incoming.button == mouse_button::left)
			{
				if (hud_stance_rect().contains(hud_px, hud_py))
				{
					if (!m_player_dead) // a dead player cannot change stance until revive
					{
						m_context.audio.play_ui_click();
						m_player.set_combat_stance(!m_player.is_combat_stance());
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
					else
					{
						m_hud_pressed_action = cell;
					}
				}
			}
			return;
		}
	}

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
		m_left_held = true; // arm the held-action follow (update_held_left_action re-selects the mode by cursor)
		// clicking your OWN character (sprite or foot tile) initiates a pickup, never a move - checked first
		// so the click can never fall through to a walk command.
		if (pointer_on_self(incoming.x, incoming.y))
		{
			m_pickup_held = true; // hold to keep picking up (drains the tile's stack top-down)
			begin_pickup();
			return;
		}
		// clicking an ATTACKABLE creature targets it: a LEFT click may path to it (or dash with Shift),
		// engaging it for the hold-to-attack repeat. Modifiers pick the type (Alt = critical, Shift = dash,
		// else basic). A non-attackable creature (a neutral without Ctrl, or a keeper) is NOT a target - the
		// click falls through to a talk (an interactable NPC) or a walk toward it.
		if (const game::entity* hit = creature_at_cursor(incoming.x, incoming.y); hit != nullptr)
		{
			if (attackable_target(*hit))
			{
				engage_target(*hit, true); // left click: movement (path + dash) allowed
				return;                    // consume the click: do not also issue a generic move
			}
			// a non-attackable INTERACTABLE NPC routes the click to TALK: approach + open the
			// conversation (design/plans/npc-dialogue.md). Never falls through to a move.
			const auto remote = m_remote_entities.find(hit->id());
			if (remote != m_remote_entities.end() && npc_interactable(remote->second))
			{
				begin_npc_interact(*hit);
				return;
			}
		}
		m_pending_attack_id = 0;   // a plain ground click clears any queued attack
		m_attack_target_id = 0;    // ...and disengages the hold-to-attack target
		m_pending_interact_id = 0; // ...and abandons a walk-to-talk intent (the player changed their mind)
		const game::tile_coord target = tile_at_screen(incoming.x, incoming.y);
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
		// a right click on your own character also initiates a pickup (consumed, never a facing/move)
		if (pointer_on_self(incoming.x, incoming.y))
		{
			m_pickup_held = true; // hold to keep picking up (drains the tile's stack top-down)
			begin_pickup();
			return;
		}
		if (const game::entity* hit = creature_at_cursor(incoming.x, incoming.y); hit && attackable_target(*hit))
		{
			engage_target(*hit, false); // right click: stationary - no path, no dash
		}
		else if (!m_player.is_moving())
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
	// art-local pixels off it for authoring (light_emitters.json emitter/pool positions)
	if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::middle
	    && m_context.game.debug_object_ids)
	{
		m_debug_target_object = object_at_cursor(incoming.x, incoming.y);
	}
#endif
}

void in_game_screen::update(double step_seconds)
{
	// the positional-audio listener rides the camera center (the followed local player), so world
	// effect/ambiance sounds pan and attenuate exactly the way the 1999 client measured from its
	// view center. One frame of camera ease lag is inaudible.
	m_context.audio.set_listener(m_camera.center_x(), m_camera.center_y());
	m_dialogs.update(step_seconds, m_context);
	m_npc_bar.update(step_seconds); // typewriter reveal + caret clock + live localization refresh
	// gentle brightness "breathe" for the action-bar Character button while stat points are unspent (mirrors
	// the Level-Up button pulse in the sheet); ~1.7s period, m_hud_pulse rides 0..1.
	constexpr double pulse_speed = 3.6; // rad/s
	m_hud_pulse_phase += step_seconds * pulse_speed;
	m_hud_pulse = 0.5 + 0.5 * std::sin(m_hud_pulse_phase);
	// the world light: advance the smooth altitude wobble, then apply the SERVER's world clock
	// (world_clock pushes land in m_sky_time01). Indoor maps pin to plain noon and always-night
	// maps to the moonlit dark - exempt from the clock entirely; the HB_LIGHT capture hook (dev)
	// overrides everything so headless screenshots can pose the hour.
	m_light.advance(step_seconds);
	m_flame_seconds += step_seconds; // the object-light flame flicker clock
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
		double time = m_sky_time01;
		double wobble = light_default_wobble;
#ifdef DEF_CLAUDE_TESTING
		if (m_light_hook)
		{
			time = m_context.game.debug_light_time;
			wobble = m_context.game.debug_light_wobble;
		}
#endif
		m_light.set_time_of_day(time, wobble);
	}
	// the weather: the server's per-map levels (map_weather pushes), with the same shelter rule -
	// anywhere without a sky (indoor buildings, underground night maps) sees no clouds or rain -
	// and the HB_WEATHER capture hook (dev) overriding for posed screenshots
	if (m_map_light == map_environment::map_light::cycle)
	{
		double clouds = m_sky_clouds01;
		double weather = m_sky_weather01;
#ifdef DEF_CLAUDE_TESTING
		if (m_weather_hook)
		{
			clouds = level_of(static_cast<cloud_density>(
				std::clamp(m_context.game.debug_cloud_density, 0, cloud_density_count - 1)));
			weather = level_of(static_cast<weather_type>(
				std::clamp(m_context.game.debug_weather, 0, weather_type_count - 1)));
		}
#endif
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
	// outdoor uses the visual/hook-able weather (shelter-zeroed, and the HB_WEATHER hook can override it for
	// posed shots); indoor/underground uses the RAW server value (the building's reference weather the server
	// now sends) so indoor rain hears the outside without showing rain particles indoors
	ambient_in.weather01 = (m_map_light == map_environment::map_light::cycle) ? m_weather.weather01()
	                                                                          : m_sky_weather01;
	ambient_in.map_kind = m_map_light;
	ambient_in.flash_active = ambient_flash.strength > 0.0; // a lit flash; a rising edge schedules a strike
	ambient_in.flash_x = ambient_flash.world_x;
	ambient_in.flash_y = ambient_flash.world_y;
	ambient_in.listener_x = m_camera.center_x();
	ambient_in.listener_y = m_camera.center_y();
	m_ambient.update(step_seconds, ambient_in, m_context.audio);
	if (m_recall_cooldown_seconds > 0.0)
	{
		m_recall_cooldown_seconds = std::max(0.0, m_recall_cooldown_seconds - step_seconds);
	}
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
#ifdef DEF_CLAUDE_TESTING
	// equip-path test hook: once the bag snapshot has arrived, equip the first bag item (fires once)
	if (m_auto_equip_on_enter && !m_auto_equip_done && m_networked && !m_owned_items.empty())
	{
		send_equip(m_owned_items.front().guid);
		m_auto_equip_done = true;
	}
#endif
	// the spawned player is a live entity: advance its animation clock so it idles like
	// any other entity. (Movement/input and the camera arrive with the full game loop.)
	m_player.advance(step_seconds);
	// swing busy window = the swing animation + a short end-of-swing recovery hold. While it runs, the swing
	// plays then holds its final frame; when it expires the player settles into the current stance's stand
	// pose (unless movement has since taken over - advance_along_path owns the moving-action reset). A new
	// swing cannot start until this clears (gated in engage_target / the queued + repeat fires below).
	m_player_flinch_seconds = std::max(0.0, m_player_flinch_seconds - step_seconds); // stagger timer (move lock)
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
		const int cur[4] = {m_vitals.hp, m_vitals.mp, m_vitals.sp, m_vitals.hunger};
		const int max[4] = {m_vitals.max_hp, m_vitals.max_mp, m_vitals.max_sp, m_vitals.max_hunger};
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
		// a creature that finished a one-shot swing/flinch returns to standing (else it freezes on the last
		// frame until the next server update). Dying is excluded - a corpse holds its final frame until it
		// vanishes (and creature::can_start blocks leaving dying before it finishes anyway).
		if (remote.second.is_creature && !remote.second.sim->is_moving() &&
		    remote.second.sim->action_finished())
		{
			const auto act = static_cast<game::creature_action>(remote.second.sim->action());
			if (act == game::creature_action::attack || act == game::creature_action::hit)
			{
				remote.second.sim->start_action(static_cast<std::uint8_t>(game::creature_action::stand));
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
		if (found == m_remote_entities.end() || found->second.dead ||
		    !attackable_target(*found->second.sim))
		{
			m_pending_attack_id = 0; // target gone, dying, or no longer attackable (Ctrl released mid-approach)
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

#ifdef DEF_CLAUDE_TESTING
	// npc-dialogue hook (HB_NPC_TALK): once entered, pick the nearest interactable NPC the server has
	// streamed and open the conversation through the real click-to-talk path (approach included).
	if (!m_npc_talk_demo.empty() && m_phase == phase::entered && m_npc_demo_target == 0 &&
	    (m_npc_demo_delay_seconds -= step_seconds) <= 0.0)
	{
		const game::entity* nearest = nullptr;
		int nearest_reach = std::numeric_limits<int>::max();
		for (const auto& [object_id, remote] : m_remote_entities)
		{
			if (!npc_interactable(remote))
			{
				continue;
			}
			const int reach = game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(),
			                                           remote.sim->tile_x(), remote.sim->tile_y());
			if (reach < nearest_reach)
			{
				nearest_reach = reach;
				nearest = remote.sim.get();
			}
		}
		if (nearest != nullptr)
		{
			m_npc_demo_target = nearest->id();
			hb::log::info("npc talk hook: approaching npc {} ({} tile(s) away)", m_npc_demo_target,
			              nearest_reach);
			begin_npc_interact(*nearest);
		}
	}
	// shop hook (HB_SHOP): once entered, find the NAMED keeper among the streamed remotes and open the
	// interaction through the real click-to-talk path; the shop offering is pressed on npc_interact_open.
	if (!m_shop_demo_npc.empty() && m_phase == phase::entered && m_shop_demo_target == 0)
	{
		for (const auto& [object_id, remote] : m_remote_entities)
		{
			if (!npc_interactable(remote))
			{
				continue;
			}
			const hb::shared::net::creature_cache_row* creature =
				m_context.content.creature_of(remote.creature_id);
			if (creature == nullptr || creature->internal_name != m_shop_demo_npc)
			{
				continue;
			}
			m_shop_demo_target = remote.sim->id();
			hb::log::info("shop hook: approaching '{}' (npc {})", m_shop_demo_npc, m_shop_demo_target);
			begin_npc_interact(*remote.sim);
			break;
		}
	}
	// combat hook (HB_ATTACK): in combat stance, engage the nearest live attackable creature through the
	// real click-to-attack path; the hold-to-attack repeat below keeps swinging, and a kill re-acquires.
	if (m_auto_attack && m_phase == phase::entered && !m_player_dead && m_attack_target_id == 0 &&
	    m_pending_attack_id == 0)
	{
		const game::entity* prey = nullptr;
		int prey_reach = std::numeric_limits<int>::max();
		for (const auto& [object_id, remote] : m_remote_entities)
		{
			if (!remote.is_creature || remote.dead || !attackable_target(*remote.sim))
			{
				continue;
			}
			const int reach = game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(),
			                                           remote.sim->tile_x(), remote.sim->tile_y());
			if (reach < prey_reach)
			{
				prey_reach = reach;
				prey = remote.sim.get();
			}
		}
		if (prey != nullptr)
		{
			m_player.set_combat_stance(true); // peace swings deal no damage - wear needs landed hits
			hb::log::info("attack hook: engaging creature {} ({} tile(s) away)", prey->id(), prey_reach);
			engage_target(*prey, true);
			m_attack_target_id = prey->id(); // arm the hold-repeat so swings continue at the cadence
			m_attack_target_type = 0;
		}
	}
#endif

	// hold-to-attack: while the left button stays down on an engaged creature, launch the next swing as soon
	// as the player is settled, in reach, and no longer mid-swing - so holding produces a steady sequence at
	// the swing cadence. m_attack_target_id is cleared on release (so a quick click lands exactly one swing,
	// via the pending fire above). Skipped while a swing is still queued so the two never double up.
	if (m_attack_target_id != 0 && m_pending_attack_id == 0)
	{
		const auto found = m_remote_entities.find(m_attack_target_id);
		if (found == m_remote_entities.end() || found->second.dead ||
		    !attackable_target(*found->second.sim))
		{
			m_attack_target_id = 0; // target gone, dying, or no longer attackable (Ctrl released on a neutral)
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
			const double head_y = foot.y + m_hitmask.silhouette_top(*target);
			spawn_damage_number(it->amount, foot.x, head_y);
			// flinch: the struck target plays its hit animation at the impact - but NEVER a DEAD target, so a
			// killing blow's own dying pose holds (can_start also refuses a hit mid-dying, but a corpse whose
			// death animation has finished must not twitch when the delayed number lands). For a surviving
			// local player it also stops any swing + locks movement until the flinch finishes.
			if (!target_dead)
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
			}
		}
		it = m_pending_impacts.erase(it);
	}
	update_damage_numbers(step_seconds); // age + retire the floating combat numbers
#ifdef DEF_CLAUDE_TESTING
	if (m_damage_demo)
	{
		constexpr double damage_demo_interval = 0.7;
		m_damage_demo_timer += step_seconds;
		if (m_damage_demo_timer >= damage_demo_interval)
		{
			m_damage_demo_timer = 0.0;
			for (const auto& entry : m_remote_entities)
			{
				if (!entry.second.is_creature)
				{
					continue;
				}
				const game::entity& creature = *entry.second.sim;
				const world_point foot = entity_render_center(creature, 0.0, tile_pixels);
				const double head_y = foot.y + m_hitmask.silhouette_top(creature);
				const int amount =
					1 + static_cast<int>((creature.id() * 13 + m_damage_numbers.size() * 7) % 280);
				spawn_damage_number(amount, foot.x, head_y);
			}
		}
	}
#endif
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
	if (m_phase == phase::failed)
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

#ifdef DEF_CLAUDE_TESTING
	// scripted autowalk: when the current step's slide has completed (or the player is at rest), kick
	// off the next one-tile step. Verifies the move-state machine + (from Phase 2) the smooth slide.
	if (m_autowalk && m_phase == phase::entered && m_warp_fade == warp_fade::none)
	{
		const bool step_done = !m_player.is_moving() || m_player.move_progress() >= 1.0;
		if (step_done)
		{
			const game::tile_delta delta = game::direction_delta(m_autowalk_dir);
			const int next_x = m_player.tile_x() + delta.dx;
			const int next_y = m_player.tile_y() + delta.dy;
			if (m_autowalk_remaining > 0 && m_map.in_bounds(next_x, next_y))
			{
				m_player.start_move(m_autowalk_dir, m_context.shift_down || m_context.game.run_toggle);
				--m_autowalk_remaining;
				hb::log::info("autowalk step -> tile ({},{})", m_player.tile_x(), m_player.tile_y());
			}
			else
			{
				m_autowalk = false;
				m_player.start_action(game::entity_action::stand_peace);
				hb::log::info("autowalk done at tile ({},{})", m_player.tile_x(), m_player.tile_y());
			}
		}
	}
#endif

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
				const game::tile_coord cursor = tile_at_screen(m_context.mouse_x, m_context.mouse_y);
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
		// content cache (design/plans/cache-system.md): the world-enter handshake answer arrives during the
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
					reconcile_reject(reject->x, reject->y, reject->direction);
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
					}
					else
					{
						// a live entity that simply left our interest area: drop it at once (no death fade)
						m_remote_entities.erase(vanished->object_id);
						hb::log::info("remote entity vanished: object {}", vanished->object_id);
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
					}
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
					}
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
							attacker->start_action(static_cast<std::uint8_t>(
								event->hit != 0 ? game::entity_action::attack_combat
								                : game::entity_action::attack_peace));
						}
					}

					// floating damage number on a landed hit - but scheduled to appear when the swing's
					// strike lands (a fraction of the attacker's attack-animation duration), not at the
					// swing's first frame, so the number reads as the blow connecting. update() spawns it.
					if (event->hit != 0 && event->damage > 0 && target != nullptr)
					{
						const double swing_duration =
							attacker != nullptr ? attacker->action_duration(attacker->action()) : 0.0;
						m_pending_impacts.push_back(
							{event->target_id, event->damage, attack_impact_fraction * swing_duration});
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
						}
						else if (target_remote != nullptr)
						{
							target_remote->dead = true;
							target->start_action(target_remote->is_creature
							                         ? static_cast<std::uint8_t>(game::creature_action::dying)
							                         : static_cast<std::uint8_t>(game::entity_action::dying));
						}
					}
				}
			}
			else if (id == hb::shared::net::message_id::entity_hp)
			{
				// the player's own current/max HP changed (took damage, respawned). Creature HP bars over
				// heads can reuse this later; for now only the local player's bar is driven.
				if (const auto hp = hb::shared::net::entity_hp::deserialize(incoming))
				{
					if (hp->object_id == m_player.id())
					{
						const int prev_hp = m_vitals.hp;
						m_vitals.hp = hp->hp;
						m_vitals.max_hp = hp->max_hp;
						// an HP GAIN (regen tick, drunk potion) floats a green "+N" up from the player - the same
						// style as damage numbers. Guard prev > 0 so a respawn (0 -> full) does not spew one, and
						// jitter the x a little so consecutive heals never stack on the exact same pixel.
						if (hp->hp > prev_hp && prev_hp > 0)
						{
							const world_point foot = entity_render_center(m_player, 0.0, tile_pixels);
							const int jitter = ((static_cast<int>(m_damage_numbers.size()) % 5) - 2) * 5;
							spawn_damage_number(hp->hp - prev_hp, foot.x + jitter, foot.y, true);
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
						m_vitals.level = static_cast<int>(xp->level);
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
					for (std::size_t i = 0; i < m_stats.attributes.size(); ++i)
					{
						m_stats.attributes[i] = static_cast<int>(update->stats[i]);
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
				// the server's day-night clock; update() feeds it into the light model each frame
				if (const auto clock = hb::shared::net::world_clock::deserialize(incoming))
				{
					constexpr double time_scale_max = 65535.0;
					m_sky_time01 = clock->time_scaled / time_scale_max;
				}
			}
			else if (id == hb::shared::net::message_id::map_weather)
			{
				// this map's sky levels; the name check drops a stale push racing a warp
				if (const auto weather = hb::shared::net::map_weather::deserialize(incoming))
				{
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
			else if (id == hb::shared::net::message_id::action_notice)
			{
				// a brief reason an action was rejected (drop onto a full tile, full bag, not-your-loot, ...)
				if (const auto notice = hb::shared::net::action_notice::deserialize(incoming))
				{
					show_notice(static_cast<hb::shared::net::notice_code>(notice->code));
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
						// the raw item + effect names) from the items cache by item_id (design/plans/cache-system.md).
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
						// per-instance wear rides the wire (design/plans/shop-dialog.md): 0 of a positive max =
						// broken (red icon, equip/use blocked, repairable at a blacksmith)
						entry.current_durability = static_cast<int>(owned.current_durability);
						entry.max_durability = static_cast<int>(owned.max_durability);
						if (def != nullptr)
						{
							entry.display_id = static_cast<int>(def->display_id);
							entry.item_type = static_cast<int>(def->item_type);
							entry.item_sub_type = static_cast<int>(def->item_sub_type);
							entry.material_type = static_cast<int>(def->material_type);
							entry.equip_position = static_cast<int>(def->equip_position);
							entry.effect_id = static_cast<int>(def->effect_id);
							entry.effect_type = static_cast<int>(def->effect_type);
							entry.effect_value1 = def->effect_value1;
							entry.effect_value2 = def->effect_value2;
							entry.damage_min = static_cast<int>(def->damage_min);
							entry.damage_max = static_cast<int>(def->damage_max);
							entry.defense = static_cast<int>(def->defense);
							entry.sex_restriction = static_cast<int>(def->sex_restriction);
							entry.sell_price = def->sell_price;
							entry.effect_name = def->effect_name;
							entry.name = def->item_name;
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
				}
			}
			else if (id == hb::shared::net::message_id::npc_interact_open)
			{
				// an NPC interaction opened: the server rolled the greeting; everything displayable
				// resolves from the dialogue cache by id (design/plans/npc-dialogue.md)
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
#ifdef DEF_CLAUDE_TESTING
					// the tour/node hooks press the first offering button as soon as the menu opens
					if (!m_npc_talk_demo.empty() && m_npc_talk_demo != "menu")
					{
						const auto remote = m_remote_entities.find(open->npc_guid);
						if (remote != m_remote_entities.end())
						{
							const auto& offerings =
								m_context.content.offerings_of(remote->second.creature_id);
							if (!offerings.empty())
							{
								send_npc_offering_request(open->npc_guid, offerings.front().id);
							}
						}
					}
					// the shop hook presses the keeper's Shop offering as soon as the menu opens
					if (!m_shop_demo_npc.empty() && open->npc_guid == m_shop_demo_target)
					{
						const auto remote = m_remote_entities.find(open->npc_guid);
						if (remote != m_remote_entities.end())
						{
							for (const hb::shared::net::npc_offering_row& offering :
							     m_context.content.offerings_of(remote->second.creature_id))
							{
								if (static_cast<game::offering_kind>(offering.kind) ==
								    game::offering_kind::shop)
								{
									hb::log::info("shop hook: pressing shop offering {}", offering.id);
									send_shop_open_request(open->npc_guid, offering.id);
									break;
								}
							}
						}
					}
#endif
				}
			}
			else if (id == hb::shared::net::message_id::npc_talk_state)
			{
				// the conversation moved to a talk node (tree entry or a branch)
				if (const auto state = hb::shared::net::npc_talk_state::deserialize(incoming))
				{
					hb::log::info("npc talk: npc {} at node {}", state->npc_guid, state->node_id);
					m_npc_bar.show_node(state->npc_guid, state->node_id);
#ifdef DEF_CLAUDE_TESTING
					// the tour hook picks the first choice once (root -> answer branch), then leaves
					if (m_npc_talk_demo == "tour")
					{
						++m_npc_demo_talk_states;
						if (m_npc_demo_talk_states == 1)
						{
							const auto& choices = m_context.content.choices_of(state->node_id);
							if (!choices.empty())
							{
								send_npc_choice_request(state->npc_guid, choices.front().id);
							}
						}
						else
						{
							send_npc_leave_request(state->npc_guid);
						}
					}
#endif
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
				}
			}
			else if (id == hb::shared::net::message_id::shop_open)
			{
				// the picked Shop offering was honoured: open the window with the shop's tabs, wares, and
				// the character's buy-back pool (design/plans/shop-dialog.md, phase 3)
				if (const auto open = hb::shared::net::shop_open::deserialize(incoming))
				{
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
#ifdef DEF_CLAUDE_TESTING
					// the shop hook runs its one scripted action against the freshly-opened shop
					if (!m_shop_demo_npc.empty() && open->npc_guid == m_shop_demo_target && !m_shop_demo_acted)
					{
						m_shop_demo_acted = true;
						if (m_shop_demo_action == "buy" && !m_shop_stock.empty())
						{
							hb::log::info("shop hook: buying 1x item {}", m_shop_stock.front().item_id);
							send_shop_buy_request(m_shop_stock.front().item_id, 1);
						}
						else if (m_shop_demo_action == "sell")
						{
							for (const panel_item& owned : m_owned_items)
							{
								if (owned.sell_price > 0 && owned.item_id != game::gold_item_id)
								{
									hb::log::info("shop hook: selling guid {} ('{}')", owned.guid, owned.name);
									send_shop_sell_request(owned.guid, 0); // 0 = the whole stack (demo)
									break;
								}
							}
						}
						else if (m_shop_demo_action == "buyback" && !m_shop_sold.empty())
						{
							hb::log::info("shop hook: buying back row {}", m_shop_sold.front().buyback_id);
							send_shop_buyback_request(m_shop_sold.front().buyback_id);
						}
						else if (m_shop_demo_action == "repairall")
						{
							hb::log::info("shop hook: repairing all (total {})", m_repair_all_cost);
							send_shop_repair_request(0, true);
						}
					}
#endif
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
	if (!alive && m_phase == phase::connecting)
	{
		hb::log::warning("world connection dropped before entry");
		mark_enter_failed();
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
		// refresh the lamp shadow sources BEFORE any branch: the sorted world pass projects from them,
		// and the debug light readout queries them even when the map-overview branch skips that pass
		rebuild_world_lamps();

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
			// layer shades them. The falling STREAKS are NOT drawn here - draw_world_sorted below
			// interleaves each one by its own impact tile, so a drop in front of a prop draws over
			// it and one behind is occluded (set_view_origin stays current for that pass too).
			m_weather.set_view_origin(m_camera.to_world_x(0), m_camera.to_world_y(0));
			m_weather.draw_ground_splashes(target);
			// Objects, the player, and other entities all draw in ONE depth-sorted pass (by tile y, then
			// x) so nearer-the-camera (greater y, then greater x) draws on top - the original's row-major
			// object order. Each caster's projected shadow is drawn just before its own sprite (so it lands
			// on the ground beneath it), reproducing the original's interleaved shadow-then-sprite order.
			draw_world_sorted(target, extra_seconds);
			// the world's ambient light: full day multiplies by a faint warm tint (near no-op), night
			// sinks the whole scene into the moonlit blue - world layer only, the UI above stays
			// bright. An overcast/stormy sky pulls the whole ambient down on top of the cycle.
			color ambient = m_light.ambient_color();
			const double sky_keep = 1.0 - m_weather.ambient_gloom();
			ambient.r = static_cast<std::uint8_t>(std::lround(ambient.r * sky_keep));
			ambient.g = static_cast<std::uint8_t>(std::lround(ambient.g * sky_keep));
			ambient.b = static_cast<std::uint8_t>(std::lround(ambient.b * sky_keep));
			target.begin_light_layer(ambient);
			if (m_night_glow == nullptr)
			{
				m_night_glow = make_glow(target, night_glow_texture_size); // shared radial falloff
			}
			// cloud shadows first, BENEATH every local light: lamps and the player's night pool sit
			// under the clouds, so their light still punches through the overcast (world-anchored:
			// refresh where the view sits on the map before every weather draw)
			m_weather.set_view_origin(m_camera.to_world_x(0), m_camera.to_world_y(0));
			m_weather.draw_cloud_shadows(target);
			// the player's night-vision pool: a soft radial lift around the player toward the near-night
			// level, so you see better close by and the distance deepens - it fades away with the day
			// (the glow delta is zero outside the night)
			const color night_glow = m_light.player_glow_color();
			if ((night_glow.r | night_glow.g | night_glow.b) != 0)
			{
				const world_point player_center = entity_render_center(m_player, extra_seconds, tile_pixels);
				const float glow_x = static_cast<float>(m_camera.to_screen_x(player_center.x));
				const float glow_y = static_cast<float>(m_camera.to_screen_y(player_center.y));
				target.draw_tinted_scaled_additive(
					*m_night_glow, rect{0, 0, night_glow_texture_size, night_glow_texture_size},
					glow_x - night_glow_radius, glow_y - night_glow_radius, night_glow_radius * 2.0f,
					night_glow_radius * 2.0f, night_glow);
			}
			// object-mounted lights (data-driven, light_emitters.json): gather every visible light's
			// screen placement once - the floor-pool, halo, and post-composite core passes below all
			// reuse it. Every component scales by how deep into night we are: the old "day saturates
			// them away" free ride only held when pools maxed DIRECTLY against the near-white ambient -
			// the merge scratch ADDS instead, which would leave a pale over-white patch under every lamp
			// at noon, so the lamps now fade with the day exactly like the flame cores and lamp shadows.
			const double lamp_night = 1.0 - m_light.time_strength();
			std::vector<lamp_glow> lit_lamps;
			if (lamp_night > 0.0)
			{
				for (const auto& [object_id, object] : m_map_objects)
				{
					const light_emitters::object_lights* lights =
						light_emitters::find(object.display_id);
					if (lights == nullptr)
					{
						continue;
					}
					const game::object_sheet_cell cell = game::object_sheet_cell_of(object.display_id);
					const hb::shared::sprite_sheet::sprite_frame frame =
						m_context.object_sprites[cell.sprite].get_frame(cell.frame);
					// the art's top-left = tile anchor + the frame's own pivot; the emitter and the
					// authored ambient-pool center are both art-local from there
					const float art_left = static_cast<float>(m_camera.origin_x()
					    + object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x);
					const float art_top = static_cast<float>(m_camera.origin_y()
					    + object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y);
					for (std::size_t head = 0; head < lights->sources.size(); ++head)
					{
						const light_emitters::light_source_def& light = lights->sources[head];
						// organic flame: +/- flicker around full intensity; phase seeded per tile AND
						// per head, so neither neighbouring posts nor a triple post's own heads pulse
						// in sync
						const double phase = object.tile_x * flame_phase_per_tile_x
						    + object.tile_y * flame_phase_per_tile_y + head * flame_phase_per_head;
						const double flame =
							1.0 + light.flicker * (flicker(m_flame_seconds, phase) * 2.0 - 1.0);
						lit_lamps.push_back({&light, art_left + static_cast<float>(light.x),
						                     art_top + static_cast<float>(light.y),
						                     art_left + static_cast<float>(light.ambient_x),
						                     art_top + static_cast<float>(light.ambient_y), flame});
					}
				}
				// tile-mounted lights (wall/torch art baked into blocking tiles): the map-load scan
				// found them all; here only the ones whose pool could reach the view join the pass.
				// A tile's light positions are relative to its 32x32 cell (no pivot, no anchor).
				for (const tile_lamp& lamp : m_tile_lamps)
				{
					const float art_left =
						static_cast<float>(m_camera.origin_x() + lamp.tile_x * tile_pixels);
					const float art_top =
						static_cast<float>(m_camera.origin_y() + lamp.tile_y * tile_pixels);
					for (std::size_t head = 0; head < lamp.lights->sources.size(); ++head)
					{
						const light_emitters::light_source_def& light = lamp.lights->sources[head];
						const float reach_x = light.ambient_radius_x + flame_halo_radius_x;
						const float reach_y = light.ambient_radius_y + flame_halo_radius_y;
						if (art_left + tile_pixels + reach_x < 0.0f
						    || art_left - reach_x > static_cast<float>(m_camera.view_width())
						    || art_top + tile_pixels + reach_y < 0.0f
						    || art_top - reach_y > static_cast<float>(m_camera.view_height()))
						{
							continue; // its pool cannot touch the view this frame
						}
						const double phase = lamp.tile_x * flame_phase_per_tile_x
						    + lamp.tile_y * flame_phase_per_tile_y + head * flame_phase_per_head;
						const double flame =
							1.0 + light.flicker * (flicker(m_flame_seconds, phase) * 2.0 - 1.0);
						lit_lamps.push_back({&light, art_left + static_cast<float>(light.x),
						                     art_top + static_cast<float>(light.y),
						                     art_left + static_cast<float>(light.ambient_x),
						                     art_top + static_cast<float>(light.ambient_y), flame});
					}
				}
			}
			if (!lit_lamps.empty())
			{
				const rect glow_source{0, 0, night_glow_texture_size, night_glow_texture_size};
				// the floor pools first, max-merged in the light-merge scratch: where pools overlap
				// they collapse into one smooth bubble (per-channel max against black - the channels
				// scale together, so no hue shift), and the scratch then ADDS onto the light layer
				// once, fading each pool warmly into the ambient. Max ignores alpha, so the intensity
				// (base level x brightness x flame x night) is pre-scaled into the tint's RGB, and the
				// texture is the premultiplied glow (falloff in RGB).
				if (m_pool_glow == nullptr)
				{
					m_pool_glow = make_glow_premultiplied(target, night_glow_texture_size);
				}
				target.begin_light_merge();
				for (const lamp_glow& lamp : lit_lamps)
				{
					const light_emitters::light_source_def& light = *lamp.light;
					const double intensity =
						flame_floor_intensity * light.brightness * lamp.flame * lamp_night;
					const auto pool_channel = [&](std::uint8_t channel)
					{
						return static_cast<std::uint8_t>(
							std::clamp<long>(std::lround(channel * intensity), 0, 255));
					};
					target.draw_tinted_scaled_max(
						*m_pool_glow, glow_source, lamp.pool_x - light.ambient_radius_x,
						lamp.pool_y - light.ambient_radius_y, light.ambient_radius_x * 2.0f,
						light.ambient_radius_y * 2.0f,
						color{pool_channel(light.tint.r), pool_channel(light.tint.g),
						      pool_channel(light.tint.b), 255});
				}
				target.end_light_merge();
				// then the source halos, additive OVER the merged pools: the bright glass heads
				// themselves, overdriven past a single pass - the flickered total splits into
				// full-alpha passes plus the remainder, and additive blending sums them back to the
				// exact intensity
				for (const lamp_glow& lamp : lit_lamps)
				{
					const light_emitters::light_source_def& light = *lamp.light;
					double halo_total = flame_halo_alpha * flame_halo_intensity * light.brightness
					    * lamp.flame * lamp_night;
					while (halo_total > 0.5)
					{
						const std::uint8_t pass_alpha =
							static_cast<std::uint8_t>(std::clamp<long>(std::lround(halo_total), 0, 255));
						target.draw_tinted_scaled_additive(
							*m_night_glow, glow_source, lamp.emitter_x - flame_halo_radius_x,
							lamp.emitter_y - flame_halo_radius_y, flame_halo_radius_x * 2.0f,
							flame_halo_radius_y * 2.0f,
							color{light.tint.r, light.tint.g, light.tint.b, pass_alpha});
						halo_total -= 255.0;
					}
				}
			}
			// the fireflies' night glows: a tiny additive pool riding each bug the world pass drew
			// this frame, breathing with its blink and gone by day (same fade as every night light)
			if (lamp_night > 0.0 && !m_firefly_glows.empty() && m_night_glow != nullptr)
			{
				const rect glow_source{0, 0, night_glow_texture_size, night_glow_texture_size};
				for (const firefly_glow& glow : m_firefly_glows)
				{
					const auto alpha = static_cast<std::uint8_t>(std::clamp<long>(
						std::lround(firefly_glow_alpha * glow.brightness * lamp_night), 0, 255));
					target.draw_tinted_scaled_additive(
						*m_night_glow, glow_source, glow.x - firefly_glow_radius,
						glow.y - firefly_glow_radius, firefly_glow_radius * 2.0f,
						firefly_glow_radius * 2.0f,
						color{firefly_night_color.r, firefly_night_color.g, firefly_night_color.b,
						      alpha});
				}
			}
			// the lightning wash is REAL LIGHT: added into the layer so the strike genuinely lights
			// the scene (night ambient and cloud shadows wash out under it)
			m_weather.draw_lightning_light(target);
			target.end_light_layer();
			// the flame cores: added OVER the composited world - the multiply layer above can only
			// darken the art, so this is the one pass that can over-expose the glass head and put the
			// flame visibly inside the lamp; it fades out with daylight like every night light
			const double core_strength = 1.0 - m_light.time_strength();
			if (core_strength > 0.0)
			{
				const auto whiten = [](std::uint8_t channel)
				{
					return static_cast<std::uint8_t>(std::lround(
						static_cast<float>(channel) + (255.0f - static_cast<float>(channel)) * flame_core_whiten));
				};
				constexpr float core_radius_x = flame_halo_radius_x * flame_core_scale;
				constexpr float core_radius_y = flame_halo_radius_y * flame_core_scale;
				for (const lamp_glow& lamp : lit_lamps)
				{
					const light_emitters::light_source_def& light = *lamp.light;
					const std::uint8_t core_alpha = static_cast<std::uint8_t>(std::clamp<long>(
						std::lround(flame_core_alpha * light.brightness * lamp.flame * core_strength), 0,
						255));
					target.draw_tinted_scaled_additive(
						*m_night_glow, rect{0, 0, night_glow_texture_size, night_glow_texture_size},
						lamp.emitter_x - core_radius_x, lamp.emitter_y - core_radius_y,
						core_radius_x * 2.0f, core_radius_y * 2.0f,
						color{whiten(light.tint.r), whiten(light.tint.g), whiten(light.tint.b), core_alpha});
				}
			}
			// the lightning's over-expose kicker: alive only through the bright phase, on top of the
			// lit world - the multiply ceiling cannot white-out, so this small additive pass does
			m_weather.draw_lightning_kicker(target);
#ifdef DEF_CLAUDE_TESTING
			if (m_map_ready && m_context.game.debug_grid)
			{
				draw_tile_grid(target);
			}
			if (m_context.game.debug_light_overlay)
			{
				draw_light_overlay_world(target); // the ray toward the lamp + its ground marker, in-world
			}
#endif

			target.end_world_layer(static_cast<float>(m_camera.subpixel_x()),
			                       static_cast<float>(m_camera.subpixel_y()));

			// combat-feedback overlay (creature names + floating damage numbers) on top of the composited
			// world, drawn crisp in the UI layer (positioned from the world view via the camera)
			draw_entity_overlays(target, extra_seconds);
			// Alt-revealed ground-item name labels, in the same crisp UI overlay layer
			draw_ground_item_labels(target);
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

		// all normal-tier windows (the Settings, Character, the inventory, and the minimap dialogs) render UNDER the
		// HUD so the action bar stays on top of them; modal dialogs render OVER the HUD afterwards. Focus /
		// z-order within this layer is the dialog manager's job (click-to-raise).
		m_dialogs.render_under_hud(target, m_context);
		// an item being dragged between windows floats above the dialog stack but below the HUD (where the
		// inventory's own floating icon used to sit) - the broker draws it at the live UI scale on the cursor.
		m_dialogs.render_drag_overlay(target, m_context);

		// in-game HUD bar across the bottom: the wooden background, the portrait + stat frame, the HP / MP /
		// stamina / hunger fills (each EASES toward its true value via m_vital_fill so a hit/heal slides
		// rather than snaps), the stance toggle, the action-button grid (a visual placeholder for now), and
		// the exp bar. Layout offsets are HUD-local constants derived from the reference composite.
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
				const int fw = static_cast<int>(std::clamp(frac, 0.0, 1.0) * hud_bar_h_w);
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
				const int fh = static_cast<int>(std::clamp(frac, 0.0, 1.0) * hud_bar_v_h);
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

			// stance toggle: peace or combat per the player's current stance
			blit(m_player.is_combat_stance() ? ui_widgets::hud_stance_combat : ui_widgets::hud_stance_peace,
			     hud_x + hud_stance_x, hud_y + hud_stance_y);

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
			const int green_w = static_cast<int>(std::clamp(exp_fraction, 0.0, 1.0) * hud_exp_w);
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

	// connecting / failed: the "entering the world" popup (a normal-tier dialog) over the dusk backdrop. It
	// reads the entering notice, or the failure text once mark_enter_failed swapped it in; a normal-tier
	// dialog renders here (render_over_hud is for modals, of which there are none on this screen).
	m_dialogs.render_under_hud(target, m_context);
}

} // namespace hb::client
