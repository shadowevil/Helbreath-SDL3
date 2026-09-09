# Agent mailbox - a pull-based message drop for the PM to reach a RUNNING agent.
#
# Why this exists: a dispatched agent cannot be interrupted, and the harness SendMessage tool is
# unavailable in the desktop app. Without this, a decision that changes mid-flight either lands too
# late (the agent has already written the wrong thing) or costs a kill-and-redispatch. The mailbox
# closes that gap - but ONLY because agents are told to poll it. Nothing here pushes.
#
# Messages live under working/.claude-working/mailbox/<role>/ (gitignored, ephemeral). This script
# is committed so every agent can run it without being taught the format.
#
# Reading a message MOVES it into <role>/read/ rather than flipping a flag inside it, so the inbox
# directory IS the unread list: `ls` answers "is anything waiting for me?" with no parsing, and a
# message can never be half-read. The folder is the truth; the `read` field inside a file is a
# stamp, not the state.
#
# TAGS, which decide WHO a message is for. A role inbox is shared, so when two agents of the SAME
# role run at once (two client agents, say) the first one to poll consumes everything - including the
# message meant for the other. A message may therefore carry a tag naming ONE agent:
#
#   send --to client --for corridor ...   # only a reader passing --for corridor consumes it
#   read --as client --for corridor       # takes messages tagged 'corridor' PLUS untagged ones
#   read --as client                      # takes untagged messages only; tagged ones stay put
#
# An untagged message is a broadcast to the role and behaves exactly as it always has, so nothing
# that predates tags changes. `check` always REPORTS everything waiting, tagged or not, so a message
# stranded by an agent that died is visible rather than silently rotting in the inbox.
#
# Priorities, which decide WHEN an agent must act on a message:
#   stop  - a decision changed under you. Re-read before writing anything further; if work is
#           already wrong, say so and stop rather than finishing it.
#   soon  - apply at your next natural checkpoint (before the next file, before the next build).
#   fyi   - read it before you report; it does not change what you are doing.
#
# Usage:
#   python src/tools/scripts/mailbox.py send --to sql --priority stop --subject "..." --body "..."
#   python src/tools/scripts/mailbox.py send --to client --for corridor --subject "..." --body "..."
#   python src/tools/scripts/mailbox.py send --to sql --priority soon --subject "..." --body-file x.md
#   python src/tools/scripts/mailbox.py check --as sql      # exit 2 if an unread 'stop' is waiting
#   python src/tools/scripts/mailbox.py read  --as sql      # print unread, mark them read
#   python src/tools/scripts/mailbox.py read  --as client --for corridor  # mine + untagged
#   python src/tools/scripts/mailbox.py list  --as sql --all

import argparse
import io
import json
import os
import sys
import time
import uuid

roles = ("sql", "server", "client", "test", "pm")
priorities = ("stop", "soon", "fyi")

# ONE AGENT PER ROLE (user rule, 2026-09-06). A role is an ownership boundary - `client` owns
# src/client/**, `server` owns src/server/** - so two agents of one role are two authors of the same
# files, and they collide over more than mail: on 2026-09-06 two client agents were mid-edit on
# in_game_screen.cpp at the same time and one built the other's half-finished header change as an
# error. A claim makes the boundary enforceable instead of merely documented.
claim_file = "claim.json"
claim_stale_seconds = 45 * 60  # a claim nobody has polled for this long is assumed dead
min_tag_prefix = 4             # how much of a guid you must type for --for to be unambiguous

# repo root is two levels above src/tools/scripts
repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
mailbox_root = os.path.join(repo_root, "working", ".claude-working", "mailbox")


def inbox_dir(role):
	return os.path.join(mailbox_root, role)


def read_dir(role):
	"""Where a message goes once it has been read.

	Moving it rather than flipping a flag inside it means the inbox directory IS the unread list -
	`ls` answers "anything waiting for me?" with no parsing, and a half-written file can never be
	mistaken for a read one.
	"""
	return os.path.join(inbox_dir(role), "read")


def load(path):
	with io.open(path, encoding="utf-8") as handle:
		return json.load(handle)


def scan(directory, found, read_flag):
	if not os.path.isdir(directory):
		return
	for name in sorted(os.listdir(directory)):
		if name == claim_file:
			continue  # the role's claim, not mail
		if not name.endswith(".json"):
			continue  # skips the read/ subdirectory too
		path = os.path.join(directory, name)
		try:
			message = load(path)
		except Exception:
			continue  # a half-written message is skipped, never fatal
		# a message left in the inbox with read=true is from before the move-on-read change;
		# treat the FOLDER as the truth and the flag as advisory
		message["read"] = read_flag or bool(message.get("read"))
		if message["read"] and not read_flag:
			continue
		message["_path"] = path
		found.append(message)


