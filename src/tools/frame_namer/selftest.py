"""Self-test for the frame namer: python src/tools/frame_namer/selftest.py

Every write goes to a scratch COPY of general.hba under working/.claude-working/frame_namer/selftest/, deleted
afterwards. The real stage archives are only read (and their stamp is checked unchanged at the end). backup.ps1 is
replaced by a recorder, and the Workbench by fake transports, so no change set and no live Workbench call happens.
"""

import http.client
import json
import os
import shutil
import sys
import threading
import time
from http.server import ThreadingHTTPServer

import frame_config as cfg
import hba_frames
import seed
import serve
import validate

SELFTEST_DIR = os.path.join(cfg.WORK_DIR, "selftest")
SHEET = "sprites/ui_widgets/00"
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
FAKE_TOKEN = "selftest-token"

results = []


def check(label, condition, detail=""):
	results.append((label, bool(condition)))
	print("{} {}{}".format("ok  " if condition else "FAIL", label, (" - " + detail) if detail and not condition else ""))


def expect_error(label, code, function):
	try:
		function()
	except hba_frames.frame_error as error:
		check(label, error.code == code, "got " + error.code)
		return error
	check(label, False, "no error raised")
	return None


def test_validate():
	good = {"frames": {"a_b": 0, "c": 1}, "ranges": {"r": {"start": 2, "count": 3, "order": ["x", "y", "z"]}}}
	check("validate: clean manifest has no errors", not validate.validate(good, 10)["errors"])
	cases = [
		("bad snake_case", {"frames": {"Bad-Name": 0}, "ranges": {}}),
		("index out of range", {"frames": {"a": 10}, "ranges": {}}),
		("negative index", {"frames": {"a": -1}, "ranges": {}}),
		("range past the end", {"frames": {}, "ranges": {"r": {"start": 8, "count": 3}}}),
		("order length mismatch", {"frames": {}, "ranges": {"r": {"start": 0, "count": 2, "order": ["a"]}}}),
		("range overlap", {"frames": {}, "ranges": {"r": {"start": 0, "count": 4}, "s": {"start": 3, "count": 2}}}),
		("frame and range share a name", {"frames": {"r": 0}, "ranges": {"r": {"start": 3, "count": 2}}}),
		("repeated order label", {"frames": {}, "ranges": {"r": {"start": 0, "count": 2, "order": ["a", "a"]}}}),
		("non-integer index", {"frames": {"a": 1.5}, "ranges": {}}),
	]
	for label, manifest in cases:
		check("validate: error for " + label, validate.validate(manifest, 10)["errors"])
	warned = validate.validate({"frames": {"inside": 3, "twin": 3}, "ranges": {"r": {"start": 2, "count": 3}}}, 10)
	check("validate: alias and named-frame-in-range are warnings, not errors", not warned["errors"] and len(warned["warnings"]) == 2)
	body = validate.normalize({"frames": {"z": 5, "a": 5, "m": 1}, "ranges": {"r": {"start": 7, "count": 2}}}, SHEET)
	check("normalize: frames sorted by index then name", list(body["frames"]) == ["m", "a", "z"])


def test_seed():
	result = seed.seed_all()
	sheets = result["sheets"]
	check("seed: every frame enum in the header is mapped", not result["unmapped"], str(result["unmapped"]))
	kit = sheets.get(SHEET, {}).get("frames", {})
	check("seed: hud_set frame has its header index", kit.get("hud_exp_fill") == 13)
	check("seed: hud_set (sheet 00) holds the hud enum only", sheets[SHEET]["enums"] == ["ui_widgets.hud_frame"])
	check("seed: bigmap is sheet 04", "ui_widgets.bigmap_frame" in sheets.get("sprites/ui_widgets/04", {}).get("enums", []))
	check("seed: mastery and status icons are on their own sheets",
		"sprites/mastery_icons/00" in sheets and "sprites/status_icons/00" in sheets)
	check("seed: about 100 frames in all (the family sheets are addressed by helpers, not named)", sum(len(v["frames"]) for v in sheets.values()) > 90)
	check("seed: suggested ranges are a list (the hud sheet has no 9-slice run)", isinstance(sheets[SHEET]["suggested_ranges"], list))
	check("seed: aliases are not frames", "content_box" not in kit and "buttons" not in kit)
	check("manifest_entry: per sheet", cfg.manifest_entry(SHEET) == "data/frames/ui_widgets_00.json")


def write_settings(directory, with_token=True):
	path = os.path.join(directory, "settings.json")
	body = {"IntegrationPort": 4000}
	if with_token:
		body["IntegrationToken"] = FAKE_TOKEN
	with open(path, "w", encoding="utf-8") as handle:
		json.dump(body, handle)
	return path


