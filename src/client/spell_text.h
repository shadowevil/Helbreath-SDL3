#pragma once

#include "shared/game/spell.h" // damage_element - the element a spell names, the server's own vocabulary

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{
	class font;
}

namespace hb::client::spell_text
{

	// Client-authored TEXT for the spell book, the twin of item_text: an ELEMENT name and a "why you cannot
	// cast this" reason are client UI chrome (lang.json), while a spell's NAME and DESCRIPTION are
	// server-authored and resolve through the content cache (.claude/design/plans/spells.md 4.2). Nothing
	// here ever names a spell.

	// Why a spell the player OWNS cannot currently be cast, shown greyed with its reason rather than hidden
	// (4.17 - losing the INT that bought it disables but never unlearns it).
	enum class spell_lock : std::uint8_t
	{
		none = 0,          // castable
		insufficient_int,  // the INT requirement is no longer met
		// A separate value from insufficient_int, not a shared "a stat is too low", so the row can say WHICH
		// point to put back. Ranked below insufficient_int where both are violated (see in_game_screen's book build).
		insufficient_spirit,
	};

	// The element's display name ("Fire"). Every spell names one of the five - 0 is Magic, not "no element"
	// (.claude/design/plans/spells.md 4.73b) - so the row and the tooltip always carry it. Only a code this client
	// does not know returns "", which they then omit rather than printing a placeholder.
	[[nodiscard]] std::string element_name(hb::shared::game::damage_element which);

	// The one-line reason a locked row carries ("Insufficient intelligence"); "" for spell_lock::none.
	[[nodiscard]] std::string lock_reason(spell_lock lock);

	// The tooltip's three LISTED stat rows (4.29 - mana, element and required INT are listed; effect values
	// are woven into the description instead). Each is "Label: value" from lang.json with its named token
	// injected. An absent value returns "", which the tooltip omits.
	[[nodiscard]] std::string mana_line(int mana);
	[[nodiscard]] std::string element_line(hb::shared::game::damage_element which);
	[[nodiscard]] std::string required_int_line(int required_int);
	// The SPI requirement row, the twin of required_int_line. "" when the spell has no SPI gate, which is
	// every spell but the resurrection line today - so the row simply does not appear on the others rather
	// than printing a zero.
	[[nodiscard]] std::string required_spirit_line(int required_spirit);

	// A duration in MILLISECONDS (which is what the spell cache and every spell message carry) rendered as
	// the text a tooltip shows: "2 seconds". Whole seconds where they divide, one decimal otherwise, and the
	// singular and plural are separate lang.json entries rather than an appended letter. "" for 0.
	[[nodiscard]] std::string duration_text(int milliseconds);

	// --- the description, and the values woven through it ------------------------------------------------
	// The description is server-authored prose carrying NAMED placeholders ({damage_min}, {status_duration},
	// {mana}) - named and never positional, because a translator reordering the sentence has to move each
	// value independently. A value the client does not hold cannot resolve, and its placeholder is left
	// VERBATIM on purpose: an un-delivered value reads as raw, exactly like an un-localized name, instead of
	// silently becoming an empty gap in a sentence.

	// One run of woven description text. `emphasis` marks a run that came from a VALUE rather than from the
	// sentence, so the tooltip can lift the numbers out of the body grey.
	struct description_span
	{
		std::string text;
		bool emphasis = false;
	};

	using description_value = std::pair<std::string, std::string>; // {name, text} - e.g. {"mana", "12"}

	// Substitutes every {name} the value list covers, returning the sentence as alternating prose/value
	// runs. An empty template returns no spans.
	[[nodiscard]] std::vector<description_span> weave(std::string_view text,
	                                                  std::span<const description_value> values);

	// Greedy word wrap over woven spans: the same line-breaking a plain wrap does, but carrying each word's
	// run membership through, so a value split across the wrap keeps its emphasis on both halves. `measure`
	// reports a string's width in the same units as `wrap_width` (the caller's own font at its own scale) -
	// passed in rather than taking a font, so this stays free of the draw.
	[[nodiscard]] std::vector<std::vector<description_span>> wrap_spans(
		std::span<const description_span> spans, int wrap_width,
		const std::function<int(std::string_view)>& measure);

	// Adapts a font into the measure callback wrap_spans wants. Both of its callers (the spell book row
	// tooltip, the status icon bar's buff tooltip) built the same lambda independently; this is the one
	// copy. `f` must outlive the returned callback.
	[[nodiscard]] std::function<int(std::string_view)> measure_with(font& f);

} // namespace hb::client::spell_text
