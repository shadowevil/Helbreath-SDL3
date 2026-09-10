#pragma once

#include "renderer.h"           // color
#include "static_electricity.h" // static_spec - a record's "static" block

#include <cmath>
#include <cstdint>
#include <map>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

class asset_archives;

//=============================================================================
// THE CLIENT'S PER-STATUS PRESENTATION RECORD - `data/statuses.json`, inside `effects.hba`
// (design/plans/spells.md 4.47 for the tint, 4.43 for the aura).
//
// It carries the two facts about how a status LOOKS that the server has no column for:
//
//   THE BODY TREATMENT - a status that afflicts an entity should be visible ON that entity, not only as
//     a ring at its feet: chilled turns it cold, poisoned green, berserk warm, and burning /
//     electrocuted are to follow. There is NOT ONE MECHANISM for this and that is the whole shape of the
//     file - see `status_tint_model` below. Three of the five models are 1999's own, and a first pass
//     that put every status on a single one drew none of them correctly.
//   THE AURA'S ANCHOR - whether the aura sheet the server names in `status_effects.display_id` hangs at
//     the entity's FEET or over its HEAD. The sheet is the server's; which end of the entity it belongs
//     at is presentation, and lives here. See `status_aura_anchor` below for why it cannot be derived.
//
// AND TWO ADDITIONS THAT ARE NEITHER: a LIGHT a body treatment throws (status_light - berserk, so its glow
// survives the light layer's multiply at night) and STATIC ELECTRICITY over the body (static_spec -
// electrocuted's procedural sparks). Neither changes the body's own pixels.
//
// IT IS DELIBERATELY CLIENT-SIDE DATA, with no column, no wire field and no server change. The question
// was settled once already: migration 0065 declined the tint column that 4.43 had contemplated, on the
// grounds that a colour is presentation and the server has no use for one. `display_id` could not be
// reused either - it already names the AURA sheet, and a status may want both a ring and an overlay.
// The trade-off, stated so nobody is surprised by it: a reader of world.db's `status_effects` sees no
// hint that a status has an overlay at all, or where its aura hangs. This file is where that hint lives.
//
// THE KEY IS `status_effects.internal_name`, which the client already receives in
// `status_effect_cache_row` and already uses to build its localization keys - so an overlay is bound to
// a status by the same name the loc strings are, and nothing has to learn the schema to author one.
//=============================================================================

// WHICH END OF THE ENTITY a status's aura sheet hangs at.
//
// GROUND is the ward auras: the sheet's lowest ink is floored on to the near edge of the tile its owner
// stands on, and it draws UNDER the entity - a ring at the feet. OVERHEAD is poison: the sheet's lowest
// ink sits on the top of the entity's own silhouette and draws OVER it - a cloud on the head, which is
// where 1999 put it (`CheckActiveAura2`, `Client/Game.cpp:42148-42152`: `sY + 120 - the owner's height`,
// i.e. scaled by how tall the thing is).
//
// BODY is a THIRD case and it is placed exactly as GROUND is - same floor, same centring - and differs
// only in DRAW ORDER: it takes the air tie, so the sheet plays OVER the entity instead of behind it. That
// is what electrocution's sparks and burning's flames need, because both are things happening TO the
// body and belong in front of the pixels they are treating; drawn at GROUND's tie the entity hides the
// middle of every frame, and pinned OVERHEAD they float in the air above a character who looks fine.
//
// IT CANNOT BE DERIVED FROM THE ART, which is the whole reason it is authored rather than measured.
// `poison_cloud_small`'s ink runs -163..-136 in anchor space and `spin_slash`'s runs -167..-121 - the
// cloud's range sits entirely INSIDE the ring's, so no property of a sheet's own geometry separates the
// two. The difference is what the status MEANS. BODY against GROUND is the sharpest form of that: the
// geometry is not merely inseparable, it is IDENTICAL, and only the meaning differs.
enum class status_aura_anchor
{
	ground,   // the default: floored on to the tile the entity stands on, drawn under it
	overhead, // pinned to the top of the entity's silhouette, drawn over it
	body      // placed exactly as `ground`, drawn OVER the entity - sparks and flames on a body
};