def tag_match(a, b):
	"""Do these two tags name the same agent?

	A guid is long, so either side may be an unambiguous PREFIX of the other - typing the first eight
	characters is enough, the way a short git sha is.
	"""
	a = (a or "").strip()
	b = (b or "").strip()
	if not a or not b:
		return False
	if a == b:
		return True
	shorter, longer = (a, b) if len(a) < len(b) else (b, a)
	return len(shorter) >= min_tag_prefix and longer.startswith(shorter)


def write_json(path, payload):
	temp = path + ".part"
	with io.open(temp, "w", encoding="utf-8") as handle:
		json.dump(payload, handle, indent=1)
	os.replace(temp, path)


def claim_path(role):
	return os.path.join(inbox_dir(role), claim_file)


def load_claim(role):
	path = claim_path(role)
	if not os.path.isfile(path):
		return None
	try:
		return load(path)
	except Exception:
		return None  # a half-written claim is no claim


def claim_age(claim, now=None):
	return (now or time.time()) - float(claim.get("last_seen", 0) or 0)


def claim_is_stale(claim, now=None):
	return claim_age(claim, now) > claim_stale_seconds


def touch_claim(role, tag):
	"""Polling IS the heartbeat.

	Agents are told to check their mailbox between tool calls, so the claim refreshes itself for free
	as long as the agent is alive and obeying that rule. An agent that stops polling stops holding its
	role, which is exactly the behaviour we want from one that has died.
	"""
	claim = load_claim(role)
	if not claim or not tag_match(claim.get("guid", ""), tag):
		return
	claim["last_seen"] = time.time()
	try:
		write_json(claim_path(role), claim)
	except Exception:
		pass  # a heartbeat is never worth failing a poll over


