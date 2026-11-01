#include "shared/util/config.h"

#include "shared/util/file_source.h"
#include "shared/util/hash.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <system_error>

namespace hb::shared::config
{

	bool write_text_atomic(const std::filesystem::path& file, std::string_view text, std::string& error,
	                       std::string_view scratch_suffix)
	{
		std::filesystem::path scratch_path = file;
		scratch_path += scratch_suffix; // beside the target, so the rename stays on one volume
		std::error_code ignored;
		{
			std::ofstream stream(scratch_path, std::ios::binary | std::ios::trunc);
			if (!stream)
			{
				error = "cannot open " + scratch_path.string();
				return false;
			}
			stream.write(text.data(), static_cast<std::streamsize>(text.size()));
			stream.close();
			if (!stream)
			{
				error = "write failed for " + scratch_path.string();
				std::filesystem::remove(scratch_path, ignored);
				return false;
			}
		}
		std::error_code file_error;
		std::filesystem::rename(scratch_path, file, file_error);
		if (file_error)
		{
			error = "cannot replace " + file.string();
			std::filesystem::remove(scratch_path, ignored); // no leftover scratch
			return false;
		}
		return true;
	}

	nlohmann::json load_or_create(const std::filesystem::path& config_file, const nlohmann::json& defaults)
	{
		if (!std::filesystem::exists(config_file))
		{
			std::ofstream out(config_file, std::ios::binary);
			out << dump_authored_json(defaults) << '\n';
			if (out.fail())
			{
				log::error("could not write default config: {}", config_file.string());
			}
			else
			{
				log::info("default config written: {}", config_file.string());
			}
			return defaults;
		}

		std::ifstream in(config_file);
		try
		{
			// allow_exceptions=true, ignore_comments=true
			nlohmann::json loaded = nlohmann::json::parse(in, nullptr, true, true);

			// fill any missing keys from defaults so new options arrive without breakage
			nlohmann::json merged = defaults;
			merged.merge_patch(loaded);
			log::info("config loaded: {}", config_file.filename().string());
			return merged;
		}
		catch (const std::exception& error)
		{
			log::error("config parse failed ({}): {} - using defaults", config_file.string(), error.what());
			return defaults;
		}
	}

	// The table's text helpers: free functions no other file calls.
	namespace
	{

		[[nodiscard]] bool has_low(const key_spec& spec)
		{
			return spec.low > -no_bound;
		}

		[[nodiscard]] bool has_high(const key_spec& spec)
		{
			return spec.high < no_bound;
		}

		// A bound as a person writes it: 100000, not 1e+05.
		[[nodiscard]] std::string bound_text(double bound)
		{
			return bound == std::floor(bound) ? std::format("{:.0f}", bound) : std::format("{}", bound);
		}

		// "0 to 1", "above 0", "1 or more", "up to 5"; empty when the key has no bound.
		[[nodiscard]] std::string range_text(const key_spec& spec)
		{
			const std::string low = has_low(spec) ? bound_text(spec.low) : std::string{};
			const std::string high = has_high(spec) ? bound_text(spec.high) : std::string{};
			if (has_low(spec) && has_high(spec))
			{
				return spec.low_exclusive ? std::format("above {}, up to {}", low, high)
				                          : std::format("{} to {}", low, high);
			}
			if (has_low(spec))
			{
				return spec.low_exclusive ? std::format("above {}", low) : std::format("{} or more", low);
			}
			if (has_high(spec))
			{
				return std::format("up to {}", high);
			}
			return {};
		}

		// Why `number` is outside the key's range; empty when it is inside.
		[[nodiscard]] std::string range_fault(const key_spec& spec, double number)
		{
			if (!std::isfinite(number))
			{
				return "is not a finite number";
			}
			const bool below = spec.low_exclusive ? number <= spec.low : number < spec.low;
			if (has_low(spec) && below)
			{
				return std::format("is outside the range ({})", range_text(spec));
			}
			if (has_high(spec) && number > spec.high)
			{
				return std::format("is outside the range ({})", range_text(spec));
			}
			return {};
		}

		[[nodiscard]] std::vector<std::string> split_path(std::string_view path, char separator)
		{
			std::vector<std::string> parts;
			std::size_t start = 0;
			while (start <= path.size())
			{
				const std::size_t end = path.find(separator, start);
				if (end == std::string_view::npos)
				{
					parts.emplace_back(path.substr(start));
					break;
				}
				parts.emplace_back(path.substr(start, end - start));
				start = end + 1;
			}
			return parts;
		}

