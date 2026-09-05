#!/usr/bin/env python3
"""Helbreath client agent bridge - MCP server.

An out-of-process MCP server (stdlib only, no pip dependencies) that lets an agent drive and
inspect a RUNNING debug client. It speaks MCP (JSON-RPC 2.0 over stdio) to the agent host and
translates each tool call into a one-line JSON command over a localhost TCP socket to the
client's in-process agent_bridge (src/client/agent_bridge.*, compiled only in debug builds).

Launch is handled by the host from .mcp.json; this script is never run by hand. The client must
already be running a debug build (the bridge listens on 127.0.0.1:8791 by default). If nothing is
listening, tool calls return a friendly error rather than failing hard.

Wire protocol to the client (newline-delimited JSON, one object each way):
    -> {"id": <n>, "cmd": "<name>", "args": {...}}
    <- {"id": <n>, "ok": true, "result": {...}}  |  {"id": <n>, "ok": false, "error": "..."}
"""

import base64
import json
import os
import re
import socket
import sys
import threading
import time

# --- configuration -----------------------------------------------------------------------------

BRIDGE_HOST = "127.0.0.1"
BRIDGE_PORT = int(os.environ.get("HB_AGENT_PORT", "8791"))

# How long an ordinary command may take. Generous for a per-frame reply, and unrelated to a
# wait_for's own deadline, which the caller passes explicitly.
BRIDGE_TIMEOUT_SECONDS = 5.0

# Separate and shorter: a connect either succeeds promptly against a local listener or nothing is
# there. Folding this into the command timeout made a missing client look like a slow one.
BRIDGE_CONNECT_SECONDS = 2.0

# Must MATCH the client's own clamp (agent_bridge: max_wait_timeout_ms = 60000). Accepting more
# would be worse than rejecting it: the client would silently clamp, reply at 60s, and the caller
# would believe it had waited as long as it asked. A clear error beats a quiet lie.
WAIT_FOR_MAX_MS = 60000
WAIT_FOR_SLACK_SECONDS = 5.0

# The client rejects more than this outright; enforced here too so the error names the cap.
WAIT_FOR_MAX_CONDITIONS = 16

# --- journal streaming ---------------------------------------------------------------------------
# The pump polls the client's journal on this interval and republishes what it finds as MCP
# notifications. This is the ONE place polling remains, and it is the right place for it: the client
# retains events in its ring buffer, so a slow pump delays a notification but never loses an event -
# which is exactly what an agent polling get_state could not say.
JOURNAL_POLL_SECONDS = 0.25
# Matches the client's journal_default_drain_max. Affordable at this size because the client
# collapses a run of consecutive identical events into ONE row carrying `count` - a filtered
# drain of a repetitive scene measured 17,195 -> 296 characters. `max` still counts RAW events
# on the client, so this is 1000 events, not 1000 rows.
JOURNAL_DRAIN_MAX = 1000

# What the pump keeps for resources/read. The client's ring is the real buffer; this is a window on
# the recent past so a resource read does not have to consume events the transcript already showed.
# Counts ROWS, and a row may be a coalesced run, so this window now spans more real events than it
# used to for the same number.
JOURNAL_CACHE_EVENTS = 512

JOURNAL_RESOURCE_URI = "hb://journal/recent"


def screenshot_dir():
	"""Where captured frames land. Defaults to <repo>/build/screenshots (resolved from this
	script's own location, so it is correct regardless of the launch cwd); HB_SCREENSHOT_DIR
	overrides it."""
	override = os.environ.get("HB_SCREENSHOT_DIR")
	if override:
		return override
	# agent_mcp.py -> agent_mcp -> tools -> src -> <repo root>
	here = os.path.abspath(__file__)
	repo_root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(here))))
	return os.path.join(repo_root, "build", "screenshots")

# MCP protocol version we implement; we echo the client's requested version when it sends one.
DEFAULT_PROTOCOL_VERSION = "2025-06-18"

SERVER_INFO = {"name": "helbreath-client", "version": "0.1.0"}


def log(message):
	"""Diagnostics go to stderr; stdout is reserved for JSON-RPC frames."""
	sys.stderr.write("[hb-agent-mcp] " + message + "\n")
	sys.stderr.flush()


# --- client bridge connection ------------------------------------------------------------------


class bridge_client:
	"""A lazily-(re)connected socket to the client's agent_bridge, with line framing.

	Replies are demultiplexed by their `id` on a dedicated reader thread rather than by "the next
	line is mine". That is what makes a HELD reply possible: a wait_for can sit unanswered for
	thirty seconds while a journal drain on another thread completes in the meantime, and each
	caller still gets its own reply. The single-line-at-a-time reader this replaced would have
	handed the drain's reply to whoever asked first.
	"""

	def __init__(self):
		self._sock = None
		self._buffer = b""
		self._next_id = 1
		self._send_lock = threading.Lock()   # serializes sends and id allocation
		self._slots_lock = threading.Lock()  # guards _slots
		self._slots = {}                     # id -> [threading.Event, reply dict or None]
		self._reader = None
		self._generation = 0                 # bumped on every drop, so stale readers exit quietly

	# --- connection lifecycle ---

	def _connect_locked(self):
		"""Open the socket and start a reader thread. Caller holds _send_lock."""
		if self._sock is not None:
			return
		sock = socket.create_connection((BRIDGE_HOST, BRIDGE_PORT), timeout=BRIDGE_CONNECT_SECONDS)
		# No socket timeout once connected: the reader thread blocks on recv indefinitely and each
		# caller enforces its OWN deadline on its event. A socket timeout here would abort a
		# legitimately long wait_for.
		sock.settimeout(None)
		self._sock = sock
		self._buffer = b""
		self._generation += 1
		self._reader = threading.Thread(
			target=self._read_loop, args=(sock, self._generation), daemon=True,
			name="hb-bridge-reader")
		self._reader.start()
		log("connected to client bridge at {}:{}".format(BRIDGE_HOST, BRIDGE_PORT))

	def _drop(self, reason):
		"""Close the socket and fail every waiting caller, so nobody blocks on a dead bridge."""
		with self._send_lock:
			if self._sock is not None:
				try:
					self._sock.close()
				except OSError:
					pass
			self._sock = None
			self._buffer = b""
			self._generation += 1
		with self._slots_lock:
			pending = list(self._slots.items())
			self._slots.clear()
		for _, slot in pending:
			slot[1] = {"ok": False, "error": "bridge connection lost: {}".format(reason)}
			slot[0].set()

	def is_connected(self):
		return self._sock is not None

	# --- the reader thread ---

	def _read_loop(self, sock, generation):
		"""Read lines forever, routing each by id to the caller waiting on it."""
		buffer = b""
		try:
			while True:
				chunk = sock.recv(65536)
				if not chunk:
					raise OSError("bridge closed the connection")
				buffer += chunk
				while b"\n" in buffer:
					line, _, buffer = buffer.partition(b"\n")
					line = line.strip()
					if line:
						self._deliver(line)
		except (OSError, ValueError) as error:
			if generation == self._generation:
				self._drop(str(error))
		# a stale generation means _drop already ran for this socket; exit silently

	def _deliver(self, raw_line):
		try:
			reply = json.loads(raw_line.decode("utf-8"))
		except ValueError:
			log("dropping malformed bridge line")
			return
		reply_id = reply.get("id")
		with self._slots_lock:
			slot = self._slots.pop(reply_id, None)
		if slot is None:
			# Nobody is waiting: either the caller already timed out, or the bridge sent something
			# unsolicited. Neither is fatal - log it so it is not invisible.
			log("unmatched bridge reply id {}".format(reply_id))
			return
		slot[1] = reply
		slot[0].set()

	# --- requests ---

	def request(self, cmd, args=None, timeout=None):
		"""Send one command and return the parsed reply dict.

		`timeout` is this caller's own deadline in seconds (default BRIDGE_TIMEOUT_SECONDS). A
		wait_for passes its own, longer, one. Raises RuntimeError on transport failure or timeout so
		callers can surface a friendly message rather than an unhandled socket error.
		"""
		deadline = BRIDGE_TIMEOUT_SECONDS if timeout is None else timeout
		event = threading.Event()
		slot = [event, None]
		message_id = None
		try:
			with self._send_lock:
				self._connect_locked()  # inside the lock+try so a refused connect becomes the error below
				message_id = self._next_id
				self._next_id += 1
				with self._slots_lock:
					self._slots[message_id] = slot
				payload = json.dumps({"id": message_id, "cmd": cmd, "args": args or {}}) + "\n"
				self._sock.sendall(payload.encode("utf-8"))
		except OSError as error:
			if message_id is not None:
				with self._slots_lock:
					self._slots.pop(message_id, None)
			self._drop(str(error))
			raise RuntimeError("bridge transport error: {}".format(error))

		if not event.wait(deadline):
			with self._slots_lock:
				self._slots.pop(message_id, None)
			raise RuntimeError("bridge did not answer '{}' within {:g}s".format(cmd, deadline))
		reply = slot[1]
		if reply is None:
			raise RuntimeError("bridge reply was lost")
		return reply


