#pragma once

#include "server/scripts/script_api.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>

// THE SHARED SIDE OF THE SIX CREATURE MODIFIERS (HB-0406, user 2026-10-07: "All creatures, should be able to be
// spawned with a modifier of 50% normal and rest divided up between the modifiers"): which creatures may take one,
// the subtitle every modifier shows, the damage and experience arithmetic, and the two shapes the pairs share - the
// absorbing pair (warded, armored) and the poisoning pair (poisonous, venomous).

namespace hb::server::scripts
{

	// The colour all modifier labels use, matching the client UI kit's gold_title (232,196,122).
	static constexpr subtitle_colour modifier_label_gold = {.r = 232, .g = 196, .b = 122};

	// The numbers every modifier's settings share.
	struct modifier_limits
	{
		static constexpr int default_weight = 1; // equal weights: the modifiers split the chosen share evenly
		static constexpr int min_weight = 0;     // 0 = never picked
		static constexpr int max_weight = 1000;
		static constexpr int percent_whole = 100;
		static constexpr int max_absorb_percent = 90; // 1999 capped an absorb at 90 (Game.cpp:16973)
		static constexpr int max_experience_bonus_percent = 500;
		static constexpr int min_damage = 1; // a blow that landed is never worn down to a zero blow
		static constexpr int min_poison_max_damage_per_tick = 1;
		static constexpr int max_poison_max_damage_per_tick = 1000;
		static constexpr int min_poison_duration_ms = 1000;
		static constexpr int max_poison_duration_ms = 600'000;
		static constexpr int no_chance = 0;
	};

	// The `aura` setting every modifier's settings share (user 2026-10-08: "make sure it's configured to be setting
	// status effects/visual auras"): the internal name of a visual-only status (hb_world status_effects) the creature
	// carries from spawn until it dies, drawn by the client; empty = none. A settings struct derives from this and
	// adds `aura_setting::field` to its table.
	struct aura_setting
	{
		std::string aura;
		// Whether set_aura's refusal was already warned of: one warning per script, not one per creature.
		mutable bool refusal_logged = false;

		static constexpr std::size_t max_aura_length = 64;
		static constexpr auto field = text("aura", &aura_setting::aura, max_aura_length);
	};

	// The subtitle key every modifier's `localization` block names, and the text a default file ships with.
	inline constexpr std::string_view modifier_subtitle_key = "subtitle";
	[[nodiscard]] localization_block modifier_subtitle_text(std::string_view text);

	// Whether a creature type may take a modifier: a monster of the enemy faction that hunts, and no keeper. That
	// leaves out the town people (invulnerable or interactable), the guards (a town faction or neutral), the cats and
	// rabbits (neutral wildlife), the crops and crusade structures (neutral) and the dummies (they do not hunt).
	[[nodiscard]] bool modifier_may_target(const creature_template& creature);

	// A damage scaled by a percent, never below min_damage while the damage was above 0.
	[[nodiscard]] int scale_damage(int damage, int percent);
	// Experience raised by a bonus percent (0 = no change).
	[[nodiscard]] std::uint64_t raise_experience(std::uint64_t experience, int bonus_percent);

	// The base of the six: one subtitle line and the settings' aura, set as the creature appears. A derived modifier overrides `spawned` for
	// anything else it does at that moment and `subscribe_more` for the hooks it adds.
	class labelled_modifier : public entity_modifier_script
	{
	public:
		void initialize(hook_subscriptions& hooks) override;

	protected:
		labelled_modifier(subtitle_colour colour, const aura_setting& aura) : m_colour(colour), m_aura(aura) {}
		virtual void spawned([[maybe_unused]] hook_creature_after_spawn& hook) {}
		// False for a modifier whose line comes from elsewhere (berserk: the client names it from the status).
		[[nodiscard]] virtual bool shows_subtitle() const { return true; }
		virtual void subscribe_more([[maybe_unused]] hook_subscriptions& hooks) {}

	private:
		hook_flow handle_after_spawn(hook_creature_after_spawn& hook);
		// Puts the settings' aura on the creature; a refusal is warned of once per script.
		void set_aura(const hook_context& context) const;

		subtitle_colour m_colour;
		const aura_setting& m_aura;
	};

	// WARDED AND ARMORED (1999 special abilities 4 and 3, Game.cpp:16945-16982): a creature that takes a share off
	// one kind of damage. The share is rolled once per creature in [absorb_min_percent, absorb_max_percent] (1999:
	// 20 + dice(1,60), capped at 90) and kept through a reboot; the experience bonus is the share itself (1999
	// added exp * share).
	struct absorbing_settings : aura_setting
	{
		int weight = modifier_limits::default_weight;
		int absorb_min_percent = default_absorb_min_percent;
		int absorb_max_percent = default_absorb_max_percent;
		int experience_follows_absorption = 1; // 1 = the experience grows by the share absorbed (1999); 0 = it does not

