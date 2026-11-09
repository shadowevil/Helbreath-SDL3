#pragma once

#include <cstdint>
#include <string_view>

namespace hb::client
{

	// Every dialog the game can show - the dialog_manager's registry key and each dialog's own identity.
	// Spawned modals are never registry-opened but still need one for find / close.
	enum class dialog_id : std::uint8_t
	{
		inventory,
		character_sheet,
		minimap,
		big_map,
		settings,
		settings_confirm,
		entering,       // the connecting/entering-world popup (spawned modal, not registry-opened)
		connection_lost, // the modal "connection lost" notice over the frozen world, with its OK button
		drop_confirm,   // "drop this item?" confirmation modal (Yes/No + don't-ask-again)
		citizenship_confirm, // the city hall's "become a citizen?" Yes/No (HB-0515)
		engagement_confirm,  // the city hall's civilian / combatant switch Yes/No (HB-0519)
		quantity,       // "how many?" amount picker modal (numeric field + -/+ steppers): drop / sell / transfer
		revive,         // "You have died" window: a movable, non-closable prompt with the single Revive action
		resurrect_offer, // "<caster> offers to raise you": the dead player's Yes/No, with its own lapse countdown
		shop,           // the in-game Shop window (opened by the server's shop_open; tabs from the shop's capabilities)
		shop_buy,       // dev harness: the shop window opened on its Buy tab (scrollable wares + the buy-back slot)
		shop_sell,      // dev harness: the shop window opened on its Sell tab (drag a bag item in to sell)
		shop_confirm,   // the shop's Yes/No confirm modal (sell / buy-back), spawned - never registry-opened
		spell_book,     // dev preview: a scrollable list of the baked effects; click one to arm + cast it (.claude/design/effects.md)
		mailbox,        // the Mailbox window a mailbox object opens (server-owned: object_dialog_open / _end)
		skills,         // the Skills and Mastery window (HB-0487): Mastery and Skills tabs, opened from HUD action cell 3
		chat,           // the Chat dialog (HB-0561): Chat / Messages / Social, opened from HUD action cell 4
		mail_delete_confirm, // the mailbox's "delete this letter? its attachments go back" Yes/No (HB-0605), spawned
		path_choice,    // the path NPC's choice window (HB-0629): opened locally by the path_choice offering
		profession_learn_confirm,   // the trainer's "learn <profession> for N gold?" Yes/No (HB-0645)
		profession_unlearn_confirm, // the Professions tab's "forget <profession>?" Yes/No (HB-0645)
		cooking_station, // the cooking station's window (HB-0661): opened by the server's object_dialog_open
		object_editor,   // the debug Object Editor (HB-0755, was the HB-0680 shadow editor): DEF_CLAUDE_TESTING tool
		tile_editor, // the debug Tile Editor (HB-0753 / HB-0754): DEF_CLAUDE_TESTING authoring tool
		tile_clear_confirm, // its "clear every override?" Yes/No (HB-0753 / HB-0754)
		footprint_clear_confirm, // the Object Editor's "clear every footprint override?" Yes/No (HB-0755)
		grass_look,      // the debug grass look menu (HB-0823): DEF_CLAUDE_TESTING authoring tool
		grass_look_discard_confirm, // its "drop the unsaved changes?" Yes/No on picking another preset (HB-0823)
		alchemy,         // the alchemy cauldron (HB-0834): opened by the server's alchemy_open on a bowl use
		warehouse,       // the warehouse (HB-0896): opened by the server's warehouse_open at Howard; Character / Shared tabs
		warehouse_expand_confirm, // its "add N slots for <price>?" Yes/No (HB-0896), registry-opened
	};

	// A short stable name for logs / diagnostics only - NOT user-facing text (that lives in lang.json).
	[[nodiscard]] constexpr std::string_view dialog_id_name(dialog_id id)
	{
		switch (id)
		{
		case dialog_id::inventory:
			return "inventory";
		case dialog_id::character_sheet:
			return "character_sheet";
		case dialog_id::minimap:
			return "minimap";
		case dialog_id::big_map:
			return "big_map";
		case dialog_id::settings:
			return "settings";
		case dialog_id::settings_confirm:
			return "settings_confirm";
		case dialog_id::entering:
			return "entering";
		case dialog_id::connection_lost:
			return "connection_lost";
		case dialog_id::drop_confirm:
			return "drop_confirm";
		case dialog_id::citizenship_confirm:
			return "citizenship_confirm";
		case dialog_id::engagement_confirm:
			return "engagement_confirm";
		case dialog_id::quantity:
			return "quantity";
		case dialog_id::revive:
			return "revive";
		case dialog_id::resurrect_offer:
			return "resurrect_offer";
		case dialog_id::shop:
			return "shop";
		case dialog_id::shop_buy:
			return "shop_buy";
		case dialog_id::shop_sell:
			return "shop_sell";
		case dialog_id::shop_confirm:
			return "shop_confirm";
		case dialog_id::spell_book:
			return "spell_book";
		case dialog_id::mailbox:
			return "mailbox";
		case dialog_id::skills:
			return "skills";
		case dialog_id::chat:
			return "chat";
		case dialog_id::mail_delete_confirm:
			return "mail_delete_confirm";
		case dialog_id::path_choice:
			return "path_choice";
		case dialog_id::profession_learn_confirm:
			return "profession_learn_confirm";
		case dialog_id::profession_unlearn_confirm:
			return "profession_unlearn_confirm";
		case dialog_id::cooking_station:
			return "cooking_station";
		case dialog_id::object_editor:
			return "object_editor";
		case dialog_id::tile_editor:
			return "tile_editor";
		case dialog_id::tile_clear_confirm:
			return "tile_clear_confirm";
		case dialog_id::footprint_clear_confirm:
			return "footprint_clear_confirm";
		case dialog_id::grass_look:
			return "grass_look";
		case dialog_id::grass_look_discard_confirm:
			return "grass_look_discard_confirm";
		case dialog_id::alchemy:
			return "alchemy";
		case dialog_id::warehouse:
			return "warehouse";
		case dialog_id::warehouse_expand_confirm:
			return "warehouse_expand_confirm";
		default:
			return "unknown";
		}
	}

} // namespace hb::client
