#include "spell_player.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "asset_archives.h"
#include "camera.h"
#include "renderer.h"
#include "sound_bindings.h" // which sound a spell phase / an effect raises

#include "shared/game/tile_registry.h" // tile_pixels
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

// How hard a procedural bolt lights when the spell authors nothing. It cannot be derived - a bolt has no
// sheet to measure - and lightning is the brightest thing in a storm, so the default has to be generous
// rather than timid. A spell's own light block overrides it.
namespace
{
	// Only for a bolt whose spell authors no path_light of its own - spells.json is where the intent belongs
	// and Lightning already carries one. A ribbon concentrates its light along the channel, so this sits just
	// above 1.0: everything at or below that is capped by the multiply layer, and only the excess reaches the
	// over-expose tier where a strike can genuinely blow out.
	constexpr double beam_default_light_gain = 1.4;
	// A ceiling on the AUTHORED path_light. It bounds one factor of the channel's light and cannot bound the
	// light on its own, which its own comment used to claim: the intensity a bolt declares is
	// fade x path_light x gain, and `gain` arrives from the layer's light block - a different key, read
	// elsewhere in this file, with no ceiling of its own. Keep this as a sanity limit on the knob an author
	// types; the bound that actually holds is max_beam_light_intensity.
	constexpr double max_beam_path_light = 8.0;
	// THE CEILING THAT ACTUALLY HOLDS: the finished channel intensity, product and all. It is a pass COUNT as
	// much as a brightness - in_game_screen::draw_channel_light spends whatever the intensity puts past 1.0 as
	// whole additive passes, and it draws every pass PER SPINE SEGMENT. A bolt thinned to ~30 segments
	// therefore costs ~30 quads per pass, so an unbounded product is unbounded work inside one frame: a gain
	// of 400 against path_light 8 is ~3199 passes, ~96,000 quads. Bounded here, the worst a typo can do is
	// look too bright.
	constexpr double max_beam_light_intensity = 8.0;
	// How far a channel's light reaches SIDEWAYS, as a multiple of how fat the bolt is drawn. The lit air
	// around a channel is wider than the channel itself, and scaling from the drawn width means a fatter bolt
	// lights a wider swath without a second number to keep in step.
	//
	// BOUNDED TWICE, and both bounds earn their place: glow_width is authored unbounded, and an unbounded
	// ribbon read as a vague haze spread over the wall rather than a bolt lighting it (user, with a capture).
	// The second bound is relative - a light wider than the run it lights turns a short fork into a blob
	// bigger than the branch that cast it.
	constexpr double beam_light_width_gain = 5.0;
	// A safety against an absurd authored glow_width, not an active constraint.
	constexpr double max_beam_light_width = 160.0;
	// The narrowest a channel's light gets, as a HALF width - so the ribbon is twice this across. Tightened
	// from master's 200 px full width: the lit air around a strike should hug the channel, and a wider band
	// reads as a glowing stripe painted along the bolt rather than as light coming off it.
	constexpr double beam_min_channel_half_width = 38.0;
	constexpr double max_beam_light_width_per_length = 0.4;
}

namespace hb::client
{
	namespace
	{

		using hb::shared::game::tile_pixels;

		// data/spells.json - the client-side spell construction manifest (embedded in effects.hba via the recipe).
		constexpr std::string_view manifest_path = "data/spells.json";

		constexpr double min_flight_seconds = 0.05; // a same-tile cast still shows a brief travel
		constexpr double ground_ellipse_squash = 0.5; // scatter y-range vs x-range: 2:1 so it lands on the floor

		// HOW CLOSE TWO LANDINGS OF ONE CAST MUST BEGIN TO SOUND AS ONE (spell_player::emit_impact_sound). 50 ms is
		// about where two onsets stop fusing into one event for the ear, and it sits between the two things it has
		// to tell apart, as world.db authors them on 2026-09-10: a strike CLUSTER spread only by the distance ramp
		// (Mass Fire Strike's strikes land 33 ms per tile of reach apart, and the window chains across those steps)
		// and a strike SEQUENCE (Energy Strike's 80 ms stagger, never closer than 68 ms after its 6 ms ramp), whose
		// landings must still be heard one at a time.
		constexpr double coincident_impact_window_seconds = 0.05;

		// --- procedural bolts ---
		// The path walk, the strip texture and the draw are bolt_geometry.h's, shared with the status static. What
		// is left here is a strike's own: how its forks peel off, and how its locked shape is seeded.
		constexpr int max_bolt_forks = 6;
		constexpr double fork_alpha = 0.6;         // branches are dimmer than the main channel
		constexpr double fork_reach = 0.45;        // how far down the remaining drop a branch gets
		constexpr double fork_spread = 60.0;       // px a branch may wander sideways from straight down
		constexpr std::uint32_t locked_shape_salt = 0x10c1eu; // the frozen post-contact shape's seed mix

		// Read an authored tile pattern: `tiles` as [[dx, dy], ...] plus the `space` it is read in ("facing"
		// rotates it with the cast; "world", the default, is absolute). Two schema keys carry this same shape -
		// an emitter's pattern around one aim point, and a volley's per-shot aim pattern - and they already
		// share tile_step_offset for interpretation, so they share the reader too.
		void parse_tile_pattern(const nlohmann::json& block, std::vector<std::pair<int, int>>& tiles,
		                        bool& facing_space)
		{
			if (const auto ts = block.find("tiles"); ts != block.end() && ts->is_array())
			{
				for (const nlohmann::json& step : *ts)
				{
					if (step.is_array() && step.size() >= 2)
					{
						tiles.emplace_back(step[0].get<int>(), step[1].get<int>());
					}
				}
			}
			if (const auto space = block.find("space"); space != block.end() && space->is_string())
			{
				facing_space = space->get<std::string>() == "facing";
			}
		}

		// An area-uniform random point in an elliptical ring on the GROUND - 2:1, so a spread lands ACROSS
		// the isometric floor rather than reading as a circle. Radii in PIXELS; pass 0 for the inner one to
		// fill a disk. Three places wanted this (an emitter's scatter, a volley's disk spread, and a path
		// spread with nowhere to run), and each was free to apply the floor squash differently.
		void ground_ring_offset(std::mt19937& rng, double inner, double outer, double& dx, double& dy)
		{
			std::uniform_real_distribution<double> unit(0.0, 1.0);
			const double r = std::sqrt(unit(rng) * (outer * outer - inner * inner) + inner * inner);
			const double angle = unit(rng) * 2.0 * std::numbers::pi;
			dx = r * std::cos(angle);
			dy = r * std::sin(angle) * ground_ellipse_squash;
		}

		// Read an authored [r, g, b] colour. Left unchanged when the key is absent or malformed, so every
		// caller can seed `out` with its own default first. One reader, because the copies of this that grew
		// across the spell and effect loaders had already drifted on how they narrow an out-of-range channel.
		void parse_rgb(const nlohmann::json& block, const char* key, color& out)
		{
			const auto c = block.find(key);
			if (c == block.end() || !c->is_array() || c->size() < 3)
			{
				return;
			}
			const auto channel = [](const nlohmann::json& value)
			{ return static_cast<std::uint8_t>(std::clamp(value.get<int>(), 0, 255)); };
			out = color{channel((*c)[0]), channel((*c)[1]), channel((*c)[2]), 255};
		}

		// Ceiling on how many instances one layer may spawn. An authored `count` has no upper bound, and each
		// instance costs a live entry, a draw, a shadow and a light source every frame - so a mistyped count is
		// a frame-rate cliff rather than a visual oddity.
		constexpr int max_emitter_instances = 64;

		// The 8-way facing enum is clockwise, so a quarter turn (90 degrees) is two of its steps.
		constexpr int facing_count = 8;
		constexpr int facing_quarter_turn_steps = 2;

		// Ceiling on how long a spell may hold a repeating stage. This value will eventually arrive from the
		// server's content cache rather than being authored here, so it is data the client did not write and
		// cannot trust; a minute is well past any plausible spell (the 1999 fire spells ran 30 seconds).
		constexpr double max_stage_duration_ms = 60000.0;

		// EVERY authored time is milliseconds, and says so in its key name (`_ms`). Frame timing was already in
		// ms, so the old mix of seconds and ms meant remembering which was which per key; the suffix removes the
		// guess. Internally these still become seconds at parse, because the simulation runs in seconds.
		constexpr double ms_per_second = 1000.0;

		// Ceiling on an authored jitter, so a typo cannot strand instances far past the end of the cast, where
		// they would sit invisible for most of a minute.
		constexpr double max_jitter_ms = 30000.0;

		// Ceiling on an authored cast time. This one drives the movement LOCK, so an over-long value would root
		// the player with no way out - a tighter bound than the jitter ceiling is warranted.
		constexpr double max_cast_ms = 10000.0;

		// Ceiling on how long an impact may spend falling to the ground. A fall is a lead-in to the effect
		// actually playing, so an over-long one reads as a hang rather than a drop.
		constexpr double max_fall_ms = 5000.0;
		// The ceiling on an authored `hold_last_ms`. A tail is a BEAT at the end of an animation - a few hundred
		// milliseconds - so anything approaching this is a typo rather than an intent, and a layer held far
		// longer would be indistinguishable from one that never retires. A genuinely persistent effect is a
		// STAGED one (effects.json `stages` with a repeating middle), which is a different mechanism.
		constexpr double max_hold_last_ms = 3000.0;

		// The shortest a path RUN may be, so a cast at the caster's own feet still lays a line of instances
		// out the way they face rather than stacking every one on a single spot.
		constexpr double min_path_run_tiles = 1.0;

		// A path spread lays impacts down the whole cast, and the impact is what will carry damage - so the
		// near end of the band stands off from the caster rather than dropping on their own tile.
		constexpr double self_standoff_tiles = 2.0;
		// ...unless the cast was AIMED this close, in which case the player has chosen to stand in it and the
		// band runs the whole way as authored.
		constexpr double self_risk_radius_tiles = 3.0;

		// Ceiling on a SPELL-authored light gain. A gain is not a look, it is a multiplier that every consumer
		// spends as repeated additive passes - so it is a per-frame COST as much as a brightness (see
		// max_beam_light_intensity for what an unbounded one costs on a bolt). This sits well past anything
		// authored today - effects.json tops out at 2.5 and no spell overrides it at all - so it bounds a typo
		// and nothing an author meant.
		constexpr double max_layer_light_gain = 8.0;

		// Bounds on a bolt's phases, in ms. A leader flicker must be non-zero (it divides the leader phase).
		constexpr double min_beam_flicker_ms = 1.0;
		constexpr double max_beam_flicker_ms = 1000.0;
		constexpr double max_beam_surge_ms = 2000.0;
		constexpr double max_beam_hold_ms = 2000.0;
		constexpr double max_beam_fade_ms = 4000.0;

		// An OPTIONAL per-block blend override: "add" | "alpha" | "none". Absent/unknown -> nullopt (the effect's
		// own default blend is used). Mirrors the effects.json blend vocabulary ("blend" == alpha).
		std::optional<effect_player::blend_mode> parse_blend(const nlohmann::json& block)
		{
			if (!block.contains("blend"))
			{
				return std::nullopt;
			}
			const std::string name = block.value("blend", std::string{});
			if (name == "none")
			{
				return effect_player::blend_mode::none;
			}
			if (name == "alpha" || name == "blend")
			{
				return effect_player::blend_mode::alpha;
			}
			if (name == "add" || name == "additive")
			{
				return effect_player::blend_mode::additive;
			}
			return std::nullopt; // unknown -> fall back to the effect default
		}

	} // namespace

	double spell_player::jitter_spec::delay_of(int index, std::mt19937& rng) const
	{
		if (!enabled || index < 0)
		{
			return 0.0;
		}
		if (even)
		{
			return step * index; // deterministic: item 0 fires immediately, each next one a step later
		}
		// the FIRST item always fires at the window's start, so a cast visibly begins the moment it is cast
		// instead of waiting out a random draw; the rest spread over the window. An authored min > 0 is a
		// deliberate lead-in and is still honoured here.
		if (index == 0)
		{
			return min;
		}
		return std::uniform_real_distribution<double>(min, max)(rng);
	}

	double spell_player::jitter_spec::span(int count) const
	{
		if (!enabled || count <= 0)
		{
			return 0.0;
		}
		if (even)
		{
			return step * (count - 1); // the LAST item sets the span (a lone item fires at 0)
		}
		// random: any item beyond the first may draw the top of the window, but item 0 is pinned to `min`,
		// so a lone item never reaches `max` - reporting `max` there would over-lock the caster
		return count <= 1 ? min : max;
	}

	double spell_player::jitter_total_span(const spell_def& def)
	{
		// The widest emitter jitter any layer that CAN FIRE adds on top of the volley's own stagger. Only
		// layers a cast may actually reach count: 'single' always plays layers[0] alone, every other mode can
		// reach any layer (so the widest is the right bound), and an empty-effect layer spawns nothing at all.
		double widest_emitter = 0.0;
		for (const layer_group* group : {&def.projectile, &def.impact})
		{
			const std::size_t reachable = group->mode == layer_mode::single
			                                  ? std::min<std::size_t>(1, group->layers.size())
			                                  : group->layers.size();
			for (std::size_t i = 0; i < reachable; ++i)
			{
				const effect_layer& layer = group->layers[i];
				if (!layer_spawns(layer))
				{
					continue; // spawn_layer_instances skips these, so their jitter never plays
				}
				widest_emitter = std::max(widest_emitter, layer.position.jitter.span(layer_instance_count(layer)));
			}
		}
		return def.jitter.span(def.count) + widest_emitter;
	}

