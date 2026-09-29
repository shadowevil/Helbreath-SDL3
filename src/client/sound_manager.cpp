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
#ifdef DEF_CLAUDE_TESTING
	void sound_manager::record_sound_refused(std::string_view sound_id, sound_source_id source, std::string_view reason)
	{
		journal_record(journal_channel::client_warnings, "sound_refused", [&](journal_fields& fields)
		{
			fields.add("id", sound_id).add("source", source).add("reason", reason);
		});
	}
#endif

	voice_handle sound_manager::make_handle(int index, std::uint32_t generation)
	{
		return (generation << handle_index_bits) | static_cast<voice_handle>(index + 1);
	}

	float sound_manager::positional_gain(double dist_tiles, double radius_tiles)
	{
		if (radius_tiles <= 0.0 || dist_tiles >= radius_tiles)
		{
			return 0.0f;
		}
		const double travelled = dist_tiles / radius_tiles; // 0 at the listener, 1 at the edge
		return static_cast<float>(std::pow(10.0, -(edge_attenuation_db * travelled) / decibels_per_decade));
	}

	std::uint64_t sound_manager::now_milliseconds()
	{
		return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
		                                      std::chrono::steady_clock::now().time_since_epoch())
		                                      .count());
	}

	//=============================================================================
	// impl - all miniaudio state, hidden from includers
	//=============================================================================

	// Defined here rather than in the header on purpose: it is the pimpl that keeps miniaudio out of includers.
	struct sound_manager::impl
	{
		enum class fade_direction : std::int8_t
		{
			out = -1,
			steady = 0,
			in = 1,
		};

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
			// the director fade over the mix (crossfade, duck): ramps toward fade_target; a 0 target releases
			float fade = 1.0f;
			float fade_target = 1.0f;
			double fade_seconds = 0.0;         // ramp duration for the current fade (0 = snap)
			float pitch = 1.0f;
			std::uint32_t generation = 0;      // bumped on release/steal to invalidate old handles
			std::uint64_t started_at_ms = 0;   // steal-oldest tiebreak
			float current_gain = 0.0f;         // last applied effective volume (steal-quietest metric)
			std::string id;                    // catalog id, for logs
			sound_source_id source = no_sound_source; // the emitter the per-sound cap counts against
		};

		// one music deck: the current track plus the previous one crossfading out.
		struct music_slot
		{
			ma_sound sound{};
			ma_audio_buffer buffer{};
			bool in_use = false;
			std::string track_id;
			double fade = 0.0;                 // 0..1 crossfade multiplier
			fade_direction direction = fade_direction::steady;
			float base_gain = 1.0f;
		};

		ma_engine engine{};
		bool ready = false;                    // device initialized; false = run silent
		const asset_archives* archives = nullptr; // where every ogg is read from (VFS: sounds/, music/)
		sound_settings settings;               // live mixer settings (applied per voice each update)
		bool has_listener = false;
		double audible_radius_tiles = default_audible_radius_tiles; // the camera half-extent, so it tracks zoom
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

		// The decoded PCM for a manifest-relative path, decoded from the archive on first use and kept resident.
		// A failure is negative-cached so it is not retried (and re-logged) every trigger; nullptr then.
		const audio::pcm_clip* ensure_clip(const std::string& relative_path, sound_channel channel)
		{
			const auto found = clips.find(relative_path);
			if (found != clips.end())
			{
				return found->second.empty() ? nullptr : &found->second;
			}
			const std::string entry = sound_catalog::archive_entry(channel, relative_path);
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
			// master mute gates the whole mix; each channel keeps its own settings underneath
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
			// the director fade layers on top; a stop fade and a director fade simply multiply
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

		// A handle's live slot, or nullptr when it is invalid (0 decodes to index -1) or stale (the slot was
		// released or stolen and bumped its generation).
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
			slot.direction = fade_direction::steady;
		}

		// A free slot, else the quietest one-shot stolen (oldest breaks a tie); loops are protected. -1 if none.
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

		// this trigger's file: the base path, or the next of [path, variations...] in round-robin order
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

		// Starts a voice (world pixels; the listener position for a flat trigger). `source` and `cap_policy`
		// drive the per-emitter cap. Returns the slot index, or -1 when refused.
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
			// a loop is not rate-limited: it is one held voice (a second ground field must still light)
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
			// Per-sound, PER-EMITTER cap (sound_def::max_voices; user, 2026-08-02): bounds how many copies one
			// source has audible at once, which a cooldown cannot. Loops are exempt (the bed crossfade runs two).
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
				// at the cap, restart_oldest RELEASES the oldest copy (a fade would sound one past the cap)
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
					// the SOURCE is named too, so my own dropped footsteps read apart from another's (0 = none)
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
			// out of range, a one-shot is skipped like the original's; a loop starts silent and fades up instead
			if (positional && !looping)
			{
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
			// the 2D pan/attenuation is ours, never miniaudio's 3D spatializer; pitch only when jitter needs it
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
			// natural speed, except a sound declaring pitch_jitter (no caller rate: spells.md 4.82)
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
				// `pitch` 1 is natural speed; anything else is the sound's own pitch_jitter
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
			// any audible track fades out; with both decks busy, the quieter (already-fading) one is cut
			int free_slot = -1;
			for (int i = 0; i < music_slot_count; ++i)
			{
				music_slot& slot = music[static_cast<std::size_t>(i)];
				if (slot.in_use)
				{
					slot.direction = fade_direction::out;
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
			slot.direction = fade_direction::in;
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
				// the director fade ramps linearly toward its target; a zero target releases at silence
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
				if (slot.direction == fade_direction::in)
				{
					slot.fade += fade_step;
					if (slot.fade >= 1.0)
					{
						slot.fade = 1.0;
						slot.direction = fade_direction::steady;
					}
				}
				else if (slot.direction == fade_direction::out)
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
		// NON-FATAL by design, as 1999 disabled audio on a DirectSound failure: no device plays on silently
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
		// a swap to a different bed (or silence) is play_ambiance_bed's crossfade; this only loops the same one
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
		impl::voice_slot& slot = *m_impl->slot_for(handle);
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

	void sound_manager::play_ambiance_bed(std::string_view sound_id)
	{
		// already playing this bed: let it continue seamlessly across the screen change (never restart it)
		if (sound_id == m_ambiance_bed_id)
		{
			return;
		}
		if (m_ambiance_bed != invalid_voice_handle)
		{
			// dissolve the old bed over the window the new one fades in over (an empty id just fades out)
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
			if (slot.in_use && slot.track_id == track_id && slot.direction != impl::fade_direction::out)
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
				slot.direction = impl::fade_direction::out;
			}
		}
	}

	void sound_manager::play_ui_click()
	{
#ifdef DEF_CLAUDE_TESTING
		// the journal learns here that a click was CONSUMED by a control (which one is not known here)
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
