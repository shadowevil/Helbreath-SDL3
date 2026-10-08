#include "server/scripts/script_settings.h"

#ifdef DEF_CLAUDE_TESTING

#include "server/scripts/behavior_scripts.h"
#include "server/scripts/entity_modifiers.h"
#include "server/scripts/entity/attack_modules/creature_spells.h"
#include "server/scripts/entity_scripts.h"
#include "server/scripts/probe_scripts.h"
#include "server/scripts/script_entry.h"
#include "server/scripts/script_host.h"
#include "server/scripts/script_registry.h"
#include "server/scripts/script_setting_fields.h"
#include "server/scripts/script_state.h"
#include "server/scripts/script_strings.h"
#include "server/scripts/script_text.h"

#include "server/creature_service.h"
#include "server/item_service.h"
#include "server/map_service.h"
#include "server/npc.h"

#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

// The script files' self-test (HB-0395, wave 2): the settings, strings, text and state layers on files in a
// scratch folder, with the framework's probe scripts. Declared in script_settings.h; registered in app.cpp.

namespace hb::server::scripts
{

	namespace
	{

		namespace net = hb::shared::net;
		using hb::shared::util::write_test_file;

		constexpr std::string_view scratch_folder = "script_files_self_test";
		constexpr std::string_view default_locale = "enUS";
		constexpr int partial_creature_id = 7;
		constexpr int live_weight = 30;
		constexpr std::uint32_t fixed_guid = 0x20000101;
		constexpr std::uint32_t random_guid = 0x20000202;
		constexpr std::uint64_t saved_calls = 3;
		constexpr double debounce_short_of_due = 0.5;
		constexpr double debounce_past_due = 1.5;
		constexpr double periodic_interval_seconds = 60.0;
		constexpr std::uint8_t enraged_red = 230;
		constexpr std::uint8_t enraged_green = 40;
		constexpr std::uint8_t enraged_blue = 40;

		// Every log line written while a check runs (any thread may write one: the state writer does).
		struct log_capture
		{
			std::mutex mutex;
			std::vector<std::string> lines;

			static void on_line(void* context, hb::log::level entry_level, std::string_view message)
			{
				auto* capture = static_cast<log_capture*>(context);
				const std::scoped_lock lock(capture->mutex);
				capture->lines.push_back(std::format("{}: {}", static_cast<int>(entry_level), message));
			}
			[[nodiscard]] std::size_t count(std::string_view text)
			{
				const std::scoped_lock lock(mutex);
				return static_cast<std::size_t>(std::count_if(lines.begin(), lines.end(), [text](const std::string& line)
				                                              { return line.find(text) != std::string::npos; }));
			}
			void clear()
			{
				const std::scoped_lock lock(mutex);
				lines.clear();
			}
		};

		[[nodiscard]] std::string read_text(const std::filesystem::path& file)
		{
			std::ifstream in(file, std::ios::binary);
			return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
		}

		// A save is acted on at the second poll that sees the same stamp.
		[[nodiscard]] script_settings_files::poll_result settle(script_settings_files& files)
		{
			const script_settings_files::poll_result first = files.poll();
			if (first.applied != 0)
			{
				return first;
			}
			return files.poll();
		}

		[[nodiscard]] std::unique_ptr<script_entry> tunable_entry()
		{
			return bind_script<probe_tunable_modifier>(entity_modifier_id::probe_tunable);
		}

		[[nodiscard]] creature_template template_with_id(int id)
		{
			creature_template made;
			made.id = id;
			return made;
		}