// HOW A STATUS IS DRAWN ON TO THE ENTITY - the "blend" field of a statuses.json record.
//
// It is NOT `tint_blend`, and the distinction is the point: `tint_blend` names a BLIT MODE the renderer
// implements (alpha-over, additive, subtractive), where this names a DRAW MODEL the entity path builds
// out of those blits. Some of these are several passes; one of them is no pass at all.
//
// 1999 HAS FOUR OF THESE, NOT ONE, and flattening them on to a single model is why a first pass at this
// matched none of them. The four call sites, all in `reference/original/Client/Game.cpp`:
//
//   :8622-8634  ONE body draw with three branches - `PutTransSprite` when invisible, `PutSpriteRGB`
//               with per-channel offsets when frozen, plain `PutSpriteFast` otherwise. They are
//               BRANCHES, so they cannot compose: a body is drawn exactly once.
//   :9669       Berserk's `PutTransSpriteRGB(..., 0, -5, -5)`, layered ON TOP of whichever branch ran.
//   :8615       the shadow is skipped entirely while invisible (`m_cDetailLevel != 0 && !bInv`).
//   :42148      status bit 0x80 is an effect SPRITE over the head, not a body treatment at all - that
//               is our `aura_anchor`, and it is a different mechanism from everything here.
//
// THE MAGNITUDES ARE OURS, THE DIRECTIONS ARE 1999'S (user, 2026-09-08: "all status tints were very
// light instead of being more prominent - we need them to stick out more. Same goes with berserk").
// The original's numbers are genuinely faint - Berserk moves green 8% and blue 16%, Frozen's palette
// offsets are gentler still - and at 1999's sprite size and lighting that read as a flush where on our
// renderer it nearly vanishes. So every record copies the MODEL and the CHANNEL DIRECTIONS and authors
// its own strength, and every one of those strengths is data in `data/statuses.json` rather than a
// constant here, because it is exactly the kind of dial that gets turned after seeing it in motion.
enum class status_tint_model
{
	// A FLAT COLOUR laid over the entity's footprint in proportion to its alpha. Colours and darkens
	// together, so a strong value flattens the art toward a cutout. Legacy, and the default: a record
	// authored before the other four existed must keep the pixels it had.
	alpha,
	// A FLAT COLOUR added to the footprint. Only ever brightens, and leaves the art's own contrast
	// exactly where it was, shifted - which is what makes it read as paint rather than as light. Legacy.
	additive,
	// 1999's FROZEN, and the model for every affliction: a SIGNED PER-CHANNEL OFFSET applied to the
	// entity's own pixels (`status_overlay::offset_r/g/b`), no colour at all. `PutSpriteRGB` replaced the
	// normal draw with an offset one, so nothing is laid over anything - the body simply IS a few steps
	// colder. Its artefact is that the offsets CLAMP: a red pulled down 60 crushes every dark red texel
	// to nothing, so the shadows flatten while the midtones just shift. That flattening is the right
	// artefact for something being taken away, and it is the one the holds were argued for.
	replace,
	// 1999's BERSERK: the entity's own art drawn a SECOND time over itself, additively, scaled per
	// channel. Bright texels bloom, dark texels stay dark, and the art's internal contrast is AMPLIFIED
	// rather than painted over - the only model of the five that can see what it is treating, and the
	// one the user called "holographic". Its guard is that contrast figure: pushed too far it saturates
	// and collapses back into a silhouette, which is the ceiling on how hard it can be driven.
	composite,
	// 1999's INVISIBILITY: NO COLOUR AT ALL. `PutTransSprite` takes no RGB arguments - the body is drawn
	// translucent and nothing else happens to it, and the pale yellow-green a player remembers is the
	// GRASS showing through, not an authored hue. That is why it must not be a tint: over stone the
	// original read grey, and a colour of our own would make it look the same everywhere. The shadow
	// goes with it (`casts_shadow`).
	//
	// AND IT IS THE ONLY MODEL THAT LAYERS WITH ANOTHER (design/plans/spells.md 4.76) - see
	// status_body_layer below.
	translucent
};
// A body drawn exactly as it always was: the default `body_alpha`, and the value that means "this record
// does not make the entity translucent".
inline constexpr std::uint8_t opaque_body_alpha = 255;

