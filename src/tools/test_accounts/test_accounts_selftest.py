"""Self-test for test_accounts.py: the store, the lock, leases and masking, with hb_player, the world log,
the kit and the client stubbed. Runs against a temp store under .claude/scratch/test_accounts_selftest/ (deleted after).

	python src/tools/test_accounts/test_accounts_selftest.py

Exit 0 and "OK: N checks" on success; every failed check prints FAIL and the exit is 1.
"""

import contextlib
import io
import json
import multiprocessing
import os
import shutil
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import test_accounts as ta  # noqa: E402

scratch_root = os.path.join(ta.repo_root, ".claude", "scratch", "test_accounts_selftest")
concurrent_checkouts = 4
# The stub kit sleeps this long, so concurrent checkouts overlap for real.
stub_kit_s = 0.2
contention_timeout_s = 0.3


class checks:
	def __init__(self):
		self.passed = 0
		self.failed = []

	def expect(self, condition, what):
		if condition:
			self.passed += 1
		else:
			self.failed.append(what)
			print("FAIL " + what)


class stub_client:
	def __init__(self, services):
		self.services = services

	def create_account(self, entry):
		self.services.accounts[entry["account"]] = self.services.next_id()
		self.services.created.append(("account", entry["account"]))

	def create_character(self, entry):
		account_id = self.services.accounts[entry["account"]]
		self.services.characters.setdefault((account_id, entry["character"]), self.services.next_id())
		self.services.created.append(("character", entry["character"]))


class stub_services:
	"""hb_player as two dicts, a world log as a set of names, a kit that records and sleeps."""

	def __init__(self, kit_sleep_s=0.0):
		self.accounts = {}
		self.characters = {}
		self.ids = 100
		self.created = []
		self.kits = []
		self.snapshots = []
		self.launches = 0
		self.in_world_names = set()
		self.kit_fails = False
		self.kit_sleep_s = kit_sleep_s

	def next_id(self):
		self.ids += 1
		return self.ids

	def account_id(self, account):
		return self.accounts.get(account)

	def character_id(self, account_id, character):
		return self.characters.get((account_id, character))

	def in_world(self, entry):
		if entry["character"] in self.in_world_names:
			return "[stub] player entered: '{}'".format(entry["character"])
		return None

	def snapshot(self, label):
		self.snapshots.append(label)
		return "stub-{}".format(label)

	@contextlib.contextmanager
	def client(self, store_path):
		self.launches += 1
		yield stub_client(self)

	def run_kit(self, entry):
		if self.kit_sleep_s:
			time.sleep(self.kit_sleep_s)
		if self.kit_fails:
			raise ta.pool_error("stub kit failure")
		self.kits.append(entry["account"])
		return dict(ta.kit_expected)


def child_checkout(store_path, by, barrier, results):
	"""One concurrent checkout in its own process (spawned: module level, stubs built here)."""
	the_pool = ta.pool(store_path, stub_services(kit_sleep_s=stub_kit_s))
	barrier.wait()
	try:
		results.put(("ok", the_pool.checkout(by)["entry"]["account"]))
	except Exception as error:
		results.put(("error", str(error)))


def run_cli(argv, services):
	"""main() with stdout and stderr captured; returns (exit code, all printed text)."""
	sink = io.StringIO()
	with contextlib.redirect_stdout(sink), contextlib.redirect_stderr(sink):
		code = ta.main(argv, services=services)
	return code, sink.getvalue()


def passwords(store_path):
	return [entry["password"] for entry in ta.store(store_path).read()["accounts"]]