		// THE SETTINGS FILES: written when missing, partial, bad at boot, bad and good while running.
		void check_settings(hb::shared::util::self_test_checks& check, const std::filesystem::path& folder,
		                    log_capture& captured)
		{
			{
				script_strings strings;
				script_settings_files files(strings);
				std::unique_ptr<script_entry> entry = tunable_entry();
				std::vector<script_entry*> entries = {entry.get()};
				files.open(folder / "missing", entries);
				const std::filesystem::path file = script_settings_files::file_of(folder / "missing", *entry);
				const std::string written = read_text(file);
				const auto& modifier = static_cast<const entity_modifier_entry&>(*entry);
				check(written.starts_with("// entity_modifier_probe_tunable") &&
				          nlohmann::ordered_json::parse(written, nullptr, true, true) == entry->default_settings() &&
				          modifier.weight() == probe_tunable_settings::default_weight && entry->enabled(),
				      "script settings: a missing file is written from the code defaults with a header naming the script, "
				      "and reads back as them");
			}
			{
				script_strings strings;
				script_settings_files files(strings);
				std::unique_ptr<script_entry> entry = tunable_entry();
				std::vector<script_entry*> entries = {entry.get()};
				std::filesystem::create_directories(folder / "partial");
				write_test_file(script_settings_files::file_of(folder / "partial", *entry),
				                "// only one key\n{ \"creature_id\": 7 }\n");
				files.open(folder / "partial", entries);
				const auto& modifier = static_cast<const entity_modifier_entry&>(*entry);
				check(modifier.weight() == probe_tunable_settings::default_weight &&
				          modifier.applies_to(template_with_id(partial_creature_id)) &&
				          !modifier.applies_to(template_with_id(0)),
				      "script settings: a partial file overrides only its own keys, the rest keep the code defaults");
			}
			{
				script_strings strings;
				script_settings_files files(strings);
				std::unique_ptr<script_entry> entry = tunable_entry();
				std::vector<script_entry*> entries = {entry.get()};
				const std::filesystem::path bad_folder = folder / "bad_at_boot";
				std::filesystem::create_directories(bad_folder);
				const std::filesystem::path file = script_settings_files::file_of(bad_folder, *entry);
				std::filesystem::path bad = file;
				bad += script_settings_files::bad_extension;
				write_test_file(bad, "an earlier .bad");
				constexpr std::string_view broken = "{ \"weight\": ";
				write_test_file(file, broken);
				captured.clear();
				files.open(bad_folder, entries);
				const auto& modifier = static_cast<const entity_modifier_entry&>(*entry);
				check(read_text(bad) == broken &&
				          nlohmann::ordered_json::parse(read_text(file), nullptr, true, true) ==
				              entry->default_settings() &&
				          modifier.weight() == probe_tunable_settings::default_weight && entry->enabled() &&
				          captured.count("set aside as entity_modifier_probe_tunable.json.bad") == 1,
				      "script settings: a bad file at boot becomes the one .bad (overwritten), with one warning, the code "
				      "defaults and a fresh default file");

				write_test_file(file, "{ \"weight\": \"heavy\" }\n");
				captured.clear();
				const script_settings_files::poll_result refused = settle(files);
				const bool disabled_once = !entry->enabled() && refused.applied == 0 &&
				                           captured.count("script entity_modifier_probe_tunable DISABLED") == 1 &&
				                           modifier.weight() == probe_tunable_settings::default_weight &&
				                           std::filesystem::exists(file);
				write_test_file(file, "{ \"weight\": 30 }\n");
				const script_settings_files::poll_result applied = settle(files);
				check(disabled_once && entry->enabled() && applied.applied == 1 && applied.creature_filters_moved &&
				          modifier.weight() == live_weight,
				      "script settings: a bad save while running disables the script with one line and leaves the file; "
				      "the next good save applies and re-enables it, and asks for a relink");
			}
		}