// WHICH LAYER OF THE BODY a record resolves on - and there are exactly two, because exactly one status blends
// (design/plans/spells.md 4.76; the user: "Invisbility is the only status that blends other status visuals").
//
//   treatment  every colour model - alpha, additive, replace, composite. ONE record wins, by priority, exactly
//              as 4.53 built it: Berserk against Chilled, Poison against Burn, still one winner, because
//              several treatments of a body's own pixels laid over one another read as none of them.
//   veil       `translucent` alone, resolved APART and laid over whichever treatment won. It is the one model
//              that touches no colour - only how much of the body is there, and its shadow - so it has no
//              channel to fight a treatment over, and an invisible berserker can be both at once.
//
// THE MODEL DECIDES THE LAYER, NOT THE STATUS NAME. What makes Invisibility blendable is exactly that it is
// colourless, and a client table keyed on a server content name is the fault the status key audit exists to
// catch. Invisibility is the only `translucent` record in the catalogue, so this IS the ruling as it stands.
// A second translucent record would layer too, competing with the first on priority - a decision to take on
// purpose, so raise it before authoring one rather than discovering it.
//
// How the two meet at the draw is in_game_screen::resolve_status_body and the body draw: the treatment is
// laid on first, and the veil dissolves the TREATED body as a whole.
enum class status_body_layer
{
	treatment,
	veil
};

// THE SHIMMER'S WAVEFORM, returned in -1..+1 and multiplied by an amplitude by whoever asked. It lives
// here, as a free function on three bare numbers, because BOTH the record and the fade's copy of it need
// it and neither owns the other - the same reason `scaled_offsets` sits on the record rather than at the
// draw. One definition means a body cannot shimmer to one shape while it is held and another while it
// ebbs.
//
// TWO SINES, NOT ONE, when a beat ratio is authored. A single sine is a METRONOME: the eye locks on to
// its period within two cycles and what should read as light catching a half-there body reads as a
// pulsing marker. Adding a second wave at an incommensurate period gives an envelope that wanders and
// never quite repeats - measured at the authored 1500 ms / 1.37, the pair realigns only every 5.6 s -
// which is what makes it read as shimmer rather than as a blink. The two are weighted EQUALLY, so the
// amplitude the caller passes is still the exact peak-to-centre swing; it is simply reached rarely (the
// typical excursion is about half of it), and that under-driving is deliberate - it is the difference
// between a body that mostly sits at its authored alpha and one that is always moving.
//
// A ratio of 0 means "one wave", and that is a real choice rather than a disabled feature: a treatment
// that wants a clean, countable pulse - a heartbeat, a charge cycle - should have one.
[[nodiscard]] inline double status_shimmer_swing(double phase_seconds, double period_seconds,
                                                 double beat_ratio)
{
	constexpr double two_pi = 2.0 * std::numbers::pi;
	// A floor of one frame at 60 fps on the period, for the same reason the fades have one: the period is
	// a divisor, and an authored 0 would divide by nothing. The loader already clamps, and this guards the
	// fade's copy, which can be seeded from anywhere.
	constexpr double min_shimmer_period_seconds = 1.0 / 60.0;
	// Equal weights, so the sum's peak is exactly 1 and `shimmer_alpha` keeps meaning "the peak swing".
	constexpr double beat_weight = 0.5;
	const double period = std::max(min_shimmer_period_seconds, period_seconds);
	const double primary = std::sin(two_pi * phase_seconds / period);
	if (beat_ratio <= 0.0)
	{
		return primary;
	}
	const double beat = std::sin(two_pi * phase_seconds / (period * beat_ratio));
	return beat_weight * (primary + beat);
}