		[[nodiscard]] std::optional<std::string> read_bytes(const std::filesystem::path& file)
		{
			return hb::shared::util::file_source::read_text(file); // the host's archive first, then the disk (HB-0568)
		}

	} // namespace

	key_table::key_table(std::vector<key_spec> keys, std::vector<block_note> notes)
		: m_keys(std::move(keys)), m_notes(std::move(notes))
	{
		for (const key_spec& spec : m_keys)
		{
			node* at = &m_root;
			std::string walked;
			for (const std::string& part : split_path(spec.path, path_separator))
			{
				walked = walked.empty() ? part : walked + path_separator + part;
				const auto found = std::find_if(at->children.begin(), at->children.end(),
				                                [&part](const node& child) { return child.name == part; });
				if (found != at->children.end())
				{
					at = &*found;
					continue;
				}
				node fresh;
				fresh.name = part;
				fresh.path = walked;
				at->children.push_back(std::move(fresh));
				at = &at->children.back();
			}
			at->spec = &spec;
		}
	}

	const key_spec* key_table::find(std::string_view path) const
	{
		const auto found =
			std::find_if(m_keys.begin(), m_keys.end(), [path](const key_spec& spec) { return spec.path == path; });
		return found != m_keys.end() ? &*found : nullptr;
	}

	bool key_table::is_block_prefix(std::string_view path) const
	{
		return std::any_of(m_keys.begin(), m_keys.end(),
		                   [path](const key_spec& spec)
		                   {
			                   return spec.path.size() > path.size() && spec.path.starts_with(path) &&
			                          spec.path[path.size()] == path_separator;
		                   });
	}

	const std::string* key_table::note_of(std::string_view path) const
	{
		const auto found =
			std::find_if(m_notes.begin(), m_notes.end(), [path](const block_note& note) { return note.path == path; });
		return found != m_notes.end() ? &found->text : nullptr;
	}

	nlohmann::json key_table::defaults() const
	{
		nlohmann::json document = nlohmann::json::object();
		for (const key_spec& spec : m_keys)
		{
			// a key with no default (a channel that writes no credentials, a test-only block) is left out
			if (!spec.fallback.is_null())
			{
				set_value(document, spec.path, spec.fallback);
			}
		}
		return document;
	}

	const nlohmann::json* key_table::value_at(const nlohmann::json& document, std::string_view path)
	{
		const nlohmann::json* at = &document;
		for (const std::string& part : split_path(path, path_separator))
		{
			if (!at->is_object())
			{
				return nullptr;
			}
			const auto found = at->find(part);
			if (found == at->end())
			{
				return nullptr;
			}
			at = &*found;
		}
		return at;
	}

	void key_table::set_value(nlohmann::json& document, std::string_view path, const nlohmann::json& value)
	{
		nlohmann::json* at = &document;
		for (const std::string& part : split_path(path, path_separator))
		{
			if (!at->is_object())
			{
				*at = nlohmann::json::object();
			}
			at = &(*at)[part];
		}
		*at = value;
	}

	std::string key_table::reload_tag(const key_spec& spec)
	{
		switch (spec.reload)
		{
		case reload_class::live:
			return "[live]";
		case reload_class::new_only:
			return std::format("[applies to new only: {}]", spec.new_scope);
		case reload_class::restart:
			return "[needs a restart]";
		}
		return {};
	}

	std::string key_table::comment_of(const key_spec& spec)
	{
		std::string text = spec.description;
		if (!spec.unit.empty())
		{
			text += std::format(" Unit: {}.", spec.unit);
		}
		const std::string range = range_text(spec);
		if (!range.empty())
		{
			text += std::format(" Range: {}.", range);
		}
		if (spec.kind == value_kind::number_map && !spec.map_terms.empty())
		{
			std::string terms;
			for (const std::string& term : spec.map_terms)
			{
				terms += terms.empty() ? term : " " + term;
			}
			text += std::format(" Terms: {}.", terms);
		}
		return text + " " + reload_tag(spec);
	}