		// THE FIELD TABLE (HB-0403): a struct's defaults, its bounds and its check, read and written by the framework.
		void check_setting_fields(hb::shared::util::self_test_checks& check)
		{
			using guard_settings = guard_combat_settings;
			using enforcer_settings = faction_enforcer_settings;
			constexpr int read_reach_tiles = 3;
			constexpr int from_past_reach_tiles = 5; // past the guard's default critical reach
			constexpr int no_such_faction = enforcer_settings::highest_faction + 1;
			constexpr int aimed_past_tiles = 2;
			constexpr std::size_t guard_keys = std::tuple_size_v<decltype(guard_settings::fields)>;

			guard_settings partial{};
			std::string fault;
			const bool partial_read =
				read_setting_fields(nlohmann::json{{"critical_reach_tiles", read_reach_tiles}}, partial, fault);
			const nlohmann::ordered_json written = write_setting_fields(guard_settings{});
			check(partial_read && partial.critical_reach_tiles == read_reach_tiles &&
			          !partial.critical_adds_bonus_damage && partial.spells.size() == 1 &&
			          partial.spells.front().spell_id == creature_spells::lightning.id && written.size() == guard_keys &&
			          written.at("critical_adds_bonus_damage") == false &&
			          written.at("spells").front().at("chance_percent") == default_cast_chance_percent,
			      "setting fields: a missing key keeps its struct default, and a write emits every field");

			std::unique_ptr<script_entry> guard = bind_script<entity_guard_aresden>(entity_script_id::guard_aresden);
			fault.clear();
			const bool out_of_bounds = !guard->read_settings(
				{{"critical_reach_tiles", physical_attack_settings::max_reach_tiles + 1}}, fault);
			check(out_of_bounds && fault == std::format("'critical_reach_tiles' must be a whole number from {} to {}",
			                                            physical_attack_settings::no_swing,
			                                            physical_attack_settings::max_reach_tiles),
			      std::format("setting fields: a key out of bounds faults the file naming its bounds ({})", fault));
			fault.clear();
			const bool wrong_type = !guard->read_settings({{"critical_adds_bonus_damage", "yes"}}, fault);
			check(wrong_type && fault == "'critical_adds_bonus_damage' must be true or false",
			      std::format("setting fields: a flag that is no boolean faults the file ({})", fault));

			fault.clear();
			const bool crossed = !guard->read_settings({{"critical_from_tiles", from_past_reach_tiles}}, fault);
			check(crossed && fault == "'critical_from_tiles' must not be greater than 'critical_reach_tiles'" &&
			          guard->read_settings({{"critical_from_tiles", from_past_reach_tiles},
			                                {"critical_reach_tiles", from_past_reach_tiles}},
			                               fault),
			      std::format("setting fields: the physical module's check faults a band that starts past its end ({}), "
			                  "and passes one that does not",
			                  fault));

			// THE SPELL LIST: an entry reads key by key, an unknown key or an out-of-bounds one faults the file.
			fault.clear();
			const bool unknown_key = !guard->read_settings(
				{{"spells", nlohmann::json::array({{{"spell_id", creature_spells::lightning.id}, {"power", 1}}})}}, fault);
			const std::string unknown_fault = fault;
			fault.clear();
			const bool zero_chance = !guard->read_settings(
				{{"spells", nlohmann::json::array({{{"spell_id", creature_spells::lightning.id}, {"chance_percent", 0}}})}},
				fault);
			const std::string chance_fault = fault;
			fault.clear();
			const bool aimed = guard->read_settings(
				{{"spells", nlohmann::json::array({{{"spell_id", creature_spells::blizzard.id},
			                                        {"to_tiles", 6},
			                                        {"chance_percent", 25},
			                                        {"aim_behind_tiles", aimed_past_tiles},
			                                        {"aim_behind_random", true}}})}},
				fault);
			check(unknown_key && unknown_fault == "'spells' entry has an unknown key 'power'" && zero_chance &&
			          chance_fault.starts_with("'spells' entry key 'chance_percent' must be a whole number from") && aimed,
			      std::format("setting fields: the spell list faults an unknown key or a chance out of bounds, and reads "
			                  "an aimed spell ({} / {})",
			                  unknown_fault, chance_fault));
			guard->reset_settings();

			std::unique_ptr<script_entry> enforcer =
				bind_script<behavior_faction_enforcer>(behavior_script_id::faction_enforcer);
			const nlohmann::ordered_json enforcer_defaults = enforcer->default_settings();
			fault.clear();
			const bool element_out = !enforcer->read_settings(
				{{"ignores_players_factions", {enforcer_settings::neutral_faction, no_such_faction}}}, fault);
			const std::string element_fault = fault;
			fault.clear();
			const bool not_a_list =
				!enforcer->read_settings({{"ignores_players_factions", enforcer_settings::neutral_faction}}, fault);
			const std::string list_fault = std::format("'ignores_players_factions' holds whole numbers from {} to {}",
			                                           enforcer_settings::lowest_faction,
			                                           enforcer_settings::highest_faction);
			check(element_out && element_fault == list_fault && not_a_list && fault == element_fault &&
			          enforcer_defaults.at("ignores_players_factions") ==
			              nlohmann::ordered_json::array({enforcer_settings::neutral_faction}),
			      std::format("setting fields: a list element out of bounds, or no list, faults the file ({})",
			                  element_fault));
		}

