"""Usage pacer for the PM session: records plan-usage samples and says whether to continue,
throttle, or wind down before the 5-hour limit, and when to resume.

The PM reads usage with the app's get_usage tool (a script cannot) and passes the numbers here:

    python src/tools/scripts/usage_pace.py record --pct 88 --resets-at 2026-09-29T06:09:59Z --agents 4
    python src/tools/scripts/usage_pace.py status

Samples live in working/.claude-working/pm/usage/usage_log.jsonl (gitignored). Output is ASCII.
"""

import argparse
import json
import math
import os
import sys
from datetime import datetime, timedelta, timezone

# The user's ceiling (2026-09-28): wind down so usage never passes this.
ceiling_pct = 95.0
# Hard stop regardless of pace: past this, every new dispatch risks the ceiling.
hard_wind_down_pct = 92.0
# Minutes a wind-down needs: agents finish their current file/chunk and report, the PM records state.
wind_down_lead_minutes = 15.0
# Usage a wind-down itself spends (agents still run while stopping), as a margin below the ceiling.
wind_down_reserve_pct = 2.0
# Only samples this recent drive the burn rate, so a dispatch burst does not skew the pace for long
# (60 min held the post-reset burst for ~40 min in the first trial window, 2026-09-29).
rate_window_minutes = 30.0
# Two samples closer than this give a noisy slope; the rate waits for more span.
min_rate_span_minutes = 5.0
# Samples whose reset time differs by more than this belong to another 5-hour window.
same_window_tolerance_minutes = 5.0
# Resume a little after the reset so the new window is certainly open.
resume_after_reset_minutes = 3.0
# Check-interval bounds, in minutes.
min_check_minutes = 5.0
max_check_minutes = 20.0
# Check again after this share of the time left before the wind-down point.
check_fraction_of_eta = 0.33
seconds_per_minute = 60.0
minutes_per_hour = 60.0

repo_root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
default_log = os.path.join(repo_root, "working", ".claude-working", "pm", "usage", "usage_log.jsonl")


def parse_time(text):
	return datetime.fromisoformat(text.replace("Z", "+00:00")).astimezone(timezone.utc)


def load_samples(path):
	samples = []
	if not os.path.exists(path):
		return samples
	with open(path, encoding="utf-8") as handle:
		for line in handle:
			line = line.strip()
			if not line:
				continue
			try:
				row = json.loads(line)
				row["ts"] = parse_time(row["ts"])
				row["resets_at"] = parse_time(row["resets_at"])
				samples.append(row)
			except (ValueError, KeyError):
				continue
	return samples


def append_sample(path, now, pct, resets_at, agents):
	os.makedirs(os.path.dirname(path), exist_ok=True)
	row = {"ts": now.isoformat(), "pct": pct, "resets_at": resets_at.isoformat(), "agents": agents}
	with open(path, "a", encoding="utf-8") as handle:
		handle.write(json.dumps(row) + "\n")


def burn_rate_per_hour(samples, now, resets_at):
	# Least-squares slope of percent over time, current window and recent samples only.
	tolerance = timedelta(minutes=same_window_tolerance_minutes)
	window_start = now - timedelta(minutes=rate_window_minutes)
	points = [s for s in samples if abs(s["resets_at"] - resets_at) <= tolerance and s["ts"] >= window_start]
	if len(points) < 2:
		return None
	xs = [(s["ts"] - points[0]["ts"]).total_seconds() / seconds_per_minute for s in points]
	if xs[-1] - xs[0] < min_rate_span_minutes:
		return None
	ys = [s["pct"] for s in points]
	mean_x = sum(xs) / len(xs)
	mean_y = sum(ys) / len(ys)
	denominator = sum((x - mean_x) ** 2 for x in xs)
	if denominator == 0:
		return None
	slope_per_minute = sum((x - mean_x) * (y - mean_y) for x, y in zip(xs, ys)) / denominator
	return slope_per_minute * minutes_per_hour


def resume_plan(resets_at):
	resume = (resets_at + timedelta(minutes=resume_after_reset_minutes)).astimezone()
	cron = "%d %d %d %d *" % (resume.minute, resume.hour, resume.day, resume.month)
	return resume, cron