def describe_age(seconds):
	seconds = int(max(0, seconds))
	if seconds < 90:
		return "%ds ago" % seconds
	return "%dm ago" % (seconds // 60)


def addressed_to(message, tag):
	"""Is this message consumable by a reader identifying itself as `tag`?

	An untagged message is a broadcast to the whole role and is always consumable. A tagged one is
	consumable only by the agent whose tag it names - that is the entire point, so two agents sharing
	a role inbox cannot eat each other's mail.
	"""
	target = (message.get("for") or "").strip()
	return not target or tag_match(target, tag)


def messages_for(role, include_read, tag=None, everything=False):
	found = []
	scan(inbox_dir(role), found, read_flag=False)
	if include_read:
		scan(read_dir(role), found, read_flag=True)
	if not everything:
		found = [m for m in found if addressed_to(m, tag)]
	# stop first, then soon, then fyi; oldest first within a priority
	order = {p: i for i, p in enumerate(priorities)}
	found.sort(key=lambda m: (order.get(m.get("priority", "fyi"), 9), m.get("sent_at", 0)))
	return found


def render(message, body=True):
	stamp = time.strftime("%H:%M:%S", time.localtime(message.get("sent_at", 0)))
	target = (message.get("for") or "").strip()
	head = "[%s] %-4s from %-6s  %s%s" % (stamp, message.get("priority", "fyi"),
	                                      message.get("from", "?"),
	                                      ("[for %s] " % target) if target else "",
	                                      message.get("subject", ""))
	if not body:
		return head
	return head + "\n" + ("-" * len(head)) + "\n" + message.get("body", "").rstrip() + "\n"


def orphaned_messages(role, live_tag):
	"""Unread mail addressed to a guid that is NOT the role's current holder.

	WHY THIS EXISTS. Mail is addressed to a CLAIM GUID so that one of two concurrent agents of a role
	does not read the other's instructions. The cost of that precision is a hole: when an agent
	finishes, anything still addressed to its guid can never be read by anyone. `read` takes only the
	caller's own tag plus untagged broadcasts, so those messages sit unread for ever and NOTHING
	reports them.

	Found 2026-09-09, when a blocked agent noticed SIX stranded messages in the sql inbox - three of
	them `stop` priority, i.e. decisions that had changed under an agent mid-task. All six turned out
	to have landed by other routes, so nothing was lost that time. The point is that if one had NOT
	landed, no tool would ever have said so.
	"""
	out = []
	for message in messages_for(role, include_read=False, everything=True):
		tag = (message.get("for") or "").strip()
		if not tag:
			continue  # an untagged broadcast is readable by whoever holds the role - not orphaned
		if live_tag and tag_match(tag, live_tag):
			continue
		out.append(message)
	return out


def do_claim(args):
	"""Take this role for one agent, and hand back the guid that names it.

	This is an agent's FIRST tool call. It does two jobs at once because they are the same job: it
	mints the identity mail is addressed to, and it refuses a second agent of the same role - which is
	the ownership boundary, not a mailbox nicety.
	"""
	existing = load_claim(args.role)
	if existing:
		stale = claim_is_stale(existing)
		if not stale and not args.force:
			print("role '%s' is ALREADY CLAIMED - do not start." % args.role)
			print("  guid:  %s" % existing.get("guid", "?"))
			print("  label: %s" % (existing.get("label") or "(none)"))
			print("  last polled %s" % describe_age(claim_age(existing)))
			print("")
			print("One agent per role: two agents of one role are two authors of the same files.")
			print("Report this to the PM and stop. The PM releases a dead claim with:")
			print("  python src/tools/scripts/mailbox.py release --as %s --force" % args.role)
			return 3
		if stale:
			print("(taking over a STALE claim: guid %s, last polled %s)"
			      % (existing.get("guid", "?"), describe_age(claim_age(existing))))
		elif args.force:
			print("(FORCED over a live claim: guid %s)" % existing.get("guid", "?"))

	directory = inbox_dir(args.role)
	if not os.path.isdir(directory):
		os.makedirs(directory)
	now = time.time()
	claim = {"role": args.role, "guid": uuid.uuid4().hex, "label": (args.label or "").strip(),
	         "claimed_at": now, "last_seen": now}
	write_json(claim_path(args.role), claim)
	short = claim["guid"][:8]
	print("claimed %s as %s" % (args.role, claim["guid"]))
	print("")
	print("Use this guid on EVERY mailbox call from now on - '%s' is enough:" % short)
	print("  python src/tools/scripts/mailbox.py check --as %s --for %s" % (args.role, short))
	print("  python src/tools/scripts/mailbox.py read  --as %s --for %s" % (args.role, short))
	print("Release it when you finish your report:")
	print("  python src/tools/scripts/mailbox.py release --as %s --for %s" % (args.role, short))

	# ORPHANED MAIL IS SURFACED AT CLAIM TIME, which is the one moment it can still be acted on: a
	# fresh holder is about to work in exactly the area those messages were about.
	orphans = orphaned_messages(args.role, claim["guid"])
	if orphans:
		stops = sum(1 for m in orphans if (m.get("priority") or "") == "stop")
		print("")
		print("WARNING: %d unread message(s) in this inbox are addressed to a guid that no longer"
		      % len(orphans))
		print("holds the role, so nobody will ever read them by tag%s:"
		      % (" - %d at STOP priority" % stops if stops else ""))
		for message in orphans:
			print("  [%s] %s from %s  (for %s)"
			      % (message.get("priority", "?"), message.get("subject", "(no subject)"),
			         message.get("from", "?"), (message.get("for") or "")[:8]))
		print("")
		print("These are decisions that changed under a PREVIOUS agent of this role. Read them")
		print("before you start - a `stop` among them may already contradict your brief:")
		print("  python src/tools/scripts/mailbox.py list --as %s" % args.role)
	return 0


def do_release(args):
	claim = load_claim(args.role)
	if not claim:
		print("role '%s' holds no claim - nothing to release" % args.role)
		return 0
	if not args.force and not tag_match(claim.get("guid", ""), args.tag):
		print("that claim is not yours: it is held by %s (last polled %s)"
		      % (claim.get("guid", "?"), describe_age(claim_age(claim))))
		print("pass --force only if you are the PM releasing a dead agent's claim")
		return 1
	os.remove(claim_path(args.role))
	print("released %s (was %s)" % (args.role, claim.get("guid", "?")))
	return 0


def do_claims(args):
	held = False
	for role in roles:
		claim = load_claim(role)
		if not claim:
			continue
		held = True
		flag = "STALE" if claim_is_stale(claim) else "live "
		print("%s %-6s %s  %-28s last polled %s"
		      % (flag, role, claim.get("guid", "?"), (claim.get("label") or "(no label)"),
		         describe_age(claim_age(claim))))
	if not held:
		print("no roles are claimed")
	return 0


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
	           "subject": args.subject, "body": body, "sent_at": now, "read": False,
	           "for": (args.tag or "").strip()}
	# write to a temp name then move, so a polling agent never reads a half-written file
	temp = path + ".part"
	with io.open(temp, "w", encoding="utf-8") as handle:
		json.dump(message, handle, indent=1)
	os.replace(temp, path)
	target = (args.tag or "").strip()
	print("sent to %s%s [%s]: %s" % (args.to, (" (for %s)" % target) if target else "",
	                                 args.priority, args.subject))
	if target:
		claim = load_claim(args.to)
		if not claim:
			print("  WARNING: '%s' holds no claim, so nothing will consume this. Send it untagged, "
			      "or check `claims`." % args.to)
		elif not tag_match(claim.get("guid", ""), target):
			print("  WARNING: '%s' is held by %s, which does not match '%s' - this will not be read."
			      % (args.to, claim.get("guid", "?"), target))