		// UNKNOWN KEYS AND KEY ORDER (HB-0404): a key the script does not read warns once per read, naming the script,
		// and the file still applies; a default file lists its keys in the settings table's order.
		void check_unknown_keys(hb::shared::util::self_test_checks& check, const std::filesystem::path& folder,
		                        log_capture& captured)
		{
			constexpr std::string_view boot_warning =
				"script entity_modifier_probe_tunable: unknown settings key(s) stray_one, stray_two - ignored";
			constexpr std::string_view live_warning =
				"script entity_modifier_probe_tunable: unknown settings key(s) stray_three - ignored";
			constexpr std::string_view any_unknown = "unknown settings key(s)";
			constexpr int reread_weight = live_weight + 1;
			script_strings strings;
			script_settings_files files(strings);
			std::unique_ptr<script_entry> entry = tunable_entry();
			std::vector<script_entry*> entries = {entry.get()};
			const std::filesystem::path stray_folder = folder / "unknown_keys";
			std::filesystem::create_directories(stray_folder);
			const std::filesystem::path file = script_settings_files::file_of(stray_folder, *entry);
			write_test_file(file, std::format("{{ \"stray_two\": true, \"weight\": {}, \"localization\": {{}}, "
			                                  "\"stray_one\": 1 }}\n",
			                                  live_weight));
			captured.clear();
			files.open(stray_folder, entries);
			const auto& modifier = static_cast<const entity_modifier_entry&>(*entry);
			check(modifier.weight() == live_weight && entry->enabled() && captured.count(boot_warning) == 1 &&
			          captured.count(any_unknown) == 1,
			      "script settings: unknown keys at boot warn once, naming the script and the keys; the file applies");

			write_test_file(file, std::format("{{ \"weight\": {}, \"stray_three\": 0 }}\n", reread_weight));
			captured.clear();
			const script_settings_files::poll_result reread = settle(files);
			check(reread.applied == 1 && modifier.weight() == reread_weight && entry->enabled() &&
			          captured.count(live_warning) == 1 && captured.count(any_unknown) == 1,
			      "script settings: an unknown key on a live re-read warns once and the file still applies");

			const nlohmann::json document = {
				{"weight", 1}, {"creature_id", 1}, {"localization", nlohmann::json::object()}};
			probe_journal journal;
			probe_config config;
			config.journal = &journal;
			probe_creature_entry<entity_script> custom(1, "custom_entry", config);
			check(script_settings_files::unknown_keys(document, *entry).empty() &&
			          script_settings_files::unknown_keys(nlohmann::json{{"stray", 0}}, *entry) ==
			              std::vector<std::string>{"stray"} &&
			          script_settings_files::unknown_keys(nlohmann::json{{"stray", 0}}, custom).empty(),
			      "script settings: the table's keys and localization are known, another is not, and a custom entry "
			      "knows every key");

			// The probe's table lists weight before creature_id: the written file keeps that order, not alphabetical.
			const std::string written = script_settings_files::default_file_text(*entry);
			const std::size_t weight_at = written.find("\"weight\"");
			const std::size_t creature_at = written.find("\"creature_id\"");
			check(weight_at != std::string::npos && creature_at != std::string::npos && weight_at < creature_at,
			      "script settings: a default file lists its keys in the settings table's order");
		}

