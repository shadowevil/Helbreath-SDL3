#pragma once

#include "shared/util/claude_testing.h"
#ifdef DEF_CLAUDE_TESTING

#include "character_sheet_dialog.h"
#include "dialog.h"
#include "inventory_panel.h" // panel_item
#include "screen.h"

#include "shared/game/appearance.h"

#include <string>
#include <vector>

namespace hb::client
{

// Developer host (--start-screen charsheet-test[:spec]) for the real character_sheet_dialog: opens it in a
// dialog_manager over a neutral backdrop with mock appearance + equipped gear, so the dialog's chrome
// (ornate header, content rect, bottom tab) and content can be verified headlessly without a live server.
//
// spec ("g<n>h<n>c<n>s<n>u<n>"): g sex (0 male / 1 female), h hair style, c hair color, s skin, u underwear.
class character_sheet_test_screen final : public screen
{
public:
	explicit character_sheet_test_screen(screen_context& context, std::string spec = {});

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;

private:
	dialog_manager m_dialogs;
	std::vector<panel_item> m_mock_items;
	hb::shared::game::appearance m_look{};
};

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
