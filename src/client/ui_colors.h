#pragma once

#include "renderer.h"

#include "shared/game/spell.h" // damage_element - the element a spell carries, server-owned vocabulary

#include <cstdint>

namespace hb::client::ui_colors
{

	// The audited UI palette: ORIGINAL colors are measured from the 1999 source (see citations
	// inline), REMAKE colors are this project's own design choices.

	// HB-0622: the two neutral blacks every palette builds on - solid, and fully clear (alpha 0 draws nothing)
	inline constexpr color opaque_black{0, 0, 0, 255};
	inline constexpr color transparent_black{0, 0, 0, 0};

	// HB-0620: one colour's rgb at another alpha, so the shades a family shares are spelled once
	[[nodiscard]] constexpr color at_alpha(const color& base, std::uint8_t alpha)
	{
		return color{base.r, base.g, base.b, alpha};
	}

	// ORIGINAL: the universal GDI text shadow (Game.cpp::PutString, cBGtype 1).
	inline constexpr color text_shadow{5, 5, 5, 255};
	// HB-0424: the critical-strike count on the stance button - white over text_shadow, the cast name's backdrop
	inline constexpr color critical_count_text{255, 255, 255, 255};
	// HB-0774: the same count while the wielded weapon's mastery is below 100 - faded, still readable
	inline constexpr color critical_count_text_dim{255, 255, 255, 110};
	inline constexpr color critical_count_shadow_dim{5, 5, 5, 110};

	// REMAKE: light body text for the stone panel (the original drew plain black, no shadow).
	inline constexpr color panel_body{244, 238, 222, 255};
	inline constexpr color panel_hint{210, 196, 170, 255};

	// REMAKE: the gold used for this project's panel titles and field labels.
	inline constexpr color gold_title{232, 196, 122, 255};
	inline constexpr color gold_label{206, 174, 116, 255};
	// REMAKE (HB-0295): the kit checkbox's one ink per state - the whole box is an icon glyph drawn in it.
	inline constexpr color checkbox_ink = gold_label;                      // the kit gold
	inline constexpr color checkbox_ink_hover{255, 222, 150, 255};         // brighter gold: the mouse is on it
	inline constexpr color checkbox_ink_disabled{124, 117, 105, 255};      // greyed: not applicable here

	// REMAKE: half-strength hover overlay on the stance button, user 2026-10-03 (the screen blend adds src * mod, so a
	// colour mod of 128/255 halves what the overlay adds; the alpha mod is ignored on that blend).
	inline constexpr color stance_hover_screen_tint{128, 128, 128, 255};

	// ORIGINAL: character-select slot text (Game.cpp::UpdateScreen_OnSelectCharacter).
	inline constexpr color charselect_text{51, 0, 51, 255};

	// REMAKE: the dropdown's flat dark field. The closed box keeps a little of the panel behind it; the open option
	// list is opaque, so busy content under the popup never bleeds through its text (HB-0215).
	inline constexpr color dropdown_field_fill{18, 16, 14, 215};
	// HB-0620: the kit's neutral name for that dark well (an icon button, a bubble, a dropdown)
	inline constexpr color field_well = dropdown_field_fill;
	inline constexpr color dropdown_popup_fill{18, 16, 14, 255};
	// REMAKE: the form fields' 1px border (dropdown, segmented control), brighter while hot, and the warm wash under
	// a hovered option or segment.
	inline constexpr color form_field_border{96, 82, 60, 255};
	inline constexpr color form_field_border_hot{150, 128, 92, 255};
	inline constexpr color form_option_hover{70, 60, 44, 220};
	// REMAKE: the segmented control's selected segment (HB-0396), a lit version of the hover wash.
	inline constexpr color segment_selected_fill{112, 90, 56, 235};

	// REMAKE: the big map panel's rim parchment, filled under the map where a narrow map leaves the open area bare.
	inline constexpr color bigmap_backing{137, 112, 77, 255};

	// REMAKE: live form feedback - green for satisfied/ready, red for mismatches and destructive warnings.
	inline constexpr color form_good{20, 90, 20, 255};
	inline constexpr color form_bad{120, 20, 20, 255};

	// REMAKE: the shared "kit" UI palette for every redesigned screen's buttons and titles; the dialog
	// feedback greens/reds are the dark-panel siblings of form_good/form_bad above.
	inline constexpr color button_label{245, 238, 222, 255};
	inline constexpr color button_label_shadow{18, 12, 8, 255};
	// REMAKE (HB-0104): a disabled kit button's greyed label (its frame is the sheet's disabled nine-slice).
	inline constexpr color button_label_disabled = checkbox_ink_disabled;
	inline constexpr color title_on_label{46, 38, 28, 255};
	inline constexpr color dialog_good{120, 205, 120, 255};
	inline constexpr color dialog_bad{226, 130, 130, 255};

