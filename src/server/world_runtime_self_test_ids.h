#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

// HB-0667: the self-test fixture id registry. A fixture id names ONE fixture (an item with its effect, row and
// gameobject type sharing the number is one fixture). Every id is listed in `all`; a duplicate fails the build,
// and src/tools/scripts/check_self_test_fixture_ids.py (run by world_self_test_verify.py) fails a literal id left
// in a self-test or an entry missing from `all`. A new self-test takes the next free number here.
namespace hb::server::self_test_ids
{
	inline constexpr std::int64_t guards_staff = 990'643;
	inline constexpr std::int64_t guards_pendant_id = 990'436;
	inline constexpr std::int64_t guards_other_map_id = 997'007;
	inline constexpr std::int64_t professions_pick = 990'645;
	inline constexpr std::int64_t professions_gem = 990'672;
	inline constexpr std::int64_t professions_ore = 990'673;
	inline constexpr std::int64_t stations_kit = 990'660;
	inline constexpr std::int64_t stations_plain_item = 990'661;
	inline constexpr std::int64_t cooking_raw_item = 990'662;
	inline constexpr std::int64_t cooking_cooked_item = 990'663;
	inline constexpr std::int64_t cooking_recipe = 990'664;
	inline constexpr std::int64_t stations_gated_kit = 990'680;
	inline constexpr std::int64_t main_elvine_cape_id = 990'301;
	inline constexpr std::int64_t main_aresden_cape_id = 990'302;
	inline constexpr std::int64_t main_old_arrows_id = 990'303;
	inline constexpr std::int64_t main_new_arrows_id = 990'304;
	inline constexpr std::int64_t main_odd_ammo_id = 990'305;
	inline constexpr std::int64_t main_test_bow_id = 990'306;
	inline constexpr std::int64_t main_bound_item_id = 990'307;
	inline constexpr std::int64_t main_on_equip_cape_id = 990'308;
	inline constexpr std::int64_t main_pooled_id = 950'601;
	inline constexpr std::int64_t main_tie_low_id = 950'700;
	inline constexpr std::int64_t main_tie_high_id = 950'701;
	inline constexpr std::int64_t main_newest_id = 950'702;
	inline constexpr std::int64_t main_other_sale_id = 950'703;
	inline constexpr std::int64_t main_unheld_item_id = 999'999;
	inline constexpr std::int64_t main_mana_save_effect_id = 908'443;
	inline constexpr std::int64_t main_ring_id = 990'001;
	inline constexpr std::int64_t main_suit_id = 990'002;
	inline constexpr std::int64_t main_helm_id = 990'003;
	inline constexpr std::int64_t main_boots_id = 990'004;
	inline constexpr std::int64_t main_necklace_id = 990'005;
	inline constexpr std::int64_t main_cure_id = 990'006;
	inline constexpr std::int64_t affix_paths_blade_id = 908'410;
	inline constexpr std::int64_t affix_paths_sharp_effect_id = 908'450;
	inline constexpr std::int64_t affix_paths_venom_blade_id = 908'411;
	inline constexpr std::int64_t affix_paths_bow_like_id = 908'412;
	inline constexpr std::int64_t affix_paths_venom_effect_id = 908'451;
	inline constexpr std::int64_t affix_paths_chest_id = 908'415;
	inline constexpr std::int64_t affix_paths_sturdy_id = 908'414;
	inline constexpr std::int64_t affix_paths_sturdy_effect_id = 908'453;
	inline constexpr std::int64_t affix_paths_stacking_id = 908'413;
	inline constexpr std::int64_t affix_paths_gone_effect_id = 908'452;
	inline constexpr std::int64_t alchemy_bowl_item_id = 990'834;
	inline constexpr std::int64_t alchemy_herb_a_id = 990'835;
	inline constexpr std::int64_t alchemy_herb_b_id = 990'836;
	inline constexpr std::int64_t alchemy_herb_c_id = 990'837;
	inline constexpr std::int64_t alchemy_potion_id = 990'838;
	inline constexpr std::int64_t alchemy_note_item_id = 990'839;
	inline constexpr std::int64_t alchemy_starter_recipe_id = 990'840;
	inline constexpr std::int64_t alchemy_discover_recipe_id = 990'841;
	inline constexpr std::int64_t alchemy_note_recipe_id = 990'842;
	inline constexpr std::int64_t alchemy_hard_recipe_id = 990'843;
	inline constexpr std::int64_t alchemy_second_note_row_id = 990'844;
	inline constexpr std::int64_t alchemy_far_row_id = 990'845;
	inline constexpr std::int64_t alchemy_trainer_creature_id = 990'850;
	inline constexpr std::int64_t alchemy_late_starter_recipe_id = 990'851;
	inline constexpr std::int64_t alchemy_rejuvenate_item_id = 990'852;
	inline constexpr std::int64_t alchemy_unfreeze_item_id = 990'853;
	inline constexpr std::int64_t alchemy_ward_item_id = 990'854;
	inline constexpr std::int64_t cast_on_attack_cast_effect_id = 990'141;
	inline constexpr std::int64_t cast_on_attack_bonus_effect_id = 990'142;
	inline constexpr std::int64_t cast_on_attack_cast_ring_item_id = 990'143;
	inline constexpr std::int64_t cast_on_attack_sword_item_id = 990'144;
	inline constexpr std::int64_t cast_on_attack_missing_effect_id = 990'199;
	inline constexpr std::int64_t combat_stats_ring_item_id = 977'001;
	inline constexpr std::int64_t combat_stats_helm_item_id = 977'002;
	inline constexpr std::int64_t combat_stats_shield_item_id = 977'003;
	inline constexpr std::int64_t combat_stats_sure_shield_item_id = 977'004;
	inline constexpr std::int64_t combat_stats_chest_item_id = 977'005;
	inline constexpr std::int64_t combat_stats_hit_effect_id = 977'101;
	inline constexpr std::int64_t combat_stats_defense_effect_id = 977'102;
	inline constexpr std::int64_t combat_stats_dodge_effect_id = 977'103;
	inline constexpr std::int64_t combat_stats_block_effect_id = 977'104;
	inline constexpr std::int64_t combat_stats_ring_row_id = 977'201;
	inline constexpr std::int64_t combat_stats_bag_ring_row_id = 977'202;
	inline constexpr std::int64_t combat_stats_helm_row_id = 977'203;
	inline constexpr std::int64_t combat_stats_shield_row_id = 977'204;
	inline constexpr std::int64_t combat_stats_chest_row_id = 977'205;
	inline constexpr std::int64_t combat_stats_evasion_effect_id = 908'460;
	inline constexpr std::int64_t combat_stats_absorption_effect_id = 908'461;
	inline constexpr std::int64_t drops_test_creature_id = 987'501;
	inline constexpr std::int64_t drops_secondary_list = 987'502;
	inline constexpr std::int64_t dyes_dye_effect_id = 997'000;
	inline constexpr std::int64_t dyes_clear_effect_id = 997'001;
	inline constexpr std::int64_t dyes_cape_item_id = 997'002;
	inline constexpr std::int64_t dyes_ring_item_id = 997'003;
	inline constexpr std::int64_t dyes_minted_row_id_floor = 913'000;
	inline constexpr std::int64_t dyes_sellable_cape_id = 997'004;
	inline constexpr std::int64_t fishing_rod_item_id = 990'715;
	inline constexpr std::int64_t fishing_pole_row_id = 990'716;
	inline constexpr std::int64_t fishing_cheap_fish_id = 990'717;
	inline constexpr std::int64_t fishing_middle_fish_id = 990'718;
	inline constexpr std::int64_t fishing_dear_fish_id = 990'719;
	inline constexpr std::int64_t fishing_golden_stack_row_id = 990'720;
	inline constexpr std::int64_t fishing_picked_plant_id = 990'818;
	inline constexpr std::int64_t groundwork_b_armor_id = 997'005;
	inline constexpr std::int64_t groundwork_b_potion_id = 997'006;
	inline constexpr std::int64_t groundwork_b_heal_effect_id = 990'101;
	inline constexpr std::int64_t groundwork_b_row_less_map = 987'654;
	inline constexpr std::int64_t herbs_pure_map_id = 990'817;
	inline constexpr std::int64_t herbs_herb_type = 990'815;
	inline constexpr std::int64_t herbs_weapon_item_id = 990'816;
	inline constexpr std::int64_t item_commands_blade_id = 908'400;
	inline constexpr std::int64_t item_commands_storeless_id = 908'401;
	inline constexpr std::int64_t item_commands_sharp_effect_id = 908'440;
	inline constexpr std::int64_t item_commands_plate_effect_id = 908'441;
	inline constexpr std::int64_t item_commands_poisonous_effect_id = 908'445;
	inline constexpr std::int64_t item_commands_agile_effect_id = 908'446;
	inline constexpr std::int64_t item_commands_ancient_effect_id = 908'447;
	inline constexpr std::int64_t item_commands_bow_id = 908'403;
	inline constexpr std::int64_t item_commands_keen_blade_id = 908'402;
	inline constexpr std::int64_t item_commands_keen_effect_id = 908'442;
	inline constexpr std::int64_t item_requirements_sword_item_id = 990'775;
	inline constexpr std::int64_t item_requirements_armor_item_id = 990'776;
	inline constexpr std::int64_t item_requirements_bow_item_id = 990'777;
	inline constexpr std::int64_t item_uiid_whole_id = 990'981;
	inline constexpr std::int64_t item_uiid_stack_id = 990'982;
	inline constexpr std::int64_t item_uiid_joined_id = 990'983;
	inline constexpr std::int64_t item_uiid_trinket_id = 990'984;
	inline constexpr std::int64_t ledger_arrows_id = 990'871;
	inline constexpr std::int64_t ledger_living_created = 900'000;
	inline constexpr std::int64_t ledger_arrows_id_2 = 990'889;
	inline constexpr std::int64_t ledger_turn_id = 990'875;
	inline constexpr std::int64_t mail_sword_id = 990'601;
	inline constexpr std::int64_t mail_arrow_id = 990'602;
	inline constexpr std::int64_t mail_soulbound_id = 990'603;
	inline constexpr std::int64_t mail_account_bound_id = 990'604;
	inline constexpr std::int64_t mail_mail_effect_id = 908'444;
	inline constexpr std::int64_t mana_recovery_body_row_id = 919'101;
	inline constexpr std::int64_t mana_recovery_helm_row_id = 919'102;
	inline constexpr std::int64_t mana_recovery_boots_row_id = 919'103;
	inline constexpr std::int64_t mana_recovery_shield_row_id = 919'104;
	inline constexpr std::int64_t provenance_sword_id = 997'008;
	inline constexpr std::int64_t provenance_trinket_id = 997'009;
	inline constexpr std::int64_t provenance_gem_id = 997'010;
	inline constexpr std::int64_t provenance_arrows_id = 997'011;
	inline constexpr std::int64_t refusals_ore_id = 997'012;
	inline constexpr std::int64_t refusals_trinket_id = 990'846;
	inline constexpr std::int64_t rocks_pure_map_id = 990'677;
	inline constexpr std::int64_t rocks_rock_type = 990'676;
	inline constexpr std::int64_t script_hooks_armor_id = 990'401;
	inline constexpr std::int64_t script_hooks_potion_id = 990'402;
	inline constexpr std::int64_t script_hooks_heal_effect_id = 990'411;
	inline constexpr std::int64_t small_sweep_row_id_floor = 914'000;
	inline constexpr std::int64_t small_sweep_letter_floor = 914'500;
	inline constexpr std::int64_t small_sweep_sword_id = 991'411;
	inline constexpr std::int64_t small_sweep_arrows_id = 991'412;
	inline constexpr std::int64_t social_filler_character_base = 990'000;
	inline constexpr std::int64_t special_items_strike_row_id = 918'101;
	inline constexpr std::int64_t special_items_second_strike_row_id = 918'102;
	inline constexpr std::int64_t special_items_plate_row_id = 918'103;
	inline constexpr std::int64_t special_items_blood_row_id = 918'105;
	inline constexpr std::int64_t special_items_storm_row_id = 918'106;
	inline constexpr std::int64_t special_items_sword_row_id = 918'107;
	inline constexpr std::int64_t special_items_durable_row_id = 918'108;
	inline constexpr std::int64_t stat_absorb_fire_row_id = 919'701;
	inline constexpr std::int64_t stat_absorb_fire_second_row_id = 919'702;
	inline constexpr std::int64_t stat_absorb_magic_row_id = 919'703;
	inline constexpr std::int64_t stat_absorb_pendant_row_id = 919'704;
	inline constexpr std::int64_t stat_absorb_second_pendant_row_id = 919'705;
	inline constexpr std::int64_t statistics_character = 979'401;
	inline constexpr std::int64_t statistics_broken_character = 979'406;
	inline constexpr std::int64_t statistics_unreadable_character = 979'405;
	inline constexpr std::int64_t statistics_reused_character = 979'407;
	inline constexpr std::int64_t statistics_live_character = 979'402;
	inline constexpr std::int64_t statistics_gone_character = 979'403;
	inline constexpr std::int64_t statistics_character_id = 979'404;
	inline constexpr std::int64_t statistics_potion_id = 990'794;
	inline constexpr std::int64_t statistics_heal_effect_id = 990'795;
	inline constexpr std::int64_t statistics_character_2 = 979'408;
	inline constexpr std::int64_t statistics_unreadable_character_2 = 979'409;
	inline constexpr std::int64_t statistics_character_id_2 = 979'410;
	inline constexpr std::int64_t swings_sword_item_id = 990'163;
	inline constexpr std::int64_t trees_hatchet_id = 990'750;
	inline constexpr std::int64_t trees_war_axe_id = 990'751;
	inline constexpr std::int64_t trees_log_id = 990'752;
	inline constexpr std::int64_t warehouse_offering_id = 990'896;
	inline constexpr std::int64_t warehouse_sword_id = 990'961;
	inline constexpr std::int64_t warehouse_arrows_id = 990'962;
	inline constexpr std::int64_t warehouse_ore_id = 990'963;
	inline constexpr std::int64_t warehouse_offering_id_2 = 990'897;
	inline constexpr std::int64_t warehouse_sword_id_2 = 990'971;
	inline constexpr std::int64_t warehouse_arrows_id_2 = 990'972;
	inline constexpr std::int64_t chat_links_linked_item_id = 998'440; // HB-0844