	void key_table::write_node(const node& item, const key_table& table, int depth, bool last, std::string& out)
	{
		const std::string indent(static_cast<std::size_t>(depth) * json_indent_width, json_indent_char);
		const std::string_view comma = last ? "" : ",";
		if (item.spec != nullptr)
		{
			out += std::format("{}// {}\n{}\"{}\": {}{}\n", indent, comment_of(*item.spec), indent, item.name,
			                   item.spec->fallback.dump(), comma);
			return;
		}
		if (const std::string* note = table.note_of(item.path); note != nullptr)
		{
			out += std::format("{}// {}\n", indent, *note);
		}
		// only the children the file carries
		std::vector<const node*> written;
		for (const node& child : item.children)
		{
			if (child.spec == nullptr || (child.spec->in_template && !child.spec->fallback.is_null()))
			{
				written.push_back(&child);
			}
		}
		out += std::format("{}\"{}\": {{\n", indent, item.name);
		for (std::size_t i = 0; i < written.size(); ++i)
		{
			write_node(*written[i], table, depth + 1, i + 1 == written.size(), out);
		}
		out += std::format("{}}}{}\n", indent, comma);
	}

	std::string key_table::commented_template(std::span<const std::string> header) const
	{
		std::string out;
		for (const std::string& line : header)
		{
			out += std::format("// {}\n", line);
		}
		std::vector<const node*> written;
		for (const node& child : m_root.children)
		{
			if (child.spec == nullptr || (child.spec->in_template && !child.spec->fallback.is_null()))
			{
				written.push_back(&child);
			}
		}
		out += "{\n";
		for (std::size_t i = 0; i < written.size(); ++i)
		{
			write_node(*written[i], *this, 1, i + 1 == written.size(), out);
		}
		out += "}\n";
		return out;
	}

	void key_table::check_value(const key_spec& spec, const nlohmann::json& value, std::string_view source,
	                            std::vector<std::string>& faults) const
	{
		const auto fault = [&](std::string_view what)
		{
			faults.push_back(
				std::format("{}: '{}' {} (got {})", source, spec.path, what, key_table::shown_value(spec, value)));
		};
		const auto check_number = [&](const nlohmann::json& number, std::string_view what)
		{
			const std::string_view gap = what.empty() ? "" : " ";
			if (!number.is_number())
			{
				fault(std::format("{}{}must be a number", what, gap));
				return;
			}
			const std::string why = range_fault(spec, number.get<double>());
			if (!why.empty())
			{
				fault(std::format("{}{}{}", what, gap, why));
			}
		};
		switch (spec.kind)
		{
		case value_kind::boolean:
			if (!value.is_boolean())
			{
				fault("must be true or false");
			}
			break;
		case value_kind::integer:
			if (!value.is_number_integer())
			{
				fault("must be a whole number");
				break;
			}
			check_number(value, {});
			break;
		case value_kind::number:
			check_number(value, {});
			break;
		case value_kind::text:
			if (!value.is_string())
			{
				fault("must be text in quotes");
			}
			break;
		case value_kind::number_map:
			if (!value.is_object() || value.empty())
			{
				fault("must be an object of name: number pairs");
				break;
			}
			for (auto it = value.begin(); it != value.end(); ++it)
			{
				const bool known = spec.map_terms.empty() ||
				                   std::find(spec.map_terms.begin(), spec.map_terms.end(), it.key()) !=
				                       spec.map_terms.end();
				if (!known)
				{
					fault(std::format("has the unknown term '{}'", it.key()));
					continue;
				}
				check_number(it.value(), std::format("term '{}'", it.key()));
			}
			break;
		case value_kind::number_list:
			if (!value.is_array() || value.size() != spec.list_size)
			{
				fault(std::format("must be a list of {} numbers", spec.list_size));
				break;
			}
			for (std::size_t i = 0; i < value.size(); ++i)
			{
				check_number(value[i], std::format("entry {}", i + 1));
			}
			break;
		case value_kind::block:
			if (!value.is_object())
			{
				fault("must be an object");
			}
			break;
		}
	}

	void key_table::check_object(const nlohmann::json& object, const std::string& prefix, std::string_view source,
	                             std::vector<std::string>& faults, std::vector<std::string>& unknown) const
	{
		for (auto it = object.begin(); it != object.end(); ++it)
		{
			const std::string path = prefix + it.key();
			if (const key_spec* spec = find(path); spec != nullptr)
			{
				check_value(*spec, it.value(), source, faults);
			}
			else if (is_block_prefix(path))
			{
				if (!it.value().is_object())
				{
					// the type only: a block's value may be a whole connection string
					faults.push_back(
						std::format("{}: '{}' must be an object (got a {})", source, path, it.value().type_name()));
					continue;
				}
				check_object(it.value(), path + path_separator, source, faults, unknown);
			}
			else
			{
				unknown.push_back(std::format("{}: unknown key '{}' - nothing reads it, check the spelling and nesting",
				                              source, path));
			}
		}
	}

