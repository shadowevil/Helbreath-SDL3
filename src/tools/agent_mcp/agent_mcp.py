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
import socket
import sys
import threading
import time

# --- configuration -----------------------------------------------------------------------------

BRIDGE_HOST = "127.0.0.1"
BRIDGE_PORT = int(os.environ.get("HB_AGENT_PORT", "8791"))
BRIDGE_TIMEOUT_SECONDS = 5.0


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
	"""A lazily-(re)connected socket to the client's agent_bridge, with line framing."""

	def __init__(self):
		self._sock = None
		self._buffer = b""
		self._next_id = 1
		self._lock = threading.Lock()

	def _connect(self):
		if self._sock is not None:
			return
		sock = socket.create_connection((BRIDGE_HOST, BRIDGE_PORT), timeout=BRIDGE_TIMEOUT_SECONDS)
		sock.settimeout(BRIDGE_TIMEOUT_SECONDS)
		self._sock = sock
		self._buffer = b""
		log("connected to client bridge at {}:{}".format(BRIDGE_HOST, BRIDGE_PORT))

	def _drop(self):
		if self._sock is not None:
			try:
				self._sock.close()
			except OSError:
				pass
		self._sock = None
		self._buffer = b""

	def request(self, cmd, args=None):
		"""Send one command and return the parsed reply dict. Raises RuntimeError on transport failure
		(including a refused connection when no debug client is running), so callers can surface a friendly
		message rather than an unhandled socket error."""
		with self._lock:
			message_id = self._next_id
			self._next_id += 1
			payload = json.dumps({"id": message_id, "cmd": cmd, "args": args or {}}) + "\n"
			try:
				self._connect()  # inside the try so a refused/failed connect becomes the friendly error below
				self._sock.sendall(payload.encode("utf-8"))
				line = self._read_line()
			except OSError as error:
				self._drop()
				raise RuntimeError("bridge transport error: {}".format(error))
			try:
				return json.loads(line)
			except ValueError as error:
				raise RuntimeError("bridge sent malformed reply: {}".format(error))

	def _read_line(self):
		"""Read one '\\n'-terminated line, blocking up to the socket timeout."""
		while b"\n" not in self._buffer:
			chunk = self._sock.recv(65536)
			if not chunk:
				raise OSError("bridge closed the connection")
			self._buffer += chunk
		line, _, rest = self._buffer.partition(b"\n")
		self._buffer = rest
		return line.decode("utf-8")


BRIDGE = bridge_client()


# --- MCP tool definitions ----------------------------------------------------------------------

TOOLS = [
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
		               "screenshot or action. Handled in this server, not the client.",
		"inputSchema": {
			"type": "object",
			"properties": {"ms": {"type": "integer", "description": "milliseconds to wait (max 10000)"}},
			"required": ["ms"],
		},
	},
]

TOOL_NAMES = {tool["name"] for tool in TOOLS}


# --- tool dispatch -----------------------------------------------------------------------------


def text_content(text):
	return [{"type": "text", "text": text}]


def tool_error(text):
	return {"content": text_content(text), "isError": True}


def require_bridge(cmd, args=None):
	"""Run a bridge command, mapping a dead bridge to a readable message."""
	try:
		reply = BRIDGE.request(cmd, args)
	except RuntimeError as error:
		return None, ("Client bridge not reachable at {}:{} ({}). Is a DEBUG client running? "
		              "The bridge is on by default in debug; --no-agent-bridge disables it."
		              .format(BRIDGE_HOST, BRIDGE_PORT, error))
	if not reply.get("ok", False):
		return None, "Client rejected '{}': {}".format(cmd, reply.get("error", "unknown error"))
	return reply.get("result", {}), None


def with_space(arguments, args):
	"""Forward an optional coordinate-space selector to the client command."""
	if arguments.get("space"):
		args["space"] = str(arguments["space"])
	return args


def call_tool(name, arguments):
	arguments = arguments or {}

	if name == "hb_wait":
		milliseconds = max(0, min(int(arguments.get("ms", 0)), 10000))
		time.sleep(milliseconds / 1000.0)
		return {"content": text_content("waited {} ms".format(milliseconds))}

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

	if name == "hb_key":
		args = {
			"name": str(arguments.get("name", "")),
			"shift": bool(arguments.get("shift", False)),
			"ctrl": bool(arguments.get("ctrl", False)),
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
			"capabilities": {"tools": {}},
			"serverInfo": SERVER_INFO,
		})

	if method == "notifications/initialized":
		return None  # notification: no response

	if method == "ping":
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
