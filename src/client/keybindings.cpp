#include "keybindings.h"

#include "lang.h"

#include "shared/util/log.h"

#include <utility>

namespace hb::client
{
	namespace
	{
		// a key's client.json token (the ONE place each is spelled; both directions read it) and its lang.json id
		struct key_name
		{
			key_code key;
			std::string_view token;
			std::string_view label;
		};

		constexpr auto key_names = std::to_array<key_name>({
			{key_code::up, "up", "key.up"},
			{key_code::down, "down", "key.down"},
			{key_code::left, "left", "key.left"},
			{key_code::right, "right", "key.right"},
			{key_code::backspace, "backspace", "key.backspace"},
			{key_code::del, "delete", "key.delete"},
			{key_code::home, "home", "key.home"},
			{key_code::end, "end", "key.end"},
			{key_code::tab, "tab", "key.tab"},
			{key_code::a, "a", "key.a"},
			{key_code::b, "b", "key.b"},
			{key_code::c, "c", "key.c"},
			{key_code::d, "d", "key.d"},
			{key_code::e, "e", "key.e"},
			{key_code::f, "f", "key.f"},
			{key_code::g, "g", "key.g"},
			{key_code::h, "h", "key.h"},
			{key_code::i, "i", "key.i"},
			{key_code::j, "j", "key.j"},
			{key_code::k, "k", "key.k"},
			{key_code::l, "l", "key.l"},
			{key_code::m, "m", "key.m"},
			{key_code::n, "n", "key.n"},
			{key_code::o, "o", "key.o"},
			{key_code::p, "p", "key.p"},
			{key_code::q, "q", "key.q"},
			{key_code::r, "r", "key.r"},
			{key_code::s, "s", "key.s"},
			{key_code::t, "t", "key.t"},
			{key_code::u, "u", "key.u"},
			{key_code::v, "v", "key.v"},
			{key_code::w, "w", "key.w"},
			{key_code::x, "x", "key.x"},
			{key_code::y, "y", "key.y"},
			{key_code::z, "z", "key.z"},
			{key_code::digit_0, "0", "key.0"},
			{key_code::digit_1, "1", "key.1"},
			{key_code::digit_2, "2", "key.2"},
			{key_code::digit_3, "3", "key.3"},
			{key_code::digit_4, "4", "key.4"},
			{key_code::digit_5, "5", "key.5"},
			{key_code::digit_6, "6", "key.6"},
			{key_code::digit_7, "7", "key.7"},
			{key_code::digit_8, "8", "key.8"},
			{key_code::digit_9, "9", "key.9"},
			{key_code::f1, "f1", "key.f1"},
			{key_code::f2, "f2", "key.f2"},
			{key_code::f3, "f3", "key.f3"},
			{key_code::f4, "f4", "key.f4"},
			{key_code::f5, "f5", "key.f5"},
			{key_code::f6, "f6", "key.f6"},
			{key_code::f7, "f7", "key.f7"},
			{key_code::f8, "f8", "key.f8"},
			{key_code::f9, "f9", "key.f9"},
			{key_code::f10, "f10", "key.f10"},
			{key_code::f11, "f11", "key.f11"},
			{key_code::f12, "f12", "key.f12"},
			{key_code::space, "space", "key.space"},
			{key_code::insert, "insert", "key.insert"},
			{key_code::page_up, "page_up", "key.page_up"},
			{key_code::page_down, "page_down", "key.page_down"},
			{key_code::plus, "plus", "key.plus"},
			{key_code::minus, "minus", "key.minus"},
			{key_code::shift, "shift", "key.shift"},
			{key_code::ctrl, "ctrl", "key.ctrl"},
			{key_code::alt, "alt", "key.alt"},
		});

		// a combination's parts in client.json are joined by this ("ctrl+r")
		constexpr char token_separator = '+';
		// the player-facing join of two parts ("{}+{}")
		constexpr std::string_view label_join = "hotkeys.combo_join";

		constexpr key_combo plain(key_code key)
		{
			return key_combo{.key = key};
		}

		constexpr key_combo with_ctrl(key_code key)
		{
			return key_combo{.key = key, .ctrl = true};
		}

#ifdef DEF_CLAUDE_TESTING
		constexpr key_combo with_shift(key_code key)
		{
			return key_combo{.key = key, .shift = true};
		}
#endif