	void key_table::check(const nlohmann::json& document, std::string_view source, std::vector<std::string>& faults,
	                      std::vector<std::string>& unknown) const
	{
		if (!document.is_object())
		{
			faults.push_back(std::format("{}: the file must hold one object", source));
			return;
		}
		check_object(document, std::string{}, source, faults, unknown);
	}

	void key_table::overlay_object(nlohmann::json& base, const nlohmann::json& patch, const std::string& prefix) const
	{
		if (!base.is_object())
		{
			base = nlohmann::json::object();
		}
		for (auto it = patch.begin(); it != patch.end(); ++it)
		{
			const std::string path = prefix + it.key();
			const key_spec* spec = find(path);
			const bool merges = it.value().is_object() &&
			                    (spec == nullptr ? is_block_prefix(path) : spec->kind == value_kind::block);
			if (merges)
			{
				overlay_object(base[it.key()], it.value(), path + path_separator);
			}
			else
			{
				base[it.key()] = it.value();
			}
		}
	}

	void key_table::overlay(nlohmann::json& base, const nlohmann::json& patch) const
	{
		if (patch.is_object())
		{
			overlay_object(base, patch, std::string{});
		}
	}

	std::vector<key_change> key_table::diff(const nlohmann::json& before, const nlohmann::json& after) const
	{
		std::vector<key_change> changes;
		for (const key_spec& spec : m_keys)
		{
			const nlohmann::json* old_value = value_at(before, spec.path);
			const nlohmann::json* new_value = value_at(after, spec.path);
			const nlohmann::json old_json = old_value != nullptr ? *old_value : nlohmann::json{};
			const nlohmann::json new_json = new_value != nullptr ? *new_value : nlohmann::json{};
			if (old_json != new_json)
			{
				changes.push_back(key_change{&spec, old_json, new_json});
			}
		}
		return changes;
	}

	candidate load_candidate(const key_table& table, std::span<const std::filesystem::path> files)
	{
		candidate result;
		result.document = table.defaults();
		result.content_hash = hb::shared::util::fnv1a_64_standard_offset_basis;
		bool base = true;
		for (const std::filesystem::path& file : files)
		{
			const bool required = base;
			base = false;
			const std::string name = file.filename().string();
			const std::optional<std::string> bytes = read_bytes(file);
			if (!bytes.has_value())
			{
				// an absent file hashes as its name, so a file appearing or going is a change
				result.content_hash = hb::shared::util::fnv1a_64(name, result.content_hash);
				if (required)
				{
					result.faults.push_back(std::format("{}: the file is missing or cannot be read", name));
				}
				continue;
			}
			result.content_hash = hb::shared::util::fnv1a_64(*bytes, result.content_hash);
			result.files.push_back(name);
			nlohmann::json parsed;
			try
			{
				// allow_exceptions=true, ignore_comments=true
				parsed = nlohmann::json::parse(*bytes, nullptr, true, true);
			}
			catch (const std::exception& error)
			{
				result.faults.push_back(std::format("{}: not valid JSON - {}", name, error.what()));
				continue;
			}
			const std::size_t faults_before = result.faults.size();
			table.check(parsed, name, result.faults, result.unknown);
			if (result.faults.size() == faults_before)
			{
				table.overlay(result.document, parsed);
			}
		}
		return result;
	}

	bool write_template(const key_table& table, const std::filesystem::path& file,
	                    std::span<const std::string> header)
	{
		std::ofstream out(file, std::ios::binary);
		out << table.commented_template(header);
		out.flush();
		if (out.fail())
		{
			log::error("could not write the config template: {}", file.string());
			return false;
		}
		log::info("config template written: {}", file.string());
		return true;
	}

	std::filesystem::path local_override_of(const std::filesystem::path& base)
	{
		std::filesystem::path local = base;
		local.replace_extension();
		local += ".local";
		local += base.extension();
		return local;
	}