// THE LIGHT A BODY TREATMENT THROWS - a record's "light" block (user, 2026-09-10, confirming that the light
// layer swallows Berserk at night: "It might be wise to actually add a light source to the berserk effect so
// it shines through").
//
// WHY A LIGHT AND NOT A STRONGER GLOW. Every body treatment is drawn in the world pass, and the light layer
// then MULTIPLIES the finished frame - so at night a glow is darkened together with the body it sits on, and
// no strength can push a pixel past what the light over it allows. A light raises that ceiling where the body
// stands: by night the pool lifts the dark round the body and the glow reads on top of it; by day the sun has
// already filled the light layer to the top, so the pool adds nothing and the daytime look cannot move.
//
// IT IS AN EMITTER LIKE EVERY OTHER (light_controller.h), declared once per frame per treated body by
// in_game_screen::gather_status_lights and drawn by the same pool loop as the lamps. It rides the treatment's
// FADE, so it blooms on and ebbs off with the glow, and it belongs to the record that wins ITS LAYER
// (status_body_layer) - so an invisible berserker's pool shines, because Berserk still wins the treatment
// layer under the veil (spells.md 4.76; before that ruling it did not). The veil does NOT dim it: the pool
// lights the ground round the body rather than the body, and a dimmed pool would let the night bury the glow
// again, which is the failure the light exists to fix. The flags it is declared with (no shadows,
// depth-compared, not weather-dimmed, soft-edged) are fixed there, with the reasons.
struct status_light
{
	bool enabled = false;
	color tint{255, 255, 255, 255};
	double intensity = 1.0;       // the pool's strength; above 1 is spent as extra passes, so the hue holds
	double radius = 0.0;          // world px, the wide (screen x) axis
	double radius_y = 0.0;        // world px, the tall axis - a body is lit round, not foreshortened
	double lift = 0.0;            // px above the foot the pool is centred on - the body's middle, not its boots
	double flicker = 0.0;         // the +- fraction of intensity it breathes by (flame_noise); 0 = steady
	double flicker_seconds = 0.5; // the breathing's base period
};

