"""Local web editor for the NPC builder (loopback only).

  python serve.py [--port 8765]        then open http://127.0.0.1:8765/

The preview, the save/load and the bake all run the same Python compositor as bake.py, so there is one
implementation of the layer order and the tint maths.
"""

import argparse
import base64
import http.server
import io
import json
import os
import re
import threading
import urllib.parse

import numpy as np
from PIL import Image

import bake
import npc_config as cfg
import recipe as recipe_module

BIND_ADDRESS = "127.0.0.1"
DEFAULT_PORT = 8765
STATIC_DIR = os.path.dirname(os.path.abspath(__file__))
STATIC_TYPES = {"/": ("index.html", "text/html; charset=utf-8"), "/app.js": ("app.js", "text/javascript; charset=utf-8"),
	"/style.css": ("style.css", "text/css; charset=utf-8")}
MAX_BODY_BYTES = 1 << 20
ICON_PATH = re.compile(r"^/api/icon/(\d+)\.png$")
RECIPE_PATH = re.compile(r"^/api/recipe/([a-z0-9_]{1,40})$")
JSON_TYPE = "application/json"


class app_state:
	def __init__(self, refresh_db):
		self.store, self.catalog, self.comp = bake.build_context(refresh_db)
		self.lock = threading.Lock()      # one compositor (and one hbacli temp file) at a time
		os.makedirs(cfg.RECIPE_DIR, exist_ok=True)

	def meta(self):
		return {"items": self.catalog.describe_items(), "palette": self.catalog.palette_json(),
			"player_actions": cfg.PLAYER_ACTIONS, "creature_actions": cfg.CREATURE_ACTIONS,
			"action_choices": cfg.CREATURE_ACTION_CHOICES, "default_recipe": recipe_module.default_recipe(),
			"hair_style_count": cfg.HAIR_STYLE_COUNT, "equip_positions": cfg.EQUIP_POSITION_NAMES,
			"catalog_source": self.catalog.source, "output_root": cfg.OUTPUT_ROOT,
			"recipes": sorted(f[:-5] for f in os.listdir(cfg.RECIPE_DIR) if f.endswith(".json"))}

	def render(self, body):
		recipe = recipe_module.clean_recipe(body["recipe"], self.catalog)
		action = body["creature_action"]
		if action not in cfg.CREATURE_ACTIONS:
			raise ValueError("unknown creature action")
		with self.lock:
			self.comp.notes.clear()
			sheet, frames, info = self.comp.render_action(recipe, action)
			notes = sorted(self.comp.notes)
		buffer = io.BytesIO()
		Image.fromarray(np.ascontiguousarray(sheet), "RGBA").save(buffer, "PNG")
		return {"image": "data:image/png;base64," + base64.b64encode(buffer.getvalue()).decode("ascii"),
			"frames": frames, "info": info, "notes": notes, "recipe": recipe}

	def doll(self, body):
		recipe = recipe_module.clean_recipe(body["recipe"], self.catalog)
		with self.lock:
			self.comp.notes.clear()
			image, pivot_x, pivot_y, info = self.comp.compose_doll(recipe)
			notes = sorted(self.comp.notes)
		buffer = io.BytesIO()
		Image.fromarray(np.ascontiguousarray(image), "RGBA").save(buffer, "PNG")
		return {"image": "data:image/png;base64," + base64.b64encode(buffer.getvalue()).decode("ascii"),
			"info": info, "notes": notes, "name": recipe["name"]}

	def bake(self, body):
		recipe = recipe_module.clean_recipe(body["recipe"], self.catalog)
		out_dir = os.path.join(cfg.OUTPUT_ROOT, recipe["name"])
		with self.lock:
			self.comp.notes.clear()
			report = bake.bake(recipe, out_dir, self.comp, self.store)
		report["out_dir"] = out_dir
		return report

	def save_recipe(self, body):
		recipe = recipe_module.clean_recipe(body["recipe"], self.catalog)
		with open(os.path.join(cfg.RECIPE_DIR, recipe["name"] + ".json"), "w", encoding="utf-8", newline="\n") as handle:
			json.dump(recipe, handle, indent=1)
		return {"saved": recipe["name"], "recipe": recipe}

	def load_recipe(self, name):
		path = os.path.join(cfg.RECIPE_DIR, name + ".json")
		if not os.path.isfile(path):
			return None
		return recipe_module.load_recipe(path, self.catalog)


class handler(http.server.BaseHTTPRequestHandler):
	state = None

	def log_message(self, fmt, *args):
		pass

	def send_bytes(self, status, payload, content_type):
		self.send_response(status)
		self.send_header("Content-Type", content_type)
		self.send_header("Content-Length", str(len(payload)))
		self.send_header("Cache-Control", "no-store")
		self.end_headers()
		self.wfile.write(payload)

	def send_json(self, status, document):
		self.send_bytes(status, json.dumps(document).encode("utf-8"), JSON_TYPE)

	def do_GET(self):
		path = urllib.parse.urlparse(self.path).path
		try:
			if path in STATIC_TYPES:
				name, content_type = STATIC_TYPES[path]
				with open(os.path.join(STATIC_DIR, name), "rb") as handle:
					self.send_bytes(200, handle.read(), content_type)
			elif path == "/api/meta":
				self.send_json(200, self.state.meta())
			elif ICON_PATH.match(path):
				with self.state.lock:
					png = self.state.catalog.icon_png(int(ICON_PATH.match(path).group(1)))
				self.send_bytes(200 if png else 404, png or b"", "image/png")
			elif RECIPE_PATH.match(path):
				recipe = self.state.load_recipe(RECIPE_PATH.match(path).group(1))
				self.send_json(200 if recipe else 404, recipe or {"error": "no such recipe"})
			else:
				self.send_json(404, {"error": "not found"})
		except Exception as error:
			self.send_json(500, {"error": str(error)})

	def do_POST(self):
		# a cross-site form cannot send application/json without a preflight, which this server never answers
		if self.headers.get("Content-Type", "").split(";")[0].strip() != JSON_TYPE:
			self.send_json(415, {"error": "JSON only"})
			return
		length = int(self.headers.get("Content-Length", "0"))
		if length > MAX_BODY_BYTES:
			self.send_json(413, {"error": "body too large"})
			return
		routes = {"/api/render": self.state.render, "/api/bake": self.state.bake, "/api/doll": self.state.doll, "/api/recipe": self.state.save_recipe}
		route = routes.get(urllib.parse.urlparse(self.path).path)
		if route is None:
			self.send_json(404, {"error": "not found"})
			return
		try:
			self.send_json(200, route(json.loads(self.rfile.read(length) or b"{}")))
		except ValueError as error:
			self.send_json(400, {"error": str(error)})
		except Exception as error:
			self.send_json(500, {"error": "{}: {}".format(type(error).__name__, error)})


def main():
	parser = argparse.ArgumentParser(description="NPC builder web editor (loopback only).")
	parser.add_argument("--port", type=int, default=DEFAULT_PORT)
	parser.add_argument("--refresh-db", action="store_true", help="re-read items and palette from hb_world")
	args = parser.parse_args()
	handler.state = app_state(args.refresh_db)
	server = http.server.ThreadingHTTPServer((BIND_ADDRESS, args.port), handler)
	cfg.log_line("npc builder: http://{}:{}/  (catalog: {}; Ctrl+C to stop)".format(
		BIND_ADDRESS, args.port, handler.state.catalog.source))
	try:
		server.serve_forever()
	except KeyboardInterrupt:
		pass
	server.server_close()


if __name__ == "__main__":
	main()