	std::string key_table::shown_value(const key_spec& spec, const nlohmann::json& value)
	{
		if (spec.secret)
		{
			return std::string(secret_placeholder);
		}
		if (value.is_null())
		{
			return std::string(unset_text);
		}
		return value.dump();
	}

	std::vector<std::string> override_lines(const key_table& table, const nlohmann::json& base_document,
	                                        const nlohmann::json& merged_document, std::string_view override_name)
	{
		std::vector<std::string> lines;
		for (const key_change& change : table.diff(base_document, merged_document))
		{
			lines.push_back(std::format("config: {} sets {} = {} (the base file says {})", override_name,
			                            change.spec->path, key_table::shown_value(*change.spec, change.after),
			                            key_table::shown_value(*change.spec, change.before)));
		}
		return lines;
	}

	std::optional<candidate> load_at_boot(const key_table& table, const std::filesystem::path& base,
	                                      const std::filesystem::path& local, std::span<const std::string> header)
	{
		if (!hb::shared::util::file_source::exists(base))
		{
			write_template(table, base, header);
		}
		const std::array files = {base, local};
		candidate loaded = load_candidate(table, files);
		for (const std::string& note : loaded.unknown)
		{
			log::warning("config: {}", note);
		}
		if (!loaded.faults.empty())
		{
			for (const std::string& fault : loaded.faults)
			{
				log::error("config REFUSED: {}", fault);
			}
			log::error("config REFUSED: {} fault(s) in the config files - the server will not start on a config it "
			           "cannot read. Fix the file(s) and start it again.",
			           loaded.faults.size());
			return std::nullopt;
		}
		std::string names;
		for (const std::string& name : loaded.files)
		{
			names += names.empty() ? name : " + " + name;
		}
		log::info("config loaded: {}", names);
		// Each key the local override changes is named, so a base file's value is never mistaken for the running one.
		if (loaded.files.size() > 1)
		{
			const std::array base_only = {base};
			const candidate from_base = load_candidate(table, base_only);
			for (const std::string& line :
			     override_lines(table, from_base.document, loaded.document, local.filename().string()))
			{
				log::info("{}", line);
			}
		}
		return loaded;
	}

	file_watch::file_watch(std::vector<std::filesystem::path> files) : m_files(std::move(files))
	{
		m_acted = read_stamps();
	}

	std::vector<file_watch::stamp> file_watch::read_stamps() const
	{
		std::vector<stamp> stamps;
		stamps.reserve(m_files.size());
		for (const std::filesystem::path& file : m_files)
		{
			stamp current;
			std::error_code code;
			current.exists = std::filesystem::exists(file, code);
			if (current.exists)
			{
				const std::filesystem::file_time_type written = std::filesystem::last_write_time(file, code);
				current.write_ticks = code ? 0 : static_cast<std::int64_t>(written.time_since_epoch().count());
				const std::uintmax_t size = std::filesystem::file_size(file, code);
				current.size = code ? 0 : size;
			}
			stamps.push_back(current);
		}
		return stamps;
	}

