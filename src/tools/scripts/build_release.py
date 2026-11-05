"""Full Release build: rolls the release seed once, then builds the client and both servers.

HB-0573. A Release server admits a client only when its Build ID AND release seed match, so the
three binaries must come from one seed. This is the ONLY path that rolls a new seed; any other
Release build (the IDE, a single project) reuses the current one through shared.vcxproj's
EnsureReleaseSeed target.

    python src/tools/scripts/build_release.py [extra MSBuild switches...]

Extra switches are passed to every MSBuild call, e.g. the TEST/PROD environment properties
(.claude/docs/versioning/). Stops at the first failing project; a failed run leaves a rolled seed,
so the next full run rolls again and nothing ships from the half-built set.
"""

import pathlib
import subprocess
import sys

REPO_ROOT = pathlib.Path(__file__).resolve().parents[3]
MSBUILD = pathlib.Path(r"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe")
SEED_SCRIPT = REPO_ROOT / "src" / "tools" / "scripts" / "gen_release_seed.py"
SEED_HEADER = REPO_ROOT / "build" / "generated" / "release_seed_generated.h"

# Built in this order; each references shared, which builds with the first.
PROJECTS = (
	REPO_ROOT / "src" / "client" / "client.vcxproj",
	REPO_ROOT / "src" / "server" / "server.vcxproj",
	REPO_ROOT / "src" / "loginserver" / "loginserver.vcxproj",
)


def roll_seed() -> bool:
	command = [sys.executable, str(SEED_SCRIPT), "--mode", "roll", "--output", str(SEED_HEADER)]
	return subprocess.run(command, cwd=REPO_ROOT).returncode == 0


# 2 projects x 6 compilers: a bare /m lagged the user's machine; keep builds under 50% of RAM (user, 2026-11-04;
# environment/2.1-build.md)
BUILD_WORKER_FLAGS = ["/m:2", "/p:CL_MPCount=6"]


def build(project: pathlib.Path, extra: list[str]) -> bool:
	command = [
		str(MSBUILD), str(project), "/p:Configuration=Release", "/p:Platform=x64",
		f"/p:SolutionDir={REPO_ROOT}\\", *BUILD_WORKER_FLAGS, "/v:minimal", "/nologo", "/nodeReuse:false", *extra,
	]
	print(f"build_release: {project.name}", flush=True)
	return subprocess.run(command, cwd=REPO_ROOT).returncode == 0


def main() -> int:
	if not MSBUILD.is_file():
		print(f"build_release: MSBuild not found at {MSBUILD}", file=sys.stderr)
		return 1
	if not roll_seed():
		print("build_release: seed roll failed; nothing built", file=sys.stderr)
		return 1
	extra = sys.argv[1:]
	for project in PROJECTS:
		if not build(project, extra):
			print(f"build_release: {project.name} failed; the set is incomplete, run again", file=sys.stderr)
			return 1
	print("build_release: client, server and loginserver built on one seed")
	return 0


if __name__ == "__main__":
	sys.exit(main())