def test_provision(c, store_path, services):
	result = ta.pool(store_path, services).provision(10)
	data = json.load(open(store_path, "r", encoding="utf-8"))
	entries = data["accounts"]
	c.expect(data["version"] == ta.store_version and data["updated"], "store carries version and updated")
	c.expect(len(entries) == 10, "provision makes 10 entries")
	c.expect([e["account"] for e in entries] == ["pool{:02d}".format(n) for n in range(1, 11)], "names pool01..pool10")
	c.expect(all(set(ta.entry_fields) <= set(e) for e in entries), "every entry has every field")
	c.expect(all(ta.provisioned(e) and e["last_kitted_at"] for e in entries), "every entry has ids and a kit")
	c.expect(len(set(passwords(store_path))) == 10, "ten distinct passwords")
	c.expect(services.snapshots == [ta.snapshot_label], "exactly one snapshot before the first kit")
	c.expect(result["snapshot"] == "stub-" + ta.snapshot_label, "provision reports the snapshot set")
	c.expect(services.launches == 1 and len(services.kits) == 10, "one client launch, ten kits")

	again = ta.pool(store_path, services).provision(10)
	c.expect(services.launches == 1 and len(services.kits) == 10 and len(services.snapshots) == 1,
	         "a second provision creates, kits and snapshots nothing")
	c.expect(again["snapshot"] is None, "no snapshot when nothing is kitted")

	old = ta.find(ta.store(store_path).read(), "pool03")
	del services.accounts["pool03"]  # hb_player rebuilt without it
	ta.pool(store_path, services).provision(10)
	new = ta.find(ta.store(store_path).read(), "pool03")
	c.expect(new["account_id"] != old["account_id"] and new["password"] != old["password"],
	         "a stale entry is re-created with a new id and password")
	c.expect(services.snapshots == [ta.snapshot_label] * 2 and services.kits.count("pool03") == 2,
	         "the re-created entry is kitted once, after one snapshot")

	services.accounts["pool11"] = 999  # someone else's pool11: the store has no password for it
	result = ta.pool(store_path, services).provision(11)
	step = [s for s in result["steps"] if s["account"] == "pool11"][0]
	c.expect(step["created_character"] and not step.get("created_account") and not step["error"],
	         "a live account with no stored id is adopted through a login, not re-created")
	del services.accounts["pool11"]
	with ta.store(store_path).locked() as data:
		data["accounts"] = [e for e in data["accounts"] if e["account"] != "pool11"]
		ta.store(store_path).write(data)


def test_atomic_write(c, store_path):
	the_store = ta.store(store_path)
	before = open(store_path, "rb").read()
	real_replace = os.replace

	def failing_replace(source, target):
		raise PermissionError("stub: replace refused")

	os.replace = failing_replace
	saved_attempts = ta.replace_attempts
	ta.replace_attempts = 2
	try:
		with the_store.locked() as data:
			data["accounts"][0]["notes"] = "must not land"
			try:
				the_store.write(data)
				c.expect(False, "a failed replace raises")
			except PermissionError:
				c.expect(True, "a failed replace raises")
	finally:
		os.replace = real_replace
		ta.replace_attempts = saved_attempts
	c.expect(open(store_path, "rb").read() == before, "a failed write leaves the store byte-identical")
	leftovers = [name for name in os.listdir(os.path.dirname(store_path)) if name.endswith(".tmp")]
	c.expect(not leftovers, "a failed write leaves no temp file")
	c.expect(not os.path.exists(the_store.lock_path), "the lock is released after a failed write")


def test_lock(c, store_path, services):
	the_store = ta.store(store_path)
	with open(the_store.lock_path, "w", encoding="ascii") as handle:
		handle.write("0 0\n")  # a live-looking lock
	try:
		the_store.acquire(timeout_s=contention_timeout_s)
		c.expect(False, "a held lock times out")
	except ta.pool_error as error:
		c.expect("locked" in str(error), "a held lock times out with a 'locked' error")
	stale = time.time() - ta.lock_stale_s - 5
	os.utime(the_store.lock_path, (stale, stale))
	the_store.acquire(timeout_s=contention_timeout_s)
	c.expect(True, "a stale lock is broken")
	the_store.release()
	c.expect(not os.path.exists(the_store.lock_path), "release removes the lock file")