	// REMAKE: the additive hover/drag tint shared by the inventory bag, paper-doll, and equip slots.
	inline constexpr color item_hover_highlight{255, 238, 190, 95};

	// REMAKE: an interactive world object under the cursor draws 25% brighter (user, 2026-10-03). A second ADDITIVE
	// pass of the same frame adds src * src_alpha * 64/255 (~0.25): white keeps the hue, and the sprite's own alpha
	// shapes the add, so the outline and soft edges stay exactly the art's.
	inline constexpr color object_hover_brighten{255, 255, 255, 64};

	// REMAKE (HB-0400): the tap marker's ring on the ground at a walk click, drawn additively (user, 2026-10-07: white).
	// Its alpha is the ring's fade, set per frame; the value here is only the hue.
	inline constexpr color tap_marker_ring{255, 255, 255, 255};

	// REMAKE: the red modulation a broken item's icon draws with (0 durability of a positive max).
	// See .claude/design/plans/completed/shop-dialog.md, phase 2a.
	inline constexpr color item_broken_tint{255, 96, 84, 255};

	// ORIGINAL (HB-0834): a bag item a window holds draws at half alpha. The 1999 bag drew a disabled item
	// (m_bIsItemDisabled) with PutTransSprite2, whose G_lTransRB2 / G_lTransG2 tables are (src + dst) / 2.
	inline constexpr std::uint8_t item_reserved_alpha = 128;

	// REMAKE (HB-0408): the HP bar while a poison or burn runs. Poison swaps in the green fill frame; a burn lays that
	// green frame ADDITIVELY over the red fill (the alpha scales the add) so red + green reads orange. The labels are
	// additive glows in a lighter shade of each state.
	inline constexpr color hp_burn_overlay{255, 255, 255, 180};
	inline constexpr color hp_label_poisoned{190, 255, 170, 255};
	inline constexpr color hp_label_burning{255, 214, 150, 255};

	// REMAKE: the one red for "a requirement the player fails" - a restriction violated, a broken item, a
	// stat too low, can't afford, zero durability. Shared by the item tooltip, the spell book and the shop.
	inline constexpr color requirement_unmet{224, 96, 84, 255};

	// an item-set bonus row: lit while the set is complete on the wearer, dim until then
	inline constexpr color set_bonus_active = dialog_good;
	inline constexpr color set_bonus_inactive = checkbox_ink_disabled;
	inline constexpr color recipe_row_unavailable = checkbox_ink_disabled; // a recipe that cannot be brewed now

	// REMAKE: the chat channels (.claude/design/plans/completed/chat_system.md). Faction is one red for both
	// sides (told apart by tag text), with a saturation lift for your own lines.
	inline constexpr color chat_faction{217, 122, 122, 255};     // #d97a7a - a faction line
	inline constexpr color chat_faction_own{229, 108, 108, 255}; // #e56c6c - a faction line you spoke
	inline constexpr color chat_say{236, 231, 219, 255};         // #ece7db - the say channel
	// The overhead spell-name cast announcement (.claude/design/plans/partial/spells.md 4.11), read out of the
	// original's chat type 41 draw color rather than picked (see decisions/ui-palette.md).
	inline constexpr color chat_cast{255, 80, 80, 255};          // #ff5050 - a cast announcement

	// ORIGINAL: a whisper line - the 1999 event-list type 20 draw colour (Game.cpp:19099, PutString2 150,150,170).
	inline constexpr color chat_whisper{150, 150, 170, 255};

	// REMAKE: the 50% black scrim the "connection lost" notice lays over the frozen world (user spec, 2026-09-29).
	inline constexpr color connection_lost_scrim{0, 0, 0, 128};

	// REMAKE: the dark wash the faction log's text rides on, a horizontal ramp fading out on the right edge.
	inline constexpr color chat_scrim{10, 9, 8, 168};

	// REMAKE: the faction log's own scrollbar - a plain scrubber with no track, invisible at rest and
	// fading in on hover (see decisions/ui-palette.md).
	inline constexpr color parchment_scrubber{244, 238, 222, 158}; // rgba(244,238,222,.62)
	inline constexpr color chat_scroll_scrubber = parchment_scrubber;

	// REMAKE: the emoji picker's own scrollbar - opaque panel, so its track stays always visible with a gold scrubber.
	inline constexpr color list_popup_scroll_track{244, 238, 222, 31};    // rgba(244,238,222,.12)
	inline constexpr color list_popup_scroll_scrubber{232, 196, 122, 204}; // rgba(232,196,122,.80)

