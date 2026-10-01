"""Dev test-account pool (HB-0205): stored accounts, each with ONE kitted character, leased out by the PM.

The store is working/test_accounts/accounts.json - gitignored with the rest of working/, never committed.
The PM (main session) is its only writer (user rule 2026-09-30): an agent asks the PM for an account
(SendMessage to "main": purpose, how long), the PM checks one out, which resets its character to the
standard kit (stage/server/db/dev/player_test_kit_fixture.sql), and replies with the names. The agent reads
its entry's password read-only (`password` below, or identity_for() from Python) and tells the PM when it is
done, and the PM releases it. The mutating commands need --pm: a speed bump against a stray run, not security.

	python src/tools/test_accounts/test_accounts.py list
	python src/tools/test_accounts/test_accounts.py show --account pool03
	python src/tools/test_accounts/test_accounts.py password --account pool03 --identity-file <working/.../ident.json>
	python src/tools/test_accounts/test_accounts.py provision --pm [--count 10] [--port 8797]
	python src/tools/test_accounts/test_accounts.py checkout --pm --by "test: HB-0190 sell check" [--account pool03]
	python src/tools/test_accounts/test_accounts.py kit --pm --account pool03
	python src/tools/test_accounts/test_accounts.py release --pm --account pool03
	python src/tools/test_accounts/test_accounts.py release --pm --stale-hours 12

Passwords never reach the console: every printed line goes through `out`, which masks every password the
store holds, and the only CLI form of a password is an hb_driver identity file under working/. Store writes
happen under an exclusive lock file, as a temp file + os.replace. Accounts and characters are made through the
real client and login server (salted, peppered hashes), never written by hand. Stdlib only; ASCII output.

Snapshots: `provision` takes one db_snapshot.ps1 set of hb_player before its FIRST kit, since that run writes
freshly minted characters in bulk. A checkout's kit does not: it rewrites one disposable pool character, the
fixture is one transaction that refuses before writing, and a full hb_player dump per lease would pile up
sets far faster than the 48-hour purge clears them.
"""

import argparse
import contextlib
import datetime
import json
import os
import re
import subprocess
import sys
import time

tool_dir = os.path.dirname(os.path.abspath(__file__))
# test_accounts -> tools -> src -> <repo root>
repo_root = os.path.dirname(os.path.dirname(os.path.dirname(tool_dir)))
agent_mcp_dir = os.path.join(repo_root, "src", "tools", "agent_mcp")
sys.path.insert(0, agent_mcp_dir)

from hb_driver import bridge  # noqa: E402
from hb_driver import common  # noqa: E402
from hb_driver import flows  # noqa: E402
from hb_driver import identity  # noqa: E402
from hb_driver import player_db  # noqa: E402
from hb_driver import running  # noqa: E402
from hb_driver import server_logs  # noqa: E402

default_store_path = os.path.join(repo_root, "working", "test_accounts", "accounts.json")
fixture_path = os.path.join(repo_root, "stage", "server", "db", "dev", "player_test_kit_fixture.sql")
db_schemas_script = os.path.join(repo_root, "src", "tools", "scripts", "db_schemas.ps1")

store_version = 1
account_prefix = "pool"
character_prefix = "Pool"
default_count = 10
# Two-digit slot numbers keep every name inside identity's 3..10 characters.
max_count = 99
# 8791 is the user's default and 8795 a test agent's; the pool's own client stays clear of both.
default_port = 8797
character_preset = "Warrior"
snapshot_label = "pool_kit"
timestamp_format = "%Y-%m-%dT%H:%M:%SZ"
store_note = ("PM-managed test-account pool (HB-0205). Gitignored: never commit. Agents read their own entry "
              "only; test_accounts.py writes it.")

# The lock guards one read-modify-write (milliseconds), so a lock this old belongs to a dead holder.
lock_timeout_s = 30.0
lock_poll_s = 0.05
lock_stale_s = 120.0
# os.replace on Windows fails while a reader has the file open for that instant; retry briefly.
replace_attempts = 40
replace_retry_s = 0.05
kit_timeout_s = 180.0
stderr_tail_lines = 6

