#include "font_cache.h"

#include "asset_archives.h"
#include "emoji_store.h"
#include "ui_icons.h"

#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <format>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace hb::client
{
	font_cache::font_cache(renderer& target, float device_scale, float dialog_scale)
		: m_target(target), m_device_scale(usable_scale(device_scale)), m_dialog_scale(usable_scale(dialog_scale))
	{
	}

	int font_cache::to_hundredths(float pixels)
	{
		return static_cast<int>(std::lround(pixels * static_cast<float>(font_size_quantum_per_pixel)));
	}

	float font_cache::from_hundredths(int hundredths)
	{
		return static_cast<float>(hundredths) / static_cast<float>(font_size_quantum_per_pixel);
	}

	float font_cache::usable_scale(float scale)
	{
		return scale > minimum_usable_scale ? scale : unit_scale;
	}

	double font_cache::elapsed_ms_since(std::chrono::steady_clock::time_point started)
	{
		return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count()
		       * hb::shared::units::milliseconds_per_second;
	}

	std::string_view font_cache::face_name(font_face face)
	{
		const auto index = static_cast<std::size_t>(face);
		return face_files[index < face_files.size() ? index : static_cast<std::size_t>(font_face::general)].label;
	}

	float font_cache::entry_device_scale(int logical_hundredths, int device_hundredths)
	{
		if (logical_hundredths <= 0)
		{
			return unit_scale;
		}
		// from the key integers, so an entry's density never depends on the float that minted it
		return static_cast<float>(device_hundredths) / static_cast<float>(logical_hundredths);
	}

	float font_cache::density_scale(font_density density) const
	{
		switch (density)
		{
			case font_density::screen:
				return m_device_scale;
			case font_density::dialog:
				return m_device_scale * m_dialog_scale;
			default:
				return m_device_scale;
		}
	}

	int font_cache::lazy_device_hundredths(float logical_height, float draw_scale) const
	{
		const float total_scale = m_device_scale * usable_scale(draw_scale);
		return to_hundredths(logical_height * total_scale);
	}

	const font_cache::face_source& font_cache::source_for(font_face face) const
	{
		const auto index = static_cast<std::size_t>(face);
		return m_faces[index < m_faces.size() ? index : static_cast<std::size_t>(font_face::general)];
	}

	font_cache::face_source& font_cache::register_face(font_face face, const asset_archives& archives,
	                                                   face_kind kind)
	{
		const face_file& file = face_files[static_cast<std::size_t>(face)];
		face_source& source = m_faces[static_cast<std::size_t>(face)];
		source.ttf = archives.read_data(file.path);
		source.label = std::string(file.label);
		source.kind = kind;
		return source;
	}

	bool font_cache::load_faces(const asset_archives& archives)
	{
		m_faces.assign(font_face_count, face_source{});

		register_face(font_face::title, archives, face_kind::text);
		register_face(font_face::fancy, archives, face_kind::text);
		register_face(font_face::combat, archives, face_kind::text);
		register_face(font_face::overlay_small, archives, face_kind::text);
		const face_source& general = register_face(font_face::general, archives, face_kind::text);
		register_face(font_face::general_bold, archives, face_kind::text);

		face_source& icons = register_face(font_face::icons, archives, face_kind::sparse_icon);
		const std::span<const int> icon_codepoints = ui_icons::baked_codepoints();
		icons.codepoints.assign(icon_codepoints.begin(), icon_codepoints.end());

		// No emoji codepoints: the sparse bake rejects an empty list, so the emoji face becomes the general
		// bytes as a TEXT face - every emoji draw is a silent no-op and the client still boots.
		const std::span<const int> emoji_codepoints = emoji_store::baked_codepoints();
		if (emoji_codepoints.empty())
		{
			face_source& emoji = m_faces[static_cast<std::size_t>(font_face::emoji)];
			emoji.ttf = general.ttf;
			emoji.label = std::string(face_name(font_face::general));
			emoji.kind = face_kind::text;
		}
		else
		{
			face_source& emoji = register_face(font_face::emoji, archives, face_kind::sparse_emoji);
			emoji.codepoints.assign(emoji_codepoints.begin(), emoji_codepoints.end());
		}

		for (const face_source& source : m_faces)
		{
			if (source.ttf.empty())
			{
				log::error("font face has no data: {}", source.label);
				return false;
			}
		}
		log::info("font faces registered: {} (atlases bake on demand)", m_faces.size());
		return true;
	}

	font_cache::entry* font_cache::find(font_face face, int logical_hundredths, int device_hundredths)
	{
		entry* lazy_match = nullptr;
		for (entry& candidate : m_entries)
		{
			if (candidate.face != face || candidate.logical_hundredths != logical_hundredths
			    || candidate.device_hundredths != device_hundredths)
			{
				continue;
			}
			if (candidate.pinned)
			{
				return &candidate; // a pinned entry wins: it is what the long-lived references point at
			}
			if (lazy_match == nullptr)
			{
				lazy_match = &candidate;
			}
		}
		return lazy_match;
	}

	font_cache::entry* font_cache::find_pinned(font_face face, int logical_hundredths, font_density density)
	{
		for (entry& candidate : m_entries)
		{
			// a pin is identified by what it BINDS (face, logical size, which live scale it follows), not by
			// the device size it currently holds - that moves underneath it
			if (candidate.pinned && candidate.face == face
			    && candidate.logical_hundredths == logical_hundredths && candidate.density == density)
			{
				return &candidate;
			}
		}
		return nullptr;
	}

	font_cache::entry* font_cache::find_nearest(font_face face, int device_hundredths)
	{
		entry* nearest = nullptr;
		int nearest_distance = 0;
		for (entry& candidate : m_entries)
		{
			if (candidate.face != face)
			{
				continue;
			}
			const int distance = std::abs(candidate.device_hundredths - device_hundredths);
			if (nearest == nullptr || distance < nearest_distance)
			{
				nearest = &candidate;
				nearest_distance = distance;
			}
		}
		return nearest;
	}

	std::size_t font_cache::entry_count() const
	{
		return m_entries.size();
	}

	std::size_t font_cache::lazy_entry_count() const
	{
		return static_cast<std::size_t>(
			std::count_if(m_entries.begin(), m_entries.end(), [](const entry& e) { return !e.pinned; }));
	}

	std::size_t font_cache::atlas_bytes() const
	{
		std::size_t total = 0;
		for (const entry& live : m_entries)
		{
			if (live.baked != nullptr)
			{
				total += live.baked->atlas_bytes();
			}
		}
		return total;
	}

	void font_cache::touch(entry& target_entry)
	{
		target_entry.last_used_order = ++m_use_counter;
		target_entry.last_used_at = std::chrono::steady_clock::now();
	}

	std::unique_ptr<font> font_cache::make_font(const face_source& source, float logical_height, float device_scale,
	                                              font::bake_mode mode)
	{
		switch (source.kind)
		{
			case face_kind::sparse_icon:
				return std::make_unique<font>(m_target, source.ttf, source.label, logical_height, device_scale,
				                              source.codepoints, font::sparse_face::icon, mode);
			case face_kind::sparse_emoji:
				return std::make_unique<font>(m_target, source.ttf, source.label, logical_height, device_scale,
				                              source.codepoints, font::sparse_face::emoji, mode);
			case face_kind::text:
			default:
				return std::make_unique<font>(m_target, source.ttf, source.label, logical_height, device_scale, mode);
		}
	}

	font_cache::entry& font_cache::bake(font_face face, int logical_hundredths, int device_hundredths,
	                                    bool pinned, font_density density)
	{
		const face_source& source = source_for(face);
		const float logical_height = from_hundredths(logical_hundredths);
		const float device_scale = entry_device_scale(logical_hundredths, device_hundredths);

		const auto started = std::chrono::steady_clock::now();
		// a pinned binding rasterizes on its first draw (HB-0387); a lazy one is asked for because it is about
		// to be drawn, so it bakes now
		std::unique_ptr<font> baked_face = make_font(
			source, logical_height, device_scale, pinned ? font::bake_mode::on_first_use : font::bake_mode::now);
		const double elapsed_ms = elapsed_ms_since(started);
		if (pinned)
		{
			// the deferred bake reports its own cost when it runs
			baked_face->set_bake_observer([this, face, logical_hundredths, density](bool baked_ok, double bake_ms) {
				entry* owner = find_pinned(face, logical_hundredths, density);
				if (owner == nullptr)
				{
					return;
				}
				if (!baked_ok)
				{
					// the key must name the atlas actually held, so a later retarget to this size tries again
					owner->device_hundredths = owner->held_device_hundredths;
					return;
				}
				owner->held_device_hundredths = owner->device_hundredths;
				report_bake(*owner, bake_ms);
			});
		}

		entry created;
		created.face = face;
		created.logical_hundredths = logical_hundredths;
		created.device_hundredths = device_hundredths;
		created.density = density;
		created.pinned = pinned;
		created.held_device_hundredths = pinned ? 0 : device_hundredths;
		created.baked = std::move(baked_face);
		m_entries.push_back(std::move(created));
		entry& stored = m_entries.back();
		touch(stored);
		if (!pinned)
		{
			report_bake(stored, elapsed_ms);
		}
		return stored;
	}

	void font_cache::retarget(entry& target_entry, int device_hundredths)
	{
		if (device_hundredths <= 0 || device_hundredths == target_entry.device_hundredths
		    || target_entry.baked == nullptr)
		{
			return;
		}
		// owed, not paid: the font re-bakes on its next draw or measure, so a binding nobody draws at the new
		// scale costs nothing and a burst of scale changes collapses into one bake (HB-0387)
		target_entry.baked->rebake_on_use(
			m_target, entry_device_scale(target_entry.logical_hundredths, device_hundredths));
		target_entry.device_hundredths = device_hundredths;
	}

	void font_cache::retarget_to_density(entry& pinned_entry)
	{
		const float logical_height = from_hundredths(pinned_entry.logical_hundredths);
		retarget(pinned_entry, to_hundredths(logical_height * density_scale(pinned_entry.density)));
	}

	font& font_cache::pin(font_face face, float logical_height, font_density density)
	{
		const int logical_hundredths = to_hundredths(logical_height);
		if (entry* existing = find_pinned(face, logical_hundredths, density))
		{
			touch(*existing);
			return *existing->baked;
		}
		const int device_hundredths = to_hundredths(logical_height * density_scale(density));
		// deliberately NOT caught: a face with no data throws here, which the caller treats as fatal
		entry& created = bake(face, logical_hundredths, device_hundredths, true, density);
		return *created.baked;
	}

	font& font_cache::at(font_face face, float logical_height, float draw_scale)
	{
		const int logical_hundredths = to_hundredths(logical_height);
		const int device_hundredths = lazy_device_hundredths(logical_height, draw_scale);

		if (entry* hit = find(face, logical_hundredths, device_hundredths))
		{
			touch(*hit);
			return *hit->baked;
		}

		// the colour emoji face never mints a size past max_emoji_atlases
		if (face == font_face::emoji)
		{
			const auto emoji_entries = static_cast<std::size_t>(std::count_if(
				m_entries.begin(), m_entries.end(),
				[](const entry& candidate) { return candidate.face == font_face::emoji; }));
			if (emoji_entries >= max_emoji_atlases)
			{
				if (entry* nearest = find_nearest(face, device_hundredths))
				{
					touch(*nearest);
					return *nearest->baked;
				}
			}
		}

		try
		{
			entry& created = bake(face, logical_hundredths, device_hundredths, false, font_density::screen);
			// the reference must survive the eviction pass, so remember what to look up again afterwards
			const int created_logical = created.logical_hundredths;
			const int created_device = created.device_hundredths;
			evict_to_cap();
			if (entry* survivor = find(face, created_logical, created_device))
			{
				return *survivor->baked;
			}
		}
		catch (const std::exception& error)
		{
			log::warning("font bake failed for {} at {:.2f} logical px, falling back to the nearest baked "
			             "size: {}", face_name(face), logical_height, error.what());
		}

		// a failed bake (or the cap evicting what was just made) falls back to the nearest baked size
		entry* fallback = find_nearest(face, device_hundredths);
		if (fallback == nullptr)
		{
			// only a face with NO baked entry whose first bake just failed
			throw std::runtime_error(std::format("font cache has no entry for {}", face_name(face)));
		}
		touch(*fallback);
		return *fallback->baked;
	}

	bool font_cache::drop(font_face face, float logical_height, float draw_scale)
	{
		const int logical_hundredths = to_hundredths(logical_height);
		const int device_hundredths = lazy_device_hundredths(logical_height, draw_scale);
		const std::size_t before = m_entries.size();
		std::erase_if(m_entries, [&](const entry& candidate) {
			return !candidate.pinned && candidate.face == face
			    && candidate.logical_hundredths == logical_hundredths
			    && candidate.device_hundredths == device_hundredths;
		});
		return m_entries.size() != before;
	}

	std::size_t font_cache::drop_idle(double idle_seconds)
	{
		const auto now = std::chrono::steady_clock::now();
		const std::size_t before = m_entries.size();
		std::erase_if(m_entries, [&](const entry& candidate) {
			if (candidate.pinned)
			{
				return false; // a live reference points at it
			}
			return std::chrono::duration<double>(now - candidate.last_used_at).count() >= idle_seconds;
		});
		const std::size_t dropped = before - m_entries.size();
		if (dropped > 0)
		{
			log::debug("font cache: dropped {} entry(s) idle beyond {:.1f}s, {} left", dropped,
			           idle_seconds, m_entries.size());
		}
		return dropped;
	}

	void font_cache::evict_to_cap()
	{
		while (lazy_entry_count() > max_lazy_font_atlases)
		{
			std::size_t victim = m_entries.size();
			for (std::size_t i = 0; i < m_entries.size(); ++i)
			{
				if (m_entries[i].pinned)
				{
					continue;
				}
				if (victim == m_entries.size()
				    || m_entries[i].last_used_order < m_entries[victim].last_used_order)
				{
					victim = i;
				}
			}
			if (victim == m_entries.size())
			{
				return; // nothing evictable left (every entry is pinned)
			}
			note_eviction(m_entries[victim]);
			m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(victim));
		}
	}

	void font_cache::note_eviction(const entry& evicted)
	{
		const auto now = std::chrono::steady_clock::now();
		if (std::chrono::duration<double>(now - m_eviction_window_start).count() >= thrash_window_seconds)
		{
			m_eviction_window_start = now;
			m_window_evictions = 0;
		}
		++m_window_evictions;
#ifdef DEF_CLAUDE_TESTING
		// thrash usually means a caller asking for a continuously varying size, so name the size
		if (m_window_evictions == thrash_eviction_threshold)
		{
			log::warning("font cache thrashing: {} eviction(s) within {:.0f}s, latest {} at {:.2f} device "
			             "px - is a caller asking for a continuously varying size?",
			             m_window_evictions, thrash_window_seconds, face_name(evicted.face),
			             from_hundredths(evicted.device_hundredths));
		}
#else
		static_cast<void>(evicted);
#endif
	}

	void font_cache::report_bake(const entry& baked_entry, double elapsed_ms) const
	{
		// the input is vector outlines, not an image, so the glyph count stands in for input megapixels
		const face_source& source = source_for(baked_entry.face);
		const std::size_t bytes = baked_entry.baked == nullptr ? 0 : baked_entry.baked->atlas_bytes();
		if (elapsed_ms < costly_font_bake_ms && bytes < costly_font_atlas_bytes)
		{
			return; // a routine bake stays quiet
		}
		const float logical_px = from_hundredths(baked_entry.logical_hundredths);
		const float device_px = from_hundredths(baked_entry.device_hundredths);
		log::info("font atlas: {} {:.2f}px logical -> {:.2f}px device, {} KiB, {:.2f} ms ({}{})",
		          source.label, logical_px, device_px, bytes / bytes_per_kibibyte, elapsed_ms,
		          baked_entry.pinned ? "pinned" : "lazy",
		          source.codepoints.empty()
			          ? std::string()
			          : std::format(", {} glyph(s)", source.codepoints.size()));
	}

	void font_cache::set_device_scale(float device_scale)
	{
		if (device_scale <= minimum_usable_scale)
		{
			return;
		}
		m_device_scale = device_scale;
		// a lazy atlas at a stale density is a visible resample: drop them all and let callers ask again
		std::erase_if(m_entries, [](const entry& candidate) { return !candidate.pinned; });
		for (entry& pinned_entry : m_entries)
		{
			retarget_to_density(pinned_entry);
		}
	}

	void font_cache::set_dialog_scale(float device_scale, float dialog_scale)
	{
		if (dialog_scale <= minimum_usable_scale)
		{
			return;
		}
		if (device_scale > minimum_usable_scale)
		{
			m_device_scale = device_scale;
		}
		m_dialog_scale = dialog_scale;
		// lazy entries at the old dialog density are still correct atlases, so they stay and age out
		for (entry& pinned_entry : m_entries)
		{
			if (!pinned_entry.pinned || pinned_entry.density != font_density::dialog)
			{
				continue;
			}
			retarget_to_density(pinned_entry);
		}
	}

#ifdef DEF_CLAUDE_TESTING
	std::string font_cache::debug_summary() const
	{
		const auto now = std::chrono::steady_clock::now();
		std::string report = std::format("device x{:.4f} dialog x{:.4f}, {} entry(s), {} KiB\n",
		                                 m_device_scale, m_dialog_scale, m_entries.size(),
		                                 atlas_bytes() / bytes_per_kibibyte);
		for (const entry& live : m_entries)
		{
			report += std::format(
				"{} {:.2f}->{:.2f}px {} idle {:.1f}s {} KiB\n", face_name(live.face),
				from_hundredths(live.logical_hundredths), from_hundredths(live.device_hundredths),
				live.pinned ? (live.density == font_density::dialog ? "pinned-dialog" : "pinned-screen")
				            : "lazy",
				std::chrono::duration<double>(now - live.last_used_at).count(),
				(live.baked == nullptr ? 0 : live.baked->atlas_bytes()) / bytes_per_kibibyte);
		}
		return report;
	}
#endif

} // namespace hb::client
