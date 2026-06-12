#pragma once

#include <cstddef>

// Slot indices into the new-generation sprite paks. Order mirrors the assetc recipes
// (projects/tools/assetc/recipes/) - if a recipe changes, this header changes with it.
// TODO: have assetc generate this header from the recipes so they can never drift.

namespace hb::client::ui_screens
{
enum index : std::size_t
{
	main_menu = 0,
	login = 1,
	loading = 2,
	splash = 3,
	account = 4,
	character_select = 5,
	quit = 6,
	character_create = 7,
};

// frames within ui_screens::quit
enum quit_frame : std::size_t
{
	quit_page = 0,
	quit_overlay = 1,
};
}

namespace hb::client::ui_widgets
{
enum index : std::size_t
{
	buttons = 0, // the button atlas: every button graphic lives here
	login_dialog = 1, // everything login-only: plate + connect/cancel hovers
	loading_bar = 2,
	overlay_panel = 3, // the original message/query panel (GameDialog s3 f2)
	cursor = 4,
	password_panel = 5, // the change-password dialog: panel, form text, accent
};

// frames within password_panel
enum password_panel_frame : std::size_t
{
	password_plate = 0,
	password_form_text = 1,
	password_accent = 2,
};

// frames within login_dialog
enum login_dialog_frame : std::size_t
{
	login_plate = 0,
	login_connect_hover = 1,
	login_cancel_hover = 2,
};

// frames within the buttons atlas
enum button_frame : std::size_t
{
	// main menu hover overlays (164x22)
	menu_login_hover = 0,
	menu_account_hover = 1,
	menu_exit_hover = 2,
	// standard 74x20 dialog buttons as (idle, hover) pairs
	create_idle = 3,
	create_hover = 4,
	clear_idle = 5,
	clear_hover = 6,
	cancel_idle = 7,
	cancel_hover = 8,
	// character-select pieces (original DialogText s1 f51-62, pivot-positioned at
	// the origin): five button idles, five button hovers, slot boxes (the original's
	// deco bar f50 is baked into the page art and was dropped)
	select_idle_first = 9,   // .. 13 (start, new char, delete, password, back)
	select_hover_first = 14, // .. 18 (same order)
	slot_box_normal = 19,
	slot_box_selected = 20,
	// query/password buttons as (idle, focused) pairs (DialogText s1 f2,3,18,19,20,21)
	no_idle = 21,
	no_hover = 22,
	yes_idle = 23,
	yes_hover = 24,
	change_idle = 25,
	change_hover = 26,
	// the creation screen's class presets (DialogText s1 f63-68)
	master_idle = 27,
	master_hover = 28,
	magician_idle = 29,
	magician_hover = 30,
	warrior_idle = 31,
	warrior_hover = 32,
};
}