		constexpr std::string_view section_combat = "hotkeys.section_combat";
		constexpr std::string_view section_potions = "hotkeys.section_potions";
		constexpr std::string_view section_spells = "hotkeys.section_spells";
		constexpr std::string_view section_windows = "hotkeys.section_windows";
		constexpr std::string_view section_view = "hotkeys.section_view";
		constexpr std::string_view section_professions = "hotkeys.section_professions"; // HB-0715
		constexpr action_trigger on_release = action_trigger::release;
		constexpr action_trigger on_hold = action_trigger::hold;

		// the defaults are the ticket's (HB-0633); rows sit in input_action order, which def_of relies on
		constexpr auto definitions = std::to_array<action_def>({
			{input_action::combat_mode, on_release, "combat_mode", "hotkeys.action_combat_mode", section_combat,
		     plain(key_code::tab)},
			{input_action::safe_mode, on_release, "safe_mode", "hotkeys.action_safe_mode", section_combat,
		     plain(key_code::home)},
			{input_action::toggle_run, on_release, "toggle_run", "hotkeys.action_toggle_run", section_combat,
		     with_ctrl(key_code::r)},
			{input_action::run, on_hold, "run", "hotkeys.action_run", section_combat, plain(key_code::shift)},
			{input_action::attack_friendly, on_hold, "attack_friendly", "hotkeys.action_attack_friendly",
		     section_combat, plain(key_code::ctrl)},
			{input_action::critical_strike, on_hold, "critical_strike", "hotkeys.action_critical_strike",
		     section_combat, plain(key_code::alt)},
			// HB-0857: 1999's source key (VK 33) rather than Home, which is safe mode here
			{input_action::special_ability, on_release, "special_ability", "hotkeys.action_special_ability",
		     section_combat, plain(key_code::page_up)},
			{input_action::health_potion, on_release, "health_potion", "hotkeys.action_health_potion",
		     section_potions, plain(key_code::q)},
			{input_action::mana_potion, on_release, "mana_potion", "hotkeys.action_mana_potion", section_potions,
		     plain(key_code::w)},
			{input_action::stamina_potion, on_release, "stamina_potion", "hotkeys.action_stamina_potion",
		     section_potions, plain(key_code::e)},
			{input_action::spell_slot_1, on_release, "spell_slot_1", "hotkeys.action_spell_slot_1", section_spells,
		     plain(key_code::digit_1)},
			{input_action::spell_slot_2, on_release, "spell_slot_2", "hotkeys.action_spell_slot_2", section_spells,
		     plain(key_code::digit_2)},
			{input_action::spell_slot_3, on_release, "spell_slot_3", "hotkeys.action_spell_slot_3", section_spells,
		     plain(key_code::digit_3)},
			{input_action::save_spell_slot_1, on_release, "save_spell_slot_1", "hotkeys.action_save_spell_slot_1",
		     section_spells, with_ctrl(key_code::digit_1)},
			{input_action::save_spell_slot_2, on_release, "save_spell_slot_2", "hotkeys.action_save_spell_slot_2",
		     section_spells, with_ctrl(key_code::digit_2)},
			{input_action::save_spell_slot_3, on_release, "save_spell_slot_3", "hotkeys.action_save_spell_slot_3",
		     section_spells, with_ctrl(key_code::digit_3)},
			{input_action::recast_spell, on_release, "recast_spell", "hotkeys.action_recast_spell", section_spells,
		     plain(key_code::digit_4)},
			{input_action::inventory, on_release, "inventory", "hotkeys.action_inventory", section_windows,
		     plain(key_code::i)},
			{input_action::character, on_release, "character", "hotkeys.action_character", section_windows,
		     plain(key_code::c)},
			{input_action::spellbook, on_release, "spellbook", "hotkeys.action_spellbook", section_windows,
		     plain(key_code::s)},
			{input_action::mini_map, on_release, "mini_map", "hotkeys.action_mini_map", section_windows,
		     with_ctrl(key_code::m)},
			{input_action::big_map, on_release, "big_map", "hotkeys.action_big_map", section_windows,
		     plain(key_code::m)},
			{input_action::friends, on_release, "friends", "hotkeys.action_friends", section_windows,
		     plain(key_code::f)},
			{input_action::settings, on_release, "settings", "hotkeys.action_settings", section_windows,
		     plain(key_code::f12)},
			{input_action::cycle_shadows, on_release, "cycle_shadows", "hotkeys.action_cycle_shadows", section_view,
		     plain(key_code::o)},
			{input_action::minimap_zoom_in, on_release, "minimap_zoom_in", "hotkeys.action_minimap_zoom_in",
		     section_view, plain(key_code::plus)},
			{input_action::minimap_zoom_out, on_release, "minimap_zoom_out", "hotkeys.action_minimap_zoom_out",
		     section_view, plain(key_code::minus)},
			// HB-0715: the strike fires on the press while a line is out (handle_fishing_event); Space, as the sim had it
			{input_action::fishing_strike, on_release, "fishing_strike", "hotkeys.action_fishing_strike",
		     section_professions, plain(key_code::space)},
#ifdef DEF_CLAUDE_TESTING
			// the dev view keys; free-cam gave C up to the Character window (HB-0633)
			{input_action::debug_camera_zoom, on_release, "debug_camera_zoom", "hotkeys.action_debug_camera_zoom",
		     "settings.list_test_build", plain(key_code::z)},
			{input_action::debug_grid, on_release, "debug_grid", "hotkeys.action_debug_grid",
		     "settings.list_test_build", plain(key_code::g)},
			{input_action::debug_overview, on_release, "debug_overview", "hotkeys.action_debug_overview",
		     "settings.list_test_build", plain(key_code::v)},
			{input_action::debug_path, on_release, "debug_path", "hotkeys.action_debug_path",
		     "settings.list_test_build", plain(key_code::p)},
			{input_action::debug_tints, on_release, "debug_tints", "hotkeys.action_debug_tints",
		     "settings.list_test_build", plain(key_code::h)},
			{input_action::debug_free_cam, on_release, "debug_free_cam", "hotkeys.action_debug_free_cam",
		     "settings.list_test_build", with_shift(key_code::c)},
			{input_action::debug_teleport_editor, on_release, "debug_teleport_editor",
		     "hotkeys.action_debug_teleport_editor", "settings.list_test_build", with_shift(key_code::t)},
#endif
		});
		static_assert(definitions.size() == input_action_count, "one definition per input_action");