def do_check(args):
	touch_claim(args.role, args.tag)  # polling is the heartbeat that keeps this role claimed
	# report EVERYTHING waiting, so a message stranded by a dead agent stays visible - but block
	# only on what THIS reader would actually consume
	waiting = messages_for(args.role, include_read=False, everything=True)
	if not waiting:
		print("mailbox %s: nothing unread" % args.role)
		return 0
	mine = [m for m in waiting if addressed_to(m, args.tag)]
	blocking = [m for m in mine if m.get("priority") == "stop"]
	print("mailbox %s: %d unread, %d for me (%d stop)" % (args.role, len(waiting), len(mine),
	                                                      len(blocking)))
	for message in waiting:
		flag = "  " if addressed_to(message, args.tag) else "~ "  # ~ = addressed to another agent
		print(flag + render(message, body=False))
	suffix = (" --for %s" % args.tag) if args.tag else ""
	print("\nrun: python src/tools/scripts/mailbox.py read --as %s%s" % (args.role, suffix))
	return 2 if blocking else 0


def do_read(args):
	touch_claim(args.role, args.tag)  # polling is the heartbeat that keeps this role claimed
	unread = messages_for(args.role, include_read=False, tag=args.tag)
	if not unread:
		print("mailbox %s: nothing unread" % args.role)
		return 0
	destination = read_dir(args.role)
	if not os.path.isdir(destination):
		os.makedirs(destination)
	moved = 0
	for message in unread:
		print(render(message))
		path = message.pop("_path")
		message["read"] = True
		message["read_at"] = time.time()
		target = os.path.join(destination, os.path.basename(path))
		try:
			# rewrite with the read stamp, then move - so a crash between the two leaves the
			# message in the inbox and it is read again rather than lost
			with io.open(path, "w", encoding="utf-8") as handle:
				json.dump(message, handle, indent=1)
			os.replace(path, target)
			moved += 1
		except Exception as failure:
			print("  (could not file '%s' into read/: %s - it stays in the inbox)"
			      % (os.path.basename(path), failure))
	print("(%d message(s) moved to %s/read/)" % (moved, args.role))
	return 0


def do_list(args):
	found = messages_for(args.role, include_read=args.all, everything=True)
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
	send.add_argument("--for", dest="tag", default="",
	                  help="deliver to ONE agent of this role (omit for a broadcast to the role)")

	check = sub.add_parser("check", help="report unread without consuming (exit 2 if a 'stop' waits)")
	check.add_argument("--as", dest="role", required=True)
	check.add_argument("--for", dest="tag", default="", help="your agent tag, if you were given one")

	read = sub.add_parser("read", help="print unread and mark them read")
	read.add_argument("--as", dest="role", required=True)
	read.add_argument("--for", dest="tag", default="", help="your agent tag, if you were given one")

	claim = sub.add_parser("claim", help="take this role for one agent; prints its guid (exit 3 = taken)")
	claim.add_argument("--as", dest="role", required=True)
	claim.add_argument("--label", default="", help="a few words naming the task, for the PM's benefit")
	claim.add_argument("--force", action="store_true", help="PM only: seize a live claim")

	release = sub.add_parser("release", help="give this role back when the agent is finished")
	release.add_argument("--as", dest="role", required=True)
	release.add_argument("--for", dest="tag", default="")
	release.add_argument("--force", action="store_true", help="PM only: release a dead agent's claim")

	sub.add_parser("claims", help="show which roles are claimed, by whom, and how stale")

	listing = sub.add_parser("list", help="list messages (add --all to include read/)")
	listing.add_argument("--as", dest="role", required=True)
	listing.add_argument("--all", action="store_true")

	args = parser.parse_args()
	if args.command == "claim":
		return do_claim(args)
	if args.command == "release":
		return do_release(args)
	if args.command == "claims":
		return do_claims(args)
	if args.command == "send":
		return do_send(args) or 0
	if args.command == "check":
		return do_check(args)
	if args.command == "read":
		return do_read(args)
	return do_list(args)


if __name__ == "__main__":
	sys.exit(main())
