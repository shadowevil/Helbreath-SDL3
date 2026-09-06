#pragma once

#include "renderer.h"

namespace hb::client::ui_colors
{

// The audited UI palette. Colors marked ORIGINAL are measured from the 1999 source
// (citations inline); colors marked REMAKE are this project's design choices. This
// header is the forerunner of the "game colors" cache table (design/decisions.md,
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
// unusable item reads at a glance wherever items render (design/plans/shop-dialog.md, phase 2a).
inline constexpr color item_broken_tint{255, 96, 84, 255};

// REMAKE: the chat channels (design/plans/completed/chat_system.md). Text style D is the 1999 colouring kept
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

} // namespace hb::client::ui_colors