// One status's authored presentation.
struct status_overlay
{
	// WHICH OF THE FIVE DRAW MODELS this record uses - see status_tint_model. `alpha` is the default so a
	// record authored before the others existed keeps the pixels it had.
	status_tint_model model = status_tint_model::alpha;
	// THE COLOUR CHANNELS, and what they mean depends on `model`.
	//
	//   alpha / additive : rgb is a flat colour laid over the entity's footprint, and the alpha is the
	//                      whole of the "how strong" knob.
	//   composite        : rgb is a per-channel MULTIPLIER on the entity's own texels as they are added
	//                      back over themselves (255 = x1.0), and the alpha is the intensity of that added
	//                      pass. The multiplier is where Berserk's warm shift lives: suppressing green and
	//                      blue in the ADDED light is 1999's direction, and how far to suppress them is
	//                      ours. Author the triple with its largest channel at 255 so the alpha alone means
	//                      strength - nothing enforces it, but the moment one record peaks at 200 and
	//                      another at 255 their alphas stop comparing.
	//   replace          : UNUSED except for the alpha, which is the strength the offsets below are scaled
	//                      by. Read `offset_r/g/b` instead.
	//   translucent      : UNUSED. This model applies no colour at all, by design.
	//
	// ALPHA 0 means "this record lays no colour on", which is what an entry authoring only an aura anchor
	// keeps - the draw path already reads a zero alpha as no overlay, so a colourless record needs no
	// second flag to say so.
	color overlay{0, 0, 0, 0};
	// THE SIGNED PER-CHANNEL OFFSET the `replace` model applies to the entity's own pixels, in 0-255 steps,
	// scaled by `overlay.a` and by the fade level. This is 1999's `PutSpriteRGB` argument triple.
	//
	// FROZEN'S OWN NUMBERS, worked out so the direction is on the record rather than in a memory: the
	// original passes `m_wR[10] - m_wR[0]/2` per channel, where entry 10 is `RGB(0, 35, 60)` and entry 0 is
	// `RGB(100, 100, 100)` (Game.cpp:711-724 - note entry 10 is assigned a gold first and immediately
	// overwritten, the comment there calls it "buggy"). That is (-50, -15, +10) out of 255: red pulled down
	// HARD, green pulled down a little, blue nudged up. So 1999's cold body is cold by SUPPRESSING RED, not
	// by adding blue - which is why it reads as drained flesh where a blue wash reads as paint.
	//
	// IT IS APPLIED THROUGH THE FOOTPRINT, not by re-drawing the layers: a constant per channel does not
	// care what is under it, so one additive pass for the positive channels and one subtractive pass for
	// the negative ones over the silhouette bake reproduces `src + offset` exactly, with the same clamping
	// at both ends. That clamping is the model's whole artefact - see status_tint_model::replace.
	int offset_r = 0;
	int offset_g = 0;
	int offset_b = 0;
	// HOW SOLID THE ENTITY ITSELF IS DRAWN while this status holds - 255 is untouched, and is what every
	// status authored before this existed keeps. Below 255 the body AND its worn gear are drawn at that
	// alpha, which is the "slightly transparent" half of Invisibility's treatment. It is a property of
	// the LOOK and not of the status, exactly like the colour, so it is authored beside it.
	//
	// IT IS NOT THE OVERLAY'S ALPHA and the two must not be confused: `overlay.a` is how strongly the
	// colour is laid ON, this is how much of the entity is there to lay it on. Invisibility wants a
	// faint body under a full-strength glow, which no single number can express.
	//
	// THE FADE RAMPS IT TOO, from 255 down to the authored value, so a body dissolves rather than
	// blinking out - the same `level` the colour rides, for the same reason.
	std::uint8_t body_alpha = opaque_body_alpha;
	// THE SHIMMER - a periodic modulation of `body_alpha`, and the whole of it (user, 2026-09-08: "I would
	// also like to add a shimmering effect to it"). It is NOT a sixth draw model and deliberately so: a
	// shimmer is a thing that HAPPENS to a treatment over time, not a different way of laying one on, so
	// making it a model would have forced every future combination to be its own model. It rides on the
	// one number the `translucent` model already has, which is why it needs no new draw, no new pass and
	// no new bake - `status_body_alpha_of` returns a different answer each frame and everything
	// downstream is untouched.
	//
	// THIS IS AN ADDITION, NOT A RESTORATION, and it is worth saying plainly next to the numbers: 1999's
	// invisibility is a flat `PutTransSprite` (Game.cpp:8623) with no colour and no animation at all. The
	// shimmer is ours.
	//
	//   shimmer_alpha  the PEAK swing in alpha steps, either side of the authored `body_alpha`. 0 is the
	//                  default and means "no shimmer", which is every record but one.
	//   period         the primary wave's period.
	//   beat_ratio     the second wave's period as a MULTIPLE of the first, or 0 for a single wave. See
	//                  status_shimmer_swing for why two waves and not one.
	//
	// THE AUTHORED ALPHA STAYS THE CENTRE, not a floor and not a ceiling, and that is the constraint the
	// amplitude lives inside. Invisibility's `body_alpha` is 120 because 96 was rejected outright ("the
	// Invisibility is slightly too much transparency. Makes it super hard to see the player") - so a
	// shimmer clamped ABOVE 120 would make an invisible player easier to see than the spell allows, and
	// one clamped BELOW it would quietly re-darken past the value that was accepted. Centred, the MEAN
	// visibility is exactly the accepted number and only the instant-by-instant reading moves. That
	// invariance is the argument; keep it if the amplitude is ever retuned.
	//
	// IT RIDES THE FADE LEVEL like everything else here, so a status arriving does not wobble a body that
	// is still solid - the swing grows with the translucency it is modulating.
	std::uint8_t shimmer_alpha = 0;
	double shimmer_period_seconds = 0.0;
	double shimmer_beat_ratio = 0.0;
	// WHICH ONE WINS when an entity carries several overlaying statuses at once - WITHIN ONE LAYER
	// (status_body_layer). They are NOT blended: N flat colours over one another average out to mud and
	// read as neither status, so exactly one treatment draws and it is the highest priority present. The
	// veil is the one exception and it is structural rather than a priority: a `translucent` record never
	// competes with a treatment at all, so no priority can make Invisibility hide a Berserk glow or let a
	// Berserk glow cancel Invisibility. Ties resolve to whichever the server listed first,
	// which is stable within a tick and does not matter between two statuses an author gave equal
	// weight. Authored as a field rather than derived from file order so an insertion cannot silently
	// re-rank the whole catalogue.
	int priority = 0;
	// HOW LONG THE COLOUR TAKES TO BLOOM ON AND EBB OFF (user, 2026-09-06: "The status tints should fade
	// in and fade out. Currently it tints instantly and disappears instantly"). A status snapping to full
	// colour and vanishing again reads as a rendering fault rather than as an effect arriving.
	//
	// They are authored HERE, with the colour, rather than in code, because a fade is a property of the
	// LOOK: a frost creeping over armour and a shock snapping on want different attacks, and neither is a
	// fact about the status the server applies.
	//
	// Both are floors of one frame - a zero would divide the ramp rate by nothing - so "no fade" is not
	// expressible and does not need to be: the shortest authored value is already imperceptible.
	double fade_in_seconds = 0.0;
	double fade_out_seconds = 0.0;
	// WHERE THIS STATUS'S AURA HANGS - see status_aura_anchor. Ground by default, so every status that
	// was authored before this field existed keeps the ring-at-the-feet placement it already had.
	status_aura_anchor aura_anchor = status_aura_anchor::ground;
	// WHICH SHEET THE AURA IS, FOR A STATUS THE SERVER NAMES NONE FOR - an effects.json id, empty for
	// every status whose sheet arrives on the wire.
	//
	// `status_effects.display_id` REMAINS AUTHORITATIVE and this can never override it: the draw path
	// reads this ONLY when that column is empty. So the server keeps deciding which statuses carry a ring
	// and this decides nothing except what to draw where it decided nothing - which is the same division
	// `aura_anchor` and `aura_tint` already sit on, and the reason all three live here rather than in a
	// column.
	//
	// IT EXISTS BECAUSE SQL DECLINED TO PICK, AND SAID SO. Migrations 0096/0097/0105 seeded `immobile`,
	// `paralyzed`, `inhibited`, `burn` and `electrocuted` with `display_id ''` deliberately: nothing in
	// the aura catalogue means "cannot move" or "cannot cast", and borrowing a ward's ring would read as
	// PROTECTION - the exact opposite of what is happening to the victim (spells.md 4.53, which states
	// outright that "whether anything authored can serve is a client question"). This field is where the
	// client answers it, and a status still shows nothing until someone authors an answer.
	//
	// AN EFFECTS.JSON ID, NOT A SHEET PATH, and the indirection is load-bearing: an id carries its own
	// blend, pace and tint, so an ADDITIVE alias on an existing sheet is authorable without touching art
	// (`confusion_halo`). Every sheet reached this way is already in the archive.
	std::string aura_effect;
	// A PER-CHANNEL COLOUR-MOD ON THE AURA SHEET, for the case where two statuses correctly SHARE one
	// sheet and must still be told apart (user, 2026-09-08: Absolute Magic Protection "should be using
	// the same aura effect as Magic Protection except a bit tinted blue-ish"). Absent = the sheet's own
	// colour, which is every status but that one.
	//
	// IT IS A COLOUR-MOD, NOT A SECOND SHEET, and that is the point of doing it here: the two wards ARE
	// the same ward at two strengths, so they should read as the same ring - and re-baking a tinted copy
	// would double the art for a hue. `effect_player::draw_frame` already takes a tint_override for
	// exactly this (a spell layer tinting a shared effect), so nothing new is drawn or loaded.
	//
	// NOT THE SAME FIELD AS `overlay`. `overlay` treats the ENTITY'S OWN PIXELS; this tints the RING at
	// its feet. A status may want one, the other, or both, and collapsing them would make an aura hue
	// impossible to author without also painting the body.
	bool has_aura_tint = false;
	color aura_tint{255, 255, 255, 255};
	// DOES THE ENTITY STILL CAST ITS PROJECTED SHADOW while this status holds? 1999 skips the shadow
	// outright for an invisible body (`m_cDetailLevel != 0 && !bInv`, Game.cpp:8615), and it matters more
	// than it sounds: a half-dissolved body with a crisp black shadow under it reads as a rendering fault,
	// and the shadow is the one part of an invisible character that would not have faded at all.
	//
	// Authored rather than implied by the model, so a future record can drop its shadow without becoming
	// `translucent`, and so `translucent` can keep one if a treatment ever wants that.
	bool casts_shadow = true;
	// THE LIGHT THIS TREATMENT THROWS - see status_light. Disabled on every record but berserk's, and the
	// loader refuses one on a record with no body treatment, because it would have no fade to ride.
	status_light light;
	// STATIC ELECTRICITY OVER THE BODY - see static_electricity.h. NOT a body treatment and NOT an aura: it
	// does not compete on priority (so it shows whatever else is winning the body), it takes no draw_item, and
	// it draws after the light layer so it reads by day and by night without a light of its own.
	bool has_static = false;
	static_spec static_charge;

