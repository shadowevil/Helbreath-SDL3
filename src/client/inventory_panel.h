#pragma once

#include "events.h"
#include "item_hitmask.h"
#include "renderer.h"

#include "shared/util/claude_testing.h"

#include <cstdint>
#include <span>
#include <string>

namespace hb::client
{

struct screen_context;

// One owned item to draw free-floating on the panel: which display to render (display_id) and where on the
// panel (pos_x/pos_y, panel-relative logical pixels, pos_z the draw layer), plus the stack size and the
// localized text its tooltip shows. Populated from the inventory_update stream; the display_id resolves to a
// pack icon, or a magenta placeholder when the catalog cannot resolve it. guid is the durable instance id a
// drag persists against.
struct panel_item
{
	std::uint64_t guid = 0;
	int display_id = 0;
	int location = 0;     // item_location enum: 0 inventory (bag), 1 equipped, 2 storage
	int pos_x = 0;
	int pos_y = 0;
	int pos_z = 1;        // draw layer / stacking order (higher = nearer the front)
	int quantity = 1;
	// gameplay stats the tooltip shows (enum codes from shared/game/item.h; the client localizes them)
	int item_type = 0;
	int item_sub_type = 0;
	int material_type = 0;
	int equip_position = 0;
	// use-effect (item_effect enum + its two values): effect_id 0 = none; value1/value2 feed the {v1}/{v2} of the
	// server's localized template (a future cache deliverable). The double-click-to-use gate is server-validated.
	int effect_id = 0;
	int effect_type = 0; // effect_trigger enum (0 = none, on_use = 1): the tooltip's "On use:" / "On hit:" prefix
	int effect_value1 = 0;
	int effect_value2 = 0;
	// melee damage range for a weapon (0/0 for non-weapons); the tooltip shows "Damage: min-max"
	int damage_min = 0;
	int damage_max = 0;
	int defense = 0; // defense for an armor/clothing item (0 otherwise); the tooltip shows "Defense: N"
	int sex_restriction = 0; // sex_requirement enum (0 = any); gates equip + shows a "<sex> only" tooltip line
	// the gameplay definition id (world.db items(id), from the items cache / the wire) - keys cache lookups
	// (the gold wallet sum); 0 = unknown (a cache-miss placeholder)
	int item_id = 0;
	// per-instance durability (design/plans/shop-dialog.md, phase 2a). 0/0 = indestructible (no read-out);
	// 0 of a positive max = BROKEN: the icon reads red, equip/use is blocked up front, repair restores it.
	int current_durability = 0;
	int max_durability = 0;
	// what a shop pays for ONE unit (items cache sell_price; 0 = not sellable). Carried on the item so the
	// shop's sell/repair read-outs price from the same number the server charges with.
	int sell_price = 0;
	std::string name;        // tooltip title (raw internal item name)
	std::string description; // tooltip body (raw interim placeholder)
	// the effect's raw INTERNAL name from the wire (e.g. "heal"; empty = no effect). The tooltip shows this raw,
	// like the name/description - the localized effect DESCRIPTION is server-authored and comes from the cache.
	std::string effect_name;
};

// The result of a finished item drag the owning screen persists: it sends an inventory_move_request for it.
// pos_z rides along because grabbing an item raises it to the front of the stack (a layer change that must
// outlive the drag, so it has to persist too).
struct panel_item_move
{
	bool committed = false;
	std::uint64_t guid = 0;
	int pos_x = 0;
	int pos_y = 0;
	int pos_z = 1;
	// a double-click on a bag item asks the owner to equip it (0 = no equip this event)
	std::uint64_t equip_guid = 0;
};

// The in-game inventory window: a single wooden-panel sprite, drawn at the user's UI scale, freely
// draggable anywhere, toggled by the action-bar inventory button (row 0, col 1) and closed by a right-click
// (or by pressing that button again). Owned items free-float on it using their pack icons: hover brightens
// the item under the cursor (pixel-perfect, with a small hit margin), and left-pressing an item grabs it -
// the item drags with the cursor and its tooltip (name + description) shows while held; releasing persists
// the new position. Deliberately NOT a `dialog` subclass: the dialog base force-draws content-box chrome,
// and this sprite is already a complete panel, so it would double-frame. It reuses the same UI-scale math.
class inventory_panel
{
public:
	void toggle();
	void close() { m_open = false; }
	[[nodiscard]] bool is_open() const { return m_open; }