	// REMAKE: the scroll_view edge scrim's ink - black fading to clear where a list has more to show (the scroll
	// view owns its height and maximum alpha; the alpha here is replaced per row).
	inline constexpr color scroll_edge_scrim = opaque_black;

	// HB-0620: the two warm shades every pressable plate uses (the pills, the icon button), each look at its own alpha
	inline constexpr color warm_shade_hover{34, 27, 19, 255};
	inline constexpr color dark_shade_pressed{12, 9, 6, 255};

	// REMAKE: the "return to current" pill under a scrolled log - a button, so it carries the kit's normal /
	// hover / pressed states, hand-drawn rather than kit art (see decisions/ui-palette.md).
	inline constexpr color chat_pill_fill{10, 8, 6, 107};       // rgba(10,8,6,.42)
	inline constexpr color chat_pill_border{244, 238, 222, 56}; // rgba(244,238,222,.22)
	inline constexpr color chat_pill_text{244, 238, 222, 184};  // rgba(244,238,222,.72)
	inline constexpr color chat_pill_fill_hover = at_alpha(warm_shade_hover, 219); // rgba(34,27,19,.86)
	inline constexpr color chat_pill_border_hover{244, 238, 222, 235};  // rgba(244,238,222,.92)
	inline constexpr color chat_pill_text_hover{244, 238, 222, 255};    // solid parchment
	// HELD goes gold, this project's "you have hold of it" color everywhere else.
	inline constexpr color chat_pill_fill_pressed = at_alpha(dark_shade_pressed, 240); // rgba(12,9,6,.94)
	inline constexpr color chat_pill_border_pressed = gold_title;

	// REMAKE: the prominent return pill (the chat dialog's "Recent Conversations"): fairly opaque, so the log behind
	// it does not compete with the label, a gold border and bright ink.
	inline constexpr std::uint8_t return_pill_fill_alpha = 214; // ~84%
	inline constexpr color return_pill_fill = at_alpha(dark_shade_pressed, return_pill_fill_alpha);
	inline constexpr std::uint8_t return_pill_fill_hover_alpha = 230;
	inline constexpr std::uint8_t return_pill_fill_pressed_alpha = 245;
	inline constexpr color return_pill_fill_hover = at_alpha(warm_shade_hover, return_pill_fill_hover_alpha);
	inline constexpr color return_pill_fill_pressed = at_alpha(dark_shade_pressed, return_pill_fill_pressed_alpha);
	inline constexpr color return_pill_border = gold_title;
	inline constexpr color return_pill_border_hover{246, 214, 148, 255};
	inline constexpr color return_pill_border_pressed = gold_title;
	inline constexpr color return_pill_ink = gold_title;
	inline constexpr color return_pill_ink_hover{255, 244, 214, 255};

	// REMAKE: the kit list popup's own panel fill/border (emoji picker, command palette, settings dropdown) - a
	// transient panel that must read over the world on its own, unlike the pill above which must never compete with
	// the log under it.
	inline constexpr color list_popup_fill{9, 7, 5, 230};    // rgba(9,7,5,.90)
	inline constexpr color list_popup_border{206, 174, 116, 102}; // rgba(206,174,116,.40)

	// REMAKE: the muted chip for a viewer who may not speak (a traveler on faction, a dead player on either).
	inline constexpr color secondary_ink{132, 124, 114, 255}; // HB-0620: the kit's stone grey for secondary text
	inline constexpr color chat_chip_blocked = secondary_ink;
	// The same stone for a server notice in the log - never a channel color, or a refusal would read as chat.
	inline constexpr color chat_notice = chat_chip_blocked;

	// The ink of one chat line, for the overlay log and the dialog log alike: a notice takes no channel colour (it
	// would read as something said), a faction line is red (lifted when you spoke it), a whisper is the 1999 grey either
	// way (its tag says which way it went), anything else is say.
	[[nodiscard]] inline constexpr color chat_line_ink(bool notice, bool own, bool faction, bool whisper = false)
	{
		if (notice)
		{
			return chat_notice;
		}
		if (whisper)
		{
			return chat_whisper;
		}
		if (faction)
		{
			return own ? chat_faction_own : chat_faction;
		}
		return chat_say;
	}

	// REMAKE: the list popup's highlighted row - warm and low-contrast so it never competes with the gold
	// the matched prefix is drawn in.
	inline constexpr color list_popup_selection{86, 70, 44, 190};
	// the grey completion after a typed command (Tab takes it): the say ink, faded so it reads as not yet typed
	inline constexpr color ghost_text{chat_say.r, chat_say.g, chat_say.b, 110};