		// THE STRINGS TABLE: ids stable through a reload that adds and edits text, raw interning and its cap.
		void check_strings(hb::shared::util::self_test_checks& check, const std::filesystem::path& folder,
		                   log_capture& captured)
		{
			script_strings strings;
			script_settings_files files(strings);
			std::unique_ptr<script_entry> entry = tunable_entry();
			std::vector<script_entry*> entries = {entry.get()};
			const std::filesystem::path text_folder = folder / "strings";
			std::filesystem::create_directories(text_folder);
			const std::filesystem::path file = script_settings_files::file_of(text_folder, *entry);
			write_test_file(file, "{ \"localization\": { \"enUS\": { \"a\": \"Alpha\", \"b\": \"Beta\" } } }\n");
			files.open(text_folder, entries);
			const std::string& stem = entry->file_stem();
			const std::string locale(default_locale);
			const std::optional<std::uint16_t> first_a = strings.key_id(stem, "a");
			const std::optional<std::uint16_t> first_b = strings.key_id(stem, "b");
			strings.mark_published();
			write_test_file(file,
			                "{ \"localization\": { \"enUS\": { \"c\": \"Gamma\", \"b\": \"Beta\", \"a\": \"Alpha two\" } } }\n");
			static_cast<void>(settle(files));
			const std::optional<std::uint16_t> then_c = strings.key_id(stem, "c");
			const std::vector<net::script_string_row> rows = net::parse_script_strings_blob(strings.blob(locale));
			check(first_a.has_value() && first_b.has_value() && strings.key_id(stem, "a") == first_a &&
			          strings.key_id(stem, "b") == first_b && then_c.has_value() && *then_c > *first_b &&
			          strings.dirty() && strings.text_of(*first_a, locale) == "Alpha two" &&
			          strings.text_of(*then_c, "deDE") == "c" && rows.size() == 3 && rows[0].id == 1 &&
			          rows[2].text == "Gamma",
			      "script strings: a reload that adds and edits text keeps every id, gives the new key a new one, marks "
			      "the table for a push, and a locale without the text shows the key");

			const std::optional<std::uint16_t> raw = strings.resolve(stem, "Something raw");
			const std::optional<std::uint16_t> again = strings.resolve(stem, "Something raw");
			const std::optional<std::uint16_t> elsewhere = strings.resolve("entity_other", "Something raw");
			check(raw.has_value() && raw == again && raw == elsewhere && strings.resolve(stem, "a") == first_a &&
			          strings.text_of(*raw, locale) == "Something raw",
			      "script strings: raw text is interned once and shared; a key of the script's block resolves to its id");

			captured.clear();
			bool within_cap = true;
			for (std::size_t index = 0; index + 1 < script_strings::raw_cap_per_script; ++index)
			{
				within_cap = within_cap && strings.resolve(stem, std::format("dynamic {}", index)).has_value();
			}
			const std::optional<std::uint16_t> past_cap = strings.resolve(stem, "one too many");
			const std::optional<std::uint16_t> past_cap_again = strings.resolve(stem, "two too many");
			check(within_cap && !past_cap.has_value() && !past_cap_again.has_value() &&
			          strings.resolve(stem, "b") == first_b && captured.count("raw text strings") == 1,
			      "script strings: a script's raw strings stop at the cap with one warning, keys still resolve");
		}