	bool spell_player::load(asset_archives& archives)
	{
		const std::vector<std::uint8_t> bytes = archives.read_data(manifest_path);
		if (bytes.empty())
		{
			log::warning("spells: {} not found (no spells)", manifest_path);
			return false;
		}
		nlohmann::json doc;
		try
		{
			doc = nlohmann::json::parse(bytes, nullptr, true, true); // ignore_comments = true
		}
		catch (const nlohmann::json::exception& error)
		{
			log::error("spells: cannot parse {}: {}", manifest_path, error.what());
			return false;
		}

		// --- parsing helpers (lambdas so they can build the private layer types) -----------------------
		const auto parse_mode = [](const std::string& name)
		{
			if (name == "single") return layer_mode::single;
			if (name == "order") return layer_mode::order;
			if (name == "random") return layer_mode::random;
			if (name == "random_cast") return layer_mode::random_cast;
			return layer_mode::all;
		};
		// An OPTIONAL time-spread: a bare number is an EVEN step (item k at k * step), an object {min, max} is
		// a RANDOM draw per item. Absent / malformed / non-positive leaves it disabled (every item at once).
		const auto parse_jitter = [](const nlohmann::json& block, const char* key)
		{
			jitter_spec spec;
			const auto it = block.find(key);
			if (it == block.end())
			{
				return spec;
			}
			// authored in ms, held in seconds (the sim's unit)
			if (it->is_number())
			{
				spec.step = std::clamp(it->get<double>(), 0.0, max_jitter_ms) / ms_per_second;
				spec.even = true;
				spec.enabled = spec.step > 0.0;
				return spec;
			}
			if (it->is_object())
			{
				const double min_ms = std::clamp(it->value("min", 0.0), 0.0, max_jitter_ms);
				spec.min = min_ms / ms_per_second;
				spec.max = std::clamp(it->value("max", 0.0), min_ms, max_jitter_ms) / ms_per_second;
				spec.even = false;
				spec.enabled = spec.max > 0.0;
			}
			return spec;
		};
		const auto parse_position = [&parse_jitter](const nlohmann::json& block, emitter_position& pos)
		{
			// legacy single "spawn_offset": [x, y] -> one anchor
			if (const auto off = block.find("spawn_offset");
			    off != block.end() && off->is_array() && off->size() >= 2)
			{
				pos.offsets = {{(*off)[0].get<double>(), (*off)[1].get<double>()}};
			}
			const auto p = block.find("position");
			if (p == block.end())
			{
				return;
			}
			if (const auto offs = p->find("offsets"); offs != p->end() && offs->is_array() && !offs->empty())
			{
				pos.offsets.clear();
				for (const nlohmann::json& o : *offs)
				{
					if (o.is_array() && o.size() >= 2)
					{
						pos.offsets.emplace_back(o[0].get<double>(), o[1].get<double>());
					}
				}
				if (pos.offsets.empty())
				{
					pos.offsets = {{0.0, 0.0}};
				}
			}
			pos.count = std::max(0, p->value("count", 0));
			if (const auto s = p->find("scatter"); s != p->end())
			{
				pos.scatter.enabled = s->value("enabled", false);
				pos.scatter.min_fraction = std::max(0.0, s->value("min", 0.0));
				pos.scatter.max_fraction = std::max(pos.scatter.min_fraction, s->value("max", 0.0));
			}
			// an explicit, deterministic tile pattern: [[dx, dy], ...] in whole tiles from the aim point
			parse_tile_pattern(*p, pos.tiles, pos.facing_space);
			// ...or an even run from the caster to the target, spanning whatever distance the cast covers
			pos.along_path = p->value("along_path", false);
			pos.start_tiles = std::max(0.0, p->value("start_tiles", 0.0)); // how far out the run begins
			if (pos.along_path && !pos.tiles.empty())
			{
				log::warning("an emitter asks for both a tile pattern and a path run - the path wins");
				pos.tiles.clear();
			}
			if (pos.facing_space && pos.offsets.size() > 1)
			{
				// the basis rotates `tiles` only, so mixing in several pixel anchors gives a half-rotated
				// pattern: the tiles swing with the facing while the anchors stay put
				log::warning("an emitter mixes facing-space tiles with explicit pixel offsets - only the tiles "
				             "rotate with the cast");
			}
			pos.jitter = parse_jitter(*p, "jitter_ms"); // spreads this emitter's instances over time
		};
		// An OPTIONAL procedural bolt on this layer. Both ends are always authored - each names the anchor
		// it hangs off ("caster" or "target") plus a pixel offset - so one shape serves a sky strike and a
		// bolt thrown from the hands.
		const auto parse_beam = [](const nlohmann::json& block, beam_spec& spec)
		{
			const auto b = block.find("beam");
			if (b == block.end() || !b->is_object())
			{
				return;
			}
			const auto read_end = [](const nlohmann::json& block2, const char* key, beam_end& end)
			{
				const auto e = block2.find(key);
				if (e == block2.end() || !e->is_object())
				{
					return;
				}
				end.anchor = e->value("anchor", std::string("target")) == "caster" ? cast_anchor::caster
				                                                                   : cast_anchor::target;
				if (const auto off = e->find("offset"); off != e->end() && off->is_array() && off->size() >= 2)
				{
					end.offset_x = (*off)[0].get<double>();
					end.offset_y = (*off)[1].get<double>();
				}
			};
			read_end(*b, "from", spec.from);
			read_end(*b, "to", spec.to);
			spec.splits = std::clamp(b->value("splits", spec.splits), 1, bolt_max_splits);
			spec.wander = std::max(0.0, b->value("wander", spec.wander));
			spec.roughness = std::clamp(b->value("roughness", spec.roughness), 0.3, 0.9);
			spec.forks = std::clamp(b->value("forks", spec.forks), 0, max_bolt_forks);
			spec.look.core_width = std::max(0.5, b->value("core_width", spec.look.core_width));
			spec.look.glow_width = std::max(0.5, b->value("glow_width", spec.look.glow_width));
			spec.flicker_seconds = std::clamp(b->value("flicker_ms", spec.flicker_seconds * ms_per_second),
			                                  min_beam_flicker_ms, max_beam_flicker_ms) / ms_per_second;
			spec.flashes = std::clamp(b->value("flashes", spec.flashes), 1, 60);
			spec.look.leader_alpha = std::clamp(b->value("leader_alpha", spec.look.leader_alpha), 0.0, 1.0);
			spec.surge_seconds = std::clamp(b->value("surge_ms", spec.surge_seconds * ms_per_second), 0.0,
			                                max_beam_surge_ms) / ms_per_second;
			spec.hold_seconds = std::clamp(b->value("hold_ms", spec.hold_seconds * ms_per_second), 0.0,
			                               max_beam_hold_ms) / ms_per_second;
			spec.fade_seconds = std::clamp(b->value("fade_ms", spec.fade_seconds * ms_per_second), 0.0,
			                               max_beam_fade_ms) / ms_per_second;
			// The bolt IS a field contributor again, so path_light is read once more. Clamped rather than
			// trusted: an authored intensity spends itself as repeated additive passes, so a typo must not cost
			// thousands of quads - though this clamp alone does not bound that, see max_beam_light_intensity.
			//
			// `peak_light` USED TO BE READ HERE, and is not any more. It was parsed, clamped, stored on the
			// spec and then read by nothing at all. A strike's impact is already an authored effect layer of
			// its own - bolt_impact, on all three lightning spells - carrying its own light block, so a second
			// intensity here had nothing left to mean. It is gone rather than wired up because wiring it would
			// mean a second emitter, which is what .claude/design/plans/partial/lighting-rework.md 1a exists to prevent. The
			// key is still present in spells.json (6.5 on lightning, 5.0 on the other two) where it is now
			// skipped as an unknown key - exactly as invisible as it already was.
			spec.path_light = std::clamp(b->value("path_light", spec.path_light), 0.0, max_beam_path_light);
			parse_rgb(*b, "core", spec.look.core);
			parse_rgb(*b, "glow", spec.look.glow);
			parse_rgb(*b, "hot", spec.look.hot);
			spec.look.hot_mix = std::clamp(b->value("hot_mix", spec.look.hot_mix), 0.0, 1.0);
			spec.look.hot_width_gain = std::clamp(b->value("hot_width_gain", spec.look.hot_width_gain), 1.0, 4.0);
			spec.enabled = true;
		};
		// Which spell is being parsed, for diagnostics - parse_layer runs a couple of lambdas deep and the
		// warnings below are useless without it.
		std::string current_spell;
		// Turn a layer's authored stage SELECTION into a resolved playback plan. The effect publishes named
		// stages; the spell says which it wants, in what order, and how long to hold the repeating one. An
		// absent selection leaves the plan empty, which every consumer reads as "play this layer the way it
		// always has" - that is what keeps the existing catalogue untouched.
		const auto resolve_plan = [&](const nlohmann::json& block, effect_layer& layer, bool is_projectile)
		{
			const auto selection = block.find("stages");
			if (selection == block.end())
			{
				return;
			}
			if (!selection->is_array() || layer.effect.empty())
			{
				log::warning("spell '{}' has a malformed stage selection - ignored", current_spell);
				return;
			}
			// A projectile's frames come from its own directional/looped model and its life is the flight
			// time, so stages there would parse and then quietly do nothing. Likewise a beam runs its own
			// phases. Say so rather than leaving the author wondering.
			if (is_projectile || layer.beam.enabled)
			{
				log::warning("spell '{}' declares stages on a {} layer - stages are impact-only, ignored",
				             current_spell, is_projectile ? "projectile" : "beam");
				return;
			}
			const std::span<const effect_player::stage_def> published = m_effects.stages_of(layer.effect);
			if (published.empty())
			{
				log::warning("spell '{}' selects stages but effect '{}' publishes none - ignored", current_spell,
				             layer.effect);
				return;
			}
			const double frame_ms = layer.frame_ms_resolved; // already resolved against the effect by parse_layer
			bool held_one = false;
			for (const nlohmann::json& entry : *selection)
			{
				// a bare string selects a stage as-is; an object carries its parameters
				std::string wanted;
				double duration_ms = 0.0;
				bool has_duration = false;
				if (entry.is_string())
				{
					wanted = entry.get<std::string>();
				}
				else if (entry.is_object())
				{
					if (const auto it = entry.find("id"); it != entry.end() && it->is_string())
					{
						wanted = it->get<std::string>();
					}
					if (const auto it = entry.find("duration_ms"); it != entry.end() && it->is_number())
					{
						duration_ms = std::clamp(it->get<double>(), 0.0, max_stage_duration_ms);
						has_duration = true;
					}
				}
				const auto found = std::find_if(published.begin(), published.end(),
				                                [&wanted](const effect_player::stage_def& s)
				                                { return s.id == wanted; });
				if (found == published.end())
				{
					log::warning("spell '{}' selects stage '{}', which effect '{}' does not publish - skipped",
					             current_spell, wanted, layer.effect);
					continue;
				}
				playback_stage stage;
				stage.frame_start = found->frame_start;
				stage.frame_count = found->frame_count;
				// only the FIRST repeating stage is held: a second would be a competing sequencer, and the
				// layer list already exists for composing several things
				stage.repeat = found->repeat && !held_one;
				if (found->repeat && held_one)
				{
					log::warning("spell '{}' holds more than one repeating stage of '{}' - only the first is "
					             "held, '{}' plays once",
					             current_spell, layer.effect, wanted);
				}
				if (stage.repeat)
				{
					held_one = true;
					// Round the hold UP to whole cycles so the closing stage always takes over from the top of
					// a loop rather than part-way through a frame, and so the time-based total can never
					// disagree with the frame-based walk.
					const double cycle = stage.frame_count * frame_ms;
					const double cycles = cycle > 0.0 ? std::ceil(duration_ms / cycle) : 0.0;
					stage.seconds = cycles * cycle / 1000.0;
				}
				else
				{
					stage.seconds = stage.frame_count * frame_ms / 1000.0;
					if (has_duration)
					{
						log::debug("spell '{}' gives stage '{}' a duration, but it does not repeat - ignored",
						           current_spell, wanted);
					}
				}
				layer.plan.push_back(stage);
			}
			if (layer.plan.empty())
			{
				log::warning("spell '{}' resolved no usable stages for '{}' - it plays the whole effect once",
				             current_spell, layer.effect);
				// fall back to the EFFECT's own window, not the layer's `frames` default of 1, so the failure
				// is "plays the whole thing" rather than a single frame that reads as broken art
				m_effects.window_of(layer.effect, layer.frame_start, layer.frames);
			}
		};
		const auto parse_layer = [&](const nlohmann::json& block, bool is_projectile)
		{
			effect_layer layer;
			layer.effect = block.value("effect", std::string{});
			layer.frame_start = std::max(0, block.value("frame_start", 0));
			layer.frames = std::max(1, block.value("frames", 1));
			if (block.contains("frame_ms"))
			{
				layer.frame_ms = std::max(1.0, block.at("frame_ms").get<double>());
			}
			layer.blend = parse_blend(block);
			if (block.contains("tint"))
			{
				color tint{255, 255, 255, 255};
				parse_rgb(block, "tint", tint);
				layer.tint = tint;
			}
			layer.spawn_height = std::max(0.0, block.value("spawn_height", 0.0));
			// authored to FALL from that height, on its own clock, instead of tapering across the flight
			layer.fall_seconds = std::clamp(block.value("fall_ms", 0.0), 0.0, max_fall_ms) / ms_per_second;
			// ...and how long its FINAL pose is then held before the instance retires. Capped for the reason
			// fall_ms is: an authored value orders of magnitude off is a typo, and a layer that held for a
			// minute would be indistinguishable from one that never retired at all.
			layer.hold_last_seconds =
				std::clamp(block.value("hold_last_ms", 0.0), 0.0, max_hold_last_ms) / ms_per_second;
			// where a projectile STARTS - the caster, or directly over the point it is going to land on
			if (const auto sp = block.find("spawn_point"); sp != block.end() && sp->is_string())
			{
				const bool overhead = sp->get<std::string>() == "target";
				// left at `caster` on an impact rather than stored and then ignored, so no reader ever has
				// to remember that the value is meaningless there
				if (overhead && !is_projectile)
				{
					log::warning("spell '{}' sets a spawn point on an impact layer - an impact already plays "
					             "at the target, so it is ignored",
					             current_spell);
				}
				else if (overhead)
				{
					layer.spawn_from = cast_anchor::target;
				}
			}
			if (layer.fall_seconds > 0.0 && layer.spawn_height <= 0.0)
			{
				log::warning("spell '{}' authors a fall with no spawn_height - there is no height to fall from",
				             current_spell);
			}
			// Properties of the EFFECT, not of this spell - cached here so the spawn and per-frame paths do
			// not have to look them up (every catalogue lookup allocates a string to hash). Branch rather
			// than value_or: its argument is eager, so value_or would pay for the lookup even when the layer
			// authored its own override. See effect_layer::one_per_tile and effect_layer::frame_ms_resolved.
			layer.one_per_tile = m_effects.one_per_tile(layer.effect);
			layer.frame_ms_resolved =
				layer.frame_ms.has_value() ? *layer.frame_ms : m_effects.frame_ms(layer.effect);
			// THE LIGHT. The effect's own block is the default; this spell overrides only what it names.
			if (const effect_player::effect_light* base = m_effects.light_for(layer.effect); base != nullptr)
			{
				layer.light_resolved = *base;
			}
			if (const auto light = block.find("light"); light != block.end())
			{
				if (light->is_boolean() || light->is_null())
				{
					// "light": false - this spell's use of the effect emits nothing, whatever the effect says
					layer.light_resolved.present = light->is_boolean() && light->get<bool>();
				}
				else if (light->is_number())
				{
					layer.light_resolved.present = true;
					layer.light_resolved.threshold = light->get<double>();
				}
				else if (light->is_object())
				{
					layer.light_resolved.present = true;
					if (const auto v = light->find("threshold"); v != light->end() && v->is_number())
					{
						layer.light_resolved.threshold = v->get<double>();
					}
					if (const auto v = light->find("gain"); v != light->end() && v->is_number())
					{
						// CLAMPED, where the rest of this block takes what it is given. A gain multiplies
						// every consumer's light and each of them spends the result as repeated additive
						// passes - the baked lightmaps through effect_player's over-expose split, a bolt
						// through the channel ribbon, which redraws every pass along the whole spine. A
						// mistyped 400 therefore does not come out 400 times too bright, it comes out as tens
						// of thousands of quads inside one frame. Warned as well as clamped: a value silently
						// ignored is a value that gets typed again, larger.
						const double authored = v->get<double>();
						if (authored < 0.0 || authored > max_layer_light_gain)
						{
							log::warning("spell '{}' authors a light gain of {} - clamped to {}", current_spell,
							             authored, max_layer_light_gain);
						}
						layer.light_resolved.gain = std::clamp(authored, 0.0, max_layer_light_gain);
					}
					if (const auto v = light->find("height"); v != light->end() && v->is_number())
					{
						layer.light_resolved.height = v->get<double>();
					}
					if (const auto v = light->find("tint");
					    v != light->end() && v->is_array() && v->size() >= 3)
					{
						layer.light_resolved.tint = color{(*v)[0].get<std::uint8_t>(),
						                                  (*v)[1].get<std::uint8_t>(),
						                                  (*v)[2].get<std::uint8_t>(), 255};
					}
					// see the same pair in effect_player: the new key wins, the old spelling still reads
					if (const auto v = light->find("produces_shadows"); v != light->end() && v->is_boolean())
					{
						layer.light_resolved.produces_shadows = v->get<bool>();
					}
					else if (const auto old = light->find("casts_shadow");
					         old != light->end() && old->is_boolean())
					{
						layer.light_resolved.produces_shadows = old->get<bool>();
					}
				}
			}
			// NOTE a spell can override the THRESHOLD, which re-derives from different pixels. That is
			// deliberate - a shared sheet used as a dim aura and as a bright burst wants different cores -
			// but it means the effect's bake is not reusable for that layer.
			//
			if (is_projectile && block.contains("repeat")) // accept true/false, or 1/0 for forgiveness
			{
				const nlohmann::json& repeat = block.at("repeat");
				layer.repeat = repeat.is_number() ? repeat.get<double>() != 0.0 : repeat.get<bool>();
			}
			parse_position(block, layer.position);
			parse_beam(block, layer.beam);
			// A BOLT LIGHTS BY DEFAULT. Its light cannot come from the catalogue: a beam layer names no
			// effect, so light_for() finds nothing and `present` stays false - which would leave every bolt in
			// the game emitting nothing at all (user: "the lightning still looks washed out by the night and
			// lacks a lot of glow"). Lightning is the brightest thing in a storm; it has to opt OUT, not in. A
			// spell's own light block above still overrides any of this.
			//
			// AFTER parse_beam, and that is the whole point: this rule used to sit ELEVEN LINES ABOVE it and
			// tested `beam.enabled` before anything had set it. It was therefore never true, no bolt ever
			// declared a light, and every downstream piece - the emitter, the path, the ribbon - looked broken
			// while being correct. Keep this below the parse.
			if (layer.beam.enabled && !layer.light_resolved.present)
			{
				layer.light_resolved.present = true;
				layer.light_resolved.gain = beam_default_light_gain;
			}
			resolve_plan(block, layer, is_projectile);
			return layer;
		};
		const auto parse_group = [&](const nlohmann::json& value, bool is_projectile)
		{
			layer_group group;
			if (value.is_array()) // a bare array of layers -> mode all
			{
				for (const nlohmann::json& l : value)
				{
					group.layers.push_back(parse_layer(l, is_projectile));
				}
			}
			else if (value.is_object() && value.contains("layers") && value.at("layers").is_array())
			{
				group.mode = parse_mode(value.value("mode", std::string("all")));
				for (const nlohmann::json& l : value.at("layers"))
				{
					group.layers.push_back(parse_layer(l, is_projectile));
				}
			}
			else if (value.is_object()) // a single-layer object (has "effect", or is an empty timing layer)
			{
				group.layers.push_back(parse_layer(value, is_projectile));
			}
			return group;
		};

		for (const nlohmann::json& record : doc.value("spells", nlohmann::json::array()))
		{
			spell_def def;
			def.id = record.value("id", std::string{});
			if (def.id.empty())
			{
				continue;
			}
			current_spell = def.id; // parse_layer reads this for its diagnostics
			// flight/volley config is spell-level; for the older schema it lived on the projectile object, so
			// fall back to reading it there when the spell-level key is absent.
			const nlohmann::json& proj = record.contains("projectile") ? record.at("projectile")
			                                                           : nlohmann::json::object();
			const bool proj_obj = proj.is_object();
			def.speed_tiles = std::max(0.1, record.value("speed_tiles", proj_obj ? proj.value("speed_tiles", 9.0)
			                                                                      : 9.0));
			def.count = std::max(1, record.value("count", proj_obj ? proj.value("count", 1) : 1));
			// volley timing: absent = every shot at once; a step or {min,max} streams them out
			def.jitter = parse_jitter(record, "jitter_ms");
			// guarded like parse_jitter: a non-numeric value would throw out of load() (only the parse itself
			// is caught), and an unclamped one would root the caster for minutes
			if (const auto cs = record.find("cast_ms"); cs != record.end() && cs->is_number())
			{
				def.cast_seconds = std::clamp(cs->get<double>(), 0.0, max_cast_ms) / ms_per_second;
			}
			// One `spread` block, read the same way wherever it appears - on the spell (the volley barrage) and
			// inside an `end_burst` (the climax's own cluster). Shared so the two can never drift on what a
			// shape name means.
			const auto parse_spread = [&](const nlohmann::json& sp, spread_spec& out)
			{
				out.enabled = sp.value("enabled", true); // presence turns it on unless explicitly false
				// a band down the whole cast line rather than a cluster at its end; the value is the band's
				// WIDTH, which is what its `radius` / `width` / `height` siblings each name too
				out.path_width_tiles = std::max(0.0, sp.value("path_width", 0.0));
				out.radius_tiles = std::max(0.0, sp.value("radius", 0.0));
				out.width_tiles = std::max(0.0, sp.value("width", 0.0));
				out.height_tiles = std::max(0.0, sp.value("height", 0.0));
				// an explicit per-shot aim pattern, in the same [[dx, dy]] form an emitter's tiles take
				parse_tile_pattern(sp, out.tiles, out.facing_space);
				if (out.facing_space && out.tiles.empty())
				{
					log::warning("spell '{}' asks for a facing-space spread but authors no tiles - the random "
					             "shapes are world-space, so the facing is ignored",
					             def.id);
				}
			};
			// area barrage: each of the volley's `count` shots aims at its own scattered ground point
			if (const auto sp = record.find("spread"); sp != record.end() && sp->is_object())
			{
				parse_spread(*sp, def.spread);
				// one shot per aim tile unless the spell states otherwise - the same rule an emitter pattern
				// follows, so a pattern covers itself without also having to restate its own length in `count`
				if (!def.spread.tiles.empty() && !record.contains("count"))
				{
					def.count = static_cast<int>(def.spread.tiles.size());
				}
			}
			// THE CLIMAX: an extra volley at the aim end, on top of whatever schedule got the cast there.
			// Parsed as a small spell of its own - count, jitter, spread - because that is exactly what it is;
			// it borrows the spell's projectile and impact layers rather than authoring a second set.
			if (const auto eb = record.find("end_burst"); eb != record.end() && eb->is_object())
			{
				def.end_burst.enabled = eb->value("enabled", true);
				def.end_burst.count = std::max(1, eb->value("count", 1));
				def.end_burst.jitter = parse_jitter(*eb, "jitter_ms");
				if (const auto sp = eb->find("spread"); sp != eb->end() && sp->is_object())
				{
					parse_spread(*sp, def.end_burst.spread);
					if (def.end_burst.spread.path_width_tiles > 0.0)
					{
						// a band is a property of the WAY to the target; a burst is what happens once it is
						// reached, so the key has nothing to measure here. Say so rather than reading it as
						// one of the shapes it is not.
						log::warning("spell '{}' authors path_width inside end_burst - a burst is a cluster at "
						             "one point, not a band along the cast, so it is ignored",
						             def.id);
						def.end_burst.spread.path_width_tiles = 0.0;
					}
				}
			}
			if (record.contains("projectile"))
			{
				def.projectile = parse_group(record.at("projectile"), true);
			}
			if (record.contains("impact"))
			{
				def.impact = parse_group(record.at("impact"), false);
			}
			m_list.push_back(spell_entry{def.id});
			m_defs.emplace(def.id, std::move(def));
		}
		log::info("spells: loaded {} spell(s) from {}", m_list.size(), manifest_path);
		return !m_list.empty();
	}

