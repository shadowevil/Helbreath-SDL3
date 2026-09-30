#include "shared/util/version.h"

// Generated before every compile by src/tools/scripts/gen_build_id.ps1; a missing header fails the build rather
// than ship an invented Build ID.
#include "build_id_generated.h"

#include <format>
#include <string>

namespace hb::shared
{
	namespace
	{

		std::string_view maturity_suffix(version_maturity value)
		{
			switch (value)
			{
			case version_maturity::alpha:
				return "-alpha";
			case version_maturity::beta:
				return "-beta";
			case version_maturity::stable:
			default:
				return "";
			}
		}

		// Every displayed form is fixed for the life of the process, so all of them are built once and
		// handed out as views.
		struct version_text
		{
			std::string release;
			std::string full;
			std::string player_version;
		};

		std::string build_id_text()
		{
			return std::format("{}+{}", generated::build_id_high, generated::build_id_low);
		}

		version_text build_text(component which)
		{
			const release& assigned = release_of(which);

			version_text value;
			value.release = std::format("{}.{}.{}{}", assigned.major, assigned.minor, assigned.patch,
			                            maturity_suffix(assigned.maturity));
			// production deliberately drops its channel label; dev and test keep theirs so a
			// non-production build can never be mistaken for one
			value.full = channel() == build_channel::prod
			                 ? std::format("{}:{}", value.release, build_id_text())
			                 : std::format("{}:{}.{}", value.release, generated::channel_label, build_id_text());
			value.player_version = std::format("Version {}", value.release);
			return value;
		}

		// One entry per component. The Build ID half is identical across them - a build has one source
		// state - so only the release differs.
		const version_text& text(component which)
		{
			static const version_text client_text = build_text(component::client);
			static const version_text server_text = build_text(component::server);
			static const version_text sql_text = build_text(component::sql);

			switch (which)
			{
			case component::client:
				return client_text;
			case component::sql:
				return sql_text;
			case component::server:
			default:
				return server_text;
			}
		}

		// The build line every component shares.
		const std::string& shared_build_text()
		{
			static const std::string built = build_id_text();
			return built;
		}

		const std::string& shared_player_build_text()
		{
			static const std::string built = std::format("Build {}", build_id_text());
			return built;
		}

	} // namespace

	build_channel channel()
	{
		if constexpr (generated::channel_id == static_cast<int>(build_channel::prod))
		{
			return build_channel::prod;
		}
		else if constexpr (generated::channel_id == static_cast<int>(build_channel::test))
		{
			return build_channel::test;
		}
		else
		{
			return build_channel::dev;
		}
	}

	std::string_view channel_name()
	{
		return generated::channel_label;
	}

	std::uint32_t build_id_high()
	{
		return generated::build_id_high;
	}

	std::uint32_t build_id_low()
	{
		return generated::build_id_low;
	}

	std::string_view build_id()
	{
		return shared_build_text();
	}

	bool source_clean()
	{
		return generated::source_clean;
	}

	std::string_view commit_sha()
	{
		return generated::commit_sha;
	}

	std::string_view release_version(component which)
	{
		return text(which).release;
	}

	std::string_view version_string(component which)
	{
		return text(which).full;
	}

	std::string_view player_version_line(component which)
	{
		return text(which).player_version;
	}

	std::string_view player_build_line()
	{
		return shared_player_build_text();
	}

} // namespace hb::shared
