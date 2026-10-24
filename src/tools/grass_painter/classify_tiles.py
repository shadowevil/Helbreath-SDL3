"""Classify EVERY tile in tiles.hba for grass (HB-0741): per-pixel confidence, mask and a review queue.

    python src/tools/grass_painter/classify_tiles.py                 # incremental: only changed tiles
    python src/tools/grass_painter/classify_tiles.py --dry-run       # what would run, nothing written
    python src/tools/grass_painter/classify_tiles.py --sheets 0,4-6 --limit 200 --force --jobs 8

Reads tiles.hba (through hbacli, read only, cached as .npy under build/grass_painter/) and the compiled maps. Writes only
under build/grass_painter/classified/ (throw-away output: a full run takes about 20 s), tab-indented JSON, LF, no empty
lines:
  sheet_NN.json  one line per tile: confidence, grass pixel count, mask rows, the decision and its reason
  review.json    the review queue: tiles that need a human or a careful second look, each with its reasons
  summary.json   per-map counts, run cost
grass_overrides.json (authored by hand checks, read only here) corrects clear misclassifications; reruns keep them.

Incremental: a tile is skipped when its art hash, the classifier VERSION and its context signature are unchanged. The
context signature covers the tile ids around its sampled placements, the art hash of every one of those neighbours (the
field a context-decided tile reads is made of their art), and the art hash of the grass SAMPLE_SET (the palette every
tile is scored against), so repainting a neighbour or a sample tile re-runs the tiles that depended on it. The per-map numbers and the review queue are recomputed every run (cheap).
The classifier itself is grass_classify.py.
"""

import argparse
import hashlib
import json
import multiprocessing
import os
import sys
import time

import numpy

try:
	sys.stdout.reconfigure(encoding="ascii", errors="replace")
except Exception:  # noqa: BLE001
	pass

TOOL_DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOL_DIR)
import grass_data as gd  # noqa: E402 - redirects the shared caches to build/grass_painter
import grass_classify as gc  # noqa: E402

pd = gd.pd
OUT_DIR = gc.RESULTS_DIR
SHEET_COUNT = 41                  # tiles1/00-21 + tiles2/00-18: every sheet a map tile id can name (sheet = (id-1)//1000)
CHUNK = 64                        # tiles per worker task
PROGRESS_SECONDS = 2.0
CONF_DIGITS = 3
SIGNATURE_CHARS = 12              # length of the art and context hashes kept in the results
# the review queue
AROUND_GRASS = 0.5                # "possibly missing": a non-qualifying tile whose map neighbours are this much grass
AROUND_BARE = 0.05                # "disagreement": a qualifying tile whose map neighbours almost never are grass...
AROUND_MIN_USES = 20              # ...over at least this many placements (a lone patch in a few spots is normal)
GREEN_MIN = 0.03                  # "grass-like" for the rare / unplaced reason: mean pixel score past this, a mask...
RARE_CONF_MIN = 0.30              # ...and this confidence (715 rare tiles under it are green flecks on stone or wood)
RARE_MAPS = 2                     # placed on this many maps or fewer...
RARE_USES = 8                     # ...and this many times or fewer: too few placements to check against context (1300
                                  # confident tiles are on only 1-2 maps but placed dozens of times; those are checked)
REASONS = ("borderline", "possibly_missing", "rare_or_unplaced", "disagreement")

_worker = {}


def log(text):
	print(text, flush=True)


def parse_sheets(text):
	out = set()
	for part in text.split(","):
		part = part.strip()
		if "-" in part:
			a, b = part.split("-", 1)
			out.update(range(int(a), int(b) + 1))
		elif part:
			out.add(int(part))
	return sorted(s for s in out if 0 <= s < SHEET_COUNT)