		// THE TEXT SINK: slots stack by kind, an unpushed id waits, clears and removal; the wire carries them.
		void check_text(hb::shared::util::self_test_checks& check)
		{
			probe_journal journal;
			probe_config config;
			config.journal = &journal;
			probe_creature_entry<entity_script> entity_entry(1, "text_entity", config);
			probe_modifier_entry modifier_entry(1, "text_modifier", config);
			probe_creature_entry<behavior_script> behavior_entry(1, "text_behavior", config);
			probe_world_entry world_entry(1, "text_world", config);
			script_strings strings;
			script_text_layer text(strings);
			constexpr subtitle_colour red = {.r = enraged_red, .g = enraged_green, .b = enraged_blue};
			text.set_subtitle(fixed_guid, behavior_entry, "Hunter", std::nullopt);
			text.set_subtitle(fixed_guid, entity_entry, "Enraged", red);
			text.set_subtitle(fixed_guid, modifier_entry, "Explosive", std::nullopt);
			text.set_subtitle(fixed_guid, world_entry, "Nowhere", std::nullopt);
			const script_text_layer::subtitle_lines before_push = text.appear_lines(fixed_guid);
			strings.mark_published();
			const script_text_layer::subtitle_lines lines = text.appear_lines(fixed_guid);
			const std::vector<script_text_layer::line_change> changes = text.take_line_changes();
			const auto id_of = [&strings](std::string_view raw) { return strings.resolve("any", raw).value_or(0); };
			check(before_push[0].subtitle_id == 0 && before_push[2].subtitle_id == 0 &&
			          lines[0].subtitle_id == id_of("Enraged") && lines[0].has_colour == 1 && lines[0].r == enraged_red &&
			          lines[1].subtitle_id == id_of("Explosive") && lines[1].has_colour == 0 &&
			          lines[2].subtitle_id == id_of("Hunter") && changes.size() == 3,
			      "script text: one line per script kind, stacked entity, modifier, behavior; a line waits for its id's "
			      "push before an appear carries it; a world script has no creature line");

			text.clear_subtitle(fixed_guid, entity_entry);
			const std::vector<script_text_layer::line_change> cleared = text.take_line_changes();
			text.set_subtitle(fixed_guid, modifier_entry, "Explosive", std::nullopt);
			const bool same_line_is_quiet = text.take_line_changes().empty();
			text.set_subtitle(fixed_guid, entity_entry, "Enraged", red);
			text.creature_removed(fixed_guid);
			check(cleared.size() == 1 && cleared[0].slot == net::subtitle_slot::entity &&
			          same_line_is_quiet && !text.has_pending() &&
			          text.line_of(fixed_guid, net::subtitle_slot::entity_modifier).subtitle_id == 0 &&
			          text.appear_lines(fixed_guid)[1].subtitle_id == 0,
			      "script text: a clear queues one change, setting the same line again none, and a removed creature "
			      "takes its lines and queued changes with it");

			text.notify(fixed_guid, entity_entry, "Welcome");
			text.announce(entity_entry, "Started");
			const std::vector<script_text_layer::notice> notices = text.take_notices();
			check(notices.size() == 2 && notices[0].player_id == fixed_guid &&
			          notices[0].audience == net::script_text_audience::notify &&
			          notices[1].audience == net::script_text_audience::announce && notices[1].string_id == id_of("Started"),
			      "script text: a notice is addressed to one player and an announcement to everyone, by string id");

			// The wire: the appended appear lines, the change notice and the text message round-trip.
			net::entity_appeared appeared;
			appeared.kind = net::entity_kind::creature;
			appeared.object_id = fixed_guid;
			appeared.subtitles = lines;
			const std::optional<net::entity_appeared> appeared_back =
				net::entity_appeared::deserialize(appeared.serialize());
			net::entity_subtitle_changed changed;
			changed.object_id = fixed_guid;
			changed.slot = static_cast<std::uint8_t>(net::subtitle_slot::entity);
			changed.line = lines[0];
			const net::message changed_packed = changed.serialize();
			const std::optional<net::entity_subtitle_changed> changed_back =
				net::entity_subtitle_changed::deserialize(changed_packed);
			const net::message text_packed = net::script_text{.string_id = notices[0].string_id, .audience = 1}.serialize();
			const std::optional<net::script_text> text_back = net::script_text::deserialize(text_packed);
			constexpr std::size_t id_bytes = 2;
			constexpr std::size_t changed_payload = 11; // u32 object_id, u8 slot, the 6-byte line
			constexpr std::size_t text_payload = 3;
			check(appeared_back.has_value() && appeared_back->subtitles == lines && changed_back.has_value() &&
			          changed_back->line == lines[0] && changed_packed.payload.size() == id_bytes + changed_payload &&
			          text_back.has_value() && text_back->string_id == notices[0].string_id && text_back->audience == 1 &&
			          text_packed.payload.size() == id_bytes + text_payload,
			      "script text wire: the appear packet's three appended lines, the 11-byte change notice and the 3-byte "
			      "text message round-trip");
		}

		// The two walks a state write reads, over instances the test holds.
		struct fake_world
		{
			struct held
			{
				script_entry* entry = nullptr;
				instance_key key;
				std::unique_ptr<script> instance;
			};
			std::vector<held> instances;

			[[nodiscard]] script_state_store::instance_walks walks()
			{
				script_state_store::instance_walks made;
				made.saved_states = [this](const script_state_store::state_visitor& visit)
				{
					for (const held& item : instances)
					{
						const nlohmann::json state = item.instance->save_state();
						if (item.key.persisted && !state.is_null())
						{
							visit(*item.entry, item.key, state);
						}
					}
				};
				made.instances = [this](const script_state_store::instance_visitor& visit)
				{
					for (const held& item : instances)
					{
						visit(*item.entry, item.key, *item.instance);
					}
				};
				return made;
			}
		};