def test_concurrent(c, store_path):
	context = multiprocessing.get_context("spawn")
	barrier = context.Barrier(concurrent_checkouts)
	results = context.Queue()
	workers = [context.Process(target=child_checkout, args=(store_path, "selftest worker {}".format(n), barrier, results))
	           for n in range(concurrent_checkouts)]
	for worker in workers:
		worker.start()
	got = [results.get(timeout=60) for _ in workers]
	for worker in workers:
		worker.join(60)
	accounts = [value for kind, value in got if kind == "ok"]
	c.expect(len(accounts) == concurrent_checkouts, "{} concurrent checkouts all succeed ({})".format(
		concurrent_checkouts, got))
	c.expect(len(set(accounts)) == len(accounts), "concurrent checkouts get different accounts ({})".format(accounts))
	held = [e["account"] for e in ta.store(store_path).read()["accounts"] if e["checked_out"]]
	c.expect(sorted(held) == sorted(accounts), "the store holds exactly those leases")
	for account in accounts:
		ta.pool(store_path, stub_services()).release(account)


def test_leases(c, store_path, services):
	the_pool = ta.pool(store_path, services)
	first = the_pool.checkout("selftest: named", "pool05")["entry"]
	c.expect(first["checked_out"] and first["checked_out_by"] == "selftest: named", "named checkout leases it")
	try:
		the_pool.checkout("selftest: again", "pool05")
		c.expect(False, "a double checkout is refused")
	except ta.pool_error as error:
		c.expect("already checked out" in str(error), "a double checkout is refused")
	auto = the_pool.checkout("selftest: auto")["entry"]
	c.expect(auto["account"] == "pool01", "auto checkout takes the first free entry")

	services.in_world_names.add("Pool02")
	result = the_pool.checkout("selftest: skip")
	c.expect(result["entry"]["account"] == "pool03" and result["skipped_in_world"] == ["pool02"],
	         "auto checkout skips a character in the world")
	try:
		the_pool.checkout("selftest: in world", "pool02")
		c.expect(False, "a named checkout of a character in the world is refused")
	except ta.pool_error:
		c.expect(not ta.find(the_pool.store.read(), "pool02")["checked_out"],
		         "a refused in-world checkout leaves no lease")
	services.in_world_names.clear()

	services.kit_fails = True
	try:
		the_pool.checkout("selftest: kit fails", "pool04")
		c.expect(False, "a failing kit fails the checkout")
	except ta.pool_error:
		c.expect(not ta.find(the_pool.store.read(), "pool04")["checked_out"], "a failed kit rolls the lease back")
	services.kit_fails = False

	for account in ("pool05", "pool01", "pool03"):
		before = the_pool.release(account)
		c.expect(before["checked_out"], "release of {} ends a real lease".format(account))
	c.expect(not the_pool.release("pool05")["checked_out"], "releasing a free entry is harmless")
	c.expect(not any(e["checked_out"] for e in the_pool.store.read()["accounts"]), "every lease released")

	the_pool.checkout("selftest: old", "pool07")
	the_pool.checkout("selftest: new", "pool08")
	with the_pool.store.locked() as data:
		ta.find(data, "pool07")["checked_out_at"] = "2026-01-01T00:00:00Z"
		the_pool.store.write(data)
	freed = the_pool.release_stale(12)
	c.expect([e["account"] for e in freed] == ["pool07"], "release --stale-hours frees only the old lease")
	the_pool.release("pool08")


