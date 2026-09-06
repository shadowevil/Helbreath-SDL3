#pragma once

#include "dialog.h"

#include "effect_player.h" // blend_mode (the override the blend buttons pick)

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace hb::client
{

// The callbacks the spell book fires back into the in-game screen. Arming an effect or a spell is mutually
// exclusive (the screen enforces it too); Clear disarms whatever is armed; the blend override applies only
// to raw-effect preview.
struct spell_book_callbacks
{
	std::function<void(const std::string&)> on_select_effect; // Effects tab: arm a raw effect by id
	std::function<void(const std::string&)> on_select_spell;  // Magic tab: arm a spell by id (display_id)
	std::function<void()> on_clear;
	std::function<void(std::optional<effect_player::blend_mode>)> on_set_blend;
};

// The dev spell book: two tabs. "Effects" is the scrollable, hover-highlighted list of baked effect names
// (click to arm; a fixed footer with a Clear button and blend buttons Default / Add / Alpha / None). "Magic"
// is the list of data-driven spells (data/spells.json) shown by their raw name; click to arm the spell, then
// click a world tile to cast it. A verification harness for the effect catalog and the young magic system.
class spell_book_dialog final : public dialog
{
public:
	// spell_ids and spell_names are parallel (row i's display name -> its spell id/display_id).
	spell_book_dialog(std::vector<std::string> effect_ids, std::vector<std::string> spell_ids,
	                  std::vector<std::string> spell_names, spell_book_callbacks callbacks);

	void on_open(screen_context& ctx) override;
	void clear_hover() override;

	// Drop the armed row on both tabs. Called when the SCREEN disarms on its own - a cast consumes its
	// spell, so the book must stop showing it as armed or the highlight claims a state the screen no
	// longer holds. Fires no callback: the screen already knows, and re-entering through on_select_spell
	// would start a fresh wind-up.
	void clear_selection();

protected:
	[[nodiscard]] std::vector<std::string> tab_labels() const override;
	[[nodiscard]] int page_content_height(int page) const override;
	void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
	void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
	bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;

	// The fixed, non-scrolling footer band: Clear + (on the Effects tab) the blend-override buttons.
	[[nodiscard]] int page_footer_height(int page) const override;
	void render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx) override;
	bool handle_page_footer_event(const event& incoming, int page, const rect& footer, screen_context& ctx) override;
#ifdef DEF_CLAUDE_TESTING
	void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

private:
	static constexpr int effects_page = 0;
	static constexpr int magic_page = 1;

	// The five footer buttons, in draw/hit order. Clear disarms; the rest set the blend override.
	enum class footer_button
	{
		clear,
		blend_default, // use the effect's JSON default_blend
		blend_add,
		blend_alpha,
		blend_none
	};

	// The display strings for a page (effect ids on the Effects tab, spell names on the Magic tab).
	[[nodiscard]] const std::vector<std::string>& page_items(int page) const;
	void layout_footer_buttons(const rect& footer); // fills the button rects from the footer band
	[[nodiscard]] bool button_is_lit(footer_button which) const;

	std::vector<std::string> m_effect_ids;
	std::vector<std::string> m_spell_ids;   // parallel to m_spell_names; the arm key
	std::vector<std::string> m_spell_names; // shown on the Magic tab
	spell_book_callbacks m_callbacks;

	rect m_area{};   // the active page's scrolling list viewport (from layout_page)
	int m_top_y = 0; // active page's scrolled content top (rows are top_y + row*row_height)
	int m_hover_row = -1;
	int m_selected_row[2] = {-1, -1}; // the armed row per page (effects, magic), kept highlighted

	rect m_button_rects[5]{}; // indexed by footer_button
	int m_hover_button = -1;  // a footer_button value, or -1
	std::optional<effect_player::blend_mode> m_blend; // nullopt = use the effect's JSON default_blend
};

} // namespace hb::client