BRIDGE = bridge_client()


# --- stdout: one writer, one lock --------------------------------------------------------------


class rpc_writer:
	"""Serializes every JSON-RPC frame written to stdout.

	Two things write now - the request path on the main thread and the journal pump on its own -
	and interleaved partial lines would corrupt the host's parse with no useful error. Every write
	goes through here; nothing else touches stdout.
	"""

	def __init__(self, stream):
		self._stream = stream
		self._lock = threading.Lock()

	def send(self, message):
		payload = (json.dumps(message) + "\n").encode("utf-8")
		with self._lock:
			try:
				self._stream.write(payload)
				self._stream.flush()
			except OSError:
				pass  # host closed stdout; main() notices on its own next read


WRITER = rpc_writer(sys.stdout.buffer)


# --- journal pump: bridge events -> MCP notifications ------------------------------------------


class journal_pump:
	"""Drains the client's event journal on an interval and republishes it to the MCP host.

	Only runs once a host has subscribed (or set a log level), so a session that never asks for
	events pays nothing and no client connection is held open needlessly.
	"""

	def __init__(self):
		self._thread = None
		self._stop = threading.Event()
		self._lock = threading.Lock()
		self._cursor = None
		self._recent = []       # the JOURNAL_CACHE_EVENTS most recent events, oldest first
		self._dropped_total = 0
		self._subscribed = False
		self._notify_events = False
		# The subscription: which channels survive, and the grep filter over the rendered line.
		self._channels = []      # empty = every channel
		self._filter = None      # compiled regex, keep-if-matches
		self._exclude = None     # compiled regex, drop-if-matches (wins over _filter)

	# --- control ---

	def set_subscription(self, channels, filter_pattern, exclude_pattern):
		"""Install the channel selection and grep filter. Compiled here so a bad pattern is a tool
		error at the call site rather than a silently-empty stream later."""
		compiled_filter = re.compile(filter_pattern, re.IGNORECASE) if filter_pattern else None
		compiled_exclude = re.compile(exclude_pattern, re.IGNORECASE) if exclude_pattern else None
		with self._lock:
			self._channels = list(channels or [])
			self._filter = compiled_filter
			self._exclude = compiled_exclude

	def describe_subscription(self):
		with self._lock:
			return {
				"channels": list(self._channels) or ["*"],
				"filter": self._filter.pattern if self._filter else None,
				"exclude": self._exclude.pattern if self._exclude else None,
				"streaming": self._notify_events,
				"subscribed_resource": self._subscribed,
			}

	def _passes(self, event):
		"""Caller holds _lock. Channel selection first, then exclude, then filter."""
		if self._channels:
			channel = event.get("channel", "")
			if not any(channel_matches(selector, channel) for selector in self._channels):
				return False
		if self._exclude is None and self._filter is None:
			return True
		subject = event_subject(event)
		if self._exclude is not None and self._exclude.search(subject):
			return False  # exclude wins on a tie: "this channel except the heartbeat"
		if self._filter is not None and not self._filter.search(subject):
			return False
		return True

	def set_streaming(self, enabled):
		"""Turn event notifications on or off. Idempotent."""
		with self._lock:
			self._notify_events = enabled
			want = self._subscribed or self._notify_events
		self._ensure_running(want)

	def set_subscribed(self, enabled):
		with self._lock:
			self._subscribed = enabled
			want = self._subscribed or self._notify_events
		self._ensure_running(want)

	def _ensure_running(self, want):
		if want and self._thread is None:
			self._stop.clear()
			self._thread = threading.Thread(target=self._run, daemon=True, name="hb-journal-pump")
			self._thread.start()
			log("journal pump started")
		elif not want and self._thread is not None:
			self._stop.set()
			self._thread = None
			log("journal pump stopped")

	def is_running(self):
		return self._thread is not None

	# --- the cache, for resources/read ---

	def snapshot(self):
		with self._lock:
			return {
				"cursor": self._cursor,
				"dropped_total": self._dropped_total,
				"streaming": self._notify_events,
				"subscribed": self._subscribed,
				"channels": list(self._channels) or ["*"],
				"filter": self._filter.pattern if self._filter else None,
				"exclude": self._exclude.pattern if self._exclude else None,
				"events": list(self._recent),
			}

	def note_external_drain(self, result):
		"""Fold a manual hb_journal_drain into the pump's cursor.

		Without this the pump and an explicit drain fight over the same cursor and each sees half
		the events. The client's cursor is authoritative, so whoever read last wins.
		"""
		cursor = result.get("cursor")
		if cursor is None:
			return
		with self._lock:
			if self._cursor is None or cursor > self._cursor:
				self._cursor = cursor

	# --- the loop ---

	def _run(self):
		while not self._stop.wait(JOURNAL_POLL_SECONDS):
			try:
				args = {"max": JOURNAL_DRAIN_MAX}
				with self._lock:
					if self._cursor is not None:
						args["since"] = self._cursor
				reply = BRIDGE.request("journal_drain", args)
			except RuntimeError:
				continue  # no client, or it went away: try again next tick rather than dying
			if not reply.get("ok", False):
				continue
			result = reply.get("result") or {}
			events = result.get("events") or []
			dropped = int(result.get("dropped") or 0)
			with self._lock:
				if result.get("cursor") is not None:
					self._cursor = result["cursor"]
				self._dropped_total += dropped
				# The cache holds what the subscription selected, so a resources/read shows the same
				# view the notifications did rather than a second, wider one.
				passing = [event for event in events if self._passes(event)]
				if passing:
					self._recent.extend(passing)
					if len(self._recent) > JOURNAL_CACHE_EVENTS:
						del self._recent[:-JOURNAL_CACHE_EVENTS]
				notify = self._notify_events
				subscribed = self._subscribed
			events = passing
			if dropped > 0:
				# Never silent: a dropped event reads as "nothing happened", which is the one
				# failure mode this whole feature exists to remove.
				self._emit_log("warning", {
					"kind": "journal_dropped",
					"dropped": dropped,
					"note": "events were evicted from the client ring buffer before being read",
				})
			if events and notify:
				for event in events:
					self._emit_log(self._level_for(event), event)
			if events and subscribed:
				WRITER.send({
					"jsonrpc": "2.0",
					"method": "notifications/resources/updated",
					"params": {"uri": JOURNAL_RESOURCE_URI},
				})

	@staticmethod
	def _level_for(event):
		"""Map an event onto an MCP log level so a host can filter by severity.

		The diagnostic channels ARE the severity, so this is a direct read rather than a peek into
		the payload - which is the point of grouping them that way.
		"""
		channel = event.get("channel") or ""
		if channel.endswith(".errors"):
			return "error"
		if channel.endswith(".warnings"):
			return "warning"
		return "info"

	@staticmethod
	def _emit_log(level, payload):
		WRITER.send({
			"jsonrpc": "2.0",
			"method": "notifications/message",
			"params": {"level": level, "logger": "hb-journal", "data": payload},
		})


