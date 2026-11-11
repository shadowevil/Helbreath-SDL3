#include "player_renderer.h"

#include "appearance_colors.h"
#include "asset_archives.h"
#include "client_config.h"
#include "item_art.h"     // tint_for - a worn piece's tint (HB-0475)
#include "item_glows.h"   // the worn glow's authored colour and pulse (HB-0869)
#include "item_catalog.h" // model_group_prefix - where an item's worn sheets live
#include "renderer.h"

#include "shared/game/animation_table.h"
#include "shared/game/animation.h"     // direction_count (skip placeholder equipment sheets)
#include "shared/game/entity_action.h" // entity_action_count (player hair indexing)
#include "shared/game/item.h"          // equip_position (the worn-layer order)

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace hb::client
{

	namespace game = hb::shared::game;

	// a colour channel's ceiling: a glow light brighter than one tint saturates here (HB-0870)
	constexpr double max_light_channel = 255.0;
	// the spill: the silhouette re-laid at growing offsets in eight directions, each ring fainter (HB-0870)
	constexpr int glow_spill_rings = 3;
	constexpr double diagonal_unit = 0.70710678; // a diagonal step of the same length as an axis step
	constexpr std::array<std::array<double, 2>, 8> glow_spill_directions{{{1.0, 0.0},
	                                                                    {diagonal_unit, diagonal_unit},
	                                                                    {0.0, 1.0},
	                                                                    {-diagonal_unit, diagonal_unit},
	                                                                    {-1.0, 0.0},
	                                                                    {-diagonal_unit, -diagonal_unit},
	                                                                    {0.0, -1.0},
	                                                                    {diagonal_unit, -diagonal_unit}}};

	player_renderer::player_renderer(renderer& target, const asset_archives& archives)
		: m_target(target), m_archives(archives)
	{
		load_layer_rules();
	}

	// Back-to-front over-body order: clothing and armour first, then the hands; an unlisted slot takes default_rank.
	int player_renderer::equip_layer_rank(int equip_position) const
	{
		const auto found = m_rules.equip_rank.find(equip_position);
		return found != m_rules.equip_rank.end() ? found->second : m_rules.default_rank;
	}

	void player_renderer::load_layer_rules()
	{
		const std::vector<std::uint8_t> bytes = m_archives.read_data(layer_rules_path);
		if (bytes.empty())
		{
			log::error("player_renderer: no {} in the archive set - worn gear layers without rules", layer_rules_path);
			return;
		}
		try
		{
			const nlohmann::json doc = client_config::parse_with_comments(bytes.begin(), bytes.end());
			const std::map<std::string, cape_depth, std::less<>> depth_names{
				{"behind_body", cape_depth::behind_body},
				{"frontmost", cape_depth::frontmost},
				{"over_head", cape_depth::over_head}};
			layer_rules rules;
			const auto& depths = doc.at("cape_depth_by_facing");
			const auto& run_depths = doc.at("cape_depth_on_run_by_facing");
			const auto& weapons = doc.at("weapon_behind_by_facing");
			if (depths.size() != game::direction_count || run_depths.size() != game::direction_count ||
			    weapons.size() != game::direction_count)
			{
				log::error("player_renderer: {} needs {} facings per table", layer_rules_path, game::direction_count);
				return;
			}
			for (std::size_t facing = 0; facing < game::direction_count; ++facing)
			{
				const auto named = depth_names.find(depths[facing].get<std::string>());
				const auto named_run = depth_names.find(run_depths[facing].get<std::string>());
				if (named == depth_names.end() || named_run == depth_names.end())
				{
					log::error("player_renderer: {} unknown cape depth at facing {}", layer_rules_path, facing);
					return;
				}
				rules.cape_depth_by_facing[facing] = named->second;
				rules.cape_depth_on_run_by_facing[facing] = named_run->second;
				rules.weapon_behind_by_facing[facing] = weapons[facing].get<bool>();
			}
			rules.cape_frontmost_rank = doc.at("cape_rank").at("frontmost").get<int>();
			rules.cape_over_head_rank = doc.at("cape_rank").at("over_head").get<int>();
			rules.default_rank = doc.at("default_rank").get<int>();
			for (const auto& [position, rank] : doc.at("equip_rank").items())
			{
				rules.equip_rank[std::stoi(position)] = rank.get<int>();
			}
			m_rules = std::move(rules);
		}
		catch (const std::exception& error)
		{
			log::error("player_renderer: {} parse failed: {}", layer_rules_path, error.what());
		}
	}

	bool player_renderer::is_cape(const equipped_visual& piece)
	{
		return static_cast<game::equip_position>(piece.equip_position) == game::equip_position::back;
	}

	bool player_renderer::is_weapon(const equipped_visual& piece)
	{
		const auto pos = static_cast<game::equip_position>(piece.equip_position);
		return pos == game::equip_position::right_hand || pos == game::equip_position::two_hand ||
		       pos == game::equip_position::bow;
	}

	bool player_renderer::piece_behind_body(const equipped_visual& piece, std::uint8_t facing, bool running) const
	{
		return (is_cape(piece) && cape_behind_body(facing, running)) || (is_weapon(piece) && weapon_behind_body(facing));
	}

	std::size_t player_renderer::hair_slot(sex_set& set, const game::appearance& look, std::size_t action)
	{
		const std::size_t roster = game::animations().hair_style_count;
		const std::size_t loaded_styles = set.hair.slot_count() / game::entity_action_count;
		std::size_t styles = roster;
		if (roster > loaded_styles)
		{
			if (!set.hair_overflow_logged)
			{
				log::warning("player_renderer: {} hair styles cached but the sheets hold {}; wrapping to the loaded ones",
				             roster, loaded_styles);
				set.hair_overflow_logged = true;
			}
			styles = std::max<std::size_t>(loaded_styles, 1);
		}
		return (look.hair_style % styles) * game::entity_action_count + action;
	}

	// Multiplying by the appearance tint is what makes this a SELF-composite: it adds the pixel actually drawn.
	color player_renderer::modulated(const color& layer_tint, const color& modulate)
	{
		constexpr int full = 255;
		return color{static_cast<std::uint8_t>((static_cast<int>(layer_tint.r) * modulate.r) / full),
		             static_cast<std::uint8_t>((static_cast<int>(layer_tint.g) * modulate.g) / full),
		             static_cast<std::uint8_t>((static_cast<int>(layer_tint.b) * modulate.b) / full),
		             modulate.a};
	}

	void player_renderer::ensure_loaded(std::uint8_t sex)
	{
		sex_set& set = m_sets[sex % game::appearance_sex_count];
		if (set.loaded)
		{
			return;
		}
		const bool female = (sex % game::appearance_sex_count) == player_female_sex;
		const std::string_view body_prefix = female ? player_body_group_female : player_body_group_male;
		static_cast<void>(set.body.load_group(m_target, m_archives, body_prefix));
		static_cast<void>(
			set.underwear.load_group(m_target, m_archives, female ? underwear_group_female : underwear_group_male));
		static_cast<void>(set.hair.load_group(m_target, m_archives, female ? hair_group_female : hair_group_male));
		// hair sheets are style-major; a roster larger than the group is clamped (and warned) in hair_slot
		if (set.hair.slot_count() % game::entity_action_count != 0)
		{
			log::warning("player_renderer: {} holds {} hair sheets, not a whole number of {}-action styles",
			             female ? hair_group_female : hair_group_male, set.hair.slot_count(), game::entity_action_count);
		}
		// the body shadows project from the SAME body group, so they index by the same (action, frame)
		static_cast<void>(set.body_shadow.load(m_archives, body_prefix));
		set.loaded = true;
	}

	void player_renderer::draw_shadow(const game::entity& subject, int x, int y, shadow_mode mode,
	                                  const shadow_projection& projection)
	{
		if (mode == shadow_mode::off)
		{
			return;
		}
		const game::appearance& look = subject.look();
		ensure_loaded(look.sex);
		sex_set& set = m_sets[look.sex % game::appearance_sex_count];
		const auto action = static_cast<std::size_t>(subject.action());
		const std::size_t frame = subject.animation_frame();
		set.body_shadow.draw(m_target, mode, action, frame, x, y, projection);
	}

	void player_renderer::draw_silhouette(const game::entity& subject, std::span<const equipped_visual> worn,
	                                      int x, int y, const color& tint, tint_blend blend)
	{
		draw_pose_silhouette(subject.look(), subject.action(), subject.animation_frame(), worn, x, y, tint, blend);
	}

	const shadow_caster::contact_shape* player_renderer::ground_contact(const game::entity& subject, bool lying)
	{
		const game::appearance& look = subject.look();
		ensure_loaded(look.sex);
		const sex_set& set = m_sets[look.sex % game::appearance_sex_count];
		if (lying)
		{
			return set.body_shadow.contact_shape_of(static_cast<std::size_t>(subject.action()), subject.animation_frame(),
			                                        shadow_caster::contact_extent::whole_body);
		}
		return set.body_shadow.contact_shape_of(subject.rest_action(), subject.rest_frame(),
		                                        shadow_caster::contact_extent::feet);
	}

	void player_renderer::draw_pose_silhouette(const game::appearance& look, std::uint8_t action_id,
	                                           std::size_t frame, std::span<const equipped_visual> worn, int x, int y,
	                                           const color& tint, tint_blend blend)
	{
		ensure_loaded(look.sex);
		sex_set& set = m_sets[look.sex % game::appearance_sex_count];
		set.body_shadow.draw_silhouette(m_target, static_cast<std::size_t>(action_id), frame, x, y, tint, blend);
		stamp_worn(look, action_id, frame, worn, x, y, tint, blend);
	}

	void player_renderer::stamp_worn(const game::appearance& look, std::uint8_t action_id, std::size_t frame,
	                                 std::span<const equipped_visual> worn, int x, int y, const color& tint,
	                                 tint_blend blend)
	{
		// flat-tinted stamps give the same coverage in any order, so every piece is stamped, hidden or not
		if (worn.empty())
		{
			return;
		}
		const std::size_t item_sprite = worn_item_sprite(look, action_id);
		for (const equipped_visual& piece : worn)
		{
			stamp_worn_piece(piece, item_sprite, frame, x, y, tint, blend);
		}
	}

	bool player_renderer::sprite_crown(const game::appearance& look, std::uint8_t action_id, std::size_t frame,
	                                   int& crown_y)
	{
		ensure_loaded(look.sex);
		sex_set& set = m_sets[look.sex % game::appearance_sex_count];
		const auto action = static_cast<std::size_t>(action_id);
		sprite* const body = set.body.find(action);
		if (body == nullptr || frame >= body->get_frame_count())
		{
			return false;
		}
		crown_y = body->get_frame(frame).pivot_y;
		// the standing frame relates the two: there the body's top is the skull's
		constexpr auto standing = static_cast<std::size_t>(game::entity_action::stand_peace);
		constexpr std::size_t standing_frame = 0;
		sprite* const stand_body = set.body.find(standing);
		const sprite& hair = set.hair[hair_slot(set, look, action)];
		const sprite& stand_hair = set.hair[hair_slot(set, look, standing)];
		const auto drawn = [](const sprite& sheet, std::size_t index)
		{
			return index < sheet.get_frame_count() && sheet.get_frame(index).height > 0;
		};
		if (stand_body != nullptr && drawn(*stand_body, standing_frame) && drawn(hair, frame)
		    && drawn(stand_hair, standing_frame))
		{
			const int hair_rise =
				stand_body->get_frame(standing_frame).pivot_y - stand_hair.get_frame(standing_frame).pivot_y;
			crown_y = hair.get_frame(frame).pivot_y + hair_rise;
		}
		return true;
	}

	void player_renderer::draw_hair(const game::appearance& look, std::uint8_t action_id, std::size_t frame, int x,
	                                int y, std::uint8_t alpha, const color* modulate)
	{
		ensure_loaded(look.sex);
		sex_set& set = m_sets[look.sex % game::appearance_sex_count];
		const auto action = static_cast<std::size_t>(action_id);
		const color tint = appearance::tints_for(look).hair;
		sprite& hair = set.hair[hair_slot(set, look, action)];
		hair.draw_tinted(m_target, frame, x, y, color{tint.r, tint.g, tint.b, alpha});
		if (modulate != nullptr)
		{
			hair.draw_tinted_additive(m_target, frame, x, y, modulated(tint, *modulate));
		}
	}

	template <typename blit_fn>
	void player_renderer::draw_character_layers(sex_set& set, std::size_t action, const game::appearance& look,
	                                            const blit_fn& blit)
	{
		const appearance::appearance_tints tints = appearance::tints_for(look);
		blit(set.body[action], tints.skin);
		blit(set.underwear[action], tints.underwear);
		blit(set.hair[hair_slot(set, look, action)], tints.hair);
	}

	void player_renderer::draw_faded_layers(sex_set& set, std::size_t action, const game::appearance& look,
	                                        std::size_t frame, int x, int y, std::uint8_t alpha, tinted_blit blit)
	{
		draw_character_layers(set, action, look, [&](sprite& layer, const color& tint)
		                      { (layer.*blit)(m_target, frame, x, y, color{tint.r, tint.g, tint.b, alpha}); });
	}

	void player_renderer::draw(const game::entity& subject, int x, int y)
	{
		const game::appearance& look = subject.look();
		ensure_loaded(look.sex);
		sex_set& set = m_sets[look.sex % game::appearance_sex_count];

		const auto action = static_cast<std::size_t>(subject.action());
		const std::size_t frame = subject.animation_frame();
		draw_character_layers(set, action, look, [&](sprite& layer, const color& tint)
		                      { layer.draw_tinted(m_target, frame, x, y, tint); });
	}

	void player_renderer::draw_with_alpha(const game::entity& subject, int x, int y, std::uint8_t alpha)
	{
		const game::appearance& look = subject.look();
		ensure_loaded(look.sex);
		sex_set& set = m_sets[look.sex % game::appearance_sex_count];

		const auto action = static_cast<std::size_t>(subject.action());
		const std::size_t frame = subject.animation_frame();
		// the fade rides each layer's alpha (255 reproduces draw())
		draw_faded_layers(set, action, look, frame, x, y, alpha, &sprite::draw_tinted);
	}

	sprite_collection* player_renderer::equipment_pak(const std::string& model)
	{
		if (model.empty())
		{
			return nullptr;
		}
		const auto found = m_equipment_paks.find(model);
		if (found != m_equipment_paks.end())
		{
			return found->second.get(); // may be nullptr (a model with no pak, cached so we never retry)
		}
		auto pak = std::make_unique<sprite_collection>(model);
		// pixels kept on the CPU: a tinted piece (HB-0475) recolors its frames from them
		const bool ok = pak->load_group(m_target, m_archives, std::string(item_catalog::model_group_prefix) + model, 0,
		                                false, sprite_collection::native_render_density, ui_smoothing::never, true);
		sprite_collection* raw = ok ? pak.get() : nullptr;
		m_equipment_paks.emplace(model, ok ? std::move(pak) : nullptr);
		return raw;
	}

	void player_renderer::draw_worn_piece(const equipped_visual& piece, std::size_t item_sprite, std::size_t frame,
	                                      int x, int y, std::uint8_t alpha, const color* modulate)
	{
		sprite_collection* pak = equipment_pak(piece.model);
		if (pak == nullptr || item_sprite >= pak->slot_count())
		{
			return;
		}
		sprite& sheet = (*pak)[item_sprite];
		// a placeholder slot (a single tiny frame) means this action has no art for the piece - skip it
		if (sheet.get_frame_count() < game::direction_count)
		{
			return;
		}
		// HB-0475: a tinted piece draws its recolored frame (the same blend as its icons; no mask = the whole piece)
		sprite* art = &sheet;
		std::size_t art_frame = frame;
		if (const std::optional<appearance::palette_tint> tint = item_art::tint_for(piece.display_id, piece.color); tint.has_value())
		{
			if (sprite* tinted = sheet.recolored(m_target, frame, sheet, sprite::no_mask, *tint); tinted != nullptr)
			{
				art = tinted;
				art_frame = 0;
			}
		}
		if (alpha == entity_opaque_alpha)
		{
			art->draw(m_target, art_frame, x, y);
		}
		else
		{
			art->draw_tinted(m_target, art_frame, x, y, untinted_fade(alpha));
		}
		if (modulate != nullptr)
		{
			// right after this piece, so the next piece's opaque blit covers it; deliberately not scaled by alpha
			art->draw_tinted_additive(m_target, art_frame, x, y, *modulate);
		}
		// HB-0858: the special item's pulse, the piece's own frame again additive; a fading corpse does not glow
		if (alpha == entity_opaque_alpha)
		{
			// the glow's colour and pulse are authored (items.hba data/item_glows.json); no entry, no glow
			if (const item_glows::item_glow* glow = item_glows::find(piece.glow); glow != nullptr)
			{
				art->draw_tinted_additive(m_target, art_frame, x, y, item_glows::sprite_tint_now(*glow));
				// HB-0870: its light is the piece's own footprint, queued for the light layer at this same blit point
				queue_worn_glow_light(piece, item_sprite, frame, x, y);
			}
		}
	}

	void player_renderer::queue_worn_glow_light(const equipped_visual& piece, const game::appearance& look,
	                                            std::uint8_t action_id, std::size_t frame, int x, int y)
	{
		queue_worn_glow_light(piece, worn_item_sprite(look, action_id), frame, x, y);
	}

	void player_renderer::queue_worn_glow_light(const equipped_visual& piece, std::size_t item_sprite, std::size_t frame,
	                                            int x, int y)
	{
		const item_glows::item_glow* glow = item_glows::find(piece.glow);
		if (!m_queue_glow_light || glow == nullptr || !glow->light.present)
		{
			return;
		}
		// no pak, or a placeholder slot for this action, has no footprint
		sprite_collection* pak = equipment_pak(piece.model);
		if (pak == nullptr || item_sprite >= pak->slot_count() || (*pak)[item_sprite].get_frame_count() < game::direction_count)
		{
			return;
		}
		if (shadow_caster* silhouette = equipment_silhouette(piece.model); silhouette != nullptr)
		{
			m_glow_lights.push_back({silhouette, glow, item_sprite, frame, x + m_glow_light_x_shift, y, is_weapon(piece)});
		}
	}

	void player_renderer::worn_glow_light_foot(std::size_t index, int& x, int& y) const
	{
		x = m_glow_lights[index].x;
		y = m_glow_lights[index].y;
	}

	void player_renderer::draw_worn_glow_light(std::size_t index)
	{
		// the whole footprint takes one flat tint, so the silhouette brightens together as the pulse rises and falls
		const glow_light_piece& lit = m_glow_lights[index];
		const item_glows::glow_light& light = lit.glow->light;
		double strength = static_cast<double>(light.intensity);
		if (light.follows_pulse)
		{
			strength *= item_glows::pulse_fraction_now(lit.glow->pulse);
		}
		const auto tint_of = [&](double amount)
		{
			const auto channel = [amount](std::uint8_t c)
			{ return static_cast<std::uint8_t>(std::clamp(c * amount, 0.0, max_light_channel)); };
			return color{channel(light.tint.r), channel(light.tint.g), channel(light.tint.b), entity_opaque_alpha};
		};
		// a weapon's core reads stronger; `strength` itself stays the base so the spill (its reach) does not grow
		const double core_strength = lit.weapon ? strength * static_cast<double>(light.weapon_intensity) : strength;
		lit.silhouette->draw_silhouette(m_target, lit.sheet, lit.frame, lit.x, lit.y, tint_of(core_strength),
		                                tint_blend::additive);
		if (light.spill_spread <= 0 || light.spill_intensity <= 0.0f)
		{
			return;
		}
		// ring r (1 nearest) carries (rings - r + 1) of the weights' sum, split over the directions that overlap there
		constexpr double weight_sum = glow_spill_rings * (glow_spill_rings + 1) / 2.0;
		const double per_copy_base =
			strength * static_cast<double>(light.spill_intensity) / static_cast<double>(glow_spill_directions.size());
		for (int ring = 1; ring <= glow_spill_rings; ++ring)
		{
			const double reach = static_cast<double>(light.spill_spread) * ring / glow_spill_rings;
			const color ring_tint = tint_of(per_copy_base * (glow_spill_rings - ring + 1) / weight_sum);
			for (const std::array<double, 2>& direction : glow_spill_directions)
			{
				lit.silhouette->draw_silhouette(m_target, lit.sheet, lit.frame,
				                                lit.x + static_cast<int>(std::lround(direction[0] * reach)),
				                                lit.y + static_cast<int>(std::lround(direction[1] * reach)), ring_tint,
				                                tint_blend::additive);
			}
		}
	}

	std::vector<const equipped_visual*> player_renderer::over_body_order(std::span<const equipped_visual> worn,
	                                                                     std::uint8_t facing, bool running) const
	{
		const auto piece_rank = [this, facing, running](const equipped_visual& p)
		{ return is_cape(p) ? cape_over_body_rank(facing, running) : equip_layer_rank(p.equip_position); };
		std::vector<const equipped_visual*> order;
		order.reserve(worn.size());
		for (const equipped_visual& piece : worn)
		{
			if (piece_behind_body(piece, facing, running))
			{
				continue; // hidden behind the body for this facing - already drawn under
			}
			order.push_back(&piece);
		}
		std::sort(order.begin(), order.end(), [&](const equipped_visual* a, const equipped_visual* b)
		          { return piece_rank(*a) < piece_rank(*b); });
		return order;
	}

	shadow_caster* player_renderer::equipment_silhouette(const std::string& model)
	{
		if (model.empty())
		{
			return nullptr;
		}
		const auto found = m_equipment_silhouettes.find(model);
		if (found != m_equipment_silhouettes.end())
		{
			return found->second.get(); // may be nullptr (no art for this model, cached so we never retry)
		}
		// the pak's own group keeps the pak's indexing, so a piece is stamped by the (sheet, frame) it is drawn by
		auto caster = std::make_unique<shadow_caster>();
		const bool ok = caster->load(m_archives, std::string(item_catalog::model_group_prefix) + model);
		shadow_caster* raw = ok ? caster.get() : nullptr;
		m_equipment_silhouettes.emplace(model, ok ? std::move(caster) : nullptr);
		return raw;
	}

	void player_renderer::stamp_worn_piece(const equipped_visual& piece, std::size_t item_sprite,
	                                       std::size_t frame, int x, int y, const color& tint,
	                                       tint_blend blend)
	{
		// every rejection mirrors draw_worn_piece, using the pak's placeholder test as the draw does
		sprite_collection* pak = equipment_pak(piece.model);
		if (pak == nullptr || item_sprite >= pak->slot_count())
		{
			return;
		}
		if ((*pak)[item_sprite].get_frame_count() < game::direction_count)
		{
			return;
		}
		shadow_caster* silhouette = equipment_silhouette(piece.model);
		if (silhouette == nullptr)
		{
			return;
		}
		// the same (x, y) draw_worn_piece blits at; the bake keeps each frame's own pivot
		silhouette->draw_silhouette(m_target, item_sprite, frame, x, y, tint, blend);
	}

	std::size_t player_renderer::worn_item_sprite(const game::appearance& look, std::uint8_t action_id) const
	{
		const int sex = look.sex % game::appearance_sex_count;
		const auto action = static_cast<std::size_t>(action_id);
		// the model paks lay out male actions first, then female, so the slot is action + sex * action count
		return action + (sex == player_female_sex ? static_cast<std::size_t>(game::entity_action_count) : 0u);
	}

	void player_renderer::draw_equipment_under_body(const game::appearance& look,
	                                                std::span<const equipped_visual> worn, std::uint8_t action_id,
	                                                std::size_t frame, int x, int y, std::uint8_t facing,
	                                                std::uint8_t alpha)
	{
		if (worn.empty())
		{
			return;
		}
		const bool running = is_running(action_id);
		if (!any_behind_body(facing, running))
		{
			return; // nothing hides behind the body at this facing
		}
		const std::size_t item_sprite = worn_item_sprite(look, action_id);
		for (const equipped_visual& piece : worn)
		{
			if (piece_behind_body(piece, facing, running))
			{
				draw_worn_piece(piece, item_sprite, frame, x, y, alpha);
			}
		}
	}

	void player_renderer::draw_equipment(const game::appearance& look, std::span<const equipped_visual> worn,
	                                     std::uint8_t action_id, std::size_t frame, int x, int y,
	                                     std::uint8_t facing, std::uint8_t alpha)
	{
		if (worn.empty())
		{
			return;
		}
		const bool running = is_running(action_id);
		const std::size_t item_sprite = worn_item_sprite(look, action_id);
		for (const equipped_visual* piece : over_body_order(worn, facing, running))
		{
			draw_worn_piece(*piece, item_sprite, frame, x, y, alpha);
		}
	}

	void player_renderer::draw_ghost(const game::appearance& look, std::uint8_t action_id, std::size_t frame,
	                                 int x, int y, std::uint8_t alpha)
	{
		ensure_loaded(look.sex);
		sex_set& set = m_sets[look.sex % game::appearance_sex_count];
		const auto action = static_cast<std::size_t>(action_id);
		// additive, so overlapping trail copies brighten and the whole fades as alpha drops
		draw_faded_layers(set, action, look, frame, x, y, alpha, &sprite::draw_tinted_additive);
	}

	void player_renderer::draw_self_composite(const game::entity& subject, int x, int y, std::uint8_t alpha,
	                                          const color& modulate)
	{
		const game::appearance& look = subject.look();
		ensure_loaded(look.sex);
		sex_set& set = m_sets[look.sex % game::appearance_sex_count];
		const auto action = static_cast<std::size_t>(subject.action());
		const std::size_t frame = subject.animation_frame();
		// per layer, not two loops: each layer's sheen must land before the layer above covers it
		draw_character_layers(set, action, look, [&](sprite& layer, const color& tint)
		{
			layer.draw_tinted(m_target, frame, x, y, color{tint.r, tint.g, tint.b, alpha});
			layer.draw_tinted_additive(m_target, frame, x, y, modulated(tint, modulate));
		});
	}

	void player_renderer::draw_equipment_self_composite(const game::appearance& look,
	                                                    std::span<const equipped_visual> worn,
	                                                    std::uint8_t action_id, std::size_t frame, int x, int y,
	                                                    std::uint8_t facing, std::uint8_t alpha,
	                                                    const color& modulate)
	{
		if (worn.empty())
		{
			return;
		}
		const bool running = is_running(action_id);
		// the same filter and rank order as draw_equipment (over_body_order is shared)
		const std::size_t item_sprite = worn_item_sprite(look, action_id);
		for (const equipped_visual* piece : over_body_order(worn, facing, running))
		{
			draw_worn_piece(*piece, item_sprite, frame, x, y, alpha, &modulate);
		}
	}

	void player_renderer::draw_equipment_under_body_self_composite(const game::appearance& look,
	                                                               std::span<const equipped_visual> worn,
	                                                               std::uint8_t action_id, std::size_t frame,
	                                                               int x, int y, std::uint8_t facing,
	                                                               std::uint8_t alpha, const color& modulate)
	{
		if (worn.empty())
		{
			return;
		}
		const bool running = is_running(action_id);
		if (!any_behind_body(facing, running))
		{
			return; // nothing hides behind the body at this facing
		}
		// the body's opaque blit then wipes the sheen it covers; only the sliver poking past it keeps one
		const std::size_t item_sprite = worn_item_sprite(look, action_id);
		for (const equipped_visual& piece : worn)
		{
			if (piece_behind_body(piece, facing, running))
			{
				draw_worn_piece(piece, item_sprite, frame, x, y, alpha, &modulate);
			}
		}
	}

} // namespace hb::client