# The two lines of the fixture that name its target (HB-0190: it hardcodes them). Each must appear once.
fixture_account_line = "WHERE a.name = 'wave2test'"
fixture_character_line = "AND c.name = 'Wave2Test';"
kit_account_line = "WHERE a.name = '{}'"
kit_character_line = "AND c.name = '{}';"

# What a kitted character reads back as (the fixture header: 8 rows, 3 worn, 4 spells, level 8 / int 26 / 5).
kit_expected = {"items": 8, "equipped": 3, "spells": 4, "level": 8, "intelligence": 26, "unspent": 5,
                "hunger": 50, "cur_hp": 30}
equipped_location = 1

entry_fields = ["slot", "account", "password", "account_id", "character", "character_id", "checked_out",
                "checked_out_by", "checked_out_at", "last_kitted_at", "provisioned_at", "notes"]
lease_fields = ("checked_out_by", "checked_out_at")
masked_field = "password"
safe_name = re.compile(r"^[A-Za-z0-9]{3,10}$")


class pool_error(RuntimeError):
	"""A pool command could not do what it was asked. The message says why."""


class console:
	"""Every printed line goes through here: known passwords are masked and the text is forced to ASCII."""

	def __init__(self):
		self.secrets = set()

	def hide(self, secret):
		if secret:
			self.secrets.add(secret)

	def scrub(self, text):
		text = str(text)
		for secret in sorted(self.secrets, key=len, reverse=True):
			text = text.replace(secret, "*" * len(secret))
		return text.encode("ascii", "replace").decode("ascii")

	def say(self, text=""):
		print(self.scrub(text))

	def warn(self, text):
		print(self.scrub(text), file=sys.stderr)


out = console()


def utc_now():
	return datetime.datetime.now(datetime.timezone.utc).strftime(timestamp_format)


def parse_utc(stamp):
	return datetime.datetime.strptime(stamp, timestamp_format).replace(tzinfo=datetime.timezone.utc)


def checked_name(name):
	"""A name safe to put inside SQL quotes and a file name: identity's rules, [A-Za-z0-9] 3..10."""
	if not isinstance(name, str) or not safe_name.match(name) or not identity.valid_name(name):
		raise pool_error("not a valid pool name: {!r}".format(name))
	return name


def slot_names(number):
	return "{}{:02d}".format(account_prefix, number), "{}{:02d}".format(character_prefix, number)


def new_entry(number):
	account, character = slot_names(number)
	return {"slot": number, "account": account, "password": identity.random_password(), "account_id": None,
	        "character": character, "character_id": None, "checked_out": False, "checked_out_by": None,
	        "checked_out_at": None, "last_kitted_at": None, "provisioned_at": None, "notes": ""}


def ordered_entry(entry):
	result = {name: entry.get(name) for name in entry_fields}
	for name in entry:
		if name not in result:
			result[name] = entry[name]
	return result


def public(entry):
	"""An entry with its password masked - the only form any command prints."""
	shown = dict(entry)
	shown[masked_field] = "*" * len(entry.get(masked_field) or "")
	return shown


def provisioned(entry):
	return entry.get("account_id") is not None and entry.get("character_id") is not None


def clear_lease(entry):
	entry["checked_out"] = False
	for name in lease_fields:
		entry[name] = None


# --- the store ----------------------------------------------------------------------------------------

