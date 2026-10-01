"""In-world movement and the map-entry timing measurement.

Movement is click-only (the arrow keys do nothing in-world) and the camera is player-locked, so a
tile is aimed by PROBING: estimate the pixel from a calibrated pitch, ask hb_probe which tile a
real click there would walk to (`walk_goal_tile`), correct, and only click once the probe agrees.
A point on the HUD, on the player's own sprite (a click there picks up) or on a creature/NPC (a
click there attacks or talks) is never clicked.

Only tiles inside the view can be clicked; a long trip needs HB-0103 (walk to a map tile).
"""

import time

from . import bridge
from . import common
from . import flows
from . import server_logs

directions = {"n": (0, -1), "ne": (1, -1), "e": (1, 0), "se": (1, 1),
              "s": (0, 1), "sw": (-1, 1), "w": (-1, 0), "nw": (-1, -1)}
# World tiles are 32 source pixels (shared/game/tile_geometry.h tile_pixels).
tile_pixels = 32
# Calibration probes this far from the view centre (logical px): wide enough that a one-tile
# floor error is a small share of the measured span, inside the view on both axes.
calibration_span_x = 192
calibration_span_y = 160
# Coarse steps across a span when looking for the tile boundaries that are then bisected.
calibration_steps = 8
aim_iterations = 6
# Inside a tile, alternative aim points as a fraction of the pitch (away from sprites and edges).
aim_offsets = ((0.0, 0.0), (0.0, 0.3), (0.3, 0.0), (-0.3, 0.0), (0.0, -0.3), (0.3, 0.3), (-0.3, 0.3))
move_timeout_ms = 10000
arrive_timeout_s = 10.0
arrive_poll_s = 0.05
entry_timeout_ms = 45000
entry_move_timeout_ms = 15000
# After the move answer, let the frame that drained it finish journaling before reading back.
entry_settle_s = 0.25


def _detail(probe):
	return probe.get("detail") or {}


def probe_detail(sess, x, y, space=None):
	return _detail(sess.probe(x, y, space))


def player_tile(sess):
	"""(x, y) of the local player - the probe reports it for any in-world point."""
	detail = probe_detail(sess, 0, 0)
	if "player_tile" not in detail:
		raise common.flow_error("no player_tile: the client is not in the world (screen '{}')".format(sess.screen()))
	return tuple(detail["player_tile"])


class calibration:
	"""Where the view centre is and how many logical pixels one tile spans on each axis."""

	def __init__(self, ui_width, centre, centre_tile, pitch_x, pitch_y):
		self.ui_width = ui_width
		self.centre = centre
		self.centre_tile = centre_tile
		self.pitch_x = pitch_x
		self.pitch_y = pitch_y

	def estimate(self, tile):
		return (int(round(self.centre[0] + (tile[0] - self.centre_tile[0]) * self.pitch_x)),
		        int(round(self.centre[1] + (tile[1] - self.centre_tile[1]) * self.pitch_y)))

	def as_dict(self):
		return {"ui_width": self.ui_width, "centre": self.centre, "centre_tile": self.centre_tile,
		        "pitch_x": round(self.pitch_x, 2), "pitch_y": round(self.pitch_y, 2)}


def _axis_tile(sess, centre, axis, pixel):
	"""The world tile coordinate on `axis` under `pixel` on that axis (the other axis at the centre)."""
	x, y = (pixel, centre[1]) if axis == 0 else (centre[0], pixel)
	detail = probe_detail(sess, x, y)
	if "world_tile" not in detail:
		raise common.flow_error("calibration probe at ({},{}) hit the HUD or the client is not in the world: {}".format(
			x, y, detail))
	return detail["world_tile"][axis]


def _boundary(sess, centre, axis, inside, outside, inside_tile):
	"""Bisect to the first pixel (walking from `inside` toward `outside`) whose tile is not inside_tile."""
	while abs(outside - inside) > 1:
		middle = (inside + outside) // 2
		if _axis_tile(sess, centre, axis, middle) == inside_tile:
			inside = middle
		else:
			outside = middle
	return outside, _axis_tile(sess, centre, axis, outside)


