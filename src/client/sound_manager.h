#pragma once

#include "sound_settings.h"

#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace hb::client
{

	class asset_archives;

	// Opaque handle to a playing voice; 0 = no voice (unknown sound, silent device, no free slot), which
	// stop() and the other voice calls accept unconditionally.
	using voice_handle = std::uint32_t;
	constexpr voice_handle invalid_voice_handle = 0;

	// WHO raised a one-shot: the per-sound voice cap counts per emitter, so one runner cannot silence every
	// other player's footfalls. Anything with no entity behind it shares the no_sound_source bucket.
	using sound_source_id = std::uint32_t;
	constexpr sound_source_id no_sound_source = 0; // 0 is never a live object id (it is the "none" sentinel)

	// What a one-shot does when its source already has max_voices copies of it sounding.
	enum class voice_cap_policy : std::uint8_t
	{
		refuse_newest,  // the new trigger is dropped and the sounding copies play out (the default)
		restart_oldest, // the 1999 two-buffer rule: the OLDEST copy is cut, so every onset of a quick run sounds
	};

	// The sound engine: channels + master, a stealing voice budget, cooldowns, per-emitter caps and the 1999
	// positional model (decisions/sound-system.md). NON-FATAL: no device, or an undeclared id, is a no-op.
	class sound_manager
	{
	public:
		// archives: the mounted archive set every ogg is decoded from; it must outlive the sound_manager.
		explicit sound_manager(const asset_archives& archives);
		~sound_manager();

		sound_manager(const sound_manager&) = delete;
		sound_manager& operator=(const sound_manager&) = delete;

		// Frame pump (render cadence): advances music crossfades and stop fades, refreshes positional
		// pan/attenuation against the listener, re-applies live volume/mute changes, reaps ended voices.
		void update(double frame_seconds);

		// One-shots. Positions are WORLD PIXELS; `source` is the emitter the voice cap counts against, and
		// `cap_policy` what a trigger past that cap does. Unknown ids no-op.
		void play(std::string_view sound_id, sound_source_id source = no_sound_source);
		void play(std::string_view sound_id, double world_x, double world_y,
		          sound_source_id source = no_sound_source,
		          voice_cap_policy cap_policy = voice_cap_policy::refuse_newest);

		// The positional one-shot, returning its voice so a caller can cut it short (a cancelled cast's
		// wind-up). Plays at natural speed; handles carry a generation, so a stale one never hits a new voice.
		voice_handle play_stoppable(std::string_view sound_id, double world_x, double world_y,
		                            sound_source_id source = no_sound_source);

		// Looping voices (ambiance beds, a burning ground field). A loop skips the voice cap, the cooldown and
		// the out-of-range skip: it is one held voice, and a far one starts silent and fades up on approach.
		[[nodiscard]] voice_handle play_loop(std::string_view sound_id);
		[[nodiscard]] voice_handle play_loop(std::string_view sound_id, double world_x, double world_y);
		// A loop that fades UP from silence over fade_in_seconds (0 = snap) - the incoming half of a crossfade.
		[[nodiscard]] voice_handle play_loop(std::string_view sound_id, double fade_in_seconds);

		// Voice control; a stale or invalid handle no-ops. stop() fades out briefly, then frees the voice.
		void stop(voice_handle handle);
		// Moves a live voice (world pixels), e.g. a ground field's centre of still-burning cells.
		void set_voice_position(voice_handle handle, double world_x, double world_y);
		// Ramps the director fade (a multiplier over the mix) toward target over seconds (0 = snap).
		void fade_voice(voice_handle handle, float target, double seconds);
		// Fades to silence over seconds, then releases - a gentler, any-length stop() for beds.
		void fade_out_and_stop(voice_handle handle, double seconds);

		// A cataloged clip's length in seconds, read from its header (never a decode) and cached; 0 when the
		// id is unknown or unreadable. The ambient director uses it to schedule rotation.
		[[nodiscard]] double sound_length_seconds(std::string_view sound_id);
		// Whether a one-shot of this id at (world_x, world_y) would be heard now rather than skipped as out of range
		// (its own reach_tiles, else the listener's radius); a non-positional sound always is.
		[[nodiscard]] bool within_reach(std::string_view sound_id, double world_x, double world_y) const;

		// Decodes a one-shot into the clip cache now, so its first trigger does not pay for it. Streamed
		// sounds (music, ambiance loops) have nothing to preload.
		void preload(std::string_view sound_id);

		// The persistent ambiance BED, owned here so it survives screen changes: the same id keeps playing,
		// a different one crossfades, "" fades it out (the in-world screen ends the menu bed that way).
		void play_ambiance_bed(std::string_view sound_id);

		// One looping track (music.json id), crossfading on change; replaying it no-ops. While the channel is
		// inaudible the track is only remembered, and starts when apply_settings makes it audible.
		void play_music(std::string_view track_id);
		void stop_music();

		// THE central UI feedback seam every widget activation routes through ("ui_button_click", ui channel).
		void play_ui_click();

		// The positional listener: the camera centre (world pixels), set each frame in-world. The audible
		// radius is the camera's half-extent, so what you can see you can hear at any zoom (<= 0 keeps it).
		void set_listener(double world_x, double world_y, double audible_radius_tiles = 0.0);
		void clear_listener();

		// Pushes the live mixer settings (master + channel volumes, channel mutes) into every playing
		// voice and all future ones. The settings Sound tab calls this on any change (live apply).
		void apply_settings(const sound_settings& settings);

		// False when running silent (no device / init failure); play calls no-op. No caller yet: kept as the one
		// query a "no audio device" notice or the bridge state would read.
		[[nodiscard]] bool device_ready() const;

#ifdef DEF_CLAUDE_TESTING
		// The decoded one-shot cache: bytes resident, clips held (a failed decode is negative-cached and not
		// counted), and its budget - the bound HB-0164 set (agent_bridge get_state `memory`).
		struct clip_cache_usage
		{
			std::size_t bytes = 0;
			std::size_t entries = 0;
			std::size_t budget_bytes = 0;
		};
		[[nodiscard]] clip_cache_usage clip_cache_stats() const;
#endif

	private:
		// The global voice budget: when full, the quietest one-shot is stolen (oldest breaks a tie); loops
		// are never stolen.
		static constexpr int voice_budget = 32;
		static constexpr int music_slot_count = 2; // current track + the one fading out

		// Decoded one-shots kept resident: 32 MiB is about six minutes of 44.1 kHz mono, far past the
		// effects a busy fight sounds at once. A clip a voice is playing is never evicted.
		static constexpr std::size_t clip_cache_budget_bytes = std::size_t{32} * 1024 * 1024;

		// Fades. stop() matches the screen-fade feel; the bed swap is >= 1 s so it is inaudible; the floor
		// guards the ramp divide against a zero duration; the step cap keeps a stalled frame from leaping.
		static constexpr double voice_stop_fade_seconds = 0.25;
		static constexpr double music_crossfade_seconds = 1.5;
		static constexpr double ambiance_crossfade_seconds = 1.5;
		static constexpr double min_fade_seconds = 1.0e-4;
		static constexpr double max_update_step_seconds = 0.25;

		// The positional model: 1999's pan per tile (800 of +-10000), with attenuation normalised across the
		// audible radius so the edge of hearing is always edge_attenuation_db down, whatever the zoom.
		static constexpr double decibels_per_decade = 20.0; // linear gain = 10^(-dB / 20)
		static constexpr double pan_fraction_per_tile = 0.08;
		static constexpr double edge_attenuation_db = 40.0;
		// A sound with its own reach_tiles and no reach_edge_db is still clearly heard at that reach: this far down
		// there (a quarter of its volume), cut only past reach x audible_radius_margin (user, 2026-10-07: "still
		// hear it 15 tiles out").
		static constexpr double reach_edge_attenuation_db = 12.0;
		static constexpr double audible_radius_margin = 1.15; // past the view edge, so an edge source never pops
		static constexpr double default_audible_radius_tiles = 10.0; // until the in-world screen supplies one

		// voice_handle layout: slot index + 1 (so 0 stays "no voice") in the low bits, generation above.
		static constexpr std::uint32_t handle_index_bits = 8;
		static constexpr std::uint32_t handle_index_mask = (1u << handle_index_bits) - 1;
		static_assert(voice_budget < static_cast<int>(handle_index_mask), "voice index must fit the handle");

		static constexpr std::string_view ui_click_sound_id = "ui_button_click";

#ifdef DEF_CLAUDE_TESTING
		// The journal's sound_refused reasons - the closed set the bridge contract names
		// (plans/completed/agent_bridge_streaming.md). The cap reports per_sound with no emitter, per_source with one.
		static constexpr std::string_view refused_cooldown = "cooldown";
		static constexpr std::string_view refused_per_sound_cap = "per_sound_cap";
		static constexpr std::string_view refused_per_source_cap = "per_source_cap";
		static constexpr std::string_view refused_out_of_range = "out_of_range";
		static constexpr std::string_view refused_budget_full = "budget_full";
		// out_of_range refusals of one sound id fold into one event per this window (HB-0361: a monster field
		// refused 5-10 a second): the first is journalled at once, the rest as one event carrying `count`
		static constexpr double refused_fold_window_seconds = 1.0;
		// sound_stop's `reason` when the cap cut the oldest copy (voice_cap_policy::restart_oldest).
		static constexpr std::string_view stopped_restarted = "restarted";
		// music_start's `reason`: asked for, or restarted once the music channel became audible again.
		static constexpr std::string_view music_started_requested = "requested";
		static constexpr std::string_view music_started_audible = "audible";
		// music_stop's `reason`: a newer track took over, the caller stopped it, the channel went inaudible, or both
		// decks were busy and the older one was cut.
		static constexpr std::string_view music_stopped_replaced = "replaced";
		static constexpr std::string_view music_stopped_stopped = "stopped";
		static constexpr std::string_view music_stopped_muted = "muted";
		static constexpr std::string_view music_stopped_cut = "cut";

		// A refusal lands on client.warnings, so an agent watching for faults sees it without knowing it exists.
		static void record_sound_refused(std::string_view sound_id, sound_source_id source, std::string_view reason);
#endif

		// The opaque handle for slot `index` with its generation stamped above it (the inverse of impl::slot_for).
		[[nodiscard]] static voice_handle make_handle(int index, std::uint32_t generation);
		// Linear gain for a source dist_tiles away, edge_db down at the radius; 0 at or past it (dropped, like the
		// original's skip).
		[[nodiscard]] static float positional_gain(double dist_tiles, double radius_tiles, double edge_db);
		[[nodiscard]] static std::uint64_t now_milliseconds();

		// Loops the ambiance bed with a CROSSFADE instead of a hard seam: shortly before a pass ends, a fresh
		// pass fades in over the old one fading out. Advanced each frame from update().
		void advance_ambiance_bed(double frame_seconds);

		// Fades every music deck out, leaving the wanted track as it is.
		void fade_out_music();
		// Drops the music decks while the music channel is inaudible, and starts the wanted track once it is.
		void sync_music_to_settings();

		// All miniaudio state, so only sound_manager.cpp compiles the (very large) miniaudio header.
		struct impl;

		voice_handle m_ambiance_bed = invalid_voice_handle;
		std::string m_ambiance_bed_id;
		double m_ambiance_bed_elapsed = 0.0; // seconds the current bed pass has played (loop-crossfade clock)
		double m_ambiance_bed_length = 0.0;  // decoded length of the current bed (0 = unknown / none)
		std::unique_ptr<impl> m_impl;
	};

} // namespace hb::client
