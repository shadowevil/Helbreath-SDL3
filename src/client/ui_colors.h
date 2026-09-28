#pragma once

#include "renderer.h"

#include "shared/game/spell.h" // damage_element - the element a spell carries, server-owned vocabulary

#include <cstdint>

namespace hb::client::ui_colors
{

	// The audited UI palette. Colors marked ORIGINAL are measured from the 1999 source
	// (citations inline); colors marked REMAKE are this project's design choices. This
	// header is the forerunner of the "game colors" cache table (.claude/design/decisions.md,
	// cache data system) - when that lands, these values move into gamedata.

	// ORIGINAL: the universal GDI text shadow - PutString cBGtype 1 draws RGB(5,5,5) at
	// (0,+1), (+1,+1), (+1,0) under the text color (Game.cpp::PutString)
	inline constexpr color text_shadow{5, 5, 5, 255};

	// REMAKE: light body text used on the stone panel for readability (the original drew
	// plain black with no shadow there - the legibility complaint this palette fixes);
	// the shadow under it is the ORIGINAL text_shadow value
	inline constexpr color panel_body{244, 238, 222, 255};
	inline constexpr color panel_hint{210, 196, 170, 255};

	// REMAKE: the gold used for this project's panel titles and field labels
	inline constexpr color gold_title{232, 196, 122, 255};
	inline constexpr color gold_label{206, 174, 116, 255};

	// ORIGINAL: character-select slot text - PutString RGB(51,0,51) for names, level
	// and experience on the slot plates (Game.cpp::UpdateScreen_OnSelectCharacter)
	inline constexpr color charselect_text{51, 0, 51, 255};

	// REMAKE: dark inks for form text on the original parchment/stone dialog art
	// (labels and values on character creation and the password form), echoing the
	// original's near-black RGB(5,5,5) label ink
	inline constexpr color parchment_ink{5, 5, 5, 255};
	inline constexpr color parchment_value_ink{25, 35, 25, 255};

	// REMAKE: live form feedback - green for satisfied/ready, red for mismatches
	// and destructive warnings
	inline constexpr color form_good{20, 90, 20, 255};
	inline constexpr color form_bad{120, 20, 20, 255};

	// REMAKE: the shared "kit" UI palette used by every redesigned screen's buttons and titles. The button
	// label rides on the kit button art with a near-black shadow; the title ink is dark for the light header
	// label plate. The dialog feedback greens/reds are tuned to read on the dark, semi-transparent panels
	// (the lighter siblings of form_good/form_bad, which were tuned for light parchment).
	inline constexpr color button_label{245, 238, 222, 255};
	inline constexpr color button_label_shadow{18, 12, 8, 255};
	inline constexpr color title_on_label{46, 38, 28, 255};
	inline constexpr color dialog_good{120, 205, 120, 255};
	inline constexpr color dialog_bad{226, 130, 130, 255};

	// REMAKE: the faint warm additive wash drawn over the item under the cursor (or the one being dragged) - the
	// inventory bag, the Character paper-doll, and its equip slots all use this one tint so they stay in step.
	inline constexpr color item_hover_highlight{255, 238, 190, 95};

	// REMAKE: the red modulation a BROKEN item's icon draws with (0 durability of a positive max), so an
	// unusable item reads at a glance wherever items render (.claude/design/plans/completed/shop-dialog.md, phase 2a).
	inline constexpr color item_broken_tint{255, 96, 84, 255};

	// REMAKE: the chat channels (.claude/design/plans/completed/chat_system.md). Text style D is the 1999 colouring kept
	// whole - ONE colour per channel plus the ORIGINAL text_shadow above, nothing reweighted - so these
	// are the only inks the two chat surfaces use.
	//
	// Faction is a SINGLE red for both sides: Aresden and Elvine are told apart by the tag TEXT, never by
	// colour, the same rule the building art follows. The "own" shade is a saturation lift at the same
	// hue (#d97a7a -> #e56c6c), so your own line is findable in a moving log without becoming a second
	// channel.
	inline constexpr color chat_faction{217, 122, 122, 255};     // #d97a7a - a faction line
	inline constexpr color chat_faction_own{229, 108, 108, 255}; // #e56c6c - a faction line you spoke
	inline constexpr color chat_say{236, 231, 219, 255};         // #ece7db - the say channel
	// The overhead SPELL NAME a cast puts over its caster's head (.claude/design/plans/spells.md 4.11). Read out
	// of the original rather than picked: a cast was filed as chat type 41, and its draw switch gave that
	// type RGB(255,80,80) where plain speech took a variable font colour (Client/Game.cpp DrawChatMsgBox).
	// A cast was meant to be visually distinct from speech, so it keeps its own entry here.
	inline constexpr color chat_cast{255, 80, 80, 255};          // #ff5050 - a cast announcement

	// REMAKE: the dark wash the faction log's text rides on - drawn as a horizontal ramp that fades to
	// nothing on the right edge, so the log never reads as a panel. Alpha is the ramp's LEFT end.
	inline constexpr color chat_scrim{10, 9, 8, 168};

