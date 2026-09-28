#pragma once

#include <cstdint>
#include <string_view>

namespace hb::client
{
	class asset_archives;
}

// What plays a sound, as opposed to what a sound IS. sound_catalog owns the registry (id -> file +
// playback); this owns the BINDINGS that name a sound for a game event, so gameplay code never
// hardcodes a sound id.
//
// The split matters: adding a creature's sounds, or re-pointing the swing of a weapon class, is a
// data edit here and touches no registry entry and no code. Everything is loaded once at boot (the
// whole set is a few tens of KB) and answered from memory.
//
// Every lookup returns an EMPTY view on a miss, and sound_manager::play() no-ops on an unknown id,
// so an unbound event is silent rather than a crash - which is what lets seams land before their
// bindings do.
namespace hb::client::sound_bindings
{

	// The four creature actions the 1999 sound set is laid out around (blocks of four per creature).
	enum class creature_sound : std::uint8_t
	{
		move,
		attack,
		damage,
		dying,
	};

	// Player voice lines that differ by sex. attack/hit are NOT here - they are chosen by weapon, below.
	enum class character_sound : std::uint8_t
	{
		damage,
		dying,
		critical,
		cheer,
		consume,
		cast,
		walk,
		run,
	};

	// The 1999 swing classes. Derived from the equipped weapon's appearance number in the original
	// (1-2 / 3-19 / 20-39 / 40-59); resolved here from the item's sub_type when the server delivers one,
	// else from its model pak name. `none` is unarmed - it has no swing, only the hand-attack impact.
	enum class weapon_class : std::uint8_t
	{
		none,
		light,
		heavy,
		axe,
		bow,
	};

	// Loads every binding manifest out of sounds.hba (data/monster_sounds.json, character_sounds.json,
	// event_sounds.json, spell_sounds.json). Non-fatal in the same way the catalog is: a missing or
	// broken manifest logs and leaves that binding table empty, and the game runs silent for it.
	// Reloading replaces the whole set.
	[[nodiscard]] bool load(const asset_archives& archives);

	// The sound for a creature doing something, by its world.db internal_name. Empty when the creature
	// has no binding for that action - which is normal: 27 of our creatures were silent in 1999 too.
	[[nodiscard]] std::string_view creature(std::string_view internal_name, creature_sound action);

	// The player voice for an action. sex is the appearance sex (0 = male, 1 = female).
	[[nodiscard]] std::string_view character(character_sound action, int sex);

	// The swing played on the ATTACKER, and the impact played on the TARGET. Both are chosen from the
	// ATTACKER's weapon - that is the original's rule, and it is why the impact takes a class rather
	// than reading the victim's own gear.
	[[nodiscard]] std::string_view weapon_swing(weapon_class weapon);
	[[nodiscard]] std::string_view weapon_hit(weapon_class weapon);

	// Resolve a weapon class from what the client actually knows. The model pak name is the interim
	// key: a REMOTE player's worn entry carries display_id + slot but no sub_type, so the model is the
	// only weapon identity available for anyone but yourself. Once item_sub_type grows its weapon
	// values and they reach the client, sub_type becomes the primary and this falls back to it.
	[[nodiscard]] weapon_class weapon_class_for_model(std::string_view model);

	// A named one-shot: interface feedback ("button_click", "item_obtained") or a world event
	// ("item_drop", "daybreak"). One namespace, since the caller always knows which it wants.
	[[nodiscard]] std::string_view event(std::string_view event_name);

	// A SPELL's own sounds, from its row in data/spell_sounds.json (keyed on the display id). Empty = that
	// one is silent. Every one is positional; a launch is heard FROM THE CASTER, volume and pan alike
	// (spells.md 4.82), never from the target the way 1999 attenuated it.
	//   launch       - ONCE per cast, at the caster, as the cast resolves (the first beat of a resolve).
	//   shot_launch  - once per SHOT, at the caster, as that shot leaves: each shot of an authored volley and
	//                  each beat of a resolve. For the spells 1999 voiced shot by shot. A row binding the
	//                  same sound as its launch too would sound the first shot twice, and the loader warns.
	//   burst_launch - once per shot of the CLIMAX (spell_player::cast_end_burst), at the caster, as that
	//                  shot leaves. Separate from shot_launch because a climax is not the storm before it:
	//                  Blizzard's eight comets are its climax, and its per-tile beats are not comets.
	//   impact       - once per shot, on the first impact layer that waits for its cause, as that begins.
	//   field_loop   - a persistent ground field's crackle: ONE looping voice per field, from the first of
	//                  its cells this client sees until the last one goes, centred on the cells still alight.
	// The 1999 arrangement most spells need is just launch + impact: a bolt raised one sound as it flew and
	// another when it burst.
	[[nodiscard]] std::string_view spell_launch(std::string_view spell_id);
	[[nodiscard]] std::string_view spell_shot_launch(std::string_view spell_id);
	[[nodiscard]] std::string_view spell_burst_launch(std::string_view spell_id);
	[[nodiscard]] std::string_view spell_impact(std::string_view spell_id);
	[[nodiscard]] std::string_view spell_field_loop(std::string_view spell_id);

	// A voice attached to an EFFECT, so a multi-layer projectile or impact can sound per layer. Keyed on
	// the effect id and not a layer position: the effect IS the layer's identity, whereas an index
	// silently re-points when layers are reordered, and the `random` / `order` layer modes choose a
	// different layer per cast so no stable index exists to bind to. Empty = this effect has no voice,
	// which is the default for every effect.
	[[nodiscard]] std::string_view effect_voice(std::string_view effect_id);

	// The music track for a map, matched on the .map INTERNAL NAME by prefix, first match winning -
	// the original's rule (memcmp against m_cCurLocation). Falls back to the track flagged `fallback`
	// when nothing matches, so every map has a theme.
	[[nodiscard]] std::string_view music_for_map(std::string_view map_internal_name);

	// How much of the manifest actually loaded, so a file that failed to parse is a NUMBER somewhere
	// rather than only silence. The boot log line reports the same two counts, but off the loaded table
	// directly (load() has it in hand) - these are the read-back for anything that asks later, and today
	// nothing does. They stay because the alternative to a cheap accessor is a caller reaching into the
	// table, which is the thing this namespace exists to prevent.
	[[nodiscard]] std::size_t creature_count();
	[[nodiscard]] std::size_t event_count();

} // namespace hb::client::sound_bindings
