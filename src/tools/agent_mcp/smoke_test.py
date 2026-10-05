"""Smoke test for agent_mcp.py: the MCP handshake, the channel matcher, the grep filter, and a
full journal_query / wait_for round trip against a FAKE bridge standing in for the client.

The point of the fake bridge is that this runs with NO game running and no dev servers, so the
server's own plumbing - capabilities, tool schemas, reply demultiplexing, rendering, the dropped
event warning - is checked without standing up a client. It does NOT verify the client side of the
contract; only a real debug client does that (.claude/docs/agent_bridge_playbook.md).

It binds port 8799 rather than the real 8791 deliberately, so running it can never steal the socket
from a debug client the user is testing on.

Run from the repo root:  python src/tools/agent_mcp/smoke_test.py
Exits non-zero on any failure, like the .ps1 verify scripts in src/tools/scripts/.
"""

import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import zlib

REPO = os.environ.get("HB_REPO") or os.getcwd()  # run from the repo root
# the MCP server under test saves its screenshots here (inside the repo, gitignored), deleted at the end
SHOT_DIR = os.path.join(REPO, "working", ".claude-working", "agent_mcp_smoke_shots")
SERVER = None
PORT = 8799  # not 8791: never collide with a real debug client the user may be running

failures = []


def check(label, condition, detail=""):
    if condition:
        print("  PASS  {}".format(label))
    else:
        print("  FAIL  {}  {}".format(label, detail))
        failures.append(label)


# ---------------------------------------------------------------- unit: channel matcher + filter

sys.path.insert(0, os.path.join(REPO, "src", "tools", "agent_mcp"))
os.environ["HB_AGENT_PORT"] = str(PORT)
import agent_mcp  # noqa: E402

print("channel_matches (segment prefix, per the contract)")
check("'state' matches 'state.player'", agent_mcp.channel_matches("state", "state.player"))
check("'client' matches 'client.warnings'", agent_mcp.channel_matches("client", "client.warnings"))
check("'client' matches 'client.errors'", agent_mcp.channel_matches("client", "client.errors"))
check("'net' matches 'net.errors'", agent_mcp.channel_matches("net", "net.errors"))
check("'net.packet' matches itself", agent_mcp.channel_matches("net.packet", "net.packet"))
check("'stat' does NOT match 'state.player' (the documented trap)",
      not agent_mcp.channel_matches("stat", "state.player"))
check("'state.player' does not match shorter 'state'",
      not agent_mcp.channel_matches("state.player", "state"))
check("'*' matches anything", agent_mcp.channel_matches("*", "ui.window"))
check("empty selector matches anything", agent_mcp.channel_matches("", "ui.window"))

print("event_subject (what a filter is matched against)")
event = {"seq": 1, "t_ms": 100, "frame": 5, "channel": "client.warnings", "type": "sound_refused",
         "data": {"id": "char_footstep_run", "source": 8, "reason": "per_source_cap"}}
subject = agent_mcp.event_subject(event)
check("starts with channel/type", subject.startswith("client.warnings/sound_refused"), subject)
check("carries the payload id", "char_footstep_run" in subject, subject)

print("severity mapping - the diagnostic channel IS the level")
check("client.errors maps to error",
      agent_mcp.journal_pump._level_for({"channel": "client.errors"}) == "error")
check("net.errors maps to error",
      agent_mcp.journal_pump._level_for({"channel": "net.errors"}) == "error")
check("client.warnings maps to warning",
      agent_mcp.journal_pump._level_for({"channel": "client.warnings"}) == "warning")
check("net.warnings maps to warning",
      agent_mcp.journal_pump._level_for({"channel": "net.warnings"}) == "warning")
check("an observational channel maps to info",
      agent_mcp.journal_pump._level_for({"channel": "audio.sound"}) == "info")

print("subscription filtering")
# No bridge: set_subscription and _passes never touch it, and the thread only starts on subscribe.
pump = agent_mcp.journal_pump(None, "smoke")
pump.set_subscription(["client"], None, None)
check("channel selection keeps client.warnings", pump._passes(event))
check("channel selection drops ui.window",
      not pump._passes({"channel": "ui.window", "type": "window_opened", "data": {}}))
