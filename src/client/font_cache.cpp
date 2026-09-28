#include "font_cache.h"

#include "asset_archives.h"
#include "emoji_store.h"
#include "ui_icons.h"

#include "shared/util/log.h"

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
	namespace
	{

		// The shipped faces, in font_face order. Labels match the archive entry names so a bake log line
		// still names the file a reader can go and look at.
		constexpr std::string_view body_face_path = "fonts/open_sans.ttf";
		constexpr std::string_view body_bold_face_path = "fonts/open_sans_bold.ttf";
		constexpr std::string_view icon_face_path = "fonts/material_icons_outlined.ttf";
		constexpr std::string_view emoji_face_path = "fonts/noto_emoji_colr.ttf";
		// The decorative script faces. Both are the TrueType originals of sprite-font banks the client used
		// to carry, so they are the same lettering the 1999 art was pre-rendered from.
		constexpr std::string_view title_face_path = "fonts/avqest.ttf";
		constexpr std::string_view damage_face_path = "fonts/black_chancery.ttf";

		constexpr std::string_view body_face_label = "open_sans.ttf";
		constexpr std::string_view body_bold_face_label = "open_sans_bold.ttf";
		constexpr std::string_view icon_face_label = "material_icons_outlined.ttf";
		constexpr std::string_view emoji_face_label = "noto_emoji_colr.ttf";
		constexpr std::string_view title_face_label = "avqest.ttf";
		constexpr std::string_view damage_face_label = "black_chancery.ttf";

		constexpr std::size_t bytes_per_kibibyte = 1024;
		// Anything at or below this is not a scale a font can bake at; treat it as a caller error and keep the
		// scale we already had rather than dividing by it.
		constexpr float minimum_usable_scale = 0.001f;
		constexpr double milliseconds_per_second = 1000.0;

		[[nodiscard]] std::string_view face_name(font_face face)
		{
			switch (face)
			{
				case font_face::body: return body_face_label;
				case font_face::body_bold: return body_bold_face_label;
				case font_face::icons: return icon_face_label;
				case font_face::emoji: return emoji_face_label;
				case font_face::title: return title_face_label;
				case font_face::damage: return damage_face_label;
				default: return body_face_label;
			}
		}

	} // namespace

	font_cache::font_cache(renderer& target, float device_scale, float dialog_scale)
		: m_target(target),
		  m_device_scale(device_scale > minimum_usable_scale ? device_scale : 1.0f),
		  m_dialog_scale(dialog_scale > minimum_usable_scale ? dialog_scale : 1.0f)
	{
	}

	int font_cache::to_hundredths(float pixels)
	{
		return static_cast<int>(std::lround(pixels * static_cast<float>(font_size_quantum_per_pixel)));
	}

	float font_cache::entry_device_scale(int logical_hundredths, int device_hundredths)
	{
		if (logical_hundredths <= 0)
		{
			return 1.0f;
		}
		// an exact ratio of the two KEY integers, so the density an entry bakes at is reproducible from the
		// key alone rather than dependent on whichever float happened to mint it
		return static_cast<float>(device_hundredths) / static_cast<float>(logical_hundredths);
	}

	float font_cache::density_scale(font_density density) const
	{
		switch (density)
		{
			case font_density::screen: return m_device_scale;
			case font_density::dialog: return m_device_scale * m_dialog_scale;
			default: return m_device_scale;
		}
	}

	const font_cache::face_source& font_cache::source_for(font_face face) const
	{
		const auto index = static_cast<std::size_t>(face);
		return m_faces[index < m_faces.size() ? index : 0];
	}

	bool font_cache::load_faces(const asset_archives& archives)
	{
		m_faces.assign(font_face_count, face_source{});

		face_source& body = m_faces[static_cast<std::size_t>(font_face::body)];
		body.ttf = archives.read_data(body_face_path);
		body.label = std::string(body_face_label);
		body.kind = face_kind::text;

		face_source& body_bold = m_faces[static_cast<std::size_t>(font_face::body_bold)];
		body_bold.ttf = archives.read_data(body_bold_face_path);
		body_bold.label = std::string(body_bold_face_label);
		body_bold.kind = face_kind::text;

		face_source& title = m_faces[static_cast<std::size_t>(font_face::title)];
		title.ttf = archives.read_data(title_face_path);
		title.label = std::string(title_face_label);
		title.kind = face_kind::text;

		face_source& damage = m_faces[static_cast<std::size_t>(font_face::damage)];
		damage.ttf = archives.read_data(damage_face_path);
		damage.label = std::string(damage_face_label);
		damage.kind = face_kind::text;

		face_source& icons = m_faces[static_cast<std::size_t>(font_face::icons)];
		icons.ttf = archives.read_data(icon_face_path);
		icons.label = std::string(icon_face_label);
		icons.kind = face_kind::sparse_icon;
		const std::span<const int> icon_codepoints = ui_icons::baked_codepoints();
		icons.codepoints.assign(icon_codepoints.begin(), icon_codepoints.end());

		// The COLOUR emoji face, or the documented fallback when data/emoji.json produced nothing: the
		// sparse bake rejects an empty codepoint list outright, so the face is registered as a plain TEXT
		// face cut from the body bytes instead. It then carries no emoji at all, which makes every
		// draw_emoji a silent no-op and measure_emoji report 0 - the client boots with no emoji rather
		// than not booting over a data file.
		face_source& emoji = m_faces[static_cast<std::size_t>(font_face::emoji)];
		const std::span<const int> emoji_codepoints = emoji_store::baked_codepoints();
		if (emoji_codepoints.empty())
		{
			emoji.ttf = body.ttf;
			emoji.label = std::string(body_face_label);
			emoji.kind = face_kind::text;
		}
		else
		{
			emoji.ttf = archives.read_data(emoji_face_path);
			emoji.label = std::string(emoji_face_label);
			emoji.kind = face_kind::sparse_emoji;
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

	font_cache::entry& font_cache::bake(font_face face, int logical_hundredths, int device_hundredths,
	                                    bool pinned, font_density density)
	{
		const face_source& source = source_for(face);
		const float logical_height =
			static_cast<float>(logical_hundredths) / static_cast<float>(font_size_quantum_per_pixel);
		const float device_scale = entry_device_scale(logical_hundredths, device_hundredths);

		const auto started = std::chrono::steady_clock::now();
		std::unique_ptr<font> baked_face;
		switch (source.kind)
		{
			case face_kind::sparse_icon:
				baked_face = std::make_unique<font>(m_target, source.ttf, source.label, logical_height,
				                                    device_scale, source.codepoints,
				                                    font::sparse_face::icon);
				break;
			case face_kind::sparse_emoji:
				baked_face = std::make_unique<font>(m_target, source.ttf, source.label, logical_height,
				                                    device_scale, source.codepoints,
				                                    font::sparse_face::emoji);
				break;
			case face_kind::text:
			default:
				baked_face = std::make_unique<font>(m_target, source.ttf, source.label, logical_height,
				                                    device_scale);
				break;
		}
		const double elapsed_ms =
			std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count()
			* milliseconds_per_second;

		entry created;
		created.face = face;
		created.logical_hundredths = logical_hundredths;
		created.device_hundredths = device_hundredths;
		created.density = density;
		created.pinned = pinned;
		created.baked = std::move(baked_face);
		m_entries.push_back(std::move(created));
		entry& stored = m_entries.back();
		touch(stored);
		report_bake(stored, elapsed_ms);
		return stored;
	}

	void font_cache::retarget(entry& target_entry, int device_hundredths)
	{
		if (device_hundredths <= 0 || device_hundredths == target_entry.device_hundredths
		    || target_entry.baked == nullptr)
		{
			return;
		}
		const auto started = std::chrono::steady_clock::now();
		try
		{
			// re-bake IN PLACE: the font object keeps its address, so every long-lived reference handed out
			// through pin() stays valid across a resolution or UI-scale change
			target_entry.baked->rebake(
				m_target, entry_device_scale(target_entry.logical_hundredths, device_hundredths));
		}
		catch (const std::exception& error)
		{
			// font::rebake commits atomically, so the previous atlas is still intact and still matches the
			// key we are leaving in place. Keep drawing with it rather than losing the session.
			log::warning("font re-bake failed for {} at {:.2f} device px, keeping the current atlas: {}",
			             face_name(target_entry.face),
			             static_cast<float>(device_hundredths)
				             / static_cast<float>(font_size_quantum_per_pixel),
			             error.what());
			return;
		}
		target_entry.device_hundredths = device_hundredths;
		const double elapsed_ms =
			std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count()
			* milliseconds_per_second;
		report_bake(target_entry, elapsed_ms);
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
		// deliberately NOT wrapped: a pinned binding failing to bake is a failed font load, which the
		// caller already treats as fatal
		entry& created = bake(face, logical_hundredths, device_hundredths, true, density);
		return *created.baked;
	}

	font& font_cache::at(font_face face, float logical_height, float draw_scale)
	{
		const int logical_hundredths = to_hundredths(logical_height);
		const float total_scale = m_device_scale * (draw_scale > minimum_usable_scale ? draw_scale : 1.0f);
		const int device_hundredths = to_hundredths(logical_height * total_scale);

		if (entry* hit = find(face, logical_hundredths, device_hundredths))
		{
			touch(*hit);
			return *hit->baked;
		}

		// The COLOUR emoji exception. Every other face may mint as many sizes as the cap allows; this one
		// is held to its pinned entries, because its atlas is full-colour across the whole baked set and a
		// per-size copy is the memory blow-up emoji_store's max_baked_emoji cap exists to prevent.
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

		// A bake failure (or the pathological case where the cap evicted what we just made) falls back to
		// the nearest already-baked size of this face - which is exactly what every surface drew with
		// before this cache existed, so the worst case is the old behaviour rather than a crash.
		entry* fallback = find_nearest(face, device_hundredths);
		if (fallback == nullptr)
		{
			// Only reachable when a face has NO baked entry at all and the bake above just failed. The three
			// text/icon faces are pinned at both densities during boot, so it cannot fire for them; the COLOUR
			// emoji face is deliberately not pinned (nothing draws emoji every frame yet), so its very first
			// request is the one case with nothing to fall back to.
			throw std::runtime_error(std::format("font cache has no entry for {}", face_name(face)));
		}
		touch(*fallback);
		return *fallback->baked;
	}

	bool font_cache::drop(font_face face, float logical_height, float draw_scale)
	{
		const int logical_hundredths = to_hundredths(logical_height);
		const float total_scale = m_device_scale * (draw_scale > minimum_usable_scale ? draw_scale : 1.0f);
		const int device_hundredths = to_hundredths(logical_height * total_scale);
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
		// A thrashing cache is invisible from the outside - it just re-bakes forever and the frame time
		// sags. With sizes keyed to hundredths of a pixel the way to reach this state is a caller passing a
		// size that varies continuously (an animated or per-frame-computed height), so name the size that
		// tripped it. Testing builds only; the cap above is what actually keeps the cache bounded.
		if (m_window_evictions == thrash_eviction_threshold)
		{
			log::warning("font cache thrashing: {} eviction(s) within {:.0f}s, latest {} at {:.2f} device "
			             "px - is a caller asking for a continuously varying size?",
			             m_window_evictions, thrash_window_seconds, face_name(evicted.face),
			             static_cast<float>(evicted.device_hundredths)
				             / static_cast<float>(font_size_quantum_per_pixel));
		}
#else
		static_cast<void>(evicted);
#endif
	}

	void font_cache::report_bake(const entry& baked_entry, double elapsed_ms) const
	{
		// A derived bake reports what it cost (coding_standards.md 14). "Input megapixels" has no meaning
		// here - the input is a set of vector outlines, not an image - so the glyph count stands in for it,
		// alongside the wall time and the atlas bytes the rule actually turns on.
		const face_source& source = source_for(baked_entry.face);
		const std::size_t bytes = baked_entry.baked == nullptr ? 0 : baked_entry.baked->atlas_bytes();
		const float logical_px = static_cast<float>(baked_entry.logical_hundredths)
		                       / static_cast<float>(font_size_quantum_per_pixel);
		const float device_px = static_cast<float>(baked_entry.device_hundredths)
		                      / static_cast<float>(font_size_quantum_per_pixel);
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
		// every LAZY atlas is now baked at the wrong density, and a stale density is a visible resample -
		// drop them and let whoever still wants one ask again
		std::erase_if(m_entries, [](const entry& candidate) { return !candidate.pinned; });
		for (entry& pinned_entry : m_entries)
		{
			const float logical_height = static_cast<float>(pinned_entry.logical_hundredths)
			                           / static_cast<float>(font_size_quantum_per_pixel);
			retarget(pinned_entry, to_hundredths(logical_height * density_scale(pinned_entry.density)));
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
		// only DIALOG-density bindings move. Lazy entries keyed on the old dialog density are still
		// correct atlases for the size they hold, so they stay and age out through the insert-time cap.
		for (entry& pinned_entry : m_entries)
		{
			if (!pinned_entry.pinned || pinned_entry.density != font_density::dialog)
			{
				continue;
			}
			const float logical_height = static_cast<float>(pinned_entry.logical_hundredths)
			                           / static_cast<float>(font_size_quantum_per_pixel);
			retarget(pinned_entry, to_hundredths(logical_height * density_scale(pinned_entry.density)));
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
				static_cast<float>(live.logical_hundredths)
					/ static_cast<float>(font_size_quantum_per_pixel),
				static_cast<float>(live.device_hundredths)
					/ static_cast<float>(font_size_quantum_per_pixel),
				live.pinned ? (live.density == font_density::dialog ? "pinned-dialog" : "pinned-screen")
				            : "lazy",
				std::chrono::duration<double>(now - live.last_used_at).count(),
				(live.baked == nullptr ? 0 : live.baked->atlas_bytes()) / bytes_per_kibibyte);
		}
		return report;
	}
#endif

} // namespace hb::client