	// DOES THIS RECORD TOUCH THE ENTITY'S OWN PIXELS AT ALL? Any one of the five counts on its own: a
	// colour to lay over it, an offset to shift it by, a translucency to draw it at, a shimmer to move
	// that translucency, or a shadow to take away. It is one predicate rather than five tests spelled out
	// at each of the sites that need it, because they are all the same claim - "this status changes how
	// the body reads" - and a site that checked only the colour would drop every `replace` and every
	// `translucent` record in the file.
	[[nodiscard]] bool treats_body() const
	{
		return overlay.a != 0 || body_alpha < opaque_body_alpha || shimmer_alpha != 0 || offset_r != 0 ||
		       offset_g != 0 || offset_b != 0 || !casts_shadow;
	}

	// WHICH LAYER THIS RECORD RESOLVES ON - see status_body_layer. The model alone decides it.
	[[nodiscard]] status_body_layer layer() const
	{
		return model == status_tint_model::translucent ? status_body_layer::veil : status_body_layer::treatment;
	}

	// THE `replace` OFFSETS AT A GIVEN STRENGTH - the authored triple scaled by `overlay.a` (the record's
	// own strength knob) and by `level` (the fade). Kept here rather than at the draw so the three
	// channels cannot drift apart, and so the one place that decides what "half strength" means is next
	// to the numbers it means it about.
	void scaled_offsets(float level, int& out_r, int& out_g, int& out_b) const
	{
		const float scale = level * static_cast<float>(overlay.a) / 255.0f;
		out_r = static_cast<int>(std::lround(static_cast<float>(offset_r) * scale));
		out_g = static_cast<int>(std::lround(static_cast<float>(offset_g) * scale));
		out_b = static_cast<int>(std::lround(static_cast<float>(offset_b) * scale));
	}
};

