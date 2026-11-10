#!/usr/bin/env python
"""embed_shaders.py - compile src/client/shaders/*.hlsl and regenerate the shader blobs embedded in the client's
shader headers (HB-0343; per-entry-point and compute blobs, HB-0745).

Each shader's HLSL string and each DXIL / SPIR-V byte array sits between generated-region markers:

    // <generated:begin NAME>
    ...
    // <generated:end NAME>

Only the text between a pair of markers is ever rewritten. A text region holds its shader with every local
`#include "file"` expanded in place, so --check without dxc still catches an edit to an included file. The commands are the ones light_shaders.h documents
(dxil_build_command / spirv_build_command), verbatim, with the profile, entry point, any -D defines and the input
and output paths filled in. A source with several entry points (a compute file) gets one blob per entry point.

    python src/tools/scripts/embed_shaders.py            regenerate every header in place
    python src/tools/scripts/embed_shaders.py --check    exit 1 if a header is stale (writes nothing); the client
                                                         build runs it. No usable dxc: HLSL text only, exit 3
    python src/tools/scripts/embed_shaders.py --text-only   skip the blobs (no dxc needed)
    python src/tools/scripts/embed_shaders.py --header grass_compute_shaders.h   only that header
    python src/tools/scripts/embed_shaders.py --dxc-vulkan PATH --dxc-winsdk PATH   override dxc discovery

dxc is found, never downloaded: the Vulkan SDK's (needed for SPIR-V) and the Windows SDK's (DXIL).
Environment overrides: HB_DXC_VULKAN, HB_DXC_WINSDK. dxc's scratch output goes under build/ (never the system temp
folder). Output is ASCII only.
"""

import argparse
import glob
import os
import re
import subprocess
import sys
import tempfile

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(SCRIPT_DIR, "..", "..", ".."))
CLIENT_DIR = os.path.join(ROOT, "src", "client")
HLSL_DIR = os.path.join(CLIENT_DIR, "shaders")
WORK_ROOT = os.path.join(ROOT, "build", "embed_shaders")

# dxc versions the shipped blobs were reproduced with; a different dxc may emit different bytes.
EXPECTED_VERSION = {"vulkan": "1.4.357.0", "winsdk": "10.0.26100.0"}

BYTES_PER_LINE = 12
EOL = "\r\n"  # the headers are CRLF

# The documented commands (light_shaders.h: dxil_build_command / spirv_build_command); {profile} {entry} {in} {out}
# filled in, and any defines placed after the entry point.
DXIL_HEAD = ["-T", "{profile}", "-E", "{entry}"]
DXIL_TAIL = ["-Fo", "{out}", "{in}"]
SPIRV_HEAD = ["-T", "{profile}", "-E", "{entry}"]
SPIRV_TAIL = ["-spirv", "-fspv-flatten-resource-arrays", "-fspv-preserve-bindings", "-fspv-preserve-interface",
              "-Fo", "{out}", "{in}"]

# exit codes: 0 up to date / rewritten, 1 stale (--check), 2 could not run, 3 text regions current but blobs unverified
UNVERIFIED_BLOBS = 3

PIXEL = "ps_6_0"
COMPUTE = "cs_6_0"
VERTEX = "vs_6_0"  # the 3D player models' skinning (model_shaders.h)


def blob(name, source, kind, style, dxc, profile=PIXEL, entry="main", defines=()):
	"""One byte array: `name` is its region and array name, `source` the .hlsl file's stem.
	style: "c" = `std::uint8_t name[] = {`, "std" = `std::array<..., N> name{`. dxc: "vulkan" or "winsdk"."""
	return {"name": name, "source": source, "kind": kind, "style": style, "dxc": dxc, "profile": profile,
	        "entry": entry, "defines": tuple(defines)}


def pair(stem, style, dxil_dxc, profile=PIXEL, entry="main", defines=(), name=None):
	"""A SPIR-V (Vulkan SDK dxc) and DXIL blob of one entry point, named `<name>_spirv` / `<name>_dxil`."""
	base = name or stem
	return [blob(base + "_spirv", stem, "spirv", style, "vulkan", profile, entry, defines),
	        blob(base + "_dxil", stem, "dxil", style, dxil_dxc, profile, entry, defines)]


