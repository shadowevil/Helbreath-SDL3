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

// ORIGINAL: sprite-font headline on the stone message panel - PutString_SprFont
// ("Connection Lost!", 7,0,0): pure-black glyph art + (7,0,0) in 5-bit add units
// = (56,0,0) in 8-bit terms (Game.cpp::UpdateScreen_OnConnectionLost; Sprite.cpp::
// PutSpriteRGB add-tables; glyph art sampled pure black)
inline constexpr color sprfont_headline{56, 0, 0, 255};

// ORIGINAL: the sprite font's emboss under-pass at (+1, 0) - colors are the main
// pass shifted by (+11,+7,+6) 5-bit units = (+88,+56,+48): for the headline that is
// (144,56,48); for black sprite-font text it is (88,56,48) (Game.cpp::PutString_SprFont)
inline constexpr color sprfont_headline_emboss{144, 56, 48, 255};
inline constexpr color sprfont_black_emboss{88, 56, 48, 255};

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

} // namespace hb::client::ui_colors