	void spell_player::preload(renderer& target, asset_archives& archives)
	{
		const auto preload_group = [&](const layer_group& group)
		{
			for (const effect_layer& layer : group.layers)
			{
				if (!layer.effect.empty())
				{
					m_effects.preload(layer.effect, target, archives);
				}
			}
		};
		for (const auto& [id, def] : m_defs)
		{
			preload_group(def.projectile);
			preload_group(def.impact);
		}
	}

	double spell_player::resolved_frame_ms(const effect_layer& layer) const
	{
		return layer.frame_ms_resolved;
	}

	double spell_player::layer_total_seconds(const effect_layer& layer, double hold_override) const
	{
		if (layer.beam.enabled)
		{
			return beam_total_seconds(layer.beam); // a bolt lives for its own four phases, not a frame window
		}
		double total = 0.0;
		if (layer.plan.empty())
		{
			total = layer.frames * resolved_frame_ms(layer) / ms_per_second;
		}
		else
		{
			for (const playback_stage& stage : layer.plan)
			{
				// A GROUND FIELD'S HOLD IS THE WIRE'S, and it replaces the authored one here and in
				// layer_frame_at's walk - the two must substitute it identically or the instance is retired
				// on one clock while it is drawn on another.
				total += stage.repeat && hold_override >= 0.0 ? hold_override : stage.seconds;
			}
		}
		// THE AUTHORED TAIL, added to whichever of the two branches produced the total: the hold happens
		// AFTER the window (or the plan) has played out, so it extends the life rather than competing with
		// it. Added before the fall floor and not after, so a layer that both falls and holds gets its hold
		// on top of the drop rather than having the drop swallow it.
		total += layer.hold_last_seconds;
		// A falling impact lives at least as long as its drop: an instance whose window ends in mid-air
		// would otherwise be retired before it ever reached the ground.
		return std::max(total, layer.fall_seconds);
	}

	double spell_player::flight_fraction(const live_fx& fx, double life)
	{
		if (fx.flight_seconds <= 0.0)
		{
			return 1.0; // nothing to be part-way through
		}
		return std::clamp(life / fx.flight_seconds, 0.0, 1.0);
	}

	double spell_player::instance_elevation(const live_fx& fx, double life) const
	{
		if (fx.layer == nullptr || fx.elevation <= 0.0)
		{
			return 0.0;
		}
		if (fx.layer->fall_seconds <= 0.0)
		{
			// no fall authored: a projectile's lift tapers away across its flight, an impact holds it
			return fx.is_projectile ? fx.elevation * (1.0 - flight_fraction(fx, life)) : fx.elevation;
		}
		if (life >= fx.layer->fall_seconds)
		{
			return 0.0; // landed, and it stays landed for whatever is left of its window
		}
		const double t = life > 0.0 ? life / fx.layer->fall_seconds : 0.0;
		// Constant acceleration: half the time elapsed covers only a QUARTER of the drop, so it reads as a
		// brief hang that turns into a plummet - which is what the 1999 shard did by holding still for its
		// first seven frames and then falling with a velocity that gained 4 every tick. Timing the drop on
		// its own clock rather than across the flight also means ice falls at the same rate whether it
		// lands two tiles away or twelve.
		return fx.elevation * (1.0 - t * t);
	}

	std::optional<int> spell_player::layer_frame_at(const effect_layer& layer, double life,
	                                                double hold_override) const
	{
		if (life < 0.0)
		{
			return std::nullopt; // not begun (its start_delay has not elapsed)
		}
		const double frame_ms = resolved_frame_ms(layer);
		if (layer.plan.empty())
		{
			const int step = static_cast<int>(life * 1000.0 / frame_ms);
			if (step >= layer.frames)
			{
				// PAST THE WINDOW, and there are two reasons the last pose may still be owed. A shard whose
				// tumble runs out before it lands holds it for the rest of the drop; an AUTHORED tail holds
				// it for its own hold_last_seconds, measured from the end of the window rather than from
				// the spawn - which is why the window's own length is added back here. Clamped to the final
				// frame rather than cycled, so a hold can never read as a stutter.
				const double window_seconds = layer.frames * frame_ms / ms_per_second;
				if (life < layer.fall_seconds || life < window_seconds + layer.hold_last_seconds)
				{
					return layer.frame_start + layer.frames - 1;
				}
				return std::nullopt; // finished - retired this frame by update
			}
			return layer.frame_start + step;
		}
		// walk the plan in order; `into` is how far this stage has got when we land inside one
		double into = life;
		for (const playback_stage& stage : layer.plan)
		{
			// the repeating stage runs for the WIRE's hold when a ground field supplied one, exactly as
			// layer_total_seconds sums it - see there for why the two must substitute alike
			const double seconds = stage.repeat && hold_override >= 0.0 ? hold_override : stage.seconds;
			if (into >= seconds)
			{
				into -= seconds;
				continue;
			}
			const int step = static_cast<int>(into * 1000.0 / frame_ms);
			// a repeating stage cycles its window; a plain one runs it once (and cannot overrun, since its
			// length IS its frame count - the clamp is belt and braces against a rounding edge)
			const int offset = stage.repeat ? step % std::max(1, stage.frame_count)
			                                : std::min(step, stage.frame_count - 1);
			return stage.frame_start + offset;
		}
		// Past the plan, and the same two reasons to still owe the final pose apply: a drop still in the air,
		// or an authored tail. `into` has had every stage's length subtracted from it by the walk above, so
		// it is already "how far past the end we are" and compares against the hold directly.
		if (life < layer.fall_seconds || into < layer.hold_last_seconds)
		{
			const playback_stage& last = layer.plan.back();
			return last.frame_start + last.frame_count - 1;
		}
		return std::nullopt; // past the end of the plan
	}

	bool spell_player::repeating_cycle(const effect_layer& layer, double& stage_start, double& cycle) const
	{
		stage_start = 0.0;
		cycle = 0.0;
		for (const playback_stage& stage : layer.plan)
		{
			if (stage.repeat)
			{
				cycle = stage.frame_count * resolved_frame_ms(layer) / ms_per_second;
				return cycle > 0.0;
			}
			stage_start += stage.seconds;
		}
		return false;
	}

	double spell_player::burn_cycle_offset(const effect_layer& layer, double life) const
	{
		// How far into the repeating stage's CURRENT cycle `life` sits. Measured against whichever layer is
		// driving the instance, so it survives being handed to a different spell's layer.
		double stage_start = 0.0;
		double cycle = 0.0;
		if (!repeating_cycle(layer, stage_start, cycle) || life <= stage_start)
		{
			return 0.0;
		}
		return std::fmod(life - stage_start, cycle);
	}

	double spell_player::round_up_to_cycles(double seconds, double cycle)
	{
		if (cycle <= 0.0)
		{
			return std::max(0.0, seconds);
		}
		return std::ceil(std::max(0.0, seconds) / cycle) * cycle;
	}

	spell_player::live_fx* spell_player::find_tile_instance(const effect_layer& layer, double world_x,
	                                                        double world_y)
	{
		const auto tile_of = [](double v) { return static_cast<int>(std::floor(v / tile_pixels)); };
		const int tile_x = tile_of(world_x);
		const int tile_y = tile_of(world_y);
		for (live_fx& fx : m_live)
		{
			// matched on the EFFECT, not the layer, so a Fire Wall landing across a Fire Pillar finds it -
			// what shares a tile is the fire itself, whichever spell laid it
			if (fx.is_projectile || fx.layer == nullptr || fx.layer->effect != layer.effect)
			{
				continue;
			}
			if (tile_of(fx.to_x + fx.off_x) != tile_x || tile_of(fx.to_y + fx.off_y) != tile_y)
			{
				continue;
			}
			return &fx;
		}
		return nullptr;
	}

	double spell_player::adopt_instance(live_fx& fx, const effect_layer& layer, int layer_order) const
	{
		// Where the burning flame currently sits inside its loop, measured against the layer that lit it.
		const double life = fx.elapsed - fx.start_delay;
		const double was_into = life < 0.0 ? 0.0 : burn_cycle_offset(*fx.layer, life);
		// The tile's fire now belongs to whoever placed it LAST: re-point the instance at the new
		// layer so it takes that spell's duration and tint, exactly as if it had lit it. A fire is one
		// object per tile, so a second cast re-ignites the one there rather than adding to it.
		fx.layer = &layer;
		fx.layer_order = layer_order; // it now draws in the NEW spell's authored order too
		fx.start_delay = 0.0; // it is already alight; its life restarts from now
		// Resume at the SAME point in the loop rather than from zero. Rewinding to zero would replay the
		// ignition, so a topped-up fire would visibly shrink and re-grow - the opposite of what
		// refreshing should look like.
		double stage_start = 0.0;
		double cycle = 0.0;
		if (!repeating_cycle(layer, stage_start, cycle))
		{
			fx.elapsed = 0.0; // no repeat: play it again from the top
			return 0.0;
		}
		const double phase = std::fmod(was_into, cycle);
		fx.elapsed = stage_start + phase;
		return phase;
	}

	bool spell_player::refresh_tile_instance(const effect_layer& layer, int layer_order, double world_x,
	                                         double world_y)
	{
		live_fx* burning = find_tile_instance(layer, world_x, world_y);
		if (burning == nullptr)
		{
			return false;
		}
		(void)adopt_instance(*burning, layer, layer_order);
		// A LOCAL CAST HANDS BACK THE AUTHORED PLAN. If the instance it just adopted was a server field cell,
		// its wire hold and its cell key belong to a hazard that no longer owns this tile - keeping either
		// would leave a fire the server can still name but the caster now owns, and a later vanish would cut
		// short a flame the vanish has nothing to do with.
		burning->hold_override = -1.0;
		burning->field_cell_id = 0;
		burning->field_id = 0;
		return true;
	}

	void spell_player::ensure_beam_texture(renderer& target) const
	{
		if (m_beam_texture == nullptr)
		{
			m_beam_texture = make_bolt_strip(target);
		}
	}

	world_point spell_player::beam_point(const beam_end& end, const live_fx& fx)
	{
		// The target end carries the instance's emitter offset, as every other draw path does; the caster end
		// does not, because that offset describes where the burst lands, not where the caster stands. Without
		// this a patterned emitter would fan its sprites across the tiles while stacking every bolt on one spot.
		const bool from_caster = end.anchor == cast_anchor::caster;
		// the caster end is the launch point (from_x/from_y); a projectile never mutates it, so there is no
		// second copy of it to fall out of step
		return world_point{(from_caster ? fx.from_x : fx.to_x + fx.off_x) + end.offset_x,
		                   (from_caster ? fx.from_y : fx.to_y + fx.off_y) + end.offset_y};
	}

	double spell_player::beam_total_seconds(const beam_spec& spec)
	{
		return spec.flicker_seconds * spec.flashes + spec.surge_seconds + spec.hold_seconds
		       + spec.fade_seconds;
	}

	spell_player::beam_phase spell_player::beam_phase_at(const beam_spec& spec, double life)
	{
		beam_phase out;
		const double leader = spec.flicker_seconds * spec.flashes;
		if (life < 0.0 || life >= beam_total_seconds(spec))
		{
			return out;
		}
		out.alive = true;
		if (life < leader)
		{
			// groping downward: a fresh shape every flicker, dim, nothing lit yet
			out.alpha = spec.look.leader_alpha;
			out.shape_step = static_cast<int>(life / std::max(0.001, spec.flicker_seconds));
			return out;
		}
		out.locked = true; // contact - the shape freezes for the rest of the strike
		const double after = life - leader;
		if (after < spec.surge_seconds)
		{
			// the return stroke climbs the channel; brightness rises with how much of it is lit
			out.lit_fraction = after / std::max(0.001, spec.surge_seconds);
			out.alpha = spec.look.leader_alpha + (1.0 - spec.look.leader_alpha) * out.lit_fraction;
			return out;
		}
		out.lit_fraction = 1.0;
		const double held = after - spec.surge_seconds;
		if (held < spec.hold_seconds)
		{
			out.alpha = 1.0; // solid, at peak
			return out;
		}
		const double fading = (held - spec.hold_seconds) / std::max(0.001, spec.fade_seconds);
		out.alpha = std::max(0.0, 1.0 - fading);
		return out;
	}

	// ONE BUILD PER FRAME, kept on the instance. This used to live inside draw_beam, which meant the geometry
	// did not exist until the draw - and the light is declared BEFORE the draw, so it had nothing to follow
	// and fell back to a disc at the impact. Both readers now share this one result.
	void spell_player::rebuild_bolt_geometry(live_fx& fx, double life)
	{
		fx.bolt_path.clear();
		fx.bolt_forks.clear();
		if (fx.layer == nullptr || !fx.layer->beam.enabled)
		{
			return;
		}
		const beam_spec& spec = fx.layer->beam;
		const beam_phase phase = beam_phase_at(spec, life);
		if (!phase.alive)
		{
			return;
		}
		// the shape re-rolls each leader flicker, then LOCKS on contact - so the surge, hold and fade all
		// burn the same channel instead of strobing a new one
		const std::uint32_t shape_seed =
			fx.seed ^ (phase.locked ? locked_shape_salt : static_cast<std::uint32_t>(phase.shape_step) * 2654435761u);
		std::mt19937 rng(shape_seed);
		const world_point a = beam_point(spec.from, fx);
		const world_point b = beam_point(spec.to, fx);
		build_bolt_path(fx.bolt_path, a, b, spec.splits, spec.wander, spec.roughness, rng);
		if (fx.bolt_path.size() < 3)
		{
			return; // too short to hang a fork off
		}

		// forks: branches that peel off a point on the channel and die out short of the ground. They consume
		// the SAME rng in the SAME order the draw used to, so the shapes are unchanged.
		std::uniform_real_distribution<double> unit01(0.0, 1.0);
		for (int f = 0; f < std::clamp(spec.forks, 0, max_bolt_forks); ++f)
		{
			const std::size_t at = static_cast<std::size_t>(unit01(rng) * (fx.bolt_path.size() - 2)) + 1;
			const world_point root = fx.bolt_path[at];
			// head off at an angle, covering a fraction of the remaining drop
			const double remain_x = b.x - root.x;
			const double remain_y = b.y - root.y;
			const double spread = (unit01(rng) * 2.0 - 1.0) * fork_spread;
			const world_point tip{root.x + remain_x * fork_reach + spread, root.y + remain_y * fork_reach};
			std::vector<world_point> branch;
			build_bolt_path(branch, root, tip, spec.splits - 2, spec.wander * 0.5, spec.roughness, rng);
			fx.bolt_forks.push_back(std::move(branch));
		}
	}