PUMP = journal_pump()


# --- MCP tool definitions ----------------------------------------------------------------------

TOOLS = [
	{
		"name": "hb_batch",
		"description": "Run a SEQUENCE of client actions in ONE call. Use this by default for anything longer than a "
		               "single action - it is the difference between driving the game at human speed and at one model "
		               "round trip per click. The bridge answers each command within a frame (~16ms), so the cost of "
		               "driving the client is the number of TOOL CALLS, not the actions; ten clicks in one batch are "
		               "effectively free next to ten separate calls. Steps run in order and STOP at the first "
		               "failure, reporting which step failed and that later steps did not run. Interleave hb_wait_for "
		               "steps instead of hb_wait so the sequence advances the moment the game is ready rather than "
		               "after a padded guess. Example - the whole login, one call: click the account field, hb_set_text "
		               "the name, click password, hb_set_text the password, hb_key enter, hb_wait_for "
		               "{state:screen,equals:character_select_screen}, click the slot, click Start, hb_wait_for "
		               "{state:screen,equals:in_game_screen}. Cannot nest, and cannot carry the streaming or "
		               "subscription tools (those are session state, not actions).",
		"inputSchema": {
			"type": "object",
			"properties": {
				"steps": {
					"type": "array",
					"description": "ordered steps, each {tool: '<hb_ tool name>', arguments: {...}}",
					"items": {
						"type": "object",
						"properties": {
							"tool": {"type": "string", "description": "the tool to run for this step"},
							"arguments": {"type": "object", "description": "that tool's own arguments"},
						},
						"required": ["tool"],
					},
				},
			},
			"required": ["steps"],
		},
	},
	{
		"name": "hb_ping",
		"description": "Check the debug client is up and reachable through the bridge. Returns the build string.",
		"inputSchema": {"type": "object", "properties": {}},
	},
	{
		"name": "hb_get_state",
		"description": "Read the live client state: which screen is active (e.g. login_screen, in_game_screen), "
		               "whether a fade transition is in flight, cursor visibility, and the tracked mouse position.",
		"inputSchema": {"type": "object", "properties": {}},
	},
	{
		"name": "hb_probe",
		"description": "Diagnostic: resolve a point and report what is under it - the logical coord, the "
		               "output_size vs window_size (DPI factor; output larger when the display is scaled), "
		               "ui_width, and in-world the world tile, any attackable creature (creature_id + "
		               "attackable), the player's tile/stance, and HUD/stance-button hit-tests. Use to verify "
		               "coordinate translation and to aim clicks precisely.",
		"inputSchema": {
			"type": "object",
			"properties": {
				"x": {"type": "integer"},
				"y": {"type": "integer"},
				"space": {"type": "string", "enum": ["logical", "window"], "description": "coordinate space of x,y (default logical)"},
			},
			"required": ["x", "y"],
		},
	},
	{
		"name": "hb_screenshot",
		"description": "Capture the current client frame: returns it as a PNG image AND auto-saves it under "
		               "build/screenshots. Pass an optional 'name' to label the file (else a timestamp is used).",
		"inputSchema": {
			"type": "object",
			"properties": {
				"name": {"type": "string", "description": "optional filename stem (no extension); default is a timestamp"},
			},
		},
	},
	{
		"name": "hb_mouse_move",
		"description": "Move the cursor without clicking. Coords are logical (640x480 / ui_width) by default; "
		               "pass space='window' to give output-pixel coords read directly off a screenshot.",
		"inputSchema": {
			"type": "object",
			"properties": {
				"x": {"type": "integer"},
				"y": {"type": "integer"},
				"space": {"type": "string", "enum": ["logical", "window"], "description": "coordinate space (default logical)"},
			},
			"required": ["x", "y"],
		},
	},
	{
		"name": "hb_click",
		"description": "Click a position (move there, then press/release). Coords are logical (640x480 / "
		               "ui_width) by default; pass space='window' to click output pixels read off a screenshot. "
		               "In-world, a left click on ground walks there and a left click on a creature attacks it.",
		"inputSchema": {
			"type": "object",
			"properties": {
				"x": {"type": "integer"},
				"y": {"type": "integer"},
				"space": {"type": "string", "enum": ["logical", "window"], "description": "coordinate space (default logical)"},
				"right": {"type": "boolean", "description": "right button instead of left (default false)"},
				"shift": {"type": "boolean", "description": "hold shift (default false)"},
				"ctrl": {"type": "boolean", "description": "hold ctrl (default false; Alt is the crit modifier in-world)"},
			},
			"required": ["x", "y"],
		},
	},
	{
		"name": "hb_mouse_down",
		"description": "Press and HOLD a mouse button at a position, without releasing it. The other half of a "
		               "drag: hb_mouse_down -> hb_mouse_move (any number) -> hb_mouse_up. Coords are logical "
		               "(640x480 / ui_width) by default; pass space='window' for output pixels read off a "
		               "screenshot. The button stays down until hb_mouse_up - always release it.",
		"inputSchema": {
			"type": "object",
			"properties": {
				"x": {"type": "integer"},
				"y": {"type": "integer"},
				"space": {"type": "string", "enum": ["logical", "window"], "description": "coordinate space (default logical)"},
				"right": {"type": "boolean", "description": "right button instead of left (default false)"},
				"shift": {"type": "boolean", "description": "hold shift (default false)"},
				"ctrl": {"type": "boolean", "description": "hold ctrl (default false)"},
			},
			"required": ["x", "y"],
		},
	},
	{
		"name": "hb_mouse_up",
		"description": "Release a held mouse button at a position (moves there first, so this is the last leg "
		               "of a drag). Pair it with hb_mouse_down; the button it releases must be the one pressed. "
		               "Coords are logical by default; pass space='window' for output pixels off a screenshot.",
		"inputSchema": {
			"type": "object",
			"properties": {
				"x": {"type": "integer"},
				"y": {"type": "integer"},
				"space": {"type": "string", "enum": ["logical", "window"], "description": "coordinate space (default logical)"},
				"right": {"type": "boolean", "description": "right button instead of left (default false)"},
				"shift": {"type": "boolean", "description": "hold shift (default false)"},
				"ctrl": {"type": "boolean", "description": "hold ctrl (default false)"},
			},
			"required": ["x", "y"],
		},
	},
	{
		"name": "hb_key",
		"description": "Press a named key. Names: up down left right enter escape backspace delete home end tab, "
		               "the letters a c g h m o p r s u v w x z, and plus minus.",
		"inputSchema": {
			"type": "object",
			"properties": {
				"name": {"type": "string", "description": "key name (see description)"},
				"shift": {"type": "boolean"},
				"ctrl": {"type": "boolean"},
			},
			"required": ["name"],
		},
	},
	{
		"name": "hb_text",
		"description": "Type a string of text into the focused field (APPENDS; use hb_set_text to replace).",
		"inputSchema": {
			"type": "object",
			"properties": {"value": {"type": "string", "description": "UTF-8 text to enter"}},
			"required": ["value"],
		},
	},
	{
		"name": "hb_set_text",
		"description": "Replace the focused field's contents (clear to end, then type). Use for a field that may "
		               "already hold text - e.g. a login username prefilled by 'remember username'.",
		"inputSchema": {
			"type": "object",
			"properties": {"value": {"type": "string", "description": "UTF-8 text to set"}},
			"required": ["value"],
		},
	},
	{
		"name": "hb_wheel",
		"description": "Scroll the mouse wheel at a position. Positive notches scroll up / zoom in (minimap or "
		               "camera zoom in-world); negative scroll down / zoom out. Coords logical by default; "
		               "space='window' for output pixels.",
		"inputSchema": {
			"type": "object",
			"properties": {
				"x": {"type": "integer"},
				"y": {"type": "integer"},
				"space": {"type": "string", "enum": ["logical", "window"]},
				"notches": {"type": "integer", "description": "vertical notches; + = up/zoom-in, - = down/zoom-out"},
			},
			"required": ["notches"],
		},
	},
	{
		"name": "hb_wait",
		"description": "Sleep for a number of milliseconds to let an animation or transition settle before the next "
		               "screenshot or action. Handled in this server, not the client. Prefer hb_wait_for when you are "
		               "waiting for something specific to happen - a blind sleep either wastes time or misses it.",
		"inputSchema": {
			"type": "object",
			"properties": {"ms": {"type": "integer", "description": "milliseconds to wait (max 10000)"}},
			"required": ["ms"],
		},
	},
	{
		"name": "hb_wait_for",
		"description": "Wait until something actually happens, then return with the trail of what did. Give one or "
		               "more conditions; the first to match ends the wait and is named in the reply. Two condition "
		               "forms: an EVENT condition {class, type, match?} matches a journal event (a state condition "
		               "already true returns at once); a STATE condition {state, equals} matches the live value "
		               "hb_get_state would report, e.g. {\"state\":\"screen\",\"equals\":\"in_game_screen\"}. A "
		               "timeout is a normal outcome, not an error - satisfied:false with the events seen meanwhile, "
		               "which is how you verify something did NOT happen. Use this instead of hb_wait + poll.",
		"inputSchema": {
			"type": "object",
			"properties": {
				"conditions": {
					"type": "array",
					"description": "any-of; the first match wins and its index is reported",
					"items": {"type": "object"},
				},
				"timeout_ms": {"type": "integer",
				               "description": "how long to wait before giving up (max {})".format(WAIT_FOR_MAX_MS)},
				"since": {"type": "integer",
				          "description": "journal cursor to report events from; omit for the current position"},
			},
			"required": ["conditions", "timeout_ms"],
		},
	},
	{
		"name": "hb_journal_drain",
		"description": "Read every game event recorded since your last drain - state deltas (movement, stats, stance, "
		               "map, entities), audio and visual events (sound triggers, damage numbers, effects), world-socket "
		               "packets by type, UI events (screen changes, dialogs, button activations), and the diagnostic "
		               "channels client.warnings / client.errors / net.errors (which carry sound refusals, every log "
		               "warning or error, and connection failures). Note net.warnings is declared but silent; chat.message "
		               "is LIVE (chat_send, chat_line, say_message, say_dropped, say_anchor, picker_open/filter/insert/close, "
		               "chat_resize). Packet events cover the WORLD socket "
		               "only, so login and character-select traffic does not appear. Each event "
		               "carries seq, t_ms and frame, so you can read real intervals between them. Pass the cursor from "
		               "the previous reply as 'since' to continue; omit it to start from the oldest retained event. "
		               "ALWAYS check 'dropped' in the reply - a non-zero count means events were evicted from the "
		               "client's ring buffer before you read them, so the trail is incomplete. A run of CONSECUTIVE "
		               "events with identical channel, type and data collapses into ONE row carrying 'count' (how "
		               "many it stands for), 'seq_last' and 't_ms_last' (the run's end); a run of one carries none "
		               "of those and looks exactly as it always did. Use 'count' - it cannot be derived, because a "
		               "filtered drain coalesces the filtered sequence and a run's seqs are not contiguous. 'max' "
		               "counts RAW events, not rows, so paging and the cursor are unaffected. Note a filtered drain "
		               "also CONSUMES the cursor for the channels it excluded, so you cannot come back for a "
		               "different channel over the same window.",
		"inputSchema": {
			"type": "object",
			"properties": {
				"since": {"type": "integer", "description": "cursor from a previous drain"},
				"max": {"type": "integer", "description": "cap on events returned this call"},
				"channels": {
					"type": "array",
					"description": "restrict to these channel selectors; a selector matches by dotted-segment "
					               "prefix, so 'audio' selects audio.sound and audio.refused",
					"items": {"type": "string"},
				},
			},
		},
	},
	{
		"name": "hb_journal_config",
		"description": "Turn individual event classes on or off in the client's journal, or resize its ring buffer. "
		               "Use to silence a noisy class so it cannot crowd out the events you care about during a long "
		               "test. Returns the resulting configuration, so you never have to assume the write took.",
		"inputSchema": {
			"type": "object",
			"properties": {
				"channels": {
					"type": "object",
					"description": "channel selector -> enabled, e.g. {\"net\": false} to silence net.packet and "
					               "net.log together, or {\"audio.sound\": false, \"audio.refused\": true} to keep "
					               "only refusals",
				},
				"capacity": {"type": "integer", "description": "new ring buffer capacity in events"},
			},
		},
	},
	{
		"name": "hb_subscribe",
		"description": "Choose which events reach you while streaming: pick channels and grep them. Observational "
		               "channels are state.player, state.map, state.entity, audio.sound, visual.damage, "
		               "visual.effect, net.packet, chat.message, ui.screen, ui.window, ui.button; DIAGNOSTIC "
		               "channels are client.warnings, client.errors, net.warnings, net.errors - so "
		               "['client.errors','net.errors'] is a standing watch on everything that goes wrong, and "
		               "['client'] catches every client-side complaint including a sound refusal. A selector "
		               "matches by dotted-segment prefix, so 'net' takes net.packet and both net diagnostics. "
		               "'filter' "
		               "keeps only events matching a regex and 'exclude' drops those that match (exclude wins). Both "
		               "are matched, case-insensitively, against the event's rendered line: '<channel>/<type> "
		               "<compact json data>' - so 'char_footstep_run' hits an id inside the payload and "
		               "'^audio[.]refused/' anchors on the channel. Call with no arguments to clear the filter.",
		"inputSchema": {
			"type": "object",
			"properties": {
				"channels": {
					"type": "array",
					"description": "channel selectors to stream; omit or ['*'] for everything",
					"items": {"type": "string"},
				},
				"filter": {"type": "string", "description": "regex; keep only events whose rendered line matches"},
				"exclude": {"type": "string", "description": "regex; drop events whose rendered line matches"},
			},
		},
	},
	{
		"name": "hb_stream",
		"description": "Turn live event notifications on or off for this session. While on, this server drains the "
		               "client's journal continuously and republishes each event to the host as it arrives, so events "
		               "show up without you calling hb_journal_drain. The client's ring buffer is still the real "
		               "record - streaming never loses an event that a drain would have caught.",
		"inputSchema": {
			"type": "object",
			"properties": {"enabled": {"type": "boolean", "description": "true to start streaming, false to stop"}},
			"required": ["enabled"],
		},
	},
	{
		"name": "hb_reload_pivots",
		"description": "Re-read sprite-sheet PIVOTS from the watched .hba tree and apply them to the running "
		               "client's loaded sheets in place, so an anchor authored in the HBA Workbench appears "
		               "without a restart. Debug builds only. Pixels and frame rects are never touched: a sheet "
		               "whose rects or frame count changed is skipped and reported, not half-applied - that is a "
		               "texture re-upload, which this deliberately does not do. The client also watches the tree "
		               "itself every 500ms and runs this same path, so a save usually applies on its own; call "
		               "this to force a reload or to read back exactly which pivots moved.",
		"inputSchema": {
			"type": "object",
			"properties": {
				"archive": {"type": "string",
				            "description": "archive base or file name ('tiles' or 'tiles.hba'); omit for every "
				                           ".hba in the watched directory"},
				"entry": {"type": "string",
				          "description": "an exact entry path ('sprites/objects/03') or a group prefix "
				                         "('sprites/objects'); omit for every sheet"},
				"dir": {"type": "string",
				        "description": "override the watched directory; omit to use the one already resolved "
				                       "(default <asset_root>/../../stage/client/data). A directory given here "
				                       "is remembered for the auto-watch too."},
			},
		},
	},
	{
		"name": "hb_kill_player",
		"description": "TESTING KILL: ask the SERVER to kill the character being played, so that anything "
		               "gated on player death can be tested at all - the dead chat gate, the revive flow, "
		               "corpse rendering for observers, the death UI. Without it none of that is reachable: "
		               "a real death needs a creature's lethal blow, and the town spawn is a multi-map walk "
		               "from anything that can land one. Debug builds only, on both sides. The client sets "
		               "NOTHING locally - it sends a request and the server kills through its ordinary "
		               "kill_player path, so death arrives by exactly the route a real death uses. Only "
		               "works in the entered world (a corpse asking again is ignored by the server). "
		               "Returns as soon as the request is SENT: the death itself lands a round-trip later, "
		               "so observe it with hb_journal_drain / hb_screenshot after a short hb_wait.",
		"inputSchema": {"type": "object", "properties": {}},
	},
]

