#pragma once

#include "shared/game/appearance.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hb::client
{
	class asset_archives;
}

// What PLAYS a sound for a game event (sound_catalog owns what a sound IS), so gameplay never hardcodes an
// id. Loaded once at boot; every miss is an EMPTY view, and play() no-ops on it, so an unbound event is silent.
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

	// The 1999 swing classes (1-2 / 3-19 / 20-39 / 40-59 by weapon appearance in the original). `none` is
	// unarmed - no swing, only the hand-attack impact.
	enum class weapon_class : std::uint8_t
	{
		none,
		light,
		heavy,
		axe,
		bow,
	};

	constexpr std::size_t creature_sound_count = 4;
	constexpr std::size_t character_sound_count = 8;
	constexpr std::size_t weapon_class_count = 5;
	constexpr std::size_t male_sex_index = 0;
	constexpr std::size_t female_sex_index = 1;

	// The manifest keys, in enum order.
	constexpr std::array<std::string_view, creature_sound_count> creature_keys{"move", "attack", "damage", "dying"};
	constexpr std::array<std::string_view, character_sound_count> character_keys{
		"damage", "dying", "critical", "cheer", "consume", "cast", "walk", "run"};
	constexpr auto weapon_class_names = std::to_array<std::pair<std::string_view, weapon_class>>({
		{"light", weapon_class::light},
		{"heavy", weapon_class::heavy},
		{"axe", weapon_class::axe},
		{"bow", weapon_class::bow},
	});

	// The binding manifests inside sounds.hba, and event_sounds.json's two groups.
	constexpr std::string_view monster_sounds_entry = "data/monster_sounds.json";
	constexpr std::string_view character_sounds_entry = "data/character_sounds.json";
	constexpr std::string_view event_sounds_entry = "data/event_sounds.json";
	constexpr std::string_view music_entry = "data/music.json";
	constexpr std::string_view spell_sounds_entry = "data/spell_sounds.json";
	constexpr std::string_view object_sounds_entry = "data/object_sounds.json"; // HB-0715: loops held at objects
	constexpr std::array<std::string_view, 2> event_groups{"interface", "world"};

	// One binding's sounds: a single id, or several of which one is picked at random on every play.
	using sound_variants = std::vector<std::string>;

	// one creature's four sounds, indexed by creature_sound
	using creature_row = std::array<sound_variants, creature_sound_count>;

	struct music_track
	{
		std::string id;
		std::vector<std::string> map_prefixes;
		bool fallback = false;
	};

	// one spell's sounds (see spell_launch below); any may be empty, and that one is silent
	struct spell_row
	{
		sound_variants launch;
		sound_variants shot_launch;
		sound_variants burst_launch;
		sound_variants impact;
		sound_variants field_loop;
	};

	// The process-wide binding tables the loader fills.
	struct binding_store
	{
		std::unordered_map<std::string, creature_row> creatures;
		// [action][sex]
		std::array<std::array<std::string, hb::shared::game::appearance_sex_count>, character_sound_count> character{};
		std::array<std::string, weapon_class_count> swing{};
		std::array<std::string, weapon_class_count> hit{};
		std::unordered_map<std::string, weapon_class> weapon_by_model;
		std::unordered_map<std::string, std::string> character_misc; // character_sounds.json "misc", by name
		std::unordered_map<std::string, std::vector<std::string>> events; // one sound, or several variants
		std::vector<music_track> music;
		std::unordered_map<std::string, spell_row> spells;         // by spell display id
		std::unordered_map<std::string, sound_variants> effect_sounds; // per-EFFECT voices, by effect id
		std::unordered_map<std::uint32_t, std::string> object_loops; // HB-0715: a held loop, by gameobject id
	};

	// Loads every binding manifest out of sounds.hba. Non-fatal like the catalog: a missing or broken
	// manifest logs and leaves that table empty. Reloading replaces the whole set.
	[[nodiscard]] bool load(const asset_archives& archives);

	// The sound for a creature doing something, by its hb_world internal_name. Empty when the creature
	// has no binding for that action - which is normal: 27 of our creatures were silent in 1999 too.
	[[nodiscard]] std::string_view creature(std::string_view internal_name, creature_sound action);

	// The player voice for an action. sex is the appearance sex (0 = male, 1 = female).
	[[nodiscard]] std::string_view character(character_sound action, int sex);

	// The swing on the ATTACKER and the impact on the TARGET, both chosen from the ATTACKER's weapon (the
	// original's rule, so the impact never reads the victim's gear).
	[[nodiscard]] std::string_view weapon_swing(weapon_class weapon);
	[[nodiscard]] std::string_view weapon_hit(weapon_class weapon);

	// The weapon class from the model pak name: a REMOTE player's worn entry carries no sub_type, so the model
	// is the only identity for anyone but yourself until weapon sub_types reach the client.
	[[nodiscard]] weapon_class weapon_class_for_model(std::string_view model);

	// A named one-shot from character_sounds.json "misc" ("arrow_flight", "action_failed"); empty when unbound.
	[[nodiscard]] std::string_view character_misc(std::string_view name);

	// A named one-shot: interface feedback ("button_click", "item_obtained") or a world event
	// ("item_drop", "daybreak"). One namespace, since the caller always knows which it wants.
	[[nodiscard]] std::string_view event(std::string_view event_name);

	// The same event for one bound to several variants (event_sounds.json "sound" as an array): a fresh random
	// pick on every call. A single-sound event returns that sound; an unbound one an empty view.
	[[nodiscard]] std::string_view event_random(std::string_view event_name);

	// A spell's own sounds (spell_sounds.json), heard FROM THE CASTER (spells.md 4.82): launch once per cast,
	// shot / burst launch per shot / climax shot, impact per shot, field_loop one voice per ground field.
	[[nodiscard]] std::string_view spell_launch(std::string_view spell_id);
	[[nodiscard]] std::string_view spell_shot_launch(std::string_view spell_id);
	[[nodiscard]] std::string_view spell_burst_launch(std::string_view spell_id);
	[[nodiscard]] std::string_view spell_impact(std::string_view spell_id);
	[[nodiscard]] std::string_view spell_field_loop(std::string_view spell_id);

	// A voice attached to an EFFECT, so each layer of a multi-layer spell can sound. Keyed on the effect id,
	// since a layer index re-points on reorder and random/order layer modes have none. Empty = no voice.
	[[nodiscard]] std::string_view effect_voice(std::string_view effect_id);

	// HB-0715: the loop held at every object of a gameobject type (object_sounds.json, a campfire's crackle). Empty =
	// a silent object.
	[[nodiscard]] std::string_view object_loop(std::uint32_t gameobject_id);

	// The music track for a map: the first track whose prefix matches the .map INTERNAL NAME (the original's
	// rule), else the track flagged `fallback`, so every map has a theme.
	[[nodiscard]] std::string_view music_for_map(std::string_view map_internal_name);

} // namespace hb::client::sound_bindings