	inline constexpr std::array all{
		guards_staff,
		guards_pendant_id,
		guards_other_map_id,
		professions_pick,
		professions_gem,
		professions_ore,
		stations_kit,
		stations_plain_item,
		cooking_raw_item,
		cooking_cooked_item,
		cooking_recipe,
		stations_gated_kit,
		main_elvine_cape_id,
		main_aresden_cape_id,
		main_old_arrows_id,
		main_new_arrows_id,
		main_odd_ammo_id,
		main_test_bow_id,
		main_bound_item_id,
		main_on_equip_cape_id,
		main_pooled_id,
		main_tie_low_id,
		main_tie_high_id,
		main_newest_id,
		main_other_sale_id,
		main_unheld_item_id,
		main_mana_save_effect_id,
		main_ring_id,
		main_suit_id,
		main_helm_id,
		main_boots_id,
		main_necklace_id,
		main_cure_id,
		affix_paths_blade_id,
		affix_paths_sharp_effect_id,
		affix_paths_venom_blade_id,
		affix_paths_bow_like_id,
		affix_paths_venom_effect_id,
		affix_paths_chest_id,
		affix_paths_sturdy_id,
		affix_paths_sturdy_effect_id,
		affix_paths_stacking_id,
		affix_paths_gone_effect_id,
		alchemy_bowl_item_id,
		alchemy_herb_a_id,
		alchemy_herb_b_id,
		alchemy_herb_c_id,
		alchemy_potion_id,
		alchemy_note_item_id,
		alchemy_starter_recipe_id,
		alchemy_discover_recipe_id,
		alchemy_note_recipe_id,
		alchemy_hard_recipe_id,
		alchemy_second_note_row_id,
		alchemy_far_row_id,
		alchemy_trainer_creature_id,
		alchemy_late_starter_recipe_id,
		alchemy_rejuvenate_item_id,
		alchemy_unfreeze_item_id,
		alchemy_ward_item_id,
		cast_on_attack_cast_effect_id,
		cast_on_attack_bonus_effect_id,
		cast_on_attack_cast_ring_item_id,
		cast_on_attack_sword_item_id,
		cast_on_attack_missing_effect_id,
		combat_stats_ring_item_id,
		combat_stats_helm_item_id,
		combat_stats_shield_item_id,
		combat_stats_sure_shield_item_id,
		combat_stats_chest_item_id,
		combat_stats_hit_effect_id,
		combat_stats_defense_effect_id,
		combat_stats_dodge_effect_id,
		combat_stats_block_effect_id,
		combat_stats_ring_row_id,
		combat_stats_bag_ring_row_id,
		combat_stats_helm_row_id,
		combat_stats_shield_row_id,
		combat_stats_chest_row_id,
		combat_stats_evasion_effect_id,
		combat_stats_absorption_effect_id,
		drops_test_creature_id,
		drops_secondary_list,
		dyes_dye_effect_id,
		dyes_clear_effect_id,
		dyes_cape_item_id,
		dyes_ring_item_id,
		dyes_minted_row_id_floor,
		dyes_sellable_cape_id,
		fishing_rod_item_id,
		fishing_pole_row_id,
		fishing_cheap_fish_id,
		fishing_middle_fish_id,
		fishing_dear_fish_id,
		fishing_golden_stack_row_id,
		fishing_picked_plant_id,
		groundwork_b_armor_id,
		groundwork_b_potion_id,
		groundwork_b_heal_effect_id,
		groundwork_b_row_less_map,
		herbs_pure_map_id,
		herbs_herb_type,
		herbs_weapon_item_id,
		item_commands_blade_id,
		item_commands_storeless_id,
		item_commands_sharp_effect_id,
		item_commands_plate_effect_id,
		item_commands_poisonous_effect_id,
		item_commands_agile_effect_id,
		item_commands_ancient_effect_id,
		item_commands_bow_id,
		item_commands_keen_blade_id,
		item_commands_keen_effect_id,
		item_requirements_sword_item_id,
		item_requirements_armor_item_id,
		item_requirements_bow_item_id,
		item_uiid_whole_id,
		item_uiid_stack_id,
		item_uiid_joined_id,
		item_uiid_trinket_id,
		ledger_arrows_id,
		ledger_living_created,
		ledger_arrows_id_2,
		ledger_turn_id,
		mail_sword_id,
		mail_arrow_id,
		mail_soulbound_id,
		mail_account_bound_id,
		mail_mail_effect_id,
		mana_recovery_body_row_id,
		mana_recovery_helm_row_id,
		mana_recovery_boots_row_id,
		mana_recovery_shield_row_id,
		provenance_sword_id,
		provenance_trinket_id,
		provenance_gem_id,
		provenance_arrows_id,
		refusals_ore_id,
		refusals_trinket_id,
		rocks_pure_map_id,
		rocks_rock_type,
		script_hooks_armor_id,
		script_hooks_potion_id,
		script_hooks_heal_effect_id,
		small_sweep_row_id_floor,
		small_sweep_letter_floor,
		small_sweep_sword_id,
		small_sweep_arrows_id,
		social_filler_character_base,
		special_items_strike_row_id,
		special_items_second_strike_row_id,
		special_items_plate_row_id,
		special_items_blood_row_id,
		special_items_storm_row_id,
		special_items_sword_row_id,
		special_items_durable_row_id,
		stat_absorb_fire_row_id,
		stat_absorb_fire_second_row_id,
		stat_absorb_magic_row_id,
		stat_absorb_pendant_row_id,
		stat_absorb_second_pendant_row_id,
		statistics_character,
		statistics_broken_character,
		statistics_unreadable_character,
		statistics_reused_character,
		statistics_live_character,
		statistics_gone_character,
		statistics_character_id,
		statistics_potion_id,
		statistics_heal_effect_id,
		statistics_character_2,
		statistics_unreadable_character_2,
		statistics_character_id_2,
		swings_sword_item_id,
		trees_hatchet_id,
		trees_war_axe_id,
		trees_log_id,
		warehouse_offering_id,
		warehouse_sword_id,
		warehouse_arrows_id,
		warehouse_ore_id,
		warehouse_offering_id_2,
		warehouse_sword_id_2,
		warehouse_arrows_id_2,
		chat_links_linked_item_id,
	};

	[[nodiscard]] constexpr bool all_distinct()
	{
		for (std::size_t i = 0; i < all.size(); ++i)
		{
			for (std::size_t j = i + 1; j < all.size(); ++j)
			{
				if (all[i] == all[j])
				{
					return false;
				}
			}
		}
		return true;
	}

	static_assert(all_distinct(), "two self-test fixtures share an id: give one a new number in world_runtime_self_test_ids.h");
}