# The journal, exposed as an MCP resource so a host can subscribe instead of calling a tool.
RESOURCES = [
	{
		"uri": JOURNAL_RESOURCE_URI,
		"name": "Recent game events",
		"description": "The most recent events the client journal produced, newest last, as JSON. Subscribe to be "
		               "notified when new events arrive.",
		"mimeType": "application/json",
	},
]

TOOL_NAMES = {tool["name"] for tool in TOOLS}


# --- tool dispatch -----------------------------------------------------------------------------


def text_content(text):
	return [{"type": "text", "text": text}]


def tool_error(text):
	return {"content": text_content(text), "isError": True}


def require_bridge(cmd, args=None, timeout=None):
	"""Run a bridge command, mapping a dead bridge to a readable message."""
	try:
		reply = BRIDGE.request(cmd, args, timeout=timeout)
	except RuntimeError as error:
		return None, ("Client bridge not reachable at {}:{} ({}). Is a DEBUG client running? "
		              "The bridge is on by default in debug; --no-agent-bridge disables it."
		              .format(BRIDGE_HOST, BRIDGE_PORT, error))
	if not reply.get("ok", False):
		return None, "Client rejected '{}': {}".format(cmd, reply.get("error", "unknown error"))
	return reply.get("result", {}), None


def event_subject(event):
	"""The string a subscription filter is matched against, and the tail of the rendered line.

	Stated in one place because a filter tested against the wrong string fails silently: it is
	`<channel>/<type> <compact json data>`, so a pattern can anchor on the channel or hit a value
	inside the payload.
	"""
	data = event.get("data")
	rendered = "" if data in (None, {}) else " " + json.dumps(data, separators=(",", ":"))
	return "{}/{}{}".format(event.get("channel", "?"), event.get("type", "?"), rendered)