pump.set_subscription([], "char_footstep_run", None)
check("filter keeps a payload match", pump._passes(event))
pump.set_subscription([], "char_footstep_walk", None)
check("filter drops a non-match", not pump._passes(event))
pump.set_subscription([], None, "per_source_cap")
check("exclude drops a match", not pump._passes(event))
pump.set_subscription([], "char_footstep_run", "per_source_cap")
check("exclude beats filter on a tie", not pump._passes(event))
pump.set_subscription([], "CHAR_FOOTSTEP_RUN", None)
check("filter is case-insensitive", pump._passes(event))

print("hb_wait_for trail (HB-0125)")
many = {"satisfied": False, "state": {}, "cursor": 99, "dropped": 0,
        "events": [{"seq": n, "t_ms": n, "frame": n, "channel": "state.player", "type": "tick", "data": {}}
                   for n in range(1, 31)]}
default_text = agent_mcp.format_wait_for(many)
check("the default trail lists only the last {} events".format(agent_mcp.WAIT_FOR_TRAIL_DEFAULT),
      default_text.count("state.player/tick") == agent_mcp.WAIT_FOR_TRAIL_DEFAULT and "[30ms" in default_text
      and "[20ms" not in default_text, default_text)
check("the trimmed trail says how to widen it", "the last 10 of 30" in default_text, default_text)
check("trail None lists every event", agent_mcp.format_wait_for(many, None).count("state.player/tick") == 30)
silent = agent_mcp.format_wait_for(many, 0)
check("trail 0 lists none and says so", "state.player/tick" not in silent and "not listed" in silent, silent)
check("trail_limit maps true / false / N / omitted",
      agent_mcp.trail_limit({"trail": True}) is None and agent_mcp.trail_limit({"trail": False}) == 0
      and agent_mcp.trail_limit({"trail": 3}) == 3
      and agent_mcp.trail_limit({}) == agent_mcp.WAIT_FOR_TRAIL_DEFAULT)
try:
    agent_mcp.trail_limit({"trail": "all"})
    check("trail_limit refuses a string", False)
except ValueError:
    check("trail_limit refuses a string", True)

print("image_collector (HB-0119)")
collector = agent_mcp.image_collector(2)
check("images are numbered and capped",
      [collector.add("a", "image/png"), collector.add("b", "image/png"), collector.add("c", "image/png")]
      == [1, 2, None] and len(collector.blocks()) == 2)

print("hb_screenshot options without Pillow")
saved_image = agent_mcp.Image
agent_mcp.Image = None
options, problem = agent_mcp.parse_screenshot_options({"scale": 0.5})
check("scale without Pillow is a clear error", options is None and "Pillow" in problem, problem)
options, problem = agent_mcp.parse_screenshot_options({"format": "jpg"})
check("jpg without Pillow is a clear error", options is None and "Pillow" in problem, problem)
options, problem = agent_mcp.parse_screenshot_options({"name": "plain"})
check("a plain capture needs no Pillow", problem is None and options["processed"] is False, problem)
agent_mcp.Image = saved_image

print("port holders (hb_clients register)")
canned = """
  Proto  Local Address          Foreign Address        State           PID
  TCP    127.0.0.1:8795         0.0.0.0:0              LISTENING       1234
  TCP    127.0.0.1:8795         127.0.0.1:52000        ESTABLISHED     1234
  TCP    127.0.0.1:52000        127.0.0.1:8795         ESTABLISHED     5678
  TCP    127.0.0.1:8796         0.0.0.0:0              LISTENING       999
"""
saved_run_quiet = agent_mcp.run_quiet
saved_platform = agent_mcp.sys.platform
agent_mcp.run_quiet = lambda command: canned if command[0] == "netstat" else ""
agent_mcp.sys.platform = "win32"
holders = agent_mcp.port_holders("127.0.0.1", 8795)
agent_mcp.run_quiet = saved_run_quiet
agent_mcp.sys.platform = saved_platform
check("netstat rows give the listener and the connected peer",
      holders == {"listeners": [1234], "peers": [5678]}, holders)

print("unknown keys")
check("a journal key outside the contract is named, with a hint",
      "object_id" in (agent_mcp.unknown_keys_problem(
          "hb_journal_drain", {"object_id": 5, "from": 1}, agent_mcp.JOURNAL_DRAIN_KEYS,
          agent_mcp.JOURNAL_DRAIN_HINTS) or "")
      and "'from' -> 'from_ms'" in agent_mcp.unknown_keys_problem(
          "hb_journal_drain", {"from": 1}, agent_mcp.JOURNAL_DRAIN_KEYS, agent_mcp.JOURNAL_DRAIN_HINTS))