def fake_workbench(archives):
	"""A transport that answers like the Workbench's MCP, and records every method it was asked for."""
	calls = []

	def transport(body, session):
		calls.append(body.get("method") + (":" + body["params"]["name"] if body.get("method") == "tools/call" else ""))
		if body.get("method") == "tools/call":
			text = json.dumps({"archives": archives})
			return {"result": {"content": [{"type": "text", "text": text}]}}, "s1"
		return {}, "s1"
	transport.calls = calls
	return transport


def test_guard(directory):
	archive = os.path.join(directory, "general.hba")
	settings = write_settings(directory)
	other = fake_workbench([{"path": r"C:\somewhere\items.hba", "dirty": False}])
	check("guard: Workbench lists other archives -> not_open",
		hba_frames.workbench_guard(settings, other).check(archive)["state"] == "not_open")
	check("guard: only initialize, initialized and get_state are sent",
		other.calls == ["initialize", "notifications/initialized", "tools/call:get_state"], str(other.calls))
	mine = fake_workbench([{"path": archive.upper(), "dirty": True}])
	check("guard: Workbench lists this archive -> open", hba_frames.workbench_guard(settings, mine).check(archive)["state"] == "open")
	check("guard: no token file -> unknown",
		hba_frames.workbench_guard(os.path.join(directory, "missing.json"), other).check(archive)["state"] == "unknown")
	check("guard: token file without a token -> unknown",
		hba_frames.workbench_guard(write_settings(directory, False), other).check(archive)["state"] == "unknown")

	def refuse(body, session):
		raise ConnectionRefusedError("down")
	check("guard: unreachable Workbench -> unknown, never a pass",
		hba_frames.workbench_guard(settings, refuse).check(archive)["state"] == "unknown")

	def garbage(body, session):
		return {"result": {"content": [{"type": "text", "text": "not json"}]}}, "s1"
	check("guard: unreadable answer -> unknown", hba_frames.workbench_guard(settings, garbage).check(archive)["state"] == "unknown")
	check("guard: SSE framing is read", hba_frames.workbench_guard.parse_body('event: message\ndata: {"a": 1}\n') == {"a": 1})
	os.remove(settings)


class fixed_guard:
	def __init__(self, state):
		self.state = state
		self.asked = 0

	def check(self, archive_path):
		self.asked += 1
		return {"state": self.state, "detail": "fake guard says " + self.state}


def remove_folder(folder):
	"""Deletes one folder's files by exact path, then the folder (no recursion, no wildcard)."""
	if os.path.isdir(folder):
		for item in os.listdir(folder):
			path = os.path.join(folder, item)
			if os.path.isfile(path):
				os.remove(path)
		if not os.listdir(folder):
			os.rmdir(folder)


def make_dummy_archive_dir(name):
	folder = os.path.join(SELFTEST_DIR, name)
	os.makedirs(folder, exist_ok=True)
	with open(os.path.join(folder, "x.hba"), "wb") as handle:
		handle.write(b"x")                                  # path_of only needs the file to exist
	return folder


def test_draft_paths():
	data_dir = make_dummy_archive_dir("draftdata")
	cfg.DRAFT_DIR = os.path.join(SELFTEST_DIR, "drafts")
	state = serve.tool_state(data_dir, os.path.join(SELFTEST_DIR, "draftcache"))
	draft = {"manifest": {"frames": {}, "ranges": {}}, "seeded": []}
	back = chr(92)
	escapes = [("x.hba", "sprites/../../evil"), ("x.hba", "../evil"), ("x.hba", "sprites/a.b"), ("x.hba", "Sprites/A/00"),
		("x.hba", "sprites/a/00" + back + ".." + back + "evil"), (".." + back + "x.hba", "sprites/a/00"), ("../x.hba", "sprites/a/00"),
		("c:x.hba", "sprites/a/00"), ("nope.hba", "sprites/a/00"), ("x.txt", "sprites/a/00")]
	for archive, sheet in escapes:
		label = "{!r} {!r}".format(archive, sheet)
		try:
			state.save_draft(archive, sheet, draft)
			check("draft write refused: " + label, False, "accepted")
		except hba_frames.frame_error as error:
			check("draft write refused: " + label, error.code in ("bad_sheet", "bad_archive", "no_archive", "bad_request"))
		try:
			state.clear_draft(archive, sheet)
			check("draft delete refused: " + label, False, "accepted")
		except hba_frames.frame_error:
			check("draft delete refused: " + label, True)
	check("draft: nothing written outside the draft folder",
		not os.path.exists(os.path.join(SELFTEST_DIR, "evil.json")) and not os.path.isdir(os.path.join(SELFTEST_DIR, "evil")))
	state.save_draft("x.hba", "sprites/a/00", draft)
	written = serve.draft_path(state.store, "x.hba", "sprites/a/00")
	check("draft: keys of sheets that fold to one file name stay distinct",
		serve.draft_path(state.store, "x.hba", "sprites/a_b/00") != serve.draft_path(state.store, "x.hba", "sprites/a/b_00"))
	check("draft: a valid draft lands inside the draft folder", os.path.isfile(written))
	state.save_draft("x.hba", "sprites/a/00", None)
	check("draft: null clears it", not os.path.isfile(written))
	state.clear_draft("x.hba", "sprites/a/00")
	check("draft: deleting an already-gone draft is fine", True)
	expect_error("sheet with a trailing newline refused", "bad_sheet", lambda: hba_frames.check_sheet("sprites/a/00" + chr(10)))
	check("name with a trailing newline is not snake_case", validate.validate({"frames": {"a" + chr(10): 0}, "ranges": {}}, 5)["errors"] != [])
	for folder in (data_dir, cfg.DRAFT_DIR, os.path.join(SELFTEST_DIR, "draftcache", "archives"), os.path.join(SELFTEST_DIR, "draftcache")):
		remove_folder(folder)