def format_event(event):
	"""One event as a single readable line: the timestamp, what it was, and its payload.

	A COALESCED row - the client collapses a run of consecutive events with identical channel, type
	and data into one - carries `count`, `seq_last` and `t_ms_last`. It renders as `xN` plus the run's
	end time, because the DURATION a run covers is what a reader would otherwise lose when only the
	first event's timestamp survives. A run of one carries none of those fields and renders exactly as
	it always did.

	`count` is authoritative and cannot be derived: `seq_last - seq + 1` is NOT the run length,
	because a filtered drain coalesces the FILTERED sequence and those seqs are not contiguous (a
	104-event run spanning seq 751..1263 was measured on an audio.sound-only drain).
	"""
	count = event.get("count") or 1
	run = "" if count < 2 else " x{} ->{}ms".format(count, event.get("t_ms_last", "?"))
	return "[{}ms f{}{}] {}".format(
		event.get("t_ms", "?"), event.get("frame", "?"), run, event_subject(event))


def channel_matches(selector, channel):
	"""Segment-prefix match, per the contract: `state` matches `state.player`, `stat` does not.

	Compared segment by segment rather than with startswith, which would let `stat` match
	`state.player` - the exact bug the contract calls out.
	"""
	if not selector or selector == "*":
		return True
	want = selector.split(".")
	have = (channel or "").split(".")
	return len(have) >= len(want) and have[:len(want)] == want


def format_reload_pivots(result):
	"""Render a pivot reload. A no-op has to be obviously distinguishable from a real reload, and a
	SKIPPED sheet has to be loud - it means the art changed in a way this cannot apply, so the client
	is still drawing the old geometry and the author would otherwise think the edit landed."""
	lines = []
	scanned = result.get("sheets_scanned", 0)
	changed = result.get("sheets_changed", 0)
	moved = result.get("pivots_changed", 0)
	where = result.get("dir")
	lines.append("{} pivot(s) moved across {} of {} sheet(s) scanned{}".format(
		moved, changed, scanned, "  [{}]".format(where) if where else ""))
	if not moved and not result.get("skipped"):
		lines.append("no change - the sheets on disk match what the client already has")
	for sheet in result.get("sheets") or []:
		if not sheet.get("moved"):
			continue
		lines.append("  {}/{}  slot {}  {} frame(s), {} moved{}".format(
			sheet.get("archive", "?"), sheet.get("entry", "?"), sheet.get("slot", "?"),
			sheet.get("frames", "?"), sheet.get("moved", 0),
			"  (shadow bakes dropped)" if sheet.get("shadows_dropped") else ""))
		for change in sheet.get("changes") or []:
			frm, to = change.get("from") or [], change.get("to") or []
			lines.append("      frame {}: ({},{}) -> ({},{})".format(
				change.get("frame", "?"), *(list(frm) + list(to))[:4]))
		if sheet.get("changes_omitted"):
			lines.append("      ... {} more not listed".format(sheet["changes_omitted"]))
	for skip in result.get("skipped") or []:
		lines.append("  SKIPPED {}/{}: {}".format(
			skip.get("archive", "?"), skip.get("entry", "?"), skip.get("reason", "?")))
	if result.get("read_error"):
		lines.append("  read error: {}".format(result["read_error"]))
	return "\n".join(lines)


def format_journal(result):
	"""Render a drain. Events go one per line because the interval BETWEEN them is usually the
	point, and that is unreadable in pretty-printed JSON."""
	events = result.get("events") or []
	dropped = int(result.get("dropped") or 0)
	lines = []
	if dropped > 0:
		lines.append("WARNING: {} event(s) were evicted from the client ring buffer before this "
		             "drain - the trail below is INCOMPLETE. Drain more often, raise the capacity "
		             "with hb_journal_config, or switch off a noisy class.".format(dropped))
	lines.append("cursor {} - {} event(s)".format(result.get("cursor"), len(events)))
	if result.get("truncated"):
		# Without this a caller cannot tell a full page from the end of the ring: on truncation the
		# cursor is only last_returned_seq + 1, so there is more sitting behind it.
		lines.append("MORE PENDING: this page was truncated - drain again with since={} to continue."
		             .format(result.get("cursor")))
	lines.extend(format_event(event) for event in events)
	if not events:
		lines.append("(nothing recorded since the last drain)")
	return "\n".join(lines)