	bool file_watch::poll()
	{
		std::vector<stamp> now = read_stamps();
		if (now == m_acted)
		{
			m_has_pending = false;
			return false;
		}
		if (m_has_pending && now == m_pending)
		{
			// the same changed stamp on two polls in a row: the save has finished
			m_acted = std::move(now);
			m_has_pending = false;
			return true;
		}
		m_pending = std::move(now);
		m_has_pending = true;
		return false;
	}

#ifdef DEF_CLAUDE_TESTING
	bool self_test_key_table(const std::filesystem::path& scratch_dir)
	{
		hb::shared::util::self_test_checks check;

		constexpr int speed_default = 5;
		constexpr int speed_low = 1;
		constexpr int speed_high = 10;
		constexpr std::size_t weight_count = 2;
		key_spec speed;
		speed.path = "game.speed";
		speed.kind = value_kind::integer;
		speed.fallback = speed_default;
		speed.low = speed_low;
		speed.high = speed_high;
		speed.unit = "tiles";
		speed.description = "How fast.";
		key_spec ratio;
		ratio.path = "game.ratio";
		ratio.kind = value_kind::number;
		ratio.fallback = 0.5;
		ratio.low = 0.0;
		ratio.low_exclusive = true;
		ratio.high = 1.0;
		ratio.reload = reload_class::new_only;
		ratio.new_scope = "new things";
		ratio.description = "A share.";
		key_spec flag;
		flag.path = "game.flag";
		flag.kind = value_kind::boolean;
		flag.fallback = true;
		flag.description = "A switch.";
		key_spec terms;
		terms.path = "game.terms";
		terms.kind = value_kind::number_map;
		terms.fallback = {{"a", 1.0}, {"b", 2.0}};
		terms.low = 0.0;
		terms.map_terms = {"a", "b"};
		terms.description = "A map.";
		key_spec weights;
		weights.path = "game.weights";
		weights.kind = value_kind::number_list;
		weights.fallback = {1.0, 2.0};
		weights.low = 0.0;
		weights.list_size = weight_count;
		weights.description = "A list.";
		key_spec port;
		port.path = "port";
		port.kind = value_kind::integer;
		port.fallback = 100;
		port.reload = reload_class::restart;
		port.description = "The port.";
		key_spec name;
		name.path = "name";
		name.kind = value_kind::text;
		name.fallback = "x";
		name.reload = reload_class::restart;
		name.description = "A name.";
		key_spec link;
		link.path = "link";
		link.kind = value_kind::block;
		link.fallback = {{"host", "h"}, {"port", 1}};
		link.reload = reload_class::restart;
		link.description = "A block.";
		key_spec hidden;
		hidden.path = "hidden";
		hidden.kind = value_kind::integer;
		hidden.description = "No default.";
		const key_table table({speed, ratio, flag, terms, weights, port, name, link, hidden},
		                      {block_note{"game", "The game block."}});

		// DEFAULTS and the written file: every key with a default, each under its comment, and it reads back whole.
		const nlohmann::json defaults = table.defaults();
		check(*key_table::value_at(defaults, "game.speed") == speed_default &&
		          key_table::value_at(defaults, "hidden") == nullptr && key_table::value_at(defaults, "game.nope") == nullptr,
		      "config table: the defaults nest by path and leave out a key that has none");
		const std::array<std::string, 1> header = {"A test file."};
		const std::string written = table.commented_template(header);
		const nlohmann::json reread = nlohmann::json::parse(written, nullptr, true, true);
		check(reread == defaults, "config table: the commented template parses back to exactly the defaults");
		check(written.starts_with("// A test file.\n") &&
		          written.find("// How fast. Unit: tiles. Range: 1 to 10. [live]") != std::string::npos &&
		          written.find("// A share. Range: above 0, up to 1. [applies to new only: new things]") !=
		              std::string::npos &&
		          written.find("// The port. [needs a restart]") != std::string::npos &&
		          written.find("// The game block.") != std::string::npos &&
		          written.find("// A map. Range: 0 or more. Terms: a b. [live]") != std::string::npos,
		      "config table: each comment gives the description, unit, range and how the key reloads");

		check(written.find("  ") == std::string::npos && written.find("\n\n") == std::string::npos &&
		          written.find('\r') == std::string::npos && written.find("\n\t\"") != std::string::npos &&
		          dump_authored_json(defaults).find("  ") == std::string::npos &&
		          dump_authored_json(defaults).find("\n\n") == std::string::npos,
		      "config table: authored JSON indents with tabs, has no blank line and one line ending");

		// CHECKS: one fault per wrong type or out-of-range value, each naming its file and key.
		const auto faults_of = [&table](const nlohmann::json& document)
		{
			std::vector<std::string> faults;
			std::vector<std::string> unknown;
			table.check(document, "t.json", faults, unknown);
			return faults;
		};
		const auto one_fault = [&faults_of](const nlohmann::json& document, std::string_view key)
		{
			const std::vector<std::string> faults = faults_of(document);
			return faults.size() == 1 && faults.front().starts_with("t.json: '" + std::string(key) + "'");
		};
		check(faults_of(defaults).empty(), "config table: the defaults pass their own checks");
		check(one_fault({{"game", {{"speed", "fast"}}}}, "game.speed") && one_fault({{"game", {{"speed", 2.5}}}}, "game.speed") &&
		          one_fault({{"game", {{"flag", 1}}}}, "game.flag") && one_fault({{"name", 5}}, "name") &&
		          one_fault({{"game", {{"ratio", "half"}}}}, "game.ratio") && one_fault({{"link", 3}}, "link") &&
		          one_fault({{"game", {{"speed", nullptr}}}}, "game.speed"),
		      "config table: a wrong type is a fault naming the file and the key, a null included");
		check(one_fault({{"game", {{"speed", 0}}}}, "game.speed") && one_fault({{"game", {{"speed", 11}}}}, "game.speed") &&
		          one_fault({{"game", {{"ratio", 0.0}}}}, "game.ratio") && one_fault({{"game", {{"ratio", 1.5}}}}, "game.ratio") &&
		          faults_of({{"game", {{"speed", speed_low}, {"ratio", 1.0}}}}).empty() &&
		          faults_of({{"game", {{"speed", speed_high}, {"ratio", 1}}}}).empty(),
		      "config table: a value outside its range is a fault; both ends of an inclusive range pass");
		check(one_fault({{"game", {{"terms", {{"a", 1.0}, {"z", 1.0}}}}}}, "game.terms") &&
		          one_fault({{"game", {{"terms", {{"a", -1.0}}}}}}, "game.terms") &&
		          one_fault({{"game", {{"terms", nlohmann::json::object()}}}}, "game.terms") &&
		          one_fault({{"game", {{"weights", {1.0}}}}}, "game.weights") &&
		          one_fault({{"game", {{"weights", {1.0, "x"}}}}}, "game.weights") && one_fault({{"game", 5}}, "game"),
		      "config table: maps, lists and blocks are checked entry by entry");

		// UNKNOWN KEYS: named with their path at any depth, and never a fault.
		std::vector<std::string> faults;
		std::vector<std::string> unknown;
		table.check({{"gmae", 1}, {"game", {{"sped", 2}, {"speed", 3}}}, {"link", {{"anything", 1}}}}, "t.json", faults,
		            unknown);
		constexpr std::size_t stray_keys = 2;
		check(faults.empty() && unknown.size() == stray_keys &&
		          unknown[0].find("'game.sped'") != std::string::npos && unknown[1].find("'gmae'") != std::string::npos,
		      "config table: an unknown key is named by its path in every block, and is a warning, not a fault");

		// LAYERING: defaults, the base file, then the override; a map is replaced whole, a block merges.
		std::error_code code;
		std::filesystem::create_directories(scratch_dir, code);
		const std::filesystem::path base_file = scratch_dir / "config_self_test.json";
		const std::filesystem::path local_file = local_override_of(base_file);
		using util::write_test_file;
		const std::array files = {base_file, local_file};
		check(local_file.filename() == "config_self_test.local.json",
		      "config table: the override sits beside its base as <name>.local.json");
		std::filesystem::remove(base_file, code);
		std::filesystem::remove(local_file, code);
		const candidate missing = load_candidate(table, files);
		check(missing.faults.size() == 1 && missing.files.empty(),
		      "config load: a missing base file is a fault; a missing override is not");
		write_test_file(base_file,
		                "// a comment\n{\n  \"game\": { \"speed\": 7, /* inline */ \"terms\": { \"a\": 9.0 } },\n"
		                "  \"link\": { \"host\": \"base\" }\n}\n");
		const candidate base_only = load_candidate(table, files);
		check(base_only.faults.empty() && base_only.files.size() == 1 &&
		          *key_table::value_at(base_only.document, "game.speed") == 7 &&
		          *key_table::value_at(base_only.document, "game.ratio") == 0.5 &&
		          *key_table::value_at(base_only.document, "game.terms") == nlohmann::json({{"a", 9.0}}) &&
		          *key_table::value_at(base_only.document, "link") == nlohmann::json({{"host", "base"}, {"port", 1}}),
		      "config load: // and /* */ comments are read past; a file key lies over its default, a map whole, a block "
		      "merged");
		write_test_file(local_file, "{ \"game\": { \"speed\": 9 }, \"port\": 200 }");
		const candidate layered = load_candidate(table, files);
		check(layered.faults.empty() && layered.files.size() == files.size() &&
		          *key_table::value_at(layered.document, "game.speed") == 9 &&
		          *key_table::value_at(layered.document, "port") == 200 &&
		          *key_table::value_at(layered.document, "game.terms") == nlohmann::json({{"a", 9.0}}) &&
		          layered.content_hash != base_only.content_hash,
		      "config load: the override lies over the base file, key by key");
		check(load_candidate(table, files).content_hash == layered.content_hash,
		      "config load: the same bytes hash the same, so an unchanged save reloads nothing");

		// REFUSED WHOLE: a syntax error or a bad value in either file is a fault, with the line for a syntax error.
		write_test_file(local_file, "{ \"game\": { \"speed\": 9, }");
		const candidate broken = load_candidate(table, files);
		check(broken.faults.size() == 1 && broken.faults.front().starts_with("config_self_test.local.json: not valid JSON") &&
		          broken.faults.front().find("line 1") != std::string::npos,
		      "config load: a syntax error is one fault naming the file and the line");
		write_test_file(local_file, "{ \"game\": { \"speed\": 99 } }");
		const candidate out_of_range = load_candidate(table, files);
		check(out_of_range.faults.size() == 1 && *key_table::value_at(out_of_range.document, "game.speed") == 7,
		      "config load: a file with a bad value is a fault and none of it is laid over");
		write_test_file(local_file, "");
		check(!load_candidate(table, files).faults.empty(), "config load: an empty (half-written) file is a fault");

		// THE DIFF: only the keys that moved, in table order, each with its reload tag.
		const std::vector<key_change> changes = table.diff(base_only.document, layered.document);
		constexpr std::size_t moved_keys = 2;
		check(changes.size() == moved_keys && changes[0].spec->path == "game.speed" && changes[0].before == 7 &&
		          changes[0].after == 9 && changes[1].spec->path == "port" &&
		          key_table::reload_tag(*changes[1].spec) == "[needs a restart]" &&
		          table.diff(layered.document, layered.document).empty(),
		      "config table: the diff names each moved key with its old and new value");

		// THE WATCH: nothing while the stamps hold, and a change is reported once, a poll after it stops moving.
		write_test_file(local_file, "{}");
		file_watch watch({base_file, local_file});
		const bool quiet = !watch.poll() && !watch.poll();
		write_test_file(local_file, "{ \"port\": 300 }");
		const bool first_seen = watch.poll();
		const bool settled = watch.poll();
		const bool once = !watch.poll();
		check(quiet && !first_seen && settled && once,
		      "config watch: a changed file is reported once, after its stamp held for one more poll");
		write_test_file(local_file, "{ \"port\": 3000 }");
		const bool moving = watch.poll();
		write_test_file(local_file, "{ \"port\": 30000, \"name\": \"y\" }");
		const bool still_moving = watch.poll();
		check(!moving && !still_moving && watch.poll(), "config watch: a file still being written is not read");
		std::filesystem::remove(local_file, code);
		const bool removal_seen = !watch.poll() && watch.poll();
		check(removal_seen, "config watch: a removed override is a change");

		std::filesystem::remove(base_file, code);
		std::filesystem::remove(local_file, code);

		// A SECRET KEY's override is named, never shown: neither the override's value nor the base's reaches a line.
		constexpr std::string_view base_secret = "base-secret-value";
		constexpr std::string_view local_secret = "local-secret-value";
		key_spec password;
		password.path = "vault.password";
		password.kind = value_kind::text;
		password.fallback = "";
		password.secret = true;
		key_spec level;
		level.path = "vault.level";
		level.kind = value_kind::integer;
		level.fallback = 1;
		const key_table vault({password, level}, {});
		const nlohmann::json vault_base = {{"vault", {{"password", base_secret}, {"level", 1}}}};
		const nlohmann::json vault_merged = {{"vault", {{"password", local_secret}, {"level", 2}}}};
		const std::vector<std::string> lines = override_lines(vault, vault_base, vault_merged, "vault.local.json");
		const auto shows = [&lines](std::string_view text)
		{ return std::ranges::any_of(lines, [text](const std::string& line) { return line.find(text) != std::string::npos; }); };
		std::vector<std::string> typed_faults;
		std::vector<std::string> typed_unknown;
		constexpr int wrong_typed_secret = 12345678;
		vault.check({{"vault", {{"password", wrong_typed_secret}}}}, "vault.local.json", typed_faults, typed_unknown);
		check(typed_faults.size() == 1 &&
		          typed_faults[0].find(std::to_string(wrong_typed_secret)) == std::string::npos &&
		          typed_faults[0].find(key_table::secret_placeholder) != std::string::npos,
		      "config check: a wrong-typed secret's fault names the key and never prints the value");
		check(lines.size() == 2 && !shows(base_secret) && !shows(local_secret) &&
		          shows(key_table::secret_placeholder) && shows("vault.password") && shows("vault.level = 2"),
		      "config override log: a secret key is named with its values redacted; a plain key shows its values");
		return check.ok();
	}
#endif

} // namespace hb::shared::config
