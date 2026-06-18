#include "sprite.h"

#include "shared/util/log.h"

#include <algorithm>
#include <utility>

namespace hb::client
{

sprite::sprite(std::string name, std::unique_ptr<texture> sheet,
               std::vector<hb::shared::pak::sprite_frame> frames)
	: m_name(std::move(name)), m_sheet(std::move(sheet)), m_frames(std::move(frames))
{
}

const hb::shared::pak::sprite_frame* sprite::resolve_frame(std::size_t frame_index)
{
	if (m_sheet == nullptr)
	{
		return nullptr; // the empty sprite stays silent - its owner already reported
	}
	if (frame_index >= m_frames.size())
	{
		if (m_reported_frames.insert(frame_index).second)
		{
			log::warning("sprite '{}': frame {} out of range ({} frames) - drawing nothing",
			             m_name, frame_index, m_frames.size());
		}
		return nullptr;
	}
	return &m_frames[frame_index];
}

void sprite::draw(renderer& target, std::size_t frame_index, int x, int y)
{
	draw_tinted(target, frame_index, x, y, color{255, 255, 255, 255});
}

void sprite::draw_tinted(renderer& target, std::size_t frame_index, int x, int y, const color& tint)
{
	const hb::shared::pak::sprite_frame* frame = resolve_frame(frame_index);
	if (frame == nullptr)
	{
		return;
	}
	const rect source{frame->x, frame->y, frame->width, frame->height};
	target.draw_tinted(*m_sheet, source, x + frame->pivot_x, y + frame->pivot_y, tint);
}

void sprite::draw_tinted_additive(renderer& target, std::size_t frame_index, int x, int y, const color& tint)
{
	const hb::shared::pak::sprite_frame* frame = resolve_frame(frame_index);
	if (frame == nullptr)
	{
		return;
	}
	const rect source{frame->x, frame->y, frame->width, frame->height};
	target.draw_tinted_additive(*m_sheet, source, x + frame->pivot_x, y + frame->pivot_y, tint);
}

void sprite::draw_scaled(renderer& target, std::size_t frame_index, const rect& dest)
{
	const hb::shared::pak::sprite_frame* frame = resolve_frame(frame_index);
	if (frame == nullptr)
	{
		return;
	}
	const rect source{frame->x, frame->y, frame->width, frame->height};
	target.draw_scaled(*m_sheet, source, dest);
}

void sprite::draw_partial_width(renderer& target, std::size_t frame_index, int x, int y, int clip_width)
{
	const hb::shared::pak::sprite_frame* frame = resolve_frame(frame_index);
	if (frame == nullptr)
	{
		return;
	}
	const int width = std::clamp(clip_width, 0, static_cast<int>(frame->width));
	if (width == 0)
	{
		return;
	}
	const rect source{frame->x, frame->y, width, frame->height};
	target.draw(*m_sheet, source, x + frame->pivot_x, y + frame->pivot_y);
}

hb::shared::pak::sprite_frame sprite::get_frame(std::size_t frame_index) const
{
	if (frame_index < m_frames.size())
	{
		return m_frames[frame_index];
	}
	return {};
}

} // namespace hb::client
