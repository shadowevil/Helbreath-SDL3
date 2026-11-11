#include "player_model_renderer.h"

#include "appearance_colors.h"
#include "item_art.h"

#include "shared/game/animation_table.h"
#include "shared/game/appearance.h"
#include "shared/game/direction.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace hb::client
{

	namespace game = hb::shared::game;

	player_model_renderer::player_model_renderer(renderer& target, const asset_archives& archives,
	                                             player_renderer& sprites)
		: m_target(target), m_archives(archives), m_sprites(sprites)
	{
	}

	void player_model_renderer::set_models_enabled(bool enabled)
	{
		m_enabled = enabled;
		if (!enabled)
		{
			m_bodies.clear(); // every draw goes back to the sprites at once, not a frame later
			m_drawn_cells = 0;
		}
	}

	player_model_library* player_model_renderer::library()
	{
		if (!m_loaded)
		{
			m_loaded = true;
			if (!m_library.load(m_archives) || !m_library.upload(m_target))
			{
				// a capability report, not a fault: the bodies draw as sprites
				log::info("player models unavailable here (no model or no Vulkan model path): bodies stay sprites");
				m_failed = true;
			}
		}
		return m_failed ? nullptr : &m_library;
	}

	const player_model_renderer::body_pose* player_model_renderer::find_body(const game::entity& subject) const
	{
		const auto found = std::ranges::find(m_bodies, &subject, [](const auto& entry) { return entry.first; });
		return found == m_bodies.end() ? nullptr : &found->second;
	}

	std::array<std::uint32_t, player_model_renderer::tint_key_colors> player_model_renderer::tint_key(
		const appearance::appearance_tints& tints)
	{
		const auto pack = [](const color& value)
		{
			return (static_cast<std::uint32_t>(value.r) << (channel_bits * 2)) |
			       (static_cast<std::uint32_t>(value.g) << channel_bits) | static_cast<std::uint32_t>(value.b);
		};
		return {pack(tints.skin), pack(tints.underwear), pack(tints.hair)};
	}

	std::uint64_t player_model_renderer::pack_tint(const std::optional<tint_recolor::tint_spec>& tint)
	{
		if (!tint.has_value())
		{
			return 0;
		}
		const auto channel = [](std::int16_t value) { return static_cast<std::uint64_t>(static_cast<std::uint16_t>(value)); };
		return tint_present_bit | (static_cast<std::uint64_t>(tint->mode) << tint_mode_shift)
		       | (channel(tint->r) << (tint_channel_bits * 2)) | (channel(tint->g) << tint_channel_bits) | channel(tint->b);
	}

	model_worn_piece player_model_renderer::worn_piece_of(std::size_t slot, const worn_key& key)
	{
		model_worn_piece piece;
		piece.display_id = key.display_id;
		piece.slot = static_cast<std::uint8_t>(slot);
		piece.tinted = (key.tint & tint_present_bit) != 0;
		if (piece.tinted)
		{
			const auto channel = [&key](std::uint32_t shift)
			{
				return static_cast<std::int16_t>(static_cast<std::uint16_t>((key.tint >> shift) & tint_channel_mask));
			};
			piece.tint.mode = static_cast<hb::shared::game::tint_blend>((key.tint >> tint_mode_shift) & tint_channel_mask);
			piece.tint.r = channel(tint_channel_bits * 2);
			piece.tint.g = channel(tint_channel_bits);
			piece.tint.b = channel(0);
		}
		return piece;
	}

	std::uint32_t player_model_renderer::worn_key_of(const prepared_body& body, model_sex sex, pose_key& out)
	{
		out.worn = {};
		std::uint32_t drawn = 0;
		for (std::size_t at = 0; at < body.worn.size() && at < max_worn_mask; ++at)
		{
			const equipped_visual& piece = body.worn[at];
			if (piece.equip_position < 0 || static_cast<std::size_t>(piece.equip_position) >= model_worn_slot_count
			    || piece.display_id < 0)
			{
				continue;
			}
			worn_key& entry = out.worn[static_cast<std::size_t>(piece.equip_position)];
			if (entry.present)
			{
				continue; // a second piece in a slot has no place in the cell: it stays a sprite
			}
			const auto display_id = static_cast<std::uint32_t>(piece.display_id);
			// asked once here (library resolve asks again per pose): a piece that does not load, fit or upload
			// is not a mesh, and so stays a sprite
			if (m_library.items().view(display_id, sex) == nullptr)
			{
				continue;
			}
			entry = worn_key{true, display_id, pack_tint(item_art::tint_for(piece.display_id, piece.color))};
			drawn |= 1U << at; // this very piece, not any piece of the same slot and display
		}
		return drawn;
	}

	std::size_t player_model_renderer::keep_sprite_worn(std::span<const equipped_visual> worn, std::uint32_t drawn)
	{
		if (drawn == 0)
		{
			return no_sprite_worn; // every piece is a sprite: the screen's own list stands
		}
		if (m_sprite_worn_used >= m_sprite_worn.size())
		{
			m_sprite_worn.emplace_back();
		}
		kept_worn& kept = m_sprite_worn[m_sprite_worn_used];
		kept.sprites.clear();
		kept.glowing.clear();
		for (std::size_t at = 0; at < worn.size(); ++at)
		{
			const bool mesh = at < max_worn_mask && (drawn & (1U << at)) != 0;
			if (!mesh)
			{
				kept.sprites.push_back(worn[at]);
			}
			else if (worn[at].glow != 0)
			{
				kept.glowing.push_back(worn[at]);
			}
		}
		return m_sprite_worn_used++;
	}

	std::span<const equipped_visual> player_model_renderer::sprite_worn_for(const game::entity& subject,
	                                                                        std::span<const equipped_visual> worn,
	                                                                        bool flat)
	{
		const body_pose* const found = find_body(subject);
		// a piece leaves the sprites only where the cell with its mesh is what this pass draws (cell_for, the same
		// test the body draw makes); any other pass keeps every piece as a sprite
		if (found == nullptr || found->sprite_worn == no_sprite_worn || cell_for(subject, flat) == nullptr)
		{
			return worn;
		}
		return m_sprite_worn[found->sprite_worn].sprites;
	}

	std::span<const equipped_visual> player_model_renderer::sprite_worn(const game::entity& subject,
	                                                                    std::span<const equipped_visual> worn)
	{
		return sprite_worn_for(subject, worn, false);
	}

	void player_model_renderer::queue_mesh_glow_lights(const game::entity& subject, int x, int y, std::uint8_t alpha)
	{
		const body_pose* const found = find_body(subject);
		if (alpha != entity_opaque_alpha || found == nullptr || found->sprite_worn == no_sprite_worn)
		{
			return; // a fading corpse does not glow, as the sprite path
		}
		// Only the light: the sprite's additive pulse (item_glows::sprite_tint_now) has no mesh counterpart yet. It
		// needs a per-overlay additive term in the fragment cbuffer and a pose_key term for the pulse, so it waits.
		for (const equipped_visual& piece : m_sprite_worn[found->sprite_worn].glowing)
		{
			m_sprites.queue_worn_glow_light(piece, subject.look(), subject.action(), subject.animation_frame(), x, y);
		}
	}

	void player_model_renderer::light_key(const prepared_body& body, const model_sex_config& config, pose_key& out)
	{
		out.light_directions.fill(0);
		out.light_shares.fill(0);
		if (config.px_per_metre <= 0.0f)
		{
			return;
		}
		// the world's lights through the camera's pitch alone: model metres x east, y up, z south (toward the viewer);
		// made only for a body some light reaches (most bodies, and every one by day, have none)
		std::optional<model_math::mat4> view;
		const float aim_px = model_light_aim_metres * config.px_per_metre;
		const auto quantize = [](float value, std::uint32_t steps)
		{
			return static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * static_cast<float>(steps)));
		};
		for (std::size_t index = 0; index < max_model_lights; ++index)
		{
			const body_light& light = body.lights[index];
			const std::array<float, light_axes> towards{light.offset_x, light.height - aim_px, light.offset_y};
			const float reach = std::hypot(towards[0], towards[1], towards[2]);
			// the share as the key holds it: a light too faint to keep a whole step is no light, so an effectively
			// unlit body keeps the all-zero key and shares its cell
			std::uint32_t share = 0;
			for (std::size_t axis = 0; axis < light_axes; ++axis)
			{
				share |= quantize(light.share[axis], channel_steps) << (channel_bits * axis);
			}
			if (reach < light_min_reach_px || share == 0)
			{
				continue;
			}
			if (!view)
			{
				view = model_view_rotation(model_camera{config.camera_pitch_degrees, 0.0f, config.px_per_metre});
			}
			std::uint32_t direction = 0;
			for (std::size_t axis = 0; axis < light_axes; ++axis)
			{
				const float turned = (view->at(axis, 0) * towards[0] + view->at(axis, 1) * towards[1]
				                      + view->at(axis, 2) * towards[2]) / reach;
				direction |= quantize((turned + signed_unit_offset) * signed_unit_half, light_direction_steps)
				             << (light_direction_bits * axis);
			}
			out.light_directions[index] = direction;
			out.light_shares[index] = share;
		}
	}

	void player_model_renderer::lights_of(const pose_key& key, model_draw& draw)
	{
		for (std::size_t index = 0; index < max_model_lights; ++index)
		{
			model_light& light = draw.lights[index];
			if (key.light_shares[index] == 0)
			{
				light = model_light{}; // no light: no share, so the shader keeps the fixed rig whole
				continue;
			}
			for (std::size_t axis = 0; axis < light_axes; ++axis)
			{
				const std::uint32_t direction =
					(key.light_directions[index] >> (light_direction_bits * axis)) & light_direction_steps;
				light.direction[axis] = static_cast<float>(direction) / static_cast<float>(light_direction_steps)
				                        / signed_unit_half - signed_unit_offset;
				const std::uint32_t share = (key.light_shares[index] >> (channel_bits * axis)) & channel_steps;
				light.share[axis] = static_cast<float>(share) / static_cast<float>(channel_steps);
			}
		}
	}

	player_model_renderer::body_clock& player_model_renderer::clock_for(std::uint32_t id, bool& fresh)
	{
		const auto found = std::ranges::find(m_clocks, id, &body_clock::id);
		fresh = found == m_clocks.end();
		if (!fresh)
		{
			return *found;
		}
		body_clock& made = m_clocks.emplace_back();
		made.id = id;
		return made;
	}

	float player_model_renderer::advanced(model_sex sex, const player_model::clip& clip, float time, bool loop,
	                                      float metres, float seconds) const
	{
		const float loop_metres = m_library.loop_metres(sex, clip.name);
		// a distance-driven loop: one loop per loop_metres of ground, so the feet keep to the floor at any speed
		const float step = loop && loop_metres > 0.0f ? metres / loop_metres * clip.duration_seconds : seconds;
		const float next = time + step;
		if (clip.duration_seconds <= 0.0f)
		{
			return 0.0f;
		}
		return loop ? std::fmod(next, clip.duration_seconds) : std::min(next, clip.duration_seconds);
	}

	void player_model_renderer::watch_footfalls(body_clock& clock, model_sex sex)
	{
		// the clip leading the pose: the outgoing one of a crossfade until its weight passes half
		const bool outgoing_leads = clock.from_clip != nullptr && clock.blend_seconds > 0.0f
		                            && clock.blend_elapsed / clock.blend_seconds < half_weight;
		const player_model::clip* const lead = outgoing_leads ? clock.from_clip : clock.clip;
		const float time = outgoing_leads ? clock.from_time : clock.time;
		const bool loop = outgoing_leads ? clock.from_loop : clock.loop;
		// the body's own clip is what makes it footfall-driven; the lead only times a touchdown
		const std::span<const float> own = contacts_cached(sex, clock.clip, clock.contacts_of_clip, clock.clip_contacts);
		const std::span<const float> contacts =
			!loop ? std::span<const float>{}
			      : outgoing_leads ? contacts_cached(sex, lead, clock.contacts_of_from, clock.from_contacts) : own;
		if (own.empty() || contacts.empty() || lead->duration_seconds <= 0.0f)
		{
			clock.contact_clip = nullptr;
			clock.pending_footfall = false; // no stale touchdown carried into the next gait
			return;
		}
		const float phase = std::fmod(time / lead->duration_seconds, 1.0f);
		if (clock.contact_clip == lead)
		{
			const float before = clock.contact_phase;
			// a phase that went round the loop crosses everything past `before` and up to `phase`
			const bool wrapped = phase < before;
			for (const float contact : contacts)
			{
				const bool crossed = wrapped ? contact > before || contact <= phase : contact > before && contact <= phase;
				if (crossed)
				{
					clock.pending_footfall = true;
				}
			}
		}
		// a clip taking the lead reads from where it stands, so a crossfade's switch fires nothing by itself
		clock.contact_clip = lead;
		clock.contact_phase = phase;
	}

	bool player_model_renderer::drives_footfalls(const game::entity& subject)
	{
		if (!m_enabled || m_failed)
		{
			return false;
		}
		const auto found = std::ranges::find(m_clocks, subject.id(), &body_clock::id);
		// a body whose clip has no contacts (an idle, or a clip the derivation found none for) keeps the sprite steps
		return found != m_clocks.end() && found->driven && found->seen == m_frame_serial
		       && !found->clip_contacts.empty();
	}

	bool player_model_renderer::take_footfall(const game::entity& subject)
	{
		if (!m_enabled || m_failed)
		{
			return false;
		}
		const auto found = std::ranges::find(m_clocks, subject.id(), &body_clock::id);
		if (found == m_clocks.end() || !found->driven || found->seen != m_frame_serial || found->clip_contacts.empty())
		{
			return false; // as drives_footfalls
		}
		return std::exchange(found->pending_footfall, false);
	}

	std::span<const float> player_model_renderer::contacts_cached(model_sex sex, const player_model::clip* clip,
	                                                              const player_model::clip*& cached_for,
	                                                              std::span<const float>& cached) const
	{
		if (cached_for != clip)
		{
			cached_for = clip;
			cached = clip != nullptr ? m_library.foot_contacts(sex, clip->name) : std::span<const float>{};
		}
		return cached;
	}

	float player_model_renderer::turned(float facing, float target, float max_step)
	{
		// the shortest way round, at most max_step this frame
		float delta = std::remainder(target - facing, full_turn_degrees);
		if (std::abs(delta) >= half_turn_degrees)
		{
			delta = half_turn_degrees; // a full about-face turns one fixed way, never flickering between the two
		}
		const float step = max_step <= 0.0f ? delta : std::clamp(delta, -max_step, max_step);
		const float next = std::fmod(facing + step + full_turn_degrees, full_turn_degrees);
		return next;
	}

	bool player_model_renderer::advance_body(const prepared_body& body, float frame_seconds, pose_key& out,
	                                         std::uint32_t& drawn_mask)
	{
		drawn_mask = 0;
		const game::entity& subject = *body.subject;
		const game::appearance& look = subject.look();
		const auto sex = static_cast<model_sex>(look.sex % model_sex_count);
		if (!m_library.ready(sex))
		{
			return false;
		}
		const auto action = static_cast<game::entity_action>(subject.action());
		// a herb pick's open frame hold loops the gather clip, where one is authored (else the pickup clip, as before)
		const std::string_view gather_name =
			action == game::entity_action::pickup && subject.frame_hold_open() ? m_library.gather_clip(sex)
			                                                                   : std::string_view();
		const bool gathering = !gather_name.empty();
		const std::string_view clip_name = gathering ? gather_name : m_library.clip_for(sex, action);
		const player_model::clip* clip = clip_name.empty() ? nullptr : m_library.model(sex)->find_clip(clip_name);
		const std::size_t action_index = static_cast<std::size_t>(subject.action());
		if (clip == nullptr || action_index >= game::entity_action_count)
		{
			// no clip for the action (pickup): the sprites draw it, and its clock waits (facing and pose resume
			// from where they were, crossfaded as the table says)
			const auto kept = std::ranges::find(m_clocks, subject.id(), &body_clock::id);
			const std::string_view gather_clip = m_library.gather_clip(sex);
			if (kept != m_clocks.end() && !gather_clip.empty() && kept->clip != nullptr && kept->clip->name == gather_clip)
			{
				// a herb pick ended with no pickup clip to rise in: the sprites stand the body up, and its clock starts
				// clean (not blending out of the stale stoop when the next action comes)
				m_clocks.erase(kept);
			}
			else if (kept != m_clocks.end())
			{
				kept->driven = false; // the sprites draw this action, so their steps time its feet
				kept->contact_clip = nullptr;
				kept->seen = m_frame_serial;
				kept->world_x = body.world_x;
				kept->world_y = body.world_y;
			}
			return false;
		}
		const game::action_timing& timing = game::animations().player[action_index];
		if (timing.frames_per_direction == 0)
		{
			return false;
		}
		const model_sex_config& config = m_library.config(sex);
		// a one-shot plays over its action: the action's progress 0..1 laid over the clip, as the sprite frames are
		const double progress = subject.animation_phase() / static_cast<double>(timing.frames_per_direction);
		// a herb pick's stand-up (its hold released) plays the pickup clip from its lowest point to the end over the
		// frames left, as the sprite's later frames rise; any other one-shot lays the action's whole progress over it
		// (only after the gather clip played: with none, the clip time stays continuous from the held frame)
		const std::string_view authored_gather = m_library.gather_clip(sex);
		const auto prior = std::ranges::find(m_clocks, subject.id(), &body_clock::id);
		const bool rising = subject.frame_hold_released() && prior != m_clocks.end()
		                    && (prior->gather_rise
		                        || (!authored_gather.empty() && prior->clip != nullptr && prior->clip->name == authored_gather));
		const float low_phase = m_library.pickup_low_phase(sex);
		const float one_shot_share =
			rising ? low_phase + (1.0f - low_phase) * static_cast<float>(subject.hold_release_progress())
			       : static_cast<float>(std::clamp(progress, 0.0, 1.0));
		const float one_shot_time = one_shot_share * clip->duration_seconds;
		const float target_facing = static_cast<float>(subject.facing() % model_direction_count)
		                            * model_degrees_per_direction;
		bool fresh = false;
		body_clock& clock = clock_for(subject.id(), fresh);
		// the ground covered since last frame along the facing, in the model's own metres: a teleport-sized jump,
		// and a correction back against the facing, cover none
		const double moved_x = fresh ? 0.0 : body.world_x - clock.world_x;
		const double moved_y = fresh ? 0.0 : body.world_y - clock.world_y;
		const game::tile_delta ahead =
			game::direction_delta(static_cast<game::direction>(subject.facing() % model_direction_count));
		const double ahead_length = std::hypot(static_cast<double>(ahead.dx), static_cast<double>(ahead.dy));
		const double along = ahead_length > 0.0 ? (moved_x * ahead.dx + moved_y * ahead.dy) / ahead_length
		                                        : std::hypot(moved_x, moved_y);
		const float metres = std::hypot(moved_x, moved_y) > max_stride_px || config.px_per_metre <= 0.0f
		                         ? 0.0f
		                         : static_cast<float>(std::max(0.0, along)) / config.px_per_metre;
		// the gather clip loops on the body's own clock from the hold's start, whatever the pickup action's timing
		const bool loops = gathering || timing.loops;
		if (fresh)
		{
			clock.action = subject.action();
			clock.clip = clip;
			clock.loop = loops;
			clock.time = loops ? 0.0f : one_shot_time;
			clock.facing_degrees = target_facing;
		}
		else if (clock.action != subject.action() || clock.clip != clip)
		{
			// a new action: crossfade from the one left behind where the table says so, else a hard cut
			const auto from_action = static_cast<game::entity_action>(clock.action);
			// into or out of the gather clip: the table's row if it has one, else a short blend (pickup -> pickup
			// rows would otherwise be a hard cut)
			const bool gather_edge = !authored_gather.empty()
			                         && (gathering || (clock.clip != nullptr && clock.clip->name == authored_gather));
			const float table_blend = m_library.blend_seconds(sex, from_action, action);
			const float blend = gather_edge && table_blend <= 0.0f ? gather_blend_seconds : table_blend;
			// mid-crossfade the pose is mostly the clip being left when the incoming weight is under half: that one
			// is the new crossfade's source, so the switch never pops
			const bool outgoing_leads = clock.from_clip != nullptr && clock.blend_seconds > 0.0f
			                            && clock.blend_elapsed / clock.blend_seconds < half_weight;
			const player_model::clip* const source = outgoing_leads ? clock.from_clip : clock.clip;
			const float source_time = outgoing_leads ? clock.from_time : clock.time;
			const bool source_loop = outgoing_leads ? clock.from_loop : clock.loop;
			const bool both_strides = m_library.loop_metres(sex, source->name) > 0.0f
			                          && m_library.loop_metres(sex, clip->name) > 0.0f;
			// walk <-> run carries the gait's phase: the share of the source loop in its gait cycles, laid on the
			// first cycle of the target's
			const float source_share = source->duration_seconds > 0.0f ? source_time / source->duration_seconds : 0.0f;
			const float gait_phase = std::fmod(source_share * m_library.loop_strides(sex, source->name), 1.0f);
			const float share = gait_phase / m_library.loop_strides(sex, clip->name);
			clock.from_clip = blend > 0.0f ? source : nullptr;
			clock.from_time = source_time;
			clock.from_loop = source_loop;
			clock.blend_elapsed = 0.0f;
			clock.blend_seconds = blend;
			clock.action = subject.action();
			clock.clip = clip;
			clock.loop = loops;
			// walk <-> run keeps the stride's phase, so the feet do not skip; an idle starts at its top, a one-shot
			// where its action stands
			clock.time = !loops ? one_shot_time : both_strides ? share * clip->duration_seconds : 0.0f;
		}
		else
		{
			clock.time = loops ? advanced(sex, *clip, clock.time, true, metres, frame_seconds) : one_shot_time;
		}
		if (clock.from_clip != nullptr)
		{
			clock.from_time = advanced(sex, *clock.from_clip, clock.from_time, clock.from_loop, metres, frame_seconds);
			clock.blend_elapsed += frame_seconds;
			if (clock.blend_elapsed >= clock.blend_seconds)
			{
				clock.from_clip = nullptr; // the crossfade is over
			}
		}
		clock.facing_degrees =
			turned(clock.facing_degrees, target_facing, config.turn_degrees_per_second * frame_seconds);
		clock.world_x = body.world_x;
		clock.world_y = body.world_y;
		clock.seen = m_frame_serial;
		clock.driven = true;
		clock.gather_rise = rising;
		watch_footfalls(clock, sex);

		const auto steps = [](float value, float per_unit)
		{
			return static_cast<std::uint32_t>(std::lround(std::max(0.0f, value) * per_unit));
		};
		out.sex = sex;
		out.clip = clip;
		out.time_step = steps(clock.time, pose_steps_per_second);
		out.loop = clock.loop;
		out.from_clip = clock.from_clip;
		out.from_step = clock.from_clip != nullptr ? steps(clock.from_time, pose_steps_per_second) : 0;
		out.from_loop = clock.from_loop;
		const float weight = clock.from_clip != nullptr && clock.blend_seconds > 0.0f
		                         ? std::clamp(clock.blend_elapsed / clock.blend_seconds, 0.0f, 1.0f)
		                         : 1.0f;
		out.weight_step = steps(weight, blend_weight_steps);
		out.facing_step = steps(clock.facing_degrees, facing_steps_per_degree)
		                  % static_cast<std::uint32_t>(full_turn_degrees * facing_steps_per_degree);
		out.tints = tint_key(appearance::tints_for(look));
		out.visible = m_library.worn_visibility(sex);
		out.hair_piece = m_library.hair_piece(sex, look.hair_style);
		drawn_mask = worn_key_of(body, sex, out);
		light_key(body, config, out);
		return true;
	}

	void player_model_renderer::prepare_frame(std::span<const prepared_body> bodies, bool output_composite)
	{
#ifdef DEF_CLAUDE_TESTING
		// the whole pre-pass's CPU time, written however it returns
		struct prepare_clock
		{
			frame_stats& stats;
			std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
			~prepare_clock()
			{
				stats.prepare_ms =
					std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
			}
		};
		const prepare_clock clock{m_stats};
#endif
		m_output_composite = output_composite;
		m_bodies.clear();
		m_pose_keys.clear();
		m_instances.clear();
		m_instance_worn.clear();
		m_sprite_worn_used = 0;
		m_pending_worn.clear();
		m_items_probe_count = 0;
		m_drawn_cells = 0;
#ifdef DEF_CLAUDE_TESTING
		m_stats = frame_stats{};
		m_hair_probes.clear();
		m_items_probes.clear();
		m_stats.bodies = bodies.size();
#endif
		// this frame's clock step, from the wall clock (the animation is a picture, not the simulation)
		const auto now = std::chrono::steady_clock::now();
		const float frame_seconds =
			m_has_last_prepare ? std::clamp(std::chrono::duration<float>(now - m_last_prepare).count(), 0.0f,
			                                max_frame_seconds)
			                   : 0.0f;
		m_last_prepare = now;
		m_has_last_prepare = true;
		++m_frame_serial;
		if (!m_enabled || bodies.empty() || library() == nullptr)
		{
			m_clocks.clear();
			return;
		}
		for (const prepared_body& body : bodies)
		{
			pose_key key{};
			std::uint32_t drawn_mask = 0;
			if (body.subject == nullptr || !advance_body(body, frame_seconds, key, drawn_mask))
			{
				continue;
			}
			const auto found = std::ranges::find(m_pose_keys, key);
			std::size_t pose = static_cast<std::size_t>(found - m_pose_keys.begin());
			if (found == m_pose_keys.end())
			{
				// no cap: the atlas adds pages for a crowd (a body never falls back for want of room)
				m_pose_keys.push_back(key);
				model_instance instance{};
				instance.sex = key.sex;
				instance.pose = model_clip_sample{key.clip->name,
				                                  static_cast<float>(key.time_step) / pose_steps_per_second, key.loop};
				if (key.from_clip != nullptr)
				{
					instance.blend_from = model_clip_sample{
						key.from_clip->name, static_cast<float>(key.from_step) / pose_steps_per_second, key.from_loop};
					instance.blend_weight = static_cast<float>(key.weight_step) / blend_weight_steps;
				}
				instance.facing_degrees = static_cast<float>(key.facing_step) / facing_steps_per_degree;
				instance.tints = appearance::tints_for(body.subject->look());
				instance.visible_submeshes = key.visible;
				instance.hair_piece = key.hair_piece;
				m_instances.push_back(instance); // posed once: its flat footprint reuses the palette (below)
				worn_list& list = m_instance_worn.emplace_back();
				for (std::size_t slot = 0; slot < key.worn.size(); ++slot)
				{
					if (key.worn[slot].present)
					{
						list.pieces[list.count++] = worn_piece_of(slot, key.worn[slot]);
					}
				}
			}
			const auto below_whole = [](double value)
			{
				return static_cast<float>(value - std::round(value));
			};
			body_pose prepared{key, pose, body.subject->id(), body.subject->action(), below_whole(body.world_x),
			                   below_whole(body.world_y)};
			// which pieces stay sprites is settled after resolve, once it is known which ones got an overlay
			m_pending_worn.push_back(pending_worn{body.subject, body.worn, drawn_mask, pose, m_items_probe_count});
#ifdef DEF_CLAUDE_TESTING
			items_probe& probe = m_items_probes.emplace_back();
			probe.id = body.subject->id();
			probe.pose = pose;
			for (const worn_key& piece : key.worn)
			{
				if (piece.present)
				{
					const item_model_info* const info = m_library.items().info(piece.display_id);
					probe.meshes.push_back({info != nullptr ? info->key : std::string(), piece.display_id});
				}
			}
			++m_items_probe_count;
#endif
			const auto known =
				std::ranges::find(m_bodies, body.subject, [](const auto& entry) { return entry.first; });
			if (known == m_bodies.end())
			{
				m_bodies.emplace_back(body.subject, prepared);
			}
			else
			{
				known->second = prepared; // a body offered twice keeps its last pose, as before
			}
		}
		// a body gone from view loses its clock: it starts fresh when it comes back
		std::erase_if(m_clocks, [this](const body_clock& clock) { return clock.seen != m_frame_serial; });
		// each instance borrows its pose's worn list, now that none moves
		for (std::size_t pose = 0; pose < m_instances.size(); ++pose)
		{
			m_instances[pose].worn = std::span<const model_worn_piece>(m_instance_worn[pose].pieces)
			                             .first(m_instance_worn[pose].count);
		}
		m_library.resolve(m_instances, m_pose_draws, m_sources);
		if (m_pose_draws.size() != m_instances.size())
		{
			m_bodies.clear(); // every instance was ready, so this is a fault: draw nothing from the atlas
			return;
		}
		// A piece is a sprite unless the library drew it: one it could not give an overlay (the list full) goes back to
		// the sprite list, so it is never drawn as neither; a mesh piece's glow light is queued only for drawn pieces.
		for (const pending_worn& pending : m_pending_worn)
		{
			const model_draw& draw = m_pose_draws[pending.pose];
			std::uint32_t drawn = pending.drawn;
			for (std::size_t at = 0; at < pending.worn.size() && at < max_worn_mask; ++at)
			{
				const std::uint32_t id_plus_one = static_cast<std::uint32_t>(pending.worn[at].display_id) + 1;
				const auto overlays = draw.overlay_span();
				if ((drawn & (1U << at)) != 0
				    && std::ranges::none_of(overlays, [id_plus_one](const model_overlay& overlay)
				                            { return overlay.item_display_id == id_plus_one; }))
				{
					drawn &= ~(1U << at);
				}
			}
			const auto known = std::ranges::find(m_bodies, pending.subject, [](const auto& entry) { return entry.first; });
			const std::size_t kept = keep_sprite_worn(pending.worn, drawn);
			if (known != m_bodies.end())
			{
				known->second.sprite_worn = kept;
			}
#ifdef DEF_CLAUDE_TESTING
			items_probe& probe = m_items_probes[pending.probe];
			for (const equipped_visual& piece : kept == no_sprite_worn
			                                        ? pending.worn
			                                        : std::span<const equipped_visual>(m_sprite_worn[kept].sprites))
			{
				probe.fallback.push_back(static_cast<std::uint32_t>(piece.display_id));
			}
#endif
		}
		// each pose's lit cell, then its flat footprint from the same palette (one pose sampled, not two)
		m_draws.clear();
		for (std::size_t pose = 0; pose < m_pose_draws.size(); ++pose)
		{
			model_draw& lit = m_pose_draws[pose];
			lights_of(m_pose_keys[pose], lit);
			m_draws.push_back(lit);
			model_draw flat = lit;
			flat.flat = true;
			m_draws.push_back(flat);
		}
		const std::span<const std::optional<model_head_top>> heads = m_library.head_tops();
		m_head_tops.assign(heads.begin(), heads.end());
		m_cells.resize(m_draws.size());
#ifdef DEF_CLAUDE_TESTING
		const auto render_started = std::chrono::steady_clock::now();
#endif
		m_drawn_cells = m_target.render_model_cells(m_draws, m_cells);
#ifdef DEF_CLAUDE_TESTING
		m_stats.atlas_render_ms =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - render_started).count();
		m_stats.cells = m_drawn_cells;
