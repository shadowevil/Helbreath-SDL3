#!/usr/bin/env python
"""embed_shaders.py - compile src/client/shaders/*.hlsl and regenerate the embedded blobs in
src/client/light_shaders.h (HB-0343).

Each shader's HLSL string and each DXIL / SPIR-V byte array sits between generated-region markers:

    // <generated:begin NAME>
    ...
    // <generated:end NAME>

Only the text between a pair of markers is ever rewritten. The commands are the ones the header
documents (dxil_build_command / spirv_build_command), verbatim, with the input and output paths filled in.

    python src/tools/scripts/embed_shaders.py            regenerate the header in place
    python src/tools/scripts/embed_shaders.py --check    exit 1 if the header is stale (writes nothing)
    python src/tools/scripts/embed_shaders.py --dxc-vulkan PATH --dxc-winsdk PATH   override dxc discovery

dxc is found, never downloaded: the Vulkan SDK's (needed for SPIR-V) and the Windows SDK's (DXIL).
Environment overrides: HB_DXC_VULKAN, HB_DXC_WINSDK. Output is ASCII only.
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
HEADER = os.path.join(ROOT, "src", "client", "light_shaders.h")
HLSL_DIR = os.path.join(ROOT, "src", "client", "shaders")

# dxc versions the shipped blobs were reproduced with; a different dxc may emit different bytes.
EXPECTED_VERSION = {"vulkan": "1.4.357.0", "winsdk": "10.0.26100.0"}

BYTES_PER_LINE = 12
EOL = "\r\n"  # the header is CRLF

# The documented commands (light_shaders.h: dxil_build_command / spirv_build_command); {in} / {out} filled in.
DXIL_ARGS = ["-T", "ps_6_0", "-E", "main", "-Fo", "{out}", "{in}"]
SPIRV_ARGS = ["-T", "ps_6_0", "-E", "main", "-spirv", "-fspv-flatten-resource-arrays",
              "-fspv-preserve-bindings", "-fspv-preserve-interface", "-Fo", "{out}", "{in}"]

# (shader, kind, array style, which dxc). style: "c" = `std::uint8_t name[] = {`, "std" = `std::array<..., N> name{`.
# HB-0343: column_depth_dxil is pinned to the Vulkan SDK dxc because that is the compiler that reproduces its
# shipped bytes; the other DXIL blobs reproduce with the Windows SDK dxc. Switching it to the Windows SDK dxc
# changes the blob (12 bytes shorter) - a user decision, pending - so the table records it rather than "fixing" it.
SHADERS = ["light_probe", "light_depth", "column_depth", "walk_behind", "bubble_fade"]
BLOBS = [
	("light_probe", "dxil", "c", "winsdk"),
	("light_depth", "spirv", "c", "vulkan"),
	("light_depth", "dxil", "c", "winsdk"),
	("column_depth", "spirv", "std", "vulkan"),
	("column_depth", "dxil", "std", "vulkan"),
	("walk_behind", "spirv", "std", "vulkan"),
	("walk_behind", "dxil", "std", "winsdk"),
	("bubble_fade", "spirv", "std", "vulkan"),
	("bubble_fade", "dxil", "std", "winsdk"),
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


def compile_blob(dxc, args, hlsl_path, workdir, tag):
	out = os.path.join(workdir, tag + ".bin")
	cmd = [dxc] + [a.format(**{"in": hlsl_path, "out": out}) for a in args]
	try:
		result = subprocess.run(cmd, capture_output=True, text=True)
	except OSError as err:
		raise RuntimeError("dxc could not run for %s: %s" % (tag, err))
	if result.returncode != 0 or not os.path.isfile(out):
		raise RuntimeError("dxc failed for %s: %s" % (tag, (result.stderr or result.stdout).strip()))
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


def main():
	parser = argparse.ArgumentParser(description="Regenerate the shader blobs in light_shaders.h")
	parser.add_argument("--check", action="store_true", help="exit 1 if the header is stale; write nothing")
	parser.add_argument("--dxc-vulkan", help="path to the Vulkan SDK dxc.exe")
	parser.add_argument("--dxc-winsdk", help="path to the Windows SDK dxc.exe")
	parser.add_argument("--allow-dxc-mismatch", action="store_true", help="accept a dxc other than the expected version")
	opts = parser.parse_args()

	with open(HEADER, "rb") as handle:
		original = handle.read().decode("ascii")

	dxc = {"vulkan": find_dxc("vulkan", opts.dxc_vulkan), "winsdk": find_dxc("winsdk", opts.dxc_winsdk)}
	missing = [k for k, v in dxc.items() if v is None]
	if missing:
		say("embed_shaders: dxc not found for: %s (install the Vulkan SDK / Windows SDK, or pass --dxc-*); nothing done"
			% ", ".join(missing))
		return 2
	for kind, path in dxc.items():
		say("dxc %s: %s" % (kind, path))
		have = dxc_version_tag(kind, path)
		if have != EXPECTED_VERSION[kind] and not opts.allow_dxc_mismatch:
			say("embed_shaders: dxc %s version mismatch: found %s, expected %s (pass --allow-dxc-mismatch to override)"
				% (kind, have, EXPECTED_VERSION[kind]))
			return 2

	regions = {}
	for name in SHADERS:
		path = os.path.join(HLSL_DIR, name + ".hlsl")
		with open(path, "rb") as handle:
			regions[name + "_hlsl"] = format_hlsl(name, handle.read().decode("ascii"))

	try:
		with tempfile.TemporaryDirectory() as workdir:
			for shader, kind, style, which in BLOBS:
				hlsl_path = os.path.join(HLSL_DIR, shader + ".hlsl")
				args = DXIL_ARGS if kind == "dxil" else SPIRV_ARGS
				name = "%s_%s" % (shader, kind)
				data = compile_blob(dxc[which], args, hlsl_path, workdir, name)
				regions[name] = format_array(name, data, style)
	except RuntimeError as err:
		say("embed_shaders: " + str(err).encode("ascii", "replace").decode("ascii"))
		return 2

	updated = original
	stale = []
	for name, text in regions.items():
		pattern = region_re(name)
		found = pattern.search(updated)
		if not found:
			say("embed_shaders: markers for '%s' missing in %s" % (name, HEADER))
			return 2
		if found.group(2) != text:
			stale.append(name)
		updated = updated[:found.start(2)] + text + updated[found.end(2):]

	if not stale:
		say("light_shaders.h is up to date (%d regions)" % len(regions))
		return 0
	say("stale regions: %s" % ", ".join(stale))
	if opts.check:
		say("light_shaders.h is STALE; run embed_shaders.py to regenerate")
		return 1
	temp_path = HEADER + ".tmp"
	with open(temp_path, "wb") as handle:
		handle.write(updated.encode("ascii"))
	os.replace(temp_path, HEADER)
	say("rewrote %d region(s)" % len(stale))
	return 0


if __name__ == "__main__":
	sys.exit(main())