def format_wait_for(result):
	"""Render a wait. States the outcome first - a timeout is a legitimate answer, so it must not
	read like a failure."""
	events = result.get("events") or []
	lines = []
	if result.get("satisfied"):
		matched = result.get("matched") or {}
		lines.append("SATISFIED by condition {}: {}".format(
			matched.get("index"), json.dumps(matched.get("condition"), separators=(",", ":"))))
		# What actually fired, not merely that something did - this is what saves a follow-up call.
		if matched.get("event") is not None:
			lines.append("  fired by: " + format_event(matched["event"]))
		if matched.get("observed") is not None:
			lines.append("  observed: " + json.dumps(matched["observed"], separators=(",", ":")))
	else:
		lines.append("TIMED OUT - none of the conditions matched. This is a result, not an error: "
		             "if you were checking that something does NOT happen, this is your pass.")
	# Present on both outcomes: the resulting state after a match, or how far things got after a
	# timeout. Either way it removes a follow-up get_state.
	if result.get("state") is not None:
		lines.append("state at settle: " + json.dumps(result["state"], separators=(",", ":")))
	dropped = int(result.get("dropped") or 0)
	if dropped > 0:
		lines.append("WARNING: {} event(s) evicted unread while waiting - the trail is incomplete.".format(dropped))
	lines.append("cursor {} - {} event(s) meanwhile".format(result.get("cursor"), len(events)))
	if result.get("truncated"):
		lines.append("MORE PENDING: the trail was truncated - drain from since={} for the rest."
		             .format(result.get("cursor")))
	lines.extend(format_event(event) for event in events)
	return "\n".join(lines)


def with_space(arguments, args):
	"""Forward an optional coordinate-space selector to the client command."""
	if arguments.get("space"):
		args["space"] = str(arguments["space"])
	return args


# --- batching ----------------------------------------------------------------------------------
# The whole point of this tool. The bridge answers within one frame (~16ms), so bridge latency is
# never what makes driving the client slow - it is that ONE MCP TOOL CALL COSTS ONE MODEL ROUND TRIP,
# a couple of seconds each. Logging in and reaching the world took 11 calls, of which two were blind
# `hb_wait` sleeps totalling 9.5 seconds that were guesses padded for safety.
#
# A batch collapses that into a single call: the local socket round trip is sub-millisecond, so the
# server can walk the steps itself. Combined with wait_for replacing the blind sleeps, the whole
# login sequence becomes one tool call that finishes the instant the game is actually ready.

# A batch runs unattended, so it is bounded: a runaway sequence must not hold the host for minutes.
BATCH_MAX_STEPS = 64
BATCH_MAX_TOTAL_SECONDS = 180.0

# Which tools a batch step may name. Deliberately excludes hb_batch (no nesting - it would make the
# bound above meaningless) and the streaming/subscription tools, which are session state rather than
# actions and have no business inside a sequence.
BATCH_ALLOWED = {
	"hb_ping", "hb_get_state", "hb_probe", "hb_screenshot", "hb_mouse_move", "hb_click",
	"hb_mouse_down", "hb_mouse_up",
	"hb_key", "hb_text", "hb_set_text", "hb_wheel", "hb_wait", "hb_wait_for",
	"hb_journal_drain", "hb_kill_player",
}


def run_batch(arguments):
	"""Execute a sequence of steps in order, stopping at the first failure.

	Returns one result listing every step's outcome. Stopping rather than pressing on is deliberate:
	a click that missed leaves the client in a state the rest of the sequence was not written for,
	and blundering through produces a confusing end state instead of a clear error.
	"""
	steps = arguments.get("steps")
	if not isinstance(steps, list) or not steps:
		return tool_error("hb_batch needs a non-empty 'steps' array")
	if len(steps) > BATCH_MAX_STEPS:
		return tool_error("hb_batch takes at most {} steps ({} given)".format(BATCH_MAX_STEPS, len(steps)))

	# Validate the WHOLE batch before running any of it: a typo in step 9 should not leave the
	# client half-driven through steps 1-8.
	for index, step in enumerate(steps):
		if not isinstance(step, dict):
			return tool_error("step {} is not an object".format(index))
		tool = step.get("tool")
		if tool not in BATCH_ALLOWED:
			return tool_error(
				"step {}: '{}' cannot be used in a batch. Allowed: {}".format(
					index, tool, ", ".join(sorted(BATCH_ALLOWED))))

	lines = []
	started = time.monotonic()
	for index, step in enumerate(steps):
		tool = step["tool"]
		step_args = step.get("arguments") or step.get("args") or {}
		elapsed = time.monotonic() - started
		if elapsed > BATCH_MAX_TOTAL_SECONDS:
			lines.append("step {} [{}]: ABORTED - batch exceeded its {:g}s budget".format(
				index, tool, BATCH_MAX_TOTAL_SECONDS))
			lines.append("")
			lines.append("BATCH ABORTED at step {} of {}.".format(index, len(steps)))
			return {"content": text_content("\n".join(lines)), "isError": True}
		try:
			outcome = append_tapped_errors(dispatch_tool(tool, step_args))
		except Exception as error:  # a step must not kill the batch or the server
			lines.append("step {} [{}]: ERROR {}".format(index, tool, error))
			lines.append("")
			lines.append("BATCH FAILED at step {} of {}.".format(index, len(steps)))
			return {"content": text_content("\n".join(lines)), "isError": True}

		text = ""
		for block in outcome.get("content") or []:
			if block.get("type") == "text":
				text = block.get("text", "")
				break
		if outcome.get("isError"):
			lines.append("step {} [{}]: FAILED".format(index, tool))
			lines.append(indent_block(text))
			lines.append("")
			lines.append("BATCH FAILED at step {} of {} - the remaining {} step(s) were NOT run, so the "
			             "client is left partway through the sequence.".format(
				             index, len(steps), len(steps) - index - 1))
			return {"content": text_content("\n".join(lines)), "isError": True}

		lines.append("step {} [{}]: ok".format(index, tool))
		if text:
			lines.append(indent_block(text))

	lines.append("")
	lines.append("batch complete: {} step(s) in {:.2f}s".format(len(steps), time.monotonic() - started))
	return {"content": text_content("\n".join(lines))}


def indent_block(text):
	"""Indent a step's own output so the step boundaries stay readable in a long batch."""
	return "\n".join("    " + line for line in (text or "").splitlines())


# --- the error tap ---------------------------------------------------------------------------------
# Failures must reach the driving agent IN THE MOMENT, attached to whatever it was doing, rather than
# waiting to be found by a later drain or a hand-read of client.log (user-directed 2026-09-03).
#
# It reads through wait_for with a zero timeout and a never-matching condition, because that path is
# NON-CONSUMING - verified against a live client. journal_drain would be catastrophic here: an
# untruncated drain sets the client's read cursor to m_next_seq and resets the dropped counter, so it
# consumes EVERY event including the ones a channel filter excluded. A tap built on it would silently
# eat the agent's own journal. (A dedicated journal_peek command would be cleaner; this works today.)
TAP_CHANNELS = ("client.errors", "net.errors")
TAP_NEVER_MATCHES = {"channel": "tap.never_matches"}
TAP_MAX_REPORTED = 8


