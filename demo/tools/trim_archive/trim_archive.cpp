// trim_archive (HB-0568): writes the demo's shipped archives.
//
//   trim_archive [--key <keyfile>] <source.hba> <destination.hba> [<rule> ...]
//   trim_archive [--key <keyfile>] --pack <destination.hba> <directory>
//   trim_archive --extract <source.hba> <entry> <file>
//
// Trim: with plain prefixes alone, only the entries under them are kept (no rule keeps everything). A prefix written
// "-<prefix>" drops the entries under it, and a plain prefix longer than the drop it falls under keeps its entries.
// A data/*.json entry that lists a dropped file by its "path" loses that element, so nothing names art or sound the
// archive no longer holds. A rule written "=<entry>=<file>" puts that file's bytes in place of the entry (a data file
// pruned by demo/tools/prune_data.py); the entry must exist. Pack: every file under the directory, at its relative path. --key seals the output with
// AES-256-GCM under the 32-byte key in that file (demo/vault). Extract: one entry's bytes to a file (package.ps1 reads
// the client's entity registry with it); exit 2 when the archive holds no such entry.
//
// The CLI's printed summary is its primary output (the sanctioned raw-output exception); ASCII only.

#include <hba/archive.h>

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
	constexpr char drop_marker = '-';
	constexpr char put_marker = '=';
	constexpr std::string_view key_option = "--key";
	constexpr std::string_view pack_option = "--pack";
	constexpr std::string_view extract_option = "--extract";
	constexpr int exit_no_entry = 2;
	constexpr std::string_view data_prefix = "data/";
	constexpr std::string_view json_suffix = ".json";
	constexpr std::string_view path_field = "path";
	constexpr std::size_t key_bytes = 32;
	constexpr int json_indent = 2;
	constexpr bool allow_comments = true;

	// The length of the longest prefix of `path` in `prefixes`; 0 when none matches.
	[[nodiscard]] std::size_t longest_match(std::string_view path, const std::vector<std::string>& prefixes)
	{
		std::size_t longest = 0;
		for (const std::string& prefix : prefixes)
		{
			if (path.starts_with(prefix) && prefix.size() > longest)
			{
				longest = prefix.size();
			}
		}
		return longest;
	}

	[[nodiscard]] bool kept(std::string_view path, const std::vector<std::string>& keeps,
	                        const std::vector<std::string>& drops)
	{
		const std::size_t keep = longest_match(path, keeps);
		if (drops.empty())
		{
			return keeps.empty() || keep > 0;
		}
		const std::size_t drop = longest_match(path, drops);
		return drop == 0 || keep > drop;
	}

	[[nodiscard]] std::vector<std::uint8_t> read_file(const std::filesystem::path& file)
	{
		std::ifstream in(file, std::ios::binary);
		if (!in)
		{
			throw std::runtime_error("cannot read " + file.string());
		}
		return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	}

	[[nodiscard]] bool any_ends_with(const std::vector<std::string>& paths, std::string_view tail)
	{
		for (const std::string& path : paths)
		{
			if (path.ends_with(tail))
			{
				return true;
			}
		}
		return false;
	}

	// True when an element names (by its "path") a file that was dropped: a dropped entry ends with "/" + path, and
	// no kept entry does (the same file name in a kept folder keeps the element).
	[[nodiscard]] bool names_dropped(const nlohmann::json& element, const std::vector<std::string>& dropped,
	                                 const std::vector<std::string>& kept_paths)
	{
		if (!element.is_object() || !element.contains(path_field) || !element.at(path_field).is_string())
		{
			return false;
		}
		const std::string tail = "/" + element.at(path_field).get<std::string>();
		return any_ends_with(dropped, tail) && !any_ends_with(kept_paths, tail);
	}

	// Removes, at any depth, the array elements that name a dropped file. The number removed.
	std::size_t prune(nlohmann::json& node, const std::vector<std::string>& dropped,
	                  const std::vector<std::string>& kept_paths)
	{
		std::size_t removed = 0;
		if (node.is_array())
		{
			for (auto element = node.begin(); element != node.end();)
			{
				if (names_dropped(*element, dropped, kept_paths))
				{
					element = node.erase(element);
					++removed;
				}
				else
				{
					removed += prune(*element, dropped, kept_paths);
					++element;
				}
			}
		}
		else if (node.is_object())
		{
			for (auto& [name, child] : node.items())
			{
				removed += prune(child, dropped, kept_paths);
			}
		}
		return removed;
	}

	// Every data/*.json entry rewritten without the elements that name a dropped file. The elements removed.
	std::size_t prune_data(hb::hba::archive& archive, const std::vector<std::string>& dropped)
	{
		std::vector<std::string> kept_paths;
		for (const hb::hba::entry* item : archive.entries())
		{
			kept_paths.push_back(item->path);
		}
		std::vector<std::string> data_paths;
		for (const hb::hba::entry* item : archive.entries())
		{
			if (item->path.starts_with(data_prefix) && item->path.ends_with(json_suffix))
			{
				data_paths.push_back(item->path);
			}
		}
		std::size_t removed = 0;
		for (const std::string& path : data_paths)
		{
			const std::vector<std::uint8_t> bytes = archive.materialize(path);
			// the data files are commented JSON; a rewritten one loses its comments (the client reads it the same)
			nlohmann::json document = nlohmann::json::parse(bytes, nullptr, true, allow_comments);
			const std::size_t here = prune(document, dropped, kept_paths);
			if (here == 0)
			{
				continue;
			}
			removed += here;
			const std::string text = document.dump(json_indent);
			hb::hba::entry replacement = *archive.find(path);
			replacement.raw.assign(text.begin(), text.end());
			archive.put(std::move(replacement));
		}
		return removed;
	}

	void seal_and_save(hb::hba::archive& archive, const std::filesystem::path& destination,
	                   const std::vector<std::uint8_t>& key)
	{
		if (key.empty())
		{
			archive.save(destination);
			return;
		}
		archive.set_encryption(hb::hba::encryption_algo::aes_256_gcm);
		archive.save(destination, key);
	}

	int trim(const std::vector<std::string_view>& args, const std::vector<std::uint8_t>& key)
	{
		const std::filesystem::path source = args.at(0);
		const std::filesystem::path destination = args.at(1);
		std::vector<std::string> keeps;
		std::vector<std::string> drops;
		std::vector<std::pair<std::string, std::filesystem::path>> puts;
		for (std::size_t i = 2; i < args.size(); ++i)
		{
			if (args[i].starts_with(put_marker))
			{
				const std::string_view rule = args[i].substr(1);
				const std::size_t split = rule.find(put_marker);
				if (split == std::string_view::npos)
				{
					throw std::runtime_error("a put rule is =<entry>=<file>: " + std::string(args[i]));
				}
				puts.emplace_back(std::string(rule.substr(0, split)), std::filesystem::path(rule.substr(split + 1)));
			}
			else if (args[i].starts_with(drop_marker))
			{
				drops.emplace_back(args[i].substr(1));
			}
			else
			{
				keeps.emplace_back(args[i]);
			}
		}
		hb::hba::archive archive = hb::hba::archive::edit(source);
		std::vector<std::string> dropped;
		for (const hb::hba::entry* item : archive.entries())
		{
			if (!kept(item->path, keeps, drops))
			{
				dropped.push_back(item->path);
			}
		}
		for (const std::string& path : dropped)
		{
			static_cast<void>(archive.remove(path));
		}
		for (const auto& [path, file] : puts)
		{
			const hb::hba::entry* existing = archive.find(path);
			if (existing == nullptr)
			{
				throw std::runtime_error("no entry " + path + " to put " + file.string() + " in place of");
			}
			hb::hba::entry replacement = *existing;
			replacement.raw = read_file(file);
			archive.put(std::move(replacement));
		}
		const std::size_t pruned = dropped.empty() ? 0 : prune_data(archive, dropped);
		seal_and_save(archive, destination, key);
		std::printf("trim_archive: kept %zu entries, dropped %zu, put %zu, pruned %zu data element(s)%s -> %s\n",
		            archive.size(), dropped.size(), puts.size(), pruned, key.empty() ? "" : ", sealed",
		            destination.string().c_str());
		return EXIT_SUCCESS;
	}

	int pack(const std::vector<std::string_view>& args, const std::vector<std::uint8_t>& key)
	{
		const std::filesystem::path destination = args.at(0);
		const std::filesystem::path directory = args.at(1);
		hb::hba::archive archive;
		for (const std::filesystem::directory_entry& file : std::filesystem::recursive_directory_iterator(directory))
		{
			if (!file.is_regular_file())
			{
				continue;
			}
			hb::hba::entry item;
			item.path = std::filesystem::relative(file.path(), directory).generic_string();
			item.raw = read_file(file.path());
			archive.add(std::move(item));
		}
		seal_and_save(archive, destination, key);
		std::printf("trim_archive: packed %zu file(s)%s -> %s\n", archive.size(), key.empty() ? "" : ", sealed",
		            destination.string().c_str());
		return EXIT_SUCCESS;
	}

	int extract(const std::vector<std::string_view>& args)
	{
		hb::hba::archive archive = hb::hba::archive::edit(std::filesystem::path(args.at(0)));
		const std::string entry(args.at(1));
		if (archive.find(entry) == nullptr)
		{
			return exit_no_entry;
		}
		const std::vector<std::uint8_t> bytes = archive.materialize(entry);
		std::ofstream out(std::filesystem::path(args.at(2)), std::ios::binary);
		out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		if (!out)
		{
			throw std::runtime_error("cannot write " + std::string(args.at(2)));
		}
		return EXIT_SUCCESS;
	}
}