	// REMAKE: the five spell elements (.claude/design/plans/partial/spells.md 4.27, renamed/completed by 4.73b),
	// shared by the spell book row and the floating damage number.
	inline constexpr color element_earth{143, 160, 90, 255};      // #8fa05a
	inline constexpr color element_lightning{169, 201, 220, 255}; // #a9c9dc
	inline constexpr color element_fire{224, 112, 58, 255};       // #e0703a
	inline constexpr color element_ice{79, 168, 232, 255};        // #4fa8e8
	// Magic is violet, chosen and contrast-measured 2026-09-10 against the rest of this palette
	// (see decisions/ui-palette.md).
	inline constexpr color element_magic{173, 115, 255, 255};     // #ad73ff

	// The color for one element. Keyed on the shared enum (shared/game/spell.h) since the element rides
	// the wire on spell_hit and the spell cache row.
	[[nodiscard]] constexpr color element_color(hb::shared::game::damage_element which)
	{
		switch (which)
		{
		case hb::shared::game::damage_element::magic:
			return element_magic;
		case hb::shared::game::damage_element::earth:
			return element_earth;
		case hb::shared::game::damage_element::lightning:
			return element_lightning;
		case hb::shared::game::damage_element::fire:
			return element_fire;
		case hb::shared::game::damage_element::ice:
			return element_ice;
		default:
			// An element this client does not know: fall back to the neutral panel ink, never a guess.
			return panel_hint;
		}
	}

	// REMAKE: the spell book's circle strip (.claude/design/plans/partial/spells.md 4.25) - plain text, not buttons,
	// so its states are font colors rather than the kit's three art frames.
	inline constexpr color circle_normal{150, 138, 116, 255};
	inline constexpr color circle_hover = panel_body;
	inline constexpr color circle_pressed = gold_title;
	inline constexpr color circle_current{255, 246, 220, 255};

	// REMAKE: a known spell whose INT has since been lost (spells.md 4.17): grey, its element hue kept faint.
	inline constexpr color spell_disabled{124, 117, 105, 255};
	// REMAKE: the shroud over a spell's name in the book while it cools down; it recedes top to bottom until the
	// name is back in its normal ink.
	inline constexpr color spell_cooldown_shroud{66, 60, 52, 255};
	// How far a disabled row's element color is pulled toward spell_disabled (0 = full hue, 1 = flat grey).
	// 0.55 was picked against Lightning, the palest element (see decisions/ui-palette.md).
	inline constexpr double spell_disabled_element_mix = 0.55;

	// REMAKE: the status row's countdown pie (content_box's fill_pie_sweep) - a darkening veil over time
	// already spent, so the icon underneath stays readable for its whole life.
	inline constexpr color status_pie_veil{8, 6, 4, 168};

	// ORIGINAL: a creature's script subtitle line set without a colour (HB-0395) - the gold 1999 drew ability text in
	// under an NPC's name (Game.cpp DrawNpcName, :29161).
	inline constexpr color subtitle_default_gold{240, 240, 70, 255};

	// REMAKE (HB-0459): the UI kit's layout pieces (ui_layout.h).
	// A section heading in PALE parchment ink over gold rows, two hues so it reads, underlined by a dim warm rule.
	inline constexpr color section_heading = panel_body;
	inline constexpr color section_rule{86, 74, 58, 200};
	// A selectable row's wash: faint under the hovered row, lit under the selected one.
	inline constexpr color row_hover{255, 255, 255, 38};
	inline constexpr color row_selected{120, 180, 255, 74};
	// A bordered pane (two_pane): a dark well and a warm 1px border.
	inline constexpr color pane_fill{28, 26, 23, 235};
	inline constexpr color pane_border{96, 88, 74, 255};

	// REMAKE (HB-0459): the mastery progress bar - a near-black rounded track with a dim rim, a Forest-jade fill shaded
	// top to bottom under a faint highlight, and a pale line for the progress toward the next point. Other bars supply
	// their own progress_bar_palette (ui_layout.h) and keep the track.
	inline constexpr color mastery_bar_track{11, 12, 12, 255};          // #0b0c0c
	inline constexpr color mastery_bar_rim{64, 60, 52, 255};            // dim warm 1px rim
	inline constexpr color mastery_bar_fill_top{79, 154, 61, 255};      // #4f9a3d
	inline constexpr color mastery_bar_fill_bottom{36, 86, 27, 255};    // #24561b
	inline constexpr color mastery_bar_highlight{255, 255, 255, 46};    // the fill's faint top line
	inline constexpr color mastery_bar_sub_progress{226, 236, 206, 200}; // the pale next-point line
	inline constexpr color mastery_bar_readout = panel_body;           // the "NN%" beside the bar

