#include "content_box.h"

#include "angles.h" // two_pi - fill_pie_sweep's hand angle
#include "ui_slots.h"
#include "font.h"
#include "rich_text.h" // the hover hint is rich text, laid out once per hint
#include "screen.h" // screen_context - the costed button reads its dialog label face
#include "nine_slice_batch.h" // the kit button, built whole and drawn in one call
#include "font_cache.h" // the glyph-atlas size cache: a shrunk header title takes its atlas from here
#include "sound_manager.h" // the kit button's click
#include "sprite.h"
#include "tooltip_style.h" // the hint tooltip shares the item tooltip's chrome
#include "ui_colors.h"
#include "ui_gold_price.h" // the price a costed kit button carries
#include "ui_icons.h"

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING (kit_button records itself)

#include "shared/game/sprite_sheet.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace hb::client
{
	namespace
	{
		// free functions only (no class owns content-box drawing), so its file-local helpers share one namespace

		// the content_box sheet's frames by role (ui_slots.h owns the order)
		constexpr std::size_t frame_bar_left =
			ui_widgets::content_header_frame(ui_widgets::header_type::bar, ui_widgets::three_slice::left);
		constexpr std::size_t frame_bar_mid =
			ui_widgets::content_header_frame(ui_widgets::header_type::bar, ui_widgets::three_slice::mid);
		constexpr std::size_t frame_bar_right =
			ui_widgets::content_header_frame(ui_widgets::header_type::bar, ui_widgets::three_slice::right);
		constexpr std::size_t frame_ornate_left =
			ui_widgets::content_header_frame(ui_widgets::header_type::ornate, ui_widgets::three_slice::left);
		constexpr std::size_t frame_ornate_mid =
			ui_widgets::content_header_frame(ui_widgets::header_type::ornate, ui_widgets::three_slice::mid);
		constexpr std::size_t frame_ornate_right =
			ui_widgets::content_header_frame(ui_widgets::header_type::ornate, ui_widgets::three_slice::right);
		constexpr std::size_t frame_label_tl = ui_widgets::label_plate_frame(ui_widgets::nine_slice::tl);
		constexpr std::size_t frame_label_tr = ui_widgets::label_plate_frame(ui_widgets::nine_slice::tr);
		constexpr std::size_t frame_label_c = ui_widgets::label_plate_frame(ui_widgets::nine_slice::c);
		constexpr std::size_t frame_corner_tl = ui_widgets::content_corner_frame(ui_widgets::box_corner::tl);
		constexpr std::size_t frame_corner_tr = ui_widgets::content_corner_frame(ui_widgets::box_corner::tr);
		constexpr std::size_t frame_corner_bl = ui_widgets::content_corner_frame(ui_widgets::box_corner::bl);
		constexpr std::size_t frame_corner_br = ui_widgets::content_corner_frame(ui_widgets::box_corner::br);

		// draws a sliced strip stretched into `dest` (edges, label middle, base fill)
		void stretch(renderer& target, sprite& box, std::size_t frame, const rect& dest)
		{
			if (dest.width > 0 && dest.height > 0)
			{
				box.draw_scaled(target, frame, dest);
			}
		}

		// draws a sliced strip tiled into `dest`, so the header middle repeats at native scale instead of smearing
		void tile(renderer& target, sprite& box, std::size_t frame, const rect& dest)
		{
			if (dest.width > 0 && dest.height > 0)
			{
				box.draw_tiled(target, frame, dest);
			}
		}

		// The label plate riding header type 2's centre. It keeps its default share of the panel until
		// `min_width` asks for more, then stretches (9-slice, never a scaled bitmap).
		void label_geometry(sprite& box, const rect& area, int min_width, rect& label, int extra_h = 0)
		{
			constexpr float label_width_fraction = 0.465f; // label width as a fraction of the panel width (header 2; -25%)
			constexpr int label_lift = 11; // px the label plate sits above the header's vertical centre
			constexpr float label_drop_fraction = 0.25f; // then drop it back down this fraction of its own height

			const int header_h = box.get_frame(frame_bar_left).logical_height();
			const int header_y = area.y - header_h + header2_drop;
			const int left_w = box.get_frame(frame_label_tl).logical_width();
			const int right_w = box.get_frame(frame_label_tr).logical_width();
			const int label_h = label_plate_height;
			const int caps = left_w + right_w; // the two decorative ends: the narrowest plate that still has a shape
			const int default_w = static_cast<int>(static_cast<float>(area.width) * label_width_fraction);
			int label_w = std::max({default_w, min_width, caps});
			// a stretched plate stops short of the header's end caps, never below the default plate
			const int header_caps = box.get_frame(frame_bar_left).logical_width() +
			                        box.get_frame(frame_bar_right).logical_width();
			label_w = std::min(label_w, std::max({default_w, caps, area.width - header_caps}));
			const int label_x = area.x + (area.width - label_w) / 2;
			const int label_y = header_y + (header_h - label_h) / 2 - label_lift
			                    + static_cast<int>(static_cast<float>(label_h) * label_drop_fraction);
			label = rect{label_x, label_y, label_w, label_h + extra_h}; // a wrapped title grows the plate downward
		}

		// the close ornament at the top-right corner, and the round X seated in its recess
		void close_geometry(sprite& box, sprite& close, const rect& area, rect& ornament, rect& button)
		{
			// the thin gold rim's centre in the 68x83 ornament frame (circle fit to the rim pixels: r 22, centre 35.3, 32.4),
			// as a fraction of the frame so it tracks any rescaling of the art
			constexpr float close_ring_x_fraction = 35.3f / 68.0f;
			constexpr float close_ring_y_fraction = 32.4f / 83.0f;
			constexpr int close_offset_x = 7; // the ornament hangs this far past the panel's right edge
			constexpr int close_offset_y = -2; // and this far above its top edge

			const int ornament_w = box.get_frame(ui_widgets::content_close_ornament_frame).logical_width();
			const int ornament_h = box.get_frame(ui_widgets::content_close_ornament_frame).logical_height();
			const auto x_frame = close.get_frame(ui_widgets::close_frame(ui_widgets::widget_state::normal));
			const int button_w = x_frame.logical_width();
			const int button_h = x_frame.logical_height();
			ornament = rect{area.x + area.width - ornament_w + close_offset_x, area.y + close_offset_y, ornament_w,
			                ornament_h};
			// ring centre minus half the button, rounded to the nearest pixel (the best an integer placement reaches)
			const float button_x = static_cast<float>(ornament_w) * close_ring_x_fraction - static_cast<float>(button_w) / 2.0f;
			const float button_y = static_cast<float>(ornament_h) * close_ring_y_fraction - static_cast<float>(button_h) / 2.0f;
			button = rect{ornament.x + static_cast<int>(std::lround(button_x)),
			              ornament.y + static_cast<int>(std::lround(button_y)), button_w, button_h};
		}

		// the inset of a `radius`-px rounded corner `row` rows in from an edge: 0 on the straight, `radius` at the tip
		int rounded_corner_inset(int row, int radius)
		{
			const int up = radius - row; // vertical distance from the arc centre (1..radius)
			const double chord = std::sqrt(static_cast<double>(radius * radius - up * up));
			return radius - static_cast<int>(std::lround(chord));
		}

		// a 0..1 fraction as an 8-bit channel, rounded to nearest
		std::uint8_t channel_of(float fraction)
		{
			// an 8-bit channel's full value, and round-to-nearest when a fraction is converted to one
			constexpr float channel_full = 255.0f;
			constexpr float channel_rounding = 0.5f;

			return static_cast<std::uint8_t>(std::clamp(fraction, 0.0f, 1.0f) * channel_full + channel_rounding);
		}

		// --- anti-aliased rounded shapes, rasterised at the real output pixels (HB-0493) ---

		constexpr float shape_subpixels = 16.0f;   // key lengths are stored in 1/16 px, fine enough to be exact
		constexpr float shape_edge_half = 0.5f;    // a pixel is sampled at its centre; the AA ramp spans one pixel
		constexpr std::size_t rgba_channels = 4;
		constexpr float channel_max_f = 255.0f;
		constexpr std::size_t shape_hash_mix = 0x9e3779b9; // the golden-ratio constant boost::hash_combine uses
		constexpr int shape_hash_shift_left = 6;  // boost::hash_combine's two spreading shifts
		constexpr int shape_hash_shift_right = 2;
		constexpr float half = 0.5f;              // a width's centre, and a radius's cap of half the short side
		constexpr std::size_t shape_cache_limit = 128;     // bitmaps kept before the stale ones are swept
		constexpr std::uint64_t shape_recent_frames = 120; // a shape unused this long (~2 s) is stale
		constexpr double shape_costly_ms = 2.0;          // a bake slower than this reports its cost
		constexpr double pixels_per_megapixel = 1000000.0;
		constexpr float smoothstep_a = 3.0f; // smoothstep(t) = t * t * (3 - 2t)
		constexpr float smoothstep_b = 2.0f;

		// which outline a cached bitmap traces: a rounded box, or a callout (a rounded box and its pointer as one)
		enum class shape_kind : std::uint8_t
		{
			rounded_box,
			callout,
			glow, // a rounded box's inner glow: alpha 1 at the edge, easing to 0 over a reach (stroke_16)
		};

		// What one cached shape bitmap is: its kind, its pixel size, corner radius and ring width (0 = filled), the bottom
		// mouth left open, and the colours shaded top to bottom. Lengths are kept in 1/16 px so a key is exact.
		struct shape_key
		{
			int width = 0;
			int height = 0;
			int radius_16 = 0;
			int stroke_16 = 0;
			int mouth_x0 = 0;
			int mouth_x1 = 0;
			std::uint32_t top = 0;
			std::uint32_t bottom = 0;
			shape_kind kind = shape_kind::rounded_box;
			std::uint8_t corners = static_cast<std::uint8_t>(rounded_corners::all); // which corners are rounded
			// a callout's pointer: its centre and half width (1/16 px), its drop below the plate (px), its fillet
			int tail_center_16 = 0;
			int tail_half_16 = 0;
			int tail_height = 0;
			int fillet_16 = 0;

			[[nodiscard]] bool operator==(const shape_key&) const = default;
		};

		struct shape_key_hash
		{
			[[nodiscard]] std::size_t operator()(const shape_key& key) const
			{
				std::size_t seed = 0;
				for (const std::uint32_t part : {static_cast<std::uint32_t>(key.width), static_cast<std::uint32_t>(key.height),
				                                 static_cast<std::uint32_t>(key.radius_16),
				                                 static_cast<std::uint32_t>(key.stroke_16),
				                                 static_cast<std::uint32_t>(key.mouth_x0),
				                                 static_cast<std::uint32_t>(key.mouth_x1), key.top, key.bottom,
				                                 static_cast<std::uint32_t>(key.kind),
				                                 static_cast<std::uint32_t>(key.tail_center_16),
				                                 static_cast<std::uint32_t>(key.tail_half_16),
				                                 static_cast<std::uint32_t>(key.tail_height),
				                                 static_cast<std::uint32_t>(key.fillet_16),
				                                 static_cast<std::uint32_t>(key.corners)})
				{
					seed ^= std::hash<std::uint32_t>{}(part) + shape_hash_mix + (seed << shape_hash_shift_left) +
					        (seed >> shape_hash_shift_right);
				}
				return seed;
			}
		};

		struct shape_entry
		{
			std::unique_ptr<texture> pixels;
			std::uint64_t last_frame = 0;
		};

		// the live bitmaps; release_rounded_shapes() empties it before the renderer goes
		std::unordered_map<shape_key, shape_entry, shape_key_hash>& shape_cache()
		{
			static std::unordered_map<shape_key, shape_entry, shape_key_hash> cache;
			return cache;
		}

		[[nodiscard]] std::uint32_t packed(const color& ink)
		{
			return (static_cast<std::uint32_t>(ink.r) << 24) | (static_cast<std::uint32_t>(ink.g) << 16) |
			       (static_cast<std::uint32_t>(ink.b) << 8) | static_cast<std::uint32_t>(ink.a);
		}

		// signed distance from a pixel centre to a rounded box centred in a w x h frame (negative inside)
		[[nodiscard]] float rounded_box_distance(float x, float y, float half_w, float half_h, float radius,
		                                         std::uint8_t corners = static_cast<std::uint8_t>(rounded_corners::all))
		{
			// only the corners asked for are rounded; the quadrant the pixel sits in picks its corner
			const bool left = x < half_w;
			const rounded_corners mine = y < half_h ? (left ? rounded_corners::top_left : rounded_corners::top_right)
			                                         : (left ? rounded_corners::bottom_left : rounded_corners::bottom_right);
			radius = (corners & static_cast<std::uint8_t>(mine)) != 0 ? radius : 0.0f;
			const float qx = std::abs(x - half_w) - (half_w - radius);
			const float qy = std::abs(y - half_h) - (half_h - radius);
			const float outside = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f));
			return outside + std::min(std::max(qx, qy), 0.0f) - radius;
		}

		// the coverage of a pixel by an edge at signed distance d: a one-pixel ramp centred on the edge
		[[nodiscard]] float edge_coverage(float distance)
		{
			return std::clamp(shape_edge_half - distance, 0.0f, 1.0f);
		}

		// the RGBA bitmap of one shape: colour shaded top to bottom, alpha = coverage times the shade's alpha
		[[nodiscard]] std::vector<std::uint8_t> raster_shape(const shape_key& key, const color& top, const color& bottom)
		{
			const float radius = static_cast<float>(key.radius_16) / shape_subpixels;
			const float stroke = static_cast<float>(key.stroke_16) / shape_subpixels;
			const float half_w = static_cast<float>(key.width) * half;
			const float half_h = static_cast<float>(key.height) * half;
			const float inner_radius = std::max(0.0f, radius - stroke);
			std::vector<std::uint8_t> out(static_cast<std::size_t>(key.width) * key.height * rgba_channels, 0);
			for (int row = 0; row < key.height; ++row)
			{
				const float along = key.height > 1 ? static_cast<float>(row) / static_cast<float>(key.height - 1) : 0.0f;
				const color shade = ui_colors::mix_color(top, bottom, along);
				const float py = static_cast<float>(row) + shape_edge_half;
				for (int col = 0; col < key.width; ++col)
				{
					const float px = static_cast<float>(col) + shape_edge_half;
					float cover = edge_coverage(rounded_box_distance(px, py, half_w, half_h, radius, key.corners));
					if (stroke > 0.0f)
					{
						const float inner = edge_coverage(
							rounded_box_distance(px - stroke, py - stroke, half_w - stroke, half_h - stroke, inner_radius,
							                     key.corners));
						cover = std::max(0.0f, cover - inner);
						const bool in_mouth = col > key.mouth_x0 && col < key.mouth_x1 &&
						                      static_cast<float>(row) >= static_cast<float>(key.height) - stroke - 1.0f;
						if (in_mouth)
						{
							cover = 0.0f;
						}
					}
					const std::size_t at = (static_cast<std::size_t>(row) * key.width + col) * rgba_channels;
					out[at] = shade.r;
					out[at + 1] = shade.g;
					out[at + 2] = shade.b;
					out[at + 3] = channel_of(cover * static_cast<float>(shade.a) / channel_max_f);
				}
			}
			return out;
		}

		// The inner glow of a rounded box: white, alpha 1 at the edge easing (smoothstep) to 0 `reach` px inside it. The
		// colour and strength come from the draw tint, so one bake serves every colour and pulse level.
		[[nodiscard]] std::vector<std::uint8_t> raster_glow(const shape_key& key)
		{
			const float radius = static_cast<float>(key.radius_16) / shape_subpixels;
			const float reach = std::max(static_cast<float>(key.stroke_16) / shape_subpixels, shape_edge_half);
			const float half_w = static_cast<float>(key.width) * half;
			const float half_h = static_cast<float>(key.height) * half;
			std::vector<std::uint8_t> out(static_cast<std::size_t>(key.width) * key.height * rgba_channels, 0);
			for (int row = 0; row < key.height; ++row)
			{
				const float py = static_cast<float>(row) + shape_edge_half;
				for (int col = 0; col < key.width; ++col)
				{
					const float px = static_cast<float>(col) + shape_edge_half;
					const float distance = rounded_box_distance(px, py, half_w, half_h, radius);
					const float falloff = 1.0f - std::clamp(-distance / reach, 0.0f, 1.0f); // 1 at the edge, 0 at the reach
					const float eased = falloff * falloff * (smoothstep_a - smoothstep_b * falloff);
					const std::size_t at = (static_cast<std::size_t>(row) * key.width + col) * rgba_channels;
					out[at] = static_cast<std::uint8_t>(channel_max_f);
					out[at + 1] = out[at];
					out[at + 2] = out[at];
					out[at + 3] = channel_of(eased * edge_coverage(distance));
				}
			}
			return out;
		}

		// One pixel's colour and alpha from a fill coverage and an outline coverage laid over it.
		void put_two_tone(std::vector<std::uint8_t>& out, std::size_t at, const color& fill, float fill_cover,
		                  const color& line, float line_cover)
		{
			const float fill_alpha = fill_cover * static_cast<float>(fill.a) / channel_max_f;
			const float line_alpha = line_cover * static_cast<float>(line.a) / channel_max_f;
			const float alpha = line_alpha + fill_alpha * (1.0f - line_alpha);
			const auto mixed = [&](std::uint8_t f, std::uint8_t l)
			{
				if (alpha <= 0.0f)
				{
					return f;
				}
				const float value = (static_cast<float>(l) * line_alpha +
				                     static_cast<float>(f) * fill_alpha * (1.0f - line_alpha)) / alpha;
				return channel_of(value / channel_max_f);
			};
			out[at] = mixed(fill.r, line.r);
			out[at + 1] = mixed(fill.g, line.g);
			out[at + 2] = mixed(fill.b, line.b);
			out[at + 3] = channel_of(alpha);
		}

		// a smooth minimum: the union of two distance fields, with a concave fillet `blend` px wide where they meet
		[[nodiscard]] float smooth_union(float a, float b, float blend)
		{
			if (blend <= 0.0f)
			{
				return std::min(a, b);
			}
			const float h = std::clamp(half + half * (b - a) / blend, 0.0f, 1.0f);
			return b + (a - b) * h - blend * h * (1.0f - h);
		}

		// A callout: the rounded plate and its downward pointer as ONE outline - a single distance field, so the
		// plate's bottom border flows into the pointer's sides through a fillet, with one fill and no seam.
		[[nodiscard]] std::vector<std::uint8_t> raster_callout(const shape_key& key, const color& fill, const color& line)
		{
			const float stroke = static_cast<float>(key.stroke_16) / shape_subpixels;
			const float radius = static_cast<float>(key.radius_16) / shape_subpixels;
			const float centre = static_cast<float>(key.tail_center_16) / shape_subpixels;
			const float spread = static_cast<float>(key.tail_half_16) / shape_subpixels;
			const float blend = static_cast<float>(key.fillet_16) / shape_subpixels;
			const float plate_h = static_cast<float>(key.height - key.tail_height);
			const float drop = static_cast<float>(key.tail_height);
			const float half_w = static_cast<float>(key.width) * half;
			// each pointer side's outward unit normal: the left faces left-down, the right right-down
			const float length = std::hypot(drop, spread);
			const float normal_x = drop / length;
			const float normal_y = spread / length;
			// the pointer's wedge is cut off inside the plate, above its rounded corners, so it never bulges out
			const float cut_y = plate_h - radius;
			std::vector<std::uint8_t> out(static_cast<std::size_t>(key.width) * key.height * rgba_channels, 0);
			for (int row = 0; row < key.height; ++row)
			{
				const float py = static_cast<float>(row) + shape_edge_half;
				for (int col = 0; col < key.width; ++col)
				{
					const float px = static_cast<float>(col) + shape_edge_half;
					const float plate = rounded_box_distance(px, py, half_w, plate_h * half, radius);
					const float left = -normal_x * (px - (centre - spread)) + normal_y * (py - plate_h);
					const float right = normal_x * (px - (centre + spread)) + normal_y * (py - plate_h);
					const float pointer = std::max({left, right, cut_y - py});
					const float distance = smooth_union(plate, pointer, blend);
					const float outer = edge_coverage(distance);
					const float inner = edge_coverage(distance + stroke);
					const std::size_t at = (static_cast<std::size_t>(row) * key.width + col) * rgba_channels;
					put_two_tone(out, at, fill, inner, line, std::max(0.0f, outer - inner));
				}
			}
			return out;
		}

		// whether a bottom-edge opening fits on the straight run between the corner arcs (never cutting into one)
		[[nodiscard]] bool mouth_has_room(const rect& area, int corner, int mouth_x0, int mouth_x1)
		{
			constexpr int min_mouth = 2; // the posts stay, so a narrower span opens nothing
			const int edge_x0 = area.x + corner;
			const int edge_x1 = area.x + area.width - corner - 1;
			return mouth_x1 - mouth_x0 >= min_mouth && mouth_x0 >= edge_x0 && mouth_x1 <= edge_x1;
		}

		// The cached bitmap for `key`, baked into the bounded cache on first use; nullptr if the texture failed.
		const texture* shape_texture(renderer& target, const shape_key& key, const color& top, const color& bottom)
		{
			auto& cache = shape_cache();
			const std::uint64_t now = target.frame_serial();
			auto hit = cache.find(key);
			if (hit == cache.end())
			{
				if (cache.size() >= shape_cache_limit)
				{
					// a shape not drawn lately goes; tooltips and bars redraw the few they use every frame
					std::erase_if(cache, [now](const auto& each)
					              { return now > each.second.last_frame + shape_recent_frames; });
				}
				// still full of recent shapes: the least recently drawn goes, so the cache never passes its cap
				while (cache.size() >= shape_cache_limit)
				{
					cache.erase(std::min_element(cache.begin(), cache.end(), [](const auto& a, const auto& b)
					                             { return a.second.last_frame < b.second.last_frame; }));
				}
				const auto started = std::chrono::steady_clock::now();
				// a tail's two colours are its fill and its edge; a box's are the top and bottom of its shade
				std::vector<std::uint8_t> rgba;
				switch (key.kind)
				{
				case shape_kind::callout:
					rgba = raster_callout(key, top, bottom);
					break;
				case shape_kind::glow:
					rgba = raster_glow(key);
					break;
				case shape_kind::rounded_box:
					rgba = raster_shape(key, top, bottom);
					break;
				}
				const double elapsed_ms =
					std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
				if (elapsed_ms >= shape_costly_ms)
				{
					// a derived bake reports its cost, but only past the threshold (ui-kit.md sect. 14)
					log::info("rounded shape bake: {}x{} px ({:.3f} Mpx), {:.2f} ms, {} bytes", key.width, key.height,
					          static_cast<double>(key.width) * key.height / pixels_per_megapixel, elapsed_ms,
					          rgba.size());
				}
				shape_entry entry;
				entry.pixels = target.create_texture(rgba.data(), key.width, key.height);
				hit = cache.insert_or_assign(key, std::move(entry)).first;
			}
			hit->second.last_frame = now;
			return hit->second.pixels.get();
		}

		// A flat rounded box is the same along its straight runs, so its bitmap needs only the corners: the side
		// length of the square stand-in whose middle row and column are straight run (a radius plus two pixels of
		// straight on each side of the middle, so a filtered stretch of the middle never samples a corner)
		[[nodiscard]] int nine_slice_corner(const shape_key& key)
		{
			constexpr int straight_margin = 2;
			const int radius_px = static_cast<int>(std::ceil(static_cast<float>(key.radius_16) / shape_subpixels));
			const int stroke_px = static_cast<int>(std::ceil(static_cast<float>(key.stroke_16) / shape_subpixels));
			return std::max(radius_px, stroke_px) + straight_margin;
		}

		// HB-0510: whether a shape may be drawn from its size-independent nine-slice stand-in - a flat (unshaded)
		// rounded box with no mouth, at least as big as the stand-in. A new tooltip size then bakes nothing.
		[[nodiscard]] bool nine_slice_eligible(const shape_key& key)
		{
			const int corner = nine_slice_corner(key);
			return key.kind != shape_kind::callout && key.top == key.bottom && key.mouth_x1 <= key.mouth_x0 &&
			       key.width > 2 * corner && key.height > 2 * corner;
		}

		// Draws a shape at `pixels`. A flat box draws as nine slices of one small bitmap: its corners 1:1 and its middle
		// row / column stretched (every pixel there is identical along the stretch), so it matches the full bake pixel
		// for pixel. Anything else draws its own full-size bitmap.
		bool blit_shape(renderer& target, const rect& pixels, const shape_key& key, const color& top, const color& bottom,
		                const color& tint = untinted_color)
		{
			if (!nine_slice_eligible(key))
			{
				if (const texture* whole = shape_texture(target, key, top, bottom); whole != nullptr)
				{
					target.draw_at_pixels(*whole, rect{0, 0, key.width, key.height}, pixels, tint,
					                      pixel_blend::alpha, 0.0);
				}
				return true;
			}
			const int corner = nine_slice_corner(key);
			shape_key stand_in = key;
			stand_in.width = 2 * corner + 1;
			stand_in.height = 2 * corner + 1;
			const texture* slices = shape_texture(target, stand_in, top, bottom);
			if (slices == nullptr)
			{
				return true;
			}
			// source spans (corner, middle 1 px, corner) and the target spans they cover, per axis
			const std::array<int, 3> source_x{0, corner, corner + 1};
			const std::array<int, 3> source_w{corner, 1, corner};
			const std::array<int, 3> target_x{0, corner, key.width - corner};
			const std::array<int, 3> target_w{corner, key.width - 2 * corner, corner};
			const std::array<int, 3> source_y{0, corner, corner + 1};
			const std::array<int, 3> source_h{corner, 1, corner};
			const std::array<int, 3> target_y{0, corner, key.height - corner};
			const std::array<int, 3> target_h{corner, key.height - 2 * corner, corner};
			for (std::size_t row = 0; row < source_y.size(); ++row)
			{
				for (std::size_t col = 0; col < source_x.size(); ++col)
				{
					target.draw_at_pixels(*slices, rect{source_x[col], source_y[row], source_w[col], source_h[row]},
					                      rect{pixels.x + target_x[col], pixels.y + target_y[row], target_w[col],
					                           target_h[row]},
					                      tint, pixel_blend::alpha, 0.0);
				}
			}
			return true;
		}

		// Draws one shape at the output pixels `area` covers; false when the pixel path is unavailable (the caller
		// then draws the stepped fallback). `stroke` is in logical px, scaled like the radius.
		bool draw_shape(renderer& target, const rect& area, int radius, float stroke, int mouth_x0, int mouth_x1,
		                const color& top, const color& bottom, rounded_corners corners = rounded_corners::all)
		{
			if (area.width <= 0 || area.height <= 0)
			{
				return true;
			}
			rect pixels{};
			if (!target.ui_rect_to_pixels(static_cast<float>(area.x), static_cast<float>(area.y),
			                              static_cast<float>(area.width), static_cast<float>(area.height), pixels) ||
			    pixels.width <= 0 || pixels.height <= 0)
			{
				return false;
			}
			const float per_logical = static_cast<float>(pixels.width) / static_cast<float>(area.width);
			const float max_radius = static_cast<float>(std::min(pixels.width, pixels.height)) * half;
			const float radius_px = std::clamp(static_cast<float>(radius) * per_logical, 0.0f, max_radius);
			shape_key key;
			key.width = pixels.width;
			key.height = pixels.height;
			key.radius_16 = static_cast<int>(std::lround(radius_px * shape_subpixels));
			key.stroke_16 = static_cast<int>(std::lround(stroke * per_logical * shape_subpixels));
			if (mouth_x1 > mouth_x0)
			{
				key.mouth_x0 = static_cast<int>(std::lround(static_cast<float>(mouth_x0 - area.x) * per_logical));
				key.mouth_x1 = static_cast<int>(std::lround(static_cast<float>(mouth_x1 - area.x) * per_logical));
			}
			key.top = packed(top);
			key.bottom = packed(bottom);
			key.corners = static_cast<std::uint8_t>(corners);
			return blit_shape(target, pixels, key, top, bottom);
		}

		// the button built to `area` in one batched draw; the per-piece nine-slice only when the batch is unavailable
		void draw_kit_button_frame(renderer& target, sprite& buttons, const rect& area, ui_widgets::widget_state state)
		{
			if (!draw_nine_slice_batched(target, buttons, ui_widgets::button_nine(state), area,
			                             ui_widgets::bake_density))
			{
				draw_nine_slice(target, buttons, ui_widgets::button_nine(state), area);
			}
		}

		// a kit button's label centred on its frame, in `ink`
		void draw_kit_button_label(renderer& target, font& label_font, const rect& area, std::string_view label,
		                           const color& ink, bool centred = true)
		{
			const int tx = centred ? area.x + (area.width - label_font.measure_text(label)) / 2
			                       : area.x + button_label_air; // a costed button keeps its label at the left
			const int ty = area.y + (area.height - label_font.get_line_height()) / 2;
			label_font.draw_text_shadowed(target, label, tx, ty, ink, ui_colors::button_label_shadow);
		}

	} // namespace

	void draw_content_box(renderer& target, sprite& box, const rect& area, const content_box_style& style)
	{
		constexpr int fill_overlap = 2; // px the fill extends under the border (no seam at the join)
		constexpr int bottom_ornament_lift = 3; // px the bottom ornament rises from sitting flush below

		if (area.width <= 0 || area.height <= 0)
		{
			return;
		}

		// pick the chosen border's eight slice frames
		const ui_widgets::border_weight weight =
			style.thick_frame ? ui_widgets::border_weight::thick : ui_widgets::border_weight::thin;
		const std::size_t f_tl = ui_widgets::content_border_frame(weight, ui_widgets::eight_slice::tl);
		const std::size_t f_t = ui_widgets::content_border_frame(weight, ui_widgets::eight_slice::t);
		const std::size_t f_tr = ui_widgets::content_border_frame(weight, ui_widgets::eight_slice::tr);
		const std::size_t f_l = ui_widgets::content_border_frame(weight, ui_widgets::eight_slice::l);
		const std::size_t f_r = ui_widgets::content_border_frame(weight, ui_widgets::eight_slice::r);
		const std::size_t f_bl = ui_widgets::content_border_frame(weight, ui_widgets::eight_slice::bl);
		const std::size_t f_b = ui_widgets::content_border_frame(weight, ui_widgets::eight_slice::b);
		const std::size_t f_br = ui_widgets::content_border_frame(weight, ui_widgets::eight_slice::br);

		// border thicknesses are simply the corner slice sizes
		const int left_w = box.get_frame(f_tl).logical_width();
		const int right_w = box.get_frame(f_tr).logical_width();
		const int top_h = box.get_frame(f_tl).logical_height();
		const int bottom_h = box.get_frame(f_bl).logical_height();

		const int ax = area.x;
		const int ay = area.y;
		const int axr = area.x + area.width;
		const int ayb = area.y + area.height;
		const int mid_w = area.width - left_w - right_w;
		const int mid_h = area.height - top_h - bottom_h;

		// the interior fill, extended under the border so no seam shows at the join
		const rect fill_rect{ax + left_w - fill_overlap, ay + top_h - fill_overlap, mid_w + 2 * fill_overlap,
		                     mid_h + 2 * fill_overlap};
		if (fill_rect.width > 0 && fill_rect.height > 0)
		{
			const std::uint8_t fill_alpha = channel_of(style.fill_opacity);
			// a white tint leaves the dark base art unchanged; a darker tint multiplies it down (fill_darken)
			const std::uint8_t fill_rgb = channel_of(1.0f - style.fill_darken);
			box.draw_tinted_scaled(target, ui_widgets::content_base_frame, fill_rect,
			                       color{fill_rgb, fill_rgb, fill_rgb, fill_alpha});
		}

		box.draw(target, f_tl, ax, ay);
		box.draw(target, f_tr, axr - right_w, ay);
		box.draw(target, f_bl, ax, ayb - bottom_h);
		box.draw(target, f_br, axr - right_w, ayb - bottom_h);
		stretch(target, box, f_t, rect{ax + left_w, ay, mid_w, top_h});
		stretch(target, box, f_b, rect{ax + left_w, ayb - bottom_h, mid_w, bottom_h});
		stretch(target, box, f_l, rect{ax, ay + top_h, left_w, mid_h});
		stretch(target, box, f_r, rect{axr - right_w, ay + top_h, right_w, mid_h});

		// corner ornaments, flush in each corner
		const int orn_tr_w = box.get_frame(frame_corner_tr).logical_width();
		const int orn_bl_h = box.get_frame(frame_corner_bl).logical_height();
		const int orn_br_w = box.get_frame(frame_corner_br).logical_width();
		const int orn_br_h = box.get_frame(frame_corner_br).logical_height();
		box.draw(target, frame_corner_tl, ax, ay);
		if (!style.close_button) // the close button replaces the top-right corner ornament
		{
			box.draw(target, frame_corner_tr, axr - orn_tr_w, ay);
		}
		box.draw(target, frame_corner_bl, ax, ayb - orn_bl_h);
		box.draw(target, frame_corner_br, axr - orn_br_w, ayb - orn_br_h);

		// bottom ornament: centered, mostly below the bottom edge, slightly overlapping up
		if (style.bottom_ornament)
		{
			const hb::shared::sprite_sheet::sprite_frame orn = box.get_frame(ui_widgets::content_bottom_frame);
			const int ox = ax + (area.width - orn.logical_width()) / 2;
			const int oy = ayb - bottom_ornament_lift;
			box.draw(target, ui_widgets::content_bottom_frame, ox, oy);
		}

		// header: a 3-slice banner spanning the panel width, straddling the top edge
		if (style.header == content_box_header_ornate || style.header == content_box_header_bar)
		{
			const bool bar = style.header == content_box_header_bar;
			const std::size_t h_l = bar ? frame_bar_left : frame_ornate_left;
			const std::size_t h_m = bar ? frame_bar_mid : frame_ornate_mid;
			const std::size_t h_r = bar ? frame_bar_right : frame_ornate_right;
			const int hl_w = box.get_frame(h_l).logical_width();
			const int hr_w = box.get_frame(h_r).logical_width();
			const int hh = box.get_frame(h_l).logical_height();
			const int hmid_w = area.width - hl_w - hr_w;
			if (hmid_w >= 0) // panel wide enough for this header's fixed ends
			{
				const int hy = ay - hh + (bar ? header2_drop : header1_drop);
				// the middle first, under each cap by the underlap, then the opaque caps over it (as draw_three_slice_h)
				if (hmid_w > 0)
				{
					tile(target, box, h_m, rect{ax + hl_w - slice_underlap, hy, hmid_w + slice_underlap_both, hh});
				}
				box.draw(target, h_l, ax, hy);
				box.draw(target, h_r, axr - hr_w, hy);

				// the label plate over header type 2's centre, the HD 9-slice (lbl_*) that keeps its bottom edge
				// seated at any UI scale
				if (bar && style.show_label)
				{
					rect label;
					label_geometry(box, area, style.label_min_width, label, style.label_extra_height);
					draw_content_box_label(target, box, label);
				}
			}
		}

	}

	int content_box_header_rise(sprite& box, int header)
	{
		if (header == content_box_header_ornate)
		{
			return box.get_frame(frame_ornate_left).logical_height() - header1_drop;
		}
		if (header == content_box_header_bar)
		{
			// the label plate rides above the bar's top edge, so it sets the top of what is drawn
			rect label;
			label_geometry(box, rect{}, 0, label);
			const int bar_rise = box.get_frame(frame_bar_left).logical_height() - header2_drop;
			return std::max(bar_rise, -label.y);
		}
		return 0;
	}

	void draw_content_box_close_button(renderer& target, sprite& box, sprite& close, const rect& area,
	                                   const content_box_style& style)
	{
		rect ornament;
		rect button;
		close_geometry(box, close, area, ornament, button);
		box.draw(target, ui_widgets::content_close_ornament_frame, ornament.x, ornament.y);
		ui_widgets::widget_state state = ui_widgets::widget_state::normal;
		if (style.close_disabled)
		{
			state = ui_widgets::widget_state::disabled;
		}
		else if (style.close_state == content_box_close_pressed)
		{
			state = ui_widgets::widget_state::pressed;
		}
		else if (style.close_state == content_box_close_hover)
		{
			state = ui_widgets::widget_state::hover;
		}
		close.draw(target, ui_widgets::close_frame(state), button.x, button.y);
	}

	rect content_box_close_rect(sprite& box, sprite& close, const rect& area)
	{
		rect ornament;
		rect button;
		close_geometry(box, close, area, ornament, button);
		return button;
	}

	rect content_box_label_rect(sprite& box, const rect& area, int label_min_width, int label_extra_height)
	{
		rect label;
		label_geometry(box, area, label_min_width, label, label_extra_height);
		return label;
	}

	int content_box_title_panel_width(sprite& box, font& title_font, std::string_view title)
	{
		if (title.empty())
		{
			return 0;
		}
		// the one-line plate: the widest a panel can be asked to carry
		const int caps = box.get_frame(frame_label_tl).logical_width() + box.get_frame(frame_label_tr).logical_width();
		const int plate = title_font.measure_text(title) + caps + 2 * label_text_margin;
		// the inverse of label_geometry's clamp: the plate plus the header's two end caps
		return plate + box.get_frame(frame_bar_left).logical_width() +
		       box.get_frame(frame_bar_right).logical_width();
	}

	void draw_content_box_label(renderer& target, sprite& box, const rect& plate)
	{
		// the parchment backs the plate inset from its edge, so the border's anti-aliased rim blends with the scene
		constexpr int label_fill_inset = 1;

		if (plate.width <= 0 || plate.height <= 0)
		{
			return;
		}
		// the parchment centre behind the border's opaque body, inset clear of its anti-aliased rim
		const rect fill{plate.x + label_fill_inset, plate.y + label_fill_inset,
		                plate.width - 2 * label_fill_inset, plate.height - 2 * label_fill_inset};
		if (fill.width > 0 && fill.height > 0)
		{
			box.draw_scaled(target, frame_label_c, fill);
		}
		// the border only: the fill above already paints the centre (one opaque texel), so tiling it again over the
		// fill drew the same pixels a second time, one draw per tile (HB-0685)
		using ui_widgets::label_plate_frame;
		using ui_widgets::nine_slice;
		const eight_slice_frames border{label_plate_frame(nine_slice::tl), label_plate_frame(nine_slice::t),
		                                label_plate_frame(nine_slice::tr), label_plate_frame(nine_slice::l),
		                                label_plate_frame(nine_slice::r),  label_plate_frame(nine_slice::bl),
		                                label_plate_frame(nine_slice::b),  label_plate_frame(nine_slice::br)};
		draw_eight_slice(target, box, border, plate);
	}

	int content_box_label_height()
	{
		return label_plate_height;
	}

	title_fit fit_title_lines(font& title_font, std::string_view title, int max_width, int max_height)
	{
		title_fit fit;
		fit.line_height = title_font.get_line_height();
		fit.widest = title_font.measure_text(title);
		fit.lines[0] = title;
		if (fit.widest <= max_width)
		{
			return fit; // step 1: fits on one line at the native size
		}
		// step 2: two lines at the native size, split at the space that makes the widest line narrowest
		int best_widest = fit.widest;
		std::size_t best_split = std::string_view::npos;
		for (std::size_t at = title.find(' '); at != std::string_view::npos; at = title.find(' ', at + 1))
		{
			const int left = title_font.measure_text(title.substr(0, at));
			const int right = title_font.measure_text(title.substr(at + 1));
			if (std::max(left, right) < best_widest)
			{
				best_widest = std::max(left, right);
				best_split = at;
			}
		}
		float scale = 1.0f;
		if (best_split != std::string_view::npos)
		{
			fit.lines = {title.substr(0, best_split), title.substr(best_split + 1)};
			fit.line_count = max_title_lines;
			fit.widest = best_widest;
			if (max_height > 0 && fit.line_height > 0)
			{
				const float two_lines = static_cast<float>(max_title_lines * fit.line_height);
				scale = std::min(scale, static_cast<float>(max_height) / two_lines);
			}
		}
		// step 3: still too wide (or too tall) as wrapped - shrink the wrapped lines, never collapse them to one
		if (fit.widest > max_width)
		{
			scale = std::min(scale, static_cast<float>(max_width) / static_cast<float>(fit.widest));
		}
		fit.scale = scale;
		return fit;
	}

	title_plate content_box_title_plate(sprite& box, font& title_font, std::string_view title, int panel_width)
	{
		title_plate plate;
		if (title.empty())
		{
			return plate;
		}
		const int caps = box.get_frame(frame_label_tl).logical_width() + box.get_frame(frame_label_tr).logical_width();
		// the widest plate label_geometry allows on this panel, less its caps and margins, is the text room
		rect widest_plate;
		label_geometry(box, rect{0, 0, panel_width, 0}, panel_width, widest_plate);
		const int inner_max = std::max(1, widest_plate.width - caps - 2 * label_text_margin);
		plate.fit = fit_title_lines(title_font, title, inner_max);
		const int text_w = static_cast<int>(std::ceil(static_cast<float>(plate.fit.widest) * plate.fit.scale));
		plate.plate_w = text_w + caps + 2 * label_text_margin;
		if (plate.fit.line_count > 1)
		{
			// keep the one-line plate's vertical padding around the whole block
			const int pad = std::max(0, label_plate_height - plate.fit.line_height);
			const int scaled_line =
				static_cast<int>(std::lround(static_cast<float>(plate.fit.line_height) * plate.fit.scale));
			plate.extra_h = std::max(0, plate.fit.line_count * scaled_line + pad - label_plate_height);
		}
		return plate;
	}

	void draw_content_box_title(renderer& target, sprite& box, const rect& area, font& title_font,
	                            const title_plate& plate)
	{
		const rect label = content_box_label_rect(box, area, plate.plate_w, plate.extra_h);
		const title_fit& fit = plate.fit;
		const float scaled_line = static_cast<float>(fit.line_height) * fit.scale;
		const float block_h = scaled_line * static_cast<float>(fit.line_count);
		const float top = static_cast<float>(label.y) + (static_cast<float>(label.height) - block_h) / 2.0f;
		for (int row = 0; row < fit.line_count; ++row)
		{
			const std::string_view line = fit.lines[static_cast<std::size_t>(row)];
			const float line_w = static_cast<float>(title_font.measure_text(line)) * fit.scale;
			const float x = static_cast<float>(label.x) + (static_cast<float>(label.width) - line_w) / 2.0f;
			const float y = top + scaled_line * static_cast<float>(row);
			if (fit.scale >= 1.0f)
			{
				title_font.draw_text(target, line, static_cast<int>(x), static_cast<int>(y), ui_colors::title_on_label);
			}
			else
			{
				title_font.draw_text_scaled(target, line, x, y, fit.scale, ui_colors::title_on_label);
			}
		}
	}

	void draw_content_box_header1_title(renderer& target, sprite& box, const rect& area, font_cache& fonts,
	                                    float title_height, std::string_view title)
	{
		// the ornate header's writable parchment band, as fractions of its baked frame (source 188x131: rows
		// ~24..82, starting ~174/188 across each scrollwork cap); the type-1 title centres in this band
		constexpr float header1_parchment_top_frac = 24.0f / 131.0f;
		constexpr float header1_parchment_bottom_frac = 82.0f / 131.0f;
		constexpr float header1_cap_parchment_frac = 174.0f / 188.0f;
		constexpr int header1_text_margin = 6; // breathing room inside the parchment band
		constexpr float unshrunk_scale = 0.999f; // a header title at or above this draws unscaled

		// centred in the parchment band, not the whole frame (the rest is scrollwork), shrunk to its width
		const hb::shared::sprite_sheet::sprite_frame cap = box.get_frame(frame_ornate_left);
		const int header_h = cap.logical_height();
		const int header_y = area.y - header_h + header1_drop;
		const int band_cy = header_y + static_cast<int>(static_cast<float>(header_h) *
		                                                (header1_parchment_top_frac + header1_parchment_bottom_frac) /
		                                                2.0f);
		const int cap_inset = static_cast<int>(static_cast<float>(cap.logical_width()) * header1_cap_parchment_frac);
		const int avail = std::max(1, area.width - 2 * cap_inset - header1_text_margin);

		// the renderer's active scope, so a window opted out of the UI scale resolves to 1.0
		const float scope_scale = target.active_ui_scale();
		const int band_h = static_cast<int>(static_cast<float>(header_h) *
		                                    (header1_parchment_bottom_frac - header1_parchment_top_frac));
		title_fit fit;
		std::array<float, 2> native_w{};
		{
			// measured through the cache and immediately let go - the reference is never stored (font_cache.h)
			font& measure_font = fonts.at(font_face::title, title_height, scope_scale);
			fit = fit_title_lines(measure_font, title, avail, band_h);
			for (int row = 0; row < fit.line_count; ++row)
			{
				native_w[static_cast<std::size_t>(row)] =
					static_cast<float>(measure_font.measure_text(fit.lines[static_cast<std::size_t>(row)]));
			}
		}
		const float scale = fit.scale;
		const float line_h = static_cast<float>(fit.line_height) * scale;
		const float top = static_cast<float>(band_cy) - line_h * static_cast<float>(fit.line_count) / 2.0f;
		// a shrunk title draws from an atlas baked at its own density, not the measure atlas
		font& draw_font = fonts.at(font_face::title, title_height, scope_scale * scale);
		for (int row = 0; row < fit.line_count; ++row)
		{
			const std::string_view line = fit.lines[static_cast<std::size_t>(row)];
			const float draw_w = native_w[static_cast<std::size_t>(row)] * scale;
			const float tx = static_cast<float>(area.x) + (static_cast<float>(area.width) - draw_w) / 2.0f;
			const float ty = top + line_h * static_cast<float>(row);
			if (scale < unshrunk_scale)
			{
				draw_font.draw_text_scaled(target, line, tx, ty, scale, ui_colors::title_on_label);
			}
			else
			{
				draw_font.draw_text(target, line, static_cast<int>(tx), static_cast<int>(ty),
				                    ui_colors::title_on_label);
			}
		}
	}

	rect draw_standalone_title_plate(renderer& target, sprite& box, font& title_font, std::string_view title,
	                                 int center_x, int panel_top, int gap)
	{
		constexpr int standalone_plate_min_width = 180; // a standalone title plate's narrowest width
		constexpr int standalone_plate_padding = 70; // the width it adds around its title

		const int plate_h = content_box_label_height();
		const int plate_w =
			std::max(standalone_plate_min_width, title_font.measure_text(title) + standalone_plate_padding);
		const rect plate{center_x - plate_w / 2, panel_top - plate_h - gap, plate_w, plate_h};
		draw_content_box_label(target, box, plate);
		title_font.draw_text(target, title, plate.x + (plate.width - title_font.measure_text(title)) / 2,
		                     plate.y + (plate.height - title_font.get_line_height()) / 2,
		                     ui_colors::title_on_label);
		return plate;
	}

	void draw_kit_button(renderer& target, sprite& buttons, font& label_font, const rect& area,
	                     std::string_view label, bool hovered, bool pressed)
	{
		ui_widgets::widget_state state = ui_widgets::widget_state::normal;
		if (pressed)
		{
			state = ui_widgets::widget_state::pressed;
		}
		else if (hovered)
		{
			state = ui_widgets::widget_state::hover;
		}
		draw_kit_button_frame(target, buttons, area, state);
		draw_kit_button_label(target, label_font, area, label, ui_colors::button_label);
	}

	void draw_kit_button_disabled(renderer& target, sprite& buttons, font& label_font, const rect& area,
	                              std::string_view label)
	{
		draw_kit_button_frame(target, buttons, area, ui_widgets::widget_state::disabled);
		draw_kit_button_label(target, label_font, area, label, ui_colors::button_label_disabled);
	}

	void draw_kit_button(renderer& target, sprite& buttons, const kit_button_faces& faces, const rect& area,
	                     std::string_view label, bool hovered, bool pressed, kit_button_role role)
	{
		font& label_font = role == kit_button_role::primary ? faces.bold : faces.regular;
		draw_kit_button(target, buttons, label_font, area, label, hovered, pressed);
	}

	// ------------------------------------------------------------------ kit_button

	void kit_button::set_enabled(bool enabled)
	{
		m_enabled = enabled;
		if (!enabled)
		{
			m_press.disarm();
		}
	}

	ui_widgets::button_size kit_button::clamp_size(ui_widgets::button_size size)
	{
		return ui_widgets::button_size{std::max(size.width, ui_widgets::button_min_size.width),
		                               std::max(size.height, ui_widgets::button_min_size.height)};
	}

	rect kit_button::frame_size(ui_widgets::button_width width)
	{
		const ui_widgets::button_size size = ui_widgets::button_preset_size(width);
		return rect{0, 0, size.width, size.height};
	}

	rect kit_button::frame_size() const
	{
		return rect{0, 0, m_size.width, m_size.height};
	}

	void kit_button::place(int x, int y)
	{
		const rect size = frame_size();
		m_bounds = rect{x, y, size.width, size.height};
	}

	void kit_button::unplace()
	{
		m_bounds = rect{};
		m_press.clear();
	}

	void kit_button::place_centred_pair(kit_button& first, kit_button& second, const rect& area, int y,
	                                    int gap)
	{
		const int x = area.x + (area.width - pair_width(first, second, gap)) / 2;
		first.place(x, y);
		second.place(x + first.bounds().width + gap, y);
	}

	int kit_button::pair_width(const kit_button& first, const kit_button& second, int gap)
	{
		return first.frame_size().width + gap + second.frame_size().width;
	}

	void kit_button::place_centred_row(std::span<kit_button* const> row, const rect& area, int y,
	                                   int gap)
	{
		int x = area.x + (area.width - row_width(row, gap)) / 2;
		for (kit_button* button : row)
		{
			button->place(x, y);
			x += button->bounds().width + gap;
		}
	}

	int kit_button::row_width(std::span<kit_button* const> row, int gap)
	{
		int width = row.empty() ? 0 : gap * static_cast<int>(row.size() - 1);
		for (const kit_button* button : row)
		{
			width += button->frame_size().width;
		}
		return width;
	}

	void draw_footer_text(renderer& target, font& face, std::string_view text, const rect& footer, footer_edge edge,
	                      const color& ink, int text_width)
	{
		const int x = edge == footer_edge::left ? footer.x + footer_band_pad
		                                        : footer.x + footer.width - footer_band_pad - text_width;
		face.draw_text(target, text, x, footer.y + (footer.height - face.get_line_height()) / 2, ink);
	}

	ui_widgets::button_width fit_button_width(int label_width)
	{
		// smallest first; xl is the fallback for a label no preset holds
		static constexpr std::array<ui_widgets::button_width, 3> fitting_order{
			ui_widgets::button_width::m, ui_widgets::button_width::l, ui_widgets::button_width::xl};
		for (const ui_widgets::button_width width : fitting_order)
		{
			if (ui_widgets::button_preset_size(width).width >= label_width + 2 * button_label_air)
			{
				return width;
			}
		}
		return fitting_order.back();
	}

	void kit_button::place_in_footer(const rect& footer, footer_edge edge, int offset)
	{
		const rect size = frame_size();
		const int x = edge == footer_edge::left ? footer.x + footer_band_pad + offset
		                                        : footer.x + footer.width - footer_band_pad - offset - size.width;
		place(x, footer.y + (footer.height - size.height) / 2);
	}

	bool kit_button::handle_event(const event& incoming, sound_manager& audio, bool& activated)
	{
		const bool inside = m_bounds.width > 0 && m_bounds.contains(incoming.x, incoming.y);
		const bool consumed = m_press.handle(incoming, inside, m_enabled, activated);
		if (activated)
		{
			audio.play_ui_click();
		}
		return consumed;
	}

	void kit_button::render(renderer& target, sprite& buttons, const kit_button_faces& faces,
	                        std::string_view label) const
	{
		render(target, buttons, m_role == kit_button_role::primary ? faces.bold : faces.regular, label);
	}

	void kit_button::render(renderer& target, sprite& buttons, font& label_font, std::string_view label) const
	{
		draw_frame_and_label(target, buttons, label_font, label, true);
	}

	void kit_button::draw_frame_and_label(renderer& target, sprite& buttons, font& label_font, std::string_view label,
	                                      bool label_centred) const
	{
#ifdef DEF_CLAUDE_TESTING
		agent_kit_record(widget_kind::button, label, m_bounds, m_enabled);
#endif
		ui_widgets::widget_state state = ui_widgets::widget_state::normal;
		if (!m_enabled)
		{
			state = ui_widgets::widget_state::disabled;
		}
		else if (m_latched || m_press.pressed())
		{
			state = ui_widgets::widget_state::pressed;
		}
		else if (m_focused || m_press.hot())
		{
			state = ui_widgets::widget_state::hover;
		}
		draw_kit_button_frame(target, buttons, m_bounds, state);
		draw_kit_button_label(target, label_font, m_bounds, label,
		                      m_enabled ? ui_colors::button_label : ui_colors::button_label_disabled, label_centred);
	}

	void kit_button::render_with_cost(renderer& target, screen_context& ctx, sprite& buttons, font& label_font,
	                                  std::string_view label, const kit_button_cost& cost) const
	{
		draw_frame_and_label(target, buttons, label_font, label, !m_enabled);
		if (!m_enabled)
		{
			return; // no offer left: the greyed label alone, centred like any plain button
		}
		const int price_width = gold_price::currency_width(ctx, cost.currency_item_id, cost.amount);
		gold_price::draw_currency(target, ctx, m_bounds.x + m_bounds.width - button_label_air - price_width,
		                          m_bounds.y + (m_bounds.height - ctx.dialog_font_label.get_line_height()) / 2,
		                          cost.currency_item_id, cost.amount,
		                          cost.affordable ? ui_colors::gold_label : ui_colors::requirement_unmet);
	}

	ui_widgets::button_width kit_button::costed_width(screen_context& ctx, font& label_font, std::string_view label,
	                                                  const kit_button_cost& cost)
	{
		constexpr int label_price_gap = 8; // the least air between the label and the price
		return fit_button_width(label_font.measure_text(label) + label_price_gap +
		                        gold_price::currency_width(ctx, cost.currency_item_id, cost.amount));
	}

	void draw_three_slice_h(renderer& target, sprite& kit, std::size_t left, std::size_t mid,
	                        std::size_t right, const rect& dest)
	{
		if (dest.width <= 0 || dest.height <= 0)
		{
			return;
		}
		const int lw = kit.get_frame(left).logical_width();
		const int rw = kit.get_frame(right).logical_width();
		// the middle first, under each cap by the underlap, then the opaque caps over it (native scale, never stretched)
		const int mid_w = dest.width - lw - rw;
		if (mid_w > 0)
		{
			kit.draw_tiled(target, mid,
			               rect{dest.x + lw - slice_underlap, dest.y, mid_w + slice_underlap_both, dest.height});
		}
		kit.draw(target, left, dest.x, dest.y);
		kit.draw(target, right, dest.x + dest.width - rw, dest.y);
	}

	void draw_nine_slice(renderer& target, sprite& kit, const nine_slice_frames& f, const rect& dest)
	{
		// nine_slice_frames positions
		constexpr std::size_t slice_tl = 0;
		constexpr std::size_t slice_t = 1;
		constexpr std::size_t slice_tr = 2;
		constexpr std::size_t slice_l = 3;
		constexpr std::size_t slice_c = 4;
		constexpr std::size_t slice_r = 5;
		constexpr std::size_t slice_bl = 6;
		constexpr std::size_t slice_b = 7;
		constexpr std::size_t slice_br = 8;

		if (dest.width <= 0 || dest.height <= 0)
		{
			return;
		}
		// outward-in: the centre first (tiled both ways under its border by the underlap), then the border over it
		const int lw = kit.get_frame(f[slice_tl]).logical_width();
		const int rw = kit.get_frame(f[slice_tr]).logical_width();
		const int th = kit.get_frame(f[slice_tl]).logical_height();
		const int bh = kit.get_frame(f[slice_bl]).logical_height();
		const int mid_w = dest.width - lw - rw;
		const int mid_h = dest.height - th - bh;
		if (mid_w > 0 && mid_h > 0)
		{
			kit.draw_tiled(target, f[slice_c], rect{dest.x + lw - slice_underlap, dest.y + th - slice_underlap,
			                                        mid_w + slice_underlap_both, mid_h + slice_underlap_both});
		}
		draw_eight_slice(target, kit,
		                 eight_slice_frames{f[slice_tl], f[slice_t], f[slice_tr], f[slice_l], f[slice_r], f[slice_bl],
		                                    f[slice_b], f[slice_br]},
		                 dest);
	}

	void draw_eight_slice(renderer& target, sprite& kit, const eight_slice_frames& f, const rect& dest,
	                      const color& tint)
	{
		// eight_slice_frames positions
		constexpr std::size_t slice_tl = 0;
		constexpr std::size_t slice_t = 1;
		constexpr std::size_t slice_tr = 2;
		constexpr std::size_t slice_l = 3;
		constexpr std::size_t slice_r = 4;
		constexpr std::size_t slice_bl = 5;
		constexpr std::size_t slice_b = 6;
		constexpr std::size_t slice_br = 7;

		if (dest.width <= 0 || dest.height <= 0)
		{
			return;
		}
		// corner sizes come from the corner frames; edges tile to fill the gaps between them
		const int lw = kit.get_frame(f[slice_tl]).logical_width();  // left column (tl/l/bl)
		const int rw = kit.get_frame(f[slice_tr]).logical_width();  // right column (tr/r/br)
		const int th = kit.get_frame(f[slice_tl]).logical_height(); // top row (tl/t/tr)
		const int bh = kit.get_frame(f[slice_bl]).logical_height(); // bottom row (bl/b/br)
		const int ax = dest.x;
		const int ay = dest.y;
		const int axr = dest.x + dest.width;
		const int ayb = dest.y + dest.height;
		const int mid_w = dest.width - lw - rw;
		const int mid_h = dest.height - th - bh;
		// the bands tuck under the corners opaque; translucent, they butt against them instead
		const bool translucent = tint.a < untinted_color.a;
		const int underlap = translucent ? 0 : slice_underlap;
		const int underlap_both = underlap * 2;

		// edges, then corners on top, each band under the piece that covers it
		if (mid_w > 0)
		{
			kit.draw_tiled(target, f[slice_t], rect{ax + lw - underlap, ay, mid_w + underlap_both, th}, tint);
			kit.draw_tiled(target, f[slice_b], rect{ax + lw - underlap, ayb - bh, mid_w + underlap_both, bh}, tint);
		}
		if (mid_h > 0)
		{
			kit.draw_tiled(target, f[slice_l], rect{ax, ay + th - underlap, lw, mid_h + underlap_both}, tint);
			kit.draw_tiled(target, f[slice_r], rect{axr - rw, ay + th - underlap, rw, mid_h + underlap_both}, tint);
		}
		kit.draw_tinted(target, f[slice_tl], ax, ay, tint);
		kit.draw_tinted(target, f[slice_tr], axr - rw, ay, tint);
		kit.draw_tinted(target, f[slice_bl], ax, ayb - bh, tint);
		kit.draw_tinted(target, f[slice_br], axr - rw, ayb - bh, tint);
	}

	void draw_eight_slice_scaled(renderer& target, sprite& kit, const eight_slice_frames& frames, const rect& dest,
	                             float scale)
	{
		// the scope scales about the top-left, so `dest` keeps its seat and grows by `scale` at whole-pixel edges
		target.push_scale_about(scale, dest.x, dest.y);
		draw_eight_slice(target, kit, frames, dest);
		target.pop_scale();
	}

	//-----------------------------------------------------------------------------
	// rounded chrome + the shared hover hint
	//-----------------------------------------------------------------------------

	void fill_rounded_rect(renderer& target, const rect& area, int radius, const color& fill, rounded_corners corners)
	{
		// smooth at the real output pixels (HB-0493); the stepped walk below is the fallback when that path is off
		// (and rounds every corner)
		if (draw_shape(target, area, radius, 0.0f, 0, 0, fill, fill, corners))
		{
			return;
		}
		const int r = std::clamp(radius, 0, std::min(area.width, area.height) / 2);
		if (r <= 0)
		{
			target.fill_rect(area, fill);
			return;
		}
		target.fill_rect(rect{area.x, area.y + r, area.width, area.height - 2 * r}, fill);
		for (int row = 0; row < r; ++row)
		{
			const int inset = rounded_corner_inset(row, r);
			const int strip = area.width - 2 * inset;
			if (strip <= 0)
			{
				continue;
			}
			target.fill_rect(rect{area.x + inset, area.y + row, strip, 1}, fill);
			target.fill_rect(rect{area.x + inset, area.y + area.height - 1 - row, strip, 1}, fill);
		}
	}

	void stroke_rounded_rect(renderer& target, const rect& area, int radius, const color& line, rounded_corners corners)
	{
		constexpr float outline_logical = 1.0f; // the one-logical-px ring every rounded outline uses
		if (corners != rounded_corners::all && draw_shape(target, area, radius, outline_logical, 0, 0, line, line, corners))
		{
			return;
		}
		// no mouth: a degenerate span leaves the bottom edge whole (stroke_rounded_rect_open_bottom)
		stroke_rounded_rect_open_bottom(target, area, radius, 0, -1, line);
	}

	void stroke_rounded_rect_crisp(renderer& target, const rect& area, int radius, const color& line, int border_px,
	                               rounded_corners corners)
	{
		rect pixels{};
		if (area.width <= 0 || area.height <= 0)
		{
			return;
		}
		const int stroke_px = std::clamp(border_px, kit_border_px, kit_max_border_px);
		if (!target.ui_rect_to_pixels(static_cast<float>(area.x), static_cast<float>(area.y),
		                              static_cast<float>(area.width), static_cast<float>(area.height), pixels) ||
		    pixels.width <= 0 || pixels.height <= 0)
		{
			// the pixel path is off: the ordinary outline, nested once per border pixel so the weight survives
			for (int ring = 0; ring < stroke_px; ++ring)
			{
				const rect inset{area.x + ring, area.y + ring, area.width - 2 * ring, area.height - 2 * ring};
				if (inset.width <= 0 || inset.height <= 0)
				{
					break;
				}
				stroke_rounded_rect(target, inset, std::max(0, radius - ring), line, corners);
			}
			return;
		}
		const float per_logical = static_cast<float>(pixels.width) / static_cast<float>(area.width);
		const float max_radius = static_cast<float>(std::min(pixels.width, pixels.height)) * half;
		shape_key key;
		key.width = pixels.width;
		key.height = pixels.height;
		key.radius_16 = static_cast<int>(
			std::lround(std::clamp(static_cast<float>(radius) * per_logical, 0.0f, max_radius) * shape_subpixels));
		key.stroke_16 = stroke_px * static_cast<int>(shape_subpixels);
		key.corners = static_cast<std::uint8_t>(corners);
		// baked white and tinted at draw: a new colour (hover, a channel) costs no bake, a new size only a stand-in
		key.top = packed(untinted_color);
		key.bottom = key.top;
		blit_shape(target, pixels, key, untinted_color, untinted_color, line);
	}

	void draw_inner_glow(renderer& target, const rect& area, int radius, int reach, const color& glow)
	{
		rect pixels{};
		if (glow.a == 0 || area.width <= 0 || area.height <= 0 ||
		    !target.ui_rect_to_pixels(static_cast<float>(area.x), static_cast<float>(area.y),
		                              static_cast<float>(area.width), static_cast<float>(area.height), pixels) ||
		    pixels.width <= 0 || pixels.height <= 0)
		{
			return; // a decoration: without the pixel path there is simply no glow
		}
		const float per_logical = static_cast<float>(pixels.width) / static_cast<float>(area.width);
		const float max_radius = static_cast<float>(std::min(pixels.width, pixels.height)) * half;
		shape_key key;
		key.kind = shape_kind::glow;
		key.width = pixels.width;
		key.height = pixels.height;
		key.radius_16 = static_cast<int>(
			std::lround(std::clamp(static_cast<float>(radius) * per_logical, 0.0f, max_radius) * shape_subpixels));
		key.stroke_16 = static_cast<int>(std::lround(static_cast<float>(reach) * per_logical * shape_subpixels));
		// baked white and tinted at draw: a new colour or pulse level costs no bake, a new size only a stand-in
		key.top = packed(untinted_color);
		key.bottom = key.top;
		blit_shape(target, pixels, key, untinted_color, untinted_color, glow);
	}

	void draw_pill_frame(renderer& target, const rect& box, const color& fill, const color& line, int border_px)
	{
		if (fill.a > 0)
		{
			fill_rounded_rect(target, box, ui_corner_radius_tight, fill);
		}
		stroke_rounded_rect_crisp(target, box, ui_corner_radius_tight, line, border_px);
	}

	void fill_rounded_rect_shaded(renderer& target, const rect& area, int radius, const color& top, const color& bottom)
	{
		if (draw_shape(target, area, radius, 0.0f, 0, 0, top, bottom))
		{
			return;
		}
		// the stepped fallback shades a row at a time, clipping the plain fill to each row
		for (int row = 0; row < area.height; ++row)
		{
			const double along = area.height > 1 ? static_cast<double>(row) / (area.height - 1) : 0.0;
			target.push_clip(rect{area.x, area.y + row, area.width, 1});
			fill_rounded_rect(target, area, radius, ui_colors::mix_color(top, bottom, along));
			target.pop_clip();
		}
	}

	bool draw_callout(renderer& target, const rect& plate, int radius, int tail_x, int tail_half, int tail_height,
	                  const color& fill, const color& line)
	{
		constexpr float outline_logical = 1.0f;  // the same one-logical-px edge as every rounded outline
		constexpr float fillet_fraction = 0.5f;  // the concave fillet at each join, as a share of the pointer's half width
		const rect area{plate.x, plate.y, plate.width, plate.height + tail_height};
		rect pixels{};
		if (plate.width <= 0 || plate.height <= 0 || tail_height <= 0 ||
		    !target.ui_rect_to_pixels(static_cast<float>(area.x), static_cast<float>(area.y),
		                              static_cast<float>(area.width), static_cast<float>(area.height), pixels) ||
		    pixels.width <= 0 || pixels.height <= 0)
		{
			return false;
		}
		const float per_logical = static_cast<float>(pixels.width) / static_cast<float>(area.width);
		const auto sub = [](float px) { return static_cast<int>(std::lround(px * shape_subpixels)); };
		shape_key key;
		key.kind = shape_kind::callout;
		key.width = pixels.width;
		key.height = pixels.height;
		key.tail_height = std::clamp(static_cast<int>(std::lround(static_cast<float>(tail_height) * per_logical)), 1,
		                             pixels.height - 1);
		const float plate_px = static_cast<float>(pixels.height - key.tail_height);
		key.radius_16 = sub(std::clamp(static_cast<float>(radius) * per_logical, 0.0f,
		                               std::min(static_cast<float>(pixels.width), plate_px) * half));
		key.stroke_16 = sub(outline_logical * per_logical);
		// the pointer's centre sits on its pixel's middle, as the stepped tail's apex column did
		key.tail_center_16 = sub((static_cast<float>(tail_x - plate.x) + half) * per_logical);
		key.tail_half_16 = sub(static_cast<float>(tail_half) * per_logical);
		key.fillet_16 = sub(static_cast<float>(tail_half) * fillet_fraction * per_logical);
		key.top = packed(fill);
		key.bottom = packed(line);
		return blit_shape(target, pixels, key, fill, line);
	}

	void release_rounded_shapes()
	{
		shape_cache().clear();
	}

	void stroke_rounded_rect_open_bottom(renderer& target, const rect& area, int radius, int mouth_x0,
	                                     int mouth_x1, const color& line)
	{
		// a one-logical-px ring, smooth at the output pixels (HB-0493); the stepped walk below is the fallback
		constexpr float outline_logical = 1.0f;
		const int corner = std::clamp(radius, 0, std::min(area.width, area.height) / 2);
		const bool has_open_mouth = mouth_has_room(area, corner, mouth_x0, mouth_x1);
		if (draw_shape(target, area, radius, outline_logical, has_open_mouth ? mouth_x0 : 0,
		               has_open_mouth ? mouth_x1 : 0, line, line))
		{
			return;
		}
		const int r = std::clamp(radius, 0, std::min(area.width, area.height) / 2);
		const int bottom_y = area.y + area.height - 1;
		const int edge_x0 = area.x + r;                  // where the straight bottom run starts...
		const int edge_x1 = area.x + area.width - r - 1; // ...and its last pixel
		target.fill_rect(rect{edge_x0, area.y, area.width - 2 * r, 1}, line); // top
		// the bottom edge minus the span strictly between the mouth posts (the posts stay: the tail rises into them)
		const bool has_mouth = mouth_has_room(area, r, mouth_x0, mouth_x1);
		if (has_mouth)
		{
			target.fill_rect(rect{edge_x0, bottom_y, mouth_x0 - edge_x0 + 1, 1}, line);
			target.fill_rect(rect{mouth_x1, bottom_y, edge_x1 - mouth_x1 + 1, 1}, line);
		}
		else
		{
			target.fill_rect(rect{edge_x0, bottom_y, area.width - 2 * r, 1}, line);
		}
		target.fill_rect(rect{area.x, area.y + r, 1, area.height - 2 * r}, line);                  // left
		target.fill_rect(rect{area.x + area.width - 1, area.y + r, 1, area.height - 2 * r}, line); // right
		for (int row = 0; row < r; ++row)
		{
			const int inset = rounded_corner_inset(row, r);
			const int prev = (row == 0) ? r : rounded_corner_inset(row - 1, r);
			const int seg = std::max(1, prev - inset); // the outline run exposed this row (>=1 keeps it connected)
			const int top_y = area.y + row;
			const int bot_y = area.y + area.height - 1 - row;
			target.fill_rect(rect{area.x + inset, top_y, seg, 1}, line);
			target.fill_rect(rect{area.x + inset, bot_y, seg, 1}, line);
			target.fill_rect(rect{area.x + area.width - inset - seg, top_y, seg, 1}, line);
			target.fill_rect(rect{area.x + area.width - inset - seg, bot_y, seg, 1}, line);
		}
	}

	void fill_pie_sweep(renderer& target, const rect& area, double swept_fraction, int radius,
	                    const color& fill, pie_direction direction)
	{
		constexpr double half_turn = 0.5; // a sweep past this is a reflex wedge
		constexpr double pixel_centre = 0.5; // a pixel is tested at its centre

		if (area.width <= 0 || area.height <= 0 || fill.a == 0)
		{
			return;
		}
		const double swept = std::clamp(swept_fraction, 0.0, 1.0);
		if (swept <= 0.0)
		{
			return;
		}
		// fill_rounded_rect's own clamp, so the corner shapes agree by construction
		const int corner = std::clamp(radius, 0, std::min(area.width, area.height) / 2);
		if (swept >= 1.0)
		{
			fill_rounded_rect(target, area, corner, fill); // a full turn is the whole shape - no walk needed
			return;
		}

		// half-plane tests against the start and hand rays instead of an atan2 per pixel (screen y down):
		// their intersection up to a half turn, their union past it
		const double angle = swept * two_pi;
		const double hand_x = std::sin(angle);
		const double hand_y = -std::cos(angle);
		const bool reflex = swept > half_turn;
		const double centre_x = static_cast<double>(area.x) + static_cast<double>(area.width) * 0.5;
		const double centre_y = static_cast<double>(area.y) + static_cast<double>(area.height) * 0.5;

		for (int row = 0; row < area.height; ++row)
		{
			// the rounded clip, row by row, off the same arc the rounded fill uses
			const int edge_row = std::min(row, area.height - 1 - row);
			const int inset = edge_row < corner ? rounded_corner_inset(edge_row, corner) : 0;
			const int first = inset;
			const int last = area.width - inset; // one past the last drawable column on this row
			if (first >= last)
			{
				continue;
			}
			const double point_y = static_cast<double>(area.y + row) + pixel_centre - centre_y;
			int run_start = -1; // the column the current inside-run began at, or -1 while outside
			// one past the last column so a run that reaches the clip's right edge is flushed by the same branch
			for (int col = first; col <= last; ++col)
			{
				bool inside = false;
				if (col < last)
				{
					const double raw_x = static_cast<double>(area.x + col) + pixel_centre - centre_x;
					const double point_x = direction == pie_direction::counter_clockwise ? -raw_x : raw_x; // mirrored sweep
					const bool after_start = point_x >= 0.0;                              // cross(up, p)
					const bool before_hand = point_x * hand_y - point_y * hand_x >= 0.0;  // cross(p, hand)
					inside = reflex ? (after_start || before_hand) : (after_start && before_hand);
				}
				if (inside && run_start < 0)
				{
					run_start = col;
				}
				else if (!inside && run_start >= 0)
				{
					target.fill_rect(rect{area.x + run_start, area.y + row, col - run_start, 1}, fill);
					run_start = -1;
				}
			}
		}
	}

	int hint_marker_width(font& icon_font)
	{
		const int glyph = icon_font.measure_icon(ui_icons::info);
		return glyph <= 0 ? 0 : hint_marker_gap + glyph;
	}

	void draw_hint_marker(renderer& target, font& icon_font, int label_end_x, int y, const color& ink)
	{
		// top-aligned, so the glyph reads as a superscript on the word rather than a second word
		icon_font.draw_icon(target, ui_icons::info, label_end_x + hint_marker_gap, y, ink);
	}

	font& checkbox_font(font_cache& fonts, float draw_scale)
	{
		return fonts.at(font_face::icons, checkbox_em, draw_scale);
	}

	void draw_checkbox(renderer& target, font& box_font, int x, int y, bool checked, checkbox_look look)
	{
		color ink = ui_colors::checkbox_ink;
		if (look == checkbox_look::hover)
		{
			ink = ui_colors::checkbox_ink_hover;
		}
		else if (look == checkbox_look::disabled)
		{
			ink = ui_colors::checkbox_ink_disabled;
		}
		// the glyph's line box is its em, so pull it back by the em's margin to put the square at (x, y)
		box_font.draw_icon(target, checked ? ui_icons::check_box : ui_icons::check_box_outline_blank,
		                   x - checkbox_glyph_inset, y - checkbox_glyph_inset, ink);
	}

	overlay_bounds cursor_overlay_bounds(float overlay_scale, int cursor, int box_extent, int view_extent)
	{
		// at or below this a scale is a caller error; map through 1.0 rather than divide by it
		constexpr float min_overlay_scale = 0.001f;

		// invert v -> cursor + (v - cursor) * scale for the view's two edges
		const float scale = overlay_scale > min_overlay_scale ? overlay_scale : 1.0f;
		const float anchor = static_cast<float>(cursor);
		const float low = anchor + (0.0f - anchor) / scale;
		const float high =
			anchor + (static_cast<float>(view_extent) - anchor) / scale - static_cast<float>(box_extent);
		overlay_bounds bounds;
		// round INWARD on both ends so a half-pixel of the mapped box can never spill past the view edge
		bounds.low = static_cast<int>(std::ceil(low));
		bounds.high = std::max(bounds.low, static_cast<int>(std::floor(high)));
		return bounds;
	}

	void draw_hint_tooltip(renderer& target, const tooltip_style::scope& tip, font& text_font, std::string_view text,
	                       int mouse_x, int mouse_y, int ui_width, int ui_height)
	{
		// the hint's own text metrics; its chrome (fill, border, radius, cursor offset) is tooltip_style's
		constexpr int hint_pad_x = 8;
		constexpr int hint_pad_y = 6;
		constexpr int hint_wrap_width = 210; // wrap column: wide enough for a sentence, narrow enough to scan

		if (text.empty())
		{
			return;
		}
		// one hint shows at a time, so one cache: the text is laid out again only when the hovered hint changes
		static rich_text::paragraph hint_cache;
		const rich_text::faces face_set{text_font};
		const rich_text::block& laid = hint_cache.layout(text, {}, rich_text::all_syntax, face_set, hint_wrap_width);
		if (laid.rows.empty())
		{
			return;
		}
		int widest = 0;
		for (const rich_text::row& line : laid.rows)
		{
			widest = std::max(widest, line.width);
		}
		const int box_w = widest + 2 * hint_pad_x;
		const int box_h = laid.height + 2 * hint_pad_y;
		// the room in the box's own logical space (cursor_overlay_bounds), so the flip and clamp meet the real edge
		const float overlay_scale = tip.scale();
		const overlay_bounds x_range = cursor_overlay_bounds(overlay_scale, mouse_x, box_w, ui_width);
		const overlay_bounds y_range = cursor_overlay_bounds(overlay_scale, mouse_y, box_h, ui_height);
		// prefer below-right of the cursor, flipping to the other side where that would run off the view
		int box_x = mouse_x + tooltip_style::cursor_offset;
		int box_y = mouse_y + tooltip_style::cursor_offset;
		if (box_x > x_range.high)
		{
			box_x = mouse_x - box_w - tooltip_style::cursor_offset / 2;
		}
		if (box_y > y_range.high)
		{
			box_y = mouse_y - box_h - tooltip_style::cursor_offset / 2;
		}
		box_x = std::clamp(box_x, x_range.low, x_range.high);
		box_y = std::clamp(box_y, y_range.low, y_range.high);

		const rect box{box_x, box_y, box_w, box_h};
		tooltip_style::draw_box(target, box);
		rich_text::draw(target, laid, face_set, box_x + hint_pad_x, widest, static_cast<float>(box_y + hint_pad_y),
		                rich_text::align::left, ui_colors::tooltip_hint_text, ui_colors::no_shadow, 1.0);
	}

} // namespace hb::client
