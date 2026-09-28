#include "sound_manager.h"

#include "asset_archives.h"
#include "ogg_decode.h"
#include "sound_catalog.h"

#include "shared/game/tile_registry.h" // tile_pixels (the world-pixels -> tiles conversion)
#include "shared/util/log.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <system_error>
#include <unordered_map>

namespace hb::client
{
	namespace
	{

#ifdef DEF_CLAUDE_TESTING
		// Why a trigger was refused, as the agent journal's sound_refused reason. This is the closed set the
		// bridge contract names (.claude/design/plans/completed/agent_bridge_streaming.md); the per-sound cap reports two of
		// them because it is counted per (id, EMITTER): with a real emitter it is that source hitting its own
		// allowance, and with no emitter (source 0 - UI clicks, world events, a spell volley, all sharing one
		// bucket) it is the sound's own allowance.
		constexpr std::string_view refused_cooldown = "cooldown";
		constexpr std::string_view refused_per_sound_cap = "per_sound_cap";
		constexpr std::string_view refused_per_source_cap = "per_source_cap";
		constexpr std::string_view refused_out_of_range = "out_of_range";
		constexpr std::string_view refused_budget_full = "budget_full";
		// Why a voice ended before its clip did, as sound_stop's `reason`. Only set when nobody asked for the stop:
		// the per-sound cap cut the oldest copy to make room for a newer one (voice_cap_policy::restart_oldest).
		constexpr std::string_view stopped_restarted = "restarted";

		// Records one refused trigger. This is the event that would have made the footstep concurrency bug
		// self-evident, so it is a first-class event rather than a log line. It lands on client.warnings -
		// a refusal is a recoverable client fault, and grouping it by severity is what lets an agent watch
		// for "something went wrong" without knowing this event exists.
		void record_sound_refused(std::string_view sound_id, sound_source_id source, std::string_view reason)
		{
			journal_record(journal_channel::client_warnings, "sound_refused", [&](journal_fields& fields)
			{
				fields.add("id", sound_id).add("source", source).add("reason", reason);
			});
		}
#endif

		// The global voice budget. When full, the quietest non-looping voice is stolen (oldest wins a tie);
		// protected loops are never stolen, so an ambiance bed cannot be cut off by an effect burst.
		constexpr int voice_budget = 32;

		// PER-SOUND concurrency is authored per sound now (sound_def::max_voices, defaulting to
		// sound_catalog::default_max_voices_per_sound) and counted per EMITTER. Both the default's reasoning
		// and the per-emitter rule are documented at the point of enforcement, in impl::start_voice.

		// stop() fades a loop out over this instead of cutting, matching the standard screen-fade feel.
		constexpr double voice_stop_fade_seconds = 0.25;

		// music track changes crossfade over this (fade-in of the new track, fade-out of the old).
		constexpr double music_crossfade_seconds = 1.5;
		constexpr int music_slot_count = 2; // current track + the one fading out

		// the persistent ambiance BED crossfades over this when swapping ids (>= 1s so the swap is inaudible).
		constexpr double ambiance_crossfade_seconds = 1.5;

		// a director fade ramp with 0 duration snaps in one frame; guard the divide against that (and against
		// a stalled frame producing a huge step) with this floor.
		constexpr double min_fade_seconds = 1.0e-4;

		// --- the 1999 positional model (working/reference/original/Client/Game.cpp CGame::PlaySound ~20881) ---
		// The original attenuated by -200 millibels (-2 dB) per tile of Chebyshev distance from the view
		// center, capped the distance at 10, and SKIPPED any sound past the -2000 mB cutoff - i.e. 10+
		// tiles away is dropped entirely. Pan was 800 DirectSound units (of the +-10000 range) per tile of
		// horizontal offset. Reproduced here in linear-gain / [-1,1]-pan terms: same feel, modern units.
		constexpr double decibels_per_decade = 20.0; // linear gain = 10^(-dB / 20)
		constexpr double pan_fraction_per_tile = 0.08; // 800 / 10000 of full pan per tile east/west

		// DEVIATION from the original, deliberate. 1999 attenuated a flat -2 dB per tile and hard-culled at
		// 10 tiles - a constant that was not arbitrary: its 640x480 view was 20x15 tiles, so 10 tiles WAS
		// the half-width. Our camera defaults to 1.25x (a 25x19 view, half-width 12.5), so that constant
		// culls creatures the player can plainly see.
		//
		// So the range is now the VIEW's own half-extent, supplied per frame by the in-world screen, and the
		// falloff is normalised across it: a source at the edge of what you can see always lands at
		// edge_attenuation_db regardless of zoom. That makes distance buy real quiet (the flat -2 dB/tile
		// only reached -20 dB at the old cutoff, which is still plainly audible) and keeps the curve honest
		// when the player zooms out.
		constexpr double edge_attenuation_db = 40.0; // attenuation at the edge of the audible radius
		// A source exactly at the view edge would otherwise sit on the zero point and pop in and out as it
		// drifts; carrying the radius slightly past the view keeps it faintly audible instead.
		constexpr double audible_radius_margin = 1.15;
		// Used until the in-world screen supplies a real one (menus, or a positional sound with no camera).
		constexpr double default_audible_radius_tiles = 10.0;

		// a stalled frame (debugger break, window drag) must not leap the fades; cap the step instead.
		constexpr double max_update_step_seconds = 0.25;

