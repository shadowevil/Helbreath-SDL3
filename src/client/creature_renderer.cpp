#include "creature_renderer.h"

#include "asset_archives.h"
#include "renderer.h"

#include "shared/util/log.h"

#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

	namespace game = hb::shared::game;

	creature_renderer::creature_renderer(renderer& target, const asset_archives& archives,
	                                     const game::entity_registry& registry)
		: m_target(target), m_archives(archives), m_registry(registry)
	{
	}

	creature_renderer::entity_art* creature_renderer::ensure_loaded(std::uint16_t display_id)
	{
		const auto cached = m_art.find(display_id);
		if (cached != m_art.end())
		{
			return &cached->second;
		}

		const game::entity_entry* entry = m_registry.entry_of(display_id);
		entity_art art;
		if (entry == nullptr)
		{
			log::warning("creature renderer: no registry entry for display_id {}", display_id);
			auto inserted = m_art.emplace(display_id, std::move(art));
			return &inserted.first->second;
		}

		const std::string prefix = std::string(entity_art_group_prefix) + entry->internal_name;
		art.sheets = std::make_unique<sprite_collection>(entry->internal_name);
		const bool loaded = art.sheets->load_group(m_target, m_archives, prefix);
		if (loaded)
		{
			// the shadow caster reads the SAME group, so it indexes by the same (action sheet, frame)
			art.usable = art.shadow.load(m_archives, prefix);
		}
		if (!art.usable)
		{
			log::warning("creature renderer: missing or unreadable entity group {}", prefix);
		}
		auto inserted = m_art.emplace(display_id, std::move(art));
		return &inserted.first->second;
	}

	void creature_renderer::draw(const game::entity& subject, int x, int y)
	{
		entity_art* art = ensure_loaded(subject.display_id());
		if (art == nullptr || !art->usable)
		{
			return;
		}
		// an out-of-range sheet returns an empty no-op sprite
		const std::size_t sheet = subject.action();
		const std::size_t frame = subject.animation_frame();
		(*art->sheets)[sheet].draw(m_target, frame, x, y);
	}

	void creature_renderer::draw_with_alpha(const game::entity& subject, int x, int y, std::uint8_t alpha)
	{
		entity_art* art = ensure_loaded(subject.display_id());
		if (art == nullptr || !art->usable)
		{
			return;
		}
		const std::size_t sheet = subject.action();
		const std::size_t frame = subject.animation_frame();
		(*art->sheets)[sheet].draw_tinted(m_target, frame, x, y, untinted_fade(alpha));
	}

	void creature_renderer::configure_entity(game::entity& subject)
	{
		entity_art* art = ensure_loaded(subject.display_id());
		if (art == nullptr || !art->usable)
		{
			return; // no art: the entity keeps its default timing (a safe no-op sprite is drawn anyway)
		}
		// frames per direction for each action sheet; slot order is action order, so the vector is action-indexed
		std::vector<std::uint8_t> frames_per_direction;
		frames_per_direction.reserve(art->sheets->slot_count());
		for (std::size_t sheet = 0; sheet < art->sheets->slot_count(); ++sheet)
		{
			const std::size_t count = (*art->sheets)[sheet].get_frame_count() / game::direction_count;
			frames_per_direction.push_back(static_cast<std::uint8_t>(count));
		}
		subject.set_sheet_frame_counts(frames_per_direction);
	}

	void creature_renderer::draw_shadow(const game::entity& subject, int x, int y, shadow_mode mode,
	                                    const shadow_projection& projection)
	{
		if (mode == shadow_mode::off)
		{
			return;
		}
		entity_art* art = ensure_loaded(subject.display_id());
		if (art == nullptr || !art->usable)
		{
			return;
		}
		const std::size_t sheet = subject.action();
		const std::size_t frame = subject.animation_frame();
		art->shadow.draw(m_target, mode, sheet, frame, x, y, projection);
	}

	void creature_renderer::draw_silhouette(const game::entity& subject, std::span<const equipped_visual> worn,
	                                        int x, int y, const color& tint, tint_blend blend)
	{
		static_cast<void>(worn); // a creature wears nothing separable - see the header

		entity_art* art = ensure_loaded(subject.display_id());
		if (art == nullptr || !art->usable)
		{
			return;
		}
		art->shadow.draw_silhouette(m_target, subject.action(), subject.animation_frame(), x, y, tint, blend);
	}

	void creature_renderer::draw_self_composite(const game::entity& subject, int x, int y, std::uint8_t alpha,
	                                            const color& modulate)
	{
		entity_art* art = ensure_loaded(subject.display_id());
		if (art == nullptr || !art->usable)
		{
			return;
		}
		const std::size_t sheet = subject.action();
		const std::size_t frame = subject.animation_frame();
		sprite& art_sheet = (*art->sheets)[sheet];
		art_sheet.draw_tinted(m_target, frame, x, y, untinted_fade(alpha));
		// its own texels added back, scaled per channel: highlights bloom, dark hide stays dark
		art_sheet.draw_tinted_additive(m_target, frame, x, y, modulate);
	}

} // namespace hb::client