	// REMAKE: the slider's sky look (slider_look::sky, ui_controls.h) - a field well with a warm daylight band, a
	// horizon rule, a dotted path, a sun that warms from horizon orange to noon gold, and a cool moon.
	inline constexpr std::uint8_t sky_day_wash_alpha = 58; // reads at a glance, stays under the bodies
	inline constexpr color sky_day_wash = at_alpha(gold_title, sky_day_wash_alpha);
	inline constexpr color sky_horizon = form_field_border;
	inline constexpr std::uint8_t sky_path_alpha = 150;
	inline constexpr color sky_path = at_alpha(panel_body, sky_path_alpha);
	inline constexpr color sky_sun_low{232, 124, 58, 255};   // the sun at the horizon
	inline constexpr color sky_sun_high{255, 226, 140, 255}; // the sun at noon
	inline constexpr color sky_sun_halo{255, 206, 110, 72};
	inline constexpr color sky_moon{214, 222, 238, 255};
	// below the horizon: the field well's colour, opaque, so bodies sink
	inline constexpr color sky_ground = at_alpha(dropdown_field_fill, opaque_black.a);
	inline constexpr color sky_moon_shade = sky_ground; // cuts the crescent
	inline constexpr color sky_body_ring_hot = checkbox_ink_hover;

	// REMAKE (HB-0560): the chat dialog's kit widgets (ui_badges.h, ui_icon_button.h, ui_message_input.h,
	// ui_conversation.h, ui_resize_grip.h).
	// The unread count badge: a red disc with a pale number.
	inline constexpr color unread_badge_fill{190, 38, 34, 255};
	inline constexpr color unread_badge_ink{255, 244, 240, 255};
	// The presence dot: a filled green disc online, a hollow stone ring offline.
	inline constexpr color presence_online{96, 200, 96, 255};
	inline constexpr color presence_offline = checkbox_ink_disabled;
	// A toggle chip: lit it takes its channel colour (a faint wash under the outline), off it goes stone.
	inline constexpr std::uint8_t toggle_chip_wash_alpha = 46;
	inline constexpr color toggle_chip_off = secondary_ink;
	// An icon-only square button: the form field's dark well, gold glyph, brighter on hover, grey disabled.
	inline constexpr color icon_button_ink = gold_label;
	inline constexpr color icon_button_ink_hover = checkbox_ink_hover;
	inline constexpr color icon_button_ink_disabled = checkbox_ink_disabled;
	inline constexpr color icon_button_fill = field_well;
	inline constexpr color icon_button_fill_pressed = at_alpha(warm_shade_hover, 235);
	// A text field's placeholder.
	inline constexpr color input_placeholder = secondary_ink;
	// HB-0772: an item stack's count (draw_stack_count: the bag, mail attachments), the kit gold
	inline constexpr color stack_count = gold_label;
	// HB-0772: an empty list's notice (draw_empty_notice), the placeholder's stone grey
	inline constexpr color empty_notice = secondary_ink;
	// HB-0772: a placeholder row's dashed rim and its muted line (draw_placeholder_frame), the greyed ink
	inline constexpr color placeholder_rim = checkbox_ink_disabled;
	// HB-0772: a sentence choice row's explanation of the current choice (sentence_choice_row), the secondary stone
	inline constexpr color choice_explanation = secondary_ink;
	// A conversation bubble: the dark field, a stone rim for the other side and a gold one for your own, the sender's
	// name in the panel ink (gold for you) and its time dim.
	inline constexpr color bubble_fill = field_well;
	inline constexpr color bubble_border_other = form_field_border;
	inline constexpr color bubble_border_own = gold_label;
	inline constexpr color bubble_name_other = panel_body;
	inline constexpr color bubble_name_own = gold_title;
	inline constexpr color bubble_time = secondary_ink;
	inline constexpr color bubble_text = panel_body;
	// The resize grip's notches: the chat scrollbar's stone tone, gold while held.
	inline constexpr color resize_grip_ink = parchment_scrubber;
	inline constexpr color resize_grip_held = gold_label;

	// HB-0622: a soft black drop shadow - the status feed's lines and the HUD map name.
	inline constexpr color drop_shadow_soft{0, 0, 0, 200};

	// REMAKE (HB-0480): the status feed's ink per status_kind, over a shared shadow
	inline constexpr color status_feed_info = panel_body;              // something the player did or that happened
	inline constexpr color status_feed_loot = gold_title;              // an item or gold gained
	inline constexpr color status_feed_warning{255, 210, 140, 255};    // a refused action (the retired notice line's amber)
	inline constexpr color status_feed_alert{232, 84, 72, 255};        // red: the player is in danger
	inline constexpr color status_feed_progress = dialog_good;         // a level, a point, a step forward
	inline constexpr color status_feed_world = element_lightning;      // a line from the world, not about the player
	inline constexpr color status_feed_shadow = drop_shadow_soft;

