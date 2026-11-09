#include "world_runtime.h"

#include "shared/game/gameobject.h"
#include "shared/game/item.h"
#include "shared/game/map_difficulty.h"
#include "shared/game/profession.h"
#include "shared/net/protocol.h"
#include "shared/util/self_test.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

// HB-0834 step 0: the alchemy constants and the seven messages' wire (ids, sizes, round trips, refusals). Debug builds
// only. The member is declared in world_runtime.h; it needs no world.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;

		constexpr std::size_t probe_result_bytes = 6;
		constexpr std::size_t progress_bytes = 16;
		constexpr std::size_t open_bytes = 8;

		// True when the message deserializes, and a copy with one more byte does not.
		template <typename message_type>
		bool exact(const net::message& wire)
		{
			net::message longer = wire;
			longer.payload.push_back(0);
			return message_type::deserialize(wire).has_value() && !message_type::deserialize(longer).has_value();
		}
	} // namespace

	bool world_runtime::self_test_alchemy_wire()
	{
		hb::shared::util::self_test_checks check;

		check(static_cast<int>(net::message_id::alchemy_open) == 0x0240 &&
		          static_cast<int>(net::message_id::known_recipes) == 0x0241 &&
		          static_cast<int>(net::message_id::brew_probe_request) == 0x0242 &&
		          static_cast<int>(net::message_id::brew_probe_result) == 0x0243 &&
		          static_cast<int>(net::message_id::brew_request) == 0x0244 &&
		          static_cast<int>(net::message_id::brew_cancel_request) == 0x0245 &&
		          static_cast<int>(net::message_id::brew_progress) == 0x0246 &&
		          static_cast<int>(net::notice_code::brew_no_reaction) == 76 &&
		          static_cast<int>(net::notice_code::brew_beyond_skill) == 77 &&
		          static_cast<int>(net::notice_code::recipe_already_known) == 78 &&
		          static_cast<int>(net::notice_code::brew_interrupted) == 79,
		      "alchemy wire: ids 0x0240..0x0246 in every build, notices 76..79");
		check(game::profession_alchemy_id == 6 && static_cast<int>(game::station_type::alchemy) == 2 &&
		          game::station_type_last == 2 && game::is_valid_station_type(2) &&
		          game::recipe_learn_mode_first == 1 && game::recipe_learn_mode_last == 4 &&
		          game::brew_probe_interval_ms == 250 && static_cast<int>(game::item_sub_type::recipe_note) == 40 &&
		          static_cast<int>(game::item_effect::rejuvenate) == 23 &&
		          static_cast<int>(game::item_effect::remove_status) == 24 &&
		          static_cast<int>(game::item_effect::learn_recipe) == 25 &&
		          static_cast<int>(game::item_effect::opens_alchemy) == 26 &&
		          // HB-0840's affix kinds 27-31 follow; alchemy's stay 23-26
		          static_cast<int>(game::item_effect_last) > static_cast<int>(game::item_effect::opens_alchemy) &&
		          game::map_difficulty_tier_max == 4 && net::brew_slot_count_max == 6,
		      "alchemy constants: profession 6, station 2, learn modes 1-4, effect kinds 23-26, note sub-type 40, tiers 0-4");
		check(game::item_effect_key(game::item_effect::rejuvenate) == "rejuvenate" &&
		          game::item_effect_of_key("remove_status") == game::item_effect::remove_status &&
		          game::item_effect_of_key("learn_recipe") == game::item_effect::learn_recipe &&
		          game::item_effect_of_key("opens_alchemy") == game::item_effect::opens_alchemy,
		      "alchemy effects: the four new kinds have localization keys and the reverse lookup");
		constexpr int status_id = 7;
		constexpr int recipe_id = 31;
		game::effect_named_values named;
		named.status_effect_id = status_id;
		named.recipe_id = recipe_id;
		const std::pair<int, int> status_pair = game::effect_wire_values(24, named, 1, 2);
		const std::pair<int, int> recipe_pair = game::effect_wire_values(25, named, 1, 2);
		const std::pair<int, int> rejuvenate_pair = game::effect_wire_values(23, named, 40, 60);
		check(status_pair == std::pair<int, int>{status_id, status_id} &&
		          recipe_pair == std::pair<int, int>{recipe_id, recipe_id} &&
		          rejuvenate_pair == std::pair<int, int>{40, 60},
		      "effect_wire_values: kind 24 folds status_effect_id, kind 25 recipe_id, kind 23 passes its band");

		const net::alchemy_open open_out{.bowl_row_id = 0x0102030405060708ULL};
		const net::message open_wire = open_out.serialize();
		check(open_wire.payload.size() == net::message_id_size + open_bytes &&
		          net::alchemy_open::deserialize(open_wire) == open_out && exact<net::alchemy_open>(open_wire),
		      "alchemy_open: 8 bytes, round-trips, a trailing byte is refused");

		net::known_recipes book_out;
		book_out.profession_id = 6;
		book_out.learned_how = net::recipe_learned_how::discovered;
		book_out.learned_recipe_id = 19;
		book_out.known = {
			net::known_recipe_entry{.recipe_id = 18,
		                            .required_skill = 1,
		                            .brew_ms = 3000,
		                            .inputs = {{.item_id = 100, .qty = 2}, {.item_id = 101, .qty = 1}},
		                            .output = {.item_id = 267, .qty = 1}},
			net::known_recipe_entry{.recipe_id = 19,
		                            .required_skill = 400,
		                            .brew_ms = 3000,
		                            .inputs = {{.item_id = 1, .qty = 1}, {.item_id = 2, .qty = 1}, {.item_id = 3, .qty = 1},
		                                       {.item_id = 4, .qty = 1}, {.item_id = 5, .qty = 1}, {.item_id = 6, .qty = 999}},
		                            .output = {.item_id = 268, .qty = 1}}};
		book_out.unknown_required_skills = {50, 400, 400};
		book_out.reagent_item_ids = {1, 2, 3, 100, 101};
		const net::message book_wire = book_out.serialize();
		// 2 + 1 + 4 + 1, then 15 + 6 per input for each recipe (27 and 51), then 1 + 3 * 2, then 2 + 5 * 4.
		constexpr std::size_t book_bytes = 8 + (15 + 2 * 6) + (15 + 6 * 6) + 7 + 22;
		check(book_wire.payload.size() == net::message_id_size + book_bytes &&
		          net::known_recipes::deserialize(book_wire) == book_out && exact<net::known_recipes>(book_wire),
		      "known_recipes: the sized layout round-trips (two recipes, three unknown, five reagents); a trailing byte is refused");
		const net::known_recipes empty_book;
		check(net::known_recipes::deserialize(empty_book.serialize()) == empty_book,
		      "known_recipes: an empty snapshot round-trips");
		// The writer never emits a bad input_count, so build the wire from a good one-input entry and patch the byte.
		net::known_recipes one_recipe;
		one_recipe.known = {net::known_recipe_entry{.recipe_id = 18,
		                                            .required_skill = 1,
		                                            .brew_ms = 3000,
		                                            .inputs = {{.item_id = 100, .qty = 2}},
		                                            .output = {.item_id = 267, .qty = 1}}};
		const net::message one_wire = one_recipe.serialize();
		check(net::known_recipes::deserialize(one_wire) == one_recipe,
		      "known_recipes: a one-input entry round-trips (the base for the bad-count wires)");
		// input_count sits after the 8 header bytes and recipe_id (4), required_skill (2), brew_ms (2).
		constexpr std::size_t input_count_offset = net::message_id_size + 8 + 8;
		constexpr std::size_t input_line_bytes = 6; // u32 item_id + u16 qty
		net::message zero_inputs = one_wire;
		zero_inputs.payload[input_count_offset] = 0;
		zero_inputs.payload.erase(zero_inputs.payload.begin() + input_count_offset + 1,
		                          zero_inputs.payload.begin() + input_count_offset + 1 + input_line_bytes);
		net::message seven_inputs = one_wire;
		seven_inputs.payload[input_count_offset] = static_cast<std::uint8_t>(net::brew_slot_count_max + 1);
		seven_inputs.payload.insert(seven_inputs.payload.begin() + input_count_offset + 1,
		                            (net::brew_slot_count_max) * input_line_bytes, 0);
		check(!net::known_recipes::deserialize(zero_inputs).has_value() &&
		          !net::known_recipes::deserialize(seven_inputs).has_value(),
		      "known_recipes: an input_count of 0 or above the six-slot cap refuses the message");

		const net::brew_probe_request probe_out{.seq = 200, .bowl_row_id = 99, .item_ids = {5, 6, 7}};
		const net::message probe_wire = probe_out.serialize();
		check(probe_wire.payload.size() == net::message_id_size + 1 + 8 + 1 + 3 * 4 &&
		          net::brew_probe_request::deserialize(probe_wire) == probe_out &&
		          exact<net::brew_probe_request>(probe_wire) &&
		          net::brew_probe_request::deserialize(net::brew_probe_request{}.serialize()).has_value(),
		      "brew_probe_request: 1 + 8 + 1 + 4 per type; round-trips, an empty set is valid, a trailing byte is refused");
		const net::message repeated_probe = net::brew_probe_request{.seq = 1, .bowl_row_id = 1, .item_ids = {5, 6, 5}}.serialize();
		net::message oversize_probe = net::brew_probe_request{.seq = 1, .bowl_row_id = 1, .item_ids = {1, 2, 3, 4, 5, 6}}.serialize();
		oversize_probe.payload[net::message_id_size + 1 + 8] = static_cast<std::uint8_t>(net::brew_slot_count_max + 1);
		oversize_probe.payload.insert(oversize_probe.payload.end(), {0, 0, 0, 7});
		check(!net::brew_probe_request::deserialize(repeated_probe).has_value() &&
		          !net::brew_probe_request::deserialize(oversize_probe).has_value(),
		      "brew_probe_request: a repeated item_id and a count above the cap are refused");

		const net::brew_probe_result result_out{.seq = 9, .answer = net::brew_probe_answer::known, .recipe_id = 0xA1B2C3D4};
		const net::message result_wire = result_out.serialize();
		check(result_wire.payload.size() == net::message_id_size + probe_result_bytes &&
		          net::brew_probe_result::deserialize(result_wire) == result_out && exact<net::brew_probe_result>(result_wire),
		      "brew_probe_result: 6 bytes, round-trips, a trailing byte is refused");

		const net::brew_request brew_out{.bowl_row_id = 77,
		                                 .count = 999,
		                                 .slots = {{.item_id = 10, .qty = 1}, {.item_id = 11, .qty = 999}}};
		const net::message brew_wire = brew_out.serialize();
		check(brew_wire.payload.size() == net::message_id_size + 8 + 2 + 1 + 2 * 6 &&
		          net::brew_request::deserialize(brew_wire) == brew_out && exact<net::brew_request>(brew_wire),
		      "brew_request: 8 + 2 + 1 + 6 per slot; round-trips, a trailing byte is refused");
		const net::brew_request base{.bowl_row_id = 1, .count = 1, .slots = {{.item_id = 10, .qty = 1}}};
		net::brew_request zero_count = base;
		zero_count.count = 0;
		net::brew_request big_count = base;
		big_count.count = net::cook_count_max + 1;
		net::brew_request no_slots = base;
		no_slots.slots.clear();
		net::brew_request zero_qty = base;
		zero_qty.slots[0].qty = 0;
		net::brew_request big_qty = base;
		big_qty.slots[0].qty = net::brew_slot_qty_max + 1;
		net::brew_request repeated = base;
		repeated.slots.push_back(repeated.slots[0]);
		net::brew_request seven_slots = base;
		seven_slots.slots.clear();
		for (std::uint32_t item_id = 1; item_id <= net::brew_slot_count_max; ++item_id)
		{
			seven_slots.slots.push_back({.item_id = item_id, .qty = 1});
		}
		net::message seven_wire = seven_slots.serialize();
		seven_wire.payload[net::message_id_size + 8 + 2] = static_cast<std::uint8_t>(net::brew_slot_count_max + 1);
		seven_wire.payload.insert(seven_wire.payload.end(), {0, 0, 0, 7, 1, 0});
		check(net::brew_request::deserialize(seven_slots.serialize()).has_value() &&
		          !net::brew_request::deserialize(zero_count.serialize()).has_value() &&
		          !net::brew_request::deserialize(big_count.serialize()).has_value() &&
		          !net::brew_request::deserialize(no_slots.serialize()).has_value() &&
		          !net::brew_request::deserialize(zero_qty.serialize()).has_value() &&
		          !net::brew_request::deserialize(big_qty.serialize()).has_value() &&
		          !net::brew_request::deserialize(repeated.serialize()).has_value() &&
		          !net::brew_request::deserialize(seven_wire).has_value(),
		      "brew_request: six slots pass; count 0 or 1000, no slot, qty 0 or 1000, a repeat and a seventh slot are refused");

		const net::message cancel_wire = net::brew_cancel_request{}.serialize();
		check(cancel_wire.payload.size() == net::message_id_size && exact<net::brew_cancel_request>(cancel_wire),
		      "brew_cancel_request: empty; a trailing byte is refused");

		const net::brew_progress progress_out{.state = net::brew_state::cancelled,
		                                      .reason = net::brew_end_reason::interrupted,
		                                      .recipe_id = 0x01020304,
		                                      .output_item_id = 0x0A0B0C0D,
		                                      .output_qty = 0xBEEF,
		                                      .remaining = 998,
		                                      .brew_ms = 3000};
		const net::message progress_wire = progress_out.serialize();
		check(progress_wire.payload.size() == net::message_id_size + progress_bytes &&
		          net::brew_progress::deserialize(progress_wire) == progress_out && exact<net::brew_progress>(progress_wire),
		      "brew_progress: 16 bytes, round-trips, a trailing byte is refused");

		// Truncation: every message with a payload is refused one byte short, and at every shorter length.
		bool truncation_refused = true;
		const auto refuses_every_prefix = [](const net::message& wire, auto&& parses)
		{
			net::message cut = wire;
			while (cut.payload.size() > net::message_id_size)
			{
				cut.payload.pop_back();
				if (parses(cut))
				{
					return false;
				}
			}
			return true;
		};
		truncation_refused = truncation_refused &&
		                     refuses_every_prefix(open_wire, [](const net::message& m) { return net::alchemy_open::deserialize(m).has_value(); }) &&
		                     refuses_every_prefix(book_wire, [](const net::message& m) { return net::known_recipes::deserialize(m).has_value(); }) &&
		                     refuses_every_prefix(probe_wire, [](const net::message& m) { return net::brew_probe_request::deserialize(m).has_value(); }) &&
		                     refuses_every_prefix(result_wire, [](const net::message& m) { return net::brew_probe_result::deserialize(m).has_value(); }) &&
		                     refuses_every_prefix(brew_wire, [](const net::message& m) { return net::brew_request::deserialize(m).has_value(); }) &&
		                     refuses_every_prefix(progress_wire, [](const net::message& m) { return net::brew_progress::deserialize(m).has_value(); });
		check(truncation_refused, "alchemy wire: every message is refused at every length short of whole");

		// The enums pass unchecked: a byte outside every named value still deserializes (the client decides).
		constexpr std::uint8_t unnamed_enum_byte = 0xEE;
		net::message result_odd = result_wire;
		result_odd.payload[net::message_id_size + 1] = unnamed_enum_byte;
		net::message progress_odd = progress_wire;
		progress_odd.payload[net::message_id_size] = unnamed_enum_byte;
		progress_odd.payload[net::message_id_size + 1] = unnamed_enum_byte;
		net::message book_odd = book_wire;
		book_odd.payload[net::message_id_size + 2] = unnamed_enum_byte;
		const std::optional<net::brew_probe_result> result_back = net::brew_probe_result::deserialize(result_odd);
		const std::optional<net::brew_progress> progress_back = net::brew_progress::deserialize(progress_odd);
		const std::optional<net::known_recipes> book_back = net::known_recipes::deserialize(book_odd);
		check(result_back.has_value() && static_cast<std::uint8_t>(result_back->answer) == unnamed_enum_byte &&
		          progress_back.has_value() && static_cast<std::uint8_t>(progress_back->state) == unnamed_enum_byte &&
		          static_cast<std::uint8_t>(progress_back->reason) == unnamed_enum_byte && book_back.has_value() &&
		          static_cast<std::uint8_t>(book_back->learned_how) == unnamed_enum_byte,
		      "alchemy wire: an unnamed answer, state, reason or learned_how byte passes through unchecked");

		// known_recipes.serialize: a recipe with no inputs is left out (loudly), so the receiver still gets the book.
		// The next two checks make serialize log TWO DELIBERATE log::error lines (the empty entry; the 256th recipe).
		// The log has no "expected error" marker. They appear only in a --self-test run, which world_self_test_verify
		// judges by the "self-test FAIL" / PASSED lines, not by ERROR lines.
		net::known_recipes with_empty = book_out;
		with_empty.known.insert(with_empty.known.begin() + 1, net::known_recipe_entry{.recipe_id = 20, .output = {.item_id = 1, .qty = 1}});
		const std::optional<net::known_recipes> without_empty = net::known_recipes::deserialize(with_empty.serialize());
		check(without_empty.has_value() && *without_empty == book_out,
		      "known_recipes: an entry with no inputs is skipped on send; the rest of the book arrives");
		net::known_recipes oversize_book = book_out;
		oversize_book.known.assign(256, book_out.known[0]);
		const std::optional<net::known_recipes> oversize_back = net::known_recipes::deserialize(oversize_book.serialize());
		check(oversize_back.has_value() && oversize_back->known.size() == 255,
		      "known_recipes: a book of 256 sends the first 255 (and logs) rather than wrapping the count");

		// A placed station is cooking only; a recipe's station may also be the bowl.
		check(game::is_valid_gameobject_station_type(1) && !game::is_valid_gameobject_station_type(2) &&
		          game::gameobject_station_type_last == 1 && game::is_valid_station_type(2) &&
		          !game::is_valid_station_type(3),
		      "station types: a gameobject takes 1 only, a recipe takes 1 or 2");

		return check.ok();
	}

} // namespace hb::server

#endif