class store:
	"""accounts.json plus its lock file. read() needs no lock (writes are atomic); every write holds it."""

	def __init__(self, path=default_store_path):
		common.require_scratch_path(path, "account store")
		self.path = path
		self.lock_path = path + ".lock"

	def empty(self):
		return {"version": store_version, "updated": None, "note": store_note, "accounts": []}

	def read(self):
		if not os.path.isfile(self.path):
			return self.empty()
		data = common.read_json_file(self.path)
		if data.get("version") != store_version or not isinstance(data.get("accounts"), list):
			raise pool_error("{} is not a version {} account store".format(self.path, store_version))
		for entry in data["accounts"]:
			out.hide(entry.get(masked_field))
		return data

	def _break_stale_lock(self):
		"""Remove a lock older than lock_stale_s (its holder died mid-write). True when one was removed."""
		try:
			age = time.time() - os.path.getmtime(self.lock_path)
		except OSError:
			return True  # gone already: try again
		if age < lock_stale_s:
			return False
		try:
			os.remove(self.lock_path)
		except OSError:
			pass
		return True

	def acquire(self, timeout_s=None):
		timeout_s = lock_timeout_s if timeout_s is None else timeout_s
		os.makedirs(os.path.dirname(self.path), exist_ok=True)
		deadline = time.monotonic() + timeout_s
		while True:
			try:
				handle = os.open(self.lock_path, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
			except FileExistsError:
				if self._break_stale_lock():
					continue
				if time.monotonic() >= deadline:
					raise pool_error("the store is locked ({}) - another pool command is running; if none is, "
					                 "the lock clears itself after {:g}s".format(self.lock_path, lock_stale_s))
				time.sleep(lock_poll_s)
				continue
			os.write(handle, "{} {:.3f}\n".format(os.getpid(), time.time()).encode("ascii"))
			os.close(handle)
			return

	def release(self):
		try:
			os.remove(self.lock_path)
		except FileNotFoundError:
			pass

	@contextlib.contextmanager
	def locked(self, timeout_s=None):
		"""Hold the lock; yields the freshly read document. Call write() inside to save it."""
		self.acquire(timeout_s)
		try:
			yield self.read()
		finally:
			self.release()

	def write(self, data):
		"""Atomic: a temp file beside the store, flushed to disk, then os.replace. Caller holds the lock."""
		data["version"] = store_version
		data["updated"] = utc_now()
		data["note"] = store_note
		data["accounts"] = [ordered_entry(entry) for entry in sorted(data["accounts"], key=lambda e: e["slot"])]
		document = {"version": data["version"], "updated": data["updated"], "note": data["note"],
		            "accounts": data["accounts"]}
		temp = "{}.{}.tmp".format(self.path, os.getpid())
		try:
			with open(temp, "w", encoding="utf-8", newline="\n") as handle:
				json.dump(document, handle, indent=2, ensure_ascii=True)
				handle.write("\n")
				handle.flush()
				os.fsync(handle.fileno())
			for attempt in range(replace_attempts):
				try:
					os.replace(temp, self.path)
					return
				except PermissionError:
					if attempt + 1 == replace_attempts:
						raise
					time.sleep(replace_retry_s)
		finally:
			if os.path.exists(temp):
				os.remove(temp)


def find(data, account):
	for entry in data["accounts"]:
		if entry["account"].lower() == (account or "").lower():
			return entry
	return None


def require_entry(data, account):
	entry = find(data, account)
	if entry is None:
		raise pool_error("no pool account {!r} (list shows them)".format(account))
	return entry


# --- the world log, the kit SQL -----------------------------------------------------------------------

def world_presence(records, character, character_id):
	"""The `player entered:` line of a character still in the world, or None.

	In the world = its LAST entry is not followed by a logout save: `save queued: character <id>` with
	`client session closed` within server_logs.save_to_close_max_lines (world_runtime.cpp saves, then
	closes, on every leave). A world restart truncates the log, which drops everyone anyway.
	"""
	entered = re.compile(server_logs.player_entered_pattern.format(name=re.escape(character)), re.IGNORECASE)
	last_entry = None
	for index, record in enumerate(records):
		if entered.search(record["text"]):
			last_entry = index
	if last_entry is None:
		return None
	if character_id is None:
		return records[last_entry]["line"]
	saved = re.compile(server_logs.save_queued_pattern.format(id=int(character_id)))
	for index in range(last_entry + 1, len(records)):
		if not saved.search(records[index]["text"]):
			continue
		window = records[index + 1:index + 1 + server_logs.save_to_close_max_lines]
		if any(server_logs.session_closed_text in record["text"] for record in window):
			return None
	return records[last_entry]["line"]


def kit_sql(text, account, character):
	"""The fixture with its two target lines pointed at a pool entry. Raises unless exactly those two changed."""
	account = checked_name(account)
	character = checked_name(character)
	found = (text.count(fixture_account_line), text.count(fixture_character_line))
	if found != (1, 1):
		raise pool_error("the kit fixture's target lines changed (found {} x \"{}\" and {} x \"{}\", expected one "
		                 "each) - {} needs updating".format(found[0], fixture_account_line, found[1],
		                                                   fixture_character_line, __file__))
	account_line = kit_account_line.format(account)
	character_line = kit_character_line.format(character)
	result = text.replace(fixture_account_line, account_line).replace(fixture_character_line, character_line)
	substitutions = (result.count(account_line) - text.count(account_line),
	                 result.count(character_line) - text.count(character_line))
	if substitutions != (1, 1) or fixture_account_line in result or fixture_character_line in result:
		raise pool_error("kit substitution for {} / {} made {} change(s), expected exactly 2".format(
			account, character, sum(substitutions)))
	return result


# --- the live side: database, world log, kit, client --------------------------------------------------

class pool_identity(identity.identity):
	"""An hb_driver identity over one pool entry, for the flows. save() writes nothing: only the pool
	command writes the store. The created flags stay False, so hb_driver's guarded writes (character
	delete, position write) refuse a shared pool character."""

	def __init__(self, store_path, entry):
		super().__init__(store_path, {"account": entry["account"], "password": entry["password"], "email": "",
		                              "account_created": False, "pool_account": True,
		                              "characters": [{"name": entry["character"], "created": False}]})

	def save(self):
		pass


class live_client:
	"""The pool's own debug client, for creating accounts and characters through the real path."""

	def __init__(self, sess, store_path):
		self.sess = sess
		self.store_path = store_path

	def create_account(self, entry):
		flows.create_account(self.sess, pool_identity(self.store_path, entry))

	def create_character(self, entry):
		ident = pool_identity(self.store_path, entry)
		flows.log_in(self.sess, ident)
		if entry["character"] not in flows.character_names(self.sess):
			flows.create_character(self.sess, ident, name=entry["character"], preset=character_preset)
		flows.log_out(self.sess)


class live_services:
	"""hb_player, the world log, the kit and the client - everything the self-test replaces with stubs."""

	def __init__(self, port=default_port, exe=None):
		self.port = port
		self.exe = exe
		self._db = None

	def db(self):
		if self._db is None:
			self._db = player_db.db_connection()
		return self._db

	def account_id(self, account):
		rows = self.db().query("SELECT id FROM accounts WHERE name = '{}'".format(checked_name(account)),
		                       player_db.player_schema)
		return int(rows[0][0]) if rows else None

	def character_id(self, account_id, character):
		rows = self.db().query("SELECT id FROM characters WHERE account_id = {} AND name = '{}'".format(
			int(account_id), checked_name(character)), player_db.player_schema)
		return int(rows[0][0]) if rows else None

	def in_world(self, entry):
		watch = server_logs.log_watch(common.world_log_path)
		watch.offset = 0
		return world_presence(watch.records(), entry["character"], entry.get("character_id"))

	def snapshot(self, label):
		return player_db.take_snapshot(label, (player_db.player_schema,))

	@contextlib.contextmanager
	def client(self, store_path):
		bridge.agent_mcp.log = lambda message: None  # the transport's connect chatter
		with running.launch_client(self.port, exe=self.exe) as run:
			yield live_client(run.session, store_path)

	def run_kit(self, entry, work_dir):
		"""Run the fixture on a substituted copy in work_dir (deleted after), then read the kit back."""
		with open(fixture_path, "r", encoding="utf-8", newline="") as handle:
			text = handle.read()
		sql = kit_sql(text, entry["account"], entry["character"])
		copy = os.path.join(work_dir, "kit_{}_{}.sql".format(entry["account"], os.getpid()))
		try:
			with open(copy, "w", encoding="utf-8", newline="") as handle:
				handle.write(sql)
			command = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
			           "$ErrorActionPreference = 'Stop'; . '{}'; Invoke-HbMysql -AllowWrite -Schema {} -InputFile '{}' | Out-Null"
			           .format(db_schemas_script, player_db.player_schema, copy)]
			result = subprocess.run(command, capture_output=True, text=True, timeout=kit_timeout_s)
			if result.returncode != 0:
				tail = (result.stderr or result.stdout or "").strip().splitlines()[-stderr_tail_lines:]
				raise pool_error("kit for {} failed: {}".format(entry["character"], " | ".join(tail)))
		finally:
			if os.path.exists(copy):
				os.remove(copy)
		return self.kit_readback(entry)

	def kit_readback(self, entry):
		character_id = int(entry["character_id"])
		rows = self.db().query(
			"SELECT (SELECT count(*) FROM player_items WHERE character_id = {id}), "
			"(SELECT count(*) FROM player_items WHERE character_id = {id} AND location = {worn}), "
			"(SELECT count(*) FROM character_spells WHERE character_id = {id}), "
			"level, intelligence, unspent_stat_points, hunger, cur_hp FROM characters WHERE id = {id}".format(
				id=character_id, worn=equipped_location), player_db.player_schema)
		if not rows:
			raise pool_error("no character row {} after the kit".format(character_id))
		read = dict(zip(("items", "equipped", "spells", "level", "intelligence", "unspent", "hunger", "cur_hp"),
		                (int(value) for value in rows[0])))
		if read != kit_expected:
			raise pool_error("kit readback for {} is {}, expected {}".format(entry["character"], read, kit_expected))
		return read