		// voice_handle layout: slot index (+1 so 0 stays "no voice") in the low bits, generation above -
		// a released/stolen slot bumps its generation, so stale handles harmlessly no-op.
		constexpr std::uint32_t handle_index_bits = 8;
		constexpr std::uint32_t handle_index_mask = (1u << handle_index_bits) - 1;
		static_assert(voice_budget < static_cast<int>(handle_index_mask), "voice index must fit the handle");

		// Builds the opaque handle for slot `index` with its `generation` stamped above the index (index + 1
		// keeps 0 reserved as "no voice"). The inverse of the decode in impl::slot_for.
		[[nodiscard]] voice_handle make_handle(int index, std::uint32_t generation)
		{
			return (generation << handle_index_bits) | static_cast<voice_handle>(index + 1);
		}

		// the conventional interface-feedback id every widget activation plays (see play_ui_click)
		constexpr std::string_view ui_click_sound_id = "ui_button_click";

		// linear gain for a positional source dist_tiles away, given the current audible radius; 0 past it
		// (dropped, like the original's -2000 mB skip). The attenuation is normalised across the radius, so
		// the edge of hearing is always edge_attenuation_db down whatever the zoom.
		[[nodiscard]] float positional_gain(double dist_tiles, double radius_tiles)
		{
			if (radius_tiles <= 0.0 || dist_tiles >= radius_tiles)
			{
				return 0.0f;
			}
			const double travelled = dist_tiles / radius_tiles; // 0 at the listener, 1 at the edge
			return static_cast<float>(std::pow(10.0, -(edge_attenuation_db * travelled) / decibels_per_decade));
		}