		[[nodiscard]] const key_name* name_of(key_code key)
		{
			for (const key_name& row : key_names)
			{
				if (row.key == key)
				{
					return &row;
				}
			}
			return nullptr;
		}

		[[nodiscard]] std::optional<key_code> key_of_token(std::string_view token)
		{
			for (const key_name& row : key_names)
			{
				if (row.token == token)
				{
					return row.key;
				}
			}
			return std::nullopt;
		}

		// the modifier parts a combination names, in display and save order
		struct modifier_part
		{
			bool key_combo::*flag;
			key_code key;
		};
		constexpr std::array<modifier_part, 3> modifier_parts{{
			{&key_combo::ctrl, key_code::ctrl},
			{&key_combo::shift, key_code::shift},
			{&key_combo::alt, key_code::alt},
		}};

		[[nodiscard]] std::string combo_token(const key_combo& combo)
		{
			std::string token;
			for (const modifier_part& part : modifier_parts)
			{
				if (combo.*part.flag)
				{
					token += name_of(part.key)->token;
					token += token_separator;
				}
			}
			const key_name* key = name_of(combo.key);
			return key != nullptr ? token + std::string(key->token) : std::string{};
		}

		// "ctrl+shift+r" -> the combination; the LAST part is the key, every part before it a modifier
		[[nodiscard]] std::optional<key_combo> parse_combo_token(std::string_view text)
		{
			key_combo combo;
			for (std::size_t cut = text.find(token_separator); cut != std::string_view::npos;
			     cut = text.find(token_separator))
			{
				const std::optional<key_code> part = key_of_token(text.substr(0, cut));
				bool known = false;
				for (const modifier_part& modifier : modifier_parts)
				{
					if (part.has_value() && *part == modifier.key)
					{
						combo.*modifier.flag = true;
						known = true;
					}
				}
				if (!known)
				{
					return std::nullopt;
				}
				text.remove_prefix(cut + 1);
			}
			const std::optional<key_code> key = key_of_token(text);
			if (!key.has_value() || is_reserved_key(*key))
			{
				return std::nullopt;
			}
			combo.key = *key;
			return combo;
		}

	} // namespace

	std::span<const action_def> action_defs()
	{
		return definitions;
	}

	const action_def& def_of(input_action action)
	{
		return definitions[static_cast<std::size_t>(action)];
	}

	bool is_modifier_key(key_code key)
	{
		return key == key_code::shift || key == key_code::ctrl || key == key_code::alt;
	}

	bool is_reserved_key(key_code key)
	{
		// no name = not bindable either (enter, escape, other)
		return name_of(key) == nullptr;
	}