		static constexpr int default_absorb_min_percent = 21; // 1999: 20 + dice(1,60) is 21 to 80
		static constexpr int default_absorb_max_percent = 80;
		static constexpr int min_absorb_percent = 1;
		static constexpr int max_flag = 1;

		static constexpr auto fields = std::tuple{
			whole_number("weight", &absorbing_settings::weight, modifier_limits::min_weight,
		                 modifier_limits::max_weight),
			whole_number("absorb_min_percent", &absorbing_settings::absorb_min_percent, min_absorb_percent,
		                 modifier_limits::max_absorb_percent),
			whole_number("absorb_max_percent", &absorbing_settings::absorb_max_percent, min_absorb_percent,
		                 modifier_limits::max_absorb_percent),
			whole_number("experience_follows_absorption", &absorbing_settings::experience_follows_absorption, 0,
		                 max_flag),
			aura_setting::field};

		// The roll's range must hold at least one share.
		[[nodiscard]] bool check(std::string& fault) const;
	};

	class absorbing_modifier : public labelled_modifier
	{
	public:
		[[nodiscard]] nlohmann::json save_state() const override;
		[[nodiscard]] bool load_state(const nlohmann::json& state) override;
		// The share this creature absorbs now (0 until rolled).
		[[nodiscard]] int absorbed_percent() const { return m_absorbed_percent; }

	protected:
		using absorbs_delivery = bool (*)(delivery_kind);
		absorbing_modifier(subtitle_colour colour, const absorbing_settings& settings, absorbs_delivery absorbs)
			: labelled_modifier(colour, settings), m_settings(settings), m_absorbs(absorbs)
		{
		}
		void spawned(hook_creature_after_spawn& hook) override;
		void subscribe_more(hook_subscriptions& hooks) override;

	private:
		hook_flow handle_on_hit(hook_creature_on_hit& hook);
		hook_flow handle_on_death(hook_creature_on_death& hook);

		static constexpr std::string_view state_key = "absorbed_percent";

		const absorbing_settings& m_settings;
		absorbs_delivery m_absorbs = nullptr;
		int m_absorbed_percent = 0;
	};

	// POISONOUS AND VENOMOUS (1999 special abilities 5 and 6, Game.cpp:54256-54269): a creature that poisons. In 1999
	// level 15 (5) or 40 (6) poisoned the victim of its blow, as a dice(1,level) hit every 12 s at the 1999 hit
	// points. This game has 4.5 times those hit points and a poison ticks every second, so the magnitudes default to
	// the 1999 mean per twelve seconds, scaled and rounded: 15 -> 3, 40 -> 8. The experience bonus is the 1999 one
	// (+15% for 5, +20% for 6).
	struct poisoning_settings : aura_setting
	{
		int weight = modifier_limits::default_weight;
		int poison_max_damage_per_tick = 0; // rolled each tick from 1 to this value; every 1000ms
		int poison_duration_ms = default_poison_duration_ms;
		int chance_percent = modifier_limits::percent_whole; // 1999 poisoned every time (unless resisted)
		int experience_bonus_percent = 0;

		static constexpr int default_poison_duration_ms = 10'000;

		static constexpr auto fields = std::tuple{
			whole_number("weight", &poisoning_settings::weight, modifier_limits::min_weight,
		                 modifier_limits::max_weight),
			whole_number("poison_max_damage_per_tick", &poisoning_settings::poison_max_damage_per_tick,
		                 modifier_limits::min_poison_max_damage_per_tick, modifier_limits::max_poison_max_damage_per_tick),
			whole_number("poison_duration_ms", &poisoning_settings::poison_duration_ms,
		                 modifier_limits::min_poison_duration_ms, modifier_limits::max_poison_duration_ms),
			whole_number("chance_percent", &poisoning_settings::chance_percent, modifier_limits::no_chance,
		                 modifier_limits::percent_whole),
			whole_number("experience_bonus_percent", &poisoning_settings::experience_bonus_percent, 0,
		                 modifier_limits::max_experience_bonus_percent),
			aura_setting::field};

		poisoning_settings(int magnitude, int bonus_percent)
			: poison_max_damage_per_tick(magnitude), experience_bonus_percent(bonus_percent)
		{
		}
	};

	class poisoning_modifier : public labelled_modifier
	{
	protected:
		poisoning_modifier(subtitle_colour colour, const poisoning_settings& settings)
			: labelled_modifier(colour, settings), m_settings(settings)
		{
		}
		void subscribe_more(hook_subscriptions& hooks) override;
		// Rolls the chance, then puts the poison on `target_id`, credited to this creature.
		void poison(const hook_context& context, std::uint32_t target_id) const;

		static constexpr std::string_view poison_status_name = "poison"; // hb_world status_effects.internal_name

	private:
		hook_flow handle_on_death(hook_creature_on_death& hook);

		const poisoning_settings& m_settings;
	};

} // namespace hb::server::scripts