	// REMAKE (HB-0605): the kit's text fields - the one-line text_box and the multi-line text_area share them. A faded
	// black well, gold border while focused, stone otherwise.
	inline constexpr color text_field_fill{0, 0, 0, 170};
	inline constexpr color text_field_border_active{208, 168, 92, 255};
	inline constexpr color text_field_border{110, 104, 96, 255};
	inline constexpr color text_field_ink{230, 230, 230, 255};
	inline constexpr color text_field_selection{84, 112, 168, 170};
	inline constexpr color text_field_caret{230, 196, 120, 255};
	// The one tooltip look (tooltip_style, spells.md 4.28, HB-0618): its backing, border and the rule between the stats
	// and the description; the name, stat, use-effect and description inks (a restriction the player VIOLATES draws
	// requirement_unmet instead); the item tooltip's layout B (HB-0493): the header band, its accent, a piece or step
	// not reached yet and the faint italic closing line; and the hover hint's text. A value woven into description
	// prose is lifted out of the grey by the "value" named colour in data/text_colors.json (spells.md 4.29, HB-0481).
	inline constexpr color tooltip_fill{18, 16, 15, 230};
	inline constexpr color tooltip_border{150, 138, 116, 245};
	inline constexpr color tooltip_divider{96, 90, 78, 255};
	inline constexpr color tooltip_name{245, 245, 245, 255};
	inline constexpr color tooltip_stat{200, 200, 205, 255};
	inline constexpr color tooltip_effect{150, 210, 150, 255};
	inline constexpr color tooltip_desc{162, 162, 165, 255};
	inline constexpr color tooltip_band{35, 31, 24, 240};
	inline constexpr color tooltip_accent{201, 164, 106, 255};
	inline constexpr color tooltip_dim{110, 106, 98, 255};
	inline constexpr color tooltip_faint{125, 119, 104, 255};
	inline constexpr color tooltip_hint_text{206, 202, 196, 255};

	// HB-0840: an AFFIXED item's NAME (HB-0849; dyed or type-coloured alone keeps its ink) is a pale version of its tint (user, 2026-11-03: "Saturation shift to white"):
	// the hue kept, the saturation cut and the brightness raised toward full by this share (ui_math.h
	// pale_toward_white), so it reads on any plate
	inline constexpr float item_name_pale_factor = 0.55f;

	// The Debug performance panel (HB-0691, perf_panel), all from the tooltip look: the heading gold, label, value and
	// unit inks, the green / amber / red a value reads against the frame budget, the faint alternate row band, the
	// heading rule.
	inline constexpr std::uint8_t perf_band_alpha = 70;
	inline constexpr std::uint8_t perf_rule_alpha = 170;
	inline constexpr color perf_heading = tooltip_accent;
	inline constexpr color perf_label = tooltip_stat;
	inline constexpr color perf_value = tooltip_name;
	inline constexpr color perf_unit = tooltip_dim;
	inline constexpr color perf_good = dialog_good;
	inline constexpr color perf_warn = hp_label_burning; // the amber
	inline constexpr color perf_bad = requirement_unmet;
	inline constexpr color perf_band = at_alpha(tooltip_divider, perf_band_alpha);
	inline constexpr color perf_rule = at_alpha(tooltip_divider, perf_rule_alpha);
	inline constexpr color perf_shadow = button_label_shadow;

	// The settings dropdown's closed field: its down caret, and the muted parchment of a disabled field's text
	inline constexpr color dropdown_caret{182, 160, 120, 255};
	inline constexpr color field_text_disabled{108, 99, 84, 255};
	// the chat input's gold hairline alpha while the send cooldown runs
	inline constexpr std::uint8_t chat_input_cooling_alpha = 90;
	// The Alt-revealed ground-item labels (HB-0497): the name ink, its dark translucent plate, the plate under the cursor
	inline constexpr color ground_label_ink{232, 226, 208, 255};
	inline constexpr color ground_label_plate{8, 8, 10, 175};
	inline constexpr color ground_label_plate_hover{44, 42, 38, 200};