def _axis_pitch(sess, centre, span, axis):
	"""Pixels per tile on one axis: the distance between the first and last tile boundaries inside
	the span, over the tiles between them - exact to a pixel, where span / tile-count carries up to a
	whole tile of floor error."""
	step = span // calibration_steps
	pixels = [centre[axis] + step * index for index in range(calibration_steps + 1)]
	tiles = [_axis_tile(sess, centre, axis, pixel) for pixel in pixels]
	boundaries = []
	for index in range(1, len(pixels)):
		if tiles[index] != tiles[index - 1]:
			boundaries.append(_boundary(sess, centre, axis, pixels[index - 1], pixels[index], tiles[index - 1]))
	if len(boundaries) < 2:
		raise common.flow_error("calibration found fewer than two tile boundaries on axis {}".format(axis))
	(first, first_tile), (last, last_tile) = boundaries[0], boundaries[-1]
	return abs((last - first) / float(last_tile - first_tile))


def calibrate(sess, refresh=False):
	"""Measure the view (centre tile and pitch per axis). Cached on the session per ui_width; pass
	refresh=True after a camera zoom. Costs ~40 probes (~1 frame each) the first time."""
	ui_width = int(sess.probe(0, 0).get("ui_width") or 0)
	if ui_width <= 0:
		raise common.flow_error("probe reported no ui_width")
	cached = getattr(sess, "view_calibration", None)
	centre = (ui_width // 2, common.ui_height // 2)
	if cached is not None and cached.ui_width == ui_width and not refresh:
		cached.centre_tile = tuple(probe_detail(sess, *centre)["world_tile"])
		return cached
	middle = probe_detail(sess, *centre)
	if "world_tile" not in middle:
		raise common.flow_error("the view centre probe has no world_tile: {}".format(middle))
	# y is measured upward from the centre: downward runs into the HUD
	pitch_x = _axis_pitch(sess, centre, calibration_span_x, 0)
	pitch_y = _axis_pitch(sess, centre, -calibration_span_y, 1)
	sess.view_calibration = calibration(ui_width, centre, tuple(middle["world_tile"]), pitch_x, pitch_y)
	return sess.view_calibration


def _clickable(detail, tile, allow_entities):
	if detail.get("on_hud") or "walk_goal_tile" not in detail:
		return False
	if tuple(detail["walk_goal_tile"]) != tuple(tile):
		return False
	if detail.get("on_self_sprite") or detail.get("self_hides_pick"):
		return False
	if not allow_entities and (detail.get("attackable") or detail.get("interactable")):
		return False
	return True


def aim_tile(sess, tile, view=None, allow_entities=False):
	"""A logical point whose click walks to `tile`, proven by probe. Returns (x, y, probe detail)."""
	view = view or calibrate(sess)
	x, y = view.estimate(tile)
	detail = {}
	for _ in range(aim_iterations):
		detail = probe_detail(sess, x, y)
		got = detail.get("walk_goal_tile")
		if got is None:
			break  # on the HUD: fall through to the in-tile alternatives
		if tuple(got) == tuple(tile):
			break
		x += int(round((tile[0] - got[0]) * view.pitch_x))
		y += int(round((tile[1] - got[1]) * view.pitch_y))
	for fraction_x, fraction_y in aim_offsets:
		candidate = (int(round(x + fraction_x * view.pitch_x)), int(round(y + fraction_y * view.pitch_y)))
		detail = probe_detail(sess, *candidate)
		if _clickable(detail, tile, allow_entities):
			return candidate[0], candidate[1], detail
	raise common.flow_error("no clickable point for tile {} (last probe {}); it may be off-screen, blocked, "
	                        "under the HUD or under a sprite".format(tile, detail))


def click_tile(sess, tile, arrive=True, timeout_ms=move_timeout_ms, view=None, allow_entities=False):
	"""Click-to-move to a visible tile and wait for the server's FIRST answer (move_confirm or
	move_reject). With arrive=True, also wait until the player's tile equals the target."""
	start = player_tile(sess)
	x, y, detail = aim_tile(sess, tile, view, allow_entities)
	conditions = [bridge.packet_condition("move_confirm"), bridge.packet_condition("move_reject")]
	answer, _ = sess.wait_for_then(conditions, timeout_ms, "click", {"x": x, "y": y})
	outcome = "no_answer"
	if answer.satisfied:
		outcome = "move_confirm" if answer.index == 0 else "move_reject"
	result = {"from": start, "target": tuple(tile), "pixel": (x, y), "outcome": outcome,
	          "answer_event": answer.event, "arrived": None}
	if arrive and outcome == "move_confirm":
		reached = common.poll_until(lambda: player_tile(sess) == tuple(tile), arrive_timeout_s, arrive_poll_s)
		result["arrived"] = bool(reached)
		result["player_tile"] = player_tile(sess)
	return result


def step(sess, direction, arrive=True, timeout_ms=move_timeout_ms):
	"""One tile in a compass direction (n, ne, e, se, s, sw, w, nw)."""
	if direction not in directions:
		raise common.flow_error("direction must be one of {}".format(sorted(directions)))
	here = player_tile(sess)
	delta = directions[direction]
	return click_tile(sess, (here[0] + delta[0], here[1] + delta[1]), arrive, timeout_ms)


# --- map-entry timing ----------------------------------------------------------------------------

def _first(events, predicate, after_ms=None):
	for event in events:
		if (after_ms is None or event.get("t_ms", 0) >= after_ms) and predicate(event):
			return event
	return None


def _is(channel, event_type=None, **data):
	def predicate(event):
		if event.get("channel") != channel or (event_type and event.get("type") != event_type):
			return False
		payload = event.get("data") or {}
		return all(payload.get(key) == value for key, value in data.items())
	return predicate


def _t(event):
	return event.get("t_ms") if event else None


def _span(start, end):
	return (end - start) if start is not None and end is not None else None


def entry_click_point(sess):
	"""The tile EAST of the player in OUTPUT pixels, from the output size (known on any screen).
	The player is drawn at the view centre; one tile is tile_pixels scaled by output height / 480.
	Equivalent to the timing run's logical (458,240) at 1920x1080, but correct at any size."""
	width, height = sess.probe(0, 0).get("output_size") or (0, 0)
	if not width or not height:
		raise common.flow_error("probe reported no output_size")
	return {"x": width // 2 + int(round(tile_pixels * height / common.ui_height)), "y": height // 2, "space": "window"}


def entry_milestones(events):
	"""The timing run's journal points from events OLDEST first (all_maps_timing.md, table A..J)."""
	start = _first(events, _is("ui.button", "button_activated"))
	opened = _first(events, _is("ui.window", "window_opened", window="entering"))
	response = _first(events, _is("net.packet", "packet_in", message="world_enter_response"))
	map_changed = _first(events, _is("state.map", "map_changed"))
	screen = _first(events, _is("ui.screen", "screen_changed", to=flows.in_game))
	closed = _first(events, _is("ui.window", "window_closed", window="entering"))
	spawn_frame = closed.get("frame") if closed else None
	frame_events = [event for event in events if spawn_frame is not None and event.get("frame") == spawn_frame]
	frame_end = max((event.get("t_ms_last", event.get("t_ms", 0)) for event in frame_events), default=None)
	after_frame = next((event for event in events if spawn_frame is not None and (event.get("frame") or 0) > spawn_frame), None)
	move_out = _first(events, _is("net.packet", "packet_out", message="move_request"), _t(closed))
	answer = _first(events, lambda event: event.get("channel") == "net.packet" and event.get("type") == "packet_in"
	                and (event.get("data") or {}).get("message") in ("move_confirm", "move_reject"), _t(move_out))
	moved = _first(events, _is("state.player", "player_moved"), _t(move_out) if move_out else None)
	revive = _first(events, _is("ui.window", "window_opened", window="revive"))
	attacks = [event for event in events if _is("net.packet", "packet_in", message="attack_event")(event)]
	points = {"A_start_click": _t(start), "D_entering_opened": _t(opened), "G_world_enter_response": _t(response),
	          "map_changed": _t(map_changed), "screen_changed": _t(screen), "entering_closed": _t(closed),
	          "spawn_frame_last_event": frame_end, "next_frame_first_event": _t(after_frame),
	          "H_move_request": _t(move_out), "J_move_answer": _t(answer), "revive_opened": _t(revive)}
	outcome = "timeout"
	if answer:
		outcome = answer["data"]["message"]
	if revive and (answer is None or revive["t_ms"] <= answer["t_ms"]):
		outcome = "killed"
	return {
		"points_ms": points,
		"spans_ms": {"start_to_entering": _span(points["A_start_click"], points["D_entering_opened"]),
		             "entering_to_response": _span(points["D_entering_opened"], points["G_world_enter_response"]),
		             "response_to_closed": _span(points["G_world_enter_response"], points["entering_closed"]),
		             "closed_to_frame_end": _span(points["entering_closed"], frame_end),
		             "frame_end_to_move_request": _span(frame_end, points["H_move_request"]),
		             "move_round_trip": _span(points["H_move_request"], points["J_move_answer"])},
		"total_ms": _span(points["A_start_click"], points["J_move_answer"]) if outcome != "killed" else None,
		"outcome": outcome,
		"spawn_frame": spawn_frame,
		"map_changed_to": (map_changed.get("data") or {}).get("to") if map_changed else None,
		"spawn_tile": ((map_changed.get("data") or {}).get("x"), (map_changed.get("data") or {}).get("y")) if map_changed else None,
		"moved": ({"from": (moved["data"].get("from_x"), moved["data"].get("from_y")),
		           "to": (moved["data"].get("to_x"), moved["data"].get("to_y"))} if moved else None),
		"attack_events": len(attacks),
	}


# Log lines worth keeping per entry, by log.
entry_log_needles = {
	"login": ("client connected (", "enter-game granted", "enter-game"),
	"world": ("preload reserved", "client connected (", "player entered:", "move ok:"),
	"client": ("entered world", "map load timing", "tile atlas", "minimap:", "[WARN", "[ERROR"),
}


def _aligned(milestones, logs):
	"""journal ms <- log wall ms, anchored on the client log's `entered world` vs journal map_changed
	(the same function stamps both, in_game_screen.cpp apply_spawn). None when either is missing."""
	anchor = next((record for record in logs.get("client", []) if "entered world" in record["text"]), None)
	map_ms = milestones["points_ms"].get("map_changed")
	if anchor is None or map_ms is None:
		return None
	offset = anchor["wall_ms"] - map_ms
	return {name: [{"journal_ms": record["wall_ms"] - offset, "line": record["line"]} for record in records]
	        for name, records in logs.items()}


def time_entry(sess, name=None, click=None, capture_logs=True, timeout_ms=entry_timeout_ms,
               move_timeout_ms=entry_move_timeout_ms):
	"""Time one map entry: Start click -> the first confirmed move. Run from character select.

	Method (after all_maps_timing.md "How one entry is timed"): note the journal clock, register a
	wait on `screen_changed {to: in_game_screen}` (or the revive window) and click Start in one socket
	write; when it fires, poll get_state until `object_id` shows the spawn applied (it may land before
	or after the swap - HB-0156); then register a wait on move_confirm / move_reject (or revive) and
	click the tile east of the player in the same write; then read the journal and the logs. The
	spawn frame and `entering` window are still REPORTED as milestones, not used as triggers.
	`click` overrides the point ({x, y, space}).
	Returns milestones (journal ms = client uptime), spans, total_ms, outcome (move_confirm,
	move_reject, killed, no_entry, timeout) and, with capture_logs, the log lines aligned to the
	journal clock.
	"""
	if name:
		flows.select_character(sess, name)
	point = click or entry_click_point(sess)
	watches = {}
	if capture_logs:
		watches = {"login": server_logs.log_watch(common.login_log_path),
		           "world": server_logs.log_watch(common.world_log_path),
		           "client": server_logs.log_watch(common.client_log_path)}
	seq0, now0 = sess.journal_clock()
	entered, _ = sess.wait_for_then(flows.entry_conditions(), timeout_ms, "widget_click", {"id": "char_select.start"})
	if entered.satisfied and entered.index == 0:
		# the click must follow the spawn, whichever side of the screen swap it landed on (HB-0156)
		flows.wait_spawned(sess, timeout_ms / 1000.0)
		move_conditions = [bridge.packet_condition("move_confirm"), bridge.packet_condition("move_reject"),
		                   bridge.window_condition("revive", "window_opened")]
		sess.wait_for_then(move_conditions, move_timeout_ms, "click", dict(point))
	time.sleep(entry_settle_s)
	events = sess.drain_journal(after_seq=seq0)
	result = entry_milestones(events)
	if not entered.satisfied:
		result["outcome"] = "no_entry"
	result.update({"journal_seq0": seq0, "journal_now0_ms": now0, "click": point, "events_read": len(events),
	               "character": name or sess.state().get("character")})
	if capture_logs:
		logs = {}
		for key, watch in watches.items():
			logs[key] = [record for record in watch.records()
			             if any(needle in record["line"] for needle in entry_log_needles[key])]
		result["logs"] = {key: [record["line"] for record in records] for key, records in logs.items()}
		result["logs_aligned"] = _aligned(result, logs)
	return result