		[[nodiscard]] std::uint64_t now_milliseconds()
		{
			return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
			                                      std::chrono::steady_clock::now().time_since_epoch())
			                                      .count());
		}

	} // namespace

	//=============================================================================
	// impl - all miniaudio state, hidden from includers
	//=============================================================================

	struct sound_manager::impl
	{
		// one mixing voice: a miniaudio sound reading a shared decoded clip through its own buffer
		// cursor. The ma_ objects are live only while in_use.
		struct voice_slot
		{
			ma_sound sound{};
			ma_audio_buffer buffer{};
			bool in_use = false;
			bool looping = false;
			bool positional = false;
			bool stopping = false;             // fading toward release (stop())
			double stop_fade_remaining = 0.0;
			double world_x = 0.0;
			double world_y = 0.0;
			sound_channel channel = sound_channel::effect;
			float base_gain = 1.0f;            // the sound_def gain
			// the director fade multiplier (crossfade in/out, weather duck): ramps from `fade` toward
			// `fade_target` over `fade_seconds`, layered on top of the mix. Mirrors music_slot's crossfade.
			// A target of 0 releases the voice once it reaches silence (fade_out_and_stop / crossfade-out).
			float fade = 1.0f;
			float fade_target = 1.0f;
			double fade_seconds = 0.0;         // ramp duration for the current fade (0 = snap)
			float pitch = 1.0f;
			std::uint32_t generation = 0;      // bumped on release/steal to invalidate old handles
			std::uint64_t started_at_ms = 0;   // steal-oldest tiebreak
			float current_gain = 0.0f;         // last applied effective volume (steal-quietest metric)
			std::string id;                    // catalog id, for logs
			// the emitter this voice belongs to, so the per-sound cap is counted per source (start_voice);
			// no_sound_source is the shared bucket for everything with no entity behind it.
			sound_source_id source = no_sound_source;
		};

		// one music deck: the current track plus the previous one crossfading out.
		struct music_slot
		{
			ma_sound sound{};
			ma_audio_buffer buffer{};
			bool in_use = false;
			std::string track_id;
			double fade = 0.0;                 // 0..1 crossfade multiplier
			int fade_direction = 0;            // +1 fading in, -1 fading out, 0 steady
			float base_gain = 1.0f;
		};

		ma_engine engine{};
		bool ready = false;                    // device initialized; false = run silent
		const asset_archives* archives = nullptr; // where every ogg is read from (VFS: sounds/, music/)
		sound_settings settings;               // live mixer settings (applied per voice each update)
		bool has_listener = false;
		// how far the player can HEAR, in tiles - set from the camera's own half-extent each frame so it
		// tracks the zoom (see edge_attenuation_db). Falls back until the in-world screen supplies one.
		double audible_radius_tiles = default_audible_radius_tiles;
		double listener_x = 0.0;               // world pixels (the camera center)
		double listener_y = 0.0;
		std::array<voice_slot, voice_budget> voices{};
		std::array<music_slot, music_slot_count> music{};
		std::unordered_map<std::string, audio::pcm_clip> clips;        // path -> decoded PCM (empty = failed)
		std::unordered_map<std::string, std::uint64_t> last_trigger;   // sound id -> last start (ms)
		std::unordered_map<std::string, std::size_t> round_robin;      // sound id -> next variation index
		std::minstd_rand rng{std::random_device{}()};

		~impl()
		{
			for (voice_slot& slot : voices)
			{
				release_voice(slot);
			}
			for (music_slot& slot : music)
			{
				release_music(slot);
			}
			if (ready)
			{
				ma_engine_uninit(&engine);
			}
		}

		//-----------------------------------------------------------------------------
		// clip cache
		//-----------------------------------------------------------------------------

		// The decoded PCM for a manifest-relative path, decoding on first use (all sounds are fully
		// resident, like the 1999 client). A failed decode caches an empty clip so it is not retried
		// (and re-logged) every trigger. Returns nullptr when unusable.
		const audio::pcm_clip* ensure_clip(const std::string& relative_path, sound_channel channel)
		{
			const auto found = clips.find(relative_path);
			if (found != clips.end())
			{
				return found->second.empty() ? nullptr : &found->second;
			}
			// the ogg bytes come from the archive VFS ("sounds/<f>.ogg" / "music/<f>.ogg"), decoded from
			// memory; a missing/failed asset is negative-cached so it is not retried each trigger.
			const std::string entry =
				(channel == sound_channel::music ? std::string("music/") : std::string("sounds/")) + relative_path;
			audio::pcm_clip clip;
			const std::vector<std::uint8_t> bytes = archives != nullptr ? archives->read_data(entry)
			                                                            : std::vector<std::uint8_t>{};
			if (!audio::decode_ogg_bytes(bytes, clip, entry))
			{
				clips.emplace(relative_path, audio::pcm_clip{}); // negative-cache the failure
				return nullptr;
			}
			log::info("sound loaded: {} ({} ch, {} Hz, {:.2f} s)", relative_path, clip.channels,
			          clip.sample_rate, clip.seconds());
			const auto [inserted, unused] = clips.emplace(relative_path, std::move(clip));
			static_cast<void>(unused);
			return &inserted->second;
		}

		//-----------------------------------------------------------------------------
		// mixing math
		//-----------------------------------------------------------------------------

		// effective volume + pan for a voice under the live settings, listener, and its stop fade
		void compute_voice_mix(const voice_slot& slot, float& out_volume, float& out_pan) const
		{
			float gain = volume_fraction(settings.master_volume) *
			             volume_fraction(settings.volume(slot.channel)) * slot.base_gain;
			// master mute is the global gate: it silences the whole mix regardless of this channel's own
			// volume/mute (which stay retained, just inaudible until master unmutes)
			if (settings.master_muted || settings.muted(slot.channel))
			{
				gain = 0.0f;
			}
			float pan = 0.0f;
			if (slot.positional && has_listener)
			{
				const double tile_size = static_cast<double>(hb::shared::game::tile_pixels);
				const double dx_tiles = (slot.world_x - listener_x) / tile_size;
				const double dy_tiles = (slot.world_y - listener_y) / tile_size;
				const double dist_tiles = std::max(std::abs(dx_tiles), std::abs(dy_tiles)); // Chebyshev, like 1999
				gain *= positional_gain(dist_tiles, audible_radius_tiles);
				pan = static_cast<float>(std::clamp(dx_tiles * pan_fraction_per_tile, -1.0, 1.0));
			}
			if (slot.stopping)
			{
				gain *= static_cast<float>(std::clamp(slot.stop_fade_remaining / voice_stop_fade_seconds, 0.0, 1.0));
			}
			// the director fade (crossfade / duck / gentle fade-out) layers on top of everything else; a
			// voice can carry both a stop fade and a director fade (they simply multiply).
			gain *= std::clamp(slot.fade, 0.0f, 1.0f);
			out_volume = gain;
			out_pan = pan;
		}

		void refresh_voice(voice_slot& slot)
		{
			float volume = 0.0f;
			float pan = 0.0f;
			compute_voice_mix(slot, volume, pan);
			slot.current_gain = volume;
			ma_sound_set_volume(&slot.sound, volume);
			ma_sound_set_pan(&slot.sound, pan);
		}

		void refresh_music(music_slot& slot)
		{
			float gain = volume_fraction(settings.master_volume) *
			             volume_fraction(settings.volume(sound_channel::music)) * slot.base_gain;
			if (settings.master_muted || settings.muted(sound_channel::music))
			{
				gain = 0.0f;
			}
			gain *= static_cast<float>(std::clamp(slot.fade, 0.0, 1.0));
			ma_sound_set_volume(&slot.sound, gain);
		}

		void refresh_all()
		{
			for (voice_slot& slot : voices)
			{
				if (slot.in_use)
				{
					refresh_voice(slot);
				}
			}
			for (music_slot& slot : music)
			{
				if (slot.in_use)
				{
					refresh_music(slot);
				}
			}
		}

		//-----------------------------------------------------------------------------
		// voice lifecycle
		//-----------------------------------------------------------------------------

		// Resolves a voice_handle to its live slot, or nullptr when the handle is invalid (0 / out of range)
		// or stale (the slot was released or stolen and bumped its generation). The shared validation behind
		// fade_voice / voice_active / stop. The invalid handle 0 decodes to index -1, so it maps to nullptr too.
		voice_slot* slot_for(voice_handle handle)
		{
			const int index = static_cast<int>(handle & handle_index_mask) - 1;
			if (index < 0 || index >= voice_budget)
			{
				return nullptr;
			}
			voice_slot& slot = voices[static_cast<std::size_t>(index)];
			const std::uint32_t generation = handle >> handle_index_bits;
			if (!slot.in_use || slot.generation != generation)
			{
				return nullptr; // ended or stolen since the handle was issued
			}
			return &slot;
		}

		void release_voice(voice_slot& slot)
		{
			if (!slot.in_use)
			{
				return;
			}
			ma_sound_uninit(&slot.sound);
			ma_audio_buffer_uninit(&slot.buffer);
			slot.in_use = false;
			slot.stopping = false;
			++slot.generation; // outstanding handles to this slot are now stale
		}

		void release_music(music_slot& slot)
		{
			if (!slot.in_use)
			{
				return;
			}
			ma_sound_uninit(&slot.sound);
			ma_audio_buffer_uninit(&slot.buffer);
			slot.in_use = false;
			slot.track_id.clear();
			slot.fade = 0.0;
			slot.fade_direction = 0;
		}

		// a slot for a new voice: a free one, else steal the quietest non-looping (oldest breaks the
		// tie). Loops are protected - their handles are owned by screens; -1 when nothing can be taken.
		int acquire_slot()
		{
			for (int i = 0; i < voice_budget; ++i)
			{
				if (!voices[static_cast<std::size_t>(i)].in_use)
				{
					return i;
				}
			}
			int steal = -1;
			for (int i = 0; i < voice_budget; ++i)
			{
				const voice_slot& candidate = voices[static_cast<std::size_t>(i)];
				if (candidate.looping)
				{
					continue;
				}
				if (steal < 0)
				{
					steal = i;
					continue;
				}
				const voice_slot& best = voices[static_cast<std::size_t>(steal)];
				if (candidate.current_gain < best.current_gain ||
				    (candidate.current_gain == best.current_gain && candidate.started_at_ms < best.started_at_ms))
				{
					steal = i;
				}
			}
			if (steal >= 0)
			{
				log::debug("voice budget full - stealing '{}'", voices[static_cast<std::size_t>(steal)].id);
				release_voice(voices[static_cast<std::size_t>(steal)]);
			}
			return steal;
		}

		// picks this trigger's file: the base path or, when variations are declared, the next one in
		// round-robin order over [path, variations...].
		const std::string& select_path(const sound_catalog::sound_def& def)
		{
			if (def.variations.empty())
			{
				return def.path;
			}
			const std::size_t option_count = def.variations.size() + 1;
			std::size_t& next = round_robin[def.id];
			const std::size_t pick = next % option_count;
			next = (next + 1) % option_count;
			return pick == 0 ? def.path : def.variations[pick - 1];
		}

		// starts a voice for the definition. positional coords are world pixels; pass the listener
		// position for a flat trigger. `source` is the emitter the per-sound cap is counted against, and
		// `cap_policy` what a trigger past that cap does (voice_cap_policy). Returns the slot index or -1.
		int start_voice(const sound_catalog::sound_def& def, bool force_loop, double world_x, double world_y,
		                sound_source_id source = no_sound_source,
		                voice_cap_policy cap_policy = voice_cap_policy::refuse_newest)
		{
			if (!ready)
			{
				return -1;
			}
			const std::uint64_t now = now_milliseconds();
			const bool looping = def.loop || force_loop;
			// A LOOP IS NOT RATE-LIMITED. The cooldown guards against one trigger re-firing a one-shot; a loop
			// is one voice held until its owner stops it, so there is nothing to guard, and the fire crackle's
			// cooldown would otherwise refuse a second ground field lit within three seconds of the first.
			if (def.cooldown_ms > 0 && !looping)
			{
				const auto last = last_trigger.find(def.id);
				if (last != last_trigger.end() && now - last->second < static_cast<std::uint64_t>(def.cooldown_ms))
				{
#ifdef DEF_CLAUDE_TESTING
					record_sound_refused(def.id, source, refused_cooldown);
#endif
					return -1; // retriggered inside its cooldown window - the anti-spam guard
				}
			}
			// PER-SOUND, PER-EMITTER concurrency: how many copies of one id ONE source may have alive at
			// once (sound_def::max_voices, default sound_catalog::default_max_voices_per_sound = 2).
			//
			// The 1999 client capped each sound at 2; that cap was dropped when this mixer was built and is
			// REINSTATED here (user, 2026-08-02) because spells expose what the global budget cannot catch -
			// a volley fires its shots in a single frame, so eight bolts stack eight copies of one launch
			// sound instantly and it reads as a blare. It is a different lever from sound_def::cooldown_ms,
			// and both are needed: the cooldown is a RATE limit (a minimum gap between retriggers) that
			// simultaneous shots defeat entirely, while this bounds how many are audible together and does
			// nothing about a fast repeat over time.
			//
			// 2 is now the DEFAULT rather than an absolute, because it is wrong for a sound that overlaps
			// ITSELF by design: a running character's footfalls land every ~150 ms against a longer clip, so
			// a flat 2 refused every third step of their own run. Such a sound raises its own max_voices in
			// sounds.json and nothing else loses the blare guard.
			//
			// And the count matches BOTH the id and the emitter. Counting by id alone meant one nearby
			// runner held the entire footstep allowance for everybody, so no other player could be heard at
			// all - the cap is meant to keep one source from blaring, not to ration a sound across the
			// world. Thinning out a crowded town stays the GLOBAL voice budget's job (acquire_slot steals
			// the quietest, which drops the most distant footsteps first).
			//
			// Loops are exempt: a bed is one voice by construction, and the ambiance crossfade deliberately
			// runs two passes of the SAME id while it dissolves, which this would otherwise refuse.
			if (!looping)
			{
				int live = 0;
				voice_slot* oldest = nullptr;
				for (voice_slot& slot : voices)
				{
					if (slot.in_use && !slot.looping && !slot.stopping && slot.id == def.id &&
					    slot.source == source)
					{
						++live;
						if (oldest == nullptr || slot.started_at_ms < oldest->started_at_ms)
						{
							oldest = &slot;
						}
					}
				}
				// AT THE CAP, THE POLICY DECIDES WHICH COPY GOES. refuse_newest drops this trigger (below);
				// restart_oldest cuts the oldest copy this source has sounding and lets this one play - the 1999
				// rule (voice_cap_policy). The cut is a RELEASE, not a fade: the original stopped and rewound its
				// buffer outright, and a fade would leave the cut copy sounding under its replacement, one copy
				// past the cap, which is the stack the cap exists to prevent.
				if (live >= def.max_voices && cap_policy == voice_cap_policy::restart_oldest && oldest != nullptr)
				{
					log::debug("sound '{}' is at its cap of {} from source {} - restarting the oldest copy", def.id,
					           def.max_voices, source);
#ifdef DEF_CLAUDE_TESTING
					journal_record(journal_channel::audio_sound, "sound_stop", [&](journal_fields& fields)
					{
						fields.add("id", oldest->id)
							.add("looping", false)
							.add("source", source)
							.add("reason", stopped_restarted);
					});
#endif
					release_voice(*oldest);
					--live;
				}
				if (live >= def.max_voices)
				{
					// name the SOURCE as well as the sound: an id-only line could not tell "my own footsteps
					// are being dropped" from "someone else is eating the budget" (source 0 = no emitter).
					log::debug("sound '{}' already has {} voice(s) from source {} (max {}) - not stacking another",
					           def.id, live, source, def.max_voices);
#ifdef DEF_CLAUDE_TESTING
					record_sound_refused(def.id, source,
					                     source == no_sound_source ? refused_per_sound_cap : refused_per_source_cap);
#endif
					return -1;
				}
			}
			const bool positional = def.positional && has_listener;
			// NOR IS A LOOP SKIPPED FOR RANGE. The skip suits a one-shot, which is over before anyone could walk
			// close enough to hear it; a loop outlives its start, so a ground field streamed in past the edge of
			// hearing would stay silent for its whole life. It starts at zero gain instead (positional_gain is 0
			// past the radius) and comes up as the listener approaches.
			if (positional && !looping)
			{
				// the original skipped out-of-range sounds entirely rather than starting them silent
				const double tile_size = static_cast<double>(hb::shared::game::tile_pixels);
				const double dist_tiles = std::max(std::abs(world_x - listener_x), std::abs(world_y - listener_y)) / tile_size;
				if (dist_tiles >= audible_radius_tiles)
				{
#ifdef DEF_CLAUDE_TESTING
					record_sound_refused(def.id, source, refused_out_of_range);
#endif
					return -1;
				}
			}
			const audio::pcm_clip* clip = ensure_clip(select_path(def), def.channel);
			if (clip == nullptr)
			{
				return -1;
			}
			const int index = acquire_slot();
			if (index < 0)
			{
				log::debug("voice budget full of protected loops - '{}' dropped", def.id);
#ifdef DEF_CLAUDE_TESTING
				record_sound_refused(def.id, source, refused_budget_full);
#endif
				return -1;
			}
			voice_slot& slot = voices[static_cast<std::size_t>(index)];

			ma_audio_buffer_config buffer_config = ma_audio_buffer_config_init(
				ma_format_s16, clip->channels, clip->frame_count, clip->samples.data(), nullptr);
			buffer_config.sampleRate = clip->sample_rate;
			if (ma_audio_buffer_init(&buffer_config, &slot.buffer) != MA_SUCCESS)
			{
				log::warning("audio buffer init failed for '{}'", def.id);
				return -1;
			}
			// spatialization is computed HERE (the 2D 1999 pan/attenuation model), never by miniaudio's
			// 3D spatializer; pitch stays enabled only when the sound wants jitter (an optimization).
			ma_uint32 flags = MA_SOUND_FLAG_NO_SPATIALIZATION;
			if (def.pitch_jitter <= 0.0f)
			{
				flags |= MA_SOUND_FLAG_NO_PITCH;
			}
			if (ma_sound_init_from_data_source(&engine, &slot.buffer, flags, nullptr, &slot.sound) != MA_SUCCESS)
			{
				ma_audio_buffer_uninit(&slot.buffer);
				log::warning("voice init failed for '{}'", def.id);
				return -1;
			}

			slot.in_use = true;
			slot.looping = looping;
			slot.positional = def.positional;
			slot.stopping = false;
			slot.stop_fade_remaining = 0.0;
			slot.fade = 1.0f;         // default full; play_loop(fade_in) overrides to fade up from 0
			slot.fade_target = 1.0f;
			slot.fade_seconds = 0.0;
			slot.world_x = world_x;
			slot.world_y = world_y;
			slot.channel = def.channel;
			slot.base_gain = def.gain;
			slot.started_at_ms = now;
			slot.id = def.id;
			slot.source = source;
			// Every voice plays at its clip's NATURAL speed; only a sound that declares pitch_jitter is
			// resampled, a little either way per trigger. A caller-supplied rate used to scale this, for the
			// local caster's wind-up voice stretched to its cast time - reversed by the user (spells.md 4.82).
			slot.pitch = 1.0f;
			if (def.pitch_jitter > 0.0f)
			{
				std::uniform_real_distribution<float> jitter(-def.pitch_jitter, def.pitch_jitter);
				slot.pitch = 1.0f + jitter(rng);
			}
			if (slot.pitch != 1.0f)
			{
				ma_sound_set_pitch(&slot.sound, slot.pitch);
			}
			if (slot.looping)
			{
				ma_sound_set_looping(&slot.sound, MA_TRUE);
			}
			refresh_voice(slot);
			if (ma_sound_start(&slot.sound) != MA_SUCCESS)
			{
				release_voice(slot);
				log::warning("voice start failed for '{}'", def.id);
				return -1;
			}
			last_trigger[def.id] = now;
			log::debug("sound play: {} ({}){}", def.id, slot.looping ? "loop" : "one-shot",
			           slot.positional ? " positional" : "");
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::audio_sound, "sound_play", [&](journal_fields& fields)
			{
				// `pitch` is the resample applied: 1 is the clip's natural speed, and anything else is the sound's
				// own pitch_jitter - the one way a drain can tell a voice played unstretched (spells.md 4.82)
				fields.add("id", def.id)
					.add("source", source)
					.add("looping", slot.looping)
					.add("positional", slot.positional)
					.add("pitch", slot.pitch);
			});
#endif
			return index;
		}

		//-----------------------------------------------------------------------------
		// music deck
		//-----------------------------------------------------------------------------

		void start_music(const sound_catalog::sound_def& def)
		{
			// any currently-audible track fades out; if both decks are somehow busy, the quieter
			// (already-fading) one is cut to make room.
			int free_slot = -1;
			for (int i = 0; i < music_slot_count; ++i)
			{
				music_slot& slot = music[static_cast<std::size_t>(i)];
				if (slot.in_use)
				{
					slot.fade_direction = -1;
				}
				else if (free_slot < 0)
				{
					free_slot = i;
				}
			}
			if (free_slot < 0)
			{
				int cut = 0;
				for (int i = 1; i < music_slot_count; ++i)
				{
					if (music[static_cast<std::size_t>(i)].fade < music[static_cast<std::size_t>(cut)].fade)
					{
						cut = i;
					}
				}
				release_music(music[static_cast<std::size_t>(cut)]);
				free_slot = cut;
			}

			const audio::pcm_clip* clip = ensure_clip(def.path, def.channel);
			if (clip == nullptr)
			{
				return;
			}
			music_slot& slot = music[static_cast<std::size_t>(free_slot)];
			ma_audio_buffer_config buffer_config = ma_audio_buffer_config_init(
				ma_format_s16, clip->channels, clip->frame_count, clip->samples.data(), nullptr);
			buffer_config.sampleRate = clip->sample_rate;
			if (ma_audio_buffer_init(&buffer_config, &slot.buffer) != MA_SUCCESS)
			{
				log::warning("audio buffer init failed for music '{}'", def.id);
				return;
			}
			if (ma_sound_init_from_data_source(&engine, &slot.buffer,
			                                   MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_PITCH, nullptr,
			                                   &slot.sound) != MA_SUCCESS)
			{
				ma_audio_buffer_uninit(&slot.buffer);
				log::warning("music voice init failed for '{}'", def.id);
				return;
			}
			slot.in_use = true;
			slot.track_id = def.id;
			slot.fade = 0.0; // crossfades in from silence
			slot.fade_direction = 1;
			slot.base_gain = def.gain;
			ma_sound_set_looping(&slot.sound, MA_TRUE);
			refresh_music(slot);
			if (ma_sound_start(&slot.sound) != MA_SUCCESS)
			{
				release_music(slot);
				log::warning("music start failed for '{}'", def.id);
				return;
			}
			log::info("music playing: {}", def.id);
		}

		//-----------------------------------------------------------------------------
		// frame pump
		//-----------------------------------------------------------------------------

		void update(double frame_seconds)
		{
			if (!ready)
			{
				return;
			}
			const double step = std::clamp(frame_seconds, 0.0, max_update_step_seconds);
			for (voice_slot& slot : voices)
			{
				if (!slot.in_use)
				{
					continue;
				}
				if (!slot.looping && ma_sound_at_end(&slot.sound) == MA_TRUE)
				{
					release_voice(slot);
					continue;
				}
				if (slot.stopping)
				{
					slot.stop_fade_remaining -= step;
					if (slot.stop_fade_remaining <= 0.0)
					{
						release_voice(slot);
						continue;
					}
				}
				// the director fade ramp (crossfade / duck / fade-out-and-stop): move `fade` toward its
				// target linearly, then release the voice if it faded to silence on a zero target.
				if (slot.fade != slot.fade_target)
				{
					const float fade_step = static_cast<float>(step / std::max(slot.fade_seconds, min_fade_seconds));
					if (slot.fade < slot.fade_target)
					{
						slot.fade = std::min(slot.fade + fade_step, slot.fade_target);
					}
					else
					{
						slot.fade = std::max(slot.fade - fade_step, slot.fade_target);
					}
				}
				if (slot.fade_target <= 0.0f && slot.fade <= 0.0f)
				{
					release_voice(slot); // a crossfade-out / fade_out_and_stop reached silence
					continue;
				}
				// re-applies live volume/mute changes and tracks the moving listener (positional)
				refresh_voice(slot);
			}
			const double fade_step = step / music_crossfade_seconds;
			for (music_slot& slot : music)
			{
				if (!slot.in_use)
				{
					continue;
				}
				if (slot.fade_direction > 0)
				{
					slot.fade += fade_step;
					if (slot.fade >= 1.0)
					{
						slot.fade = 1.0;
						slot.fade_direction = 0;
					}
				}
				else if (slot.fade_direction < 0)
				{
					slot.fade -= fade_step;
					if (slot.fade <= 0.0)
					{
						release_music(slot);
						continue;
					}
				}
				refresh_music(slot);
			}
		}
	};

	//=============================================================================
	// sound_manager - the public face
	//=============================================================================

	sound_manager::sound_manager(const asset_archives& archives)
		: m_impl(std::make_unique<impl>())
	{
		m_impl->archives = &archives;
		// NON-FATAL by design: the 1999 client disabled audio when DirectSound failed; a headless or
		// device-less machine plays on silently rather than failing the boot.
		ma_engine_config engine_config = ma_engine_config_init();
		const ma_result result = ma_engine_init(&engine_config, &m_impl->engine);
		if (result != MA_SUCCESS)
		{
			log::warning("audio device init failed ({}) - running silent", ma_result_description(result));
			return;
		}
		m_impl->ready = true;
		log::info("audio device ready ({} Hz, {} channel(s), {} voice budget)",
		          ma_engine_get_sample_rate(&m_impl->engine), ma_engine_get_channels(&m_impl->engine),
		          voice_budget);
	}

	sound_manager::~sound_manager() = default;

	void sound_manager::update(double frame_seconds)
	{
		advance_ambiance_bed(frame_seconds);
		m_impl->update(frame_seconds);
	}

	void sound_manager::advance_ambiance_bed(double frame_seconds)
	{
		// Loop the persistent bed with a crossfade instead of ma_sound's hard seam: a crossfade before the
		// current pass ends, start a fresh pass of the SAME bed fading in and dissolve the old one out, so
		// the loop layers the tail over the head (the long front-end menu bed never clicks at its seam). A
		// swap to a different bed / silence is play_ambiance_bed's own crossfade, not this.
		if (m_ambiance_bed == invalid_voice_handle || m_ambiance_bed_id.empty() || m_ambiance_bed_length <= 0.0)
		{
			return;
		}
		m_ambiance_bed_elapsed += frame_seconds;
		if (m_ambiance_bed_elapsed >= m_ambiance_bed_length - ambiance_crossfade_seconds)
		{
			fade_out_and_stop(m_ambiance_bed, ambiance_crossfade_seconds);
			m_ambiance_bed = play_loop(m_ambiance_bed_id, ambiance_crossfade_seconds);
			m_ambiance_bed_elapsed = 0.0;
		}
	}

	void sound_manager::play(std::string_view sound_id, sound_source_id source)
	{
		// flat trigger: positional sounds play as if at the listener (centered, no attenuation)
		play(sound_id, m_impl->listener_x, m_impl->listener_y, source);
	}

	void sound_manager::play(std::string_view sound_id, double world_x, double world_y,
	                         sound_source_id source, voice_cap_policy cap_policy)
	{
		const sound_catalog::sound_def* def = sound_catalog::get(sound_id);
		if (def == nullptr)
		{
			return; // undeclared ids are harmless no-ops so trigger seams can precede their assets
		}
		static_cast<void>(m_impl->start_voice(*def, false, world_x, world_y, source, cap_policy));
	}

	voice_handle sound_manager::play_stoppable(std::string_view sound_id, double world_x, double world_y,
	                                           sound_source_id source)
	{
		const sound_catalog::sound_def* def = sound_catalog::get(sound_id);
		if (def == nullptr)
		{
			return invalid_voice_handle;
		}
		const int index = m_impl->start_voice(*def, false, world_x, world_y, source);
		if (index < 0)
		{
			return invalid_voice_handle;
		}
		const impl::voice_slot& slot = m_impl->voices[static_cast<std::size_t>(index)];
		return make_handle(index, slot.generation);
	}

	voice_handle sound_manager::play_loop(std::string_view sound_id)
	{
		return play_loop(sound_id, m_impl->listener_x, m_impl->listener_y);
	}

	voice_handle sound_manager::play_loop(std::string_view sound_id, double world_x, double world_y)
	{
		const sound_catalog::sound_def* def = sound_catalog::get(sound_id);
		if (def == nullptr)
		{
			return invalid_voice_handle;
		}
		const int index = m_impl->start_voice(*def, true, world_x, world_y);
		if (index < 0)
		{
			return invalid_voice_handle;
		}
		const impl::voice_slot& slot = m_impl->voices[static_cast<std::size_t>(index)];
		return make_handle(index, slot.generation);
	}

	voice_handle sound_manager::play_loop(std::string_view sound_id, double fade_in_seconds)
	{
		const voice_handle handle = play_loop(sound_id);
		if (handle == invalid_voice_handle)
		{
			return invalid_voice_handle;
		}
		// start silent and ramp up: the crossfade-in half of a bed swap.
		const int index = static_cast<int>(handle & handle_index_mask) - 1;
		impl::voice_slot& slot = m_impl->voices[static_cast<std::size_t>(index)];
		slot.fade = 0.0f;
		slot.fade_target = 1.0f;
		slot.fade_seconds = fade_in_seconds;
		m_impl->refresh_voice(slot); // apply the silent start this frame (no first-frame blip at full volume)
		return handle;
	}

	void sound_manager::fade_voice(voice_handle handle, float target, double seconds)
	{
		impl::voice_slot* slot = m_impl->slot_for(handle);
		if (slot == nullptr)
		{
			return; // invalid or stale handle - harmless no-op
		}
		slot->fade_target = std::clamp(target, 0.0f, 1.0f);
		slot->fade_seconds = seconds;
	}

	void sound_manager::fade_out_and_stop(voice_handle handle, double seconds)
	{
		// target 0: the pump releases the voice once the ramp reaches silence.
		fade_voice(handle, 0.0f, seconds);
	}

	double sound_manager::sound_length_seconds(std::string_view sound_id)
	{
		const sound_catalog::sound_def* def = sound_catalog::get(sound_id);
		if (def == nullptr)
		{
			return 0.0;
		}
		const audio::pcm_clip* clip = m_impl->ensure_clip(def->path, def->channel);
		return clip != nullptr ? clip->seconds() : 0.0;
	}

	bool sound_manager::voice_active(voice_handle handle) const
	{
		// m_impl is a pointer, so const on this method does not propagate to the slot it hands back;
		// we only read it here (the non-const return is fine for the mutating stop / fade_voice callers).
		return m_impl->slot_for(handle) != nullptr;
	}

	void sound_manager::play_ambiance_bed(std::string_view sound_id)
	{
		// already playing this bed: let it continue seamlessly across the screen change (never restart it)
		if (sound_id == m_ambiance_bed_id)
		{
			return;
		}
		if (m_ambiance_bed != invalid_voice_handle)
		{
			// a real crossfade: dissolve the old bed over the same window the new one fades in over, so
			// the swap is inaudible (an empty new id is simply a fade-out to silence).
			fade_out_and_stop(m_ambiance_bed, ambiance_crossfade_seconds);
			m_ambiance_bed = invalid_voice_handle;
		}
		m_ambiance_bed_id = std::string(sound_id);
		m_ambiance_bed_elapsed = 0.0;
		m_ambiance_bed_length = 0.0;
		if (!sound_id.empty())
		{
			// cache the length up front so advance_ambiance_bed knows when to fire the loop crossfade.
			m_ambiance_bed_length = sound_length_seconds(sound_id);
			m_ambiance_bed = play_loop(sound_id, ambiance_crossfade_seconds);
		}
	}

	void sound_manager::stop(voice_handle handle)
	{
		impl::voice_slot* slot = m_impl->slot_for(handle);
		if (slot == nullptr || slot->stopping)
		{
			return; // invalid/stale handle, or already fading out - harmless
		}
		slot->stopping = true;
		slot->stop_fade_remaining = voice_stop_fade_seconds;
		log::debug("sound stop: {} (fading out)", slot->id);
#ifdef DEF_CLAUDE_TESTING
		// the other half of sound_play, so a voice with a lifetime - a loop, a cut wind-up - can be seen to END
		journal_record(journal_channel::audio_sound, "sound_stop", [&](journal_fields& fields)
		{
			fields.add("id", slot->id).add("looping", slot->looping);
		});
#endif
	}

	void sound_manager::set_voice_position(voice_handle handle, double world_x, double world_y)
	{
		impl::voice_slot* slot = m_impl->slot_for(handle);
		if (slot == nullptr)
		{
			return; // invalid or stale handle - harmless no-op
		}
		slot->world_x = world_x;
		slot->world_y = world_y;
	}

	void sound_manager::play_music(std::string_view track_id)
	{
		const sound_catalog::sound_def* def = sound_catalog::get(track_id);
		if (def == nullptr)
		{
			log::debug("music track not declared: {}", track_id);
			return;
		}
		if (!m_impl->ready)
		{
			return;
		}
		for (const impl::music_slot& slot : m_impl->music)
		{
			if (slot.in_use && slot.track_id == track_id && slot.fade_direction >= 0)
			{
				return; // already the current track
			}
		}
		m_impl->start_music(*def);
	}

	void sound_manager::stop_music()
	{
		for (impl::music_slot& slot : m_impl->music)
		{
			if (slot.in_use)
			{
				slot.fade_direction = -1;
			}
		}
	}

	void sound_manager::play_ui_click()
	{
#ifdef DEF_CLAUDE_TESTING
		// This is the central UI activation seam every widget routes through, so it is also where the
		// journal learns that a click was CONSUMED by a control rather than falling through to the world.
		// The client has no named-button model, so the event says a button fired on this frame, not which
		// one - which is still what a driving agent needs to know its injected click landed.
		journal_record(journal_channel::ui_button, "button_activated", [](journal_fields& fields)
		{
			fields.add("via", "ui_click");
		});
#endif
		play(ui_click_sound_id);
	}

	void sound_manager::set_listener(double world_x, double world_y, double audible_radius_tiles)
	{
		m_impl->has_listener = true;
		m_impl->listener_x = world_x;
		m_impl->listener_y = world_y;
		if (audible_radius_tiles > 0.0)
		{
			// the caller supplies the raw VIEW half-extent; the edge margin is audio tuning and lives here
			m_impl->audible_radius_tiles = audible_radius_tiles * audible_radius_margin;
		}
	}

	void sound_manager::clear_listener()
	{
		m_impl->has_listener = false;
		m_impl->listener_x = 0.0;
		m_impl->listener_y = 0.0;
	}

	void sound_manager::apply_settings(const sound_settings& settings)
	{
		m_impl->settings = settings;
		if (m_impl->ready)
		{
			m_impl->refresh_all(); // live: currently-playing voices adopt the new mix immediately
		}
		log::debug("audio settings applied: master {}{}, ambiance {}{}, effect {}{}, music {}{}, ui {}{}",
		           settings.master_volume, settings.master_muted ? " (muted)" : "",
		           settings.volume(sound_channel::ambiance),
		           settings.muted(sound_channel::ambiance) ? " (muted)" : "",
		           settings.volume(sound_channel::effect),
		           settings.muted(sound_channel::effect) ? " (muted)" : "",
		           settings.volume(sound_channel::music),
		           settings.muted(sound_channel::music) ? " (muted)" : "",
		           settings.volume(sound_channel::ui), settings.muted(sound_channel::ui) ? " (muted)" : "");
	}

	bool sound_manager::device_ready() const
	{
		return m_impl->ready;
	}

} // namespace hb::client
