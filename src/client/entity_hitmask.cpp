#include "entity_hitmask.h"

#include "asset_archives.h"

#include "shared/game/appearance.h"
#include "shared/util/log.h"

#include <format>
#include <utility>

namespace hb::client
{
	namespace
	{

		// Alpha above this counts as a solid, hittable pixel; below it (transparent / faint anti-aliased edge)
		// is not part of the silhouette. The >= 5px hit margin is supplied by callers, not baked in here.
		constexpr int alpha_solid_threshold = 16;

	} // namespace

	entity_hitmask::entity_hitmask(const asset_archives& archives,
	                               const hb::shared::game::entity_registry& registry)
		: m_archives(archives), m_registry(registry)
	{
	}

	std::uint32_t entity_hitmask::mask_key(const hb::shared::game::entity& subject, bool is_player)
	{
		namespace game = hb::shared::game;
		if (is_player)
		{
			return player_mask_key_base +
			       static_cast<std::uint32_t>(subject.look().sex % game::appearance_sex_count);
		}
		return subject.display_id();
	}

	std::string entity_hitmask::group_prefix(const hb::shared::game::entity& subject, bool is_player) const
	{
		namespace game = hb::shared::game;
		if (is_player)
		{
			// the SAME group player_renderer::ensure_loaded draws from, so a mask sheet index is the body
			// sheet index and a mask frame is the body frame - no second mapping to keep in step
			const char* suffix = (subject.look().sex % game::appearance_sex_count) == 1 ? "female" : "male";
			return std::format("sprites/body_{}", suffix);
		}
		const game::entity_entry* entry = m_registry.entry_of(subject.display_id());
		if (entry == nullptr)
		{
			return {};
		}
		return "sprites/entities/" + entry->internal_name;
	}

	entity_hitmask::kind_masks& entity_hitmask::ensure_loaded(std::uint32_t key, const std::string& prefix)
	{
		const auto found = m_masks.find(key);
		if (found != m_masks.end())
		{
			return found->second;
		}
		kind_masks& kind = m_masks[key]; // inserted unusable; filled in below on success

		if (prefix.empty())
		{
			return kind; // no art group could be resolved for this entity
		}

		const std::vector<loaded_sprite> sprites = m_archives.load_group(prefix);
		if (sprites.empty())
		{
			log::warning("entity_hitmask: sprite group {} is empty or absent", prefix);
			return kind;
		}
		kind.sheets.reserve(sprites.size());
		for (const loaded_sprite& sheet : sprites)
		{
			// the archive hands back an already-decoded RGBA8 sheet (a gap slot is empty -> no solid pixels)
			const std::uint8_t* pixels = sheet.rgba.empty() ? nullptr : sheet.rgba.data();
			const int sheet_w = sheet.width;
			const int sheet_h = sheet.height;

			std::vector<frame_mask> frames;
			frames.reserve(sheet.frames.size());
			for (const hb::shared::sprite_sheet::sprite_frame& frame : sheet.frames)
			{
				frame_mask mask;
				mask.width = frame.width;
				mask.height = frame.height;
				mask.pivot_x = frame.pivot_x;
				mask.pivot_y = frame.pivot_y;
				mask.solid.assign(static_cast<std::size_t>(frame.width) * frame.height, 0);

				int first_solid_row = frame.height; // sentinel: no solid pixel yet
				if (pixels != nullptr)
				{
					for (int row = 0; row < frame.height; ++row)
					{
						const int src_y = frame.y + row;
						for (int col = 0; col < frame.width; ++col)
						{
							const int src_x = frame.x + col;
							if (src_x < 0 || src_y < 0 || src_x >= sheet_w || src_y >= sheet_h)
							{
								continue;
							}
							const std::size_t src =
								(static_cast<std::size_t>(src_y) * sheet_w + src_x) * 4;
							if (pixels[src + 3] > alpha_solid_threshold)
							{
								mask.solid[static_cast<std::size_t>(row) * frame.width + col] = 1;
								if (row < first_solid_row)
								{
									first_solid_row = row;
								}
							}
						}
					}
				}
				mask.top_row = first_solid_row < frame.height ? first_solid_row : 0;
				frames.push_back(std::move(mask));
			}
			kind.sheets.push_back(std::move(frames));
		}
		kind.usable = true;
		return kind;
	}

	const entity_hitmask::frame_mask* entity_hitmask::frame_for(const hb::shared::game::entity& subject,
	                                                            bool is_player)
	{
		kind_masks& kind = ensure_loaded(mask_key(subject, is_player), group_prefix(subject, is_player));
		if (!kind.usable)
		{
			return nullptr;
		}
		const std::size_t action = subject.action();
		if (action >= kind.sheets.size())
		{
			return nullptr;
		}
		const std::size_t frame = subject.animation_frame();
		if (frame >= kind.sheets[action].size())
		{
			return nullptr;
		}
		return &kind.sheets[action][frame];
	}

	bool entity_hitmask::hit_test(const hb::shared::game::entity& subject, bool is_player, int rel_x, int rel_y,
	                              int margin)
	{
		const frame_mask* mask = frame_for(subject, is_player);
		if (mask == nullptr)
		{
			return false;
		}
		// the renderer draws the frame at foot + pivot, so the cursor's pixel in the frame is rel - pivot
		const int mask_x = rel_x - mask->pivot_x;
		const int mask_y = rel_y - mask->pivot_y;
		for (int dy = -margin; dy <= margin; ++dy)
		{
			const int y = mask_y + dy;
			if (y < 0 || y >= mask->height)
			{
				continue;
			}
			for (int dx = -margin; dx <= margin; ++dx)
			{
				const int x = mask_x + dx;
				if (x < 0 || x >= mask->width)
				{
					continue;
				}
				if (mask->solid[static_cast<std::size_t>(y) * mask->width + x] != 0)
				{
					return true;
				}
			}
		}
		return false;
	}

	int entity_hitmask::silhouette_top(const hb::shared::game::entity& subject, bool is_player)
	{
		constexpr int default_top_offset = -32; // a sensible "above the foot" fallback
		const frame_mask* mask = frame_for(subject, is_player);
		if (mask == nullptr)
		{
			return default_top_offset;
		}
		return mask->pivot_y + mask->top_row;
	}

} // namespace hb::client