def test_cli_and_masking(c, store_path, services):
	secrets = passwords(store_path)
	outputs = []
	base = ["--store", store_path]

	code, text = run_cli(base + ["checkout", "--by", "selftest: no pm"], services)
	c.expect(code == 1 and "PM" in text, "checkout without --pm is refused")
	c.expect(not any(e["checked_out"] for e in ta.store(store_path).read()["accounts"]), "a refused command writes nothing")
	outputs.append(text)
	for argv in (["release", "--account", "pool01"], ["kit", "--account", "pool01"], ["provision"]):
		code, text = run_cli(base + argv, services)
		c.expect(code == 1, "{} without --pm is refused".format(argv[0]))
		outputs.append(text)

	identity_file = os.path.join(os.path.dirname(store_path), "ident_pool06.json")
	code, text = run_cli(base + ["password", "--account", "pool06", "--identity-file", identity_file], services)
	c.expect(code == 1 and not os.path.exists(identity_file), "password refuses an entry that is not checked out")
	outputs.append(text)

	for argv in (["list"], ["show", "--account", "pool06"],
	             ["checkout", "--pm", "--by", "selftest: cli", "--account", "pool06"],
	             ["password", "--account", "pool06", "--identity-file", identity_file],
	             ["kit", "--pm", "--account", "pool06"], ["list"],
	             ["release", "--pm", "--account", "pool06"], ["release", "--pm", "--stale-hours", "1"],
	             ["provision", "--pm", "--count", "10"], ["show", "--account", "nosuch"]):
		code, text = run_cli(base + argv, services)
		outputs.append(text)
		c.expect(code == (1 if "nosuch" in argv else 0), "cli {} exits {}".format(" ".join(argv), code))

	written = json.load(open(identity_file, "r", encoding="utf-8"))
	entry = ta.find(ta.store(store_path).read(), "pool06")
	c.expect(written["account"] == "pool06" and written["password"] == entry["password"],
	         "the identity file carries the entry's account and password")
	sys.path.insert(0, ta.agent_mcp_dir)
	from hb_driver import identity as driver_identity
	loaded = driver_identity.load_identity(identity_file)
	c.expect(loaded.password == entry["password"] and not loaded.created_character("Pool06"),
	         "hb_driver loads it, and its guarded writes refuse the shared character")
	os.remove(identity_file)

	ident = ta.identity_for("pool01", store_path, require_checked_out=False)
	c.expect("*" in ident.public()["password"] and ident.password not in json.dumps(ident.public()),
	         "identity_for's public() masks the password")
	shown = ta.public(entry)
	c.expect(shown["password"] == "*" * len(entry["password"]), "public() masks an entry")

	# a password inside an error message is masked too
	sink = io.StringIO()
	with contextlib.redirect_stdout(sink), contextlib.redirect_stderr(sink):
		ta.out.warn("stub error mentioning {}".format(secrets[0]))
	outputs.append(sink.getvalue())
	leaked = [secret for secret in passwords(store_path) + secrets if any(secret in text for text in outputs)]
	c.expect(not leaked, "no password appears in any printed output ({} leaked)".format(len(leaked)))
	c.expect(all(all(ord(char) < 128 for char in text) for text in outputs), "all output is ASCII")


def test_world_presence_and_store_path(c):
	stamp = "[2026-09-30 12:00:00.000] [INFO] "

	def records(*texts):
		return [{"text": text, "line": stamp + text} for text in texts]

	enter = "player entered: 'Pool01' (object 1) at (134,37) on 'default' [hp 30/92]"
	save = "save queued: character 7 -> 'default' (134,37) dir 4 - 3 statement(s)"
	close = "client session closed (1 session(s))"
	c.expect(ta.world_presence(records("x"), "Pool01", 7) is None, "no entry: out of the world")
	c.expect(ta.world_presence(records(enter), "Pool01", 7), "entry with no leave: in the world")
	c.expect(ta.world_presence(records(enter, save, close), "Pool01", 7) is None, "entry then logout save: out")
	c.expect(ta.world_presence(records(enter, save, close, enter), "Pool01", 7), "re-entry after a leave: in")
	c.expect(ta.world_presence(records(enter, save), "Pool01", 7), "a periodic save alone is not a leave")
	c.expect(ta.world_presence(records(enter.replace("Pool01", "pool01")), "Pool01", 7), "the name match ignores case")

	try:
		ta.store(os.path.join(ta.repo_root, "accounts.json"))
		c.expect(False, "a store outside .claude/scratch/ is refused")
	except ta.common.flow_error:
		c.expect(True, "a store outside .claude/scratch/ is refused")


