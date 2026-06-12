#include "shared/game/pak.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace
{

constexpr std::string_view usage = R"(paktool - Helbreath sprite .pak reader/extractor

Usage:
  paktool info    <file.pak>                 Show summary information
  paktool list    <file.pak>                 List every sprite and its frames
  paktool extract <file.pak | directory>     Extract images + manifest.json
          [-o <outdir>]                      Output directory (default: <input>_extracted)
          [--key <key>]                      Decryption key for .epak files
)";

struct options
{
	std::string command;
	fs::path input;
	std::optional<fs::path> out_dir;
	std::string key;
};

std::optional<options> parse_arguments(std::span<const std::string_view> arguments)
{
	if (arguments.size() < 2)
	{
		return std::nullopt;
	}

	options parsed;
	parsed.command = arguments[0];
	parsed.input = fs::path(arguments[1]);

	for (std::size_t i = 2; i < arguments.size(); ++i)
	{
		if ((arguments[i] == "-o" || arguments[i] == "--out") && i + 1 < arguments.size())
		{
			parsed.out_dir = fs::path(arguments[++i]);
		}
		else if (arguments[i] == "--key" && i + 1 < arguments.size())
		{
			parsed.key = arguments[++i];
		}
		else
		{
			std::cerr << std::format("Unknown argument: {}\n", arguments[i]);
			return std::nullopt;
		}
	}

	if (parsed.command != "info" && parsed.command != "list" && parsed.command != "extract")
	{
		std::cerr << std::format("Unknown command: {}\n", parsed.command);
		return std::nullopt;
	}
	return parsed;
}

std::string_view format_name(hb::shared::pak::image_format format)
{
	switch (format)
	{
	case hb::shared::pak::image_format::bmp:
		return "bmp";
	case hb::shared::pak::image_format::png:
		return "png";
	default:
		return "unknown";
	}
}

void print_info(const hb::shared::pak::pak_file& pak)
{
	std::size_t total_frames = 0;
	std::size_t total_image_bytes = 0;
	for (const auto& current_sprite : pak.sprites)
	{
		total_frames += current_sprite.frames.size();
		total_image_bytes += current_sprite.image_data.size();
	}

	std::cout << std::format("{}\n", pak.source_path.filename().string());
	std::cout << std::format("  sprites:     {}\n", pak.sprites.size());
	std::cout << std::format("  frames:      {}\n", total_frames);
	std::cout << std::format("  image bytes: {}\n", total_image_bytes);
	if (!pak.sprites.empty())
	{
		const auto info = pak.sprites.front().get_image_info();
		std::cout << std::format("  image format: {} ({}x{}, {} bpp)\n", format_name(info.format),
		                         info.width, info.height, info.bits_per_pixel);
	}
}

void print_list(const hb::shared::pak::pak_file& pak)
{
	for (std::size_t i = 0; i < pak.sprites.size(); ++i)
	{
		const auto& current_sprite = pak.sprites[i];
		const auto info = current_sprite.get_image_info();
		std::cout << std::format("[{:3}] {:>4} frames  {:>9} bytes  {} {}x{} {}bpp\n", i,
		                         current_sprite.frames.size(), current_sprite.image_data.size(),
		                         format_name(info.format), info.width, info.height,
		                         info.bits_per_pixel);
	}
}

void extract_pak(const hb::shared::pak::pak_file& pak, const fs::path& out_root)
{
	const std::string pak_name = pak.source_path.stem().string();
	const fs::path out_dir = out_root / pak_name;
	fs::create_directories(out_dir);

	nlohmann::ordered_json manifest;
	manifest["pak"] = pak_name;
	manifest["source_file"] = pak.source_path.filename().string();
	manifest["sprite_count"] = pak.sprites.size();
	manifest["sprites"] = nlohmann::ordered_json::array();

	for (std::size_t i = 0; i < pak.sprites.size(); ++i)
	{
		const auto& current_sprite = pak.sprites[i];
		const auto info = current_sprite.get_image_info();
		const std::string image_name =
			std::format("{}_{:03}{}", pak_name, i, current_sprite.get_image_extension());

		std::ofstream image_file(out_dir / image_name, std::ios::binary);
		image_file.write(reinterpret_cast<const char*>(current_sprite.image_data.data()),
		                 static_cast<std::streamsize>(current_sprite.image_data.size()));
		if (image_file.fail())
		{
			throw std::runtime_error(std::format("failed to write: {}", image_name));
		}

		nlohmann::ordered_json sprite_json;
		sprite_json["index"] = i;
		sprite_json["image"] = image_name;
		sprite_json["format"] = format_name(info.format);
		sprite_json["width"] = info.width;
		sprite_json["height"] = info.height;
		sprite_json["bits_per_pixel"] = info.bits_per_pixel;
		sprite_json["frames"] = nlohmann::ordered_json::array();
		for (const auto& frame : current_sprite.frames)
		{
			sprite_json["frames"].push_back({{"x", frame.x},
			                                 {"y", frame.y},
			                                 {"width", frame.width},
			                                 {"height", frame.height},
			                                 {"pivot_x", frame.pivot_x},
			                                 {"pivot_y", frame.pivot_y}});
		}
		manifest["sprites"].push_back(std::move(sprite_json));
	}

	std::ofstream manifest_file(out_dir / "manifest.json");
	manifest_file << manifest.dump(2) << '\n';
	if (manifest_file.fail())
	{
		throw std::runtime_error("failed to write manifest.json");
	}

	std::cout << std::format("{} -> {} ({} sprites)\n", pak.source_path.filename().string(),
	                         out_dir.string(), pak.sprites.size());
}

std::vector<fs::path> collect_input_files(const fs::path& input, bool include_encrypted)
{
	if (!fs::is_directory(input))
	{
		return {input};
	}

	std::vector<fs::path> files;
	for (const auto& directory_entry : fs::directory_iterator(input))
	{
		if (!directory_entry.is_regular_file())
		{
			continue;
		}
		auto extension = directory_entry.path().extension().string();
		std::ranges::transform(extension, extension.begin(),
		                       [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
		if (extension == ".pak" || (include_encrypted && extension == ".epak"))
		{
			files.push_back(directory_entry.path());
		}
	}
	std::ranges::sort(files);
	return files;
}

} // namespace

int main(int argc, char* argv[])
{
	const std::vector<std::string_view> raw_arguments(argv + 1, argv + argc);
	const auto parsed = parse_arguments(raw_arguments);
	if (!parsed)
	{
		std::cout << usage;
		return 1;
	}

	try
	{
		if (parsed->command == "extract")
		{
			const auto files = collect_input_files(parsed->input, !parsed->key.empty());
			if (files.empty())
			{
				std::cerr << "No .pak files found.\n";
				return 1;
			}
			const fs::path out_root = parsed->out_dir.value_or(
				parsed->input.parent_path() / (parsed->input.stem().string() + "_extracted"));
			for (const auto& file : files)
			{
				extract_pak(hb::shared::pak::load(file, parsed->key), out_root);
			}
			return 0;
		}

		const auto pak = hb::shared::pak::load(parsed->input, parsed->key);
		if (parsed->command == "info")
		{
			print_info(pak);
		}
		else
		{
			print_list(pak);
		}
		return 0;
	}
	catch (const std::exception& error)
	{
		std::cerr << std::format("Error: {}\n", error.what());
		return 1;
	}
}
