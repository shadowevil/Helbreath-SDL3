#pragma once

#include "renderer.h"

#include "shared/util/rng.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace hb::client
{

// The client-side cloud + weather system, anchored to the MAP, not the screen: drops fall toward
// fixed world impact points, clouds drift over a wrapping world-space pattern, and a lightning
// strike lights a fixed stretch of ground - walk the camera through any of it and the sky stays
// pinned to the world (the first cut lived in view space and visibly traveled with the camera -
// user feedback). The SERVER will own WHAT the sky does (a cloud density and a weather type per
// map); the client owns HOW it looks - positions, drop timing, and strike moments are client
// randomness, like the light wobble. Until the server speaks, the Debug-tab dropdowns drive it.
//
// Rain: each drop falls along the wind (down-left) toward its own pre-rolled WORLD impact point,
// splashes there into an expanding elliptical ripple + 1px specks, and respawns over the current
// view. Drizzle is sparse and gentle; thunderstorm is a dense curtain with big ripples, more
// specks, and occasional lightning. Drops, splashes, and strikes only show over walkable ground.
// Clouds: clusters of overlapping soft puffs - lumpy silhouettes with readable edges - drawn into
// the light layer as drifting coverage shadows; denser skies also pull the ambient down.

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
inline constexpr double cloud_anchor_levels[cloud_density_count] = {0.0, 0.33, 0.66, 1.0};

enum class weather_type : std::uint8_t
{
	none,
	drizzle,
	rainy,
	heavy_rain,
	thunderstorm,
};
inline constexpr int weather_type_count = 5;
inline constexpr double weather_anchor_levels[weather_type_count] = {0.0, 0.3, 0.55, 0.8, 1.0};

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
	void draw_cloud_shadows(renderer& target);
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
	// The lightning strike is REAL LIGHT (user spec): the wash draws INTO the light layer (between
	// begin/end, after the local lights), so it genuinely lights the scene - washing out the night
	// ambient and the cloud shadows, brightening the world toward its own colors.
	void draw_lightning_light(renderer& target);
	// ...plus a small additive kicker OVER the composited world, alive only through the bright
	// phase, for the over-exposed white-out the multiply ceiling cannot express.
	void draw_lightning_kicker(renderer& target);

	// How much the sky dims the scene's ambient light (0 = none): cloud cover + storm gloom.
	[[nodiscard]] double ambient_gloom() const;

	// The running strike as a SHADOW-CASTING light for the caster projection pass: its world spot,
	// its wash ellipse (the shadow field matches the lit ground), and a shadow strength riding the
	// flash envelope - at the peak the bolt owns every caster in the wash, and as the light dims
	// the moon/lamps smoothly take them back. strength 0 = no flash running.
	struct flash_light
	{
		double world_x = 0.0;
		double world_y = 0.0;
		double radius_x = 0.0;
		double radius_y = 0.0;
		double strength = 0.0;
	};
	[[nodiscard]] flash_light current_flash_light() const;

	[[nodiscard]] double clouds01() const { return m_clouds01; }
	[[nodiscard]] double weather01() const { return m_weather01; }

	// Capture aid: restart the lightning flash the moment it ends, so a headless screenshot lands
	// inside one at any frame (the HB_WEATHER hook's "strobe" token; never set by gameplay).
	void set_lightning_strobe(bool strobe) { m_lightning_strobe = strobe; }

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

	void reseed_drop(drop& d, bool initial);
	void seed_cloud_field(); // once, at construction: the dense sky's full set of clusters
	// How present a cloud is at the current level: 0 = not there, 1 = fully grown. Fades in a band
	// above the cloud's threshold; scales its size and its shadow's depth together.
	[[nodiscard]] float cloud_presence(const cloud& cluster) const;
	void splash(float world_x, float world_y);
	// Pins the strike where two clouds currently COLLIDE (nearest such spot to the view center;
	// lightning is born in the collision - user spec), sized off the producing cloud.
	void begin_strike();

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

	// The shared additive glow both lightning draws lay down (lazy-builds m_flat_glow, places it at the
	// strike's world spot sized by the live radius); each caller supplies only its own peak-scaled alpha.
	void draw_flash_glow(renderer& target, std::uint8_t alpha);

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
	bool m_lightning_strobe = false;
	std::unique_ptr<texture> m_ripple_ring; // lazily built ring sprite (see make_ring)
	std::unique_ptr<texture> m_flat_glow;   // plateau blob: the lightning wash AND the cloud puffs
	hb::shared::util::rng m_rng;
};

} // namespace hb::client
