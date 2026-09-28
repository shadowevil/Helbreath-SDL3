#pragma once

#include <cstdint>
#include <string_view>

namespace hb::shared
{

	// Build and release identity, per .claude/docs/versioning/.
	//
	// Two halves that must not be confused: the release version below describes the SIGNIFICANCE of
	// a release and is assigned by hand; the Build ID identifies the SOURCE STATE the binary was
	// produced from and is generated at build time by src/tools/scripts/gen_build_id.ps1. The Build
	// ID never appears in tracked source.
	//
	// Canonical display form (version_display.md):
	//   Major.Minor.Patch[-alpha|-beta]:<CHANNEL>.<High>+<Low>   DEV and TEST
	//   Major.Minor.Patch[-alpha|-beta]:<High>+<Low>             production, which omits its label

	// The independently versioned parts of the project. They ship together but change apart, so each
	// carries its own hand-assigned release and there is no umbrella project version
	// (.claude/docs/versioning/release_versioning.md; ownership in .claude/docs/team_workflow.md).
	enum class component
	{
		client, // the game client and its assets
		server, // the world server and the login server, versioned together as one
		sql,    // the databases: schema, migrations and seed data
	};

	// Development maturity. alpha while major systems are still changing, beta once they are
	// established and work turns to testing and polish, stable drops the suffix from 1.0.0 on. Each
	// component reaches its own maturity in its own time.
	enum class version_maturity
	{
		alpha,
		beta,
		stable,
	};

	// A hand-assigned release (release_versioning.md). Major for overhauls, Minor for meaningful
	// additions, Patch for fixes and maintenance; never incremented automatically, and never as a
	// side effect of a change.
	struct release
	{
		int major = 0;
		int minor = 0;
		int patch = 1;
		version_maturity maturity = version_maturity::alpha;
	};

	// THE RELEASE NUMBERS. These three lines are the only place they are assigned, and they move
	// only by hand. A change to one component does not touch the others.
	inline constexpr release client_release{0, 3, 1, version_maturity::alpha};
	inline constexpr release server_release{0, 2, 2, version_maturity::alpha};
	inline constexpr release sql_release{0, 1, 2, version_maturity::alpha};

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

	// "40648+50811"
	std::string_view build_id();

	// True when the Build ID was derived from HEAD alone. False only for a dirty DEV tree, whose id
	// is a reproducible fingerprint of the working state but cannot be resolved back to a commit.
	bool source_clean();

	// Full sha of the commit the build started from - authoritative, unlike the 8-hex Build ID.
	std::string_view commit_sha();

	// "0.0.1-alpha", for the named component.
	std::string_view release_version(component which);

	// Canonical full form for the named component, e.g. "0.0.1-alpha:DEV.40648+50811".
	std::string_view version_string(component which);

	// The pair players see (version_display.md): "Version 0.0.1-alpha" for a component, and the one
	// build line they all share, "Build 40648+50811".
	std::string_view player_version_line(component which);
	std::string_view player_build_line();

} // namespace hb::shared