#endif
#ifdef DEF_CLAUDE_TESTING
		m_stats.poses = std::min(m_pose_keys.size(), m_drawn_cells / cells_per_pose);
		for (const auto& entry : m_bodies)
		{
			const bool drawn = entry.second.pose * cells_per_pose + 1 < m_drawn_cells;
			m_stats.modelled += drawn ? 1 : 0;
		}
		m_stats.sprite_fallbacks = m_stats.bodies - m_stats.modelled;
		for (items_probe& probe : m_items_probes)
		{
			probe.hidden_zones = probe.pose < m_pose_draws.size() ? m_pose_draws[probe.pose].hidden_zones : 0;
			probe.overlays = probe.pose < m_pose_draws.size() ? m_pose_draws[probe.pose].overlay_count : 0;
		}
		m_stats.morphed = static_cast<std::size_t>(std::ranges::count_if(
			m_pose_draws, [](const model_draw& draw)
			{ return std::ranges::any_of(draw.morph_weights, [](float weight) { return weight != 0.0f; }); }));
#endif
	}

	const model_cell* player_model_renderer::cell_for(const game::entity& subject, bool flat)
	{
		if (!m_enabled || m_drawn_cells == 0)
		{
			return nullptr;
		}
		const body_pose* const found = find_body(subject);
		if (found == nullptr)
		{
			return nullptr;
		}
		// the body it was prepared for, still in that action: a reused address or a switch since the pre-pass draws
		// as a sprite
		if (found->id != subject.id() || found->action != subject.action())
		{
			return nullptr;
		}
		const std::size_t index = found->pose * cells_per_pose + (flat ? 1 : 0);
		if (index >= m_drawn_cells || m_target.model_atlas(m_cells[index].page) == nullptr)
		{
			return nullptr;
		}
		return &m_cells[index];
	}

	bool player_model_renderer::composites_in_output(const game::entity& subject)
	{
		return cell_for(subject, false) != nullptr;
	}

	player_model_renderer::cell_place player_model_renderer::place_cell(const game::entity& subject,
	                                                                    const model_cell& cell, int x, int y) const
	{
		// At the body's unrounded place in every pass while it composites in output space (so the composite, the
		// stamps, the mask and the shadow agree); on whole px otherwise, beside the whole-px hair and gear of the
		// sprite pass.
		const body_pose* const body = m_output_composite ? find_body(subject) : nullptr;
		const float shift_x = body != nullptr ? body->shift_x : 0.0f;
		const float shift_y = body != nullptr ? body->shift_y : 0.0f;
		const float per_pixel = cell.texels_per_pixel;
		return cell_place{static_cast<float>(x) + shift_x - static_cast<float>(cell.anchor_x) / per_pixel,
		                  static_cast<float>(y) + shift_y - static_cast<float>(cell.anchor_y) / per_pixel, per_pixel};
	}

	void player_model_renderer::draw_cell(const game::entity& subject, const model_cell& cell, int x, int y,
	                                      const color& tint, tint_blend blend) const
	{
		// world px: the cell's texels at the output's resolution land 1:1 through the composite; anywhere else (the
		// stamps) the whole cell lands on its world-size box (scale-ok: a GPU render sized to the output, not art).
		const cell_place place = place_cell(subject, cell, x, y);
		m_target.draw_tinted_scaled_blend(*m_target.model_atlas(cell.page), cell.source, place.left, place.top,
		                                  static_cast<float>(cell.source.width) / place.texels_per_pixel,
		                                  static_cast<float>(cell.source.height) / place.texels_per_pixel, tint,
		                                  blend);
	}

	void player_model_renderer::draw_cell_shadow(const game::entity& subject, const model_cell& cell, int x, int y,
	                                             shadow_mode mode, const shadow_projection& projection) const
	{
		// The sprite band's projection (shadow_caster::draw) on the footprint cell: a texel h world px above the
		// ground line lands h * per_height along the projection, a texel below it (a foot toward the viewer) stays
		// where drawn. The ground line is the feet's anchor row. One cell serves every light, a lamp's claim included:
		// the lean is the quad's, never a render (scale-ok: a GPU render sized to the output, drawn at world size).
		const cell_place place = place_cell(subject, cell, x, y);
		const float per_pixel = place.texels_per_pixel;
		const texture& atlas = *m_target.model_atlas(cell.page);
		const float strength = std::clamp(projection.strength, 0.0f, 1.0f);
		const float left = place.left;
		const float right = left + static_cast<float>(cell.source.width) / per_pixel;
		const int band_rows = std::clamp(cell.anchor_y, 0, cell.source.height);
		const float base_y = place.top + static_cast<float>(band_rows) / per_pixel;
		// the sprite bake's black at shadow_darkness, scaled by the light's strength
		const float darkness = shadow_darkness * strength;
		if (band_rows > 0)
		{
			const float height = static_cast<float>(band_rows) / per_pixel;
			const float tip_dx = projection.x_per_height * height;
			const float tip_dy = projection.y_per_height * height;
			const rect band{cell.source.x, cell.source.y, cell.source.width, band_rows};
			draw_shadow_band(atlas, band, quad_corners{left + tip_dx, right + tip_dx, right, left},
			                 quad_corners{base_y + tip_dy, base_y + tip_dy, base_y, base_y},
			                 shadow_caster::tip_blur_for(mode), darkness);
		}
		if (band_rows < cell.source.height)
		{
			// on the ground already: 1:1 at its natural place
			const rect ground{cell.source.x, cell.source.y + band_rows, cell.source.width,
			                  cell.source.height - band_rows};
			m_target.draw_tinted_scaled_blend(atlas, ground, left, base_y, right - left,
			                                  static_cast<float>(ground.height) / per_pixel,
			                                  color{0, 0, 0, shadow_alpha(darkness)}, tint_blend::alpha);
		}
	}

	void player_model_renderer::draw_shadow_band(const texture& atlas, const rect& band, const quad_corners& corner_xs,
	                                             const quad_corners& corner_ys, int blur, float darkness) const
	{
		// a soft mode spreads the tip over its blur radius in layers that compound to the one darkness
		// (1 - (1 - a)^n = darkness), so a fully covered texel darkens as a crisp one does
		const int layers = blur > 0 ? soft_shadow_layers : 1;
		const float layer_darkness = 1.0f - std::pow(1.0f - darkness, 1.0f / static_cast<float>(layers));
		const color layer_tint{0, 0, 0, shadow_alpha(layer_darkness)};
		const int middle = layers / 2;
		for (int layer = 0; layer < layers; ++layer)
		{
			// only the tip (TL, TR) moves: the base stays pinned to the ground line
			const float spread = middle > 0 ? static_cast<float>(blur * (layer - middle)) / middle : 0.0f;
			const quad_corners spread_xs{corner_xs[0] + spread, corner_xs[1] + spread, corner_xs[2], corner_xs[3]};
			m_target.draw_quad(atlas, band, spread_xs, corner_ys, layer_tint);
		}
	}

	std::uint8_t player_model_renderer::shadow_alpha(float darkness)
	{
		return static_cast<std::uint8_t>(
			std::lround(std::clamp(darkness, 0.0f, 1.0f) * static_cast<float>(channel_steps)));
	}

	void player_model_renderer::draw_hair_piece(const game::entity& subject, int x, int y, std::uint8_t alpha,
	                                            const color* modulate)
	{
		if (m_library.has_hair(static_cast<model_sex>(subject.look().sex % model_sex_count)))
		{
			return; // the model's own hair piece is in the cell
		}
		// The sprite hair is drawn against the SPRITE body's head; the 3D head tops out elsewhere (its own scale and
		// pose), so the hair moves by the difference, every frame, to sit on the 3D head (vertically: the sprite's
		// head x is not known per frame).
		int hair_y = y;
		float offset = 0.0f;
		float below_whole = 0.0f;
		const body_pose* const body = find_body(subject);
		int sprite_top = 0;
		const bool applied = body != nullptr && body->pose < m_head_tops.size() && m_head_tops[body->pose].has_value()
		                     && m_sprites.sprite_crown(subject.look(), subject.action(), subject.animation_frame(),
		                                               sprite_top);
		if (applied)
		{
			offset = m_head_tops[body->pose]->y - static_cast<float>(sprite_top);
			const int whole = static_cast<int>(std::lround(offset));
			hair_y += whole;
			below_whole = offset - static_cast<float>(whole);
		}
#ifdef DEF_CLAUDE_TESTING
		hair_probe probe{};
		probe.id = subject.id();
		probe.applied = applied;
		probe.head_top_y = applied ? m_head_tops[body->pose]->y : 0.0f;
		probe.sprite_top_y = sprite_top;
		probe.offset_y = offset;
		const auto known = std::ranges::find(m_hair_probes, probe.id, &hair_probe::id);
		if (known != m_hair_probes.end())
		{
			*known = probe; // a ripple draws the body per band: the latest stands
		}
		else
		{
			m_hair_probes.push_back(probe);
		}
#endif
		// the head's height below a whole px, as the composite draws it (a stamp draws the hair whole)
		m_target.nudge_output_capture(0.0f, below_whole);
		m_sprites.draw_hair(subject.look(), subject.action(), subject.animation_frame(), x, hair_y, alpha, modulate);
		m_target.nudge_output_capture(0.0f, 0.0f);
	}

	void player_model_renderer::draw(const game::entity& subject, int x, int y)
	{
		draw_with_alpha(subject, x, y, entity_opaque_alpha);
	}

	void player_model_renderer::draw_with_alpha(const game::entity& subject, int x, int y, std::uint8_t alpha)
	{
		const model_cell* cell = cell_for(subject, false);
		if (cell == nullptr)
		{
			m_sprites.draw_with_alpha(subject, x, y, alpha);
			return;
		}
		draw_cell(subject, *cell, x, y, untinted_fade(alpha), tint_blend::alpha);
		queue_mesh_glow_lights(subject, x, y, alpha);
		draw_hair_piece(subject, x, y, alpha, nullptr);
	}

	void player_model_renderer::draw_self_composite(const game::entity& subject, int x, int y, std::uint8_t alpha,
	                                                const color& modulate)
	{
		const model_cell* cell = cell_for(subject, false);
		if (cell == nullptr)
		{
			m_sprites.draw_self_composite(subject, x, y, alpha, modulate);
			return;
		}
		// the cell already carries the skin and underwear colours, so the sheen adds `modulate` over it as it is
		draw_cell(subject, *cell, x, y, untinted_fade(alpha), tint_blend::alpha);
		draw_cell(subject, *cell, x, y, modulate, tint_blend::additive);
		queue_mesh_glow_lights(subject, x, y, alpha);
		draw_hair_piece(subject, x, y, alpha, &modulate);
	}

	void player_model_renderer::draw_silhouette(const game::entity& subject, std::span<const equipped_visual> worn,
	                                            int x, int y, const color& tint, tint_blend blend)
	{
		const model_cell* cell = cell_for(subject, true);
		if (cell == nullptr)
		{
			m_sprites.draw_silhouette(subject, worn, x, y, tint, blend);
			return;
		}
		draw_cell(subject, *cell, x, y, tint, blend); // the footprint cell holds the worn meshes too
		// only the pieces left to the sprites stamp theirs
		m_sprites.stamp_worn(subject.look(), subject.action(), subject.animation_frame(), sprite_worn_for(subject, worn, true), x, y,
		                     tint, blend);
	}

	void player_model_renderer::draw_ghost(const game::appearance& look, std::uint8_t action, std::size_t frame,
	                                       int x, int y, std::uint8_t alpha)
	{
		m_sprites.draw_ghost(look, action, frame, x, y, alpha);
	}

	void player_model_renderer::draw_pose_silhouette(const game::appearance& look, std::uint8_t action,
	                                                 std::size_t frame, std::span<const equipped_visual> worn, int x,
	                                                 int y, const color& tint, tint_blend blend)
	{
		m_sprites.draw_pose_silhouette(look, action, frame, worn, x, y, tint, blend);
	}

	void player_model_renderer::draw_equipment(const game::appearance& look, std::span<const equipped_visual> worn,
	                                           std::uint8_t action, std::size_t frame, int x, int y,
	                                           std::uint8_t facing, std::uint8_t alpha)
	{
		m_sprites.draw_equipment(look, worn, action, frame, x, y, facing, alpha);
	}

	void player_model_renderer::draw_equipment_under_body(const game::appearance& look,
	                                                      std::span<const equipped_visual> worn, std::uint8_t action,
	                                                      std::size_t frame, int x, int y, std::uint8_t facing,
	                                                      std::uint8_t alpha)
	{
		m_sprites.draw_equipment_under_body(look, worn, action, frame, x, y, facing, alpha);
	}

	void player_model_renderer::draw_shadow(const game::entity& subject, int x, int y, shadow_mode mode,
	                                        const shadow_projection& projection)
	{
		if (mode == shadow_mode::off || projection.strength <= 0.0f)
		{
			return;
		}
		const model_cell* cell = cell_for(subject, true);
		if (cell == nullptr)
		{
			m_sprites.draw_shadow(subject, x, y, mode, projection);
			return;
		}
		draw_cell_shadow(subject, *cell, x, y, mode, projection);
	}

	const shadow_caster::contact_shape* player_model_renderer::ground_contact(const game::entity& subject,
	                                                                          bool lying)
	{
		return m_sprites.ground_contact(subject, lying);
	}

	void player_model_renderer::draw_equipment_self_composite(const game::appearance& look,
	                                                          std::span<const equipped_visual> worn,
	                                                          std::uint8_t action, std::size_t frame, int x, int y,
	                                                          std::uint8_t facing, std::uint8_t alpha,
	                                                          const color& modulate)
	{
		m_sprites.draw_equipment_self_composite(look, worn, action, frame, x, y, facing, alpha, modulate);
	}

	void player_model_renderer::draw_equipment_under_body_self_composite(const game::appearance& look,
	                                                                     std::span<const equipped_visual> worn,
	                                                                     std::uint8_t action, std::size_t frame,
	                                                                     int x, int y, std::uint8_t facing,
	                                                                     std::uint8_t alpha, const color& modulate)
	{
		m_sprites.draw_equipment_under_body_self_composite(look, worn, action, frame, x, y, facing, alpha, modulate);
	}

	entity_renderer::doll_body player_model_renderer::draw_doll_body(const game::appearance& look, int left, int top)
	{
		player_model_library* const models = m_enabled ? library() : nullptr;
		if (models == nullptr || !m_doll.draw(m_target, m_archives, *models, look, left, top))
		{
			return doll_body::sprites;
		}
		// THE SEAM for 3D hair, as in the world: a model with its own hair piece draws it in the doll's cell
		return models->has_hair(static_cast<model_sex>(look.sex % model_sex_count)) ? doll_body::body_and_hair
		                                                                            : doll_body::body;
	}

} // namespace hb::client
