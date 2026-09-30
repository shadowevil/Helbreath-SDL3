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
import socket
import subprocess
import sys
import threading
import time

REPO = os.environ.get("HB_REPO") or os.getcwd()  # run from the repo root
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
            return {"id": rid, "ok": True, "result": {
                "satisfied": False, "state": {"screen": "login_screen"},
                "cursor": 42, "dropped": 0, "events": []}}
        if cmd == "get_state":
            return {"id": rid, "ok": True, "result": {"screen": "login_screen", "transitioning": False}}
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
    env=dict(os.environ, HB_AGENT_PORT=str(PORT)))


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
check("hb_flow is not allowed inside hb_batch", "hb_flow" not in agent_mcp.BATCH_ALLOWED)

cfg = rpc("tools/call", {"name": "hb_journal_config",
                         "arguments": {"channels": {"audio.sound": False}}})
check("journal_config passes channels through",
      "audio.sound" in cfg["result"]["content"][0]["text"], cfg)

sent = [r for r in bridge.seen if r["cmd"] == "journal_config"]
check("the wire carried 'channels', not 'classes'",
      bool(sent) and "channels" in sent[-1]["args"], sent)

proc.stdin.close()
proc.wait(timeout=5)

print("")
if failures:
    print("{} FAILURE(S): {}".format(len(failures), ", ".join(failures)))
    sys.exit(1)
print("all checks passed")