def http_status(port, method, path, headers, body=None):
	connection = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
	connection.request(method, path, body=body, headers=headers)
	status = connection.getresponse().status
	connection.close()
	return status


def test_request_guards():
	data_dir = make_dummy_archive_dir("httpdata")
	serve.handler.state = serve.tool_state(data_dir, os.path.join(SELFTEST_DIR, "httpcache"))
	server = ThreadingHTTPServer(("127.0.0.1", 0), serve.handler)
	port = server.server_address[1]
	threading.Thread(target=server.serve_forever, daemon=True).start()
	good_host = {"Host": "127.0.0.1:{}".format(port)}
	json_post = dict(good_host, **{"Content-Type": "application/json"})
	body = json.dumps({"archive": "x.hba", "sheet": "sprites/../../evil", "draft": None})
	try:
		check("http: loopback Host answers", http_status(port, "GET", "/api/health", good_host) == serve.HTTP_OK)
		check("http: localhost Host answers", http_status(port, "GET", "/api/health", {"Host": "localhost:{}".format(port)}) == serve.HTTP_OK)
		check("http: foreign Host refused", http_status(port, "GET", "/api/health", {"Host": "evil.example:{}".format(port)}) == serve.HTTP_FORBIDDEN)
		check("http: wrong port in Host refused", http_status(port, "GET", "/api/health", {"Host": "127.0.0.1:1"}) == serve.HTTP_FORBIDDEN)
		check("http: foreign Origin refused on GET",
			http_status(port, "GET", "/api/health", dict(good_host, Origin="http://evil.example")) == serve.HTTP_FORBIDDEN)
		check("http: own Origin allowed",
			http_status(port, "GET", "/api/health", dict(good_host, Origin="http://127.0.0.1:{}".format(port))) == serve.HTTP_OK)
		check("http: POST with text/plain refused",
			http_status(port, "POST", "/api/draft", dict(good_host, **{"Content-Type": "text/plain"}), body) == serve.HTTP_UNSUPPORTED_MEDIA)
		check("http: POST with no content type refused", http_status(port, "POST", "/api/draft", good_host, body) == serve.HTTP_UNSUPPORTED_MEDIA)
		check("http: POST with a foreign Origin refused",
			http_status(port, "POST", "/api/draft", dict(json_post, Origin="http://evil.example"), body) == serve.HTTP_FORBIDDEN)
		check("http: negative Content-Length answers 400",
			http_status(port, "POST", "/api/draft", dict(json_post, **{"Content-Length": "-5"}), None) == serve.HTTP_BAD_REQUEST)
		check("http: non-numeric Content-Length answers 400",
			http_status(port, "POST", "/api/draft", dict(json_post, **{"Content-Length": "abc"}), None) == serve.HTTP_BAD_REQUEST)
		check("http: POST draft path traversal answers 400",
			http_status(port, "POST", "/api/draft", json_post, body) == serve.HTTP_BAD_REQUEST)
	finally:
		server.shutdown()
		server.server_close()
		for folder in (data_dir, os.path.join(SELFTEST_DIR, "httpcache", "archives"), os.path.join(SELFTEST_DIR, "httpcache")):
			remove_folder(folder)