	// The kit item well (draw_item_slot, HB-0618): its fill and rim, the accent rim of a slot that stands out (the
	// character sheet's hands), gold while hot (a dragged item would land in it), and a locked slot's flat fill.
	inline constexpr color item_slot_fill{24, 22, 20, 235};
	inline constexpr color item_slot_border{116, 106, 88, 255};
	inline constexpr color item_slot_border_accent{150, 120, 84, 255};
	inline constexpr color item_slot_border_hot = gold_title;
	inline constexpr color item_slot_locked_fill = pane_fill;
	// a ROUND hot well (item_slot_shape::round): a see-through warm disc, its glow and a soft gold rim (the mockup's
	// glowing star points: the art shows through)
	inline constexpr color item_slot_round_hot_fill{255, 226, 170, 56};
	inline constexpr color item_slot_round_hot_glow{255, 220, 150, 150};
	inline constexpr color item_slot_round_hot_rim{246, 214, 150, 170};
	// the veil over a drop target while a dragged item is over it (draw_drop_cue: the shop's Sell list, the inbox)
	inline constexpr color drop_veil{6, 6, 8, 165};
	// the minimap mail envelope's breathing glow (HB-0793)
	inline constexpr color mail_flash_glow{255, 232, 168, 255};

	// the character-select card glow (hovered hint, selected pulse), HB-0689
	inline constexpr color select_card_glow{255, 232, 168, 255};

	// HB-0560: the rule above a window's footer band (draw_footer_rule: shop, character sheet, spell book, settings)
	inline constexpr color footer_rule{90, 78, 60, 180};
	// a faint see-through pane (draw_pane_box): the character sheet's equipment and stats boxes
	inline constexpr color pane_fill_faint{18, 17, 15, 90};
	// HB-0896: the stage cells (ui_stage_cells.h): a bought cell, a locked one, the next-to-buy rim and the Burst's glow
	inline constexpr color stage_cell_owned_fill{88, 76, 56, 255};
	inline constexpr color stage_cell_owned_rim{150, 128, 92, 255};
	inline constexpr color stage_cell_locked_fill{18, 16, 14, 215};
	inline constexpr color stage_cell_locked_rim{70, 62, 50, 255};
	inline constexpr color stage_cell_next_rim = gold_title;
	inline constexpr color stage_cell_glow{255, 226, 150, 255};
	// HB-0896: the veil over a list row a window holds (a warehouse row whose amount prompt is open): faded, no input
	inline constexpr color held_row_veil{18, 16, 14, 150};
	// a card on a list (the shop's goods, repair and buy-back cards): its fill, rim and the rim under the pointer
	inline constexpr color card_fill{38, 35, 30, 215};
	inline constexpr color card_border{92, 82, 66, 255};
	inline constexpr color card_border_hover{210, 180, 120, 255};
	// the shop's text inks: a card's name, its subtitle, a section heading, a hint line, the search placeholder,
	// the count readout box (ui_count_stepper.h), the "Sell Item" drop banner and a durability read-out that is not broken
	inline constexpr color shop_name{238, 228, 205, 255};
	inline constexpr color shop_subtitle{152, 144, 128, 255};
	inline constexpr color shop_heading{206, 190, 150, 255};
	inline constexpr color shop_hint{150, 142, 124, 255};
	inline constexpr color shop_search_hint{120, 114, 100, 255};
	inline constexpr color count_readout_fill{22, 20, 18, 235};
	inline constexpr color count_readout_border{110, 100, 84, 255};
	inline constexpr color count_readout_text{232, 224, 206, 255};
	inline constexpr color shop_durability_ok{176, 198, 150, 255};
	// the shop confirm popup's item name
	inline constexpr color shop_confirm_name{224, 214, 190, 255};
	// the character sheet: the banner's three lines, the stat columns, the Level-Up glow (additive;
	// its alpha rides the pulse; the HUD's Character button shares it) and the shadow under its status text
	inline constexpr color sheet_banner_name{238, 224, 188, 255};
	inline constexpr color sheet_banner_subtitle{176, 166, 146, 255};
	inline constexpr color sheet_banner_location{158, 168, 150, 255};
	inline constexpr color sheet_stat_label{188, 180, 160, 255};
	inline constexpr color sheet_stat_value{238, 234, 224, 255};
	inline constexpr color sheet_status_shadow{16, 16, 18, 255};
	inline constexpr color level_up_glow{255, 232, 168, 255};
	// the HUD bar's level number (a warm near-white under ADD blend) and its map name (parchment over the wood)
	inline constexpr color hud_level_number{235, 225, 200, 255};
	inline constexpr color hud_map_name{224, 214, 188, 255};
	// the NPC dialogue bar's portrait well and its bronze frame
	inline constexpr color npc_portrait_well{34, 24, 14, 255};
	inline constexpr color npc_portrait_frame{125, 92, 52, 255};