def fmt_seconds(s):
	s = int(s)
	return "{}h{:02d}m".format(s // 3600, s % 3600 // 60) if s >= 3600 else "{}m{:02d}s".format(s // 60, s % 60)


# ---- the maps: uses, maps per tile, a few placements with the tiles around them --------------------------------------
def load_maps():
	maps = {}
	for name in sorted(os.listdir(pd.MAPS_DIR)):
		if name.endswith(".map"):
			maps[name[:-4]] = pd.load_map(os.path.join(pd.MAPS_DIR, name))[0].astype(numpy.int64)
	return maps


def placements(maps, size):
	"""uses[id], per-map uses {map: counts}, and per id up to CONTEXT_PLACEMENTS 5x5 neighbourhoods (0 = off the map),
	one per map, taken from the maps that use it most, at the median placement (not the first, which hugs an edge)."""
	r = gc.CONTEXT_RADIUS
	uses = numpy.zeros(size, numpy.int64)
	per_map, middle = {}, {}
	for name, tiles in maps.items():
		flat = tiles.ravel()
		counts = numpy.bincount(flat, minlength=size)
		uses += counts
		per_map[name] = counts
		order = numpy.argsort(flat, kind="stable")
		ids = flat[order]
		starts = numpy.searchsorted(ids, numpy.arange(size), "left")
		mids = order[numpy.minimum(starts + counts // 2, len(order) - 1)]
		middle[name] = (mids, tiles.shape)
	hoods = {}
	padded = {name: numpy.pad(t, r) for name, t in maps.items()}
	for tid in numpy.nonzero(uses)[0].tolist():
		ranked = sorted(((int(per_map[n][tid]), n) for n in maps if per_map[n][tid]), reverse=True)[:gc.CONTEXT_PLACEMENTS]
		out = []
		for _c, name in ranked:
			mids, (h, w) = middle[name]
			y, x = divmod(int(mids[tid]), w)
			out.append(padded[name][y:y + 2 * r + 1, x:x + 2 * r + 1].ravel().tolist())
		hoods[tid] = out
	return uses, per_map, hoods


def hood_signature(hoods, art_hash_of, palette_sig):
	"""Ids around the placements + each neighbour's art hash + the sample-set hash. Empty hoods: no context to go stale,
	but the palette still applies."""
	if not hoods:
		return hashlib.sha1(palette_sig.encode("ascii")).hexdigest()[:SIGNATURE_CHARS]
	ids = sorted({nid for hood in hoods for nid in hood if nid > 0})
	parts = [json.dumps(hoods), palette_sig] + [art_hash_of(nid) for nid in ids]
	return hashlib.sha1("|".join(parts).encode("ascii")).hexdigest()[:SIGNATURE_CHARS]


# ---- the worker -------------------------------------------------------------------------------------------------------
def worker_init(hbacli):
	art = pd.tile_art_cache(hbacli)
	_worker["art"] = art
	_worker["pal"] = gc.palette([art.art(t) for t in gc.SAMPLE_SET])
	_worker["base"] = {}


def base_of(tid):
	memo = _worker["base"]
	if tid not in memo:
		a = _worker["art"].art(tid) if tid > 0 else None
		memo[tid] = None if a is None else gc.classify_art(a, _worker["pal"])
	return memo[tid]


def field_of(hoods):
	"""Neighbour grass share around the placements: each neighbour counts its mask share when it qualifies alone."""
	if not hoods:
		return None
	centre = (len(hoods[0]) - 1) // 2
	values = []
	for hood in hoods:
		for i, nid in enumerate(hood):
			if i == centre or nid <= 0:
				continue
			b = base_of(nid)
			if b is not None:
				values.append(b["share"] if b["conf"] >= gc.QUALIFY else 0.0)
	return float(numpy.mean(values)) if values else None


def classify_task(task):
	out = []
	for tid, art_sig, ctx_sig, hoods in task:
		res = base_of(tid)
		if res is None:
			continue
		conf, mask, decision, reason, field = res["conf"], res["mask"], "auto", "", None
		if gc.ambiguous(res):
			field = field_of(hoods)
			conf, mask, reason = gc.decide(res, field)
			decision = "context"
		px = int(mask.sum())
		rec = {"id": tid, "art": art_sig, "v": gc.VERSION, "ctx": ctx_sig, "conf": round(conf, CONF_DIGITS),
			"base": round(res["conf"], CONF_DIGITS), "match": round(res["match"], CONF_DIGITS),
			"green": round(res["green"], CONF_DIGITS), "px": px, "fine": res["fine"],
			"flowers": int(res["flowers"].sum()), "decision": decision}
		if reason:
			rec["reason"] = reason
		if field is not None:
			rec["field"] = round(field, CONF_DIGITS)
		if px:
			rec["rows"] = gc.mask_rows(mask)
		out.append(rec)
	if len(_worker["base"]) > 4000:     # neighbours are memoised per worker; keep it bounded
		_worker["base"].clear()
	return out


# ---- results on disk ----------------------------------------------------------------------------------------------------
def sheet_path(sheet):
	return os.path.join(OUT_DIR, "sheet_%02d.json" % sheet)


def read_sheet(sheet):
	path = sheet_path(sheet)
	if not os.path.isfile(path):
		return {}
	with open(path, encoding="utf-8") as handle:
		return {int(r["id"]): r for r in json.load(handle)["tiles"]}


def write_json_lines(path, head, key, rows):
	"""Tab indent, one record per line, no empty lines, LF (the authored-JSON rule); atomic replace."""
	lines = ["{"] + ['\t"{}": {},'.format(k, json.dumps(v)) for k, v in head.items()] + ['\t"{}": ['.format(key)]
	body = ",\n".join("\t\t" + json.dumps(r, separators=(", ", ": ")) for r in rows)
	if body:
		lines.append(body)
	lines += ["\t]", "}"]
	tmp = path + ".tmp"
	with open(tmp, "w", encoding="utf-8", newline="\n") as handle:
		handle.write("\n".join(lines) + "\n")
	os.replace(tmp, path)


# ---- the review queue and the per-map numbers ---------------------------------------------------------------------------
def around_share(maps, size, qualify_share):
	"""Per tile id: the mean, over every placement, of its 4 neighbours' qualifying grass share."""
	total, count = numpy.zeros(size), numpy.zeros(size)
	for tiles in maps.values():
		q = numpy.pad(qualify_share[tiles], 1)
		n = (q[:-2, 1:-1] + q[2:, 1:-1] + q[1:-1, :-2] + q[1:-1, 2:]) / 4.0
		total += numpy.bincount(tiles.ravel(), weights=n.ravel(), minlength=size)
		count += numpy.bincount(tiles.ravel(), minlength=size)
	return numpy.where(count > 0, total / numpy.maximum(count, 1), 0.0)


def review_queue(records, maps, uses, per_map, size, overrides):
	qualify = numpy.zeros(size)
	for t, r in records.items():
		if r["conf"] >= gc.QUALIFY and t < size:
			qualify[t] = r["px"] / (gc.TILE * gc.TILE)
	around = around_share(maps, size, qualify)
	map_count = numpy.zeros(size, numpy.int64)
	for counts in per_map.values():
		map_count += counts > 0
	items = []
	for t, r in records.items():
		if t in overrides:
			continue
		reasons, notes = [], []
		u = int(uses[t]) if t < size else 0
		a = float(around[t]) if t < size else 0.0
		# borderline: the final score is in the band, or the context decided it (the tile alone was in the band, or the
		# context moved it across the bar). A flower check that left a clearly qualifying tile qualifying is not a decision.
		in_band = gc.BORDERLINE_LOW <= r["conf"] < gc.QUALIFY
		decided = r["decision"] == "context" and (gc.BORDERLINE_LOW <= r["base"] < gc.QUALIFY
			or (r["base"] >= gc.QUALIFY) != (r["conf"] >= gc.QUALIFY))
		if in_band or decided:
			reasons.append("borderline")
			notes.append(r.get("reason") or "confidence {:.0f}%".format(r["conf"] * 100))
		if r["conf"] < gc.QUALIFY and u and a >= AROUND_GRASS:
			reasons.append("possibly_missing")
			notes.append("neighbours {:.0f}% grass on its placements".format(a * 100))
		grassy = r["green"] >= GREEN_MIN and r["px"] > 0 and r["conf"] >= RARE_CONF_MIN
		checked = r["conf"] >= gc.QUALIFY and a >= AROUND_GRASS     # its few placements already sit in grass
		if grassy and not checked and u <= RARE_USES and (map_count[t] if t < size else 0) <= RARE_MAPS:
			reasons.append("rare_or_unplaced")
			notes.append("unplaced" if not u else "{} placement(s) on {} map(s)".format(u, int(map_count[t])))
		has_field = r["decision"] == "context" and r.get("field") is not None
		if has_field and r["base"] >= gc.BORDERLINE_LOW and r["field"] < gc.CONTEXT_BARE:
			reasons.append("disagreement")
			notes.append("looks like grass, the tiles around it are not")
		elif has_field and r["base"] < gc.QUALIFY <= r["conf"]:
			reasons.append("disagreement")
			notes.append("the field around lifted it over the bar")
		elif r["conf"] >= gc.QUALIFY and u >= AROUND_MIN_USES and a < AROUND_BARE:
			reasons.append("disagreement")
			notes.append("qualifies, but its map neighbours are almost never grass")
		if reasons:
			items.append({"id": t, "reasons": reasons, "note": "; ".join(notes), "conf": r["conf"], "uses": u,
				"around": round(a, CONF_DIGITS)})
	items.sort(key=lambda i: (REASONS.index(i["reasons"][0]), -i["uses"], i["id"]))
	counts = {k: sum(1 for i in items if k in i["reasons"]) for k in REASONS}
	return items, counts, around


def main():
	parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument("--hbacli", default=os.environ.get(pd.HBACLI_ENV, pd.HBACLI_DEFAULT))
	parser.add_argument("--sheets", default="0-{}".format(SHEET_COUNT - 1), help="sheets to classify, e.g. 0,4-6")
	parser.add_argument("--limit", type=int, default=0, help="classify at most this many tiles (testing)")
	parser.add_argument("--force", action="store_true", help="re-run tiles even when nothing changed")
	parser.add_argument("--dry-run", action="store_true", help="report what would run; write nothing")
	parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 2))
	args = parser.parse_args()
	started = time.time()
	sheets = parse_sheets(args.sheets)
	os.makedirs(OUT_DIR, exist_ok=True)
	art = pd.tile_art_cache(args.hbacli)
	log("loading {} sheet(s) (first run extracts them with hbacli)...".format(SHEET_COUNT))
	frame_counts = {}
	for s in range(SHEET_COUNT):      # every sheet: neighbours and the queue need all of them, not only --sheets
		loaded = art.sheet(s)
		frame_counts[s] = 0 if loaded is None else len(loaded[1])
	size = SHEET_COUNT * pd.TILES_PER_SHEET + 1
	maps = load_maps()
	uses, per_map, hoods = placements(maps, size)
	log("maps: {}; tile ids placed: {}".format(len(maps), int((uses[1:] > 0).sum())))
	records = {}
	for s in range(SHEET_COUNT):
		records.update(read_sheet(s))
	todo, skipped, per_sheet = [], 0, {}
	art_hashes = {}

	def art_hash_of(neighbour):
		if neighbour not in art_hashes:
			found = art.art(neighbour)
			art_hashes[neighbour] = "none" if found is None else gc.art_hash(found)
		return art_hashes[neighbour]
	palette_sig = hashlib.sha1("|".join(art_hash_of(t) for t in gc.SAMPLE_SET).encode("ascii")).hexdigest()[:SIGNATURE_CHARS]
	for s in sheets:
		for f in range(frame_counts[s]):
			tid = s * pd.TILES_PER_SHEET + f + 1
			a = art.art(tid)
			if a is None:
				continue
			art_sig, h = gc.art_hash(a), hoods.get(tid, [])
			ctx_sig = hood_signature(h, art_hash_of, palette_sig)
			old = records.get(tid)
			if not args.force and old and old["art"] == art_sig and old["v"] == gc.VERSION and old["ctx"] == ctx_sig:
				skipped += 1
				continue
			todo.append((tid, art_sig, ctx_sig, h))
			per_sheet[s] = per_sheet.get(s, 0) + 1
	if args.limit:
		todo = todo[:args.limit]
	log("sheets {}: {} tile(s) to classify, {} unchanged".format(args.sheets, len(todo), skipped))
	if args.dry_run:
		for s in sorted(per_sheet):
			log("  sheet {:>2}: {} to classify".format(s, per_sheet[s]))
		log("dry run: nothing written")
		return
	tasks = [todo[i:i + CHUNK] for i in range(0, len(todo), CHUNK)]
	done, last, t0 = 0, 0.0, time.time()
	touched = set()
	jobs = max(1, min(args.jobs, len(tasks)))
	if tasks:
		log("classifying on {} process(es)...".format(jobs))
		with multiprocessing.Pool(jobs, initializer=worker_init, initargs=(args.hbacli,)) as pool:
			for out in pool.imap_unordered(classify_task, tasks):
				for rec in out:
					records[rec["id"]] = rec
					touched.add((rec["id"] - 1) // pd.TILES_PER_SHEET)
				done += len(out)
				now = time.time()
				if now - last >= PROGRESS_SECONDS:
					last = now
					rate = done / max(1e-6, now - t0)
					log("  {}/{} tiles  {:.0f}%  {:.0f} tiles/s  eta {}".format(done, len(todo), 100.0 * done / len(todo), rate,
						fmt_seconds((len(todo) - done) / max(rate, 1e-6))))
	classify_seconds = time.time() - t0
	for s in sorted(touched):
		rows = sorted((r for r in records.values() if (r["id"] - 1) // pd.TILES_PER_SHEET == s), key=lambda r: r["id"])
		write_json_lines(sheet_path(s), {"version": gc.VERSION, "sheet": s}, "tiles", rows)
	# overrides, then the queue and the per-map numbers, over every tile on disk
	overrides = gc.read_overrides()
	final = {t: (gc.apply_override(r, overrides[t]) if t in overrides else r) for t, r in records.items()}
	items, counts, _around = review_queue(final, maps, uses, per_map, size, overrides)
	write_json_lines(os.path.join(OUT_DIR, "review.json"), {"version": gc.VERSION, "counts": counts,
		"overrides": len(overrides)}, "items", items)
	per_map_rows = []
	for name, counts_m in sorted(per_map.items()):
		ids = numpy.nonzero(counts_m)[0].tolist()
		q = [t for t in ids if t in final and final[t]["conf"] >= gc.QUALIFY]
		per_map_rows.append({"map": name, "tiles": len(ids), "qualified": len(q)})
	qualified = sum(1 for r in final.values() if r["conf"] >= gc.QUALIFY)
	unplaced = [t for t in final if t >= size or not uses[t]]
	cost = 1000.0 * classify_seconds / max(1, done)
	summary = {"version": gc.VERSION, "tiles": len(final), "qualified": qualified, "unplaced": len(unplaced),
		"unplaced_qualified": sum(1 for t in unplaced if final[t]["conf"] >= gc.QUALIFY),
		"last_run": {"classified": done, "seconds": round(time.time() - started, 1), "ms_per_tile": round(cost, 2)}}
	write_json_lines(os.path.join(OUT_DIR, "summary.json"), summary, "maps", per_map_rows)
	log("tiles on disk: {}; qualifying (>= {:.0f}%): {}; unplaced: {} ({} qualifying)".format(len(final),
		gc.QUALIFY * 100, qualified, len(unplaced), summary["unplaced_qualified"]))
	log("review queue: " + ", ".join("{} {}".format(k, v) for k, v in counts.items()) + " ({} items)".format(len(items)))
	log("classified {} tile(s) in {}; {:.2f} ms per tile (wall, {} process(es)); total run {}".format(done,
		fmt_seconds(classify_seconds), cost, jobs, fmt_seconds(time.time() - started)))


if __name__ == "__main__":
	main()
