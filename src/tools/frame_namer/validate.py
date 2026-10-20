"""Manifest validation. Errors block a save; warnings are shown and allowed.

Names resolve per sheet (user 2026-10-20), so uniqueness is checked inside one manifest only.
"""

import frame_config as cfg


def _is_index(value):
	return isinstance(value, int) and not isinstance(value, bool)


def validate(manifest, frame_count):
	"""({'errors': [...], 'warnings': [...]}) for one manifest against its sheet's frame count."""
	errors = []
	warnings = []
	frames = manifest.get("frames", {})
	ranges = manifest.get("ranges", {})
	if not isinstance(frames, dict) or not isinstance(ranges, dict):
		return {"errors": ["frames and ranges must be objects"], "warnings": []}

	names = list(frames) + list(ranges)
	for name in names:
		if not cfg.NAME_PATTERN.match(name):
			errors.append("name '{}' is not snake_case (lowercase letters, digits, underscore; starts with a letter)".format(name))
	for name in set(frames) & set(ranges):
		errors.append("name '{}' is used by both a frame and a range".format(name))

	by_index = {}
	for name, index in frames.items():
		if not _is_index(index) or index < 0 or index >= frame_count:
			errors.append("frame '{}' index {} is outside 0..{}".format(name, index, frame_count - 1))
			continue
		by_index.setdefault(index, []).append(name)
	for index, owners in sorted(by_index.items()):
		if len(owners) > 1:
			warnings.append("frames {} share index {} (aliases are allowed, check they are intended)".format(
				", ".join(sorted(owners)), index))

	spans = {}
	for name, body in ranges.items():
		if not isinstance(body, dict) or not _is_index(body.get("start")) or not _is_index(body.get("count")):
			errors.append("range '{}' needs integer start and count".format(name))
			continue
		start, count = body["start"], body["count"]
		if start < 0 or count < 1 or start + count > frame_count:
			errors.append("range '{}' covers {}..{} but the sheet has {} frames".format(
				name, start, start + count - 1, frame_count))
			continue
		order = body.get("order")
		if order is not None:
			if not isinstance(order, list) or len(order) != count:
				errors.append("range '{}' has {} order labels for {} frames".format(
					name, len(order) if isinstance(order, list) else 0, count))
			else:
				for label in order:
					if not isinstance(label, str) or not cfg.NAME_PATTERN.match(label):
						errors.append("range '{}' order label '{}' is not snake_case".format(name, label))
				if len(set(order)) != len(order):
					errors.append("range '{}' repeats an order label".format(name))
		spans[name] = (start, start + count)

	ordered = sorted(spans.items(), key=lambda item: item[1])
	for position, (name, (start, end)) in enumerate(ordered):
		for other, (other_start, other_end) in ordered[position + 1:]:
			if other_start < end:
				errors.append("ranges '{}' ({}..{}) and '{}' ({}..{}) overlap".format(
					name, start, end - 1, other, other_start, other_end - 1))
	for name, (start, end) in spans.items():
		inside = sorted(frame for frame, index in frames.items() if _is_index(index) and start <= index < end)
		if inside:
			warnings.append("range '{}' contains named frames: {}".format(name, ", ".join(inside)))
	return {"errors": errors, "warnings": warnings}


def normalize(manifest, sheet):
	"""The stored form: sheet, frames sorted by index then name, ranges sorted by start. No tool-only fields."""
	frames = manifest.get("frames", {})
	ranges = manifest.get("ranges", {})
	body = {"sheet": sheet, "frames": {name: frames[name] for name in sorted(frames, key=lambda n: (frames[n], n))}}
	if ranges:
		body["ranges"] = {}
		for name in sorted(ranges, key=lambda n: (ranges[n]["start"], n)):
			entry = {"start": ranges[name]["start"], "count": ranges[name]["count"]}
			if ranges[name].get("order"):
				entry["order"] = list(ranges[name]["order"])
			body["ranges"][name] = entry
	return body