		// THE STATE FILES: a round trip, random spawns, a broken file, the modifier lookup and its debounced write.
		void check_state(hb::shared::util::self_test_checks& check, const std::filesystem::path& folder,
		                 log_capture& captured)
		{
			probe_journal journal;
			probe_config config;
			config.journal = &journal;
			probe_creature_entry<entity_script> entity_entry(1, "state_entity", config);
			probe_creature_entry<behavior_script> random_entry(2, "state_random", config);
			probe_world_entry world_entry(1, "state_world", config);
			std::vector<script_entry*> entries = {&entity_entry, &random_entry, &world_entry};
			const std::filesystem::path state_folder = folder / "state";
			const std::string calls_state = std::format("{{\"calls\": {}}}", saved_calls);

			{
				script_state_store store;
				store.open(state_folder, entries);
				fake_world world;
				std::unique_ptr<script> fixed = entity_entry.create();
				std::unique_ptr<script> shared = world_entry.create();
				const nlohmann::json loaded = nlohmann::json::parse(calls_state);
				const bool primed = fixed->load_state(loaded) && shared->load_state(loaded);
				world.instances.push_back({.entry = &entity_entry,
				                           .key = {.durable_id = fixed_guid, .persisted = true},
				                           .instance = std::move(fixed)});
				world.instances.push_back({.entry = &random_entry,
				                           .key = {.durable_id = random_guid, .persisted = false},
				                           .instance = random_entry.create()});
				world.instances.push_back(
					{.entry = &world_entry, .key = {.durable_id = 0, .persisted = true}, .instance = std::move(shared)});
				store.set_walks(world.walks());
				store.save_and_drain();
				const bool unchanged_writes_nothing = store.serialize() == 0;
				check(primed && unchanged_writes_nothing &&
				          std::filesystem::exists(state_folder / "entity_state_entity.state.json") &&
				          std::filesystem::exists(state_folder / "world_state_world.state.json") &&
				          !std::filesystem::exists(state_folder / "behavior_state_random.state.json"),
				      "script state: a persisted instance and a world script's shared state are written, a random "
				      "spawn's never, and an unchanged state is not written again");
			}
			{
				script_state_store store;
				store.open(state_folder, entries);
				const nlohmann::json* fixed_saved = store.saved_state(entity_entry, fixed_guid);
				const nlohmann::json* shared_saved = store.saved_state(world_entry, 0);
				std::unique_ptr<script> reborn = entity_entry.create();
				const bool loads = fixed_saved != nullptr && reborn->load_state(*fixed_saved);
				check(loads && reborn->save_state() == nlohmann::json::parse(calls_state) && shared_saved != nullptr &&
				          *shared_saved == nlohmann::json::parse(calls_state) &&
				          store.saved_state(random_entry, random_guid) == nullptr,
				      "script state: save, reboot and load_state round-trips an instance's state and the shared state");
			}
			{
				write_test_file(state_folder / "entity_state_entity.state.json", "{ \"instances\": { broken");
				captured.clear();
				script_state_store store;
				store.open(state_folder, entries);
				check(store.saved_state(entity_entry, fixed_guid) == nullptr && captured.count("is broken") == 1,
				      "script state: a broken state file logs one line and its instances start fresh");
			}

			// A resumed creature gets its saved modifier back, through the host.
			{
				creature_service creatures;
				item_service items;
				map_service maps;
				spell_service spells;
				script_host host(creatures, items, maps, spells);
				script_registry registry;
				probe_config modifier_config;
				modifier_config.journal = &journal;
				registry.add(std::make_unique<probe_modifier_entry>(
					static_cast<std::uint16_t>(entity_modifier_id::probe_first), "state_modifier", modifier_config));
				host.self_test_replace_registry(std::move(registry));
				std::vector<script_entry*> modifier_entries;
				for (const std::unique_ptr<script_entry>& entry : host.registry().entries())
				{
					modifier_entries.push_back(entry.get());
				}
				const std::filesystem::path modifier_folder = folder / "modifier_state";
				std::filesystem::create_directories(modifier_folder);
				write_test_file(modifier_folder / "entity_modifier_state_modifier.state.json",
				                std::format("{{ \"instances\": {{ \"{}\": {{}} }} }}", fixed_guid));
				write_test_file(modifier_folder / "entity_modifier_ripped_out.state.json", "{ \"instances\": {} }");
				captured.clear();
				script_state_store store;
				store.open(modifier_folder, modifier_entries);
				const bool orphan_gone_quietly = !std::filesystem::exists(modifier_folder / "entity_modifier_ripped_out.state.json") &&
				                                 captured.count("") == 0;
				host.set_state_source(&store);
				npc resumed;
				resumed.entity.set_id(fixed_guid);
				resumed.creature_id = partial_creature_id;
				host.build_creature(resumed, true);
				npc plain;
				plain.entity.set_id(random_guid);
				plain.creature_id = partial_creature_id;
				host.build_creature(plain, true);
				check(resumed.modifier == entity_modifier_id::probe_first && host.creature_table(resumed) != nullptr &&
				          plain.modifier == entity_modifier_id{} && store.saved_modifier(random_guid) == std::nullopt &&
				          orphan_gone_quietly,
				      "script state: a resumed creature gets its saved modifier back, another comes back plain, and a "
				      "state file owned by no script is deleted without a message");

				// modifier_assigned: written about a second later, not at once and not only at the period.
				fake_world world;
				world.instances.push_back({.entry = modifier_entries.front(),
				                           .key = {.durable_id = random_guid, .persisted = true},
				                           .instance = modifier_entries.front()->create()});
				store.set_walks(world.walks());
				constexpr double start = 1000.0;
				store.step(start, periodic_interval_seconds);
				store.modifier_assigned(*modifier_entries.front(), random_guid);
				store.step(start, periodic_interval_seconds);
				store.step(start + debounce_short_of_due, periodic_interval_seconds);
				store.drain();
				const bool waited = read_text(modifier_folder / "entity_modifier_state_modifier.state.json")
				                        .find(std::to_string(random_guid)) == std::string::npos;
				store.step(start + debounce_past_due, periodic_interval_seconds);
				store.drain();
				const std::string landed = read_text(modifier_folder / "entity_modifier_state_modifier.state.json");
				check(waited && landed.find(std::to_string(random_guid)) != std::string::npos &&
				          landed.find(std::to_string(fixed_guid)) == std::string::npos,
				      "script state: a modifier assignment is written about a second later, and a creature no longer in "
				      "the world is dropped from the file");
				check(store.saved_modifier(fixed_guid) == std::nullopt,
				      "script state: the first write also drops what was read for a creature that no longer exists");
				host.set_state_source(nullptr);
			}

			// A modifier file left with no live creature is deleted at the first write, silently; none is made for a
			// stem that never had one.
			{
				std::unique_ptr<script_entry> kept = std::make_unique<probe_modifier_entry>(
					static_cast<std::uint16_t>(entity_modifier_id::probe_first), "empty_modifier", probe_config{});
				std::vector<script_entry*> only = {kept.get()};
				const std::filesystem::path empty_folder = folder / "empty_modifier_state";
				std::filesystem::create_directories(empty_folder);
				const std::filesystem::path emptied = empty_folder / "entity_modifier_empty_modifier.state.json";
				write_test_file(emptied, std::format("{{ \"instances\": {{ \"{}\": {{}} }} }}", fixed_guid));
				captured.clear();
				script_state_store store;
				store.open(empty_folder, only);
				const bool read_back = store.saved_modifier(fixed_guid).has_value();
				fake_world nobody;
				store.set_walks(nobody.walks());
				store.save_and_drain();
				const bool deleted = !std::filesystem::exists(emptied);
				const bool silent = captured.count("") == 0;
				const bool again_writes_nothing = store.serialize() == 0 && !std::filesystem::exists(emptied);
				check(read_back && deleted && silent && again_writes_nothing && store.saved_modifier(fixed_guid) == std::nullopt,
				      "script state: a modifier file with no live creature left is deleted at the first write, with no "
				      "message, and the stem is not written again");
			}
		}

	} // namespace

	bool self_test_script_files(const std::filesystem::path& scratch_dir)
	{
		hb::shared::util::self_test_checks check;
		const std::filesystem::path folder = scratch_dir / scratch_folder;
		std::error_code code;
		std::filesystem::remove_all(folder, code);
		std::filesystem::create_directories(folder, code);
		static log_capture captured;
		hb::log::set_observer(&log_capture::on_line, &captured);
		check_settings(check, folder, captured);
		check_setting_fields(check);
		check_unknown_keys(check, folder, captured);
		check_strings(check, folder, captured);
		check_text(check);
		check_state(check, folder, captured);
		hb::log::set_observer(nullptr, nullptr);
		std::filesystem::remove_all(folder, code);
		return check.ok();
	}

} // namespace hb::server::scripts

#endif // DEF_CLAUDE_TESTING