	void spell_player::draw_beam(const live_fx& fx, renderer& target, const camera& view, double life) const
	{
		const beam_spec& spec = fx.layer->beam;
		const beam_phase phase = beam_phase_at(spec, life);
		if (!phase.alive || phase.alpha <= 0.0 || fx.bolt_path.empty())
		{
			return;
		}
		ensure_beam_texture(target);
		if (m_beam_texture == nullptr)
		{
			return;
		}
		draw_bolt_path(target, *m_beam_texture, view, fx.bolt_path, spec.look, phase.alpha, phase.lit_fraction);
		for (const std::vector<world_point>& branch : fx.bolt_forks)
		{
			draw_bolt_path(target, *m_beam_texture, view, branch, spec.look, phase.alpha * fork_alpha,
			               phase.lit_fraction);
		}
	}

	double spell_player::cast_length(std::string_view spell_id) const
	{
		const auto it = m_defs.find(std::string(spell_id));
		if (it == m_defs.end())
		{
			return 0.0;
		}
		// an authored cast time wins outright (0 = free to move while it plays); otherwise the caster stands
		// through however long the cast streams for. Branch rather than value_or: its argument is eager, so
		// value_or would run the whole layer walk even when the override makes it dead.
		if (it->second.cast_seconds)
		{
			return *it->second.cast_seconds;
		}
		return jitter_total_span(it->second);
	}

	int spell_player::projectile_frame(const effect_layer& layer, int dir, double life) const
	{
		const int per_dir = m_effects.frames_per_direction(layer.effect);
		// directional sheet: walk this facing's block. plain layer: animate its frame_start/frames window, so an
		// overlay (e.g. a glow riding the missile) plays its own frames instead of freezing on frame 0.
		const int window = per_dir > 0 ? per_dir : std::max(1, layer.frames);
		const int base = per_dir > 0 ? dir * per_dir : layer.frame_start;
		int step = static_cast<int>(life * 1000.0 / resolved_frame_ms(layer));
		if (!layer.repeat)
		{
			step = std::min(step, window - 1); // play once then hold the last frame
		}
		return base + step % window;
	}

	std::vector<const spell_player::effect_layer*> spell_player::active_layers(const layer_group& group,
	                                                                          int /*shot_index*/, int cast_pick) const
	{
		if (group.layers.empty())
		{
			return {};
		}
		const int n = static_cast<int>(group.layers.size());
		switch (group.mode)
		{
		case layer_mode::single:
			return {&group.layers[0]};
		case layer_mode::order:
		case layer_mode::random_cast:
			return {&group.layers[static_cast<std::size_t>(std::clamp(cast_pick, 0, n - 1))]};
		case layer_mode::random:
		{
			const int pick = static_cast<int>(m_rng() % static_cast<std::uint32_t>(n)); // re-rolled per shot
			return {&group.layers[static_cast<std::size_t>(pick)]};
		}
		case layer_mode::all:
		default:
		{
			std::vector<const effect_layer*> all;
			all.reserve(group.layers.size());
			for (const effect_layer& l : group.layers)
			{
				all.push_back(&l);
			}
			return all;
		}
		}
	}

	bool spell_player::layer_spawns(const effect_layer& layer)
	{
		return !layer.effect.empty() || layer.beam.enabled;
	}

	bool spell_player::travels_from_caster(const spell_def& def)
	{
		for (const effect_layer& layer : def.projectile.layers)
		{
			if (layer_spawns(layer) && layer.spawn_from == cast_anchor::caster)
			{
				return true; // something leaves the caster's hand, so there is a flight to fit to a deadline
			}
		}
		return false;
	}

	int spell_player::layer_instance_count(const effect_layer& layer, bool server_owns_footprint)
	{
		// one per authored anchor - or per TILE when a tile pattern is given, so a pattern covers itself
		// exactly without also having to state its own length in `count`
		const std::size_t anchors = std::max<std::size_t>(1, layer.position.offsets.size());
		if (server_owns_footprint && layer_states_footprint(layer))
		{
			// THE COUNT BELONGS TO THE PATTERN. On a footprint layer the number states how many steps the
			// pattern takes, so keeping it once the pattern is gone would stack the whole run on one point -
			// ten earth rocks on a single tile, staggered 25 ms apart, which is a strobe rather than a wave.
			// The anchors are pixels and survive, so a layer that authored several nudged copies keeps them.
			return std::min(static_cast<int>(anchors), max_emitter_instances);
		}
		const int pattern = static_cast<int>(std::max(anchors, layer.position.tiles.size()));
		return std::min(layer.position.count > 0 ? layer.position.count : pattern, max_emitter_instances);
	}

	void spell_player::tile_step_offset(const std::pair<int, int>& step, hb::shared::game::direction dir,
	                                    bool facing_space, double& off_x, double& off_y)
	{
		int tile_dx = step.first;
		int tile_dy = step.second;
		if (facing_space)
		{
			// a = forward, b = right of the cast. "Right" is the facing turned a quarter circle, which in an
			// 8-way clockwise enum is simply two steps on - and that reproduces the 1999 wall table exactly,
			// so a line across the facing lands on the tiles the original used.
			using hb::shared::game::direction;
			const auto quarter_turn = static_cast<direction>(
				(static_cast<int>(dir) + facing_quarter_turn_steps) % facing_count);
			const hb::shared::game::tile_delta forward = hb::shared::game::direction_delta(dir);
			const hb::shared::game::tile_delta right = hb::shared::game::direction_delta(quarter_turn);
			tile_dx = step.first * forward.dx + step.second * right.dx;
			tile_dy = step.first * forward.dy + step.second * right.dy;
		}
		off_x = tile_dx * tile_pixels;
		off_y = tile_dy * tile_pixels;
	}

	void spell_player::spawn_layer_instances(const effect_layer& layer, int layer_order, bool is_projectile,
	                                         hb::shared::game::direction dir, double from_x, double from_y,
	                                         double to_x, double to_y, double flight, double start_delay,
	                                         double cast_launch_height, std::string_view sound_on_first,
	                                         bool server_owns_footprint, std::uint64_t cast_key)
	{
		if (!layer_spawns(layer))
		{
			return; // an empty layer is a no-op (an absent projectile is just a travel timer for the impact)
		}
		const double radius = layer.position.scatter.enabled ? m_effects.sprite_radius(layer.effect) : 0.0;
		const std::size_t anchors = std::max<std::size_t>(1, layer.position.offsets.size());
		// THE TILE-SPACE PLACEMENT, OFF ON A WIRE BEAT. Resolved once into two locals rather than checked at
		// each of the two branches below, so the emitter can never end up half-suppressed - a run whose
		// `along_path` was ignored while its `tiles` still fired would be a shape nobody authored. The header
		// carries why a resolved beat suppresses these two and keeps everything else.
		const bool replay_pattern = !server_owns_footprint;
		static const std::vector<std::pair<int, int>> no_tiles;
		const std::vector<std::pair<int, int>>& tiles = replay_pattern ? layer.position.tiles : no_tiles;
		const bool run_along_path = layer.position.along_path && replay_pattern;
		const int instances = layer_instance_count(layer, server_owns_footprint);
		// A path run's geometry is the same for every instance it lays, so resolve it once rather than per
		// instance: where the run begins, how far it reaches, and which way it points.
		double run_unit_x = 0.0;
		double run_unit_y = 0.0;
		double run_start = 0.0;
		double run_span = 0.0;
		if (run_along_path)
		{
			double path_x = to_x - from_x;
			double path_y = to_y - from_y;
			double length = std::hypot(path_x, path_y);
			if (length <= 0.0)
			{
				// cast at their own feet: no line to run along, so it runs one step the way they face
				tile_step_offset({1, 0}, dir, true, path_x, path_y);
				length = std::hypot(path_x, path_y);
			}
			if (length > 0.0)
			{
				// Hold the first instance clear of the caster - unless they aimed INSIDE the standoff,
				// which is them choosing to stand in it, and the run starts at their feet instead.
				const double standoff = layer.position.start_tiles * tile_pixels;
				run_start = standoff < length ? standoff : 0.0;
				run_span = std::max(length - run_start, min_path_run_tiles * tile_pixels);
				run_unit_x = path_x / length;
				run_unit_y = path_y / length;
			}
		}
		for (int k = 0; k < instances; ++k)
		{
			const std::pair<double, double>& anchor = layer.position.offsets[static_cast<std::size_t>(k) % anchors];
			double off_x = anchor.first;
			double off_y = anchor.second;
			if (run_along_path)
			{
				// step k of the run. Offsets here are measured from the TARGET, so each instance carries
				// however much of the gap is still between it and the aim point.
				const double t = instances > 1 ? static_cast<double>(k) / (instances - 1) : 1.0;
				const double along = run_start + run_span * t;
				off_x += from_x + run_unit_x * along - to_x;
				off_y += from_y + run_unit_y * along - to_y;
			}
			else if (!tiles.empty())
			{
				// walk the authored pattern in order, so the covered tiles are identical on every cast
				const std::pair<int, int>& step = tiles[static_cast<std::size_t>(k) % tiles.size()];
				double tile_x = 0.0;
				double tile_y = 0.0;
				tile_step_offset(step, dir, layer.position.facing_space, tile_x, tile_y);
				off_x += tile_x;
				off_y += tile_y;
			}
			if (layer.position.scatter.enabled && radius > 0.0)
			{
				// the authored fractions are of the effect's OWN sprite radius, so a spread scales with it
				double scatter_x = 0.0;
				double scatter_y = 0.0;
				ground_ring_offset(m_rng, layer.position.scatter.min_fraction * radius,
				                   layer.position.scatter.max_fraction * radius, scatter_x, scatter_y);
				off_x += scatter_x;
				off_y += scatter_y;
			}
			// a sustained ground effect is one per tile: top the burning one up rather than laying a second
			if (layer.one_per_tile && !is_projectile
			    && refresh_tile_instance(layer, layer_order, to_x + off_x, to_y + off_y))
			{
				continue;
			}
			live_fx fx;
			fx.layer = &layer;
			fx.is_projectile = is_projectile;
			fx.dir = static_cast<int>(dir);
			fx.from_x = from_x;
			fx.from_y = from_y;
			fx.to_x = to_x;
			fx.to_y = to_y;
			fx.off_x = off_x;
			fx.off_y = off_y;
			// a projectile lifts by its spawn_height (or the cast default) and tapers to the ground; an impact
			// holds a constant lift (e.g. a firework high overhead)
			fx.elevation = layer.spawn_height > 0.0 ? layer.spawn_height
			                                        : (is_projectile ? cast_launch_height : 0.0);
			fx.flight_seconds = flight;
			fx.layer_order = layer_order; // the world pass's tie-break for co-located layers
			fx.seed = m_rng();            // this instance's own bolt shape
			// this layer's emitter jitter staggers ITS OWN instances - so a firework's fountains go off one
			// after another. It does NOT reach across groups: the projectile and impact groups are spawned by
			// separate calls that each read their own layer, so a stagger authored on a projectile does not
			// carry to the burst it causes. An impact meant to trail its missile must author a matching jitter
			// itself, and in EVEN mode (random would re-draw and desync the pair).
			fx.start_delay = start_delay + layer.position.jitter.delay_of(k, m_rng);
			fx.elapsed = 0.0;
			// ONE impact sound per shot, on the first instance only. An emitter can lay a dozen instances
			// (a scattered burst, a tile pattern) and they are one event, not a dozen - sounding each would
			// be a blare that the concurrency cap would then have to paper over.
			if (k == 0)
			{
				fx.impact_sound = std::string{sound_on_first};
			}
			fx.cast_key = cast_key;
			m_live.push_back(fx);
		}
	}

	void spell_player::warn_unknown_display_id(std::string_view spell_id) const
	{
		// The EMPTY id is not a fault and must stay silent: world.db seeds `display_id ''` deliberately for
		// statuses and spells whose cast has no art at all (0097's three status rows say so in as many
		// words), and warning about those would be a boot-time scroll of expected lines.
		if (spell_id.empty())
		{
			return;
		}
		if (!m_warned_unknown_ids.insert(std::string(spell_id)).second)
		{
			return; // already reported - one line per id, not one per cast
		}
		hb::log::warning(
			"spell display id '{}' is not in data/spells.json - this cast draws nothing. The server's "
			"spells.display_id and the client display catalog have drifted; the spell still resolves and "
			"still deals its damage, it is only invisible.",
			spell_id);
	}

	void spell_player::cast(std::string_view spell_id, hb::shared::game::direction dir, double from_x,
	                        double from_y, double to_x, double to_y, double launch_height)
	{
		const auto it = m_defs.find(std::string(spell_id));
		if (it == m_defs.end())
		{
			warn_unknown_display_id(spell_id);
			return; // unknown spell - nothing to draw, but no longer silent about it
		}
		// A LOCAL cast starts NOW and composes its own layer picks: no server arrival to hit, and no beat
		// naming a look. Those are exactly the two things the wire entry point below supplies. It also states
		// no footprint, so the authored spread is the whole specification - the dev Magic page has no
		// world.db row behind it and must keep playing exactly what spells.json says.
		play_volley(it->second, it->first, spell_id, dir, from_x, from_y, to_x, to_y, launch_height, 0.0,
		            volley_variant_compose, false, true, 0.0, 0.0, m_next_local_cast_key++);
	}

	void spell_player::cast_volley_beat(std::string_view spell_id, hb::shared::game::direction dir,
	                                    double from_x, double from_y, double to_x, double to_y,
	                                    double launch_height, double delay_seconds, int variant,
	                                    bool play_launch_sound, double block_width_tiles,
	                                    double block_height_tiles, std::uint32_t cast_id)
	{
		const auto it = m_defs.find(std::string(spell_id));
		if (it == m_defs.end())
		{
			warn_unknown_display_id(spell_id);
			return; // unknown display id - nothing to draw, but no longer silent about it
		}
		play_volley(it->second, it->first, spell_id, dir, from_x, from_y, to_x, to_y, launch_height,
		            std::max(0.0, delay_seconds), variant, true, play_launch_sound, block_width_tiles,
		            block_height_tiles, cast_id);
	}