# --- the pool -------------------------------------------------------------------------------------------

class pool:
	def __init__(self, store_path=default_store_path, services=None):
		self.store = store(store_path)
		self.services = services or live_services()

	@property
	def work_dir(self):
		return os.path.dirname(self.store.path)

	def _update(self, account, **fields):
		with self.store.locked() as data:
			entry = require_entry(data, account)
			entry.update(fields)
			self.store.write(data)
			return dict(entry)

	def _kit(self, entry):
		"""Kit one provisioned entry whose character is out of the world; stamps last_kitted_at."""
		line = self.services.in_world(entry)
		if line:
			raise pool_error("{} is in the world (log: {}) - it must be logged out first".format(entry["character"], line))
		read = self.services.run_kit(entry, self.work_dir)
		self._update(entry["account"], last_kitted_at=utc_now())
		return read

	# provision --------------------------------------------------------------------------------------------

	def _plan(self, count):
		"""Under the lock: make sure slots 1..count exist (passwords saved BEFORE any account is created),
		refresh ids from hb_player, and decide what each slot needs."""
		plan = []
		with self.store.locked() as data:
			for number in range(1, count + 1):
				account, _ = slot_names(number)
				entry = find(data, account)
				if entry is None:
					entry = new_entry(number)
					data["accounts"].append(entry)
					out.hide(entry[masked_field])
				step = {"account": account, "need_account": False, "need_character": False, "error": None}
				plan.append(step)
				if entry["checked_out"]:
					step["error"] = "checked out by {} - left alone".format(entry["checked_out_by"])
					continue
				live_id = self.services.account_id(account)
				if live_id is None:
					if entry["account_id"] is not None:
						# hb_player lost it (a rebuild): start the slot over with a new password
						entry.update(new_entry(number), notes="re-provisioned {}: account {} was gone from hb_player".format(
							utc_now(), entry["account_id"]))
						out.hide(entry[masked_field])
					step["need_account"] = True
					step["need_character"] = True
					continue
				if entry["account_id"] is not None and entry["account_id"] != live_id:
					step["error"] = "hb_player's {} is id {}, the store says {} - not ours; left alone".format(
						account, live_id, entry["account_id"])
					continue
				# account_id None with a live row = a run that died after creating it: the character step
				# logs in first, which proves the stored password before the slot is adopted
				adopting = entry["account_id"] is None
				entry["account_id"] = live_id
				character_id = self.services.character_id(live_id, entry["character"])
				entry["character_id"] = None if adopting else character_id
				step["need_character"] = adopting or character_id is None
			self.store.write(data)
		return plan

	def provision(self, count=default_count):
		if not 1 <= count <= max_count:
			raise pool_error("--count must be 1..{}".format(max_count))
		plan = self._plan(count)
		jobs = [step for step in plan if step["need_account"] or step["need_character"]]
		if jobs:
			with self.services.client(self.store.path) as client:
				for step in jobs:
					self._create(client, step)
		data = self.store.read()
		snapshot = None
		for step in plan:
			entry = find(data, step["account"])
			if step["error"] or not provisioned(entry) or entry["last_kitted_at"]:
				continue
			try:
				if snapshot is None:
					snapshot = self.services.snapshot(snapshot_label)
				step["kit"] = self._kit(entry)
			except (pool_error, common.flow_error) as error:
				step["error"] = str(error)
		return {"steps": plan, "snapshot": snapshot, "entries": self.store.read()["accounts"]}

	def _create(self, client, step):
		account = step["account"]
		try:
			entry = find(self.store.read(), account)
			if step["need_account"]:
				client.create_account(entry)
				account_id = self.services.account_id(account)
				if account_id is None:
					raise pool_error("{} was created but hb_player has no row for it".format(account))
				entry = self._update(account, account_id=account_id)
				step["created_account"] = True
			existed = self.services.character_id(entry["account_id"], entry["character"]) is not None
			client.create_character(entry)
			character_id = self.services.character_id(entry["account_id"], entry["character"])
			if character_id is None:
				raise pool_error("{} was created but hb_player has no row for it".format(entry["character"]))
			self._update(account, character_id=character_id, provisioned_at=utc_now(), last_kitted_at=None)
			step["created_character"] = not existed
		except (pool_error, common.flow_error) as error:
			step["error"] = str(error)

	# leases -----------------------------------------------------------------------------------------------

	def _reserve(self, by, account, skip):
		"""Under the lock: mark the named entry, or the first free provisioned one not in skip, checked out."""
		with self.store.locked() as data:
			if account:
				entry = require_entry(data, account)
				if entry["checked_out"]:
					raise pool_error("{} is already checked out by {} since {}".format(
						entry["account"], entry["checked_out_by"], entry["checked_out_at"]))
				if not provisioned(entry):
					raise pool_error("{} is not provisioned (run provision --pm)".format(entry["account"]))
			else:
				free = [entry for entry in sorted(data["accounts"], key=lambda e: e["slot"])
				        if provisioned(entry) and not entry["checked_out"] and entry["account"] not in skip]
				if not free:
					held = sum(1 for entry in data["accounts"] if entry["checked_out"])
					raise pool_error("no free pool account ({} of {} checked out{}) - release one or provision more".format(
						held, len(data["accounts"]), ", {} skipped in the world".format(len(skip)) if skip else ""))
				entry = free[0]
			entry.update(checked_out=True, checked_out_by=by, checked_out_at=utc_now())
			self.store.write(data)
			return dict(entry)

	def _unreserve(self, account):
		with self.store.locked() as data:
			clear_lease(require_entry(data, account))
			self.store.write(data)

	def checkout(self, by, account=None):
		"""Lease an account: reserve it, check its character is out of the world, reset it to the kit."""
		by = (by or "").strip()
		if not by:
			raise pool_error("--by is required: who is using it and for what")
		skip = set()
		while True:
			entry = self._reserve(by, account, skip)
			line = self.services.in_world(entry)
			if line:
				self._unreserve(entry["account"])
				if account:
					raise pool_error("{} is in the world (log: {}) - log it out first".format(entry["character"], line))
				skip.add(entry["account"])
				continue
			try:
				read = self.services.run_kit(entry, self.work_dir)
			except Exception:
				self._unreserve(entry["account"])
				raise
			entry = self._update(entry["account"], last_kitted_at=utc_now())
			return {"entry": entry, "kit": read, "skipped_in_world": sorted(skip)}

	def release(self, account):
		with self.store.locked() as data:
			entry = require_entry(data, account)
			before = dict(entry)
			clear_lease(entry)
			self.store.write(data)
		return before

	def release_stale(self, hours):
		if hours <= 0:
			raise pool_error("--stale-hours must be above 0")
		cutoff = datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(hours=hours)
		freed = []
		with self.store.locked() as data:
			for entry in data["accounts"]:
				if entry["checked_out"] and entry["checked_out_at"] and parse_utc(entry["checked_out_at"]) < cutoff:
					freed.append(dict(entry))
					clear_lease(entry)
			if freed:
				self.store.write(data)
		return freed

	def kit(self, account):
		entry = require_entry(self.store.read(), account)
		if not provisioned(entry):
			raise pool_error("{} is not provisioned (run provision --pm)".format(entry["account"]))
		return self._kit(entry)