def test_kit_command(c):
	fixture = open(ta.fixture_path, "r", encoding="utf-8", newline="").read()
	c.expect("@kit_account" in fixture and "@kit_character" in fixture and "wave2test" not in fixture.lower(),
	         "the fixture takes its target as variables and names no account")

	command = ta.kit_command("pool04", "Pool04")
	c.expect(command[0] == sys.executable and command[1] == ta.db_schemas_script, "the kit runs through db_schemas.py")
	c.expect("--allow-write" in command and command[command.index("--schema") + 1] == "hb_player", "the kit run allows the write, on hb_player")
	c.expect(command[command.index("--query") + 1] == "SET @kit_account = 'pool04', @kit_character = 'Pool04'",
	         "--query sets both variables from the validated names")
	c.expect(command[command.index("--input-file") + 1] == ta.fixture_path, "the fixture itself is the --input-file, not a copy")
	c.expect(command.index("--query") < command.index("--input-file"), "the variables are set before the fixture runs")
	for account, character in (("pool04'; DROP", "Pool04"), ("pool04", "Pool04'; DROP"), ("pool04", ""), ("ab", "Pool04")):
		try:
			ta.kit_command(account, character)
			c.expect(False, "an unsafe name is refused: {!r} / {!r}".format(account, character))
		except ta.pool_error:
			c.expect(True, "an unsafe name is refused: {!r} / {!r}".format(account, character))

	refusal = ("db_schemas.py: mysql.exe exited 1: ERROR 3819 (HY000) at line 24: Check constraint "
	           "'kit_character_missing_nothing_was_changed' is violated.\nAt line:1 char:1\n+ CategoryInfo : NotSpecified")
	text = ta.kit_failure("Pool04", refusal)
	c.expect("refused by the fixture: kit_character_missing_nothing_was_changed" in text, "a fixture refusal is named")
	text = ta.kit_failure("Pool04", "ERROR 3819: Check constraint 'kit_account_and_character_not_set_nothing_was_changed' "
	                      "is violated.")
	c.expect("kit_account_and_character_not_set_nothing_was_changed" in text, "the parameters-not-set refusal is named")
	text = ta.kit_failure("Pool04", "mysql.exe exited 1: ERROR 2003 cannot connect")
	c.expect("failed: " in text and "2003" in text and "refused" not in text, "any other failure keeps its stderr tail")

	# run_kit end to end, with subprocess.run and the database readback stubbed
	class fake_result:
		def __init__(self, code, err):
			self.returncode = code
			self.stderr = err
			self.stdout = ""

	seen = []
	real_run = ta.subprocess.run
	services = ta.live_services()
	services.kit_readback = lambda entry: dict(ta.kit_expected)
	entry = {"account": "pool04", "character": "Pool04", "character_id": 9}
	try:
		ta.subprocess.run = lambda argv, **kwargs: (seen.append(argv), fake_result(0, ""))[1]
		c.expect(services.run_kit(entry) == ta.kit_expected and seen == [ta.kit_command("pool04", "Pool04")],
		         "run_kit runs the built command and returns the readback")
		ta.subprocess.run = lambda argv, **kwargs: fake_result(1, refusal)
		try:
			services.run_kit(entry)
			c.expect(False, "a fixture refusal surfaces as an error")
		except ta.pool_error as error:
			c.expect("kit_character_missing_nothing_was_changed" in str(error), "a fixture refusal surfaces as an error")
	finally:
		ta.subprocess.run = real_run
	c.expect(ta.kit_expected["null_durability"] == 2 and ta.kit_expected["items"] == 11 and ta.kit_expected["equipped"] == 3,
	         "the expected kit: 11 rows, 3 worn, 2 stored NULL durability")


def main():
	c = checks()
	root = os.path.join(scratch_root, "test_accounts_selftest_{}".format(os.getpid()))
	store_path = os.path.join(root, "accounts.json")
	os.makedirs(root, exist_ok=True)
	try:
		services = stub_services()
		test_provision(c, store_path, services)
		test_atomic_write(c, store_path)
		test_lock(c, store_path, services)
		test_concurrent(c, store_path)
		test_leases(c, store_path, services)
		test_cli_and_masking(c, store_path, services)
		test_world_presence_and_store_path(c)
		test_kit_command(c)
	finally:
		shutil.rmtree(root, ignore_errors=True)
	if c.failed:
		print("{} of {} checks FAILED".format(len(c.failed), c.passed + len(c.failed)))
		return 1
	print("OK: {} checks".format(c.passed))
	return 0


if __name__ == "__main__":
	sys.exit(main())