	void spell_player::play_volley(const spell_def& def, const std::string& journal_id,
	                               std::string_view spell_id, hb::shared::game::direction dir, double from_x,
	                               double from_y, double to_x, double to_y, double launch_height,
	                               double base_delay, int variant, bool delay_is_arrival,
	                               bool play_launch_sound, double block_width_tiles,
	                               double block_height_tiles, std::uint64_t cast_key)
	{
		// THE FOOTPRINT IS THE SERVER'S, exactly as the climax's already is (cast_end_burst). The authored
		// `spread` says the volley SCATTERS; the row says how far, because the row is what the damage is
		// computed from - so retuning a spell's area in world.db moves the shots with it in one edit and the
		// drawn burst can no longer sit inside the damaged box (spells.md 4.33).
		//
		// A SPELL THAT AUTHORS NO SPREAD IS LEFT ALONE, and that is the rule, not an omission. meteor_strike
		// and chill_wind are `single_at_aim` because they depict ONE event over a wide footprint - one meteor,
		// one gust - and scattering their single shot into the box would move the meteor off the tile the
		// player aimed at. The art says whether a spell scatters; the server says how far.
		const spread_spec spread =
			def.spread.enabled ? with_stated_footprint(def.spread, block_width_tiles, block_height_tiles)
			                   : def.spread;
#ifdef DEF_CLAUDE_TESTING
		// one event for the whole cast, at the caster - a volley is one throw, not one per shot
		journal_record(journal_channel::visual_effect, "spell_start", [&](journal_fields& fields)
		{
			fields.add("id", journal_id)
				.add("from_x", from_x)
				.add("from_y", from_y)
				.add("to_x", to_x)
				.add("to_y", to_y)
				.add("shots", def.count)
				.add("area_w", spread.width_tiles)
				.add("area_h", spread.height_tiles)
				.add("arrival", delay_is_arrival);
		});
#else
		(void)journal_id;
#endif
		// The `launch` binding sounds ONCE for the whole cast, at the caster: for most volleys the original
		// raised its launch sound from the effect's creation rather than per missile. The spells it voiced
		// shot by shot bind `shot_launch` instead, which spawn_shot sounds as each shot leaves (spells.md
		// 4.82). The impact is resolved here too but carried on the instances, since it must not sound until
		// the burst it belongs to actually begins (see live_fx::impact_sound).
		if (play_launch_sound)
		{
			emit_sound(sound_bindings::spell_launch(spell_id), from_x, from_y);
		}
		const std::string_view impact_sound = sound_bindings::spell_impact(spell_id);
		const std::string_view shot_launch_sound = sound_bindings::spell_shot_launch(spell_id);
		// resolve the once-per-cast layer pick for order / random_cast (advances the group's round-robin)
		const auto cast_pick = [&](const layer_group& group)
		{
			if (group.layers.empty())
			{
				return 0;
			}
			const int n = static_cast<int>(group.layers.size());
			if (group.mode == layer_mode::order)
			{
				const int pick = group.order_next % n;
				group.order_next = (group.order_next + 1) % n; // mutable: the NEXT cast advances
				return pick;
			}
			if (group.mode == layer_mode::random_cast)
			{
				return static_cast<int>(m_rng() % static_cast<std::uint32_t>(n));
			}
			return 0;
		};
		// A BEAT'S `variant` OVERRIDES THE PICK, and only when the server actually named one. A resolved beat
		// carries the look the server chose, which is precisely what an `order` / `random_cast` group's cast
		// pick means - so a named variant is used for both groups. `volley_variant_compose` (a local cast, and
		// a beat that named nothing) falls through to composing the pick here, which is what makes a one-beat
		// wire cast draw the same volley the dev Magic page does rather than pinning every group to layer 0.
		const bool named_variant = variant != volley_variant_compose && variant != 0;
		const int proj_pick = named_variant ? variant : cast_pick(def.projectile);
		const int impact_pick = named_variant ? variant : cast_pick(def.impact);
		std::uniform_real_distribution<double> unit(0.0, 1.0);
		// A path spread's band is the same for every shot in the volley - only the two random draws inside
		// it vary - so the geometry resolves once here rather than per shot.
		const double band = spread.path_width_tiles * tile_pixels;
		const double path_x = to_x - from_x;
		const double path_y = to_y - from_y;
		const double path_length = std::hypot(path_x, path_y);
		// The impact carries the damage, so it must not land on the caster's own tile: the band starts a
		// short way out. Aiming deliberately close is a different matter - inside the risk radius the
		// player has accepted standing in it, so the band runs the whole way and may well cover them. It
		// always spans at least its own width, so a cast onto the next tile still lays a patch rather than
		// stacking every shot on one spot.
		const double band_near =
			path_length > self_risk_radius_tiles * tile_pixels ? self_standoff_tiles * tile_pixels : 0.0;
		const double band_far = std::max(path_length, band_near + band);
		const double band_unit_x = path_length > 0.0 ? path_x / path_length : 0.0;
		const double band_unit_y = path_length > 0.0 ? path_y / path_length : 0.0;
		for (int i = 0; i < def.count; ++i)
		{
			// a spread volley aims each shot at its OWN ground point - an authored tile of the pattern, or a
			// random point in a disk of `radius` tiles / a `width` x `height` rectangle around the target. The
			// shot's projectile and impact share it, so the missiles fan out and each bursts where it lands.
			// A plain spell keeps the single aim point.
			double shot_to_x = to_x;
			double shot_to_y = to_y;
			if (spread.enabled)
			{
				if (!spread.tiles.empty())
				{
					// deterministic: shot k always lands on entry k, so the footprint is learnable. The pattern
					// resolves against the CAST direction, not this shot's own - a fan must stay a fan.
					const std::pair<int, int>& step =
						spread.tiles[static_cast<std::size_t>(i) % spread.tiles.size()];
					double tile_x = 0.0;
					double tile_y = 0.0;
					tile_step_offset(step, dir, spread.facing_space, tile_x, tile_y);
					shot_to_x += tile_x;
					shot_to_y += tile_y;
				}
				else if (spread.path_width_tiles > 0.0)
				{
					if (path_length <= 0.0)
					{
						// aimed at their own feet: there is no line to run along, so the patch becomes a disk
						// of the same width. Without this every shot piles onto the one tile under the caster.
						double disk_x = 0.0;
						double disk_y = 0.0;
						ground_ring_offset(m_rng, 0.0, 0.5 * band, disk_x, disk_y);
						shot_to_x = from_x + disk_x;
						shot_to_y = from_y + disk_y;
					}
					else
					{
						// anywhere on the way to the target, not around it: pick a point along the cast
						// line, then push it sideways. The lateral axis is the path's own perpendicular, so
						// the band stays the same width whichever way the caster faces.
						const double along = band_near + unit(m_rng) * (band_far - band_near);
						const double offset = (unit(m_rng) * 2.0 - 1.0) * 0.5 * band;
						shot_to_x = from_x + band_unit_x * along - band_unit_y * offset;
						shot_to_y = from_y + band_unit_y * along + band_unit_x * offset * ground_ellipse_squash;
					}
				}
				else if (spread.width_tiles > 0.0 && spread.height_tiles > 0.0)
				{
					// ONE reading of width x height, shared with a burst's cluster: a rectangle in whole tiles,
					// rotated with the cast when the block asks for facing space. This branch used to squash
					// its depth by the floor ellipse and the burst's did not, so the same authored pair was two
					// different blocks depending on which key it sat under. Unifying them is also what lets a
					// STATED footprint arrive here: with_stated_footprint turns the server's box into exactly
					// this pair, so the volley and the climax place their shots by one piece of code.
					double rect_x = 0.0;
					double rect_y = 0.0;
					cluster_offset(spread, i, dir, rect_x, rect_y);
					shot_to_x += rect_x;
					shot_to_y += rect_y;
				}
				else if (spread.radius_tiles > 0.0)
				{
					double disk_x = 0.0;
					double disk_y = 0.0;
					ground_ring_offset(m_rng, 0.0, spread.radius_tiles * tile_pixels, disk_x, disk_y);
					shot_to_x += disk_x;
					shot_to_y += disk_y;
				}
			}
#ifdef DEF_CLAUDE_TESTING
			// WHERE EACH SHOT ACTUALLY LANDS, in tiles from the beat's own tile. It is the only way to measure
			// the drawn footprint against the damaged one: a `spawn_point: target` shot spawns some 220 world
			// px ABOVE its impact and falls into it, so a screenshot shows the art nowhere near the tiles it
			// is about to cover, and the capture latency means the frame caught is rarely the frame wanted.
			journal_record(journal_channel::visual_effect, "spell_shot", [&](journal_fields& fields)
			{
				fields.add("id", journal_id)
					.add("shot", i)
					.add("dx_tiles", (shot_to_x - to_x) / tile_pixels)
					.add("dy_tiles", (shot_to_y - to_y) / tile_pixels);
			});
#endif
			// timing: no jitter fires every shot at once; a step or {min,max} streams them out one after another
			//
			// `base_delay` is 0 for a local cast, so the authored jitter IS the delay and nothing moves. On the
			// wire path it is the beat's ARRIVAL, and the jitter rides ON TOP of it: the volley's own rhythm is
			// preserved while the whole thing is pinned to the instant the server applies the damage, instead
			// of starting at the resolve and landing a flight early (spells.md 4.44).
			spawn_shot(def, i, dir, from_x, from_y, shot_to_x, shot_to_y, spread.enabled,
			           base_delay + def.jitter.delay_of(i, m_rng), launch_height, proj_pick, impact_pick,
			           impact_sound, shot_launch_sound, cast_key, delay_is_arrival);
		}
	}

	std::vector<double> spell_player::beat_delays(std::string_view spell_id,
	                                              const std::vector<int>& offsets_ms) const
	{
		std::vector<double> delays(offsets_ms.size(), 0.0);
		const auto it = m_defs.find(std::string(spell_id));
		if (it == m_defs.end() || offsets_ms.empty())
		{
			return delays; // unknown display id, or nothing to time - every beat plays at the resolve
		}
		const spell_def& def = it->second;
		if (travels_from_caster(def))
		{
			// THE SERVER'S DEADLINE, UNTOUCHED. An offset is the moment the effect LANDS and the moment the
			// damage is applied (spells.md 4.44), and a travelling shot can hit it exactly - spawn_shot fits
			// the flight to the window. So the client states no opinion at all here: no scale (which would
			// pull the picture in front of the damage) and no dither (which would push it behind). Choosing
			// how a beat LOOKS is the renderer's; choosing WHEN it lands is not.
			for (std::size_t index = 0; index < offsets_ms.size(); ++index)
			{
				delays[index] = std::max(0.0, offsets_ms[index] / ms_per_second);
			}
			return delays;
		}
		const auto [low, high] = std::minmax_element(offsets_ms.begin(), offsets_ms.end());
		const double wire_span = (*high - *low) / ms_per_second;
		// EVERYTHING BELOW IS THE NON-TRAVELLING CASE ONLY - a storm whose shots appear over their own tiles.
		// It has no flight to spend, so the authored volley is the only thing that can shape it.
		//
		// HOW LONG THE STORM TAKES is the authored volley's own span - the spell was composed as `count` shots
		// at `jitter`, and that is the window the art was authored to read in. The wire span is the server's
		// controller cadence over however many tiles this particular footprint covered, which grows with the
		// footprint and has no relation to how long a shard is on screen. Left alone, a footprint deeper than
		// the shot's own life can never light all at once, and a shape the player is meant to READ - a column,
		// a ring - degrades into a front sweeping across the ground.
		//
		// COMPRESS ONLY, and SCALE ONLY - never shift. The whole schedule is multiplied by one factor, so a
		// beat's offset from the resolve keeps its meaning (a corridor that starts two tiles out still opens a
		// beat late, just proportionally sooner) and every relative spacing the server stated survives.
		// Stretching a schedule that already fits would slow a cast the server timed tightly, and a spell that
		// authors no volley rhythm (span 0) states no opinion, so its wire offsets pass through untouched.
		const double authored_span = def.jitter.span(def.count);
		const double scale =
			authored_span > 0.0 && wire_span > authored_span ? authored_span / wire_span : 1.0;
		// The dither's size is the authored jitter STEP - one beat's worth of the spell's own rhythm. It is
		// what stops a rank of tiles the server timed to one instant landing as one hard line, and it is
		// bounded by the step so it can never reorder the sweep by more than the gap it fills.
		const double dither = def.jitter.enabled ? (def.jitter.even ? def.jitter.step
		                                                            : def.jitter.max - def.jitter.min)
		                                         : 0.0;
		std::uniform_real_distribution<double> unit(0.0, 1.0);
		for (std::size_t index = 0; index < offsets_ms.size(); ++index)
		{
			const double placed = offsets_ms[index] / ms_per_second * scale;
			delays[index] = std::max(0.0, placed + unit(m_rng) * dither);
		}
		return delays;
	}

	void spell_player::cast_beat(std::string_view spell_id, hb::shared::game::direction dir, double from_x,
	                             double from_y, double to_x, double to_y, double launch_height,
	                             double delay_seconds, int variant, bool play_launch_sound, std::uint32_t cast_id)
	{
		const auto it = m_defs.find(std::string(spell_id));
		if (it == m_defs.end())
		{
			warn_unknown_display_id(spell_id);
			return; // unknown display id - nothing to draw, but no longer silent about it
		}
		const spell_def& def = it->second;
		if (play_launch_sound)
		{
			// ONE `launch` voice for the whole resolve, not one per beat: a corridor of ice is one throw, and
			// the caller marks the first beat rather than this deciding for itself. A spell voiced per strike
			// binds `shot_launch` instead, which spawn_shot sounds for every beat (spells.md 4.82).
			emit_sound(sound_bindings::spell_launch(spell_id), from_x, from_y);
		}
		// THE SERVER'S BEAT SCHEDULE OWNS THE FOOTPRINT, NOT THE LOOK. def.count and def.spread exist to
		// invent a footprint locally; a resolved cast already carries the tiles the damage landed on, so this
		// lays exactly one shot per beat and invents no second footprint on top.
		//
		// AND THAT RULE REACHES INTO THE LAYERS, which for a long time it did not. Suppressing the SPELL-level
		// footprint while the per-layer emitter still replayed its own `along_path` / `tiles` left the second
		// half of the same fault standing: Earth Shock Wave's two impact layers each step ten instances along
		// the whole caster-to-target line, so a ten-beat corridor drew ten overlapping corridors - 200 sprites
		// where the schedule asked for 20, fused into one solid white smear (user, 2026-09-08, against a
		// local-only cast of the same spell that looks right because it has no beats to multiply). The flag
		// below is the ground-field rule (place_field_cell) applied to the cast path it was always the twin
		// of, and it suppresses ONLY the tile-space placement - see spawn_layer_instances for what survives
		// and why a cluster `count`, a `scatter` and a pixel `offsets` anchor are not footprints.
		//
		// What the authored entry DOES still own is what a shot looks like where it lands, and a barrage
		// authored with a spread was never a stamp on a tile centre - it rained. Placing every shot on the
		// exact centre of its tile turns a storm into a grid, so a spell that authors a spread scatters its
		// landing point WITHIN the tile the server named: the same rain, over the server's own footprint. A
		// spell with no spread (a bolt, a heal) is aimed, and lands dead on the tile.
		double shot_to_x = to_x;
		double shot_to_y = to_y;
		if (def.spread.enabled)
		{
			std::uniform_real_distribution<double> centred(-0.5, 0.5);
			shot_to_x += centred(m_rng) * tile_pixels;
			shot_to_y += centred(m_rng) * tile_pixels;
		}
#ifdef DEF_CLAUDE_TESTING
		const std::size_t live_before = m_live.size();
#endif
		// `variant` is the beat's authored look, mapped onto the layer groups' cast pick - which is precisely
		// what a multi-layer `order` / `random_cast` group means (see layer_mode). A `random` group re-rolls
		// per shot regardless, which is how blizzard's three ice sheets stay mixed across a resolve.
		// THE LAST TWO ARGUMENTS ARE THE WHOLE DIFFERENCE between this and cast(): the delay handed in here is
		// the beat's ARRIVAL, so the shot is fitted to it rather than started by it, and the footprint is the
		// server's, so no emitter under this shot lays a tile pattern of its own.
		spawn_shot(def, 0, dir, from_x, from_y, shot_to_x, shot_to_y, true, std::max(0.0, delay_seconds),
		           launch_height, variant, variant, sound_bindings::spell_impact(spell_id),
		           sound_bindings::spell_shot_launch(spell_id), cast_id, true, true);
#ifdef DEF_CLAUDE_TESTING
		// ONE EVENT PER BEAT, AND A BEAT IS EXACTLY ONE SHOT here - so counting these counts the shots a
		// resolved cast actually made. cast() has spell_start (the whole volley) and spell_shot (each of the
		// shots it invented); this path invents nothing and emitted neither, so "how many did the client
		// draw" had to be inferred from the art instead of read off a trail. It has already cost one wrong
		// diagnosis: a spell drawing one missile where three were authored looked like a spells.json fault
		// and was in fact the server's beat count, which nothing on the client was reporting.
		//
		// `instances` IS THE SPRITE COUNT, and it is a different number from the shot: one shot lays one
		// instance per active LAYER, plus whatever that layer's emitter multiplies it by. Reporting only the
		// beat is what let the second half of the footprint fault hide for as long as it did - the log said
		// ten beats, the screen showed two hundred sprites, and no row on either side reported the two
		// hundred. Read it as "beats x layers" on a resolved cast; anything above that is an emitter
		// replaying a pattern the server already owns.
		//
		// RECORDED AFTER THE SPAWN, so `instances` can be counted rather than predicted - which puts this row
		// after the shot_timing rows of the same beat in a drain, not before them. It counts NEW instances, so
		// a `one_per_tile` layer topping up a tile it already burns on shows as 0 rather than 1: that is the
		// honest number here, because nothing new was drawn.
		//
		// dx/dy match spell_shot's convention (tiles from the beat's own tile) so the two are comparable;
		// `arrival_ms` is the deadline the shot is fitted to, which is the number this path exists to hit.
		journal_record(journal_channel::visual_effect, "cast_beat", [&](journal_fields& fields)
		{
			fields.add("id", it->first)
				.add("to_x", to_x)
				.add("to_y", to_y)
				.add("dx_tiles", (shot_to_x - to_x) / tile_pixels)
				.add("dy_tiles", (shot_to_y - to_y) / tile_pixels)
				.add("arrival_ms", delay_seconds * ms_per_second)
				.add("variant", variant)
				.add("instances", static_cast<int>(m_live.size() - live_before));
		});
#endif
	}

	bool spell_player::has_end_burst(std::string_view spell_id) const
	{
		const auto it = m_defs.find(std::string(spell_id));
		return it != m_defs.end() && it->second.end_burst.enabled;
	}

	void spell_player::cluster_offset(const spread_spec& spread, int index, hb::shared::game::direction dir,
	                                  double& off_x, double& off_y)
	{
		off_x = 0.0;
		off_y = 0.0;
		if (!spread.enabled)
		{
			return; // no shape authored: every shot of the cluster lands on the aim point
		}
		if (!spread.tiles.empty())
		{
			// deterministic: shot k always lands on entry k, so the footprint is learnable
			const std::pair<int, int>& step = spread.tiles[static_cast<std::size_t>(index) % spread.tiles.size()];
			tile_step_offset(step, dir, spread.facing_space, off_x, off_y);
			return;
		}
		std::uniform_real_distribution<double> unit(0.0, 1.0);
		if (spread.width_tiles > 0.0 && spread.height_tiles > 0.0)
		{
			// A RECTANGLE IN TILES, and neither half is floor-squashed the way the volley spread's identically
			// named pair is (see cast()). The difference is what the number MEANS in each place: a volley
			// spread scatters missiles around a point and reads as a shape lying on the ground, so halving its
			// depth is what makes it lie down; a burst states a FOOTPRINT IN TILES, and squashing that would
			// quietly make a "5 wide, 4 deep" block 5 by 2 while the authored number still said 4.
			// WORLD AXES, like the resolver's own rectangle. The area outcome this block stands in for is a
			// world-axis rectangle around the aim (world_runtime::collect_outcome_tiles), so measuring the
			// block along the cast instead would have it lie across its own damage on every diagonal.
			off_x = (unit(m_rng) * 2.0 - 1.0) * 0.5 * spread.width_tiles * tile_pixels;
			off_y = (unit(m_rng) * 2.0 - 1.0) * 0.5 * spread.height_tiles * tile_pixels;
			return;
		}
		if (spread.radius_tiles > 0.0)
		{
			ground_ring_offset(m_rng, 0.0, spread.radius_tiles * tile_pixels, off_x, off_y);
		}
	}

	spell_player::spread_spec spell_player::with_stated_footprint(const spread_spec& authored,
	                                                              double block_width_tiles,
	                                                              double block_height_tiles)
	{
		if (block_width_tiles <= 0.0 || block_height_tiles <= 0.0)
		{
			// no server row behind this cast: the authored numbers ARE the specification, which is what keeps
			// the dev Magic page playing the spell as composed (spells.md 4.33a)
			return authored;
		}
		spread_spec block = authored;
		block.enabled = true;
		block.tiles.clear();          // a stated size is a rectangle; it cannot also be a tile pattern
		block.path_width_tiles = 0.0; // ...nor a band, nor a disk - the shape is decided here
		block.radius_tiles = 0.0;
		block.width_tiles = block_width_tiles;
		block.height_tiles = block_height_tiles;
		return block;
	}