def identity_for(account, store_path=default_store_path, require_checked_out=True):
	"""The Python form for a login flow: an hb_driver identity for a CHECKED-OUT pool entry. Reads only."""
	entry = require_entry(store(store_path).read(), account)
	if require_checked_out and not entry["checked_out"]:
		raise pool_error("{} is not checked out - ask the PM for an account (SendMessage to main)".format(account))
	return pool_identity(store_path, entry)


def get_password(account, store_path=default_store_path):
	"""The password of a checked-out entry, returned to a Python caller - never printed."""
	return identity_for(account, store_path).password


# --- CLI ------------------------------------------------------------------------------------------------

pm_only = ("provision", "checkout", "release", "kit")


def age_text(stamp):
	if not stamp:
		return "-"
	minutes = int((datetime.datetime.now(datetime.timezone.utc) - parse_utc(stamp)).total_seconds() // 60)
	return "{} ({}m ago)".format(stamp, minutes)


def print_table(entries):
	out.say("{:<7} {:<10} {:>5} {:<8} {:>5} {:<22} {:<21} {}".format(
		"account", "password", "acct", "char", "char", "last kitted", "checked out at", "checked out by"))
	for entry in sorted(entries, key=lambda e: e["slot"]):
		shown = public(entry)
		out.say("{:<7} {:<10} {:>5} {:<8} {:>5} {:<22} {:<21} {}".format(
			shown["account"], shown["password"], shown["account_id"] if shown["account_id"] is not None else "-",
			shown["character"], shown["character_id"] if shown["character_id"] is not None else "-",
			shown["last_kitted_at"] or "-", shown["checked_out_at"] or "-",
			shown["checked_out_by"] if shown["checked_out"] else "free"))
	held = sum(1 for entry in entries if entry["checked_out"])
	out.say("{} account(s), {} checked out, {} free".format(len(entries), held, len(entries) - held))


def command_list(args, the_pool):
	data = the_pool.store.read()
	out.say("store: {} (updated {})".format(the_pool.store.path, data.get("updated") or "never"))
	print_table(data["accounts"])


def command_show(args, the_pool):
	entry = public(require_entry(the_pool.store.read(), args.account))
	for name in entry_fields:
		out.say("{:<16} {}".format(name + ":", entry.get(name)))
	out.say("{:<16} {}".format("store:", the_pool.store.path))


def command_password(args, the_pool):
	path = os.path.abspath(args.identity_file)
	common.require_scratch_path(path, "--identity-file")
	ident = identity_for(args.account, the_pool.store.path)
	common.write_json_file(path, {"account": ident.account, "password": ident.password, "email": "",
	                              "account_created": False, "pool_account": True,
	                              "characters": [{"name": ident.characters[0]["name"], "created": False}]})
	out.say("wrote an hb_driver identity for {} / {} to {} (password not shown; delete it with your scratch)".format(
		ident.account, ident.characters[0]["name"], path))


def command_provision(args, the_pool):
	result = the_pool.provision(args.count)
	failed = 0
	for step in result["steps"]:
		made = [what for what, key in (("account", "created_account"), ("character", "created_character")) if step.get(key)]
		status = "created " + " + ".join(made) if made else "present"
		if step.get("kit"):
			status += ", kitted"
		if step["error"]:
			failed += 1
			status += ", FAILED: " + step["error"]
		out.say("{:<7} {}".format(step["account"], status))
	out.say("snapshot: {}".format(result["snapshot"] or "none (nothing kitted this run)"))
	print_table(result["entries"])
	return 1 if failed else 0


def command_checkout(args, the_pool):
	result = the_pool.checkout(args.by, args.account)
	entry = result["entry"]
	for account in result["skipped_in_world"]:
		out.say("skipped {}: its character is in the world".format(account))
	out.say("checked out {} (account id {}) / character {} (id {}) for: {}".format(
		entry["account"], entry["account_id"], entry["character"], entry["character_id"], entry["checked_out_by"]))
	out.say("kit: {}".format(", ".join("{} {}".format(key, value) for key, value in sorted(result["kit"].items()))))
	out.say("store: {} (the password is in this entry; it is never printed)".format(the_pool.store.path))


def command_release(args, the_pool):
	if args.stale_hours is not None:
		freed = the_pool.release_stale(args.stale_hours)
		for entry in freed:
			out.say("released {} (held by {} since {})".format(entry["account"], entry["checked_out_by"],
			                                                    entry["checked_out_at"]))
		out.say("{} stale lease(s) older than {:g}h released".format(len(freed), args.stale_hours))
		return 0
	before = the_pool.release(args.account)
	if not before["checked_out"]:
		out.say("{} was not checked out".format(before["account"]))
	else:
		out.say("released {} (held by {} since {})".format(before["account"], before["checked_out_by"],
		                                                    age_text(before["checked_out_at"])))
	return 0


def command_kit(args, the_pool):
	read = the_pool.kit(args.account)
	out.say("kitted {}: {}".format(args.account, ", ".join("{} {}".format(k, v) for k, v in sorted(read.items()))))


def build_parser():
	parser = argparse.ArgumentParser(description="Dev test-account pool (HB-0205). Agents: ask the PM for an "
	                                             "account; list / show / password are read-only.")
	parser.add_argument("--store", default=default_store_path, help="the store (under working/); default %(default)s")
	commands = parser.add_subparsers(dest="command", required=True)

	def pm_flag(sub):
		sub.add_argument("--pm", action="store_true",
		                 help="required: the PM runs this (a speed bump against a stray agent run, not security)")

	listing = commands.add_parser("list", help="every entry, password masked (read-only)")
	listing.set_defaults(handler=command_list)

	show = commands.add_parser("show", help="one entry, password masked (read-only)")
	show.add_argument("--account", required=True)
	show.set_defaults(handler=command_show)

	password = commands.add_parser("password", help="write a CHECKED-OUT entry as an hb_driver identity file "
	                                               "(read-only on the store; never prints the password)")
	password.add_argument("--account", required=True)
	password.add_argument("--identity-file", required=True, help="absolute path under working/")
	password.set_defaults(handler=command_password)

	provision = commands.add_parser("provision", help="create missing or stale accounts + characters, kit them")
	pm_flag(provision)
	provision.add_argument("--count", type=int, default=default_count)
	provision.add_argument("--port", type=int, default=default_port, help="bridge port of the pool's own client")
	provision.add_argument("--exe", help="client exe (default: hb_driver's pick)")
	provision.set_defaults(handler=command_provision)

	checkout = commands.add_parser("checkout", help="lease an account and reset its character to the kit")
	pm_flag(checkout)
	checkout.add_argument("--by", required=True, help="who and why, e.g. \"test: HB-0190 sell check\"")
	checkout.add_argument("--account", help="a specific entry (default: the first free one)")
	checkout.set_defaults(handler=command_checkout)

	release = commands.add_parser("release", help="end a lease")
	pm_flag(release)
	which = release.add_mutually_exclusive_group(required=True)
	which.add_argument("--account")
	which.add_argument("--stale-hours", type=float, help="release every lease older than this")
	release.set_defaults(handler=command_release)

	kit = commands.add_parser("kit", help="reset one character to the kit (it must be out of the world)")
	pm_flag(kit)
	kit.add_argument("--account", required=True)
	kit.set_defaults(handler=command_kit)
	return parser


def main(argv=None, services=None):
	args = build_parser().parse_args(argv)
	try:
		if args.command in pm_only and not args.pm:
			raise pool_error("'{}' is the PM's (HB-0205): ask the PM for an account (SendMessage to main). "
			                 "--pm is a speed bump, not security".format(args.command))
		port = getattr(args, "port", default_port)
		the_pool = pool(os.path.abspath(args.store), services or live_services(port, getattr(args, "exe", None)))
		the_pool.store.read()  # registers every password with the console mask before anything prints
		return args.handler(args, the_pool) or 0
	except (pool_error, common.flow_error) as error:
		out.warn("ERROR: {}".format(error))
		return 1


if __name__ == "__main__":
	sys.exit(main())
