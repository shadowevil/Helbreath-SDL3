#pragma once

#include "renderer.h"
#include "ui_colors.h" // opaque_black / transparent_black, the neutral blacks both palettes share

namespace hb::client::world_colors
{

	// The world-render palette (HB-0622): colours the world, its weather, light and effects draw in - never UI.
	// The UI's own palette is ui_colors.h; build a shade at another alpha with ui_colors::at_alpha.

	// "No colour laid on": alpha 0 carries none, so a status tint or a stamp readback starts here.
	inline constexpr color no_tint = ui_colors::transparent_black;
	// The world is black where no ground is drawn (the map edge).
	inline constexpr color world_void = ui_colors::opaque_black;
	// The light layer's black at full alpha: no light at all; a night glow cuts light out in it.
	inline constexpr color unlit = ui_colors::opaque_black;
	// A drop shadow's silhouette ink; its alpha is the shadow's darkness, set per draw.
	inline constexpr color silhouette_black = ui_colors::opaque_black;

	// A lightning strike's channel glow: cold blue-white.
	inline constexpr color lightning_strike_tint{206, 224, 255, 255};
	// The fireflies: warm green-gold at night, the classic firefly; a faint dark mote in daylight.
	inline constexpr color firefly_night{206, 255, 140, 235};
	inline constexpr color firefly_day{84, 104, 66, 140};

	// Rain: the pale blue-grey translucent streak, and its splashes (their alpha set per ripple as it fades).
	inline constexpr color rain_streak{188, 205, 224, 132};
	inline constexpr color rain_ripple{205, 220, 236, 0};
	inline constexpr color rain_speck{212, 226, 240, 0};
	// The cloud shade carries a LITTLE colour for depth (user spec, subtle); the occluder carries none.
	inline constexpr color cloud_shadow_day{64, 58, 32, 0};
	inline constexpr color cloud_shadow_night{34, 42, 66, 0};
	inline constexpr color cloud_occluder = no_tint;
	// Light shafts are ADDITIVE, so the colour lives in the channel RATIO: the night blue is deliberately saturated.
	inline constexpr color shaft_day{255, 226, 158, 0};
	inline constexpr color shaft_night{58, 108, 235, 0};

	// The teleport smoke's own colour (before its data loads), the pale mist its ground haze mixes toward, and the
	// bright point at a mote's heart.
	inline constexpr color teleport_smoke_default{159, 208, 255, 255};
	inline constexpr color teleport_haze_mist{200, 200, 210, 255};
	inline constexpr color teleport_mote_core{255, 255, 240, 255};
	// A destination spell's aim patch over a tile it cannot land on.
	inline constexpr color destination_invalid_tint{255, 64, 56, 255};
	// The Dark Knights set's smoke trail: near-black with a cold violet cast; alpha is per draw.
	inline constexpr color shadow_trail_smoke{14, 10, 22, 0};

	// The placement ghost (HB-0660): the object at about 70% over the tile it would stand on, and the same ghost
	// tinted red when that tile refuses it.
	inline constexpr color placement_ghost_valid{255, 255, 255, 176};
	inline constexpr color placement_ghost_refused{255, 72, 64, 176};
	// HB-0802: a server object the Object Editor removed on this client, still drawn faint and red while the editor is
	// on so it can be picked and reverted
	inline constexpr color dev_removed_ghost{255, 72, 64, 96};
	// The fishing cast spot (HB-0715) reuses the ghost's two tints; a bobber's ripple rings are the sim's pale
	// water-white, their alpha set per ring as it grows.
	inline constexpr color fishing_spot_valid = placement_ghost_valid;
	inline constexpr color fishing_spot_refused = placement_ghost_refused;
	inline constexpr color fishing_ripple{232, 244, 242, 0};

	// DEF_CLAUDE_TESTING overlays drawn over the world (path, tile tints, spawns, the light debug, the object probe).
	inline constexpr color debug_path_planned{120, 230, 120, 110};    // the planned path, light green
	inline constexpr color debug_path_entering{40, 150, 40, 160};     // the tile being stepped into, darker green
	inline constexpr color debug_tint_teleport{120, 200, 255, 90};    // low alpha so the ground reads through
	inline constexpr color debug_tint_object{120, 255, 140, 90};
	inline constexpr color debug_tint_blocked{255, 110, 110, 90};
	inline constexpr color debug_tint_no_damage{255, 215, 60, 100};   // H overlay: a no-damage tile (HB-0757), gold
	inline constexpr color debug_tint_farm{200, 140, 70, 100};        // H overlay: a farm tile (HB-0757), amber-brown
	inline constexpr color debug_teleport_pick{255, 220, 80, 255};   // the teleport editor picked-tile outline
	inline constexpr color debug_teleport_added{80, 255, 120, 255};   // an override-added pad's outline
	inline constexpr color debug_teleport_removed{255, 90, 90, 140};  // an override-removed pad's faint outline
	inline constexpr color debug_block_added{255, 150, 40, 255};      // an override-blocked tile's inset outline, orange
	inline constexpr color debug_block_removed{255, 70, 200, 255};    // an override-opened tile's inset outline, magenta
	inline constexpr color debug_footprint_tile{80, 230, 255, 255};   // the Object Editor's footprint tile outline, cyan
	inline constexpr color debug_footprint_anchor{255, 255, 255, 255}; // its anchor tile's mark, white
	inline constexpr color debug_spawn_anchor{210, 120, 255, 120};
	inline constexpr color debug_spawn_outline{255, 220, 90, 200};
	inline constexpr color debug_grid{255, 255, 255, 64};             // faint white lattice on tile seams
	inline constexpr color debug_player_tile{255, 80, 80, 170};       // the exact tile the player stands on
	inline constexpr color debug_light_marker{255, 80, 80, 255};
	inline constexpr color debug_sun{255, 216, 64, 255};
	inline constexpr color debug_sun_core{255, 250, 210, 255};
	inline constexpr color debug_lamp_bearing{255, 216, 64, 210};     // dotted ray: player toward the lamp
	inline constexpr color debug_shadow_ray{110, 90, 255, 230};       // solid ray: the player's shadow direction
	inline constexpr color debug_light_text{255, 220, 120, 255};
	inline constexpr color debug_light_text_shadow{24, 16, 4, 255};
	inline constexpr color debug_object_id_plate{8, 8, 8, 200};
	inline constexpr color debug_object_id_ink{255, 232, 128, 255};
	inline constexpr color debug_target_outline{140, 235, 255, 255};
	// HB-0884's press map overlay: a body's press, an object's or tile's, and the push ticks; the alpha is the most a
	// full press shows, scaled by its strength
	inline constexpr color debug_press_body{255, 110, 30, 190};
	inline constexpr color debug_press_object{60, 150, 255, 190};
	inline constexpr color debug_press_push{255, 255, 255, 230};

} // namespace hb::client::world_colors
