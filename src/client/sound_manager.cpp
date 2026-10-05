#include "sound_manager.h"

#include "asset_archives.h"
#include "ogg_decode.h"
#include "sound_catalog.h"

#include "shared/game/tile_geometry.h" // tile_pixels (the world-pixels -> tiles conversion)
#include "shared/util/log.h"
#include "shared/util/units.h" // milliseconds_per_second (the folded refusal window)

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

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

		// A decoded one-shot in the cache; an empty clip negative-caches a file that failed to load.
		struct cached_clip
		{
			audio::pcm_clip clip;
			std::uint64_t last_used = 0;
			int live_voices = 0; // voices reading its samples; never evicted while any are
		};

		// A miniaudio data source decoding an OGG as it plays. miniaudio casts the source to its base, so the
		// base comes first and the type stays standard-layout.
		struct stream_source
		{
			ma_data_source_base base{};
			audio::ogg_stream* decoder = nullptr; // owned by the source_binding
		};
		static_assert(std::is_standard_layout_v<stream_source>, "miniaudio reads the source as its base");

		// What a voice reads from: a cached clip through its own buffer cursor, or a stream it owns alone.
		// Live only while the owning slot is in_use.
		struct source_binding
		{
			ma_audio_buffer buffer{};
			cached_clip* clip = nullptr;                // the pinned clip while buffer is live
			std::unique_ptr<audio::ogg_stream> decoder; // the stream's decoder
			std::unique_ptr<stream_source> stream;      // live when the sound streams

			[[nodiscard]] ma_data_source* source()
			{
				return stream != nullptr ? static_cast<ma_data_source*>(&stream->base)
				                         : static_cast<ma_data_source*>(&buffer);
			}
		};

		// one mixing voice: a miniaudio sound reading a cached clip or a stream. The ma_ objects are live
		// only while in_use.
		struct voice_slot
		{
			ma_sound sound{};
			source_binding binding;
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
			source_binding binding;
			bool in_use = false;
			std::string track_id;
			double fade = 0.0;                 // 0..1 crossfade multiplier
			fade_direction direction = fade_direction::steady;
			float base_gain = 1.0f;
#ifdef DEF_CLAUDE_TESTING
			bool stop_noted = false;           // music_stop already journalled for this play
#endif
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
		std::unordered_map<std::string, cached_clip> clips;            // path -> decoded one-shot
		std::size_t clip_bytes = 0;                                    // decoded bytes resident in clips
		std::uint64_t clip_clock = 0;                                  // LRU stamp source
		std::unordered_map<std::string, double> lengths;               // path -> seconds, from headers
		std::string desired_music;                                     // the track asked for, audible or not
#ifdef DEF_CLAUDE_TESTING
		std::string_view music_start_reason = music_started_requested; // what the next music_start journals
		// one sound id's out_of_range refusals inside its fold window: the source of the first, how many more
		struct refusal_fold
		{
			std::string id;
			sound_source_id source = no_sound_source;
			int folded = 0;
			double age_seconds = 0.0;
		};
		std::vector<refusal_fold> refusal_folds;

		// the first refusal of an id in a window is journalled as it happens; later ones only count
		void fold_out_of_range(std::string_view sound_id, sound_source_id source)
		{
			const auto open = std::find_if(refusal_folds.begin(), refusal_folds.end(),
			                               [sound_id](const refusal_fold& fold) { return fold.id == sound_id; });
			if (open != refusal_folds.end())
			{
				++open->folded;
				return;
			}
			refusal_folds.push_back(refusal_fold{std::string(sound_id), source, 0, 0.0});
			record_sound_refused(sound_id, source, refused_out_of_range);
		}

		// a closed window journals what it folded as ONE sound_refused carrying `count`, so no refusal is lost
		void flush_refusal_folds(double step_seconds)
		{
			for (refusal_fold& fold : refusal_folds)
			{
				fold.age_seconds += step_seconds;
				if (fold.age_seconds < refused_fold_window_seconds || fold.folded == 0)
				{
					continue;
				}
				journal_record(journal_channel::client_warnings, "sound_refused", [&](journal_fields& fields)
				{
					fields.add("id", fold.id)
						.add("source", fold.source)
						.add("reason", refused_out_of_range)
						.add("count", fold.folded)
						.add("window_ms", static_cast<int>(fold.age_seconds * hb::shared::units::milliseconds_per_second));
				});
			}
			std::erase_if(refusal_folds, [](const refusal_fold& fold)
			              { return fold.age_seconds >= refused_fold_window_seconds; });
		}
#endif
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

		// The file's compressed bytes from the archive set; empty when it is missing.
		[[nodiscard]] std::vector<std::uint8_t> read_file(const std::string& entry) const
		{
			return archives != nullptr ? archives->read_data(entry) : std::vector<std::uint8_t>{};
		}

		// The decoded PCM for a manifest-relative path, decoded from the archive on first use and kept up to
		// the cache budget. A failure is negative-cached so it is not retried (and re-logged); nullptr then.
		cached_clip* ensure_clip(const std::string& relative_path, sound_channel channel)
		{
			const auto found = clips.find(relative_path);
			if (found != clips.end())
			{
				found->second.last_used = ++clip_clock;
				return found->second.clip.empty() ? nullptr : &found->second;
			}
			const std::string entry = sound_catalog::archive_entry(channel, relative_path);
			audio::pcm_clip clip;
			if (!audio::decode_ogg_bytes(read_file(entry), clip, entry))
			{
				clips.emplace(relative_path, cached_clip{}); // negative-cache the failure
				return nullptr;
			}
			log::info("sound loaded: {} ({} ch, {} Hz, {:.2f} s)", relative_path, clip.channels,
			          clip.sample_rate, clip.seconds());
			clip_bytes += clip.bytes();
			const auto [inserted, unused] = clips.emplace(relative_path, cached_clip{std::move(clip), ++clip_clock, 0});
			static_cast<void>(unused);
			trim_clips(inserted->second);
			return &inserted->second;
		}

		// Evicts least-recently-used clips no voice is reading until the cache fits its budget; `keep` stays.
		void trim_clips(const cached_clip& keep)
		{
			while (clip_bytes > clip_cache_budget_bytes)
			{
				auto oldest = clips.end();
				for (auto it = clips.begin(); it != clips.end(); ++it)
				{
					const cached_clip& candidate = it->second;
					if (&candidate == &keep || candidate.live_voices > 0 || candidate.clip.empty())
					{
						continue;
					}
					if (oldest == clips.end() || candidate.last_used < oldest->second.last_used)
					{
						oldest = it;
					}
				}
				if (oldest == clips.end())
				{
					return; // everything left is playing; a later load trims again
				}
				log::debug("sound evicted: {}", oldest->first);
				clip_bytes -= oldest->second.clip.bytes();
				clips.erase(oldest);
			}
		}

		// A clip's length in seconds: the cached clip's, else its header's (read once and kept).
		double clip_length(const std::string& relative_path, sound_channel channel)
		{
			const auto cached = clips.find(relative_path);
			if (cached != clips.end() && !cached->second.clip.empty())
			{
				return cached->second.clip.seconds();
			}
			const auto known = lengths.find(relative_path);
			if (known != lengths.end())
			{
				return known->second;
			}
			const std::string entry = sound_catalog::archive_entry(channel, relative_path);
			const double seconds = audio::ogg_length_seconds(read_file(entry), entry);
			lengths.emplace(relative_path, seconds);
			return seconds;
		}

		//-----------------------------------------------------------------------------
		// sources
		//-----------------------------------------------------------------------------

		// Music and ambiance loops stream: they are long, and decoding one whole stalls the game thread.
		[[nodiscard]] static bool streams(sound_channel channel, bool looping)
		{
			return channel == sound_channel::music || (looping && channel == sound_channel::ambiance);
		}

		// The stream callbacks run on the audio thread, which alone touches the decoder once it plays.
		static ma_result stream_read(ma_data_source* source, void* frames_out, ma_uint64 frame_count,
		                             ma_uint64* frames_read)
		{
			stream_source& stream = *static_cast<stream_source*>(source);
			const std::uint64_t produced = stream.decoder->read(static_cast<std::int16_t*>(frames_out), frame_count);
			if (frames_read != nullptr)
			{
				*frames_read = produced;
			}
			return produced == 0 ? MA_AT_END : MA_SUCCESS;
		}

		static ma_result stream_seek(ma_data_source* source, ma_uint64 frame_index)
		{
			stream_source& stream = *static_cast<stream_source*>(source);
			return stream.decoder->seek(frame_index) ? MA_SUCCESS : MA_BAD_SEEK;
		}

		static ma_result stream_format(ma_data_source* source, ma_format* format, ma_uint32* channels,
		                               ma_uint32* sample_rate, ma_channel* channel_map, size_t channel_map_cap)
		{
			const stream_source& stream = *static_cast<stream_source*>(source);
			*format = ma_format_s16;
			*channels = stream.decoder->channels();
			*sample_rate = stream.decoder->sample_rate();
			if (channel_map != nullptr)
			{
				ma_channel_map_init_standard(ma_standard_channel_map_default, channel_map, channel_map_cap,
				                             stream.decoder->channels());
			}
			return MA_SUCCESS;
		}

		static ma_result stream_cursor(ma_data_source* source, ma_uint64* cursor)
		{
			*cursor = static_cast<stream_source*>(source)->decoder->cursor_frames();
			return MA_SUCCESS;
		}

		static ma_result stream_length(ma_data_source* source, ma_uint64* length)
		{
			*length = static_cast<stream_source*>(source)->decoder->length_frames();
			return *length == 0 ? MA_NOT_IMPLEMENTED : MA_SUCCESS;
		}

		static const ma_data_source_vtable stream_vtable;

		// Opens the file as a stream into `binding`, keeping its length for sound_length_seconds.
		bool bind_stream(source_binding& binding, const std::string& relative_path, sound_channel channel)
		{
			const auto failed = clips.find(relative_path);
			if (failed != clips.end() && failed->second.clip.empty())
			{
				return false; // negative-cached
			}
			const std::string entry = sound_catalog::archive_entry(channel, relative_path);
			auto decoder = std::make_unique<audio::ogg_stream>();
			if (!decoder->open(read_file(entry), entry))
			{
				clips.emplace(relative_path, cached_clip{});
				return false;
			}
			auto stream = std::make_unique<stream_source>();
			ma_data_source_config config = ma_data_source_config_init();
			config.vtable = &stream_vtable;
			if (ma_data_source_init(&config, &stream->base) != MA_SUCCESS)
			{
				log::warning("stream source init failed for '{}'", relative_path);
				return false;
			}
			stream->decoder = decoder.get();
			const double seconds =
				static_cast<double>(decoder->length_frames()) / static_cast<double>(decoder->sample_rate());
			lengths[relative_path] = seconds;
			log::debug("sound streaming: {} ({} ch, {} Hz, {:.2f} s)", relative_path, decoder->channels(),
			           decoder->sample_rate(), seconds);
			binding.decoder = std::move(decoder);
			binding.stream = std::move(stream);
			return true;
		}

		// Points `binding` at the cached clip, pinning it while the voice plays.
		bool bind_clip(source_binding& binding, const std::string& relative_path, sound_channel channel,
		               std::string_view id)
		{
			cached_clip* cached = ensure_clip(relative_path, channel);
			if (cached == nullptr)
			{
				return false;
			}
			const audio::pcm_clip& clip = cached->clip;
			ma_audio_buffer_config buffer_config = ma_audio_buffer_config_init(
				ma_format_s16, clip.channels, clip.frame_count, clip.samples.data(), nullptr);
			buffer_config.sampleRate = clip.sample_rate;
			if (ma_audio_buffer_init(&buffer_config, &binding.buffer) != MA_SUCCESS)
			{
				log::warning("audio buffer init failed for '{}'", id);
				return false;
			}
			binding.clip = cached;
			++cached->live_voices;
			return true;
		}

		bool bind_source(source_binding& binding, const std::string& relative_path, sound_channel channel,
		                 bool looping, std::string_view id)
		{
			if (streams(channel, looping))
			{
				return bind_stream(binding, relative_path, channel);
			}
			return bind_clip(binding, relative_path, channel, id);
		}

		// Only after the sound reading it is uninitialized: the audio thread has let go of it by then.
		static void release_binding(source_binding& binding)
		{
			if (binding.stream != nullptr)
			{
				ma_data_source_uninit(&binding.stream->base);
				binding.stream.reset();
				binding.decoder.reset();
				return;
			}
			if (binding.clip != nullptr)
			{
				ma_audio_buffer_uninit(&binding.buffer);
				--binding.clip->live_voices;
				binding.clip = nullptr;
			}
		}

		// Whether the music channel can be heard under the live settings; an inaudible track is not decoded.
		[[nodiscard]] bool music_audible() const
		{
			return !settings.master_muted && !settings.muted(sound_channel::music) &&
			       volume_fraction(settings.master_volume) > 0.0f &&
			       volume_fraction(settings.volume(sound_channel::music)) > 0.0f;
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
			release_binding(slot.binding);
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
			release_binding(slot.binding);
			slot.in_use = false;
			slot.track_id.clear();
			slot.fade = 0.0;
			slot.direction = fade_direction::steady;
#ifdef DEF_CLAUDE_TESTING
			slot.stop_noted = false;
#endif
		}

#ifdef DEF_CLAUDE_TESTING
		// One music_stop per play, when the track is told to go (the fade-out's end adds nothing).
		static void note_music_stop(music_slot& slot, std::string_view reason)
		{
			if (!slot.in_use || slot.stop_noted)
			{
				return;
			}
			slot.stop_noted = true;
			journal_record(journal_channel::audio_sound, "music_stop", [&](journal_fields& fields)
			{
				fields.add("id", slot.track_id).add("reason", reason);
			});
		}

		void note_all_music_stops(std::string_view reason)
		{
			for (music_slot& slot : music)
			{
				note_music_stop(slot, reason);
			}
		}
#endif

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
					fold_out_of_range(def.id, source);
#endif
					return -1;
				}
			}
			const std::string& path = select_path(def);
			// a one-shot that cannot load must not steal a voice first
			if (!streams(def.channel, looping) && ensure_clip(path, def.channel) == nullptr)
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
			if (!bind_source(slot.binding, path, def.channel, looping, def.id))
			{
				return -1;
			}
			// the 2D pan/attenuation is ours, never miniaudio's 3D spatializer; pitch only when jitter needs it
			ma_uint32 flags = MA_SOUND_FLAG_NO_SPATIALIZATION;
			if (def.pitch_jitter <= 0.0f)
			{
				flags |= MA_SOUND_FLAG_NO_PITCH;
			}
			if (ma_sound_init_from_data_source(&engine, slot.binding.source(), flags, nullptr, &slot.sound) != MA_SUCCESS)
			{
				release_binding(slot.binding);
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
#ifdef DEF_CLAUDE_TESTING
					note_music_stop(slot, music_stopped_replaced);
#endif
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
#ifdef DEF_CLAUDE_TESTING
				note_music_stop(music[static_cast<std::size_t>(cut)], music_stopped_cut);
#endif
				release_music(music[static_cast<std::size_t>(cut)]);
				free_slot = cut;
			}

			music_slot& slot = music[static_cast<std::size_t>(free_slot)];
			if (!bind_source(slot.binding, def.path, def.channel, true, def.id))
			{
				return;
			}
			if (ma_sound_init_from_data_source(&engine, slot.binding.source(),
			                                   MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_PITCH, nullptr,
			                                   &slot.sound) != MA_SUCCESS)
			{
				release_binding(slot.binding);
				log::warning("music voice init failed for '{}'", def.id);
				return;
			}
			slot.in_use = true;
			slot.track_id = def.id;
			slot.fade = 0.0; // crossfades in from silence
			slot.direction = fade_direction::in;
			slot.base_gain = def.gain;
