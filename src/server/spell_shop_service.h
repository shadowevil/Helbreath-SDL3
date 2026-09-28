#pragma once

#include "shared/db/database.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	class spell_service;

	// spell_shops / spell_shop_spells arrived as world.db 0118 (.claude/design/plans/completed/magic-shop.md sect. 6) and are
	// now carried by the code-first world schema. There is deliberately no schema-number constant here any more:
	// under Schemata the migration history numbers DATA, not structure, so load() probes for the table itself.

	// One spell shop (world.db spell_shops). An NPC links to it through an npc_offerings row with
	// kind = offering_kind::spell_shop and spell_shop_id = this id.
	struct spell_shop_definition
	{
		int id = 0;
		std::string internal_name; // authoring/logs only - the book's title is client chrome
	};

	// One spell a spell shop lists (world.db spell_shop_spells). Price and for-sale live on the spell itself
	// (spells.learn_cost / spells.buyable) - a per-shop price override would be a future column.
	struct spell_shop_listing
	{
		int id = 0;
		int spell_shop_id = 0;
		int spell_id = 0;
		int sort_order = 0;
	};

	// Loads the spell shop authoring tables from world.db and answers the spell shop handlers' lookups. The
	// read-only definition layer, shaped like shop_service; which spell shop a session has open lives on the
	// world_runtime session.
	class spell_shop_service
	{
	public:
		// Loads both tables whole and buckets the listings under their shop ids, dropping (with a warning) any
		// listing whose shop or spell is unknown - so a listing that survives load always names a real spell.
		// Needs the spell catalog loaded first. Returns false only on a hard failure; empty tables are fine, and
		// a world.db whose spell_shops table cannot be read at all loads nothing and logs an error.
		[[nodiscard]] bool load(hb::shared::db::database& world, const spell_service& spells);

		[[nodiscard]] const spell_shop_definition* shop_of(int spell_shop_id) const;
		// the shop's listing in authored sort_order (empty for an unknown shop)
		[[nodiscard]] const std::vector<spell_shop_listing>& spells_of(int spell_shop_id) const;
		// whether this shop lists this spell (false for an unknown shop or spell)
		[[nodiscard]] bool sells(int spell_shop_id, int spell_id) const;

	private:
		std::unordered_map<int, spell_shop_definition> m_shops;                // by spell shop id
		std::unordered_map<int, std::vector<spell_shop_listing>> m_listings;  // by spell_shop_id, by sort_order
	};

} // namespace hb::server
