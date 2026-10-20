"""Convert sound files (FLAC, WAV, MP3, AIFF, Ogg, ...) to Ogg Vorbis, the only format the client plays.

Usage:
	python src/tools/scripts/convert_to_ogg.py <file-or-folder> [...] [--out DIR] [--quality Q] [--overwrite]

A folder converts every sound file directly inside it. Output goes next to each source unless --out is given.
An input that is already Ogg Vorbis is copied byte for byte, never re-encoded.
Needs: python -m pip install soundfile
"""

import argparse
import pathlib
import shutil
import sys

import soundfile

# Vorbis quality 0..1, higher is better; 0.9 is near-transparent for game sound effects.
DEFAULT_QUALITY = 0.9
SOUND_SUFFIXES = {".flac", ".wav", ".mp3", ".aiff", ".aif", ".ogg", ".oga", ".opus", ".au", ".caf", ".w64"}
OGG_SUFFIX = ".ogg"


def collect_inputs(paths):
	files = []
	for raw in paths:
		path = pathlib.Path(raw)
		if path.is_dir():
			files.extend(sorted(p for p in path.iterdir() if p.is_file() and p.suffix.lower() in SOUND_SUFFIXES))
		elif path.is_file():
			files.append(path)
		else:
			raise FileNotFoundError(f"not found: {path}")
	return files


def is_ogg_vorbis(path):
	try:
		info = soundfile.info(str(path))
	except RuntimeError:
		return False
	return info.format == "OGG" and info.subtype == "VORBIS"


def convert(source, target, quality):
	if is_ogg_vorbis(source):
		shutil.copyfile(source, target)
		return "copied"
	data, rate = soundfile.read(str(source), always_2d=True)
	# libsndfile's compression level is the inverse of Vorbis quality.
	soundfile.write(str(target), data, rate, format="OGG", subtype="VORBIS", compression_level=1.0 - quality)
	return "encoded"


def main():
	parser = argparse.ArgumentParser(description="Convert sound files to Ogg Vorbis.")
	parser.add_argument("inputs", nargs="+", help="files or folders")
	parser.add_argument("--out", help="output folder (default: beside each source)")
	parser.add_argument("--quality", type=float, default=DEFAULT_QUALITY, help="Vorbis quality 0..1 (default 0.9)")
	parser.add_argument("--overwrite", action="store_true", help="replace existing .ogg outputs")
	args = parser.parse_args()

	if not 0.0 <= args.quality <= 1.0:
		parser.error("--quality must be between 0 and 1")

	out_dir = pathlib.Path(args.out) if args.out else None
	if out_dir:
		out_dir.mkdir(parents=True, exist_ok=True)

	failures = 0
	for source in collect_inputs(args.inputs):
		target = (out_dir or source.parent) / (source.stem + OGG_SUFFIX)
		if target.resolve() == source.resolve():
			print(f"skip  {source} (already the output)")
			continue
		if target.exists() and not args.overwrite:
			print(f"skip  {target} exists (use --overwrite)")
			continue
		try:
			action = convert(source, target, args.quality)
		except (RuntimeError, soundfile.LibsndfileError) as error:
			failures += 1
			print(f"FAIL  {source}: {error}")
			continue
		print(f"{action}  {source} -> {target}")

	return 1 if failures else 0


if __name__ == "__main__":
	sys.exit(main())
