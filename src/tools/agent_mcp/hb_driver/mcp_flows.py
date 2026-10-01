"""The hb_flow MCP tool: run one hb_driver flow on a client the MCP server already holds.

The MCP server owns the client's only bridge connection, so the flow borrows its transport rather
than opening a second socket (which the client would leave unanswered in its accept backlog).

Not exposed here, on purpose: launching or stopping a client (the MCP server does not own a PID),
the position write (it needs a snapshot and a logout proof - use the library or the CLI) and
identity creation (the password file is the caller's; pass its path).
"""

from . import bridge
from . import common
from . import flows
from . import identity
from . import world

flow_names = ("main_menu", "mute", "unmute", "create_account", "login", "create_character", "select", "enter",
              "switch", "logout", "delete_character", "player_tile", "step", "click_tile", "time_entry",
              "wait_screen")


def _ident(arguments):
	path = arguments.get("identity_file")
	if not path:
		raise common.flow_error("this flow needs identity_file (an absolute path under working/)")
	return identity.load_identity(str(path))


def _name(arguments, required=True):
	name = arguments.get("name")
	if required and not name:
		raise common.flow_error("this flow needs name")
	return str(name) if name else None


def run(arguments, transport):
	"""Dispatch one flow; returns a JSON-able dict. Raises common.flow_error on failure."""
	flow = str(arguments.get("flow") or "")
	if flow not in flow_names:
		raise common.flow_error("unknown flow '{}'. Flows: {}".format(flow, ", ".join(flow_names)))
	sess = bridge.session(transport=transport)
	timeout_s = float(arguments.get("timeout_s") or flows.default_timeout_s)
	if flow == "main_menu":
		return flows.go_to_main_menu(sess, timeout_s)
	if flow in ("mute", "unmute"):
		return flows.set_master_mute(sess, flow == "mute", client_json=arguments.get("client_json"),
		                             leave_session=bool(arguments.get("leave_session")), timeout_s=timeout_s)
	if flow == "create_account":
		return flows.create_account(sess, _ident(arguments), timeout_s=timeout_s)
	if flow == "login":
		return flows.log_in(sess, _ident(arguments), timeout_s=timeout_s)
	if flow == "create_character":
		return flows.create_character(sess, _ident(arguments), _name(arguments, False), arguments.get("preset"),
		                              arguments.get("appearance"), timeout_s=timeout_s)
	if flow == "select":
		return flows.select_character(sess, _name(arguments), timeout_s)
	if flow == "enter":
		return flows.enter_world(sess, _name(arguments, False))
	if flow == "switch":
		return flows.switch_character(sess, timeout_s)
	if flow == "logout":
		return flows.log_out(sess, timeout_s)
	if flow == "delete_character":
		return flows.delete_character(sess, _ident(arguments), _name(arguments), timeout_s=timeout_s)
	if flow == "player_tile":
		return {"player_tile": world.player_tile(sess), "view": world.calibrate(sess).as_dict()}
	if flow == "step":
		return world.step(sess, str(arguments.get("direction") or ""))
	if flow == "click_tile":
		return world.click_tile(sess, (int(arguments["x"]), int(arguments["y"])))
	if flow == "time_entry":
		return world.time_entry(sess, _name(arguments, False), capture_logs=arguments.get("capture_logs", True))
	return sess.wait_screen(str(arguments.get("screen") or ""), timeout_s)
