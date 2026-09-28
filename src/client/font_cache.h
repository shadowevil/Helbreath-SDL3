#pragma once

#include "font.h"

#include "shared/util/claude_testing.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace hb::client
{

	class asset_archives;

	// Which shipped TrueType face a cache entry is cut from. The client carries six: the body face and
	// its bold companion (all text), the monochrome UI icon face, the COLOUR emoji face, and two
	// decorative script faces - `title` for panel and dialog titles, `damage` for the floating combat
	// numbers. A face is the TTF BYTES plus how they rasterize - the SIZE is not part of it, which is the
	// whole point of this cache.
	//
	// The two decorative faces replaced the original's pre-rendered sprite-font banks, which were fixed
	// pixel art that magnified with the world and so could never be crisp at an arbitrary display scale.
	// Being ordinary text faces, they bake per size like everything else here.
	enum class font_face
	{
		body,
		body_bold,
		icons,
		emoji,
		title,  // avqest - dialog and panel titles
		damage, // black_chancery - floating combat numbers
	};

	inline constexpr std::size_t font_face_count = 6; // body, body_bold, icons, emoji, title, damage

	// Which LIVE scale a pinned binding follows. The client presents UI at exactly two densities: screen
	// density (the display magnification on its own) and dialog density (that times the UI-scale scope the
	// movable dialog windows render through). Both move at runtime - a resolution change moves the first,
	// the UI-scale setting moves the second - so a pinned binding records which one it tracks and the
	// cache re-bakes it IN PLACE when that scale moves.
	enum class font_density
	{
		screen,
		dialog,
	};

	// The cache key quantises sizes to HUNDREDTHS of a pixel and keys on that fixed-point INTEGER, never
	// on the float itself. Two reasons, and both matter:
	//   - a float key never reliably compares equal (0.1 + 0.2 != 0.3), so lookups would miss and the
	//     cache would re-bake forever - precisely the leak quantisation exists to prevent;
	//   - the scale chain is CONTINUOUS (ui_scale * 0.75, action_bar_scale * 0.95, display magnification),
	//     so a bucket has to absorb the near-identical sizes that chain lands on.
	// Hundredths rather than whole pixels because fractional sizes are legitimate: a caller asking for
	// 15.5 logical px, or a chain landing on 25.3125 device px, is honoured as 25.31 rather than snapped
	// to 25. The residual error is at most half a hundredth of a pixel - three orders of magnitude below
	// the point where the rasterizer's integer glyph boxes shift, so quantising cannot move layout.
	inline constexpr int font_size_quantum_per_pixel = 100;

	// The cap on LAZILY baked (evictable) atlases. Pinned bindings are additional and never counted, so
	// this governs only the on-demand sizes. Sized as roughly the four shipped faces times four sizes in
	// flight at once: a single frame touches at most a handful of distinct (face, size) pairs, so LRU can
	// never evict an entry the frame in progress is still drawing from, while a caller feeding the cache a
	// continuously varying size degrades into eviction churn instead of exhausting VRAM.
	//
	// This is a SELF-CONTAINED bound - it needs no scheduler and fires only on insert. Reclaiming entries
	// that have merely gone idle is deliberately NOT done here; see drop_idle.
	inline constexpr std::size_t max_lazy_font_atlases = 16;

	// The colour emoji face is held to its pinned entries - screen density and dialog density, the two the
	// client actually presents at. A policy statement rather than an implementation detail: an emoji atlas
	// is FULL COLOUR and roughly an em square per glyph across the whole baked set, so a per-size copy is
	// exactly the memory blow-up emoji_store's own max_baked_emoji cap exists to prevent. A request
	// matching neither pinned size reuses the nearer one instead of minting another.
	inline constexpr std::size_t max_emoji_atlases = 2;

	// Eviction bookkeeping for the thrash report (see font_cache::note_eviction). A cache that quietly
	// re-bakes every frame is invisible from the outside, so a burst of evictions inside one window is
	// worth a warning naming the size that caused it.
	inline constexpr std::size_t thrash_eviction_threshold = 8;
	inline constexpr double thrash_window_seconds = 5.0;

	// A LAZY, size-keyed glyph-atlas cache: a caller asks a face for the size it wants and either gets an
	// already-baked atlas back or one is baked on the spot. This retires the fixed-size construction a
	// `font` used to be locked into - and with it the hand-rolled second family the dialogs kept, which
	// was this cache with exactly one extra entry, hardcoded.
	//
	// Two ways in, and the difference is lifetime:
	//   - at()  - the lazy path. The returned reference is valid until the next at() that MISSES; draw with
	//             it and let it go. NEVER store it (an LRU eviction would leave it dangling).
	//   - pin() - a long-lived binding, for a reference that outlives the frame (screen_context's font&
	//             members). A pinned entry has a stable address for the life of the cache, is never
	//             evicted, and is re-baked IN PLACE when its density moves - so the reference survives a
	//             resolution change and a UI-scale change alike.
	// Both share one table, so a lazy request landing on a pinned entry's size reuses that atlas rather
	// than baking a second copy of it.
	//
	// EMOJI is the deliberate exception (see max_emoji_atlases): that face bakes a FULL-COLOUR atlas, and
	// emoji_store already caps the baked set for exactly that memory reason.
	//
	// RECLAMATION is not this class's job. It tracks what a reclaim pass would need - a per-entry last-used
	// instant, the entry count, the atlas bytes - and exposes drop()/drop_idle() to act on it, but it runs
	// no timer and sweeps nothing on its own. Reclaiming idle cached data belongs to one system serving
	// every cache (fonts, sprites, ...), not to a private sweeper inside each one.
	class font_cache
	{
	public:
		font_cache(renderer& target, float device_scale, float dialog_scale);

		font_cache(const font_cache&) = delete;
		font_cache& operator=(const font_cache&) = delete;

		// Reads the shipped TTFs out of the mounted archive set and registers them as the four faces. No
		// atlas is baked here - that is what the cache is for. Returns false when a face is missing or
		// empty, which is fatal to the client exactly as a failed font load was before.
		//
		// The COLOUR emoji face falls back to the plain body face when data/emoji.json produced no
		// codepoints, mirroring the previous behaviour: the sparse bake rejects an empty list outright, and
		// a text face carries no emoji at all, so every draw_emoji becomes a silent no-op and the client
		// boots with no emoji rather than not booting.
		[[nodiscard]] bool load_faces(const asset_archives& archives);

		// The display magnification changed (resolution / fullscreen toggle): EVERY atlas is now baked at
		// the wrong density. Lazy entries are dropped and pinned bindings are re-baked in place. This is
		// CORRECTNESS, not reclamation - a stale-density atlas is a visible resample.
		void set_device_scale(float device_scale);

		// The dialog UI scale changed: only DIALOG-density bindings are re-baked. `device_scale` is taken
		// alongside because the dialog density is the PRODUCT of the two, and the caller reads the live
		// display scale here - it can have moved since the last set_device_scale without a display-changed
		// notification (an aspect or presentation change that leaves the output size alone recomputes it).
		//
		// Screen-density bindings are deliberately NOT re-baked here even when device_scale has moved: the
		// display-changed path is the only thing that has ever moved them, and re-baking them from this
		// call would sharpen screen text at a moment it did not used to change. They keep their own key
		// until that path recomputes it, so nothing is lost - only deferred, exactly as before.
		//
		// Lazy entries keyed on the old dialog density stay - they are still correct atlases for the size
		// they hold - and age out through the insert-time cap if nothing asks for them again.
		void set_dialog_scale(float device_scale, float dialog_scale);

		// A long-lived binding: `face` at `logical_height` LOGICAL px, tracking `density`. Idempotent - the
		// same three arguments always name the same entry. Throws if the first bake fails (call it where a
		// font load failure is already handled).
		[[nodiscard]] font& pin(font_face face, float logical_height, font_density density);

		// THE lazy entry point: `face` at `logical_height` LOGICAL px, drawn under `draw_scale` (1.0 = the
		// unscaled UI; pass the surface's own live scale, e.g. effective_action_bar_scale). The atlas bakes
		// at logical_height * device_scale * draw_scale, quantised; metrics come back in LOGICAL units
		// either way, so swapping which atlas backs a face cannot move layout.
		//
		// Never throws: this runs inside render. A failed bake falls back to the nearest already-baked size
		// of the same face, which is what the client drew with before this cache existed.
		[[nodiscard]] font& at(font_face face, float logical_height, float draw_scale = 1.0f);

		// Drops one lazily-baked size, if it is resident. Pinned bindings are never dropped - a live
		// reference points at them. Returns whether anything went.
		bool drop(font_face face, float logical_height, float draw_scale = 1.0f);

		// Drops every LAZY entry not used within `idle_seconds`. The seam a future reclaim system drives:
		// this cache schedules nothing itself, so the caller owns the cadence and the threshold. Returns
		// how many entries went.
		std::size_t drop_idle(double idle_seconds);

		// What a reclaim pass reasons about. Both are cheap - the byte total is summed from sizes recorded
		// at bake time, not queried from the GPU.
		[[nodiscard]] std::size_t entry_count() const;
		[[nodiscard]] std::size_t lazy_entry_count() const;
		[[nodiscard]] std::size_t atlas_bytes() const;

#ifdef DEF_CLAUDE_TESTING
		// One line per live entry (face, logical size, device size, pinned/lazy, idle time, atlas bytes)
		// plus the totals, for the agent bridge. A size cache can only be checked by looking at what is IN
		// it - that every surface still resolves to the size it did before, and that a lazy request reused
		// an atlas rather than minting one. Debug/testing builds only.
		[[nodiscard]] std::string debug_summary() const;
#endif

	private:
		// How a face rasterizes. The two sparse kinds bake an explicit codepoint list rather than a
		// contiguous range, and differ in what comes out: monochrome coverage that draw time tints, versus
		// layered COLOUR glyphs that must never be tinted (see font::sparse_face).
		enum class face_kind
		{
			text,
			sparse_icon,
			sparse_emoji,
		};

		// A registered face: the bytes plus how to bake them. Held once here rather than per size.
		struct face_source
		{
			std::vector<std::uint8_t> ttf;
			std::string label;
			face_kind kind = face_kind::text;
			std::vector<int> codepoints; // sparse faces only; copied so the source can go away
		};

		// One baked size. `baked` is a unique_ptr so the font object keeps a STABLE address when the entry
		// vector reallocates - that stability is what lets a pinned reference outlive the table.
		struct entry
		{
			font_face face = font_face::body;
			int logical_hundredths = 0; // the LOGICAL glyph height, in hundredths of a logical pixel
			int device_hundredths = 0;  // logical_hundredths * the total device scale: the cache key proper
			font_density density = font_density::screen; // which live scale it follows; pinned entries only
			bool pinned = false;
			// LRU order. A counter rather than a clock: two lookups in one frame are indistinguishable by
			// time but strictly ordered here, and the insert-time cap wants the true coldest entry.
			std::uint64_t last_used_order = 0;
			// WALL-CLOCK last use, for idle-age questions a counter cannot answer (drop_idle, and whatever
			// reclaim system eventually drives it). Stamped on every cache LOOKUP that resolves here, never
			// on mere existence. Note this only tracks lookups: a PINNED entry is drawn through the
			// long-lived reference screen_context holds, which never comes back through the cache, so a
			// pinned entry reads as idle however hard it is being drawn. That is harmless (pinned entries
			// are never reclaimed) but a reclaim pass must not read it as evidence of disuse.
			std::chrono::steady_clock::time_point last_used_at = std::chrono::steady_clock::now();
			std::unique_ptr<font> baked;
		};

		[[nodiscard]] static int to_hundredths(float pixels);

		// The device scale a pinned binding of this density currently wants.
		[[nodiscard]] float density_scale(font_density density) const;

		// The exact device scale an entry's two quantised sizes describe - device px per logical px. An
		// exact ratio of the two key integers, so it is reproducible rather than dependent on the float
		// that happened to mint the entry.
		[[nodiscard]] static float entry_device_scale(int logical_hundredths, int device_hundredths);

		[[nodiscard]] entry* find(font_face face, int logical_hundredths, int device_hundredths);
		[[nodiscard]] entry* find_pinned(font_face face, int logical_hundredths, font_density density);
		// The already-baked entry of this face whose device size is closest to the one asked for - the
		// fallback for a failed bake, and the whole policy for the colour emoji face.
		[[nodiscard]] entry* find_nearest(font_face face, int device_hundredths);

		// Bakes a new entry and appends it. Throws on a bake failure (at() catches; pin() does not).
		entry& bake(font_face face, int logical_hundredths, int device_hundredths, bool pinned,
		            font_density density);

		// Re-bakes an existing entry IN PLACE at a new device size, keeping its address. Used for pinned
		// bindings when their density moves; a failure leaves the previous atlas working (font::rebake
		// commits atomically) and the entry keyed as it was.
		void retarget(entry& target_entry, int device_hundredths);

		void touch(entry& target_entry);
		// Drops least-recently-used LAZY entries until the lazy count is within max_lazy_font_atlases.
		void evict_to_cap();
		void note_eviction(const entry& evicted);
		// Reports what a bake cost - wall time and atlas bytes, per face and size (coding_standards.md 14).
		void report_bake(const entry& baked_entry, double elapsed_ms) const;

		[[nodiscard]] const face_source& source_for(font_face face) const;

		renderer& m_target;
		float m_device_scale = 1.0f;
		float m_dialog_scale = 1.0f;
		std::vector<face_source> m_faces;
		std::vector<entry> m_entries;
		// LRU stamp source: bumped on every lookup that resolves, so the lowest value is the coldest entry.
		std::uint64_t m_use_counter = 0;
		// Eviction pressure, counted in EVERY build so the class layout is identical with and without
		// DEF_CLAUDE_TESTING - a struct that changes shape between configurations is an ODR trap, and this
		// codebase has already been bitten by a guard that let one configuration compile while the other
		// broke.
		std::size_t m_window_evictions = 0;
		std::chrono::steady_clock::time_point m_eviction_window_start = std::chrono::steady_clock::now();
	};

} // namespace hb::client