def test_backup_command():
	captured = {}
	real_run = hba_frames.subprocess.run

	class done:
		returncode = 0
		stdout = "set saved"
		stderr = ""

	def fake_run(command, **kwargs):
		captured["command"] = command
		return done()
	hba_frames.subprocess.run = fake_run
	try:
		hba_frames.make_backup(os.path.join(SELFTEST_DIR, "data", "general.hba"))
	finally:
		hba_frames.subprocess.run = real_run
	command = captured.get("command", [])
	check("backup: calls backup.ps1 save with the archive in -Files",
		cfg.BACKUP_SCRIPT in command and "save" in command and "-Files" in command
		and command[command.index("-Files") + 1].endswith("general.hba"))


def test_save_round_trip():
	data_dir = os.path.join(SELFTEST_DIR, "data")
	cache_dir = os.path.join(SELFTEST_DIR, "cache")
	os.makedirs(data_dir, exist_ok=True)
	source = os.path.join(cfg.STAGE_DATA, cfg.DEFAULT_ARCHIVE)
	real_stamp = hba_frames.archive_stamp(source)
	shutil.copyfile(source, os.path.join(data_dir, cfg.DEFAULT_ARCHIVE))
	store = hba_frames.archive_store(data_dir, cache_dir)
	name = cfg.DEFAULT_ARCHIVE
	entry = cfg.manifest_entry(SHEET)

	meta, png = store.sheet(name, SHEET)
	check("sheet: PNG signature and frame rects", png[:8] == PNG_SIGNATURE and len(meta["frames"]) == meta["frame_count"] > 50)
	check("sheet: manifest not present yet", store.read_manifest(name, entry) == (None, None))
	check("sheet list: includes the sheet", any(s["entry"] == SHEET for s in store.sheet_entries(name)))

	backups = []

	def record_backup(path):
		backups.append(path)
		return "recorded"

	def expected():
		return {"stamp": store.stamp(name), "manifest_hash": store.manifest_hash(name, entry)}

	manifest = {"frames": {"sample_frame": 33}, "ranges": {"sample_run": {
		"start": 40, "count": 9, "order": cfg.ORDER_PRESETS["nine_slice"]}}}
	archive_path = store.path_of(name)

	# refusals leave the archive byte-identical
	before = hba_frames.archive_stamp(archive_path)
	bad = {"frames": {"Bad Name": 0}, "ranges": {}}
	expect_error("save: invalid manifest refused", "invalid", lambda: hba_frames.save_manifest(
		store, name, SHEET, bad, expected(), fixed_guard("not_open"), backup=record_backup))
	opened = fixed_guard("open")
	expect_error("save: refused while the Workbench has the archive open", "workbench_open", lambda: hba_frames.save_manifest(
		store, name, SHEET, manifest, expected(), opened, backup=record_backup))
	expect_error("save: unknown Workbench state needs the user's confirm", "confirm_required", lambda: hba_frames.save_manifest(
		store, name, SHEET, manifest, expected(), fixed_guard("unknown"), backup=record_backup))
	expect_error("save: stale archive stamp refused", "stale", lambda: hba_frames.save_manifest(
		store, name, SHEET, manifest, {"stamp": "0:0", "manifest_hash": None}, fixed_guard("not_open"), backup=record_backup))
	check("save: refusals wrote nothing and took no backup", hba_frames.archive_stamp(archive_path) == before and not backups)
	check("save: scratch out files are gone after refusals", not os.path.isdir(cfg.OUT_DIR) or not os.listdir(cfg.OUT_DIR))

	# a good save, re-read and verified
	first = hba_frames.save_manifest(store, name, SHEET, manifest, expected(), fixed_guard("not_open"), backup=record_backup)
	text, content_hash = store.read_manifest(name, entry)
	written = json.loads(text)
	check("save: entry exists and re-reads to the saved content",
		written["sheet"] == SHEET and written["frames"] == {"sample_frame": 33}
		and written["ranges"]["sample_run"]["count"] == 9)
	check("save: backup was taken once, on the archive", backups == [archive_path])
	check("save: result carries the new stamp and hash", first["stamp"] == store.stamp(name) and content_hash == first["manifest_hash"])
	check("save: manifest text is ASCII", text.isascii())

	# replace in place: confirm_closed lets an 'unknown' guard through; exactly one entry remains
	second_manifest = {"frames": {"sample_frame": 33, "sample_other": 34}, "ranges": {}}
	second = hba_frames.save_manifest(store, name, SHEET, second_manifest, expected(), fixed_guard("unknown"),
		confirm_closed=True, backup=record_backup)
	text2, hash2 = store.read_manifest(name, entry)
	check("save: second save replaces the entry", json.loads(text2)["frames"] == second_manifest["frames"] and hash2 != content_hash)
	check("save: exactly one manifest entry in the archive", sum(1 for e in store.entries(name) if e["path"] == entry) == 1)
	check("save: second result reports the unknown guard", "unknown" in second["guard"])
	expect_error("save: the first page's stale hash is refused after a newer save", "stale", lambda: hba_frames.save_manifest(
		store, name, SHEET, manifest, {"stamp": second["stamp"], "manifest_hash": content_hash}, fixed_guard("not_open"),
		backup=record_backup))
	hba_frames.run_hbacli("verify", archive_path)
	check("save: hbacli verify passes on the scratch archive", True)
	# serialised saves: two concurrent saves from the same page state - exactly one wins, the other is stale
	racers = []
	shared = expected()

	def slow_backup(path):
		time.sleep(0.5)                               # widens the window a missing lock would leave open
		return "recorded"

	def racer(label):
		try:
			hba_frames.save_manifest(store, name, SHEET, {"frames": {label: 1}, "ranges": {}}, shared,
				fixed_guard("not_open"), backup=slow_backup)
			racers.append("ok")
		except hba_frames.frame_error as error:
			racers.append(error.code)
	threads = [threading.Thread(target=racer, args=(label,)) for label in ("racer_a", "racer_b")]
	for thread in threads:
		thread.start()
	for thread in threads:
		thread.join()
	check("save lock: of two concurrent saves exactly one writes, the other is stale", sorted(racers) == ["ok", "stale"], str(racers))

	# a failed post-write check names the backup set so the user can restore
	real_run_hbacli = hba_frames.run_hbacli

	def failing_verify(*arguments):
		if arguments[0] == "verify":
			raise hba_frames.frame_error("hbacli_failed", "hbacli verify failed (1): simulated")
		return real_run_hbacli(*arguments)
	hba_frames.run_hbacli = failing_verify
	try:
		failure = expect_error("save: failed verify is reported", "hbacli_failed", lambda: hba_frames.save_manifest(
			store, name, SHEET, {"frames": {"after_fail": 2}, "ranges": {}}, expected(), fixed_guard("not_open"), backup=record_backup))
	finally:
		hba_frames.run_hbacli = real_run_hbacli
	check("save: the error names the backup set", failure is not None and "recorded" in failure.message
		and failure.detail.get("backup") == "recorded")

	# sheet and archive names never reach hbacli as options or paths
	for bad_sheet in ("--help", "-x", "sprites/../a", "general", "sprites/A/00", "sprites/a b/00"):
		expect_error("sheet path refused: " + bad_sheet, "bad_sheet", lambda: store.sheet(name, bad_sheet))
	for bad_archive in ("c:evil.hba", "a:b.hba", "x/y.hba", "general.txt"):
		expect_error("archive name refused: " + bad_archive, "bad_archive", lambda: store.path_of(bad_archive))
	check("real stage archive was never touched", hba_frames.archive_stamp(source) == real_stamp)


