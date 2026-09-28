#pragma once

#include "camera.h" // world_point: the strike's channel is a world-space polyline
#include "renderer.h"

#include "shared/util/rng.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace hb::client
{

	// The client-side cloud + weather system, anchored to the MAP, not the screen: drops fall toward
	// fixed world impact points, clouds drift over a wrapping world-space pattern, and a lightning
	// strike pins to a fixed stretch of ground - walk the camera through any of it and the sky stays
	// pinned to the world (the first cut lived in view space and visibly traveled with the camera -
	// user feedback). The SERVER will own WHAT the sky does (a cloud density and a weather type per
	// map, pushed per map); the client owns HOW it looks - positions, drop timing, and strike moments
	// are client randomness, like the light wobble. The client-side cloud/weather steering that stood in
	// before the server spoke is gone.
	//
	// Rain: each drop falls along the wind (down-left) toward its own pre-rolled WORLD impact point,
	// splashes there into an expanding elliptical ripple + 1px specks, and respawns over the current
	// view. Drizzle is sparse and gentle; thunderstorm is a dense curtain with big ripples, more
	// specks, and occasional lightning. Drops, splashes, and strikes only show over walkable ground.
	// Clouds: clusters of overlapping soft puffs - lumpy silhouettes with readable edges - drawn into
	// the light layer as drifting coverage shadows. A denser sky dims by putting MORE CLOUD in the way,
	// not by also pulling the ambient down: that flat term is gone (see ambient_gloom).

	// The named sky tiers are ANCHORS on two continuous 0..1 levels (the server slides the real values
	// gradually between them - no instant weather): the tier enums remain as readable waypoints for
	// hooks and docs, and level_of() maps a tier to its anchor level.
	enum class cloud_density : std::uint8_t
	{
		clear,
		light,
		cloudy,
		dense,
	};
	inline constexpr int cloud_density_count = 4;
	inline constexpr std::array<double, cloud_density_count> cloud_anchor_levels{0.0, 0.33, 0.66, 1.0};

	enum class weather_type : std::uint8_t
	{
		none,
		drizzle,
		rainy,
		heavy_rain,
		thunderstorm,
	};
	inline constexpr int weather_type_count = 5;
	inline constexpr std::array<double, weather_type_count> weather_anchor_levels{0.0, 0.3, 0.55, 0.8, 1.0};

	[[nodiscard]] inline double level_of(cloud_density tier)
	{
		return cloud_anchor_levels[static_cast<std::size_t>(tier)];
	}
	[[nodiscard]] inline double level_of(weather_type tier)
	{
		return weather_anchor_levels[static_cast<std::size_t>(tier)];
	}

	// Answers "is this WORLD pixel over walkable ground?" - the screen owns the map, the weather only
	// asks. Rain streaks, splashes, and lightning centers keep to walkable tiles (never rooftops).
	using ground_probe = std::function<bool(float world_x, float world_y)>;

	// One row of tuning per weather type: drop count/speed set the curtain's density, streak length its
	// look, ripple size and speck count the impact violence, gloom the sky darkening. Drizzle is barely
	// there; thunderstorm is a wall of water. (The anchor rows + interpolation live in weather.cpp.)
	struct weather_tuning
	{
		int drop_count = 0;
		float fall_speed = 0.0f;    // px/s of remaining-fall consumed (the wind shear adds the sideways part)
		float streak_length = 0.0f; // px of visible streak per drop
		float ripple_radius = 0.0f; // full-grown ripple radius, px
		int speck_count = 0;        // splash specks per impact
		double gloom = 0.0;         // how much this weather alone dims the ambient
	};

	class weather_system
	{
	public:
		weather_system();

		// The continuous sky levels (0..1 each) - the server slides these gradually; the tunings
		// interpolate between the tier anchors so every value in between is a real in-between sky.
		void set_levels(double clouds01, double weather01);
		// Tier convenience (capture hooks): jumps straight to the named anchors.
		void set(cloud_density clouds, weather_type weather)
		{
			set_levels(level_of(clouds), level_of(weather));
		}
		// The view SIZE the effects must fill (drop/cloud pool sizing; reseeds on change).
		void set_view(int view_width, int view_height);
		// Where the view sits on the map this frame (world px of its top-left corner). Called every
		// update AND before drawing, so world-anchored effects convert to the live camera exactly.
		void set_view_origin(double world_left, double world_top);
		// The day-night blend for the cloud shadows' tint (1 = full day): day shadows carry a faint
		// warm yellow, night shadows a faint blue - subtle color instead of flat darkness (user spec).
		void set_day_strength(double day_strength);
		void update(double step_seconds, const ground_probe& walkable);

		// Cloud shadows: lumpy drifting clusters drawn INTO the light layer (between begin/end).
		// HOW A CLOUD IS APPLIED. The geometry is identical either way; only what the puffs do to the buffer
		// changes, which is the whole of "a cloud is a thing between the sun and the ground" versus "a cloud
		// is a thing that darkens the frame".
		enum class cloud_mode
		{
			// The original OPERATOR: alpha-blend a coloured tint over the light buffer (draw_tinted_scaled,
			// the plain alpha blitter). Where the puffs reach coverage a over a buffer value S, the result is
			// S * (1 - a) + T * a - the same fraction of S removed that the mask below removes, and then a
			// FLOOR of the tint colour added back. So the cloud occludes AND recolours, and the floor makes
			// this branch the BRIGHTER of the two, not the darker one.
			//
			// IT DOES NOT DIM A LAMP, and the claim that once stood here - that it "cannot tell the sky's
			// light from a lamp's" - was describing the operator where the property belongs to the CALL. The
			// operator is indeed blind to what sits under it, but in_game_screen invokes BOTH branches at the
			// identical point, after the celestial fills and before the first local pool, so what sits under
			// it is only ever sun + moon. Neither branch has ever been handed a local light to dim.
			//
			// It is the original operator and no longer the original FRAME: the flat per-cover ambient
			// dimming that model also carried was removed with cloud_tuning::gloom and left for both
			// branches, so this reproduces the old mechanism against the current ambient. See the long note
			// in draw_cloud_shadows for why that term cannot be put back on this side of the API.
			tint,
			// A real OCCLUDER: the puffs go into a shadow mask (white = nothing blocked) and MULTIPLY the
			// buffer, so the same coverage a leaves S * (1 - a) - a FRACTION of what the sky is contributing
			// removed, with no colour of its own put back. Against the branch above that missing T * a floor
			// is the WHOLE remaining difference: what is left under a cloud here is whatever the moon and the
			// skyglow give, instead of an invented colour for shade.
			//
			// A lamp under an overcast punching through at full strength is the CALL SITE's doing, not this
			// operator's. It holds because this runs before any local pool goes down - which is equally true
			// of the tint branch - so it is not a reason to prefer this mode. Move either call below the
			// pools and both would start dimming lamps.
			occlude
		};
		// `ground_offset_x/y` is where the cloud layer's shadow lands relative to the cloud itself, in world
		// px - the caller works it out from the sun's real position and the layer's altitude, because that is
		// where the sky's geometry lives. Zero puts the shadow directly beneath its cloud, which is only ever
		// correct at noon.
		void draw_cloud_shadows(renderer& target, cloud_mode mode = cloud_mode::tint,
		                        float ground_offset_x = 0.0f, float ground_offset_y = 0.0f);
		// How high the cloud deck sits, in world px. Finite and deliberately so: the clouds are a layer a
		// little way up, not a backdrop at infinity, so the light through a gap lands OFFSET from the gap and
		// a shaft through it spreads as it comes down. Exposed because the shafts need the same number the
		// shadows are projected with, and the two must not disagree.
		[[nodiscard]] static double cloud_altitude_pixels();
		// How strong a MOON shaft is against a noon sun shaft. Its own number on purpose: the obvious one to
		// reach for is light_moon_shadow_opacity, but that says how DARK a moon shadow is, which is a
		// different question from how much moonlight there is to scatter - borrowing it ran every night
		// shaft at a third strength and culled most of them away entirely (user report).
		[[nodiscard]] static double moon_shaft_share();
		// SUN AND MOON SHAFTS through the breaks in the deck. Drawn ADDITIVELY over the composited world,
		// because a shaft is scattering you SEE in the air rather than a light source: the bright patch on
		// the ground is already the sun simply not being blocked, and making the beam an emitter as well
		// would count the same light twice (.claude/design/plans/partial/lighting-rework.md 6).
		//
		// Takes the SAME ground offset the shadows are drawn with, so a shaft and the lit patch it lands on
		// agree about where the sun is. `strength` is how much sky light there is at all (0 indoors, 0 with
		// no sun or moon up) - a shaft is the sky's light and must vanish with it.
		void draw_light_shafts(renderer& target, float ground_offset_x, float ground_offset_y, float strength);
		// Ground ripples + splash specks ONLY, drawn at TILE LEVEL right after the ground tiles and
		// BEFORE objects/entities: they lie on the bare ground, so the whole world draws over them.
		// The falling STREAKS are no longer drawn here - each one is now depth-sorted into the object
		// pass by its own impact tile (see falling_streak_* below), so a drop in front of a prop draws
		// over it and one behind is occluded (user spec). The light layer shades both the same way.
		void draw_ground_splashes(renderer& target);

		// The falling streaks, exposed for the world's depth-sorted pass. The caller queues one entry per
		// streak keyed by its impact tile (falling_streak_impact) alongside the objects/entities, sorts
		// the lot by tile, then calls draw_falling_streak in that order - so streaks interleave with the
		// world by depth instead of all painting under it. set_view_origin() must be current first, like
		// every world-anchored weather draw.
		[[nodiscard]] std::size_t falling_streak_count() const { return m_drops.size(); }
		// The WORLD impact point of streak `index` - the tile it falls onto, which is its sort key.
		[[nodiscard]] bool falling_streak_impact(std::size_t index, float& world_x, float& world_y) const;
		// Draws streak `index` exactly as it looked before (same slant, length, alpha, off-view cull) -
		// only WHEN it draws (its z-order) has changed, not how it looks.
		void draw_falling_streak(renderer& target, std::size_t index) const;
		// THE STRIKE EMITS NO LIGHT ANY MORE. Its wash into the light layer and the post-composite kicker
		// over the lit world were deleted with the rest of the bespoke emitters
		// (.claude/design/plans/partial/lighting-rework.md 1a) and come back as contributors to the one field. Everything
		// else about a strike is untouched: it is still born where two clouds collide, still runs its
		// bloom/dim/shrink life, and its rising edge still schedules the thunder (see current_flash_light).

		// How much the sky dims the scene's ambient light (0 = none): STORM HAZE ALONE now, not the cover.
		// The cover's flat share went when the puffs became occluders and started delivering it where the
		// clouds actually are - see the note on cloud_tuning in weather.cpp.
		[[nodiscard]] double ambient_gloom() const;

		// The running strike's live state: its world spot, its ellipse on the ground, and a strength
		// riding the flash envelope (0 = no flash running). The AMBIENT DIRECTOR reads it - a rising edge
		// schedules a positional thunderstrike whose delay is the distance from the listener - so this is
		// audio and behaviour, not light. It also fed the caster projection pass while the strike was a
		// shadow-casting light; that consumer is gone.
		struct flash_light
		{
			double world_x = 0.0;
			double world_y = 0.0;
			double radius_x = 0.0;
			double radius_y = 0.0;
			double strength = 0.0;
		};
		[[nodiscard]] flash_light current_flash_light() const;

		// THE STRIKE'S CHANNEL: the jagged line it comes down, in world px, cloud end first. Built ONCE when
		// the strike is born - a bolt that re-rolled its own shape every frame would boil rather than hang in
		// the air for its half-second.
		//
		// It is geometry only. The channel is not drawn here and throws no light of its own; the caller
		// declares it as a path emitter and the field does both, which is why a strike needs no bespoke
		// compositing of the kind .claude/design/plans/partial/lighting-rework.md 1a was written to delete.
		[[nodiscard]] std::span<const world_point> strike_path() const { return m_strike_path; }

		[[nodiscard]] double clouds01() const { return m_clouds01; }
		[[nodiscard]] double weather01() const { return m_weather01; }

	private:
		struct drop
		{
			float impact_x = 0.0f; // the WORLD point this drop will strike
			float impact_y = 0.0f;
			float height = 0.0f; // remaining fall, px; the streak draws up-wind of the impact by this
			float speed_scale = 1.0f;
		};
		struct ripple
		{
			float x = 0.0f; // world px
			float y = 0.0f;
			float max_radius = 0.0f;
			double age_seconds = 0.0;
		};
		struct speck
		{
			float x = 0.0f; // world px
			float y = 0.0f;
			float velocity_x = 0.0f;
			float velocity_y = 0.0f;
			double age_seconds = 0.0;
		};
		// One puff of a cloud cluster: a soft plateau blob offset from the cluster's center. The alpha
		// SCALE is the puff's rolled variety; the live cloud level supplies the base darkness at draw,
		// so a sliding level dims/deepens the same clouds instead of reseeding them.
		struct cloud_puff
		{
			float offset_x = 0.0f;
			float offset_y = 0.0f;
			float radius = 0.0f;
			float alpha_scale = 1.0f;
		};
		// One cloud of the PERSISTENT field: a cluster of puffs anchored in the wrapping pattern space,
		// drifting with the wind forever. The full dense-sky set is seeded ONCE; each cloud carries the
		// cover level at which it materializes, so a sliding level grows clouds up from nothing and
		// dissolves them in place - never a relayout (the first cut reseeded positions on tier changes
		// and the whole sky visibly jumped - user feedback).
		struct cloud
		{
			float base_x = 0.0f; // pattern-space anchor (world px modulo the pattern period)
			float base_y = 0.0f;
			float drift_scale = 1.0f;
			float extent = 0.0f;    // the widest reach of any puff from the center (collision + flash size)
			float threshold = 0.0f; // the cloud level at which this cluster starts to materialize
			std::vector<cloud_puff> puffs;
		};

		// One candidate shaft: a fixed spot on the drifting deck that MIGHT be a hole. Whether it actually
		// shines is measured at draw time from the clouds themselves (see cloud_coverage_at), so a shaft
		// puts itself out when a cluster slides over it and lights again when the cluster passes - which is
		// what makes the rays sweep instead of blinking on the spot.
		struct light_shaft
		{
			float base_x = 0.0f; // pattern-space anchor, exactly like a cluster's
			float base_y = 0.0f;
			float width = 0.0f; // how wide the hole is, world px
			float phase = 0.0f; // its own place in the breathing cycle, so shafts never pulse in unison
		};

		void reseed_drop(drop& d, bool initial);
		void seed_cloud_field(); // once, at construction: the dense sky's full set of clusters
		// How much cloud sits over a point of the deck, 0 (open sky) to 1 (solid). Pattern space, with the
		// drift already applied by the caller. This is what tells a shaft whether it has a hole to shine
		// through. It reads the same puff data draw_cloud_shadows draws, but "same data" is not "same
		// answer" - it re-derives the shape, the profile and the stacking rule in its own arithmetic, and
		// has been wrong about two of the three. The implementation comment records what each term is
		// matching; keep the two functions side by side when changing either.
		[[nodiscard]] float cloud_coverage_at(double pattern_x, double pattern_y, double drift) const;
		// How present a cloud is at the current level: 0 = not there, 1 = fully grown. Fades in a band
		// above the cloud's threshold; scales its size and its shadow's depth together.
		[[nodiscard]] float cloud_presence(const cloud& cluster) const;
		void splash(float world_x, float world_y);
		// Pins the strike where two clouds currently COLLIDE (nearest such spot to the view center;
		// lightning is born in the collision - user spec), sized off the producing cloud.
		void begin_strike();
		// Rolls this strike's channel, once, from the spot begin_strike just pinned.
		void build_strike_path();

		// The strike's life at this instant: how wide it is (fraction of its full reach) and how bright
		// (1 = peak). Three phases: BLOOM (radius races out at full brightness), DIM (the light dies
		// down to a low residual while the shape holds), SHRINK (the dim patch pulls in quickly and is
		// gone) - the user-specified lifecycle.
		struct flash_state
		{
			bool active = false;
			double radius_scale = 0.0;
			double brightness = 0.0;
		};
		[[nodiscard]] flash_state flash_now() const;

		double m_clouds01 = 0.0;
		double m_weather01 = 0.0;
		// the interpolated tuning for the CURRENT m_weather01, recomputed only when the level changes
		// (set_levels) instead of every update/splash/streak draw - identical value, computed once.
		weather_tuning m_tuning{};
		int m_view_width = 0;
		int m_view_height = 0;
		double m_view_left = 0.0; // the view's world-space top-left, refreshed every frame
		double m_view_top = 0.0;
		double m_day_strength = 1.0;  // 1 = full day (warm cloud shadows), 0 = night (blue ones)
		double m_drift_seconds = 0.0; // accumulated cloud drift time
		std::vector<drop> m_drops;
		std::vector<ripple> m_ripples;
		std::vector<speck> m_specks;
		std::vector<cloud> m_cloud_blobs;
		double m_lightning_countdown_seconds = 0.0; // time until the next strike (thunderstorm only)
		double m_flash_age_seconds = -1.0;          // seconds into the current flash; < 0 = no flash
		double m_flash_fade_seconds = 0.0;          // this strike's fade-out length (rolled per strike)
		float m_flash_x = 0.0f;                     // the strike's WORLD spot and ground reach
		float m_flash_y = 0.0f;
		float m_flash_radius = 0.0f;
		// WHERE THE LAST BOLT LANDED, kept so the next one can refuse to land on top of it (begin_strike's
		// restrike exclusion). Its own pair rather than m_flash_x/y read back, for two reasons: the
		// exclusion is tested while the new strike is still being CHOSEN, so it must not be reading a field
		// the same function is on its way to overwrite, and it needs the flag below - without one, the first
		// strike of a session would be excluded from wherever a zero-initialized m_flash_x/y happened to
		// sit, which is a real spot on the map rather than "nowhere".
		double m_last_strike_x = 0.0;
		double m_last_strike_y = 0.0;
		bool m_has_last_strike = false;
		std::unique_ptr<texture> m_ripple_ring; // lazily built ring sprite (see make_ring)
		// soft blob: the cloud puffs. NOT a plateau - see make_cloud_puff for why a flat disc reads as a disc
		std::unique_ptr<texture> m_cloud_puff;
		std::vector<world_point> m_strike_path; // this strike's channel, rebuilt per strike
		std::vector<light_shaft> m_shafts;
		std::unique_ptr<texture> m_shaft_glow;
		hb::shared::util::rng m_rng;
	};

} // namespace hb::client