	// REMAKE: the faction log's own scrollbar (4 / 2 / 1 logical), which is a plain scrubber and
	// deliberately NOT the baked kit rail: it is invisible at rest and fades in on hover, so it carries no
	// art at all. Alpha here is the FULLY faded-in value; the fade scales it.
	//
	// THE LOG'S BAR IS A SCRUBBER ON NOTHING - there is no track behind it (the mockup's .sbar carries no
	// background at all). A track made a dark stripe down the right edge of a window whose whole premise is
	// that it is transparent until you go looking for it, and it read as a panel border rather than as a
	// scrollbar. The PICKER's bar below is the deliberate opposite, for the opposite reason.
	inline constexpr color chat_scroll_scrubber{244, 238, 222, 158}; // rgba(244,238,222,.62)

	// REMAKE: the emoji picker's own scrollbar. Same 4 / 2 / 1 geometry as the log's and nothing else in
	// common: the panel is opaque and transient, so "there is more below" has to read the instant it opens -
	// a faint track that is always visible, carrying a GOLD scrubber.
	inline constexpr color chat_picker_scroll_track{244, 238, 222, 31};    // rgba(244,238,222,.12)
	inline constexpr color chat_picker_scroll_scrubber{232, 196, 122, 204}; // rgba(232,196,122,.80)

	// REMAKE: the "return to current" pill under a scrolled log. IT IS A BUTTON, so it carries the same
	// three states every kit button does (content_box.cpp, button_frame_hover_offset) - the pill is
	// hand-drawn rather than kit art, so these are its own normal / hover / pressed.
	//
	// QUIET AT REST is deliberate: the pill sits over the world with no panel behind it, and drawn in the
	// faction red over a denser fill it read as one more faction line under the log rather than as a
	// control. But quiet at rest and DEAD ON HOVER are different things, and the first shipped without the
	// second: at .22 the hairline was decoration, with no attenuation on hover and no cue that the thing
	// could be clicked at all. So the hover is a step, not a nudge - the border goes ~4x (56 -> 235) and
	// the fill ~2x (107 -> 219) together, and the label comes up off its muted .72 to solid parchment.
	// Nothing else in the block moves on hover, so this is the only thing the eye can be reading.
	inline constexpr color chat_pill_fill{10, 8, 6, 107};       // rgba(10,8,6,.42)
	inline constexpr color chat_pill_border{244, 238, 222, 56}; // rgba(244,238,222,.22)
	inline constexpr color chat_pill_text{244, 238, 222, 184};  // rgba(244,238,222,.72)
	inline constexpr color chat_pill_fill_hover{34, 27, 19, 219};       // rgba(34,27,19,.86)
	inline constexpr color chat_pill_border_hover{244, 238, 222, 235};  // rgba(244,238,222,.92)
	inline constexpr color chat_pill_text_hover{244, 238, 222, 255};    // solid parchment
	// ...and HELD goes GOLD, which is this project's "you have hold of it" colour everywhere else (the chat
	// resize grip, the picker's scrubber). A hue change plus the deepest plate, so pressed reads as a third
	// state rather than as a slightly different hover - the same job the kit's third art frame does.
	inline constexpr color chat_pill_fill_pressed{12, 9, 6, 240};    // rgba(12,9,6,.94)
	inline constexpr color chat_pill_border_pressed = gold_title;

	// REMAKE: the emoji picker's panel. Its own fill and border rather than the pill's, because the two are
	// opposite things: the pill is a control that must not compete with the log under it, the picker is a
	// transient panel that has to be readable over the world on its own.
	inline constexpr color chat_picker_fill{9, 7, 5, 230};    // rgba(9,7,5,.90)
	inline constexpr color chat_picker_border{206, 174, 116, 102}; // rgba(206,174,116,.40)

	// REMAKE: the muted chip a viewer who may NOT speak sees - a traveler on the faction channel, and a dead
	// player on either. Both are "you may not send this", so both read the same.
	inline constexpr color chat_chip_blocked{132, 124, 114, 255};
	// ...and the same stone for a server NOTICE in the log (a chat_rejected reason). A notice is not chat:
	// it carries no speaker and must never take a channel colour, or a refusal would read as something
	// somebody said.
	inline constexpr color chat_notice = chat_chip_blocked;

	// REMAKE: the emoji picker's highlighted row. Warm and low-contrast on the pill fill the panel shares -
	// it marks which row Tab/Enter would take without competing with the gold the matched prefix is drawn
	// in, which is the thing the eye is actually tracking while typing.
	inline constexpr color chat_picker_selection{86, 70, 44, 190};