	key_combo combo_of_event(const event& incoming)
	{
		// '+' needs Shift on many layouts (Shift+'='), so Shift never changes which combination the plus key is
		return key_combo{.key = incoming.key,
		                 .shift = incoming.shift && incoming.key != key_code::shift && incoming.key != key_code::plus,
		                 .ctrl = incoming.ctrl && incoming.key != key_code::ctrl,
		                 .alt = incoming.alt && incoming.key != key_code::alt};
	}

	bool combo_held(const key_combo& combo, const input_modifiers& modifiers,
	                const std::array<bool, key_code_count>& keys_down)
	{
		if (combo.empty() || (combo.shift && !modifiers.shift) || (combo.ctrl && !modifiers.ctrl) ||
		    (combo.alt && !modifiers.alt))
		{
			return false;
		}
		// modifiers come from the polled state (which the bridge's latch reaches); other keys from their events
		if (combo.key == key_code::shift)
		{
			return modifiers.shift;
		}
		if (combo.key == key_code::ctrl)
		{
			return modifiers.ctrl;
		}
		if (combo.key == key_code::alt)
		{
			return modifiers.alt;
		}
		return keys_down[static_cast<std::size_t>(combo.key)];
	}

	std::string combo_text(const key_combo& combo)
	{
		const key_name* key = name_of(combo.key);
		if (key == nullptr)
		{
			return std::string(lang::get("hotkeys.unbound"));
		}
		std::string text;
		for (const modifier_part& part : modifier_parts)
		{
			if (combo.*part.flag)
			{
				const std::string_view name = lang::get(name_of(part.key)->label);
				text = text.empty() ? std::string(name) : lang::format(label_join, {text, name});
			}
		}
		const std::string_view name = lang::get(key->label);
		return text.empty() ? std::string(name) : lang::format(label_join, {text, name});
	}

	keybindings::keybindings()
	{
		reset_defaults();
	}

	const key_combo& keybindings::combo_of(input_action action) const
	{
		return m_combos[static_cast<std::size_t>(action)];
	}

	std::optional<input_action> keybindings::release_action_for(const key_combo& combo) const
	{
		for (const action_def& def : definitions)
		{
			if (def.trigger == action_trigger::release && !combo.empty() && combo_of(def.action) == combo)
			{
				return def.action;
			}
		}
		return std::nullopt;
	}

	std::optional<input_action> keybindings::holder_of(const key_combo& combo, input_action action) const
	{
		for (const action_def& def : definitions)
		{
			if (def.action != action && !combo.empty() && combo_of(def.action) == combo)
			{
				return def.action;
			}
		}
		return std::nullopt;
	}

	bool keybindings::bind(input_action action, const key_combo& combo)
	{
		if (holder_of(combo, action).has_value())
		{
			return false;
		}
		m_combos[static_cast<std::size_t>(action)] = combo;
		return true;
	}

	void keybindings::reset_defaults()
	{
		for (const action_def& def : definitions)
		{
			m_combos[static_cast<std::size_t>(def.action)] = def.default_combo;
		}
	}

	nlohmann::json keybindings::to_json() const
	{
		nlohmann::json section = nlohmann::json::object();
		for (const action_def& def : definitions)
		{
			section[std::string(def.name)] = combo_token(combo_of(def.action)); // "" = unbound
		}
		return section;
	}

	void keybindings::load_json(const nlohmann::json& section)
	{
		reset_defaults();
		if (!section.is_object())
		{
			return;
		}
		for (const action_def& def : definitions)
		{
			const auto found = section.find(std::string(def.name));
			if (found == section.end() || !found->is_string())
			{
				continue;
			}
			const std::string text = found->get<std::string>();
			if (text.empty())
			{
				m_combos[static_cast<std::size_t>(def.action)] = key_combo{};
				continue;
			}
			const std::optional<key_combo> parsed = parse_combo_token(text);
			if (!parsed.has_value())
			{
				hb::log::warning("client.json: unknown hotkey '{}' for {}, using default", text, def.name);
				continue;
			}
			m_combos[static_cast<std::size_t>(def.action)] = *parsed;
		}
		// a hand-edited clash keeps the earlier row and leaves the later one unbound
		for (const action_def& def : definitions)
		{
			const std::optional<input_action> other = holder_of(combo_of(def.action), def.action);
			if (other.has_value() && static_cast<std::size_t>(*other) < static_cast<std::size_t>(def.action))
			{
				hb::log::warning("client.json: hotkey {} clashes with {}, left unbound", def.name,
				                 def_of(*other).name);
				m_combos[static_cast<std::size_t>(def.action)] = key_combo{};
			}
		}
	}

} // namespace hb::client
