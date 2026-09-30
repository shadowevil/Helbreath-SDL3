"""Repo paths, the flow error type and small helpers shared by every hb_driver module.

Stdlib only. Nothing here touches the client or the servers.
"""

import json
import os
import time

package_dir = os.path.dirname(os.path.abspath(__file__))
agent_mcp_dir = os.path.dirname(package_dir)
# hb_driver -> agent_mcp -> tools -> src -> <repo root>
repo_root = os.path.dirname(os.path.dirname(os.path.dirname(agent_mcp_dir)))

client_dir = os.path.join(repo_root, "bin", "client")
server_dir = os.path.join(repo_root, "bin", "server")
deployed_client_exe = os.path.join(client_dir, "client.exe")
debug_client_exe = os.path.join(repo_root, "build", "bin", "x64", "debug", "client.exe")
world_log_path = os.path.join(server_dir, "worldserver.log")
login_log_path = os.path.join(server_dir, "loginserver.log")
client_log_path = os.path.join(client_dir, "client.log")
world_config_path = os.path.join(server_dir, "worldserver.json")
db_snapshot_script = os.path.join(repo_root, "src", "tools", "scripts", "db_snapshot.ps1")
backups_dir = os.path.join(repo_root, ".claude", ".backups")
# Gitignored wholesale, so a throwaway password written under it never reaches a commit.
scratch_root = os.path.join(repo_root, "working")

# Files the client writes into its working directory while it runs (client.json on any settings
# change; login_screen.h remembered_file_name when "Remember username" is ticked or un-ticked).
client_json_name = "client.json"
remembered_account_name = "remembered_account.txt"

# The logical UI height every screen shares (the width widens in-world).
ui_height = 480


class flow_error(RuntimeError):
	"""A flow could not reach its goal. The message says where it stopped and what it saw."""


def poll_until(probe, timeout_s, interval_s):
	"""Call probe() until it returns something truthy or the time runs out; return its last value."""
	deadline = time.monotonic() + timeout_s
	while True:
		value = probe()
		if value or time.monotonic() >= deadline:
			return value
		time.sleep(interval_s)


def is_inside(path, root):
	"""True when `path` resolves inside `root` (both made absolute and case-folded on Windows)."""
	path = os.path.normcase(os.path.abspath(path))
	root = os.path.normcase(os.path.abspath(root))
	return path == root or path.startswith(root + os.sep)


def require_scratch_path(path, what):
	"""Refuse a path that is not absolute or not under the gitignored working/ tree."""
	if not os.path.isabs(path):
		raise flow_error("{} must be an absolute path: {}".format(what, path))
	if not is_inside(path, scratch_root):
		raise flow_error("{} must live under {} (gitignored), not {}".format(what, scratch_root, path))


def read_json_file(path):
	"""A JSON file that may carry a UTF-8 BOM (the server configs do)."""
	with open(path, "r", encoding="utf-8-sig") as handle:
		return json.load(handle)


def write_json_file(path, value):
	os.makedirs(os.path.dirname(path), exist_ok=True)
	with open(path, "w", encoding="utf-8", newline="\n") as handle:
		json.dump(value, handle, indent=2, sort_keys=True)
		handle.write("\n")


def ascii_json(value):
	"""JSON for the console: ASCII only (the console here is cp1252)."""
	return json.dumps(value, indent=2, sort_keys=True, ensure_ascii=True, default=str)