#ifdef DEF_CLAUDE_TESTING
			slot.stop_noted = false;
#endif
			ma_sound_set_looping(&slot.sound, MA_TRUE);
			refresh_music(slot);
			if (ma_sound_start(&slot.sound) != MA_SUCCESS)
			{
				release_music(slot);
				log::warning("music start failed for '{}'", def.id);
				return;
			}
			log::info("music playing: {}", def.id);
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::audio_sound, "music_start", [&](journal_fields& fields)
			{
				fields.add("id", def.id).add("reason", music_start_reason);
			});
#endif
		}

		//-----------------------------------------------------------------------------
		// frame pump
		//-----------------------------------------------------------------------------

		void update(double frame_seconds)
		{
#ifdef DEF_CLAUDE_TESTING
			flush_refusal_folds(frame_seconds);
#endif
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

	const ma_data_source_vtable sound_manager::impl::stream_vtable{
		&impl::stream_read, &impl::stream_seek, &impl::stream_format, &impl::stream_cursor, &impl::stream_length,
		nullptr, // looping is the data source base's: it seeks back to the start at the end
		0,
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
		return m_impl->clip_length(def->path, def->channel);
	}

	void sound_manager::preload(std::string_view sound_id)
	{
		const sound_catalog::sound_def* def = sound_catalog::get(sound_id);
		if (def == nullptr || !m_impl->ready || impl::streams(def->channel, def->loop))
		{
			return;
		}
		static_cast<void>(m_impl->ensure_clip(def->path, def->channel));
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
			// the length tells advance_ambiance_bed when to fire the loop crossfade; opening the stream
			// first leaves it cached, so the file is read once
			m_ambiance_bed = play_loop(sound_id, ambiance_crossfade_seconds);
			m_ambiance_bed_length = sound_length_seconds(sound_id);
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
		m_impl->desired_music = std::string(track_id);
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
		if (!m_impl->music_audible())
		{
#ifdef DEF_CLAUDE_TESTING
			m_impl->note_all_music_stops(music_stopped_muted);
#endif
			fade_out_music();
			log::debug("music '{}' deferred until the music channel is audible", track_id);
			return;
		}
		m_impl->start_music(*def);
	}

	void sound_manager::stop_music()
	{
		m_impl->desired_music.clear();
#ifdef DEF_CLAUDE_TESTING
		m_impl->note_all_music_stops(music_stopped_stopped);
#endif
		fade_out_music();
	}

	void sound_manager::fade_out_music()
	{
		for (impl::music_slot& slot : m_impl->music)
		{
			if (slot.in_use)
			{
				slot.direction = impl::fade_direction::out;
			}
		}
	}

	void sound_manager::sync_music_to_settings()
	{
		if (!m_impl->ready)
		{
			return;
		}
		if (!m_impl->music_audible())
		{
			// nothing is heard, so nothing decodes: the wanted track restarts once the channel is audible
			for (impl::music_slot& slot : m_impl->music)
			{
#ifdef DEF_CLAUDE_TESTING
				impl::note_music_stop(slot, music_stopped_muted);
#endif
				m_impl->release_music(slot);
			}
			return;
		}
		if (m_impl->desired_music.empty())
		{
			return;
		}
		const std::string track_id = m_impl->desired_music;
#ifdef DEF_CLAUDE_TESTING
		m_impl->music_start_reason = music_started_audible; // a restart after the channel went quiet, not a new request
#endif
		play_music(track_id);
#ifdef DEF_CLAUDE_TESTING
		m_impl->music_start_reason = music_started_requested;
#endif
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
		sync_music_to_settings();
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

#ifdef DEF_CLAUDE_TESTING
	sound_manager::clip_cache_usage sound_manager::clip_cache_stats() const
	{
		clip_cache_usage usage;
		usage.bytes = m_impl->clip_bytes;
		usage.budget_bytes = clip_cache_budget_bytes;
		for (const auto& entry : m_impl->clips)
		{
			if (!entry.second.clip.empty())
			{
				++usage.entries;
			}
		}
		return usage;
	}
#endif

} // namespace hb::client
