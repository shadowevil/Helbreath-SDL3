#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace hb::shared
{

	// Build and release identity (.claude/docs/versioning/): the hand-assigned release is SIGNIFICANCE, the generated
	// Build ID is SOURCE STATE; display form in version_display.md.

	// The independently versioned parts; each carries its own hand-assigned release, with no umbrella project version
	// (.claude/docs/versioning/release_versioning.md).
	enum class component
	{
		client, // the game client and its assets
		server, // the world server and the login server, versioned together as one
		sql,    // the databases: schema, migrations and seed data
	};

	// Development maturity: alpha while major systems change, beta for testing and polish, stable (no suffix) from
	// 1.0.0; per component.
	enum class version_maturity
	{
		alpha,
		beta,
		stable,
	};

	// A hand-assigned release (release_versioning.md): Major for overhauls, Minor for additions, Patch for fixes -
	// never incremented automatically or as a side effect.
	struct release
	{
		int major = 0;
		int minor = 0;
		int patch = 1;
		version_maturity maturity = version_maturity::alpha;
	};

	// THE RELEASE NUMBERS. These three lines are the only place they are assigned, and they move
	// only by hand. A change to one component does not touch the others.
	inline constexpr release client_release{1, 0, 0, version_maturity::alpha};
	inline constexpr release server_release{0, 5, 5, version_maturity::alpha};
	inline constexpr release sql_release{0, 4, 5, version_maturity::alpha};

	// The release a component is at, e.g. client_release for component::client.
	[[nodiscard]] constexpr const release& release_of(component which)
	{
		switch (which)
		{
		case component::client:
			return client_release;
		case component::sql:
			return sql_release;
		case component::server:
		default:
			return server_release;
		}
	}

	// The environment a binary was built for. Only dev is stood up in this repo today; test and
	// prod are defined so their rules cannot leak into dev (build_workflows.md).
	enum class build_channel
	{
		dev,
		test,
		prod,
	};

	build_channel channel();

	// "DEV" / "TEST" / "PROD". Production omits its label from the DISPLAYED version but still
	// reports it here, so diagnostics can name the channel unambiguously.
	std::string_view channel_name();

	// Build ID halves, each 0-65535 (build_id.md). The Build ID is SHARED: one build produces every
	// component from one source state, so all three report the same id and differ only in release.
	std::uint32_t build_id_high();
	std::uint32_t build_id_low();

	// HB-0573: the per-release secret a Release client and server share; 0 in Debug (DEF_CLAUDE_TESTING). It only keys
	// the build proof's HMAC (protocol.h compute_build_proof); never sent or logged.
	[[nodiscard]] std::uint64_t release_seed();

	// "40648+50811"
	std::string_view build_id();

	// True when the Build ID was derived from HEAD alone. False only for a dirty DEV tree, whose id
	// is a reproducible fingerprint of the working state but cannot be resolved back to a commit.
	bool source_clean();

	// Full sha of the commit the build started from - authoritative, unlike the 8-hex Build ID.
	std::string_view commit_sha();

	// Every displayed form is fixed for the life of the process, so all of them are built once and
	// handed out as views.
	struct version_text
	{
		std::string release;
		std::string full;
		std::string player_version;
	};

	// "0.0.1-alpha", for the named component.
	std::string_view release_version(component which);

	// Canonical full form for the named component, e.g. "0.0.1-alpha:DEV.40648+50811".
	std::string_view version_string(component which);

	// The pair players see (version_display.md): "Version 0.0.1-alpha" for a component, and the one
	// build line they all share, "Build 40648+50811".
	std::string_view player_version_line(component which);
	std::string_view player_build_line();

} // namespace hb::shared