	// Counts down the double-click window (no native double-click event); the owner calls it each frame.
	void update(double step_seconds);

	// Draws the panel and the owned items free-floating on it (front-most last), a faint highlight on the
	// hovered or dragged item, and - while an item is held - its tooltip near the cursor. items are the bag
	// contents (the caller filters to inventory-located items); wearer_sex (0 = male, 1 = female) picks the
	// gendered icon.
	void render(renderer& target, screen_context& ctx, std::span<const panel_item> items, int wearer_sex);

	// Draws the standard item tooltip (name / type / material / equip slot / description) near the cursor, in
	// UI-logical space clamped to the view. Static so any window can reuse the one tooltip look - the Character
	// window shows it for the equip slot under the cursor. Pass the item whose tooltip to show.
	static void render_item_tooltip(renderer& target, screen_context& ctx, const panel_item& item);

	// Draws the held-item tooltip: the tooltip for the item with `held_guid` in `items`, or nothing when
	// held_guid is 0 / not present. The shared "what is on the cursor" tooltip every drag SOURCE shows.
	static void render_held_tooltip(renderer& target, screen_context& ctx, std::span<const panel_item> items,
	                                std::uint64_t held_guid);

	// Routes hover (mouse move), item drag (left press/move/release on an item), and window drag (press on
	// empty panel). items is mutable so a live drag updates the dragged item's position; on a release that
	// moved an item, out_move is filled for the owner to persist. Returns true when the event was consumed.
	bool handle_event(const event& incoming, screen_context& ctx, std::span<panel_item> items, int wearer_sex,
	                  panel_item_move& out_move);

#ifdef DEF_CLAUDE_TESTING
	// Test/capture hook: grab the first item exactly as a left-press would (so its highlight + tooltip
	// render), and report the on-screen point of its icon centre so the caller can park the cursor there
	// for the tooltip anchor. No-op when the panel is closed or empty.
	void demo_grab_first(screen_context& ctx, std::span<const panel_item> items, int wearer_sex,
	                     int& out_cursor_x, int& out_cursor_y);
#endif

private:
	// Size the panel from its sprite frame and centre it in the view; runs once each time it opens.
	void ensure_metrics(screen_context& ctx);
	// The guid of the front-most item whose silhouette (within the hit margin) the screen point lands on, or
	// 0. Tests front-to-back (highest pos_z first, later-drawn breaking ties) and stops at the first hit,
	// with a cheap broad-phase rect gate before each per-pixel test. Lazily loads the pack hit-masks.
	std::uint64_t item_at(int screen_x, int screen_y, screen_context& ctx, std::span<const panel_item> items,
	                      int wearer_sex);

	bool m_open = false;
	bool m_metrics_ready = false;
	rect m_panel{}; // logical position + logical (unscaled) size; on-screen size is this times the UI scale
	bool m_dragging = false; // dragging the WINDOW (a press on empty panel area)
	int m_drag_dx = 0;
	int m_drag_dy = 0;

	// item interaction state (separate from the window drag)
	item_hitmask m_item_masks;       // pixel-perfect pack-icon hit masks, lazily loaded
	std::uint64_t m_hover_guid = 0;  // item under the cursor (highlight), refreshed on each move
	std::uint64_t m_drag_guid = 0;   // item being dragged (0 = none); its tooltip shows while held
	int m_item_drag_dx = 0;          // grab offset of the cursor within the dragged item (logical)
	int m_item_drag_dy = 0;
	int m_drag_origin_x = 0;         // the dragged item's position at grab, to snap back if dropped off-panel
	int m_drag_origin_y = 0;
	int m_drag_origin_z = 1;         // the dragged item's layer at grab, to restore if dropped off-panel
	bool m_item_moved = false;       // the current item drag actually changed position (persist on release)
	bool m_item_raised = false;      // the grab raised the item's layer (persist even with no position change)

	// double-click detection: a second press on the same item, soon + close, equips it (no native event)
	double m_double_click_timer = 0.0;
	std::uint64_t m_double_click_guid = 0;
	int m_double_click_x = 0;
	int m_double_click_y = 0;
};

} // namespace hb::client
