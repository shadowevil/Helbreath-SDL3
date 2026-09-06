# Agent mailbox - a pull-based message drop for the PM to reach a RUNNING agent.
#
# Why this exists: a dispatched agent cannot be interrupted, and the harness SendMessage tool is
# unavailable in the desktop app. Without this, a decision that changes mid-flight either lands too
# late (the agent has already written the wrong thing) or costs a kill-and-redispatch. The mailbox
# closes that gap - but ONLY because agents are told to poll it. Nothing here pushes.
#
# Messages live under working/.claude-working/mailbox/ (gitignored, ephemeral). This script is
# committed so every agent can run it without being taught the format.
#
# Priorities, which decide WHEN an agent must act on a message:
#   stop  - a decision changed under you. Re-read before writing anything further; if work is
#           already wrong, say so and stop rather than finishing it.
#   soon  - apply at your next natural checkpoint (before the next file, before the next build).
#   fyi   - read it before you report; it does not change what you are doing.
#
# Usage:
#   python src/tools/scripts/mailbox.py send --to sql --priority stop --subject "..." --body "..."
#   python src/tools/scripts/mailbox.py send --to sql --priority soon --subject "..." --body-file x.md
#   python src/tools/scripts/mailbox.py check --as sql      # exit 2 if an unread 'stop' is waiting
#   python src/tools/scripts/mailbox.py read  --as sql      # print unread, mark them read
#   python src/tools/scripts/mailbox.py list  --as sql --all

import argparse
import io
import json
import os
import sys
import time

roles = ("sql", "server", "client", "test", "pm")
priorities = ("stop", "soon", "fyi")

# repo root is two levels above src/tools/scripts
repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
mailbox_root = os.path.join(repo_root, "working", ".claude-working", "mailbox")


def inbox_dir(role):
	return os.path.join(mailbox_root, role)


def load(path):
	with io.open(path, encoding="utf-8") as handle:
		return json.load(handle)


def messages_for(role, include_read):
	directory = inbox_dir(role)
	if not os.path.isdir(directory):
		return []
	found = []
	for name in sorted(os.listdir(directory)):
		if not name.endswith(".json"):
			continue
		path = os.path.join(directory, name)
		try:
			message = load(path)
		except Exception:
			continue  # a half-written message is skipped, never fatal
		if message.get("read") and not include_read:
			continue
		message["_path"] = path
		found.append(message)
	# stop first, then soon, then fyi; oldest first within a priority
	order = {p: i for i, p in enumerate(priorities)}
	found.sort(key=lambda m: (order.get(m.get("priority", "fyi"), 9), m.get("sent_at", 0)))
	return found


def render(message, body=True):
	stamp = time.strftime("%H:%M:%S", time.localtime(message.get("sent_at", 0)))
	head = "[%s] %-4s from %-6s  %s" % (stamp, message.get("priority", "fyi"),
	                                    message.get("from", "?"), message.get("subject", ""))
	if not body:
		return head
	return head + "\n" + ("-" * len(head)) + "\n" + message.get("body", "").rstrip() + "\n"


def do_send(args):
	if args.to not in roles:
		sys.exit("unknown recipient '%s' (expected one of: %s)" % (args.to, ", ".join(roles)))
	if args.priority not in priorities:
		sys.exit("unknown priority '%s' (expected one of: %s)" % (args.priority, ", ".join(priorities)))
	body = args.body
	if args.body_file:
		with io.open(args.body_file, encoding="utf-8") as handle:
			body = handle.read()
	if not body:
		sys.exit("a message needs a --body or a --body-file")

	directory = inbox_dir(args.to)
	if not os.path.isdir(directory):
		os.makedirs(directory)
	now = time.time()
	slug = "".join(c if c.isalnum() else "-" for c in args.subject.lower())[:48].strip("-")
	name = "%d-%s-%s.json" % (int(now * 1000), args.priority, slug or "message")
	path = os.path.join(directory, name)
	message = {"to": args.to, "from": args.sender, "priority": args.priority,
	           "subject": args.subject, "body": body, "sent_at": now, "read": False}
	# write to a temp name then move, so a polling agent never reads a half-written file
	temp = path + ".part"
	with io.open(temp, "w", encoding="utf-8") as handle:
		json.dump(message, handle, indent=1)
	os.replace(temp, path)
	print("sent to %s [%s]: %s" % (args.to, args.priority, args.subject))


def do_check(args):
	unread = messages_for(args.role, include_read=False)
	if not unread:
		print("mailbox %s: nothing unread" % args.role)
		return 0
	blocking = [m for m in unread if m.get("priority") == "stop"]
	print("mailbox %s: %d unread (%d stop)" % (args.role, len(unread), len(blocking)))
	for message in unread:
		print("  " + render(message, body=False))
	print("\nrun: python src/tools/scripts/mailbox.py read --as %s" % args.role)
	return 2 if blocking else 0


def do_read(args):
	unread = messages_for(args.role, include_read=False)
	if not unread:
		print("mailbox %s: nothing unread" % args.role)
		return 0
	for message in unread:
		print(render(message))
		message.pop("_path", None)
	for message in messages_for(args.role, include_read=False):
		path = message.pop("_path")
		message["read"] = True
		message["read_at"] = time.time()
		with io.open(path, "w", encoding="utf-8") as handle:
			json.dump(message, handle, indent=1)
	print("(%d message(s) marked read)" % len(unread))
	return 0


def do_list(args):
	found = messages_for(args.role, include_read=args.all)
	if not found:
		print("mailbox %s: empty" % args.role)
		return 0
	for message in found:
		flag = "read" if message.get("read") else "NEW "
		print("%s %s" % (flag, render(message, body=False)))
	return 0


def main():
	parser = argparse.ArgumentParser(description="Agent mailbox (pull-based; nothing here pushes).")
	sub = parser.add_subparsers(dest="command", required=True)

	send = sub.add_parser("send", help="drop a message into an agent's inbox")
	send.add_argument("--to", required=True)
	send.add_argument("--priority", default="soon")
	send.add_argument("--subject", required=True)
	send.add_argument("--body")
	send.add_argument("--body-file")
	send.add_argument("--sender", default="pm")

	check = sub.add_parser("check", help="report unread without consuming (exit 2 if a 'stop' waits)")
	check.add_argument("--as", dest="role", required=True)

	read = sub.add_parser("read", help="print unread and mark them read")
	read.add_argument("--as", dest="role", required=True)

	listing = sub.add_parser("list", help="list messages")
	listing.add_argument("--as", dest="role", required=True)
	listing.add_argument("--all", action="store_true")

	args = parser.parse_args()
	if args.command == "send":
		return do_send(args) or 0
	if args.command == "check":
		return do_check(args)
	if args.command == "read":
		return do_read(args)
	return do_list(args)


if __name__ == "__main__":
	sys.exit(main())