// The parsed `data/statuses.json` (inside `effects.hba`): internal_name -> the authored presentation.
class status_overlays
{
public:
	// Reads the manifest out of the mounted archives. A missing or malformed file is NOT fatal - every
	// status simply draws no overlay, exactly as before this existed - but it is logged, because a
	// catalogue that silently empties is a feature that looks unbuilt.
	bool load(asset_archives& archives);

	// The record authored for `internal_name`, or nullptr when that status has none (the common case).
	// Takes a string_view and looks up transparently, so the per-frame draw path allocates nothing.
	[[nodiscard]] const status_overlay* find(std::string_view internal_name) const;

	// EVERY KEY IN THE FILE, for the boot-time audit that checks each one against the status cache. The
	// views borrow the map's own strings and are valid for as long as this object is, which is the whole
	// run; the audit reads them once and drops them.
	//
	// It exists because a record whose key matches no status is SILENTLY INERT - `find` simply never
	// reaches it, and a status with no authored treatment looks exactly like a status whose record was
	// never read. That failure has cost this project a shipped bug once already (statuses.json authored
	// invisibility's translucency under `invisibility` while world.db calls the status `invisible`, so
	// the model was correct and nothing ever looked it up), and it is the reverse of the lookup, so the
	// draw path can never catch it. Only an enumeration can.
	[[nodiscard]] std::vector<std::string_view> authored_keys() const;

	[[nodiscard]] std::size_t size() const
	{
		return m_overlays.size();
	}

private:
	// std::map with a transparent comparator, not unordered_map: the catalogue is a handful of entries,
	// and this is what lets a std::string_view key reach it without building a std::string per lookup.
	std::map<std::string, status_overlay, std::less<>> m_overlays;
};

} // namespace hb::client