# Every header the script owns: its HLSL regions (region `<stem>_hlsl` holds shaders/<stem>.hlsl) and its blobs.
# HB-0343: column_depth_dxil is pinned to the Vulkan SDK dxc because that is the compiler that reproduces its
# shipped bytes; the other DXIL blobs reproduce with the Windows SDK dxc. Switching it to the Windows SDK dxc
# changes the blob (12 bytes shorter) - a user decision, pending - so the table records it rather than "fixing" it.
HEADERS = [
	{
		"header": "light_shaders.h",
		"hlsl": ["light_probe", "light_depth", "column_depth", "walk_behind", "bubble_fade"],
		"blobs": [
			blob("light_probe_dxil", "light_probe", "dxil", "c", "winsdk"),
			blob("light_depth_spirv", "light_depth", "spirv", "c", "vulkan"),
			blob("light_depth_dxil", "light_depth", "dxil", "c", "winsdk"),
			blob("column_depth_spirv", "column_depth", "spirv", "std", "vulkan"),
			blob("column_depth_dxil", "column_depth", "dxil", "std", "vulkan"),
			blob("walk_behind_spirv", "walk_behind", "spirv", "std", "vulkan"),
			blob("walk_behind_dxil", "walk_behind", "dxil", "std", "winsdk"),
			blob("bubble_fade_spirv", "bubble_fade", "spirv", "std", "vulkan"),
			blob("bubble_fade_dxil", "bubble_fade", "dxil", "std", "winsdk"),
		],
	},
	{
		"header": "aa_shaders.h",
		"hlsl": ["aa_sample"],
		"blobs": pair("aa_sample", "std", "winsdk")
		         + pair("aa_sample", "std", "winsdk", defines=["UI_SEAM"], name="aa_ui")
		         + pair("aa_sample", "std", "winsdk", defines=["PAIR_BLEND"], name="aa_pair")
		         + pair("aa_sample", "std", "winsdk", defines=["CIRCLE_RIM"], name="aa_circle")
		         + pair("aa_sample", "std", "winsdk", defines=["PREMULTIPLIED"], name="aa_premultiplied"),
	},
	{
		"header": "smoke_shader.h",
		"hlsl": ["teleport_smoke"],
		"blobs": pair("teleport_smoke", "std", "winsdk")
		         + pair("teleport_smoke", "std", "winsdk", defines=["GROUND_DEPTH"], name="teleport_smoke_depth"),
	},
	{
		"header": "water_shader.h",
		"hlsl": ["water_surface"],
		"blobs": pair("water_surface", "std", "winsdk"),
	},
	{
		"header": "grass_shader.h",
		"hlsl": ["grass_blades"],
		"blobs": pair("grass_blades", "std", "winsdk")
		         + pair("grass_blades", "std", "winsdk", defines=["HIGH_QUALITY"], name="grass_resolve"),
	},
	# SPIR-V only: the grass runs only where the depth stamp's shaders do, which SDL_GPU's D3D12 never does
	{
		"header": "grass_compute_shaders.h",
		"hlsl": ["grass_compute"],
		"blobs": [blob("grass_%s_spirv" % entry, "grass_compute", "spirv", "std", "vulkan", COMPUTE, entry)
		          for entry in ("press", "prepare", "claim_standard", "write_standard", "claim_high", "write_high")],
	},
	# SPIR-V only, like the grass: the model pipeline is a custom graphics pipeline, which SDL_GPU's D3D12 cannot build
	{
		"header": "model_shaders.h",
		"hlsl": ["skinned_mesh", "model_composite", "model_order", "model_straighten"],
		"blobs": [blob("skinned_mesh_vertex_spirv", "skinned_mesh", "spirv", "std", "vulkan", VERTEX, "vs_main",
		               ["VERTEX_STAGE"]),
		          blob("skinned_mesh_fragment_spirv", "skinned_mesh", "spirv", "std", "vulkan", PIXEL, "ps_main",
		               ["FRAGMENT_STAGE"]),
		          # the output-space composite: an SDL render-state fragment shader, like walk_behind
		          blob("model_composite_spirv", "model_composite", "spirv", "std", "vulkan"),
		          blob("model_order_spirv", "model_order", "spirv", "std", "vulkan"),
		          # the pre-pass's resolve, straightened into its page row
		          blob("model_straighten_vertex_spirv", "model_straighten", "spirv", "std", "vulkan", VERTEX, "vs_main",
		               ["VERTEX_STAGE"]),
		          blob("model_straighten_fragment_spirv", "model_straighten", "spirv", "std", "vulkan", PIXEL,
		               "ps_main", ["FRAGMENT_STAGE"])],
	},
]


def say(text):
	sys.stdout.write(text + "\n")