	void spell_player::cast_end_burst(std::string_view spell_id, hb::shared::game::direction dir, double from_x,
	                                  double from_y, double to_x, double to_y, double launch_height,
	                                  double delay_seconds, double block_width_tiles, double block_height_tiles)
	{
		const auto it = m_defs.find(std::string(spell_id));
		if (it == m_defs.end())
		{
			warn_unknown_display_id(spell_id);
			return; // unknown display id - nothing to draw, but no longer silent about it
		}
		if (!it->second.end_burst.enabled)
		{
			// A RESOLVED spell that simply has no climax. Split out from the unknown-id case above and left
			// SILENT on purpose: authoring no end_burst is the common, correct state (only blizzard carries
			// one), so warning here would bury the fault the branch above exists to report.
			return;
		}
		const spell_def& def = it->second;
		// THE SIZE IS THE SERVER'S when the server states one. Every other extent of a resolved cast is
		// already the database's, because the beats are; the climax has no beat behind it, so this is one of
		// the two places the size has to be handed in - and handing in the DAMAGE footprint is what stops the
		// ice and the harm from drifting apart when someone retunes the spell (spells.md 4.33). The authored
		// block is the fallback for a cast with no server row at all (the effect-authoring page). The other
		// place is the authored volley (play_volley), and both go through the same substitution.
		const spread_spec block =
			with_stated_footprint(def.end_burst.spread, block_width_tiles, block_height_tiles);
		const double start = std::max(0.0, delay_seconds);
		const std::string_view burst_launch_sound = sound_bindings::spell_burst_launch(spell_id);
		const std::size_t first_burst_instance = m_live.size();
		for (int shot = 0; shot < def.end_burst.count; ++shot)
		{
			double off_x = 0.0;
			double off_y = 0.0;
			cluster_offset(block, shot, dir, off_x, off_y);
			// NO IMPACT VOICE on a burst shot, and no EFFECT voice either (every instance is marked silent after
			// the loop). Every beat of the resolve already sounds its own landing, so voicing these too would
			// stack more copies of one sound onto the end of the cast. The burst is what the arrival LOOKS like;
			// the arrival already has a voice. The effect voice was the half that leaked: Blizzard's comets reuse
			// the storm's ice-shard layers, and their E46 voice hissed again once the storm was over (user,
			// 2026-09-10: "Blizzard plays another sound randomly at the end").
			//
			// A shot may still LAUNCH, under its own key burst_launch - its own because the per-tile storm before
			// the climax is not comets. No spell binds it since 2026-09-10: Blizzard's comet launches sounded at
			// the END of the cast, where 1999 raised them as the cast resolved, so Blizzard binds `launch`.
			spawn_shot(def, shot, dir, from_x, from_y, to_x + off_x, to_y + off_y, true,
			           start + def.end_burst.jitter.delay_of(shot, m_rng), launch_height, 0, 0, {},
			           burst_launch_sound, 0);
		}
		// SILENT, as the loop says: the begin-edge voices of every instance this climax laid.
		for (std::size_t index = first_burst_instance; index < m_live.size(); ++index)
		{
			m_live[index].silent = true;
		}
	}

	bool spell_player::has_field_cell(std::uint32_t cell_id) const
	{
		if (cell_id == 0)
		{
			return false; // 0 is the "not a field cell" marker on every other instance, not a key
		}
		return std::any_of(m_live.begin(), m_live.end(),
		                   [cell_id](const live_fx& fx) { return fx.field_cell_id == cell_id; });
	}

	void spell_player::place_field_cell(std::uint32_t cell_id, std::uint32_t field_id,
	                                    std::string_view spell_id, double world_x, double world_y,
	                                    std::uint32_t age_ms, std::uint32_t remaining_ms)
	{
		if (cell_id == 0)
		{
			return; // 0 keys nothing; it is what every non-field instance carries
		}
		const auto it = m_defs.find(std::string(spell_id));
		if (it == m_defs.end())
		{
			return; // unknown display id - harmless no-op, exactly as an unknown cast is
		}
		if (has_field_cell(cell_id))
		{
			// A RE-SEND MUST NOT RESTART THE FIRE. The server's periodic reconcile can legitimately name a
			// cell this client already holds; spawning a second instance would double the light on the tile
			// and re-playing the first would replay its ignition, which is the exact fault age_ms exists to
			// prevent.
			log::debug("ground field cell {} already live - re-send ignored", cell_id);
			return;
		}
		const spell_def& def = it->second;
		// THE HOLD AND THE AGE ARE THE WIRE'S, AND BOTH ARE CLAMPED. They are data the client did not author,
		// so they are bounded by the same ceiling an authored hold is (.claude/design/effects/staged.md, and
		// max_stage_duration_ms's own comment already anticipated the value arriving from the server). A
		// nonsense number then costs a fire that ends early, never one that burns for an hour.
		const double age = std::clamp(static_cast<double>(age_ms), 0.0, max_stage_duration_ms) / ms_per_second;
		const double remaining =
			std::clamp(static_cast<double>(remaining_ms), 0.0, max_stage_duration_ms) / ms_per_second;
		const bool placed_now = age_ms == 0;
		// HOW MANY CELLS OF THIS FIELD ARE ALREADY DOWN. It is the emitter jitter's item index, and it is what
		// gives a freshly-placed wall its ignition ripple back: the cells arrive in the server's placement
		// order, which is the authored tile order (staged.md 10c binds the server to the same list), so
		// counting them reproduces exactly the stagger a local cast lays. A streamed-in cell takes none of it.
		int placed_before = 0;
		if (field_id != 0)
		{
			placed_before = static_cast<int>(std::count_if(m_live.begin(), m_live.end(),
			                                               [field_id](const live_fx& fx)
			                                               { return fx.field_id == field_id; }));
		}
		// EVERY AUTHORED IMPACT LAYER COMPOSES THE CELL, whatever selection mode the group carries. A layer
		// group's modes (`order`, `random`, `random_cast`) all mean "which look does THIS SHOT take", and a
		// field cell is not a shot - it is a persistent object the server placed, and it must look the same
		// to everyone who streams it in. Picking per cell would make one wall's five tiles five different
		// fires, and two observers see different walls.
		int order = 0;
		int laid = 0;
		// The effect the placement's VOICE comes from - the first layer that actually laid something. Empty
		// when nothing did, which is also when nothing sounds.
		std::string_view voice_effect;
		// the fields whose tiles this cell took over by adoption; each is re-asked whether it still burns
		std::vector<std::uint32_t> adopted_from;
		for (const effect_layer& layer : def.impact.layers)
		{
			const int layer_order = order++;
			if (!layer_spawns(layer) || layer.beam.enabled)
			{
				// a beam is a strike, not a hazard that sits on a tile: it runs its own four phases and has
				// no stage to hold, so a field made of one would flash once and be gone
				continue;
			}
			// the layer's pixel anchor still applies - it nudges the art ON its tile and states no footprint.
			// `tiles` / `count` / `scatter` / `along_path` do NOT: those are the local cast's footprint, and
			// the server owns this one (see the header).
			const std::pair<double, double> anchor =
				layer.position.offsets.empty() ? std::pair<double, double>{0.0, 0.0} : layer.position.offsets[0];
			double stage_start = 0.0;
			double cycle = 0.0;
			const bool holds = repeating_cycle(layer, stage_start, cycle);
			// WHERE IN THE LOOP THIS CELL JOINS. A cell placed now starts at the top and plays its opening
			// stage; one that has already been burning joins its repeating stage mid-cycle, which is the whole
			// point of age_ms - it is 1999's bIsEvent boolean done honestly with a number.
			const double phase = holds && !placed_now ? std::fmod(age, cycle) : 0.0;
			// ...and how long it holds from here: the phase it joined at plus what the server says is left,
			// rounded up to whole cycles so the closing stage takes over from the TOP of a loop exactly as an
			// authored hold does. A layer with nothing to hold keeps its authored plan (-1) and simply plays
			// out - a mis-authored field then looks wrong rather than burning forever.
			const double hold = holds ? round_up_to_cycles(phase + remaining, cycle) : -1.0;
			live_fx* burning = layer.one_per_tile
				? find_tile_instance(layer, world_x + anchor.first, world_y + anchor.second)
				: nullptr;
			if (burning != nullptr)
			{
				// The tile already burns this effect: adopt it rather than laying a second flame (staged.md
				// 10a). It keeps its own loop phase - re-igniting must stay invisible - so the hold is sized
				// from THAT phase, not from the wire's.
				const double resumed = adopt_instance(*burning, layer, layer_order);
				// the tile passes to THIS field, so the field it came from may have just lost its last cell
				if (burning->field_id != 0 && burning->field_id != field_id)
				{
					adopted_from.push_back(burning->field_id);
				}
				burning->field_cell_id = cell_id;
				burning->field_id = field_id;
				burning->hold_override = holds ? round_up_to_cycles(resumed + remaining, cycle) : -1.0;
				burning->silent = true;
				if (voice_effect.empty())
				{
					voice_effect = burning->layer->effect;
				}
				++laid;
				continue;
			}
			live_fx fx;
			fx.layer = &layer;
			fx.is_projectile = false;
			// A CELL HAS NO FACING. The server named one tile, and the authored facing-space pattern that
			// would have needed a direction is the footprint this path does not replay - so the cast
			// direction states nothing here, and `dir` stays the enum's own first value rather than a
			// borrowed one that would read as meaningful.
			fx.dir = 0;
			fx.from_x = world_x;
			fx.from_y = world_y;
			fx.to_x = world_x;
			fx.to_y = world_y;
			fx.off_x = anchor.first;
			fx.off_y = anchor.second;
			fx.elevation = layer.spawn_height;
			fx.flight_seconds = 0.0; // nothing travels: the server placed it where it is
			fx.layer_order = layer_order;
			fx.seed = m_rng();
			fx.field_cell_id = cell_id;
			fx.field_id = field_id;
			fx.hold_override = hold;
			// A FIELD CELL NEVER SOUNDS ON THE BEGIN EDGE, and the placement below sounds instead. The edge is
			// per INSTANCE, which is wrong twice over here: a field is ONE event however many tiles it covers,
			// and a cell streamed in was already alight - replaying its ignition sound is the audible half of
			// replaying its ignition frames. The edge also cannot fire for an instance whose delay is 0, which
			// the first cell of a wall always has, so the placement could not rely on it either way.
			fx.silent = true;
			// A PLACED cell waits out its share of the authored ripple; a streamed-in one is already burning
			// and enters at the loop phase age_ms implies. Note the two set DIFFERENT fields: the ripple is a
			// start_delay counted down from elapsed 0, the phase is elapsed itself.
			fx.start_delay = placed_now ? layer.position.jitter.delay_of(placed_before, m_rng) : 0.0;
			fx.elapsed = holds && !placed_now ? stage_start + phase : 0.0;
			if (voice_effect.empty())
			{
				voice_effect = layer.effect;
			}
			m_live.push_back(fx);
			++laid;
		}
		if (laid == 0)
		{
			log::warning("ground field cell {} of spell '{}' composed nothing - the spell authors no impact "
			             "layer a field can hold", cell_id, spell_id);
			return;
		}
		// ONE SOUND FOR THE WHOLE PLACEMENT, raised HERE rather than left to the per-instance begin edge (see
		// live_fx::silent). It is the only audio a field gets: the cast that places one resolves with an EMPTY
		// beat schedule (the cells are the picture, not the beats), so play_volley never runs and its launch
		// sound never fires.
		if (placed_now && placed_before == 0)
		{
			emit_sound(sound_bindings::spell_impact(spell_id), world_x, world_y);
			emit_sound(sound_bindings::effect_voice(voice_effect), world_x, world_y);
		}
		// AND THE FIELD'S LOOP: ONE per field, not per cell (spells.md 4.82). It starts with whichever of the
		// field's cells this client sees FIRST, which is not necessarily the placement - a field placed out of
		// sight joins its crackle mid-flame when it streams in, exactly as its art joins the loop mid-cycle -
		// and every cell that arrives after it re-centres the voice.
		if (field_id != 0)
		{
			if (!m_field_loops.contains(field_id) && m_sound_hooks.start_loop)
			{
				const std::string_view loop_sound = sound_bindings::spell_field_loop(spell_id);
				if (!loop_sound.empty())
				{
					const sound_loop loop = m_sound_hooks.start_loop(loop_sound, world_x, world_y);
					if (loop != no_sound_loop)
					{
						m_field_loops.emplace(field_id, loop);
#ifdef DEF_CLAUDE_TESTING
						journal_record(journal_channel::audio_sound, "field_loop", [&](journal_fields& fields)
						{
							fields.add("action", "start")
								.add("field", field_id)
								.add("sound", loop_sound)
								.add("streamed_in", !placed_now);
						});
#endif
					}
				}
			}
			refresh_field_loop(field_id);
		}
		for (const std::uint32_t previous : adopted_from)
		{
			refresh_field_loop(previous);
		}
	}

	void spell_player::retire_field_cell(std::uint32_t cell_id, bool play_outro)
	{
		if (cell_id == 0)
		{
			return;
		}
		// WHICH FIELD THIS CELL BELONGED TO, read before the cell stops answering to its key: that field's voice
		// is re-asked afterwards whichever way the cell goes, and a field that just lost its last cell stops
		// crackling (spells.md 4.82). That includes a field walking OUT of view, whose loop starts again when
		// its cells stream back in.
		std::uint32_t field_id = 0;
		for (const live_fx& fx : m_live)
		{
			if (fx.field_cell_id == cell_id)
			{
				field_id = fx.field_id;
				break;
			}
		}
		if (!play_outro)
		{
			// IT LEFT OUR INTEREST AREA, IT DID NOT DIE. Dropping it on the spot is the whole point of the
			// vanish carrying a reason: playing the closing stage here would show a wall dying while it is
			// still burning three tiles behind us, and the next step back would re-stream it alive again.
			std::erase_if(m_live, [cell_id](const live_fx& fx) { return fx.field_cell_id == cell_id; });
			refresh_field_loop(field_id);
			return;
		}
		for (live_fx& fx : m_live)
		{
			if (fx.field_cell_id != cell_id || fx.layer == nullptr)
			{
				continue;
			}
			// THE CELL IS GONE AS FAR AS THE SERVER IS CONCERNED. What is left is a dying sprite on its own
			// clock, so it stops answering to the key: a second vanish must not cut it again, and
			// has_field_cell must not claim the hazard is still there.
			fx.field_cell_id = 0;
			double stage_start = 0.0;
			double cycle = 0.0;
			if (!repeating_cycle(*fx.layer, stage_start, cycle))
			{
				continue; // nothing holds, so it is already playing straight out to its end
			}
			const double life = fx.elapsed - fx.start_delay;
			if (life <= stage_start)
			{
				fx.hold_override = 0.0; // still igniting: it goes straight from the opening stage to the last
				continue;
			}
			// Cut the hold at the top of the loop it is CURRENTLY in, never mid-cycle - the same rule the
			// authored hold obeys, so a fire always dies down from a complete burn rather than mid-flicker.
			// At most one cycle of extra burn (0.56 s on the flame, 1.2 s on the cloud), and nothing is
			// damaging by then: the server has already stopped ticking this cell.
			const double into = life - stage_start;
			const double cut = round_up_to_cycles(into, cycle);
			if (fx.hold_override < 0.0 || cut < fx.hold_override)
			{
				fx.hold_override = cut;
			}
			// (a cell already PAST its repeating stage is left exactly as it is - it is dying already, and
			// re-timing it would restart the death it is half way through)
		}
		refresh_field_loop(field_id);
	}

#ifdef DEF_CLAUDE_TESTING
	int spell_player::layer_stage_at(const effect_layer& layer, double life, double hold_override,
	                                 bool& repeating) const
	{
		repeating = false;
		if (layer.plan.empty() || life < 0.0)
		{
			return -1;
		}
		double into = life;
		int index = 0;
		for (const playback_stage& stage : layer.plan)
		{
			const double seconds = stage.repeat && hold_override >= 0.0 ? hold_override : stage.seconds;
			if (into >= seconds)
			{
				into -= seconds;
				++index;
				continue;
			}
			repeating = stage.repeat;
			return index;
		}
		return -1; // past the end of the plan
	}

	std::vector<spell_player::field_cell_report> spell_player::field_cells() const
	{
		std::vector<field_cell_report> out;
		for (const live_fx& fx : m_live)
		{
			if (fx.field_cell_id == 0 || fx.layer == nullptr)
			{
				continue;
			}
			const double life = fx.elapsed - fx.start_delay;
			field_cell_report row;
			row.cell_id = fx.field_cell_id;
			row.field_id = fx.field_id;
			row.effect = fx.layer->effect;
			row.tile_x = static_cast<int>(std::floor((fx.to_x + fx.off_x) / tile_pixels));
			row.tile_y = static_cast<int>(std::floor((fx.to_y + fx.off_y) / tile_pixels));
			// the SAME frame the draw picks, from the same walk - a readout that re-derived it could agree
			// with the code and disagree with the screen
			row.frame = layer_frame_at(*fx.layer, life, fx.hold_override).value_or(-1);
			row.stage_index = layer_stage_at(*fx.layer, life, fx.hold_override, row.repeating);
			row.life_seconds = life;
			row.hold_seconds = fx.hold_override;
			out.push_back(std::move(row));
		}
		return out;
	}
#endif

