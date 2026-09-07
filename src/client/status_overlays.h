#pragma once

#include "renderer.h" // color

#include <map>
#include <string>
#include <string_view>

namespace hb::client
{

class asset_archives;

//=============================================================================
// THE CLIENT'S PER-STATUS PRESENTATION RECORD - `data/statuses.json`, inside `effects.hba`
// (design/plans/spells.md 4.47 for the tint, 4.43 for the aura).
//
// It carries the two facts about how a status LOOKS that the server has no column for:
//
//   THE BODY OVERLAY - a status that afflicts an entity should be visible ON that entity, not only as a
//     ring at its feet: chilled turns it blue, poisoned green, and burning / electrocuted are to follow.
//     The mechanism is a flat colour laid over the entity's own footprint - `entity_renderer::
//     draw_silhouette` already stamps the body AND every worn piece in one call from a white
//     coverage-alpha bake, which is exactly a colour OVERLAY - so it is a second call into a cache the
//     depth stamp keeps warm.
//   THE AURA'S ANCHOR - whether the aura sheet the server names in `status_effects.display_id` hangs at
//     the entity's FEET or over its HEAD. The sheet is the server's; which end of the entity it belongs
//     at is presentation, and lives here. See `status_aura_anchor` below for why it cannot be derived.
//
// IT IS DELIBERATELY CLIENT-SIDE DATA, with no column, no wire field and no server change. The question
// was settled once already: migration 0065 declined the tint column that 4.43 had contemplated, on the
// grounds that a colour is presentation and the server has no use for one. `display_id` could not be
// reused either - it already names the AURA sheet, and a status may want both a ring and an overlay.
// The trade-off, stated so nobody is surprised by it: a reader of world.db's `status_effects` sees no
// hint that a status has an overlay at all, or where its aura hangs. This file is where that hint lives.
//
// THE KEY IS `status_effects.internal_name`, which the client already receives in
// `status_effect_cache_row` and already uses to build its localization keys - so an overlay is bound to
// a status by the same name the loc strings are, and nothing has to learn the schema to author one.
//=============================================================================

// WHICH END OF THE ENTITY a status's aura sheet hangs at.
//
// GROUND is the ward auras: the sheet's lowest ink is floored on to the near edge of the tile its owner
// stands on, and it draws UNDER the entity - a ring at the feet. OVERHEAD is poison: the sheet's lowest
// ink sits on the top of the entity's own silhouette and draws OVER it - a cloud on the head, which is
// where 1999 put it (`CheckActiveAura2`, `Client/Game.cpp:42148-42152`: `sY + 120 - the owner's height`,
// i.e. scaled by how tall the thing is).
//
// IT CANNOT BE DERIVED FROM THE ART, which is the whole reason it is authored rather than measured.
// `poison_cloud_small`'s ink runs -163..-136 in anchor space and `spin_slash`'s runs -167..-121 - the
// cloud's range sits entirely INSIDE the ring's, so no property of a sheet's own geometry separates the
// two. The difference is what the status MEANS.
enum class status_aura_anchor
{
	ground,  // the default: floored on to the tile the entity stands on, drawn under it
	overhead // pinned to the top of the entity's silhouette, drawn over it
};

// One status's authored presentation.
struct status_overlay
{
	// The colour laid over the entity, alpha included. The alpha is the whole of the "how strong" knob:
	// it is a straight blend over the sprite, so a low alpha keeps the art's internal detail and a high
	// one flattens it toward a cutout. ALPHA 0 IS "this status tints nothing" and is what an entry that
	// authors only an aura anchor keeps - the draw path already treats a zero alpha as no overlay, so a
	// tintless record needs no second flag to say so.
	color overlay{0, 0, 0, 0};
	// WHICH ONE WINS when an entity carries several overlaying statuses at once. They are NOT blended:
	// N flat colours over one another average out to mud and read as neither status, so exactly one
	// draws and it is the highest priority present. Ties resolve to whichever the server listed first,
	// which is stable within a tick and does not matter between two statuses an author gave equal
	// weight. Authored as a field rather than derived from file order so an insertion cannot silently
	// re-rank the whole catalogue.
	int priority = 0;
	// HOW LONG THE COLOUR TAKES TO BLOOM ON AND EBB OFF (user, 2026-09-06: "The status tints should fade
	// in and fade out. Currently it tints instantly and disappears instantly"). A status snapping to full
	// colour and vanishing again reads as a rendering fault rather than as an effect arriving.
	//
	// They are authored HERE, with the colour, rather than in code, because a fade is a property of the
	// LOOK: a frost creeping over armour and a shock snapping on want different attacks, and neither is a
	// fact about the status the server applies.
	//
	// Both are floors of one frame - a zero would divide the ramp rate by nothing - so "no fade" is not
	// expressible and does not need to be: the shortest authored value is already imperceptible.
	double fade_in_seconds = 0.0;
	double fade_out_seconds = 0.0;
	// WHERE THIS STATUS'S AURA HANGS - see status_aura_anchor. Ground by default, so every status that
	// was authored before this field existed keeps the ring-at-the-feet placement it already had.
	status_aura_anchor aura_anchor = status_aura_anchor::ground;
};

// The parsed `data/statuses.json` (inside `effects.hba`): internal_name -> the authored presentation.
class status_overlays
{
public:
	// Reads the manifest out of the mounted archives. A missing or malformed file is NOT fatal - every
	// status simply draws no overlay, exactly as before this existed - but it is logged, because a
	// catalogue that silently empties is a feature that looks unbuilt.
	bool load(asset_archives& archives);

	// The record authored for `internal_name`, or nullptr when that status has none (the common case).
	// Takes a string_view and looks up transparently, so the per-frame draw path allocates nothing.
	[[nodiscard]] const status_overlay* find(std::string_view internal_name) const;

	[[nodiscard]] std::size_t size() const
	{
		return m_overlays.size();
	}

private:
	// std::map with a transparent comparator, not unordered_map: the catalogue is a handful of entries,
	// and this is what lets a std::string_view key reach it without building a std::string per lookup.
	std::map<std::string, status_overlay, std::less<>> m_overlays;
};

} // namespace hb::client