def find_dxc(kind, override):
	candidates = []
	if override:
		candidates.append(override)
	if kind == "vulkan":
		env = os.environ.get("HB_DXC_VULKAN")
		if env:
			candidates.append(env)
		for sdk in sorted(glob.glob(r"C:\VulkanSDK\*"), reverse=True):
			candidates.append(os.path.join(sdk, "Bin", "dxc.exe"))
		root = os.environ.get("VULKAN_SDK")
		if root:
			candidates.append(os.path.join(root, "Bin", "dxc.exe"))
	else:
		env = os.environ.get("HB_DXC_WINSDK")
		if env:
			candidates.append(env)
		pattern = r"C:\Program Files (x86)\Windows Kits\10\bin\*\x64\dxc.exe"
		candidates.extend(sorted(glob.glob(pattern), reverse=True))
	for path in candidates:
		if os.path.isfile(path):
			return path
	return None


def dxc_version_tag(kind, path):
	if kind == "vulkan":
		found = re.search(r"VulkanSDK[\\/]([^\\/]+)", path)
	else:
		found = re.search(r"Windows Kits[\\/]10[\\/]bin[\\/]([^\\/]+)", path)
	return found.group(1) if found else "unknown"


def command_args(entry):
	head, tail = (DXIL_HEAD, DXIL_TAIL) if entry["kind"] == "dxil" else (SPIRV_HEAD, SPIRV_TAIL)
	defines = []
	for define in entry["defines"]:
		defines.extend(["-D", define])
	return head + defines + tail


def compile_blob(dxc, entry, hlsl_path, workdir):
	out = os.path.join(workdir, entry["name"] + ".bin")
	fill = {"in": hlsl_path, "out": out, "profile": entry["profile"], "entry": entry["entry"]}
	cmd = [dxc] + [a.format(**fill) for a in command_args(entry)]
	try:
		result = subprocess.run(cmd, capture_output=True, text=True)
	except OSError as err:
		raise RuntimeError("dxc could not run for %s: %s" % (entry["name"], err))
	if result.returncode != 0 or not os.path.isfile(out):
		detail = "\n".join("    " + line.rstrip() for line in (result.stderr + result.stdout).splitlines() if line.strip())
		raise RuntimeError("dxc failed for %s (exit %d):\n%s" % (entry["name"], result.returncode, detail))
	with open(out, "rb") as handle:
		return handle.read()


def format_array(name, data, style):
	if style == "c":
		head = "\tinline constexpr std::uint8_t %s[] = {" % name
	else:
		head = "\tinline constexpr std::array<std::uint8_t, %d> %s{" % (len(data), name)
	lines = [head]
	for i in range(0, len(data), BYTES_PER_LINE):
		chunk = data[i:i + BYTES_PER_LINE]
		lines.append("\t\t" + " ".join("0x%02x," % b for b in chunk))
	lines.append("\t};")
	return EOL.join(lines)


def format_hlsl(name, text):
	body = text.replace("\r\n", "\n").replace("\n", EOL)
	return "\tinline constexpr std::string_view %s_hlsl = R\"hlsl(%s%s)hlsl\";" % (name, EOL, body)


def region_re(name):
	return re.compile(r"(// <generated:begin %s>\r\n)(.*?)(\r\n\t// <generated:end %s>)" % (re.escape(name), re.escape(name)), re.S)


INCLUDE_RE = re.compile(r'^[ \t]*#include[ \t]+"([^"]+)"[ \t]*$', re.M)


def read_expanded(path, chain=()):
	"""A shader's text with every local #include "file" replaced by that file's text (recursively, relative to the
	including file), so a text region holds the whole source and an edit to an included file makes it stale too."""
	# one spelling per file, so `a/../b.hlsli` or a case difference still meets the cycle check
	path = os.path.normcase(os.path.normpath(os.path.abspath(path)))
	if path in chain:
		raise SystemExit("include cycle: " + " -> ".join(os.path.basename(p) for p in chain + (path,)))
	with open(path, "rb") as handle:
		text = handle.read().decode("ascii").replace("\r\n", "\n")

	def expand(match):
		included = os.path.join(os.path.dirname(path), match.group(1))
		body = read_expanded(included, chain + (path,)).rstrip("\n")
		return "// %s (expanded by embed_shaders.py)\n%s" % (match.group(0).strip(), body)

	return INCLUDE_RE.sub(expand, text)