class error_tap:
	def __init__(self):
		self._cursor = None
		self._lock = threading.Lock()

	def arm(self):
		"""Set the cursor to now, so a tap reports only what happens from here on."""
		with self._lock:
			if self._cursor is not None:
				return
		try:
			reply = BRIDGE.request("wait_for", {"conditions": [TAP_NEVER_MATCHES], "timeout_ms": 0})
		except RuntimeError:
			return
		result = reply.get("result") or {}
		with self._lock:
			self._cursor = result.get("cursor")

	def collect(self):
		"""Return error events since the last check, or [] - never raises, never blocks."""
		try:
			with self._lock:
				since = self._cursor
			args = {"conditions": [TAP_NEVER_MATCHES], "timeout_ms": 0}
			if since is not None:
				args["since"] = since
			reply = BRIDGE.request("wait_for", args, timeout=BRIDGE_TIMEOUT_SECONDS)
			if not reply.get("ok", False):
				return []
			result = reply.get("result") or {}
			with self._lock:
				self._cursor = result.get("cursor", since)
			if since is None:
				return []  # first call only established the cursor
			return [event for event in (result.get("events") or [])
			        if (event.get("channel") or "") in TAP_CHANNELS]
		except Exception:
			return []  # a diagnostic must never be the thing that breaks the call it rode along with


TAP = error_tap()


def append_tapped_errors(outcome):
	"""Fold any errors that occurred during this call into its own result."""
	events = TAP.collect()
	if not events:
		return outcome
	lines = ["", "!! {} ERROR(S) OCCURRED IN THE CLIENT DURING THIS CALL:".format(len(events))]
	for event in events[:TAP_MAX_REPORTED]:
		lines.append("   " + format_event(event))
	if len(events) > TAP_MAX_REPORTED:
		lines.append("   ... and {} more - hb_journal_drain {{channels:['client.errors','net.errors']}}"
		             .format(len(events) - TAP_MAX_REPORTED))
	content = list(outcome.get("content") or [])
	content.append({"type": "text", "text": "\n".join(lines)})
	tapped = dict(outcome)
	tapped["content"] = content
	return tapped


def call_tool(name, arguments):
	"""Dispatch a tool and fold in any client errors that happened while it ran.

	Batches tap per STEP (inside run_batch) so an error is attributed to the action that caused it;
	everything else taps once here.
	"""
	if name == "hb_batch":
		TAP.arm()
		return dispatch_tool(name, arguments)
	TAP.arm()
	return append_tapped_errors(dispatch_tool(name, arguments))


def dispatch_tool(name, arguments):
	arguments = arguments or {}

	if name == "hb_batch":
		return run_batch(arguments)

	if name == "hb_wait":
		milliseconds = max(0, min(int(arguments.get("ms", 0)), 10000))
		time.sleep(milliseconds / 1000.0)
		return {"content": text_content("waited {} ms".format(milliseconds))}

	if name == "hb_subscribe":
		channels = [str(item) for item in (arguments.get("channels") or []) if str(item) != "*"]
		try:
			PUMP.set_subscription(channels, arguments.get("filter"), arguments.get("exclude"))
		except re.error as error:
			# Name the fault: a bad pattern that silently matched nothing would look like a dead game.
			return tool_error("bad regex: {}".format(error))
		return {"content": text_content(
			"subscription set\n" + json.dumps(PUMP.describe_subscription(), indent=2) +
			"\n\nPatterns are matched against '<channel>/<type> <compact json data>'.")}

	if name == "hb_stream":
		enabled = bool(arguments.get("enabled", False))
		PUMP.set_streaming(enabled)
		if enabled:
			return {"content": text_content(
				"streaming on - draining the client journal every {:g}s and republishing each event as a "
				"notification. The client's ring buffer remains the record, so nothing is lost between ticks."
				.format(JOURNAL_POLL_SECONDS))}
		return {"content": text_content("streaming off")}

	if name == "hb_wait_for":
		conditions = arguments.get("conditions") or []
		if not isinstance(conditions, list) or not conditions:
			return tool_error("hb_wait_for needs a non-empty 'conditions' array")
		requested_ms = int(arguments.get("timeout_ms", 0))
		if requested_ms <= 0:
			return tool_error("hb_wait_for needs a positive 'timeout_ms'")
		if requested_ms > WAIT_FOR_MAX_MS:
			return tool_error("timeout_ms {} exceeds the {} ms maximum the client will hold a wait for"
			                  .format(requested_ms, WAIT_FOR_MAX_MS))
		if len(conditions) > WAIT_FOR_MAX_CONDITIONS:
			return tool_error("at most {} conditions ({} given)".format(
				WAIT_FOR_MAX_CONDITIONS, len(conditions)))
		args = {"conditions": conditions, "timeout_ms": requested_ms}
		if arguments.get("since") is not None:
			args["since"] = int(arguments["since"])
		# The client answers its own timeout, so allow slack beyond it before calling the transport
		# dead - otherwise a wait that legitimately ran its full course reads as a broken bridge.
		result, error = require_bridge(
			"wait_for", args, timeout=(requested_ms / 1000.0) + WAIT_FOR_SLACK_SECONDS)
		if error:
			return tool_error(error)
		PUMP.note_external_drain(result)
		return {"content": text_content(format_wait_for(result))}

	if name == "hb_reload_pivots":
		args = {}
		for key in ("archive", "entry", "dir"):
			if arguments.get(key):
				args[key] = str(arguments[key])
		result, error = require_bridge("reload_pivots", args)
		if error:
			return tool_error(error)
		return {"content": text_content(format_reload_pivots(result))}

	if name == "hb_kill_player":
		# The request only leaves the client here; the death arrives from the server frames later, as the
		# ordinary attack_event + entity_hp. Say so in the reply so nobody reads "ok" as "already dead"
		# and screenshots the living character.
		_sent, error = require_bridge("kill_player")
		if error:
			return tool_error(error)
		return {"content": text_content(
			"kill request sent to the server - death arrives on the wire (attack_event killed=1 + "
			"entity_hp hp=0), so allow a round-trip before reading the state")}

	if name == "hb_journal_drain":
		args = {}
		for key in ("since", "max"):
			if arguments.get(key) is not None:
				args[key] = int(arguments[key])
		if arguments.get("channels"):
			args["channels"] = [str(item) for item in arguments["channels"]]
		result, error = require_bridge("journal_drain", args)
		if error:
			return tool_error(error)
		PUMP.note_external_drain(result)
		return {"content": text_content(format_journal(result))}

	if name == "hb_journal_config":
		args = {}
		if isinstance(arguments.get("channels"), dict):
			args["channels"] = {str(k): bool(v) for k, v in arguments["channels"].items()}
		if arguments.get("capacity") is not None:
			args["capacity"] = int(arguments["capacity"])
		if not args:
			return tool_error("hb_journal_config needs 'channels' and/or 'capacity'")
		result, error = require_bridge("journal_config", args)
		if error:
			return tool_error(error)
		return {"content": text_content(json.dumps(result, indent=2))}

	if name == "hb_ping":
		result, error = require_bridge("ping")
		if error:
			return tool_error(error)
		return {"content": text_content("ok - build: {}".format(result.get("build", "unknown")))}

	if name == "hb_get_state":
		result, error = require_bridge("get_state")
		if error:
			return tool_error(error)
		return {"content": text_content(json.dumps(result, indent=2))}

	if name == "hb_probe":
		args = with_space(arguments, {"x": int(arguments.get("x", 0)), "y": int(arguments.get("y", 0))})
		result, error = require_bridge("probe_point", args)
		if error:
			return tool_error(error)
		return {"content": text_content(json.dumps(result, indent=2))}

	if name == "hb_screenshot":
		# the client writes the PNG to an absolute path we hand it (stbi_write_png does NOT create
		# parent dirs, so we make the folder first); both processes share this machine's filesystem
		shot_dir = screenshot_dir()
		try:
			os.makedirs(shot_dir, exist_ok=True)
		except OSError as make_error:
			return tool_error("could not create screenshot dir {}: {}".format(shot_dir, make_error))
		requested = str(arguments.get("name", "")).strip()
		stem = "".join(ch for ch in requested if ch.isalnum() or ch in ("_", "-")) or time.strftime("shot_%Y%m%d_%H%M%S")
		shot_path = os.path.join(shot_dir, stem + ".png")
		suffix = 1
		while os.path.exists(shot_path):  # never clobber an existing capture (same second / same name)
			shot_path = os.path.join(shot_dir, "{}_{}.png".format(stem, suffix))
			suffix += 1
		result, error = require_bridge("screenshot", {"path": shot_path})
		if error:
			return tool_error(error)
		saved = result.get("path", shot_path)
		try:
			with open(saved, "rb") as handle:
				encoded = base64.b64encode(handle.read()).decode("ascii")
		except OSError as read_error:
			return tool_error("client saved the screenshot but it could not be read: {}".format(read_error))
		return {"content": [
			{"type": "image", "data": encoded, "mimeType": "image/png"},
			{"type": "text", "text": "saved: {}".format(saved)},
		]}

	if name == "hb_mouse_move":
		args = with_space(arguments, {"x": int(arguments.get("x", 0)), "y": int(arguments.get("y", 0))})
		_, error = require_bridge("mouse_move", args)
		if error:
			return tool_error(error)
		return {"content": text_content("moved to ({}, {}) [{}]".format(
			arguments.get("x"), arguments.get("y"), arguments.get("space", "logical")))}

	if name == "hb_click":
		args = with_space(arguments, {
			"x": int(arguments.get("x", 0)),
			"y": int(arguments.get("y", 0)),
			"right": bool(arguments.get("right", False)),
			"shift": bool(arguments.get("shift", False)),
			"ctrl": bool(arguments.get("ctrl", False)),
		})
		_, error = require_bridge("click", args)
		if error:
			return tool_error(error)
		button = "right" if args["right"] else "left"
		return {"content": text_content("{}-clicked ({}, {}) [{}]".format(
			button, args["x"], args["y"], arguments.get("space", "logical")))}

	# The two halves of a click. They share everything but the wire command, so they share the body:
	# a drag is mouse_down, then any number of hb_mouse_move steps, then mouse_up.
	if name in ("hb_mouse_down", "hb_mouse_up"):
		args = with_space(arguments, {
			"x": int(arguments.get("x", 0)),
			"y": int(arguments.get("y", 0)),
			"right": bool(arguments.get("right", False)),
			"shift": bool(arguments.get("shift", False)),
			"ctrl": bool(arguments.get("ctrl", False)),
		})
		command = "mouse_down" if name == "hb_mouse_down" else "mouse_up"
		_, error = require_bridge(command, args)
		if error:
			return tool_error(error)
		button = "right" if args["right"] else "left"
		verb = "pressed" if command == "mouse_down" else "released"
		return {"content": text_content("{} {} at ({}, {}) [{}]".format(
			verb, button, args["x"], args["y"], arguments.get("space", "logical")))}

	if name == "hb_key":
		args = {
			"name": str(arguments.get("name", "")),
			"shift": bool(arguments.get("shift", False)),
			"ctrl": bool(arguments.get("ctrl", False)),
			"repeat": bool(arguments.get("repeat", False)),
		}
		_, error = require_bridge("key", args)
		if error:
			return tool_error(error)
		return {"content": text_content("pressed key '{}'".format(args["name"]))}

	if name == "hb_text":
		_, error = require_bridge("text", {"value": str(arguments.get("value", ""))})
		if error:
			return tool_error(error)
		return {"content": text_content("typed {} chars".format(len(str(arguments.get("value", "")))))}

	if name == "hb_set_text":
		_, error = require_bridge("set_text", {"value": str(arguments.get("value", ""))})
		if error:
			return tool_error(error)
		return {"content": text_content("set field to '{}'".format(str(arguments.get("value", ""))))}

	if name == "hb_wheel":
		args = with_space(arguments, {
			"x": int(arguments.get("x", 0)),
			"y": int(arguments.get("y", 0)),
			"notches": int(arguments.get("notches", 0)),
		})
		_, error = require_bridge("wheel", args)
		if error:
			return tool_error(error)
		return {"content": text_content("wheel {} notch(es) at ({}, {})".format(args["notches"], args["x"], args["y"]))}

	return tool_error("unknown tool: {}".format(name))