	// HB-0622: the screens' and HUD's own inks, lifted out of their headers.
	// The black behind every front-end screen and the full-window fade (its alpha the fade's progress).
	inline constexpr color screen_backdrop = opaque_black;
	inline constexpr color fade_black = screen_backdrop;
	inline constexpr color minimap_frame_fill = screen_backdrop;
	// The dim behind a modal (dialog, overlay, character-select popup), and the lighter one behind a full-screen window.
	inline constexpr color modal_veil{0, 0, 0, 140};
	inline constexpr color world_block_veil{0, 0, 0, 120};
	inline constexpr color hud_map_name_shadow = drop_shadow_soft;
	// The front-end's warm near-black text shadow (the loading line).
	inline constexpr color front_end_text_shadow{12, 10, 8, 255};
	// The loading screen's phase line.
	inline constexpr color loading_text{236, 226, 206, 255};
	// Character select: the bold white name on a card, and the smaller grey level and map lines.
	inline constexpr color charselect_name{255, 255, 255, 255};
	inline constexpr color charselect_subtext{176, 168, 152, 255};
	// The main menu's drifting backdrop fog, and the backdrop flames' white-yellow glow (main menu torches, login lantern).
	inline constexpr color menu_fog_tint{162, 162, 170, 255};
	inline constexpr color backdrop_flame_tint{255, 240, 180, 255};
	// The in-game connecting / failed status screens: a plain dusk fill, its title and labels.
	inline constexpr color status_screen_fill{40, 44, 54, 255};
	inline constexpr color status_screen_title{236, 232, 220, 255};
	inline constexpr color status_screen_label{214, 214, 222, 255};
	inline constexpr color status_screen_label_shadow{10, 10, 14, 255};
	// Creature nameplates: a near-opaque shadow that reads over any ground, and the faction line by relationship as
	// the original's DrawObjectName - foe red, friend green, the original neutral blue (50,50,255) brightened toward
	// azure, and the "(Unknown)" line's own grey (Game.cpp:29127). The name line is white, red on a criminal.
	inline constexpr color nameplate_shadow{0, 0, 0, 240};
	inline constexpr color nameplate_enemy{255, 0, 0, 255};
	inline constexpr color nameplate_friendly{30, 200, 30, 255};
	inline constexpr color nameplate_neutral{96, 156, 255, 255};
	inline constexpr color nameplate_unknown{150, 150, 150, 255};
	inline constexpr color nameplate_name{255, 255, 255, 255};
	inline constexpr color nameplate_criminal{255, 0, 0, 255};
	// The FPS counter and the dev perf lines beneath it share one green ink.
	inline constexpr color fps_readout_ink{120, 255, 140, 255};
	inline constexpr color fps_readout_shadow{6, 12, 6, 255};
	// Floating numbers: the original's damage yellow (RGB(85,85,8) at x2 brightness in RGB565 -> 165,170,16), the
	// green "+N" of an HP gain, and their black shadow (its alpha half the number's, set per draw).
	inline constexpr color damage_number{165, 170, 16, 255};
	inline constexpr color heal_number{86, 222, 96, 255};
	// The other pools' gains float in the left column (mana blue, stamina yellow), experience in the right (pink).
	inline constexpr color mana_number{96, 150, 255, 255};
	inline constexpr color stamina_number{240, 210, 70, 255};
	inline constexpr color experience_number{255, 130, 200, 255};
	inline constexpr color floating_number_shadow = opaque_black;
	// The HP/MP and exp value text: a cool near-white glow under ADD blend.
	inline constexpr color hud_bar_number{205, 220, 235, 255};
	// The minimap's player marker.
	inline constexpr color minimap_player_marker{255, 80, 80, 255};
	// An item whose display id the catalog cannot resolve draws a small magenta square, loud on purpose.
	inline constexpr color missing_icon_magenta{255, 0, 255, 255};
	// The Settings screen: a dim cool veil so its panels read over the busy backdrop, and the dim strip behind the
	// preview track bars (its nav is the kit row list, its sample fields the kit field box: HB-0772).
	inline constexpr color settings_scrim{6, 8, 12, 150};
	inline constexpr color settings_preview_strip{14, 16, 22, 210};
	// Text drawn without a shadow (alpha 0 draws none).
	inline constexpr color no_shadow = transparent_black;
	// The "client <release>" stamp's ink, before its opacity.
	inline constexpr color version_stamp_ink{140, 150, 165, 255};

	// Blend `from` toward `to` by `amount` (0 = from, 1 = to), keeping `from`'s alpha.
	[[nodiscard]] constexpr color mix_color(const color& from, const color& to, double amount)
	{
		const auto lerp = [amount](std::uint8_t a, std::uint8_t b)
		{
			return static_cast<std::uint8_t>(static_cast<double>(a) +
			                                 (static_cast<double>(b) - static_cast<double>(a)) * amount);
		};
		return color{lerp(from.r, to.r), lerp(from.g, to.g), lerp(from.b, to.b), from.a};
	}

} // namespace hb::client::ui_colors
