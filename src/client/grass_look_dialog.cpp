#include "grass_look_dialog.h"

#ifdef DEF_CLAUDE_TESTING

#include "agent_widget_controls.h"
#include "grass_bake.h" // variation_params: Reset variation's defaults
#include "grass_look_presets.h"
#include "grass_tiles.h" // feet_cover's range
#include "lang.h"
#include "renderer.h"
#include "screen.h" // screen_context
#include "sprite.h"
#include "ui_colors.h"
#include "ui_layout.h" // draw_footer_rule
#include "ui_slots.h"

#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace hb::client
{

	namespace
	{
		using block = grass_look_dialog::look_block;
		using field = grass_look_dialog::field;

		constexpr std::string_view globals_key = "globals";
		constexpr std::string_view passes_key = "passes";
		constexpr std::string_view high_key = "high";
		constexpr std::string_view variation_key = "variation";
		constexpr std::string_view pass_name_key = "name";
		constexpr std::string_view pass_mask_key = "mask";
		constexpr std::string_view pass_bald_mode_key = "bald_mode";
		constexpr std::string_view pass_name_normal = "normal";
		constexpr std::string_view pass_name_dense = "dense";
		// the mask and bald-mode choices, in segment order (the painter's values)
		constexpr std::array<std::string_view, 2> mask_values{"grass", "dense"};
		constexpr std::array<std::string_view, 2> bald_mode_values{"noise", "connected"};
		constexpr double decimal_base = 10.0;
		// HB-0827: the height sliders reach the tallest blade the bake grows (the painter's PASS_LOOK cap mirrors it)
		constexpr float tallest_blade = static_cast<float>(grass_bake::max_blade_px);

		// Every painter slider (src/tools/grass_painter/app.js GLOBAL_LOOK, PASS_LOOK, HIGH_LOOK, VARIATION_LOOK) with its
		// range and step; the fallback is the painter's default (the High shape's and the variation's are the client's,
		// grass_tiles::high_shape and grass_bake::variation_params). frame_only: what the client's draw reads each frame
		// (grass_field::draw_blades), which needs no rebake; every other key is baked into the chunks.
		constexpr std::array<field, 39> fields{{
			{block::globals, "speed", "grass_look.speed", "grass_look.section_wind", 0.0f, 4.0f, 0.05f, 2, 1.0, true},
			{block::globals, "gust", "grass_look.gust", {}, 0.0f, 1.0f, 0.01f, 2, 0.5, true},
			{block::globals, "variance", "grass_look.variance", "grass_look.section_colour", 0.0f, 1.0f, 0.01f, 2, 0.5, false},
			{block::globals, "base_dark", "grass_look.base_dark", {}, 0.0f, 1.0f, 0.01f, 2, 0.5, true},
			{block::globals, "tip_light", "grass_look.tip_light", {}, 0.0f, 1.0f, 0.01f, 2, 0.45, true},
			{block::globals, "edge_fade", "grass_look.edge_fade", {}, 0.0f, 1.0f, 0.01f, 2, 0.7, false},
			{block::globals, "bald_tint", "grass_look.bald_tint", {}, 0.0f, 1.0f, 0.01f, 2, 0.6, false},
			{block::globals, "mound_shade", "grass_look.mound_shade", {}, 0.0f, 1.0f, 0.01f, 2, 0.5, false},
			{block::globals, "object_reach", "grass_look.object_reach", "grass_look.section_objects", 0.0f, 0.1f, 0.005f, 3,
			 0.05, true},
			{block::globals, "feet_cover", "grass_look.feet_cover", "grass_look.section_bodies",
			 static_cast<float>(grass_tiles::feet_cover_min), static_cast<float>(grass_tiles::feet_cover_max), 1.0f, 0,
			 grass_tiles::feet_cover_default, true},
			{block::pass, "density", "grass_look.density", "grass_look.section_tufts", 0.0f, 100.0f, 1.0f, 0, 55.0, false},
			{block::pass, "tuft_size", "grass_look.tuft_size", {}, 1.0f, 12.0f, 1.0f, 0, 4.0, false},
			{block::pass, "spacing", "grass_look.spacing", {}, 2.0f, 16.0f, 1.0f, 0, 7.0, false},
			{block::pass, "fan", "grass_look.fan", {}, 0.0f, 1.0f, 0.01f, 2, 0.4, false},
			{block::pass, "height_min", "grass_look.height_min", {}, 1.0f, tallest_blade, 1.0f, 0, 2.0, false},
			{block::pass, "height_max", "grass_look.height_max", {}, 1.0f, tallest_blade, 1.0f, 0, 5.0, false},
			{block::pass, "sway", "grass_look.sway", {}, 0.0f, 6.0f, 0.1f, 1, 1.6, false},
			{block::pass, "flicker", "grass_look.flicker", {}, 0.0f, 1.0f, 0.01f, 2, 0.3, false},
			{block::pass, "patchiness", "grass_look.patchiness", "grass_look.section_patches", 0.0f, 1.0f, 0.01f, 2, 0.3,
			 false},
			{block::pass, "patch_size", "grass_look.patch_size", {}, 8.0f, 512.0f, 4.0f, 0, 128.0, false},
			{block::pass, "seed", "grass_look.seed", {}, 0.0f, 999.0f, 1.0f, 0, 0.0, false},
			{block::pass, "clump_radius", "grass_look.clump_radius", "grass_look.section_clumps", 2.0f, 48.0f, 1.0f, 0, 10.0,
			 false},
			{block::pass, "clump_variance", "grass_look.clump_variance", {}, 0.0f, 1.0f, 0.01f, 2, 0.4, false},
			{block::pass, "clump_merge", "grass_look.clump_merge", {}, 0.0f, 1.0f, 0.01f, 2, 0.3, false},
			{block::pass, "dome_shape", "grass_look.dome_shape", {}, 0.0f, 1.0f, 0.01f, 2, 0.5, false},
			{block::pass, "dome_lean", "grass_look.dome_lean", {}, 0.0f, 1.0f, 0.01f, 2, 0.4, false},
			{block::pass, "bald_coverage", "grass_look.bald_coverage", "grass_look.section_bald", 0.0f, 1.0f, 0.01f, 2, 0.0,
			 false},
			{block::pass, "bald_size", "grass_look.bald_size", {}, 8.0f, 512.0f, 4.0f, 0, 96.0, false},
			{block::pass, "bald_edge_softness", "grass_look.bald_edge_softness", {}, 0.0f, 1.0f, 0.01f, 2, 0.5, false},
			{block::pass, "stray_blades", "grass_look.stray_blades", {}, 0.0f, 1.0f, 0.01f, 2, 0.3, false},
			{block::high, "blade_width", "grass_look.blade_width", "grass_look.section_high", 1.0f, 6.0f, 0.1f, 1, 2.5, true},
			{block::high, "taper", "grass_look.taper", {}, 0.2f, 2.0f, 0.05f, 2, 0.6, true},
			{block::high, "midrib", "grass_look.midrib", {}, 0.0f, 0.5f, 0.01f, 2, 0.18, true},
			{block::variation, "meadow_size", "grass_look.meadow_size", "grass_look.section_variation", 64.0f, 1024.0f, 16.0f,
			 0, 256.0, false},
			{block::variation, "meadow_height", "grass_look.meadow_height", {}, 0.0f, 1.0f, 0.01f, 2, 0.0, false},
			{block::variation, "meadow_fullness", "grass_look.meadow_fullness", {}, 0.0f, 1.0f, 0.01f, 2, 0.0, false},
			{block::variation, "height_skew", "grass_look.height_skew", {}, 0.0f, 1.0f, 0.01f, 2, 0.0, false},
			{block::variation, "tuft_variance", "grass_look.tuft_variance", {}, 0.0f, 1.0f, 0.01f, 2, 0.0, false},
			{block::variation, "blade_spread", "grass_look.blade_spread", {}, 0.0f, 1.0f, 0.01f, 2, 0.0, false},
		}};

		// a pass's switches; the fallback is what the client bakes for a pass without the key (grass_tiles read_pass)
		struct flag_spec
		{
			std::string_view key;
			std::string_view label;
			bool fallback = false;
		};
		constexpr std::array<flag_spec, 4> pass_flags{{
			{"on", "grass_look.pass_on", true},
			{"noise", "grass_look.pass_noise", true},
			{"clumps", "grass_look.pass_clumps", false},
			{"dense_overrides_bald", "grass_look.pass_dense_overrides_bald", false},
		}};

		// the Variation tab's Reset: the client's defaults, the look without variation
		[[nodiscard]] nlohmann::json variation_defaults()
		{
			const grass_bake::variation_params defaults{};
			return nlohmann::json{{"meadow_size", defaults.meadow_size},     {"meadow_height", defaults.meadow_height},
			                      {"meadow_fullness", defaults.meadow_fullness}, {"height_skew", defaults.height_skew},
			                      {"tuft_variance", defaults.tuft_variance}, {"blade_spread", defaults.blade_spread}};
		}

		[[nodiscard]] int index_of(std::span<const std::string_view> values, std::string_view value)
		{
			const auto found = std::ranges::find(values, value);
			return found != values.end() ? static_cast<int>(found - values.begin()) : 0;
		}
	} // namespace

	grass_look_dialog::grass_look_dialog()
		: closable_dialog(dialog_id::grass_look, std::string(lang::get("grass_look.title")), dialog_tier::normal)
	{
		m_sliders.resize(fields.size());
		for (std::size_t index = 0; index < fields.size(); ++index)
		{
			m_sliders[index].set_range(fields[index].low, fields[index].high, fields[index].step);
			m_sliders[index].set_readout_decimals(fields[index].decimals);
		}
		m_mask.set_options({std::string(lang::get("grass_look.mask_grass")), std::string(lang::get("grass_look.mask_dense"))});
		m_bald_mode.set_options(
			{std::string(lang::get("grass_look.bald_noise")), std::string(lang::get("grass_look.bald_connected"))});
		m_preset_list.set_visible_count(dropdown_visible_rows);
		build_rows();
	}

	void grass_look_dialog::build_rows()
	{
		for (std::size_t index = 0; index < fields.size(); ++index)
		{
			const field& entry = fields[index];
			const int page = entry.block == block::globals ? global_page_index
			                 : entry.block == block::high  ? high_page_index
			                 : entry.block == block::variation ? variation_page_index
			                                                   : pass_page_index;
			if (entry.block == block::pass && rows_of(pass_page_index).empty())
			{
				// the pass picker and the pass's switches open the Pass tab, over its sliders
				std::vector<row>& pass = rows_of(pass_page_index);
				pass.push_back({row_kind::pass_picker, 0, "grass_look.pass", "grass_look.section_pass"});
				for (std::size_t flag = 0; flag < pass_flags.size(); ++flag)
				{
					pass.push_back({row_kind::pass_toggle, flag, pass_flags[flag].label, {}});
				}
				pass.push_back({row_kind::pass_mask, 0, "grass_look.pass_mask", {}});
				pass.push_back({row_kind::pass_bald_mode, 0, "grass_look.pass_bald_mode", {}});
			}
			rows_of(page).push_back({row_kind::slider, index, entry.label, entry.section});
		}
		rows_of(variation_page_index).push_back({row_kind::reset_variation, 0, "grass_look.reset_variation_row", {}});
	}

	void grass_look_dialog::configure(host wiring)
	{
		m_host = std::move(wiring);
		sync_from_look();
	}

	std::vector<std::string> grass_look_dialog::tab_labels() const
	{
		return {std::string(lang::get("grass_look.page_global")), std::string(lang::get("grass_look.page_pass")),
		        std::string(lang::get("grass_look.page_high")), std::string(lang::get("grass_look.page_variation"))};
	}

	std::string_view grass_look_dialog::page_name() const
	{
		switch (active_page())
		{
		case pass_page_index:
			return "pass";
		case high_page_index:
			return "high";
		case variation_page_index:
			return "variation";
		default:
			return "global";
		}
	}

	void grass_look_dialog::on_open(screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		for (slider& control : m_sliders)
		{
			control.fit_readout(body); // the widest step's read-out, once
		}
		m_name_box = std::make_unique<text_box>(rect{}, body, false, grass_look_presets::name_max_length);
		m_preset_label_w = body.measure_text(lang::get("grass_look.preset"));
		const int button_h = m_save.frame_size().height;
		m_header_h = footer_band_height(std::max(button_h, dropdown_h));
		m_footer_h = footer_band_pad + ctx.dialog_font_label.get_line_height() + line_gap + footer_band_height(button_h);
		// each page's height from the same walk its layout runs; the tallest scrolls past max_scroll_h
		int tallest = 0;
		for (std::size_t page = 0; page < page_count; ++page)
		{
			section_band_walk walk = m_painters[page].walk(0);
			for (const row& entry : m_rows[page])
			{
				static_cast<void>(walk.next(entry.section));
			}
			m_page_h[page] = m_painters[page].height(walk);
			tallest = std::max(tallest, m_page_h[page]);
		}
		set_content_size(content_w, m_header_h + std::min(tallest, max_scroll_h) + m_footer_h, ctx);
		// the right edge of the window, clear of the play view's centre where the grass is judged
		set_position(ctx.target.ui_width() - panel().width - window_margin, window_margin);
		sync_from_look();
	}

	void grass_look_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		if (m_name_box)
		{
			m_name_box->update(step_seconds);
		}
	}

	void grass_look_dialog::on_press_outside()
	{
		if (m_name_box)
		{
			m_name_box->set_active(false);
		}
	}

	// ----------------------------------------------------------------- the look

	nlohmann::json* grass_look_dialog::block_of(look_block which, bool create)
	{
		if (m_host.presets == nullptr)
		{
			return nullptr;
		}
		nlohmann::json& live = m_host.presets->live();
		if (!live.is_object())
		{
			return nullptr;
		}
		if (which == look_block::pass)
		{
			auto passes = live.find(passes_key);
			if (passes == live.end() || !passes->is_array() || m_pass >= passes->size() || !(*passes)[m_pass].is_object())
			{
				return nullptr; // passes are the painter's to add
			}
			return &(*passes)[m_pass];
		}
		const std::string_view key = which == look_block::globals ? globals_key
		                             : which == look_block::high   ? high_key
		                                                           : variation_key;
		auto found = live.find(key);
		if (found == live.end() || !found->is_object())
		{
			if (!create)
			{
				return nullptr;
			}
			live[std::string(key)] = nlohmann::json::object(); // a look exported before the block existed
			found = live.find(key);
		}
		return &*found;
	}

	double grass_look_dialog::value_of(const field& entry)
	{
		const nlohmann::json* owner = block_of(entry.block, false);
		if (owner == nullptr)
		{
			return entry.fallback;
		}
		const auto found = owner->find(entry.key);
		return found != owner->end() && found->is_number() ? found->get<double>() : entry.fallback;
	}

	void grass_look_dialog::write_field(std::size_t index, float value)
	{
		const field& entry = fields[index];
		nlohmann::json* owner = block_of(entry.block, true);
		if (owner == nullptr)
		{
			return;
		}
		// the step's decimals, so the file holds 0.35 and never 0.34999999
		const double scale = std::pow(decimal_base, entry.decimals);
		(*owner)[std::string(entry.key)] = std::round(static_cast<double>(value) * scale) / scale;
		edited(!entry.frame_only);
	}

	bool grass_look_dialog::pass_flag_value(std::string_view key, bool fallback)
	{
		const nlohmann::json* owner = block_of(look_block::pass, false);
		if (owner == nullptr)
		{
			return fallback;
		}
		const auto found = owner->find(key);
		return found != owner->end() && found->is_boolean() ? found->get<bool>() : fallback;
	}

	void grass_look_dialog::write_pass(std::string_view key, nlohmann::json value)
	{
		nlohmann::json* owner = block_of(look_block::pass, false);
		if (owner == nullptr)
		{
			return;
		}
		(*owner)[std::string(key)] = std::move(value);
		edited(true); // every switch and choice changes what the bake grows
	}

	void grass_look_dialog::edited(bool rebake)
	{
		if (m_host.presets != nullptr)
		{
			m_host.presets->mark_edited();
		}
		m_message.clear();
		if (m_host.on_look)
		{
			m_host.on_look(rebake);
		}
	}

	void grass_look_dialog::reset_variation()
	{
		if (m_host.presets == nullptr)
		{
			return;
		}
		m_host.presets->live()[std::string(variation_key)] = variation_defaults();
		sync_from_look();
		edited(true);
	}

	void grass_look_dialog::sync_pass_controls()
	{
		std::vector<std::string> names;
		if (m_host.presets != nullptr)
		{
			const nlohmann::json& live = m_host.presets->live();
			const auto passes = live.is_object() ? live.find(passes_key) : live.end();
			if (live.is_object() && passes != live.end() && passes->is_array())
			{
				for (const nlohmann::json& pass : *passes)
				{
					const std::string name = pass.is_object() ? pass.value(std::string(pass_name_key), std::string()) : "";
					// the painter's two passes have labels; another is shown by its raw name
					names.push_back(name == pass_name_normal  ? std::string(lang::get("grass_look.pass_normal"))
					                : name == pass_name_dense ? std::string(lang::get("grass_look.pass_dense"))
					                                          : name);
				}
			}
		}
		if (names != m_pass_picker.options())
		{
			m_pass_picker.set_options(names);
		}
		m_pass = names.empty() ? 0 : std::min(m_pass, names.size() - 1);
		m_pass_picker.set_selected(static_cast<int>(m_pass));
		for (std::size_t index = 0; index < fields.size(); ++index)
		{
			if (fields[index].block == look_block::pass)
			{
				m_sliders[index].set_value(static_cast<float>(value_of(fields[index])));
			}
		}
		for (std::size_t flag = 0; flag < pass_flags.size(); ++flag)
		{
			m_flags[flag].set_value(pass_flag_value(pass_flags[flag].key, pass_flags[flag].fallback));
		}
		const nlohmann::json* pass = block_of(look_block::pass, false);
		const auto choice = [pass](std::string_view key, std::string_view fallback)
		{
			if (pass == nullptr)
			{
				return std::string(fallback);
			}
			const auto found = pass->find(key);
			return found != pass->end() && found->is_string() ? found->get<std::string>() : std::string(fallback);
		};
		m_mask.set_selected(index_of(mask_values, choice(pass_mask_key, mask_values[0])));
		m_bald_mode.set_selected(index_of(bald_mode_values, choice(pass_bald_mode_key, bald_mode_values[0])));
	}

	void grass_look_dialog::sync_preset_list()
	{
		std::vector<std::string> names;
		std::optional<std::size_t> active;
		if (m_host.presets != nullptr)
		{
			for (const grass_look_presets::preset& entry : m_host.presets->presets())
			{
				names.push_back(entry.name); // authored here or in the painter: shown as written
			}
			active = m_host.presets->active();
		}
		if (names.empty())
		{
			names.emplace_back(lang::get("grass_look.archive_preset"));
		}
		m_preset_list.set_options(std::move(names));
		m_preset_list.set_selected(static_cast<int>(active.value_or(0)));
		m_preset_list.set_enabled(active.has_value());
	}

	void grass_look_dialog::sync_from_look()
	{
		sync_preset_list();
		for (std::size_t index = 0; index < fields.size(); ++index)
		{
			m_sliders[index].set_value(static_cast<float>(value_of(fields[index])));
		}
		sync_pass_controls();
	}

	// ----------------------------------------------------------------- presets

	void grass_look_dialog::log_write_failure(grass_look_presets::save_result result, const std::string& detail)
	{
		if (result == grass_look_presets::save_result::write_failed)
		{
			hb::log::warning("grass look: save failed: {}", detail);
		}
	}

	void grass_look_dialog::say_result(grass_look_presets::save_result result, std::string_view name)
	{
		using save_result = grass_look_presets::save_result;
		switch (result)
		{
		case save_result::saved:
			m_message = lang::format("grass_look.status_saved", {name});
			m_external = false;
			break;
		case save_result::conflict:
			m_message = lang::localized("grass_look.status_conflict");
			m_external = false;
			break;
		case save_result::unreadable:
			m_message = lang::localized("grass_look.status_unreadable");
			break;
		case save_result::bad_name:
			m_message = lang::format("grass_look.status_name_invalid",
			                         {std::to_string(grass_look_presets::name_max_length)});
			break;
		case save_result::no_preset:
			m_message = lang::localized("grass_look.status_no_preset");
			break;
		case save_result::write_failed:
			m_message = lang::format("grass_look.status_write_failed",
			                         {m_host.presets != nullptr ? m_host.presets->file().string() : std::string()});
			break;
		}
		sync_preset_list();
	}

	void grass_look_dialog::save()
	{
		if (m_host.presets == nullptr)
		{
			return;
		}
		grass_look_presets& presets = *m_host.presets;
		std::size_t number = presets.presets().size() + 1;
		std::string fallback = lang::format("grass_look.preset_default", {std::to_string(number)});
		while (presets.name_taken(fallback))
		{
			fallback = lang::format("grass_look.preset_default", {std::to_string(++number)});
		}
		std::string detail;
		const grass_look_presets::save_result result = presets.save(fallback, detail);
		log_write_failure(result, detail);
		const std::optional<std::size_t> active = presets.active();
		say_result(result,
		           active.has_value() ? std::string_view(presets.presets()[*active].name) : std::string_view(fallback));
	}

	void grass_look_dialog::begin_save_as()
	{
		if (m_host.presets == nullptr || !m_name_box)
		{
			return;
		}
		std::size_t number = m_host.presets->presets().size() + 1;
		std::string name = lang::format("grass_look.preset_default", {std::to_string(number)});
		while (m_host.presets->name_taken(name))
		{
			name = lang::format("grass_look.preset_default", {std::to_string(++number)});
		}
		m_name_box->set_value(std::move(name));
		m_name_box->set_active(true);
		m_naming = true;
	}

	void grass_look_dialog::confirm_save_as()
	{
		if (m_host.presets == nullptr || !m_name_box)
		{
			return;
		}
		const std::string name = m_name_box->get_value();
		if (name.empty())
		{
			m_message = lang::localized("grass_look.status_name_empty");
			return;
		}
		if (m_host.presets->name_taken(name))
		{
			m_message = lang::localized("grass_look.status_name_taken");
			return;
		}
		std::string detail;
		const grass_look_presets::save_result result = m_host.presets->save_as(name, detail);
		log_write_failure(result, detail);
		say_result(result, name);
		if (result == grass_look_presets::save_result::saved || result == grass_look_presets::save_result::conflict)
		{
			cancel_save_as();
		}
	}

	void grass_look_dialog::cancel_save_as()
	{
		m_naming = false;
		if (m_name_box)
		{
			m_name_box->set_active(false);
		}
	}

	void grass_look_dialog::pick_preset(std::size_t index)
	{
		if (m_host.presets == nullptr)
		{
			return;
		}
		std::string detail;
		const grass_look_presets::save_result result = m_host.presets->pick(index, detail);
		log_write_failure(result, detail);
		if (result == grass_look_presets::save_result::saved)
		{
			m_message.clear();
			m_external = false;
			sync_from_look();
			if (m_host.on_look)
			{
				m_host.on_look(true);
			}
			return;
		}
		say_result(result, {});
	}

	void grass_look_dialog::revert()
	{
		if (m_host.presets == nullptr)
		{
			return;
		}
		m_host.presets->revert();
		m_message.clear();
		sync_from_look();
		if (m_host.on_look)
		{
			m_host.on_look(true);
		}
	}

	void grass_look_dialog::reset_to_archive()
	{
		if (m_host.presets == nullptr)
		{
			return;
		}
		m_host.presets->reset_to_archive();
		m_message.clear();
		sync_from_look();
		if (m_host.on_look)
		{
			m_host.on_look(true);
		}
	}

	void grass_look_dialog::reload()
	{
		if (m_host.presets == nullptr)
		{
			return;
		}
		if (!m_host.presets->reload())
		{
			m_external = false; // the unreadable line takes over
			return;
		}
		m_external = false;
		revert();
		m_message = lang::localized("grass_look.status_reloaded");
	}

	void grass_look_dialog::note_external_change(bool reloaded)
	{
		if (reloaded)
		{
			m_external = false;
			sync_from_look();
			m_message = lang::localized("grass_look.status_reloaded");
			return;
		}
		m_external = true;
	}

	const std::string& grass_look_dialog::status_text() const
	{
		if (m_host.presets == nullptr)
		{
			m_status.clear();
			return m_status;
		}
		const grass_look_presets& presets = *m_host.presets;
		status_inputs now{presets.unreadable(), m_external, m_message, m_host.stale_chunks ? m_host.stale_chunks() : 0,
		                  presets.drifted(),    presets.unsaved(), presets.active().has_value()};
		if (m_status_inputs.has_value() && *m_status_inputs == now)
		{
			return m_status;
		}
		if (now.unreadable)
		{
			m_status = lang::localized("grass_look.status_unreadable");
		}
		else if (now.external)
		{
			m_status = lang::localized("grass_look.status_external");
		}
		else if (!now.message.empty())
		{
			m_status = now.message;
		}
		else if (now.stale > 0)
		{
			m_status = lang::format("grass_look.status_rebaking", {std::to_string(now.stale)});
		}
		else if (now.drifted)
		{
			m_status = lang::localized("grass_look.status_drift");
		}
		else if (now.unsaved)
		{
			m_status = lang::localized("grass_look.status_unsaved");
		}
		else
		{
			m_status = lang::localized(now.has_active ? "grass_look.status_clean" : "grass_look.status_archive");
		}
		m_status_inputs = std::move(now);
		return m_status;
	}

	// ----------------------------------------------------------------- the rows

	settings_row_fonts grass_look_dialog::row_fonts(screen_context& ctx) const
	{
		return settings_row_fonts{.label = ctx.dialog_font_regular, .icon = ctx.dialog_font_icon,
		                          .segment = ctx.dialog_font_label,
		                          .box = checkbox_font(ctx.fonts, window_scale(ctx))};
	}

	settings_row_view grass_look_dialog::view_of(const row& entry, screen_context& ctx)
	{
		settings_row_view view{.label = lang::get(entry.label), .section = entry.section};
		switch (entry.kind)
		{
		case row_kind::slider:
			view.sld = &m_sliders[entry.index];
			break;
		case row_kind::pass_picker:
			view.seg = &m_pass_picker;
			break;
		case row_kind::pass_toggle:
			view.tog = &m_flags[entry.index];
			break;
		case row_kind::pass_mask:
			view.seg = &m_mask;
			break;
		case row_kind::pass_bald_mode:
			view.seg = &m_bald_mode;
			break;
		case row_kind::reset_variation:
			view.button = &m_reset_variation;
			view.button_label = lang::get("grass_look.reset_variation");
			view.button_sheet = &ctx.ui_widgets[ui_widgets::buttons];
			break;
		}
		return view;
	}

	int grass_look_dialog::page_content_height(int page) const
	{
		return m_page_h[static_cast<std::size_t>(std::clamp(page, 0, static_cast<int>(page_count) - 1))];
	}

	void grass_look_dialog::layout_rows(int page, const rect& area, int top_y, screen_context& ctx)
	{
		const std::vector<row>& rows = rows_of(page);
		settings_row_painter& painter = m_painters[static_cast<std::size_t>(page)];
		const settings_row_fonts fonts = row_fonts(ctx);
		painter.bind_rows(&rows, rows.size());
		section_band_walk walk = painter.walk(top_y);
		for (std::size_t index = 0; index < rows.size(); ++index)
		{
			const section_band_walk::placement at = walk.next(rows[index].section);
			painter.layout_row(index, view_of(rows[index], ctx), fonts, area, at, control_w);
		}
	}

	void grass_look_dialog::layout_page(int page, const rect& area, int top_y, screen_context& ctx)
	{
		m_layout_top = top_y;
		layout_rows(page, area, top_y, ctx);
	}

	void grass_look_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
	{
		const std::vector<row>& rows = rows_of(page);
		settings_row_painter& painter = m_painters[static_cast<std::size_t>(page)];
		const settings_row_fonts fonts = row_fonts(ctx);
		sprite& scrollbar = ctx.ui_widgets[ui_widgets::scrollbar];
		// layout_page's walk from the same origin, so the headings land in its bands
		painter.bind_rows(&rows, rows.size());
		section_band_walk walk = painter.walk(m_layout_top);
		for (std::size_t index = 0; index < rows.size(); ++index)
		{
			const settings_row_view view = view_of(rows[index], ctx);
			const section_band_walk::placement at = walk.next(view.section);
			if (painter.row_visible(at, area))
			{
				painter.draw_row(target, scrollbar, index, view, fonts, area, at);
			}
		}
	}

	bool grass_look_dialog::handle_page_event(const event& incoming, int page, screen_context& ctx)
	{
		bool consumed = false;
		for (const row& entry : rows_of(page))
		{
			bool changed = false;
			switch (entry.kind)
			{
			case row_kind::slider:
				if (m_sliders[entry.index].handle_event(incoming, changed))
				{
					if (changed)
					{
						write_field(entry.index, m_sliders[entry.index].value());
					}
					consumed = true;
				}
				break;
			case row_kind::pass_picker:
				if (m_pass_picker.handle_event(incoming, changed))
				{
					if (changed)
					{
						m_pass = static_cast<std::size_t>(std::max(m_pass_picker.selected(), 0));
						sync_pass_controls();
					}
					consumed = true;
				}
				break;
			case row_kind::pass_toggle:
				if (m_flags[entry.index].handle_event(incoming, changed))
				{
					if (changed)
					{
						write_pass(pass_flags[entry.index].key, m_flags[entry.index].value());
					}
					consumed = true;
				}
				break;
			case row_kind::pass_mask:
				if (m_mask.handle_event(incoming, changed))
				{
					if (changed)
					{
						write_pass(pass_mask_key, std::string(mask_values[static_cast<std::size_t>(m_mask.selected())]));
					}
					consumed = true;
				}
				break;
			case row_kind::pass_bald_mode:
				if (m_bald_mode.handle_event(incoming, changed))
				{
					if (changed)
					{
						write_pass(pass_bald_mode_key,
						           std::string(bald_mode_values[static_cast<std::size_t>(m_bald_mode.selected())]));
					}
					consumed = true;
				}
				break;
			case row_kind::reset_variation:
				consumed = press_kit_button(m_reset_variation, incoming, ctx.audio, *this, &grass_look_dialog::reset_variation) ||
				           consumed;
				break;
			}
			// a move reaches every row (each keeps its own hover); a press or release stops at the one that took it
			if (consumed && incoming.type != event_type::mouse_move)
			{
				return true;
			}
		}
		return consumed;
	}

	void grass_look_dialog::render_page_overlay(renderer& target, int /*page*/, screen_context& ctx)
	{
		m_preset_list.render_popup(target, ctx.dialog_font_label); // last: the open list sits over everything
	}

	bool grass_look_dialog::page_has_open_popup(int /*page*/) const
	{
		return m_preset_list.is_open();
	}

	bool grass_look_dialog::page_is_capturing() const
	{
		// a held thumb keeps the drag when the pointer leaves the panel
		return std::ranges::any_of(m_sliders, [](const slider& control) { return control.dragging(); });
	}

	// ----------------------------------------------------------------- the header: presets

	int grass_look_dialog::page_header_height(int /*page*/) const
	{
		return m_header_h;
	}

	void grass_look_dialog::place_header(const rect& header)
	{
		if (m_naming)
		{
			m_save.unplace();
			m_save_as.unplace();
			m_confirm.place_in_footer(header, footer_edge::right, m_cancel.frame_size().width + kit_button::pair_gap);
			m_cancel.place_in_footer(header, footer_edge::right);
		}
		else
		{
			m_confirm.unplace();
			m_cancel.unplace();
			m_save.place_in_footer(header, footer_edge::right, m_save_as.frame_size().width + kit_button::pair_gap);
			m_save_as.place_in_footer(header, footer_edge::right);
		}
		const kit_button& leftmost = m_naming ? m_confirm : m_save;
		const int left = header.x + footer_band_pad + m_preset_label_w + pad;
		const int right = leftmost.bounds().x - kit_button::pair_gap;
		const rect box{left, header.y + (header.height - dropdown_h) / 2, std::max(right - left, 0), dropdown_h};
		m_preset_list.set_bounds(box);
		if (m_name_box)
		{
			m_name_box->set_bounds(rect{box.x, header.y + (header.height - name_box_h) / 2, box.width, name_box_h});
		}
	}

	void grass_look_dialog::render_page_header(renderer& target, int /*page*/, const rect& header, screen_context& ctx)
	{
		place_header(header);
		draw_footer_text(target, ctx.dialog_font_regular, lang::get("grass_look.preset"), header, footer_edge::left,
		                 ui_colors::gold_label);
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		if (m_naming)
		{
			m_name_box->render(target);
			m_confirm.render(target, buttons, ctx.dialog_button_faces(), lang::get("grass_look.confirm"));
			m_cancel.render(target, buttons, ctx.dialog_button_faces(), lang::get("grass_look.cancel"));
			return;
		}
		m_preset_list.render_closed(target, ctx.dialog_font_label);
		m_save.render(target, buttons, ctx.dialog_button_faces(), lang::get("grass_look.save"));
		m_save_as.render(target, buttons, ctx.dialog_button_faces(), lang::get("grass_look.save_as"));
	}

	bool grass_look_dialog::handle_page_header_event(const event& incoming, int /*page*/, const rect& header,
	                                                 screen_context& ctx)
	{
		place_header(header);
		if (m_naming)
		{
			if (press_kit_button(m_confirm, incoming, ctx.audio, *this, &grass_look_dialog::confirm_save_as) ||
			    press_kit_button(m_cancel, incoming, ctx.audio, *this, &grass_look_dialog::cancel_save_as))
			{
				return true;
			}
			if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
			    m_name_box->contains(incoming.x, incoming.y))
			{
				m_name_box->set_active(true);
				m_name_box->begin_mouse_selection(incoming.x);
				return true;
			}
			if (m_name_box->is_active())
			{
				if (incoming.type == event_type::key_down && incoming.key == key_code::enter)
				{
					confirm_save_as();
					return true;
				}
				if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
				{
					cancel_save_as();
					return true;
				}
				m_name_box->handle_event(incoming);
				return is_mouse_event(incoming) || incoming.type == event_type::key_down ||
				       incoming.type == event_type::key_up || incoming.type == event_type::text_input;
			}
			return false;
		}
		bool picked = false;
		if (m_preset_list.handle_event(incoming, picked))
		{
			if (picked && m_host.presets != nullptr)
			{
				const auto chosen = static_cast<std::size_t>(std::max(m_preset_list.selected(), 0));
				if (m_host.presets->unsaved() && m_host.on_discard_request)
				{
					// the list shows the saved pick until the owner's prompt answers
					m_preset_list.set_selected(static_cast<int>(m_host.presets->active().value_or(0)));
					m_host.on_discard_request(chosen);
				}
				else
				{
					pick_preset(chosen);
				}
			}
			return true;
		}
		return press_kit_button(m_save, incoming, ctx.audio, *this, &grass_look_dialog::save) ||
		       press_kit_button(m_save_as, incoming, ctx.audio, *this, &grass_look_dialog::begin_save_as);
	}

	// ----------------------------------------------------------------- the footer: status and recovery

	int grass_look_dialog::page_footer_height(int /*page*/) const
	{
		return m_footer_h;
	}

	void grass_look_dialog::place_footer(const rect& footer)
	{
		const int band_h = footer_band_height(m_revert.frame_size().height);
		const rect band{footer.x, footer.y + footer.height - band_h, footer.width, band_h};
		m_revert.place_in_footer(band, footer_edge::left);
		m_reset_archive.place_in_footer(band, footer_edge::left, m_revert.frame_size().width + kit_button::pair_gap);
		if (m_external)
		{
			m_reload.place_in_footer(band, footer_edge::right);
		}
		else
		{
			m_reload.unplace();
		}
		const bool editable = m_host.presets != nullptr && !m_host.presets->unreadable();
		m_save.set_enabled(editable);
		m_save_as.set_enabled(editable);
		m_preset_list.set_enabled(editable && m_host.presets->active().has_value());
	}

	void grass_look_dialog::render_page_footer(renderer& target, int /*page*/, const rect& footer, screen_context& ctx)
	{
		place_footer(footer);
		draw_footer_rule(target, footer);
		font& label = ctx.dialog_font_label;
		label.draw_text_centered(target, status_text(), footer.x, footer.width, footer.y + footer_band_pad,
		                         ui_colors::panel_hint);
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_revert.render(target, buttons, ctx.dialog_button_faces(), lang::get("grass_look.revert"));
		m_reset_archive.render(target, buttons, ctx.dialog_button_faces(), lang::get("grass_look.reset_archive"));
		if (m_external)
		{
			m_reload.render(target, buttons, ctx.dialog_button_faces(), lang::get("grass_look.reload"));
		}
	}

	bool grass_look_dialog::handle_page_footer_event(const event& incoming, int /*page*/, const rect& footer,
	                                                 screen_context& ctx)
	{
		place_footer(footer);
		return press_kit_button(m_revert, incoming, ctx.audio, *this, &grass_look_dialog::revert) ||
		       press_kit_button(m_reset_archive, incoming, ctx.audio, *this, &grass_look_dialog::reset_to_archive) ||
		       (m_external && press_kit_button(m_reload, incoming, ctx.audio, *this, &grass_look_dialog::reload));
	}

	void grass_look_dialog::cancel_page_press()
	{
		for (slider& control : m_sliders)
		{
			control.cancel_press();
		}
		for (toggle& control : m_flags)
		{
			control.cancel_press();
		}
		m_preset_list.close();
		m_reset_variation.cancel_press();
		m_save.cancel_press();
		m_save_as.cancel_press();
		m_confirm.cancel_press();
		m_cancel.cancel_press();
		m_revert.cancel_press();
		m_reset_archive.cancel_press();
		m_reload.cancel_press();
	}

	void grass_look_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		const int page = active_page();
		const rect viewport = agent_scroll_viewport(ctx);
		for (const row& entry : rows_of(page))
		{
			const std::string_view label = lang::get(entry.label);
			switch (entry.kind)
			{
			case row_kind::slider:
				report_slider(out, std::string(fields[entry.index].key), label, m_sliders[entry.index], viewport);
				break;
			case row_kind::pass_picker:
				report_segmented(out, "pass", m_pass_picker, viewport);
				break;
			case row_kind::pass_toggle:
				report_toggle(out, std::string(pass_flags[entry.index].key), label, m_flags[entry.index], viewport);
				break;
			case row_kind::pass_mask:
				report_segmented(out, "mask", m_mask, viewport);
				break;
			case row_kind::pass_bald_mode:
				report_segmented(out, "bald_mode", m_bald_mode, viewport);
				break;
			case row_kind::reset_variation:
				add_widget(out, "reset_variation", widget_kind::button, lang::get("grass_look.reset_variation"),
				           m_reset_variation.bounds());
				clip_widget_to(out.back(), viewport);
				break;
			}
		}
		const rect header = agent_header_rect(ctx);
		place_header(header);
		if (m_naming)
		{
			add_widget_value(out, "name", widget_kind::text_field, lang::get("grass_look.preset"), m_name_box->bounds(),
			                 m_name_box->get_value());
			add_widget(out, "confirm", widget_kind::button, lang::get("grass_look.confirm"), m_confirm.bounds());
			add_widget(out, "cancel", widget_kind::button, lang::get("grass_look.cancel"), m_cancel.bounds());
		}
		else
		{
			report_dropdown(out, "preset", lang::get("grass_look.preset"), m_preset_list, header);
			add_widget(out, "save", widget_kind::button, lang::get("grass_look.save"), m_save.bounds(), m_save.enabled());
			add_widget(out, "save_as", widget_kind::button, lang::get("grass_look.save_as"), m_save_as.bounds(),
			           m_save_as.enabled());
		}
		const rect footer = agent_footer_rect(ctx);
		place_footer(footer);
		add_widget(out, "revert", widget_kind::button, lang::get("grass_look.revert"), m_revert.bounds());
		add_widget(out, "reset_archive", widget_kind::button, lang::get("grass_look.reset_archive"),
		           m_reset_archive.bounds());
		if (m_external)
		{
			add_widget(out, "reload", widget_kind::button, lang::get("grass_look.reload"), m_reload.bounds());
		}
	}

} // namespace hb::client

#endif