def verdict(pct, resets_at, agents, rate, now):
	hours_left = max((resets_at - now).total_seconds() / seconds_per_minute / minutes_per_hour, 0.0)
	lines = ["usage %.0f%%, window resets in %dh %02dm (%s local)" % (
		pct, int(hours_left), int((hours_left % 1) * minutes_per_hour), resets_at.astimezone().strftime("%H:%M"))]
	resume, cron = resume_plan(resets_at)
	usable = ceiling_pct - wind_down_reserve_pct

	if pct >= hard_wind_down_pct:
		action = "WIND_DOWN"
		lines.append("at or past the %.0f%% hard line - stop agents now" % hard_wind_down_pct)
	elif rate is None:
		action = "MEASURING"
		lines.append("not enough samples for a burn rate yet (need 2 over >= %.0f min)" % min_rate_span_minutes)
	elif rate <= 0:
		action = "CONTINUE"
		lines.append("burn rate %.1f%%/h - flat" % rate)
	else:
		projected = pct + rate * hours_left
		minutes_to_usable = (usable - pct) / rate * minutes_per_hour
		lines.append("burn rate %.1f%%/h, projected %.0f%% at reset, %.0f%% reached in %.0f min" % (
			rate, projected, usable, max(minutes_to_usable, 0.0)))
		if projected < usable:
			action = "CONTINUE"
			lines.append("the window resets before the ceiling at this pace - no pause needed")
		elif minutes_to_usable <= wind_down_lead_minutes:
			action = "WIND_DOWN"
			lines.append("the ceiling is inside the %.0f-min wind-down lead - stop agents now" % wind_down_lead_minutes)
		else:
			action = "THROTTLE"
			sustainable = (usable - pct) / hours_left if hours_left > 0 else 0.0
			lines.append("sustainable rate %.1f%%/h to reach reset under the ceiling" % sustainable)
			if agents > 0:
				allowed = int(math.floor(agents * sustainable / rate))
				lines.append("run at most %d agent(s) concurrently (now %d), or wind down at the lead point" % (allowed, agents))
	if action in ("WIND_DOWN", "THROTTLE"):
		lines.append("resume at %s local -> CronCreate one-shot cron '%s'" % (resume.strftime("%Y-%m-%d %H:%M"), cron))
	if action in ("CONTINUE", "THROTTLE", "MEASURING"):
		if rate and rate > 0:
			eta = (usable - pct) / rate * minutes_per_hour - wind_down_lead_minutes
			next_check = min(max(eta * check_fraction_of_eta, min_check_minutes), max_check_minutes)
		else:
			next_check = max_check_minutes if action == "CONTINUE" else min_check_minutes
		lines.append("check again in %.0f min" % next_check)
	return action, lines


def main():
	parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
	parser.add_argument("--log", default=default_log)
	commands = parser.add_subparsers(dest="command", required=True)
	record = commands.add_parser("record", help="append a sample, then print the verdict")
	record.add_argument("--pct", type=float, required=True, help="5-hour window percent used")
	record.add_argument("--resets-at", required=True, help="the window's resetsAt, ISO 8601")
	record.add_argument("--agents", type=int, default=0, help="agents running now")
	commands.add_parser("status", help="print the verdict from the last sample")
	args = parser.parse_args()

	now = datetime.now(timezone.utc)
	samples = load_samples(args.log)
	if args.command == "record":
		resets_at = parse_time(args.resets_at)
		append_sample(args.log, now, args.pct, resets_at, args.agents)
		samples = load_samples(args.log)
		pct, agents = args.pct, args.agents
	else:
		if not samples:
			print("no samples yet")
			return 1
		last = samples[-1]
		pct, resets_at, agents = last["pct"], last["resets_at"], last["agents"]
	rate = burn_rate_per_hour(samples, now, resets_at)
	action, lines = verdict(pct, resets_at, agents, rate, now)
	print("ACTION: " + action)
	for line in lines:
		print("  " + line)
	return 0


if __name__ == "__main__":
	sys.exit(main())