	void spell_player::spawn_shot(const spell_def& def, int shot_index, hb::shared::game::direction dir,
	                              double from_x, double from_y, double shot_to_x, double shot_to_y, bool reaim,
	                              double delay, double launch_height, int proj_pick, int impact_pick,
	                              std::string_view impact_sound, std::string_view launch_sound,
	                              std::uint64_t cast_key, bool delay_is_arrival, bool server_owns_footprint)
	{
		// re-time the flight for this shot's scattered distance so the missile speed stays constant, and face
		// each missile along its own path (a wide spread would otherwise fly some missiles sideways)
		const double shot_dist = std::hypot(shot_to_x - from_x, shot_to_y - from_y);
		double shot_flight = std::max(min_flight_seconds, shot_dist / (def.speed_tiles * tile_pixels));
		// THE OFFSET IS AN ARRIVAL, SO THE FLIGHT FILLS IT (spells.md 4.44). A wire beat states when the
		// effect LANDS, and the server applies the damage at that same instant. Treating it as a start delay
		// bills the distance TWICE - the shot waits out the offset and then flies its own travel on top - so
		// a 9-tile bolt showed nothing for the offset, then a flight, then an impact a whole flight after the
		// damage it was supposed to accompany.
		//
		// THE SPEED IS THE SERVER'S HERE, NOT THE AUTHORED ONE. `speed_tiles` and the server's per-tile ramp
		// are two answers to one physical fact and they do not agree, so `arrival - speed_tiles flight` is a
		// number that can land anywhere including before the cast. The deadline is the one the damage was
		// computed from, so the picture is fitted to it: launch at zero, fly for exactly the offset, arrive as
		// the beat lands. `speed_tiles` stays the authority for a local, display-only cast that has no beat.
		//
		// Only a shot that CROSSES THE GROUND can do this. Ice that appears over its own tile and drops has
		// no travel to stretch, and starting it earlier would open the storm before the cast threw it - so it
		// keeps the offset as its start, exactly as before.
		const bool fit_flight_to_arrival = delay_is_arrival && travels_from_caster(def);
		const double launch_delay = fit_flight_to_arrival ? 0.0 : delay;
		if (fit_flight_to_arrival)
		{
			shot_flight = std::max(min_flight_seconds, delay);
		}
		// THIS SHOT'S OWN LAUNCH, for a spell 1999 voiced shot by shot (spells.md 4.82): heard FROM THE CASTER,
		// volume and pan, at the moment this shot leaves. That moment is `launch_delay` - a local volley's
		// stagger, a falling or striking beat's own offset, or zero on a travelling wire beat whose flight is
		// fitted to its arrival, where every shot leaves at the resolve together and the per-sound cap folds
		// them.
		emit_sound_after(launch_sound, launch_delay, from_x, from_y);
		const hb::shared::game::direction shot_dir =
			reaim ? hb::shared::game::direction_to(static_cast<int>(from_x), static_cast<int>(from_y),
			                                       static_cast<int>(shot_to_x), static_cast<int>(shot_to_y))
			      : dir;
		// active_layers hands back pointers INTO the group, so the pointer offset is the authored index -
		// which the world pass uses to draw a multi-layer impact in the order spells.json lists it.
		const std::vector<const effect_layer*> flying = active_layers(def.projectile, shot_index, proj_pick);
		// NOTHING IN THE AIR MEANS NOTHING TO WAIT FOR (spells.md 4.51). `arrival` is how long the impact
		// holds off for its OWN CAUSE to reach the ground, so a spell that puts nothing in the air has no
		// cause and no wait: its burst is due the instant the beat says so. Seeding this with shot_flight
		// billed the cast DISTANCE to a spell with nothing crossing it - a heal cast seven tiles away held
		// its own burst back past the beat the server had already applied the healing on, and the further
		// it was cast the later it looked.
		//
		// THAT WAS BEING DODGED IN THE DATA and it is fixed here instead. Authoring an absurd `speed_tiles`
		// (500) collapses the distance under min_flight_seconds, which is why 42 of the 51 non-travelling
		// entries carry that number - but it still left a 50 ms residue, and it needed every entry to opt
		// in one at a time, so a spell arriving unconverted arrived carrying the bug. The cause is one line
		// and it is this one; the data now states nothing about a flight it does not have.
		//
		// A FALLING projectile still arrives when it LANDS, and its fall runs on its own clock rather than
		// the cast distance - so arrival is the longer of the two. Without this the shatter would play on
		// the ground while the ice that causes it was still in the air above.
		double arrival = flying.empty() ? 0.0 : shot_flight;
		for (const effect_layer* layer : flying)
		{
			arrival = std::max(arrival, layer->fall_seconds);
		}
		// WHEN THE IMPACT GOES OFF, and it is not the same question as when a projectile lands.
		//
		// An impact used to be given a flight to wait out AND a start delay that already contained it, so
		// it waited out both - delay + 2x arrival, invisible on a short cast and wrong everywhere. The
		// delay is now the only place the wait lives and an impact is handed no flight at all, so the
		// question below is purely "how long is the delay" (see the impact spawn).
		//
		// A BEAM MAKES IT WORSE, because a bolt does not fly at all: shot_flight is distance over
		// projectile speed, a number about nothing here. A strike arrives when its leader reaches the
		// ground and the return stroke begins - the end of the flicker phase. Measured off a recording, the
		// burst was landing during the leader and was already gone by the time the channel reached full
		// brightness (user: "the impact effect needs to happen during impact").
		//
		// So a beam's impact carries NO flight and puts the whole wait in the delay, which places it on
		// contact exactly once.
		// THE BEAM IS IN THE IMPACT GROUP, not the projectile one - a bolt does not travel, it strikes, so
		// spells.json authors it alongside the burst it causes (see "lightning"). Looking for it among the
		// flying layers found nothing, which is why timing it off them changed nothing at all.
		double contact_seconds = 0.0;
		bool group_has_beam = false;
		for (const effect_layer* layer : active_layers(def.impact, shot_index, impact_pick))
		{
			if (layer->beam.enabled)
			{
				contact_seconds = layer->beam.flicker_seconds * layer->beam.flashes;
				group_has_beam = true;
				break;
			}
		}
		// WHAT THE BURST WAITS FOR. A beam supplies the group's timing only when the beam is the ONLY thing
		// the cast throws, which is true of all three lightning spells today and is not a property of the
		// schema. Author a spell that strikes AND flies a real projectile and the old group-wide answer
		// handed the bolt's contact time (about 0.07 s) to every layer in the group, so the burst went off
		// while its own missile was still most of a flight from landing - and the light went with it,
		// because an impact's light follows its own art. When something IS in the air, the burst waits for
		// the last of its causes to arrive instead.
		double impact_wait = arrival;
		if (group_has_beam)
		{
			impact_wait = flying.empty() ? contact_seconds : std::max(contact_seconds, arrival);
		}
#ifdef DEF_CLAUDE_TESTING
		// THE WHOLE OF A SHOT'S TIMING, IN ONE LINE, because every timing fault this function has had was
		// invisible from outside it. `cast_beat` reports the deadline the server set and `spell_shot`
		// reports where a shot lands, but what the shot then DID with that deadline could only be inferred
		// from a recording - which is how a phantom flight billed to spells with nothing in the air
		// survived across 51 entries, and how it then got worked around in the data rather than fixed.
		//
		// Read it as three numbers that must agree: `deadline_ms` is what came in, `airborne_ms` is how long
		// the burst waits for its own cause to reach the ground (0 when nothing is in the air, the authored
		// fall when something drops, the fitted flight when something crosses the gap), and `impact_at_ms`
		// is when the burst actually fires measured from the cast. On a wire beat impact_at_ms is what has
		// to equal deadline_ms for the picture and the damage to coincide.
		//
		// NOT `arrival_ms`, deliberately, though that is the variable's name: `cast_beat` already publishes
		// an `arrival_ms` and it is the SERVER's deadline, which appears here as `deadline_ms`. The two rows
		// sit next to each other in a drain, so one name carrying two meanings would be read wrong on sight.
		journal_record(journal_channel::visual_effect, "shot_timing", [&](journal_fields& fields)
		{
			fields.add("id", def.id)
				.add("shot", shot_index)
				.add("flying", static_cast<int>(flying.size()))
				.add("beat", delay_is_arrival)
				.add("deadline_ms", delay * ms_per_second)
				.add("airborne_ms", arrival * ms_per_second)
				.add("impact_at_ms", (launch_delay + impact_wait) * ms_per_second);
		});
#endif
		for (const effect_layer* layer : flying)
		{
			const int order = static_cast<int>(layer - def.projectile.layers.data());
			// a layer that spawns over its landing point launches from THERE, not from the caster
			const bool overhead = layer->spawn_from == cast_anchor::target;
			spawn_layer_instances(*layer, order, true, shot_dir, overhead ? shot_to_x : from_x,
			                      overhead ? shot_to_y : from_y, shot_to_x, shot_to_y, arrival, launch_delay,
			                      launch_height, {}, server_owns_footprint);
		}
		// the impact is held back until its cause has arrived, in its start delay (a same-tile cast still
		// shows the brief travel, because the travel timer has a floor)
		// WHICH LAYER CARRIES THE IMPACT VOICE: the first that waits for its cause, not a beam. A beam starts at
		// once because it IS the cause, and a voice riding it put a strike's landing at the moment the leader
		// left the sky - unheard only while nothing that began at once could sound (spells.md 4.82). A group of
		// nothing but beams still voices its first. Picked from the SAME list the loop walks: a `random` group
		// re-rolls on every active_layers call, so a second call could name a layer this shot never lays.
		const std::vector<const effect_layer*> impact_layers = active_layers(def.impact, shot_index, impact_pick);
		const auto waits = std::find_if(impact_layers.begin(), impact_layers.end(), [](const effect_layer* layer)
		                                { return !layer->beam.enabled && layer_spawns(*layer); });
		const effect_layer* impact_voice_layer =
			waits != impact_layers.end() ? *waits : (impact_layers.empty() ? nullptr : impact_layers.front());
		for (const effect_layer* layer : impact_layers)
		{
			const int order = static_cast<int>(layer - def.impact.layers.data());
			// THE BOLT ITSELF STARTS AT ONCE; only what it CAUSES waits for it. They share a group, so
			// without this the channel would be delayed by its own contact time - it would wait for an
			// event that cannot happen until it has already been drawn.
			const double layer_wait = layer->beam.enabled ? 0.0 : impact_wait;
			// AND NO IMPACT CARRIES A FLIGHT - the 0.0 below is deliberate, not a placeholder. The whole
			// wait is spent in the start delay on the same line, BEFORE the instance's life begins, so
			// handing the same seconds over a second time as flight_seconds charged the wait twice. It did
			// not move the art (an impact's sprite plays from its own life), it moved the LIGHT: both light
			// paths held off until life passed flight_seconds, so every burst lit a whole flight time after
			// it appeared, and a burst shorter than its flight - lightning's is 8 frames at 18 ms against a
			// travel timer several times that - never lit at all. flight_seconds now means what its name
			// says, a projectile's travel, and only a projectile reads it.
			// the spell's impact voice goes to ONE impact layer of this shot (impact_voice_layer, above): a
			// burst built from rock plus dust plus a flash is one landing, not three. A layer wanting its own
			// voice binds it per effect instead (sound_bindings::effect_voice).
			const std::string_view shot_sound = layer == impact_voice_layer ? impact_sound : std::string_view{};
			spawn_layer_instances(*layer, order, false, shot_dir, from_x, from_y, shot_to_x, shot_to_y, 0.0,
			                      launch_delay + layer_wait, launch_height, shot_sound,
			                      server_owns_footprint, cast_key);
		}
	}

	void spell_player::update(double step_seconds)
	{
		// the coincidence window's clock, and the landings that have aged out of it (emit_impact_sound)
		m_clock_seconds += step_seconds;
		std::erase_if(m_recent_impact_sounds, [this](const recent_impact_sound& recent)
		              { return m_clock_seconds - recent.at_seconds > coincident_impact_window_seconds; });
		// the launches queued behind a volley's stagger go first, so a shot is heard leaving on the same frame
		// its begin edge below lets it appear
		for (pending_sound& pending : m_pending_sounds)
		{
			pending.seconds_left -= step_seconds;
			if (pending.seconds_left <= 0.0)
			{
				emit_sound(pending.sound_id, pending.world_x, pending.world_y);
			}
		}
		std::erase_if(m_pending_sounds, [](const pending_sound& pending) { return pending.seconds_left <= 0.0; });
		for (live_fx& fx : m_live)
		{
			fx.elapsed += step_seconds;
			// A layer BEGINS here, not at cast: an impact is held back by start_delay until whatever causes
			// it has arrived, and a volley staggers its shots. Sounding it on this edge is what makes an
			// impact land with the burst rather than with the cast that will eventually produce it.
			//
			// ONCE, ON A FLAG (live_fx::begun). The test used to be "waiting before this step and not after
			// it", which an instance spawned with no delay never satisfies - so nothing that began at once
			// ever sounded, and every spell without a projectile was silent (spells.md 4.82).
			if (!fx.begun && fx.elapsed >= fx.start_delay)
			{
				fx.begun = true;
				if (!fx.silent)
				{
					double ground_x = 0.0;
					double ground_y = 0.0;
					instance_ground(fx, 0.0, ground_x, ground_y);
					emit_sound(sound_bindings::effect_voice(fx.layer->effect), ground_x, ground_y);
					if (!fx.is_projectile)
					{
						emit_impact_sound(fx, ground_x, ground_y);
					}
				}
			}
			// the bolt's channel, rebuilt here so it exists before ANYTHING reads it - the light declaration
			// runs before the draw, and used to find no geometry at all
			rebuild_bolt_geometry(fx, fx.elapsed - fx.start_delay);
		}
		// A FIELD CELL CAN BURN OUT ON ITS OWN CLOCK - its hold was sized from the wire's remaining_ms - before
		// any vanish names it, so whether a field still burns is re-asked whenever a cell goes this way.
		bool field_cell_expired = false;
		std::erase_if(m_live, [this, &field_cell_expired](const live_fx& fx)
		{
			bool finished = true;
			if (fx.layer != nullptr)
			{
				const double life = fx.elapsed - fx.start_delay;
				const double lifetime =
					fx.is_projectile ? fx.flight_seconds : layer_total_seconds(*fx.layer, fx.hold_override);
				finished = life >= lifetime;
			}
			if (finished && fx.field_cell_id != 0)
			{
				field_cell_expired = true;
			}
			return finished;
		});
		if (field_cell_expired)
		{
			std::vector<std::uint32_t> fields;
			fields.reserve(m_field_loops.size());
			for (const auto& entry : m_field_loops)
			{
				fields.push_back(entry.first);
			}
			for (const std::uint32_t field_id : fields)
			{
				refresh_field_loop(field_id);
			}
		}
	}

	void spell_player::clear()
	{
		m_live.clear();
		m_pending_sounds.clear();
		m_recent_impact_sounds.clear();
		if (m_sound_hooks.stop_loop)
		{
			for (const auto& entry : m_field_loops)
			{
				m_sound_hooks.stop_loop(entry.second);
			}
		}
		m_field_loops.clear();
	}

	void spell_player::emit_impact_sound(const live_fx& fx, double world_x, double world_y)
	{
		if (fx.impact_sound.empty())
		{
			return;
		}
		if (fx.cast_key != 0)
		{
			const auto landing = std::find_if(
				m_recent_impact_sounds.begin(), m_recent_impact_sounds.end(), [&](const recent_impact_sound& recent)
				{ return recent.cast_key == fx.cast_key && recent.sound_id == fx.impact_sound; });
			if (landing != m_recent_impact_sounds.end())
			{
				// THE SAME LANDING TO THE EAR: fold it into the copy already sounding, and CHAIN the window from
				// here, so a cluster whose strikes land a ramp step apart folds whole instead of re-sounding on
				// every other step.
				landing->at_seconds = m_clock_seconds;
#ifdef DEF_CLAUDE_TESTING
				journal_record(journal_channel::audio_sound, "impact_folded", [&](journal_fields& fields)
				{
					fields.add("id", fx.impact_sound).add("cast", fx.cast_key);
				});
#endif
				return;
			}
			m_recent_impact_sounds.push_back(recent_impact_sound{fx.cast_key, fx.impact_sound, m_clock_seconds});
		}
		// A LATER LANDING SOUNDS ON ITS OWN, and restarts the oldest copy when the sound is at its cap: 1999
		// restarted a busy buffer rather than dropping the new trigger, which is what kept every strike of a
		// sequence audible (sound_overlap).
		emit_sound(fx.impact_sound, world_x, world_y, sound_overlap::restart_oldest_at_cap);
	}

	void spell_player::emit_sound_after(std::string_view sound_id, double delay_seconds, double world_x,
	                                    double world_y)
	{
		if (sound_id.empty())
		{
			return;
		}
		if (delay_seconds <= 0.0)
		{
			emit_sound(sound_id, world_x, world_y);
			return;
		}
		m_pending_sounds.push_back(pending_sound{delay_seconds, std::string{sound_id}, world_x, world_y});
	}