def build_regions(config, dxc, workdir, text_only=False):
	regions = {}
	for stem in config["hlsl"]:
		path = os.path.join(HLSL_DIR, stem + ".hlsl")
		regions[stem + "_hlsl"] = format_hlsl(stem, read_expanded(path))
	if text_only:
		return regions
	for entry in config["blobs"]:
		hlsl_path = os.path.join(HLSL_DIR, entry["source"] + ".hlsl")
		data = compile_blob(dxc[entry["dxc"]], entry, hlsl_path, workdir)
		regions[entry["name"]] = format_array(entry["name"], data, entry["style"])
	return regions


def refresh_header(config, regions, check):
	"""0 = up to date or rewritten, 1 = stale under --check, 2 = a marker is missing."""
	header = os.path.join(CLIENT_DIR, config["header"])
	with open(header, "rb") as handle:
		original = handle.read().decode("ascii")
	updated = original
	stale = []
	for name, text in regions.items():
		pattern = region_re(name)
		found = pattern.search(updated)
		if not found:
			say("embed_shaders: markers for '%s' missing in %s" % (name, header))
			return 2
		if found.group(2) != text:
			stale.append(name)
		updated = updated[:found.start(2)] + text + updated[found.end(2):]
	if not stale:
		say("%s is up to date (%d regions)" % (config["header"], len(regions)))
		return 0
	say("%s stale regions: %s" % (config["header"], ", ".join(stale)))
	if check:
		say("%s is STALE; run embed_shaders.py to regenerate" % config["header"])
		return 1
	temp_path = header + ".tmp"
	with open(temp_path, "wb") as handle:
		handle.write(updated.encode("ascii"))
	os.replace(temp_path, header)
	say("%s: rewrote %d region(s)" % (config["header"], len(stale)))
	return 0


def main():
	parser = argparse.ArgumentParser(description="Regenerate the shader blobs embedded in the client's shader headers")
	parser.add_argument("--check", action="store_true", help="exit 1 if a header is stale; write nothing")
	parser.add_argument("--text-only", action="store_true", help="compare/regenerate only the HLSL text regions (no dxc)")
	parser.add_argument("--header", action="append", help="only this header (file name); repeatable")
	parser.add_argument("--dxc-vulkan", help="path to the Vulkan SDK dxc.exe")
	parser.add_argument("--dxc-winsdk", help="path to the Windows SDK dxc.exe")
	parser.add_argument("--allow-dxc-mismatch", action="store_true", help="accept a dxc other than the expected version")
	opts = parser.parse_args()

	configs = HEADERS
	if opts.header:
		known = {config["header"] for config in HEADERS}
		unknown = [name for name in opts.header if name not in known]
		if unknown:
			say("embed_shaders: unknown header(s): %s (known: %s)" % (", ".join(unknown), ", ".join(sorted(known))))
			return 2
		configs = [config for config in HEADERS if config["header"] in opts.header]

	# --check (the build gate) falls back to comparing the HLSL text regions when dxc is absent or not the pinned
	# version: those need no compile. Blobs then go unverified and the run ends with UNVERIFIED_BLOBS if nothing is stale.
	text_only = opts.text_only
	dxc = {"vulkan": find_dxc("vulkan", opts.dxc_vulkan), "winsdk": find_dxc("winsdk", opts.dxc_winsdk)}
	if not text_only:
		problems = []
		for kind, path in dxc.items():
			if path is None:
				problems.append("dxc not found for %s (install the Vulkan SDK / Windows SDK, or pass --dxc-*)" % kind)
				continue
			say("dxc %s: %s" % (kind, path))
			have = dxc_version_tag(kind, path)
			if have != EXPECTED_VERSION[kind] and not opts.allow_dxc_mismatch:
				problems.append("dxc %s version mismatch: found %s, expected %s (pass --allow-dxc-mismatch to override)"
				                % (kind, have, EXPECTED_VERSION[kind]))
		if problems:
			for problem in problems:
				say("embed_shaders: " + problem)
			if not opts.check:
				return 2
			say("embed_shaders: --check compares the HLSL text only; the compiled blobs are NOT verified")
			text_only = True

	worst = 0
	os.makedirs(WORK_ROOT, exist_ok=True)
	for config in configs:
		try:
			with tempfile.TemporaryDirectory(dir=WORK_ROOT) as workdir:
				regions = build_regions(config, dxc, workdir, text_only)
		except RuntimeError as err:
			say("embed_shaders: " + str(err).encode("ascii", "replace").decode("ascii"))
			return 2
		result = refresh_header(config, regions, opts.check)
		if result == 2:
			return 2
		worst = max(worst, result)
	if text_only and worst == 0:
		return UNVERIFIED_BLOBS
	return worst


if __name__ == "__main__":
	sys.exit(main())