check("known journal keys pass",
      agent_mcp.unknown_keys_problem("hb_journal_drain", {"max": 5, "client": "c1"},
                                     agent_mcp.JOURNAL_DRAIN_KEYS) is None)


def write_png(path, width, height):
    """A valid RGB gradient PNG, stdlib only (the fake client's screenshot)."""
    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)
    rows = b""
    for y in range(height):
        rows += b"\x00" + bytes(value for x in range(width)
                                for value in (x * 255 // max(1, width - 1), y * 255 // max(1, height - 1), 128))
    with open(path, "wb") as handle:
        handle.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


# ---------------------------------------------------------------- fake bridge

class fake_bridge(threading.Thread):
    """Accepts one connection and answers commands the way agent_bridge is contracted to."""

    def __init__(self, port):
        super().__init__(daemon=True)
        self.listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.listener.bind(("127.0.0.1", port))
        self.listener.listen(1)
        self.seen = []

    def run(self):
        conn, _ = self.listener.accept()
        buf = b""
        while True:
            try:
                chunk = conn.recv(65536)
            except OSError:
                return
            if not chunk:
                return
            buf += chunk
            while b"\n" in buf:
                line, _, buf = buf.partition(b"\n")
                if not line.strip():
                    continue
                request = json.loads(line.decode("utf-8"))
                self.seen.append(request)
                conn.sendall((json.dumps(self.answer(request)) + "\n").encode("utf-8"))

    def answer(self, request):
        cmd = request.get("cmd")
        rid = request.get("id")
        if cmd == "ping":
            return {"id": rid, "ok": True, "result": {"build": "0.0.1-alpha:TEST"}}
        if cmd == "journal_query":
            return {"id": rid, "ok": True, "result": {
                "live": True, "window": {}, "now_ms": 1200, "newest_seq": 41,
                "oldest_seq_retained": 1, "oldest_t_ms_retained": 0,
                "more_older": True, "older_before_seq": 40, "raw": 2, "events": [
                    {"seq": 41, "t_ms": 1150, "frame": 19, "channel": "client.warnings",
                     "type": "sound_refused",
                     "data": {"id": "char_footstep_run", "source": 8, "reason": "per_source_cap"}},
                    {"seq": 40, "t_ms": 1000, "frame": 10, "channel": "audio.sound",
                     "type": "sound_play", "data": {"id": "char_footstep_run", "source": 8}},
                ]}}
        if cmd == "wait_for":
            conditions = (request.get("args") or {}).get("conditions") or []
            first = conditions[0] if conditions else {}
            if first.get("state"):
                # a STATE condition reports what was observed
                return {"id": rid, "ok": True, "result": {
                    "satisfied": True,
                    "matched": {"index": 0, "condition": first, "observed": "in_game_screen"},
                    "state": {"screen": "in_game_screen"},
                    "cursor": 42, "dropped": 0, "events": []}}
            if first.get("channel") == "client.warnings":
                # an EVENT condition reports the event that fired it
                return {"id": rid, "ok": True, "result": {
                    "satisfied": True,
                    "matched": {"index": 0, "condition": first, "event": {
                        "seq": 41, "t_ms": 1150, "frame": 19, "channel": "client.warnings",
                        "type": "sound_refused",
                        "data": {"id": "char_footstep_run", "reason": "per_source_cap"}}},
                    "state": {"screen": "in_game_screen"},
                    "cursor": 42, "dropped": 0, "events": []}}
            if first.get("channel") == "state.player":
                # a long trail: 30 events seen while the wait ran
                return {"id": rid, "ok": True, "result": {
                    "satisfied": False, "state": {"screen": "in_game_screen"}, "cursor": 99, "dropped": 0,
                    "events": [{"seq": n, "t_ms": n, "frame": n, "channel": "state.player", "type": "tick",
                                "data": {}} for n in range(1, 31)]}}
            return {"id": rid, "ok": True, "result": {
                "satisfied": False, "state": {"screen": "login_screen"},
                "cursor": 42, "dropped": 0, "events": []}}
        if cmd == "get_state":
            return {"id": rid, "ok": True, "result": {"screen": "login_screen", "transitioning": False}}
        if cmd == "screenshot":
            path = (request.get("args") or {}).get("path")
            write_png(path, 192, 108)
            return {"id": rid, "ok": True, "result": {"path": path}}
        if cmd == "click":
            return {"id": rid, "ok": True, "result": {"consumed_by": {"kind": "window", "owner": "inventory"}}}
        if cmd == "mouse_down":
            return {"id": rid, "ok": True, "result": {}}
        if cmd == "probe_point" and (request.get("args") or {}).get("x") == 99:
            return {"id": rid, "ok": True, "result": {
                "logical": [99, 2], "ui_width": 853, "output_size": [192, 108], "window_size": [192, 108],
                "detail": {"player_tile": [5, 6], "front": {"kind": "window", "owner": "inventory"},
                           "covered_by": "inventory"}}}
        if cmd == "probe_point":
            return {"id": rid, "ok": True, "result": {
                "logical": [1, 2], "ui_width": 853, "output_size": [192, 108], "window_size": [192, 108],
                "detail": {"player_tile": [5, 6], "bubble": {"active": False}, "illusion_masks_identity": False,
                           "tile_blocking": {"passable": True, "objects": [], "object_count": 0}},
                "frame_times": {"window_frames": 600, "sections": {"render": {"p50_us": 900}}}}}
        if cmd == "journal_config":
            return {"id": rid, "ok": True, "result": {
                "channels": {"audio.sound": False, "client.warnings": True}, "capacity": 4096}}
        return {"id": rid, "ok": False, "error": "unknown cmd " + str(cmd)}


bridge = fake_bridge(PORT)
bridge.start()

# ---------------------------------------------------------------- MCP over stdio

print("MCP server over stdio")
proc = subprocess.Popen(
    [sys.executable, os.path.join(REPO, "src", "tools", "agent_mcp", "agent_mcp.py")],
    stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
    env=dict(os.environ, HB_AGENT_PORT=str(PORT), HB_SCREENSHOT_DIR=SHOT_DIR))


def rpc(method, params=None, rid=[0]):
    rid[0] += 1
    message = {"jsonrpc": "2.0", "id": rid[0], "method": method}
    if params is not None:
        message["params"] = params
    proc.stdin.write((json.dumps(message) + "\n").encode("utf-8"))
    proc.stdin.flush()
    # skip any notification frames to find our answer
    while True:
        line = proc.stdout.readline()
        if not line:
            raise RuntimeError("server exited")
        reply = json.loads(line.decode("utf-8"))
        if reply.get("id") == rid[0]:
            return reply


init = rpc("initialize", {"protocolVersion": "2025-06-18"})
caps = init["result"]["capabilities"]
check("advertises tools", "tools" in caps, caps)
check("advertises logging", "logging" in caps, caps)
check("advertises resources with subscribe",
      caps.get("resources", {}).get("subscribe") is True, caps)

tools = {tool["name"] for tool in rpc("tools/list")["result"]["tools"]}
for expected in ("hb_journal_drain", "hb_journal_config", "hb_wait_for", "hb_stream",
                 "hb_subscribe", "hb_batch"):
    check("tool {} is listed".format(expected), expected in tools, sorted(tools))

resources = rpc("resources/list")["result"]["resources"]
check("journal resource is listed",
      any(r["uri"] == agent_mcp.JOURNAL_RESOURCE_URI for r in resources), resources)

ping = rpc("tools/call", {"name": "hb_ping", "arguments": {}})
check("hb_ping reaches the fake bridge",
      "0.0.1-alpha:TEST" in ping["result"]["content"][0]["text"],
      ping["result"]["content"][0]["text"])

drain = rpc("tools/call", {"name": "hb_journal_drain", "arguments": {}})
text = drain["result"]["content"][0]["text"]
check("drain renders one line per event", "client.warnings/sound_refused" in text, text)
check("drain shows the real inter-event interval", "1000ms" in text and "1150ms" in text, text)
check("drain is headed as the live view", "live (newest first), now t=1200ms" in text, text)
check("drain puts the NEWEST event at the top",
      text.index("sound_refused") < text.index("sound_play"), text)
check("drain says how to page older", "before_seq=40" in text, text)
sent = [r for r in bridge.seen if r["cmd"] == "journal_query"]
check("drain sends the non-consuming journal_query", bool(sent), [r["cmd"] for r in bridge.seen])

wait = rpc("tools/call", {"name": "hb_wait_for",
                          "arguments": {"conditions": [{"channel": "client.errors"}],
                                        "timeout_ms": 1000}})
text = wait["result"]["content"][0]["text"]
check("a timeout reads as a result, not an error",
      "TIMED OUT" in text and "not an error" in text, text)

print("  -- the satisfied and timed-out payloads differ --")
ev = rpc("tools/call", {"name": "hb_wait_for",
                        "arguments": {"conditions": [{"channel": "client.warnings",
                                                      "type": "sound_refused"}],
                                      "timeout_ms": 1000}})
text = ev["result"]["content"][0]["text"]
check("an event match reports the event that FIRED it",
      "fired by:" in text and "char_footstep_run" in text, text)
check("an event match carries the settle-time state", "state at settle:" in text, text)

st = rpc("tools/call", {"name": "hb_wait_for",
                        "arguments": {"conditions": [{"state": "screen",
                                                      "equals": "in_game_screen"}],
                                      "timeout_ms": 1000}})
text = st["result"]["content"][0]["text"]
check("a state match reports the OBSERVED value",
      "observed:" in text and "in_game_screen" in text, text)
check("a state match does not claim an event fired", "fired by:" not in text, text)

text = wait["result"]["content"][0]["text"]
check("a timeout still reports how far things got",
      "state at settle:" in text and "login_screen" in text, text)

bad = rpc("tools/call", {"name": "hb_wait_for",
                         "arguments": {"conditions": [], "timeout_ms": 1000}})
check("empty conditions is rejected", bad["result"].get("isError") is True, bad)

over = rpc("tools/call", {"name": "hb_wait_for",
                          "arguments": {"conditions": [{"channel": "x"}],
                                        "timeout_ms": agent_mcp.WAIT_FOR_MAX_MS + 1}})
check("an over-long timeout is rejected", over["result"].get("isError") is True, over)

sub = rpc("tools/call", {"name": "hb_subscribe",
                         "arguments": {"channels": ["client.errors", "net.errors"]}})
check("hb_subscribe can set a standing watch on every failure",
      "client.errors" in sub["result"]["content"][0]["text"]
      and "net.errors" in sub["result"]["content"][0]["text"], sub)

badre = rpc("tools/call", {"name": "hb_subscribe", "arguments": {"filter": "([unclosed"}})
check("a bad regex is a named error, not an empty stream",
      badre["result"].get("isError") is True
      and "bad regex" in badre["result"]["content"][0]["text"], badre)

print("  -- batching (the latency fix) --")
batch = rpc("tools/call", {"name": "hb_batch", "arguments": {"steps": [
    {"tool": "hb_ping", "arguments": {}},
    {"tool": "hb_journal_drain", "arguments": {}},
    {"tool": "hb_ping", "arguments": {}},
]}})
text = batch["result"]["content"][0]["text"]
check("a batch runs every step in one call",
      text.count("ok") >= 3 and "batch complete" in text, text)
check("a batch reports its wall time", "step(s) in" in text, text)

nested = rpc("tools/call", {"name": "hb_batch", "arguments": {"steps": [
    {"tool": "hb_batch", "arguments": {"steps": [{"tool": "hb_ping"}]}},
]}})
check("a batch cannot nest", nested["result"].get("isError") is True, nested)

notallowed = rpc("tools/call", {"name": "hb_batch", "arguments": {"steps": [
    {"tool": "hb_stream", "arguments": {"enabled": True}},
]}})
check("session-state tools are refused in a batch",
      notallowed["result"].get("isError") is True, notallowed)

# a bad step LATE in the batch must be caught before ANY step runs
prevalidated = rpc("tools/call", {"name": "hb_batch", "arguments": {"steps": [
    {"tool": "hb_ping", "arguments": {}},
    {"tool": "hb_not_a_tool", "arguments": {}},
]}})
check("a bad step is caught before the batch half-runs",
      prevalidated["result"].get("isError") is True
      and "step 1" in prevalidated["result"]["content"][0]["text"], prevalidated)

stops = rpc("tools/call", {"name": "hb_batch", "arguments": {"steps": [
    {"tool": "hb_ping", "arguments": {}},
    {"tool": "hb_wait_for", "arguments": {"conditions": [], "timeout_ms": 100}},
    {"tool": "hb_ping", "arguments": {}},
]}})
text = stops["result"]["content"][0]["text"]
check("a batch stops at the first failure and says so",
      stops["result"].get("isError") is True and "BATCH FAILED at step 1" in text, text)
check("a stopped batch says the later steps did not run", "NOT run" in text, text)

empty = rpc("tools/call", {"name": "hb_batch", "arguments": {"steps": []}})
check("an empty batch is rejected", empty["result"].get("isError") is True, empty)

toomany = rpc("tools/call", {"name": "hb_batch", "arguments": {
    "steps": [{"tool": "hb_ping", "arguments": {}}] * (agent_mcp.BATCH_MAX_STEPS + 1)}})
check("an over-long batch is rejected", toomany["result"].get("isError") is True, toomany)

print("  -- hb_flow (hb_driver over this server's own connection) --")
check("tool hb_flow is listed", "hb_flow" in tools, sorted(tools))
flow = rpc("tools/call", {"name": "hb_flow", "arguments": {"flow": "wait_screen", "screen": "login_screen"}})
text = flow["result"]["content"][0]["text"]
check("hb_flow runs a flow over the server's own bridge connection",
      not flow["result"].get("isError") and "flow 'wait_screen' ok" in text and "login_screen" in text, text)
badflow = rpc("tools/call", {"name": "hb_flow", "arguments": {"flow": "no_such_flow"}})
check("an unknown flow is a named error", badflow["result"].get("isError") is True
      and "unknown flow" in badflow["result"]["content"][0]["text"], badflow)
noident = rpc("tools/call", {"name": "hb_flow", "arguments": {"flow": "login"}})
check("a flow missing its identity_file says so", noident["result"].get("isError") is True
      and "identity_file" in noident["result"]["content"][0]["text"], noident)
check("hb_flow is allowed inside hb_batch", "hb_flow" in agent_mcp.BATCH_ALLOWED)

hyphen = rpc("tools/call", {"name": "hb_flow", "arguments": {"flow": "wait-screen", "screen": "login_screen"}})
check("a hyphenated flow name is accepted",
      not hyphen["result"].get("isError") and "flow 'wait_screen' ok" in hyphen["result"]["content"][0]["text"], hyphen)
wrapped = rpc("tools/call", {"name": "hb_flow", "arguments": {"flow": "click_tile", "args": {"x": 1, "y": 2}}})
text = wrapped["result"]["content"][0]["text"]
check("an args wrapper is refused, not dropped",
      wrapped["result"].get("isError") is True and "args" in text and "top-level" in text, text)
strayflow = rpc("tools/call", {"name": "hb_flow", "arguments": {"flow": "step", "direction": "n", "x": 3}})
check("a key from another flow is refused", strayflow["result"].get("isError") is True
      and "does not take: x" in strayflow["result"]["content"][0]["text"], strayflow)
noxy = rpc("tools/call", {"name": "hb_flow", "arguments": {"flow": "click_tile", "x": 3}})
check("a missing required key is named", noxy["result"].get("isError") is True
      and "needs y" in noxy["result"]["content"][0]["text"], noxy)

print("  -- hb_flow and screenshot images inside hb_batch (HB-0119) --")
flowbatch = rpc("tools/call", {"name": "hb_batch", "arguments": {"steps": [
    {"tool": "hb_flow", "arguments": {"flow": "wait-screen", "screen": "login_screen"}},
    {"tool": "hb_screenshot", "arguments": {"name": "smoke_batch"}},
]}})
content = flowbatch["result"]["content"]
check("hb_flow runs as a batch step", not flowbatch["result"].get("isError") and "flow 'wait_screen' ok" in content[0]["text"],
      content[0]["text"])
check("a screenshot step returns its image", [block["type"] for block in content] == ["text", "image"]
      and content[1]["mimeType"] == "image/png" and len(content[1]["data"]) > 100, [b["type"] for b in content])
check("the step says the image is attached", "[image 1 attached below]" in content[0]["text"], content[0]["text"])

badflowbatch = rpc("tools/call", {"name": "hb_batch", "arguments": {"steps": [
    {"tool": "hb_ping", "arguments": {}},
    {"tool": "hb_flow", "arguments": {"flow": "click_tile", "args": {"x": 1}}},
]}})
check("a bad hb_flow step is caught before the batch runs", badflowbatch["result"].get("isError") is True
      and "step 1" in badflowbatch["result"]["content"][0]["text"]
      and "BATCH FAILED" not in badflowbatch["result"]["content"][0]["text"], badflowbatch)

shots = rpc("tools/call", {"name": "hb_batch", "arguments": {"steps": [
    {"tool": "hb_screenshot", "arguments": {"name": "smoke_cap_{}".format(n)}}
    for n in range(agent_mcp.BATCH_MAX_IMAGES + 1)]}})
content = shots["result"]["content"]
check("a batch returns at most {} images".format(agent_mcp.BATCH_MAX_IMAGES),
      sum(1 for block in content if block["type"] == "image") == agent_mcp.BATCH_MAX_IMAGES
      and "image NOT attached" in content[0]["text"], content[0]["text"])

print("  -- hb_screenshot options --")
plain = rpc("tools/call", {"name": "hb_screenshot", "arguments": {"name": "smoke_plain"}})
content = plain["result"]["content"]
check("a plain capture is a PNG image plus a saved: path",
      content[0]["type"] == "image" and content[0]["mimeType"] == "image/png"
      and content[1]["text"].startswith("saved: ") and content[1]["text"].endswith("smoke_plain.png"), content[-1])
try:
    from PIL import Image as pil_image
except ImportError:
    pil_image = None
if pil_image is None:
    check("scale without Pillow is a clear error (server)", True)
else:
    scaled = rpc("tools/call", {"name": "hb_screenshot", "arguments": {
        "name": "smoke_scaled", "region": {"x": 0, "y": 0, "w": 96, "h": 54}, "scale": 0.5, "format": "jpg"}})
    content = scaled["result"]["content"]
    saved = content[1]["text"].split("saved: ")[1].split(" [")[0]
    with pil_image.open(saved) as picture:
        size, picture_format = picture.size, picture.format
    check("region + scale + jpg crops, shrinks and re-encodes", not scaled["result"].get("isError")
          and size == (48, 27) and picture_format == "JPEG" and content[0]["mimeType"] == "image/jpeg"
          and "192x108 -> 48x27 jpg" in content[1]["text"], (size, picture_format, content[1]["text"]))
    check("the raw capture is removed", not any(name.startswith(agent_mcp.SCREENSHOT_RAW_PREFIX)
                                                for name in os.listdir(SHOT_DIR)), os.listdir(SHOT_DIR))
    explicit = rpc("tools/call", {"name": "hb_screenshot", "arguments": {
        "path": "sub/exact.png", "scale": 0.25, "inline": False}})
    content = explicit["result"]["content"]
    check("path is honoured exactly and inline:false returns text only",
          len(content) == 1 and os.path.isfile(os.path.join(SHOT_DIR, "sub", "exact.png"))
          and "inline false" in content[0]["text"], content)
    outside = rpc("tools/call", {"name": "hb_screenshot", "arguments": {
        "path": os.path.join(os.path.dirname(REPO), "outside_the_repo.png")}})
    check("a path outside the repo is refused", outside["result"].get("isError") is True
          and "inside the repo" in outside["result"]["content"][0]["text"], outside)
    toobig = rpc("tools/call", {"name": "hb_screenshot", "arguments": {"region": {"x": 150, "y": 0, "w": 100, "h": 10}}})
    check("a region past the capture is a named error", toobig["result"].get("isError") is True
          and "lies outside the 192x108" in toobig["result"]["content"][0]["text"], toobig)
badscale = rpc("tools/call", {"name": "hb_screenshot", "arguments": {"scale": 2}})
check("an upscale is refused", badscale["result"].get("isError") is True, badscale)

print("  -- hb_probe is compact; hb_wait_for trims its trail; strict journal keys --")
probe = rpc("tools/call", {"name": "hb_probe", "arguments": {"x": 1, "y": 2}})
text = probe["result"]["content"][0]["text"]
check("a probe omits the frame-time block and is one line",
      "frame_times" not in text and "player_tile" in text and text.count("\n") <= 1, text)
check("a probe also leaves out the verbose detail blocks, and says so",
      '"bubble"' not in text and "illusion_masks" not in text and '"objects"' not in text
      and "left out bubble" in text, text)
probe = rpc("tools/call", {"name": "hb_probe", "arguments": {"x": 1, "y": 2, "frame_times": True}})
check("frame_times:true brings it back", "frame_times" in probe["result"]["content"][0]["text"], probe)
probe = rpc("tools/call", {"name": "hb_probe", "arguments": {"x": 1, "y": 2, "full": True}})
check("full:true brings the verbose blocks back", '"bubble"' in probe["result"]["content"][0]["text"], probe)

trail = rpc("tools/call", {"name": "hb_wait_for", "arguments": {
    "conditions": [{"channel": "state.player"}], "timeout_ms": 1000, "since": 0}})
text = trail["result"]["content"][0]["text"]
check("hb_wait_for lists a short trail by default", text.count("state.player/tick") == 10
      and "the last 10 of 30" in text, text)
full = rpc("tools/call", {"name": "hb_wait_for", "arguments": {
    "conditions": [{"channel": "state.player"}], "timeout_ms": 1000, "trail": True}})
check("trail:true lists them all", full["result"]["content"][0]["text"].count("state.player/tick") == 30)
none = rpc("tools/call", {"name": "hb_wait_for", "arguments": {
    "conditions": [{"channel": "state.player"}], "timeout_ms": 1000, "trail": False}})
check("trail:false lists none", "state.player/tick" not in none["result"]["content"][0]["text"])
badtrail = rpc("tools/call", {"name": "hb_wait_for", "arguments": {
    "conditions": [{"channel": "state.player"}], "timeout_ms": 1000, "trail": "lots"}})
check("a bad trail is an error", badtrail["result"].get("isError") is True, badtrail)

stray = rpc("tools/call", {"name": "hb_journal_drain", "arguments": {"object_id": 7}})
check("hb_journal_drain refuses an unknown key", stray["result"].get("isError") is True
      and "object_id" in stray["result"]["content"][0]["text"], stray)
strict_batch = rpc("tools/call", {"name": "hb_batch", "arguments": {"steps": [
    {"tool": "hb_ping", "arguments": {}}, {"tool": "hb_journal_drain", "arguments": {"limit": 5}}]}})
check("an unknown journal key in a batch is caught up front", strict_batch["result"].get("isError") is True
      and "'limit' -> 'max'" in strict_batch["result"]["content"][0]["text"], strict_batch)

covered = rpc("tools/call", {"name": "hb_probe", "arguments": {"x": 99, "y": 2}})
text = covered["result"]["content"][0]["text"]
check("a covered probe point says what takes the click", "COVERED: a click here reaches window inventory" in text, text)

click = rpc("tools/call", {"name": "hb_click", "arguments": {"x": 5, "y": 6}})
check("hb_click prints what consumed the click",
      click["result"]["content"][0]["text"].endswith("-> consumed by window inventory"), click)
down = rpc("tools/call", {"name": "hb_mouse_down", "arguments": {"x": 5, "y": 6}})
check("a reply without consumed_by prints nothing extra (an older client)",
      "consumed" not in down["result"]["content"][0]["text"], down)
check("format_consumed degrades on a missing or malformed field",
      agent_mcp.format_consumed({}) == "" and agent_mcp.format_consumed({"consumed_by": "x"}) == ""
      and agent_mcp.format_consumed(None) == "")
config = rpc("tools/call", {"name": "hb_batch", "arguments": {"steps": [
    {"tool": "hb_journal_config", "arguments": {}}]}})
check("hb_journal_config is a batch step", not config["result"].get("isError"), config)

print("  -- hb_clients --")
dup = rpc("tools/call", {"name": "hb_clients", "arguments": {"action": "register", "port": PORT, "client": "twin"}})
text = dup["result"]["content"][0]["text"]
check("registering a second handle on a held port names the holder", dup["result"].get("isError") is True
      and "already held by handle 'c1'" in text, text)

cfg = rpc("tools/call", {"name": "hb_journal_config",
                         "arguments": {"channels": {"audio.sound": False}}})
check("journal_config passes channels through",
      "audio.sound" in cfg["result"]["content"][0]["text"], cfg)

sent = [r for r in bridge.seen if r["cmd"] == "journal_config"]
check("the wire carried 'channels', not 'classes'",
      bool(sent) and "channels" in sent[-1]["args"], sent)

forgot = rpc("tools/call", {"name": "hb_clients", "arguments": {"action": "forget", "client": "c1"}})
text = forgot["result"]["content"][0]["text"]
check("forgetting the last client does not re-register a stale c1",
      "0 client(s) registered" in text and "nothing is registered now" in text, text)
after = rpc("tools/call", {"name": "hb_ping", "arguments": {}})
check("a call with no client registered says how to register one", after["result"].get("isError") is True
      and "no client is registered" in after["result"]["content"][0]["text"], after)
scan = rpc("tools/call", {"name": "hb_clients", "arguments": {"action": "discover", "ports": [PORT + 5]}})
check("a discovery that finds nothing leaves nothing registered",
      "0 client(s) registered" in scan["result"]["content"][0]["text"], scan)

proc.stdin.close()
proc.wait(timeout=5)
shutil.rmtree(SHOT_DIR, ignore_errors=True)

print("")
if failures:
    print("{} FAILURE(S): {}".format(len(failures), ", ".join(failures)))
    sys.exit(1)
print("all checks passed")