int main(int argc, char** argv)
{
	try
	{
		std::vector<std::string_view> args(argv + 1, argv + argc);
		std::vector<std::uint8_t> key;
		if (args.size() >= 2 && args[0] == key_option)
		{
			key = read_file(std::filesystem::path(args[1]));
			if (key.size() != key_bytes)
			{
				throw std::runtime_error("the key file must hold exactly 32 bytes");
			}
			args.erase(args.begin(), args.begin() + 2);
		}
		if (args.size() == 4 && args[0] == extract_option)
		{
			return extract({args.begin() + 1, args.end()});
		}
		if (args.size() == 3 && args[0] == pack_option)
		{
			return pack({args.begin() + 1, args.end()}, key);
		}
		if (args.size() >= 2 && !args[0].starts_with("--"))
		{
			return trim(args, key);
		}
		std::fputs("usage: trim_archive [--key <keyfile>] <source.hba> <destination.hba> [<prefix|-prefix> ...]\n"
		           "       trim_archive [--key <keyfile>] --pack <destination.hba> <directory>\n"
		           "       trim_archive --extract <source.hba> <entry> <file>\n",
		           stderr);
		return EXIT_FAILURE;
	}
	catch (const std::exception& error)
	{
		std::fprintf(stderr, "trim_archive: %s\n", error.what());
		return EXIT_FAILURE;
	}
}