	void spell_player::refresh_field_loop(std::uint32_t field_id)
	{
		const auto found = m_field_loops.find(field_id);
		if (found == m_field_loops.end())
		{
			return; // this field never started one (it binds no loop, or the mixer had nothing to give)
		}
		double sum_x = 0.0;
		double sum_y = 0.0;
		int alight = 0;
		for (const live_fx& fx : m_live)
		{
			// a RETIRED cell dropped its key and is only a dying sprite now - its field no longer burns there
			if (fx.field_id == field_id && fx.field_cell_id != 0)
			{
				sum_x += fx.to_x;
				sum_y += fx.to_y;
				++alight;
			}
		}
		if (alight == 0)
		{
			if (m_sound_hooks.stop_loop)
			{
				m_sound_hooks.stop_loop(found->second);
			}
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::audio_sound, "field_loop", [&](journal_fields& fields)
			{
				fields.add("action", "stop").add("field", field_id);
			});
#endif
			m_field_loops.erase(found);
			return;
		}
		if (m_sound_hooks.move_loop)
		{
			m_sound_hooks.move_loop(found->second, sum_x / alight, sum_y / alight);
		}
	}

	int spell_player::world_sprite_order(std::size_t index) const
	{
		return m_live[index].layer_order;
	}

	void spell_player::instance_ground(const live_fx& fx, double life, double& ground_x, double& ground_y) const
	{
		if (fx.is_projectile && life < fx.flight_seconds)
		{
			// in flight (or not launched): the interpolated GROUND position (spawn nudge tapers to the
			// target). A layer that spawns over its own landing point was LAUNCHED from that point, so this
			// reduces to closing on it from the emitter offset - with no offset a shard dropping straight
			// down, with one a meteor coming in at a slant. Where it starts is the cast's business, not the
			// draw's, so there is no case for `spawn_from` here.
			const double t = flight_fraction(fx, life);
			ground_x = fx.from_x + (fx.to_x - fx.from_x) * t + fx.off_x * (1.0 - t);
			ground_y = fx.from_y + (fx.to_y - fx.from_y) * t + fx.off_y * (1.0 - t);
			return;
		}
		ground_x = fx.to_x + fx.off_x; // at the target (impact), arrived, or dropping straight onto it
		ground_y = fx.to_y + fx.off_y;
	}

	void spell_player::world_sprite_anchor(std::size_t index, double& world_x, double& world_y) const
	{
		const live_fx& fx = m_live[index];
		instance_ground(fx, fx.elapsed - fx.start_delay, world_x, world_y);
	}

	std::span<const world_point> spell_player::world_sprite_path(std::size_t index) const
	{
		return m_live[index].bolt_path;
	}

	bool spell_player::world_sprite_light(std::size_t index, light_emitter& out) const
	{
		const live_fx& fx = m_live[index];
		if (fx.layer == nullptr || !fx.layer->light_resolved.present)
		{
			return false;
		}
		const double life = fx.elapsed - fx.start_delay;
		// An impact must not light the ground while it is waiting for whatever causes it - that would put a
		// pool on the target tile the instant the spell was cast. This one test is the whole of that guard: the
		// wait is spent in start_delay, so life stays negative for the whole of it. There used to be a second
		// test stacked on top, gating on life MINUS flight_seconds, from when an impact was handed its wait as
		// a flight as well as as a delay. It charged the same seconds twice, so a burst's light only began a
		// whole flight after the burst itself did, and a burst shorter than that flight never lit at all. An
		// impact carries no flight now (see cast()), and the subtraction went with it.
		if (life < 0.0)
		{
			return false; // queued behind an earlier volley shot, or waiting on its cause; nothing burns yet
		}
		// A PROCEDURAL BOLT has no sheet, so nothing about it can be derived from pixels - it emits from its
		// AUTHORED beam colours instead (.claude/design/effects.md 10c), as a PATH along the channel it actually drew.
		if (fx.layer->beam.enabled)
		{
			if (fx.bolt_path.size() < 2)
			{
				return false; // no channel this frame (between flickers, or already dead)
			}
			// THE BOLT'S OWN CLOCK IS `life`, and nothing subtracted from it. The geometry and the draw both
			// phase off life, and this once phased off life MINUS the flight - so the light ran a whole flight
			// time behind the bolt it belongs to. Measured off a recording: the channel reached full brightness
			// during the bolt's FADE, well after the strike had visibly happened. A beam does not fly; there is
			// no flight for its light to wait out. (Nothing subtracts a flight anywhere here now - no impact
			// carries one - so this alias is kept for what it SAYS at each phase test below.)
			const double beam_life = life;
			// THE LIGHT RIDES THE STRIKE'S OWN FOUR PHASES, and the peak is the RETURN STROKE - a bolt is
			// brightest when it connects and the surge races back up from the ground (user), not when the
			// leader is still groping for it. A linear decay from the cast, which is what this was, put the
			// maximum on the dimmest part of the strike and had it already fading by the time it hit.
			const auto& b = fx.layer->beam;
			const double leader_end = b.flicker_seconds * b.flashes;
			const double surge_end = leader_end + b.surge_seconds;
			const double hold_end = surge_end + b.hold_seconds;
			double fade = 0.0;
			if (beam_life < leader_end)
			{
				fade = b.look.leader_alpha; // the channel gropes downward, dim
			}
			else if (beam_life < surge_end && b.surge_seconds > 0.0)
			{
				// contact: the return stroke climbs the channel and everything it passes snaps to full
				fade = b.look.leader_alpha
				       + (1.0 - b.look.leader_alpha) * ((beam_life - leader_end) / b.surge_seconds);
			}
			else if (beam_life < hold_end)
			{
				fade = 1.0; // the solidified channel burning at peak
			}
			else if (b.fade_seconds > 0.0)
			{
				fade = std::clamp(1.0 - (beam_life - hold_end) / b.fade_seconds, 0.0, 1.0);
			}
			out = light_emitter{};
			// THE LIGHT IS THE CHANNEL. A bolt is long and thin and very nearly vertical, so a pool taken from
			// its horizontal span collapsed to narrower than the bolt itself and it lit a disc at the impact
			// instead of its own length (user, with a capture; the radius floor that used to patch that is
			// gone with it). The caller reads bolt_path and declares a path emitter - see world_sprite_light's
			// caller, which owns the controller's point buffer.
			//
			// The IMPACT still anchors everything that is a point rather than a line: the depth row, the
			// height a shadow projects from, and where the return stroke starts and the channel is brightest.
			out.world_x = fx.to_x + fx.off_x;
			out.world_y = fx.to_y + fx.off_y;
			out.height = std::max(1.0, fx.elevation); // a bolt is in the air; it must have height to cast by
			out.depth_tile_y = static_cast<int>(std::floor(out.world_y / hb::shared::game::tile_pixels));
			out.depth_tile_x = static_cast<int>(std::floor(out.world_x / hb::shared::game::tile_pixels));
			// HALF-WIDTH of the lit channel, not a pool radius: a line falls off sideways only. Scaled from the
			// bolt's own drawn width so a fatter channel lights a wider swath, then bounded absolutely and
			// against the run it lights - see the constants.
			double channel_length = 0.0;
			for (std::size_t seg = 0; seg + 1 < fx.bolt_path.size(); ++seg)
			{
				channel_length += std::hypot(fx.bolt_path[seg + 1].x - fx.bolt_path[seg].x,
				                             fx.bolt_path[seg + 1].y - fx.bolt_path[seg].y);
			}
			// THE FLOOR IS WHAT MATTERS HERE, not the gain: our authored glow_width is far smaller than
			// master's, so master's formula alone collapses the ribbon to nothing. But the floor is a HALF
			// width, and it was inherited from the old radial POOL radius - which made the ribbon 384 px
			// across against master's 200 px cap, and a band that wide over a bolt's whole length whites out
			// the screen (user, with a capture). A pool's radius and a ribbon's half-width are not the same
			// quantity and must not share a number.
			out.radius = std::max(fx.layer->beam.look.glow_width * beam_light_width_gain, beam_min_channel_half_width);
			// but never wider than the run it lights, or a short fork becomes a blob bigger than the branch
			// that cast it
			out.radius = std::min({out.radius, max_beam_light_width,
			                       std::max(channel_length * max_beam_light_width_per_length,
			                                beam_min_channel_half_width)});
			out.radius_y = out.radius;
			out.tint = fx.layer->beam.look.glow; // the channel's own glow colour, not the white-hot core
			// PATH_LIGHT IS THE SPELL'S OWN KNOB, and it is already authored - Lightning says 2.0. It carries
			// the channel's brightness rather than the light block's gain, because a procedural bolt has no
			// effects.json entry for a gain to have come from in the first place.
			//
			// CLAMPED ON THE PRODUCT, which is the only place the bound can hold. path_light has a ceiling of
			// its own, and that ceiling was documented as the thing keeping a typo from costing thousands of
			// quads - but it guards one factor of three. The gain beside it comes from the layer's light block,
			// and what the caller spends is the product: draw_channel_light turns whatever this puts past 1.0
			// into whole additive passes and draws each of them along every segment of the spine. So the number
			// that has to be bounded is this one, after the multiply.
			out.intensity = static_cast<float>(std::min(
				fade * fx.layer->beam.path_light * fx.layer->light_resolved.gain, max_beam_light_intensity));
			out.produces_shadows = fx.layer->light_resolved.produces_shadows;
			out.visible_source = false;
			// soft, like every other effect underlay - a defined rim is a lamp's idiom, and a bolt throwing a
			// hard-edged disc onto the ground is the opposite of what a flash of lightning does
			out.hard_edged = false;
			return out.intensity > 0.0f;
		}
		double ground_x = 0.0;
		double ground_y = 0.0;
		instance_ground(fx, life, ground_x, ground_y);
		// THE FRAME IT IS SHOWING decides the level - the same frame the draw picks, so the light and the art
		// can never disagree about how bright this moment is.
		int frame = 0;
		if (fx.is_projectile)
		{
			frame = projectile_frame(*fx.layer, fx.dir, life);
		}
		else
		{
			const std::optional<int> at = layer_frame_at(*fx.layer, life, fx.hold_override);
			if (!at)
			{
				return false; // its window is over; the sprite is gone and so is its light
			}
			frame = *at;
		}
		// it lights from where it actually IS: its ground point plus whatever lift it still carries
		return m_effects.light_emitter_for(fx.layer->effect, fx.layer->light_resolved, frame, ground_x,
		                                   ground_y, instance_elevation(fx, life), out);
	}

	bool spell_player::world_sprite_emits_light(std::size_t index) const
	{
		const live_fx& fx = m_live[index];
		if (fx.layer == nullptr || !fx.layer->light_resolved.present)
		{
			return false;
		}
		// a bolt has geometry instead of an effect id, and it lights - so it is not disqualified by having no
		// sheet to point at
		return fx.layer->beam.enabled || !fx.layer->effect.empty();
	}

	void spell_player::draw_world_light(std::size_t index, renderer& target, const camera& view,
	                                    effect_player::light_tier tier) const
	{
		const live_fx& fx = m_live[index];
		if (fx.layer == nullptr || !fx.layer->light_resolved.present)
		{
			return;
		}
		// A BOLT DOES NOT BLIT ITSELF HERE, and the branch that used to say it did could never run at all: it
		// sat BELOW an early return on an empty effect id, and a beam layer names no effect - every authored
		// one (lightning, lightning_bolt, lightning_strike) carries a beam block and nothing else. The comment
		// on that branch claimed it was what stopped the night dimming the channel, which left a piece of dead
		// code documented as load-bearing.
		//
		// WHAT ACTUALLY CARRIES THE BOLT INTO THE LIGHT BUFFER is the sprite path: world_sprite_emits_light
		// reports a beam layer as lit, so the caller draws its SPRITE inside the light layer as well as in the
		// depth-sorted pass, and draw_world_sprite draws a beam by drawing the bolt. The buffer saturates
		// along the channel, the multiply becomes an identity there, and the night cannot dim it - the same
		// result the comment described, by the route a procedural effect actually takes.
		//
		// So a beam stops here, in BOTH tiers, and letting it past would only do harm. In the spill tier it
		// would draw the very same bolt the sprite path already draws, twice per frame at full strength; in
		// the core tier there is nothing to draw, because a procedural bolt has no level curve to split an
		// over-expose share out of (its excess reaches that tier as a path emitter instead - see
		// world_sprite_light and the caller's channel pass). And should a beam layer ever also name an effect,
		// that sheet is not drawn either - draw_world_sprite returns after the bolt - so its lightmap would be
		// light with no art under it.
		if (fx.layer->beam.enabled)
		{
			return;
		}
		if (fx.layer->effect.empty())
		{
			return; // a pure timing layer: no sheet, so no baked lightmap to blit
		}
		const double life = fx.elapsed - fx.start_delay;
		// NOT BEGUN. An impact's wait for whatever causes it is spent in its start_delay, before its life
		// starts at all, so this one test covers it; there used to be a second test against flight_seconds
		// here, and it charged an impact the same wait a SECOND time - see the impact spawn in cast().
		if (life < 0.0)
		{
			return; // queued behind an earlier volley shot, or still waiting on what causes it
		}
		double ground_x = 0.0;
		double ground_y = 0.0;
		instance_ground(fx, life, ground_x, ground_y);
		const double elev = instance_elevation(fx, life);
		int frame = 0;
		if (fx.is_projectile)
		{
			frame = projectile_frame(*fx.layer, fx.dir, life);
		}
		else
		{
			const std::optional<int> at = layer_frame_at(*fx.layer, life, fx.hold_override);
			if (!at)
			{
				return;
			}
			frame = *at;
		}
		// the SAME point the sprite draws at, lift included - the light is the art's own pixels, so it has to
		// land on the art
		m_effects.draw_light_frame(fx.layer->effect, fx.layer->light_resolved, frame, ground_x,
		                          ground_y - elev, target, view, tier);
	}

	void spell_player::draw_world_sprite(std::size_t index, renderer& target, const camera& view) const
	{
		const live_fx& fx = m_live[index];
		if (fx.layer == nullptr)
		{
			return;
		}
		const double life = fx.elapsed - fx.start_delay;
		if (life < 0.0)
		{
			return; // queued behind the flight / an earlier volley shot; not begun yet
		}
		if (fx.layer->beam.enabled)
		{
			draw_beam(fx, target, view, life); // a procedural bolt, not a sprite
			return;
		}
		if (fx.layer->effect.empty())
		{
			return;
		}
		const effect_layer& layer = *fx.layer;
		const effect_player::blend_mode blend = layer.blend.value_or(m_effects.default_blend(layer.effect));
		if (fx.is_projectile)
		{
			if (life >= fx.flight_seconds)
			{
				return; // arrived - the impact instances take over
			}
			double gx = 0.0;
			double gy = 0.0;
			instance_ground(fx, life, gx, gy);
			const double elev = instance_elevation(fx, life);
			m_effects.draw_frame(target, view, layer.effect, projectile_frame(layer, fx.dir, life), gx, gy - elev,
			                     blend, layer.tint);
		}
		else
		{
			const std::optional<int> frame = layer_frame_at(layer, life, fx.hold_override);
			if (!frame)
			{
				return; // burst finished (retired this frame by update)
			}
			// the impact plays at its emitter offset from the target, lifted by its spawn_height (0 = ground)
			m_effects.draw_frame(target, view, layer.effect, *frame, fx.to_x + fx.off_x,
			                     fx.to_y + fx.off_y - instance_elevation(fx, life), blend, layer.tint);
		}
	}

	bool spell_player::world_sprite_casts_shadow(std::size_t index) const
	{
		const live_fx& fx = m_live[index];
		// THESE ARE draw_world_shadow's OWN first two tests, verbatim and in its order, and the return below is
		// the flag both of its draw_effect_shadow calls end in. That is the whole of why the two cannot drift:
		// there is no rule stated here that the draw does not also apply, and effect_player::casts_shadow reads
		// the same resolved flag draw_effect_shadow tests - load() has already folded "a thing that glows is not
		// an obstruction" into it, so neither side re-derives that rule either.
		if (fx.layer == nullptr || fx.layer->effect.empty())
		{
			return false;
		}
		// A BEAM LAYER falls out on the empty-effect test above, which is exactly where the draw ignores it too:
		// a bolt is drawn as geometry rather than off a sheet, so a beam layer normally names no effect at all
		// (layer_spawns exists precisely so such a layer still spawns).
		//
		// There is deliberately NO beam.enabled test of its own here. draw_world_shadow has none, so a layer
		// that carried a beam AND named a shadow-casting effect would still get that effect's silhouette drawn -
		// and a beam test here would then be this predicate answering false about a draw that happens, which is
		// the one direction it must never be wrong in.
		//
		// The single thing it cannot see is a sheet that failed to load: draw_effect_shadow returns on that as
		// well, and effect_player exposes no accessor for it. Conservative in the same direction as everything
		// else here - a wasted empty pass at worst, never a dropped shadow.
		return m_effects.casts_shadow(fx.layer->effect);
	}

	void spell_player::draw_world_shadow(std::size_t index, renderer& target, const camera& view,
	                                     const shadow_projection& projection) const
	{
		const live_fx& fx = m_live[index];
		if (fx.layer == nullptr || fx.layer->effect.empty())
		{
			return;
		}
		const double life = fx.elapsed - fx.start_delay;
		if (life < 0.0)
		{
			return;
		}
		const effect_layer& layer = *fx.layer;
		if (fx.is_projectile)
		{
			if (life >= fx.flight_seconds)
			{
				return;
			}
			double gx = 0.0;
			double gy = 0.0;
			instance_ground(fx, life, gx, gy);
			m_effects.draw_effect_shadow(layer.effect, projectile_frame(layer, fx.dir, life), gx, gy,
			                             instance_elevation(fx, life), target, view, projection);
		}
		else
		{
			const std::optional<int> frame = layer_frame_at(layer, life, fx.hold_override);
			if (!frame)
			{
				return;
			}
			m_effects.draw_effect_shadow(layer.effect, *frame, fx.to_x + fx.off_x, fx.to_y + fx.off_y,
			                             instance_elevation(fx, life), target, view, projection);
		}
	}

} // namespace hb::client
