#pragma once

#include "font.h"

#include "shared/util/claude_testing.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	class asset_archives;

	// Which shipped TrueType face a cache entry is cut from - the bytes and how they rasterize, never a size.
	// Named for the ROLE a call site draws (plans/font_overhaul.md), so the file can change under it.
	enum class font_face
	{
		body,
		body_bold,
		icons,
		emoji,
		title,         // avqest - dialog and panel titles, NPC names
		fancy,         // black_chancery - the 1999 FONT1 role: spell names, the cast shout
		combat,        // niramit_bold - floating combat text (1999 SPRFONTS2 types 0 and 1)
		overlay_small, // gulim, Latin subset - small overlay text (1999 SPRFONTS2 type 2)
		digits,        // open_sans_bold - gauge digits and the version line (1999 SprNum)
		general,       // wine tahoma - general UI text (1999 GDI Tahoma); the front-end screens so far
		general_bold,  // wine tahoma bold - the same role's bold
	};

	// Which live scale a pinned binding follows; the cache re-bakes it IN PLACE when that scale moves.
	enum class font_density
	{
		screen, // the display magnification alone
		dialog, // that times the dialog windows' UI scale
	};

	// A lazy, size-keyed glyph-atlas cache. at() is the per-frame path: never store its reference, since an
	// LRU eviction can free it. pin() is a long-lived binding: never evicted, re-baked in place.
	class font_cache
	{
	public:
		font_cache(renderer& target, float device_scale, float dialog_scale);

		font_cache(const font_cache&) = delete;
		font_cache& operator=(const font_cache&) = delete;

		// Registers the shipped faces; no atlas bakes here. False when a face has no data - fatal to the client.
		[[nodiscard]] bool load_faces(const asset_archives& archives);

		// The display magnification moved: drops every lazy entry and re-bakes every pinned binding.
		void set_device_scale(float device_scale);
		// The dialog UI scale moved: re-bakes dialog-density bindings only. Screen bindings wait for the
		// display-changed path; lazy entries stay and age out through the cap.
		void set_dialog_scale(float device_scale, float dialog_scale);

		// A long-lived binding. Idempotent; throws when its first bake fails (a failed font load).
		[[nodiscard]] font& pin(font_face face, float logical_height, font_density density);
		// The lazy path: bakes at logical_height * device scale * draw_scale, metrics stay logical. A failed
		// bake falls back to the nearest baked size of the face.
		[[nodiscard]] font& at(font_face face, float logical_height, float draw_scale = unit_scale);

		// Reclaim seams: this cache runs no timer, and pinned entries are never dropped.
		bool drop(font_face face, float logical_height, float draw_scale = unit_scale);
		std::size_t drop_idle(double idle_seconds);

		// The display magnification the lazy path bakes at: device pixels per logical pixel.
		[[nodiscard]] float device_scale() const
		{
			return m_device_scale;
		}

		[[nodiscard]] std::size_t entry_count() const;
		[[nodiscard]] std::size_t lazy_entry_count() const;
		[[nodiscard]] std::size_t atlas_bytes() const;

#ifdef DEF_CLAUDE_TESTING
		// One line per live entry plus the totals, for the agent bridge. Debug/testing builds only.
		[[nodiscard]] std::string debug_summary() const;
#endif

	private:
		// A contiguous text range, or an explicit codepoint list baked as tintable coverage (icons) or as
		// layered colour glyphs that are never tinted (emoji).
		enum class face_kind
		{
			text,
			sparse_icon,
			sparse_emoji,
		};

		// A shipped face's archive entry and the name its bake log line shows.
		struct face_file
		{
			std::string_view path;
			std::string_view label;
		};

		// A registered face: the bytes plus how to bake them, held once rather than per size.
		struct face_source
		{
			std::vector<std::uint8_t> ttf;
			std::string label;
			face_kind kind = face_kind::text;
			std::vector<int> codepoints; // sparse faces only
		};

		// One baked size. `baked` is a unique_ptr so a pinned font keeps its address when the table grows.
		struct entry
		{
			font_face face = font_face::body;
			int logical_hundredths = 0; // the LOGICAL glyph height, in hundredths of a logical pixel
			int device_hundredths = 0;  // logical_hundredths * the total device scale: the cache key proper
			font_density density = font_density::screen; // which live scale it follows; pinned entries only
			bool pinned = false;
			std::uint64_t last_used_order = 0; // LRU order: a counter, so two lookups in one frame still order
			// The last LOOKUP, for idle age. A pinned entry draws through a stored reference, so reading idle
			// is not evidence of disuse.
			std::chrono::steady_clock::time_point last_used_at = std::chrono::steady_clock::now();
			std::unique_ptr<font> baked;
		};

		static constexpr std::size_t font_face_count = 11;
		// The shipped faces, in font_face order. digits shares body_bold's file today: a role, not a file.
		static constexpr std::array<face_file, font_face_count> face_files{{
			{"fonts/open_sans.ttf", "open_sans.ttf"},
			{"fonts/open_sans_bold.ttf", "open_sans_bold.ttf"},
			{"fonts/material_icons_outlined.ttf", "material_icons_outlined.ttf"},
			{"fonts/noto_emoji_colr.ttf", "noto_emoji_colr.ttf"},
			{"fonts/avqest.ttf", "avqest.ttf"},
			{"fonts/black_chancery.ttf", "black_chancery.ttf"},
			{"fonts/niramit_bold.ttf", "niramit_bold.ttf"},
			{"fonts/gulim_latin.ttf", "gulim_latin.ttf"},
			{"fonts/open_sans_bold.ttf", "open_sans_bold.ttf (digits)"},
			{"fonts/wine_tahoma.ttf", "wine_tahoma.ttf"},
			{"fonts/wine_tahoma_bold.ttf", "wine_tahoma_bold.ttf"},
		}};

		// Sizes key on an integer count of hundredths of a pixel: a float key never reliably compares equal,
		// and the continuous scale chain needs buckets. Half a hundredth cannot move a glyph box.
		static constexpr int font_size_quantum_per_pixel = 100;
		// The lazy-atlas cap, sized for the busiest in-world frame so LRU never evicts an atlas that frame still
		// draws from: world text 4, combat readouts 6 (three tiers, direct and splash), chat 3, HUD 3, a
		// tooltip 3, an open dialog 4, one spare. Pinned entries are not counted.
		static constexpr std::size_t max_lazy_font_atlases = 24;
		// The colour emoji face keeps to its two pinned densities: a full-colour atlas per size is the memory
		// blow-up emoji_store's max_baked_emoji cap exists to prevent.
		static constexpr std::size_t max_emoji_atlases = 2;
		// This many evictions inside one window logs a thrash warning naming the size.
		static constexpr std::size_t thrash_eviction_threshold = 8;
		static constexpr double thrash_window_seconds = 5.0;
		static constexpr std::size_t bytes_per_kibibyte = 1024;
		// A bake reports its cost only past these (user, 2026-10-07: "report only when costly"). Routine bakes top
		// out near 16.5 ms (the colour emoji) and 2 MiB (a 45 px title face); past these one bake costs two frames.
		static constexpr double costly_font_bake_ms = 33.0;
		static constexpr std::size_t costly_font_atlas_bytes = 4096 * bytes_per_kibibyte;
		// At or below this a scale is a caller error; the scale already held is kept.
		static constexpr float minimum_usable_scale = 0.001f;
		static constexpr float unit_scale = 1.0f; // one device px per logical px: the unscaled UI

		// Size and time arithmetic.
		[[nodiscard]] static int to_hundredths(float pixels);
		[[nodiscard]] static float from_hundredths(int hundredths);
		[[nodiscard]] static float usable_scale(float scale); // `scale`, or unit_scale when unusable
		[[nodiscard]] static double elapsed_ms_since(std::chrono::steady_clock::time_point started);
		[[nodiscard]] static std::string_view face_name(font_face face);
		// The device scale a pinned binding of this density currently wants.
		[[nodiscard]] float density_scale(font_density density) const;
		// The device size a lazy request keys on.
		[[nodiscard]] int lazy_device_hundredths(float logical_height, float draw_scale) const;
		// Device px per logical px, as an exact ratio of an entry's two key integers.
		[[nodiscard]] static float entry_device_scale(int logical_hundredths, int device_hundredths);

		// Face registration and baking.
		face_source& register_face(font_face face, const asset_archives& archives, face_kind kind);
		[[nodiscard]] const face_source& source_for(font_face face) const;
		[[nodiscard]] std::unique_ptr<font> make_font(const face_source& source, float logical_height,
		                                              float device_scale);
		// Bakes a new entry and appends it. Throws on a bake failure (at() catches; pin() does not).
		entry& bake(font_face face, int logical_hundredths, int device_hundredths, bool pinned,
		            font_density density);
		// Re-bakes an entry IN PLACE at a new device size; a failure keeps the previous atlas and key.
		void retarget(entry& target_entry, int device_hundredths);
		void retarget_to_density(entry& pinned_entry);
		// Reports what a bake cost - wall time and atlas bytes, per face and size (coding_standards.md 14).
		void report_bake(const entry& baked_entry, double elapsed_ms) const;

		// Lookup.
		[[nodiscard]] entry* find(font_face face, int logical_hundredths, int device_hundredths);
		[[nodiscard]] entry* find_pinned(font_face face, int logical_hundredths, font_density density);
		// The baked entry of this face nearest in device size: the failed-bake fallback, and the emoji policy.
		[[nodiscard]] entry* find_nearest(font_face face, int device_hundredths);

		// LRU and eviction.
		void touch(entry& target_entry);
		// Drops least-recently-used LAZY entries until the lazy count is within max_lazy_font_atlases.
		void evict_to_cap();
		void note_eviction(const entry& evicted);

		renderer& m_target;
		float m_device_scale = unit_scale;
		float m_dialog_scale = unit_scale;
		std::vector<face_source> m_faces;
		std::vector<entry> m_entries;

		std::uint64_t m_use_counter = 0; // LRU stamp source: the lowest stamp is the coldest entry
		// Counted in EVERY build so the class layout is identical with and without DEF_CLAUDE_TESTING.
		std::size_t m_window_evictions = 0;
		std::chrono::steady_clock::time_point m_eviction_window_start = std::chrono::steady_clock::now();
	};

} // namespace hb::client