	// REMAKE: THE FIVE SPELL ELEMENTS (.claude/design/plans/spells.md 4.27; renamed and completed by 4.73b). New here
	// rather than in the spell book's own file because there are TWO consumers, not one: the book row's
	// element line, and the floating damage number, which `spell_hit` already carries an element for. A
	// palette with two surfaces is a shared palette.
	//
	// Ice is deliberately more saturated than the mana figure beside it, so an ice spell's element and its
	// cost do not read as the same ink at a glance. Lightning is the palest of the five - it is the one to
	// check first against `spell_disabled` below, since a greyed row dims what is already faint. Lightning
	// and Ice keep the hexes Air and Water had: 4.73b renamed those elements and asked for no new colours.
	inline constexpr color element_earth{143, 160, 90, 255};      // #8fa05a
	inline constexpr color element_lightning{169, 201, 220, 255}; // #a9c9dc
	inline constexpr color element_fire{224, 112, 58, 255};       // #e0703a
	inline constexpr color element_ice{79, 168, 232, 255};        // #4fa8e8
	// MAGIC IS VIOLET, the one hue family nothing on either surface already owns: green is Earth and the
	// heal "+N", ochre the melee figure, gold the mana cost, orange Fire, the two blues Lightning and Ice,
	// beige panel_hint. Measured 2026-09-10 against this palette (WCAG contrast, CIELAB dE76):
	//   - readable wherever Fire is: 5.4:1 on the book panel's measured base (Fire 5.3), 3.0:1 on the armed
	//     row's blue wash (Fire 2.9), 6.0:1 on the tooltip fill (Fire 5.9). Its luminance sits with the
	//     damage inks, so over the world it reads like them rather than like the bright heal green;
	//   - dE 62 from its nearest ink (Ice) with normal vision, where the closest existing pairs are 21-30;
	//   - SATURATED ON PURPOSE. The paler lavender that looks like the obvious pick lands on Ice under
	//     red-green colour blindness (simulated deutan dE 4); this one keeps dE 18 (protan 28), clear of
	//     the pairs the palette already has there (Earth/gold 9-11, Fire/melee 13).
	// The element's NAME rides beside it in the book row and the tooltip, so colour is not the only marker.
	inline constexpr color element_magic{173, 115, 255, 255};     // #ad73ff

	// The colour for one element. Keyed on the SHARED enum (shared/game/spell.h), not a client copy of it:
	// the element is the server's vocabulary and rides the wire on spell_hit and the spell cache row, so a
	// second client-side enumeration would be one more thing to keep in step for nothing.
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
			// a code this client does not know (a newer server's sixth element): the neutral panel ink, never a
			// guess at one of the five. Not "no element" - 4.73b retired that, and every spell names one.
			return panel_hint;
		}
	}

	// REMAKE: the spell book (.claude/design/plans/spells.md 4.25). The circle strip is plain TEXT, not buttons, so
	// its four states are FONT COLOURS rather than the kit's three art frames - which is the whole reason
	// they live here: a text control's states have nowhere else to come from.
	//
	// The ramp is deliberate. `normal` is quiet enough that ten numerals across the foot of the panel read
	// as a scale rather than as ten controls; `hover` lifts to the panel's own body ink; `pressed` goes
	// gold, this project's "you have hold of it" colour everywhere else (the chat resize grip, the picker
	// scrubber); and `current` is the brightest thing in the strip, because which page you are ON has to
	// win against which numeral the mouse happens to be over.
	inline constexpr color circle_normal{150, 138, 116, 255};
	inline constexpr color circle_hover = panel_body;
	inline constexpr color circle_pressed = gold_title;
	inline constexpr color circle_current{255, 246, 220, 255};

	// REMAKE: a spell that is shown but cannot be cast - the INT that bought it has since been lost (4.17
	// keeps the spell, it never unlearns it), so the row STAYS and goes grey. Its element keeps its own
	// hue at this weight (see spell_disabled_element_mix) rather than going flat grey, or five elements
	// would become one unreadable colour the moment a player's INT dropped.
	inline constexpr color spell_disabled{124, 117, 105, 255};
	// How far a disabled row's element colour is pulled toward `spell_disabled`: 0 keeps the full hue, 1
	// is flat grey. 0.55 was picked against AIR (Lightning since 4.73b), still the palest of the five -
	// past that it stops being a colour at all, short of it the row does not read as disabled.
	inline constexpr double spell_disabled_element_mix = 0.55;

	// REMAKE: the status row's countdown pie (content_box's fill_pie_sweep). A DARKENING VEIL over the part
	// of the duration already spent, not a bright wedge over what is left: the icon has to stay readable for
	// the whole of its life, and dimming the spent part keeps the symbol's own colours in front where a
	// coloured overlay would fight them. Alpha is the whole design here - opaque enough that the boundary
	// reads as a hand at 18x24, sheer enough that the symbol under it is still identifiable at 0 seconds left.
	inline constexpr color status_pie_veil{8, 6, 4, 168};

	// Blend `from` toward `to` by `amount` (0 = from, 1 = to), keeping `from`'s alpha. The one place the
	// disabled-row dimming happens, so the element line and anything that later needs the same fade cannot
	// disagree about what "dimmed" means.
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