# --- JSON-RPC / MCP plumbing -------------------------------------------------------------------


def make_result(request_id, result):
	return {"jsonrpc": "2.0", "id": request_id, "result": result}


def make_error(request_id, code, message):
	return {"jsonrpc": "2.0", "id": request_id, "error": {"code": code, "message": message}}


def handle_request(message):
	"""Return a response dict, or None for notifications (no id / nothing to answer)."""
	method = message.get("method")
	request_id = message.get("id")
	params = message.get("params") or {}

	if method == "initialize":
		protocol_version = params.get("protocolVersion", DEFAULT_PROTOCOL_VERSION)
		return make_result(request_id, {
			"protocolVersion": protocol_version,
			# logging: journal events are republished as notifications/message.
			# resources with subscribe: the journal is readable and subscribable as a resource.
			"capabilities": {
				"tools": {},
				"logging": {},
				"resources": {"subscribe": True, "listChanged": False},
			},
			"serverInfo": SERVER_INFO,
		})

	if method == "notifications/initialized":
		return None  # notification: no response

	if method == "ping":
		return make_result(request_id, {})

	if method == "logging/setLevel":
		# A host setting a level is asking to receive events; treat anything but "emergency" as
		# opting in. This is the hook that starts the pump for hosts that never call hb_stream.
		level = str(params.get("level", "info"))
		PUMP.set_streaming(level != "emergency")
		return make_result(request_id, {})

	if method == "resources/list":
		return make_result(request_id, {"resources": RESOURCES})

	if method == "resources/read":
		uri = params.get("uri")
		if uri != JOURNAL_RESOURCE_URI:
			return make_error(request_id, -32602, "unknown resource: {}".format(uri))
		return make_result(request_id, {"contents": [{
			"uri": JOURNAL_RESOURCE_URI,
			"mimeType": "application/json",
			"text": json.dumps(PUMP.snapshot(), indent=2),
		}]})

	if method == "resources/subscribe":
		if params.get("uri") != JOURNAL_RESOURCE_URI:
			return make_error(request_id, -32602, "unknown resource: {}".format(params.get("uri")))
		PUMP.set_subscribed(True)
		return make_result(request_id, {})

	if method == "resources/unsubscribe":
		PUMP.set_subscribed(False)
		return make_result(request_id, {})

	if method == "tools/list":
		return make_result(request_id, {"tools": TOOLS})

	if method == "tools/call":
		name = params.get("name")
		if name not in TOOL_NAMES:
			return make_error(request_id, -32602, "unknown tool: {}".format(name))
		try:
			return make_result(request_id, call_tool(name, params.get("arguments") or {}))
		except Exception as error:  # a tool failure must not kill the server
			log("tool '{}' raised: {}".format(name, error))
			return make_result(request_id, tool_error("internal error: {}".format(error)))

	if request_id is None:
		return None  # unknown notification: ignore
	return make_error(request_id, -32601, "method not found: {}".format(method))


def main():
	log("starting (bridge target {}:{})".format(BRIDGE_HOST, BRIDGE_PORT))
	stdin = sys.stdin.buffer
	stdout = sys.stdout.buffer
	while True:
		raw = stdin.readline()
		if not raw:
			break  # host closed stdin -> exit
		line = raw.decode("utf-8").strip()
		if not line:
			continue
		try:
			message = json.loads(line)
		except ValueError:
			log("dropping non-JSON line")
			continue
		response = handle_request(message)
		if response is not None:
			stdout.write((json.dumps(response) + "\n").encode("utf-8"))
			stdout.flush()
	log("stdin closed, exiting")


if __name__ == "__main__":
	main()