def clean_scratch():
	"""Deletes the selftest folder by exact file paths (no recursion, no wildcard)."""
	for root in (os.path.join(SELFTEST_DIR, "data"), os.path.join(SELFTEST_DIR, "cache", "archives"), os.path.join(SELFTEST_DIR, "cache"), SELFTEST_DIR):
		if os.path.isdir(root):
			for item in os.listdir(root):
				path = os.path.join(root, item)
				if os.path.isfile(path):
					os.remove(path)
			if not os.listdir(root):
				os.rmdir(root)


def main():
	try:
		sys.stdout.reconfigure(encoding="utf-8", errors="replace")
	except Exception:
		pass
	os.makedirs(SELFTEST_DIR, exist_ok=True)
	cfg.OUT_DIR = os.path.join(SELFTEST_DIR, "out")           # keep the writer's scratch inside the selftest folder
	try:
		test_validate()
		test_seed()
		test_guard(SELFTEST_DIR)
		test_backup_command()
		test_draft_paths()
		test_request_guards()
		test_save_round_trip()
	finally:
		for extra in (cfg.OUT_DIR,):
			if os.path.isdir(extra):
				for item in os.listdir(extra):
					os.remove(os.path.join(extra, item))
				os.rmdir(extra)
		clean_scratch()
	failed = [label for label, ok in results if not ok]
	print("{} checks, {} failed".format(len(results), len(failed)))
	print("scratch removed: {}".format(not os.path.isdir(SELFTEST_DIR)))
	return 1 if failed else 0


if __name__ == "__main__":
	sys.exit(main())
