"""The export gate: mesh integrity, soft stretch, standoff, cover zones, the clip check, cell extent and the ratchet.

The clip check (promoted from working/item_renders/examples/tools/clipcheck.py) measures, in sampled frames of every
clip, what the game would draw: the skinned meshes with the hold layer on in the clips that carry it, and the skin
and underwear of every zone an outer item covers hidden (the runtime's hidden_zones). It keeps an offence only when
a camera sees it: the 8 game directions (ortho, pitch 27) for every clip but the doll pose, the doll camera (pitch 15,
facing south) for the doll pose.
  poke     an inner layer's vertex standing out through an outer layer (body < underwear < worn items by rank)
  grip     a hand or forearm vertex inside a held item
  through  a held item's vertex inside the body (the holding hand and forearm excepted)
Positions are the armature's space (z up, the body facing -y).
"""

import math

import bmesh
import bpy
import numpy
from mathutils import Matrix, Vector
from mathutils.bvhtree import BVHTree

from . import grip, scene, shape, zones

# ---- the cameras (src/client/player_model_library.h, data/player_models.json, model_gpu.h)
GAME_PITCH_DEG = 27.0
DOLL_PITCH_DEG = 15.0
DOLL_FACING_DEG = 180.0
FACINGS = {"N": 0, "NE": 45, "E": 90, "SE": 135, "S": 180, "SW": 225, "W": 270, "NW": 315}
DOLL_DIR = "doll"
CELL_WIDTH = 128
CELL_HEIGHT = 128
CELL_ANCHOR = (64, 108)          # the feet (model origin) in the cell, world px
# doll: the figure's vertical span is fitted to (bottom - top) doll art px; the cell takes art_px_per_cell_unit art px
# per unit (player_model_doll.h)
DOLL_ART_SPAN_PX = 137.0
DOLL_ART_PX_PER_CELL_UNIT = 1.5
# ---- the clip check (clipcheck.py)
BODY_KIND = "body"            # layer kinds of the base model (every other kind is a worn item)
UNDERWEAR_KIND = "underwear"
POKE_MIN_M = 0.0005          # a poke shallower than this is noise
COVER_M = 0.03                # an outer layer within this distance over a vertex covers it
DEPTH_M = 0.025               # how far under an inner vertex the outer layer is searched
INSIDE_MAX_M = 0.03           # an inside test only trusts the nearest surface this close
THROUGH_MAX_M = 0.05
VIS_EPS_M = 0.0015            # a ray toward the camera starts this far off the point
VIS_REACH_M = 5.0
FRAME_STEP = 2                # every 2nd frame of a clip ...
SAMPLES_PER_CLIP = 36         # ... at most this many, thinned evenly beyond
THROUGH_STEP = 2              # every 2nd held-item vertex is tested for through
BOUNDS_MARGIN_M = 0.02
HOLD_KEYS = ("LeftHand", "RightHand", "LeftForeArm", "RightForeArm")
# the clips whose visible pokes at the game camera must be zero (user ruling: hard 0 in stand / walk / run)
HARD_ZERO_CLIPS = ("stand_peace", "stand_combat", "walking_peace", "walking_combat", "running")
# covers are judged per clip group (PM 2026-11-11: hiding a clip beats exposing it): locomotion = stand / walk /
# run, other = every other clip; written to item_models.json cover_groups so the client hardcodes no clip names
COVER_GROUP_LOCOMOTION = "locomotion"
COVER_GROUP_OTHER = "other"
COVER_GROUP_NAMES = (COVER_GROUP_LOCOMOTION, COVER_GROUP_OTHER)
COVER_GROUPS = {COVER_GROUP_LOCOMOTION: HARD_ZERO_CLIPS}
COVER_GROUP_REST = "*"        # written for "other": every clip no other group lists
# the held blade in the idle clips: at least this far below horizontal, and at least this share of its length on
# screen from every game camera it points toward (a blade pointing at the camera foreshortens to nothing); from the
# cameras it points away from (behind the body, partly hidden by it) at least BLADE_MIN_AWAY_SHARE
BLADE_IDLE_CLIPS = ("stand_peace", "stand_combat")
# the angle below horizontal is held only in the peace stand (the combat stand raises the hand ~65 deg, so one baked
# angle cannot also hang there; it keeps the screen-share rule)
BLADE_DOWN_CLIPS = ("stand_peace",)
BLADE_MIN_DOWN_DEG = 15.0
BLADE_MAX_DOWN_DEG = 60.0
BLADE_MIN_SCREEN_SHARE = 0.5
BLADE_MIN_AWAY_SHARE = 0.2
# poke depth buckets (mm) in the report: what the planned per-rank depth bias (wave 3, 15 mm cloth bias today) absorbs
DEPTH_BUCKETS_MM = (2, 5, 10, 15)
POKE_WHERE_KEPT = 3           # poke positions kept per zone and clip in the report
# ---- covers: a candidate zone has at least this share of its faces under the item in the bind pose (a ray along
# the face normal meets the item within COVER_SHELL_M)
COVER_CANDIDATE_SHARE = 0.5
COVER_SHELL_M = 0.05
COVER_EPS_M = 0.001
# ... and a face centre with the item this close behind it along the view ray counts as covered: once the zone is
# hidden the viewer sees the item there (the clip check's DEPTH_M, how far a poke is searched)
COVER_BEHIND_M = 0.025
# a zone still counts as covered with at most this share of its camera-facing face centres exposed in a frame: hiding
# it then opens pinholes onto the item's inside, which the user ruled better than a clip ("a small gap is preferred
# to clipping; a remaining clip is hidden, not exposed")
COVER_MAX_EXPOSED_SHARE = 0.03
# ---- hides_underwear (PM 2026-11-11): an item hides a whole underwear piece while worn when, judged loosely in the
# locomotion clips at the game camera, at least this share of the piece's camera-facing area (each face by its area
# projected on the view) is under the item in every frame, or at bind the piece lies wholly inside the item (every
# vertex enclosed round the vertical: each of ENCLOSE_RAYS horizontal rays meets the item within ENCLOSE_REACH_M) and
# its worst share still reaches HIDE_ENCLOSED_FLOOR (the review: enclosed at bind alone let a piece that shows in
# locomotion through)
HIDE_UNDERWEAR_SHARE = 0.9
HIDE_ENCLOSED_FLOOR = 0.75
ENCLOSE_RAYS = 8
ENCLOSE_REACH_M = 0.5
# ---- integrity
DEGENERATE_AREA_M2 = 1e-10
SEAM_WELD_M = 1e-6            # vertices this close count as one position (UV / zone seams)
SPIKE_RATIO = 3.0            # a vertex further than this x its mean edge length from its neighbours' centre
FRAGMENT_FACES = 25           # a connected piece with fewer faces is a fragment (mesh_audit)
WEIGHT_SUM_TOLERANCE = 1e-5
SEAM_WEIGHT_TOLERANCE = 1e-4  # copies of one vertex at a seam may differ in weight by at most this (hard failure)
STRETCH_RANGE = (0.5, 2.0)    # fitted / source triangle area, over the median ratio (the fit's own scale)
STANDOFF_PERCENTILES = (1, 5, 50, 95, 99)
MM = 1000.0


def cam_dir(facing_deg, pitch_deg):
	"""Unit vector from the model toward the camera; south (180) looks at the bind pose's face."""
	yaw = math.radians(180.0 - facing_deg)
	p = math.radians(pitch_deg)
	back = Vector((0.0, -math.cos(p), math.sin(p)))
	return numpy.array((Matrix.Rotation(-yaw, 4, "Z") @ back)[:])


def cam_up(facing_deg, pitch_deg):
	yaw = math.radians(180.0 - facing_deg)
	p = math.radians(pitch_deg)
	return numpy.array((Matrix.Rotation(-yaw, 4, "Z") @ Vector((0.0, math.sin(p), math.cos(p))))[:])


def game_dirs():
	return {name: cam_dir(f, GAME_PITCH_DEG) for name, f in FACINGS.items()}


def doll_dirs():
	return {DOLL_DIR: cam_dir(DOLL_FACING_DEG, DOLL_PITCH_DEG)}


def clip_frames(action):
	length = scene.clip_length(action)
	frames = list(range(0, length, FRAME_STEP)) or [0]
	if len(frames) > SAMPLES_PER_CLIP:
		frames = [frames[int(i)] for i in numpy.linspace(0, len(frames) - 1, SAMPLES_PER_CLIP)]
	return frames


def tree_of(parts):
	points, faces = [], []
	for X, F in parts:
		base = len(points)
		points.extend(X.tolist())
		faces.extend([tuple(int(i) + base for i in f) for f in F])
	return BVHTree.FromPolygons([Vector(v) for v in points], faces) if faces else None


def visible_dirs(p, scene_tree, dirs):
	out = []
	for name, d in dirs.items():
		if scene_tree.ray_cast(Vector(p + d * VIS_EPS_M), Vector(d), VIS_REACH_M)[0] is None:
			out.append(name)
	return out


# ---------------------------------------------------------------- integrity, stretch, standoff

def integrity(obj, weights=None, joints_used=None):
	"""Counts on the bind-pose mesh: degenerate faces, non-manifold edges (> 2 faces), flipped faces (a manifold
	edge both faces walk the same way), self-intersecting face pairs, spikes, fragments; max influences and the
	worst weight-sum error from the exported weights."""
	mesh = bmesh.new()
	mesh.from_mesh(obj.data)
	mesh.faces.ensure_lookup_table()
	mesh.verts.ensure_lookup_table()
	degenerate = sum(1 for f in mesh.faces if f.calc_area() < DEGENERATE_AREA_M2)
	non_manifold = sum(1 for e in mesh.edges if len(e.link_faces) > 2)
	flipped_edges = 0
	for e in mesh.edges:
		if len(e.link_faces) != 2:
			continue
		a, b = e.verts
		direction = []
		for f in e.link_faces:
			loop = next(l for l in f.loops if l.vert == a)
			direction.append(loop.link_loop_next.vert == b)
		if direction[0] == direction[1]:
			flipped_edges += 1
	spikes = 0
	for v in mesh.verts:
		if not v.link_edges:
			continue
		near = [e.other_vert(v).co for e in v.link_edges]
		centre = sum(near, Vector()) / len(near)
		mean_edge = sum(e.calc_length() for e in v.link_edges) / len(v.link_edges)
		if mean_edge > 0 and (v.co - centre).length > SPIKE_RATIO * mean_edge:
			spikes += 1
	seen = set()
	sizes = []
	for f in mesh.faces:
		if f.index in seen:
			continue
		stack, count = [f], 0
		seen.add(f.index)
		while stack:
			g = stack.pop()
			count += 1
			for e in g.edges:
				for h in e.link_faces:
					if h.index not in seen:
						seen.add(h.index)
						stack.append(h)
		sizes.append(count)
	points = [v.co.copy() for v in mesh.verts]
	faces = [tuple(v.index for v in f.verts) for f in mesh.faces]
	mesh.free()
	self_tree = BVHTree.FromPolygons(points, faces)
	# faces meeting at a seam share a position, not a vertex index: those touching pairs are not crossings
	position_key = [tuple(round(c / SEAM_WELD_M) for c in p) for p in points]
	corners = [{position_key[v] for v in f} for f in faces]
	crossing = 0
	for i, j in self_tree.overlap(self_tree):
		if i < j and not corners[i] & corners[j]:
			crossing += 1
	out = {"faces": len(faces), "degenerate_faces": degenerate, "non_manifold_edges": non_manifold,
		"flipped_edges": flipped_edges, "self_intersections": crossing, "spikes": spikes,
		"fragments": sum(1 for s in sizes if s < FRAGMENT_FACES), "pieces": len(sizes)}
	if weights is not None:
		out["max_influences"] = int((weights > 0).sum(1).max())
		out["max_weight_sum_error"] = float(numpy.abs(weights.sum(1, dtype=numpy.float64) - 1.0).max())
	return out


def seam_weight_difference(positions, joints, weights):
	"""The written vertex arrays: the largest weight difference (any joint) between two vertices at one position (UV
	and zone seams split a vertex; its copies must deform as one or the seam opens)."""
	worst = 0.0
	for members in shape.weld_groups(numpy.asarray(positions, dtype=float), SEAM_WELD_M):
		dense = []
		for i in members:
			row = {}
			for j, w in zip(joints[i], weights[i]):
				if w > 0.0:
					row[int(j)] = row.get(int(j), 0.0) + float(w)
			dense.append(row)
		keys = set().union(*dense)
		for k in keys:
			values = [row.get(k, 0.0) for row in dense]
			worst = max(worst, max(values) - min(values))
	return worst


def repair(obj, orient=True):
	"""Degenerate faces dissolved, every edge shared by more than two faces split (it becomes a seam, which draws the
	same) and, with orient, one outward winding per piece. Returns the counts fixed."""
	mesh = bmesh.new()
	mesh.from_mesh(obj.data)
	before = len(mesh.faces)
	bmesh.ops.dissolve_degenerate(mesh, dist=1e-7, edges=mesh.edges[:])
	dissolved = before - len(mesh.faces)
	# slivers (collinear corners, edges not short) survive the dissolve; with no area they draw nothing
	slivers = [f for f in mesh.faces if f.calc_area() < DEGENERATE_AREA_M2]
	bmesh.ops.delete(mesh, geom=slivers, context="FACES_ONLY")
	dissolved += len(slivers)
	bad = [e for e in mesh.edges if len(e.link_faces) > 2]
	if bad:
		bmesh.ops.split_edges(mesh, edges=bad)
	# one winding per piece, turned outward: for a closed piece the area-weighted n . (c - o) sums to 3x its volume
	# for any point o, so the mesh centre decides it (after a fit the garment is oriented against the skin instead)
	oriented = {"flipped": 0, "conflicts": 0}
	if orient:
		centre = sum((v.co for v in mesh.verts), Vector()) / max(len(mesh.verts), 1)
		oriented = shape.orient_pieces(mesh, lambda c: c - centre)
	mesh.to_mesh(obj.data)
	mesh.free()
	obj.data.update()
	return {"degenerate_dissolved": dissolved, "non_manifold_edges_split": len(bad), "faces_reoriented": oriented["flipped"],
		"orientation_conflicts": oriented["conflicts"]}


def triangle_areas(V, faces):
	out = []
	for f in faces:
		area = 0.0
		for k in range(1, len(f) - 1):
			area += 0.5 * numpy.linalg.norm(numpy.cross(V[f[k]] - V[f[0]], V[f[k + 1]] - V[f[0]]))
		out.append(area)
	return numpy.array(out)


def stretch(source_V, fitted_V, faces):
	"""Per face fitted / source area over the median ratio; counts outside STRETCH_RANGE."""
	a = triangle_areas(source_V, faces)
	b = triangle_areas(fitted_V, faces)
	valid = a > DEGENERATE_AREA_M2
	ratio = b[valid] / a[valid]
	relative = ratio / numpy.median(ratio)
	return {"median_scale": round(float(numpy.median(ratio)), 4),
		"min": round(float(relative.min()), 3), "max": round(float(relative.max()), 3),
		"out_of_range": int(((relative < STRETCH_RANGE[0]) | (relative > STRETCH_RANGE[1])).sum()),
		"faces": int(valid.sum())}


def standoff(item_V, surface_parts):
	"""Bind pose: signed distance of each item vertex to the skin + underwear (mm percentiles, inside count)."""
	surface = tree_of(surface_parts)
	signed = []
	for p in item_V:
		location, normal, _i, distance = surface.find_nearest(Vector(p))
		if location is None:
			continue
		signed.append(distance if (Vector(p) - location).dot(normal) >= 0 else -distance)
	signed = numpy.array(signed) * MM
	return {"mm_percentiles": {str(k): round(float(numpy.percentile(signed, k)), 2) for k in STANDOFF_PERCENTILES},
		"inside": int((signed < 0).sum()), "under_6mm": int((signed < 6.0).sum()), "vertices": int(len(signed))}


# ---------------------------------------------------------------- the scene state per frame

class layer:
	"""One drawn mesh in the check: its object, rank, vertex zones and faces."""

	def __init__(self, obj, rank, kind, held=False, covers=(), covers_doll=()):
		self.obj, self.rank, self.kind, self.held = obj, rank, kind, held
		self.covers_doll = by_group(covers_doll)
		self.name = obj.name
		self.faces = numpy.array([p.vertices[:] for p in obj.data.polygons], dtype=numpy.int64)
		attribute = obj.data.attributes.get(zones.ATTRIBUTE)
		count = len(obj.data.vertices)
		self.zones = numpy.zeros(count, dtype=numpy.int64)
		if attribute is not None:
			values = numpy.empty(count, dtype=numpy.int64)
			attribute.data.foreach_get("value", values)
			self.zones = values
		self.covers = by_group(covers)


def cover_group(clip):
	"""The cover group a clip plays under (the client reads the same split from item_models.json cover_groups)."""
	return COVER_GROUP_LOCOMOTION if clip in COVER_GROUPS[COVER_GROUP_LOCOMOTION] else COVER_GROUP_OTHER


def by_group(covers):
	"""{group: zone set}; a plain list (the old form) means the same zones in every group."""
	if isinstance(covers, dict):
		return {g: set(covers.get(g, ())) for g in COVER_GROUP_NAMES}
	return {g: set(covers) for g in COVER_GROUP_NAMES}


def hidden_vertices(item, layers, doll, clip):
	"""The vertices of item the runtime does not draw: its zone is covered by an outer worn layer, in the cover
	group clip plays under."""
	hidden = set()
	group = cover_group(clip)
	for other in layers:
		if other.rank > item.rank and not other.held:
			hidden |= (other.covers_doll if doll else other.covers)[group]
	if not hidden:
		return numpy.zeros(len(item.zones), dtype=bool)
	return numpy.isin(item.zones, sorted(hidden))


def drawn_faces(item, hidden):
	keep = ~hidden[item.faces].any(1) if len(item.faces) else numpy.zeros(0, dtype=bool)
	return item.faces[keep]


def frame_positions(layers):
	out = {}
	for item in layers:
		X, N, _T = scene.evaluated(item.obj)
		out[item.name] = (X, N)
	return out


def iterate_frames(arm, body_meshes, fist, sides, rig, clips):
	"""For every checked clip and frame: sets the clip, the fist, the hold layer and the doll key; yields
	(clip, frame, doll)."""
	sc = bpy.context.scene
	for clip in clips:
		action = scene.set_action(arm, clip)
		scene.apply_fist(arm, fist, sides)
		grip.set_rig(rig, grip.rig_state(clip))
		doll = clip == scene.DOLL_CLIP
		scene.set_doll_key(body_meshes, 1.0 if doll else 0.0)
		for frame in clip_frames(action):
			sc.frame_set(frame)
			yield clip, frame, doll
	scene.set_doll_key(body_meshes, 0.0)


# ---------------------------------------------------------------- covers

def cover_candidates(body_layers, item):
	"""Bind pose: zones with at least COVER_CANDIDATE_SHARE of their faces under the item along the face normal."""
	X_item = scene.evaluated(item.obj)[0]
	tree = tree_of([(X_item, item.faces)])
	totals, under = {}, {}
	for inner in body_layers:
		X, N, _T = scene.evaluated(inner.obj)
		for f in inner.faces:
			zone = int(inner.zones[f[0]])
			if zone == zones.NO_ZONE:
				continue
			c = X[f].mean(0)
			n = N[f].mean(0)
			n = n / max(numpy.linalg.norm(n), 1e-12)
			totals[zone] = totals.get(zone, 0) + 1
			if tree.ray_cast(Vector(c + n * COVER_EPS_M), Vector(n), COVER_SHELL_M)[0] is not None:
				under[zone] = under.get(zone, 0) + 1
	shares = {z: under.get(z, 0) / n for z, n in totals.items()}
	return sorted(z for z, s in shares.items() if s >= COVER_CANDIDATE_SHARE), shares


def covers_pass(arm, body_meshes, fist, sides, rig, clips, body_layers, item, doll_only):
	"""Zones of the body and underwear fully covered by item in every checked frame of clips: every face centre the
	camera faces is either behind the item or behind other skin, in every direction of that clip's camera(s).
	Every candidate is checked in every frame (no early exit) so a failing zone reports how narrowly it fails.
	Returns (covered zone ids, {zone name: detail})."""
	scene.set_rest(arm)
	chosen, shares = cover_candidates(body_layers, item)
	candidates = set(chosen)
	detail = {z: {"frames": 0, "failed_frames": 0, "worst_share": 0.0, "worst": None, "clips": {}} for z in candidates}
	views = {True: doll_dirs(), False: game_dirs()}
	for clip, frame, doll in iterate_frames(arm, body_meshes, fist, sides, rig, clips):
		if doll_only != doll:
			continue
		alive = candidates
		dirs = views[bool(doll)]
		X_item = scene.evaluated(item.obj)[0]
		item_tree = tree_of([(X_item, item.faces)])
		states = [(inner,) + scene.evaluated(inner.obj)[:2] for inner in body_layers]
		skin_tree = tree_of([(X, inner.faces) for inner, X, _N in states])
		seen, exposed, first = {}, {}, {}
		for inner, X, N in states:
			for f in inner.faces:
				zone = int(inner.zones[f[0]])
				if zone not in alive:
					continue
				c = X[f].mean(0)
				n = N[f].mean(0)
				n = n / max(numpy.linalg.norm(n), 1e-12)
				facing = False
				for name, d in dirs.items():
					if n @ d <= 0.0:
						continue
					facing = True
					start = Vector(c + n * COVER_EPS_M)
					if item_tree.ray_cast(start, Vector(d), VIS_REACH_M)[0] is not None:
						continue
					# a skin point standing a little out through the item: hidden, the item's own surface shows there
					if item_tree.ray_cast(start, Vector(-d), COVER_BEHIND_M)[0] is not None:
						continue
					if skin_tree.ray_cast(start, Vector(d), VIS_REACH_M)[0] is not None:
						continue
					exposed[zone] = exposed.get(zone, 0) + 1
					first.setdefault(zone, (name, inner.name, [round(float(x), 3) for x in scene.to_gltf(arm, c[None])[0]]))
					break
				if facing:
					seen[zone] = seen.get(zone, 0) + 1
		for zone in alive:
			entry = detail[zone]
			count = exposed.get(zone, 0)
			share = count / max(seen.get(zone, 1), 1)
			per_clip = entry["clips"].setdefault(clip, {"frames": 0, "failed_frames": 0, "worst_share": 0.0})
			entry["frames"] += 1
			per_clip["frames"] += 1
			per_clip["worst_share"] = round(max(per_clip["worst_share"], share), 3)
			if share > COVER_MAX_EXPOSED_SHARE:
				entry["failed_frames"] += 1
				per_clip["failed_frames"] += 1
			if share > entry["worst_share"]:
				entry["worst_share"] = round(share, 3)
				entry["worst"] = {"clip": clip, "frame": frame, "dir": first[zone][0], "layer": first[zone][1],
					"first_point_gltf": first[zone][2], "exposed_faces": count, "seen_faces": seen.get(zone, 0)}
	failed = {z for z, e in detail.items() if e["failed_frames"]}
	why = {}
	for zone in sorted(failed):
		entry = detail[zone]
		entry["clips"] = {c: v for c, v in entry["clips"].items() if v["failed_frames"]}
		why[zones.ZONES[zone]] = entry
	why.update({zones.ZONES[z]: "bind-pose share under the item %.2f" % s for z, s in shares.items()
		if z not in candidates and s > 0.0})
	return sorted(candidates - failed), why


def enclosed_share(piece, item):
	"""Bind pose: the share of the piece's vertices enclosed by the item round the vertical (every horizontal ray
	meets it)."""
	X_item = scene.evaluated(item.obj)[0]
	tree = tree_of([(X_item, item.faces)])
	X = scene.evaluated(piece.obj)[0]
	dirs = [Vector((math.cos(a), math.sin(a), 0.0)) for a in numpy.linspace(0.0, 2.0 * math.pi, ENCLOSE_RAYS, endpoint=False)]
	inside = sum(1 for p in X if all(tree.ray_cast(Vector(p), d, ENCLOSE_REACH_M)[0] is not None for d in dirs))
	return inside / max(len(X), 1)


def underwear_hidden(arm, body_meshes, fist, sides, rig, clips, piece, item, skin_layers):
	"""Does item hide the whole underwear piece (see HIDE_UNDERWEAR_SHARE)? Over the clips at the game camera, per frame
	the share of the piece's camera-facing projected area under the item (an item hit along the view ray from the face
	centre, or just behind, or an occluder in front). Returns (hidden, {worst_share, mean_share, worst,
	enclosed_at_bind})."""
	scene.set_rest(arm)
	enclosed = enclosed_share(piece, item)
	dirs = list(game_dirs().values())
	worst, total, frames, where = 1.0, 0.0, 0, None
	for clip, frame, doll in iterate_frames(arm, body_meshes, fist, sides, rig, clips):
		if doll:
			continue
		X_item = scene.evaluated(item.obj)[0]
		item_tree = tree_of([(X_item, item.faces)])
		skin_tree = tree_of([(scene.evaluated(l.obj)[0], l.faces) for l in skin_layers])
		X, N, _T = scene.evaluated(piece.obj)
		seen = exposed = 0.0
		for f in piece.faces:
			c = X[f].mean(0)
			n = N[f].mean(0)
			n = n / max(numpy.linalg.norm(n), 1e-12)
			area = polygon_area(X[f])
			for d in dirs:
				facing = n @ d
				if facing <= 0.0:
					continue
				seen += area * facing
				start = Vector(c + n * COVER_EPS_M)
				if item_tree.ray_cast(start, Vector(d), VIS_REACH_M)[0] is not None:
					continue
				if item_tree.ray_cast(start, Vector(-d), COVER_BEHIND_M)[0] is not None:
					continue
				if skin_tree.ray_cast(start, Vector(d), VIS_REACH_M)[0] is not None:
					continue
				exposed += area * facing
		share = 1.0 - exposed / seen if seen > 0.0 else 1.0
		frames += 1
		total += share
		if share < worst:
			worst, where = share, {"clip": clip, "frame": frame}
	detail = {"worst_share": round(worst, 3), "mean_share": round(total / max(frames, 1), 3), "worst": where,
		"enclosed_at_bind": round(enclosed, 3)}
	return worst >= HIDE_UNDERWEAR_SHARE or (enclosed >= 1.0 and worst >= HIDE_ENCLOSED_FLOOR), detail


def polygon_area(points):
	"""A polygon's area, as a fan from its first corner."""
	total = numpy.zeros(3)
	for k in range(1, len(points) - 1):
		total += numpy.cross(points[k] - points[0], points[k + 1] - points[0])
	return 0.5 * float(numpy.linalg.norm(total))


# ---------------------------------------------------------------- the clip check

def zone_borders(body_layer):
	"""(zones, zones) bool: a zone and itself, and every two zones whose faces meet on the body (the split copies a
	border vertex once per zone, at one position)."""
	count = len(zones.ZONES)
	out = numpy.eye(count, dtype=bool)
	co = numpy.empty(len(body_layer.obj.data.vertices) * 3)
	body_layer.obj.data.vertices.foreach_get("co", co)
	at = {}
	for position, zone in zip(map(tuple, co.reshape(-1, 3).round(6)), body_layer.zones):
		at.setdefault(position, set()).add(int(zone))
	for group in at.values():
		for a in group:
			for b in group:
				out[a, b] = True
	return out


def clip_check(arm, body_meshes, fist, sides, rig, clips, layers, body_layer):
	"""One worn combination: offences per clip, by kind and object, visible only (see the module notes)."""
	body = body_layer.obj
	groups = {g.index: g.name for g in body.vertex_groups}
	dominant = [groups[max(v.groups, key=lambda e: e.weight).group] if v.groups else "" for v in body.data.vertices]
	hold_mask = numpy.array([any(k in d for k in HOLD_KEYS) for d in dominant])
	held = [l for l in layers if l.held]
	worn = [l for l in layers if not l.held]
	near_zones = zone_borders(body_layer)
	per_clip = {}
	worst_depth = 0.0
	soft_inside = {"vertex_frames": 0, "max_depth_mm": 0.0}
	hard_depths = {}
	views = {True: doll_dirs(), False: game_dirs()}
	for clip, frame, doll in iterate_frames(arm, body_meshes, fist, sides, rig, clips):
		dirs = views[bool(doll)]
		tally = per_clip.setdefault(clip, {"frames": 0, "poke": 0, "grip": 0, "through": 0, "by": {}, "poke_zones": {}, "max_depth_mm": 0.0})
		tally["frames"] += 1
		state = frame_positions(layers)
		hidden = {l.name: hidden_vertices(l, layers, doll, clip) for l in layers}
		faces = {l.name: drawn_faces(l, hidden[l.name]) for l in layers}
		scene_tree = tree_of([(state[l.name][0], faces[l.name]) for l in layers])
		X_body, N_body = state[body_layer.name]
		body_tree = tree_of([(X_body, body_layer.faces)])
		offences = []
		for inner in worn:
			# the items' offences: body through underwear belongs to the body export (its own deform check)
			outers = [l for l in worn if l.rank > inner.rank and l.kind not in (BODY_KIND, UNDERWEAR_KIND)]
			if not outers:
				continue
			outer_tree = tree_of([(state[l.name][0], faces[l.name]) for l in outers])
			if outer_tree is None:
				continue
			# the zone of each outer face, in tree order: a poke is an inner point out through the part of the item
			# that covers that zone or one bordering it; a hand resting on the outside of a skirt is not one
			outer_zones = numpy.concatenate([l.zones[faces[l.name][:, 0]] for l in outers])
			X_outer = numpy.concatenate([state[l.name][0] for l in outers])
			low, high = X_outer.min(0) - DEPTH_M, X_outer.max(0) + DEPTH_M
			X, N = state[inner.name]
			near = numpy.all((X > low) & (X < high), axis=1) & ~hidden[inner.name]
			for i in numpy.nonzero(near)[0]:
				v = Vector(X[i])
				if inner is body_layer:
					d = Vector(N[i])
				else:
					location, normal, _f, distance = body_tree.find_nearest(v)
					if location is None:
						continue
					d = (v - location).normalized() if (v - location).dot(normal) > 0 and distance > 1e-4 else normal
				hit = outer_tree.ray_cast(v - d * DEPTH_M, d, DEPTH_M + COVER_M)
				if hit[0] is None:
					continue
				depth = DEPTH_M - hit[3]
				if depth < POKE_MIN_M or not near_zones[int(inner.zones[i]), int(outer_zones[hit[2]])]:
					continue
				seen = visible_dirs(X[i], scene_tree, dirs)
				if seen:
					offences.append(("poke", inner.name + ">" + "+".join(l.name for l in outers), depth, seen))
					zone = zones.ZONES[int(inner.zones[i])]
					tally["poke_zones"][zone] = tally["poke_zones"].get(zone, 0) + 1
					# where, for finding them (a few per zone and clip, glTF space, mm deep)
					where = tally.setdefault("poke_where", {}).setdefault(zone, [])
					if len(where) < POKE_WHERE_KEPT:
						where.append([round(float(x), 3) for x in scene.to_gltf(arm, X[i][None])[0]] + [round(depth * MM, 1)])
		for item in held:
			X_item = state[item.name][0]
			item_tree = tree_of([(X_item, item.faces)])
			low, high = X_item.min(0) - BOUNDS_MARGIN_M, X_item.max(0) + BOUNDS_MARGIN_M
			near = hold_mask & ~hidden[body_layer.name] & numpy.all((X_body > low) & (X_body < high), axis=1)
			for i in numpy.nonzero(near)[0]:
				location, normal, _f, distance = item_tree.find_nearest(Vector(X_body[i]))
				if location is None or distance > INSIDE_MAX_M:
					continue
				if (Vector(X_body[i]) - location).dot(normal) < 0 and distance > POKE_MIN_M:
					seen = visible_dirs(numpy.array(location[:]), scene_tree, dirs)
					if seen:
						offences.append(("grip", item.name, distance, seen))
			low, high = X_body.min(0), X_body.max(0)
			for i in numpy.nonzero(numpy.all((X_item > low) & (X_item < high), axis=1))[0][::THROUGH_STEP]:
				location, normal, face, distance = body_tree.find_nearest(Vector(X_item[i]))
				if location is None or distance > THROUGH_MAX_M or distance < POKE_MIN_M:
					continue
				if (Vector(X_item[i]) - location).dot(normal) >= 0:
					continue
				if all(hold_mask[j] for j in body_layer.faces[face]):
					continue
				seen = visible_dirs(numpy.array(location[:]), scene_tree, dirs)
				if seen:
					offences.append(("through", item.name, distance, seen))
		for item in worn:
			if item is body_layer or item.kind not in ("soft", "hybrid", "cloth"):
				continue
			for p in state[item.name][0]:
				location, normal, _f, distance = body_tree.find_nearest(Vector(p))
				if location is not None and distance < THROUGH_MAX_M and (Vector(p) - location).dot(normal) < 0:
					soft_inside["vertex_frames"] += 1
					soft_inside["max_depth_mm"] = max(soft_inside["max_depth_mm"], round(distance * MM, 1))
		for kind, who, depth, seen in offences:
			tally[kind] += 1
			if kind == "poke" and clip in HARD_ZERO_CLIPS:
				bucket = next(("<%d" % b for b in DEPTH_BUCKETS_MM if depth * MM < b), ">=%d" % DEPTH_BUCKETS_MM[-1])
				hard_depths[bucket] = hard_depths.get(bucket, 0) + 1
			key = kind + ":" + who
			tally["by"][key] = tally["by"].get(key, 0) + 1
			tally["max_depth_mm"] = max(tally["max_depth_mm"], round(depth * MM, 1))
			worst_depth = max(worst_depth, depth)
	totals = {k: sum(c[k] for c in per_clip.values()) for k in ("poke", "grip", "through")}
	hard = sum(per_clip[c]["poke"] for c in HARD_ZERO_CLIPS if c in per_clip)
	return {"clips": per_clip, "totals": totals, "hard_zero_pokes": hard, "hard_zero_poke_depths": hard_depths,
		"soft_inside_body": soft_inside,
		"worst_depth_mm": round(worst_depth * MM, 1)}


# ---------------------------------------------------------------- the held blade's direction

def blade_margin(clip, down_deg, toward, away):
	"""How far one frame's blade direction clears the blade rule (negative = fails): screen shares in share units,
	the angle below horizontal (BLADE_DOWN_CLIPS only) in units of 90 deg."""
	margin = min(toward - BLADE_MIN_SCREEN_SHARE, away - BLADE_MIN_AWAY_SHARE)
	if clip in BLADE_DOWN_CLIPS:
		margin = min(margin, (down_deg - BLADE_MIN_DOWN_DEG) / 90.0, (BLADE_MAX_DOWN_DEG - down_deg) / 90.0)
	return margin


def blade_check(arm, body_meshes, fist, sides, rig, clips, item_obj, hand_bone):
	"""Per clip: the held item's pommel-to-tip direction in every checked frame, as the angle below horizontal and the
	shortest on-screen share of its length over the game cameras it points toward / away from (1 = side on, 0 =
	end on). An idle clip (BLADE_IDLE_CLIPS) fails below BLADE_MIN_DOWN_DEG, BLADE_MIN_SCREEN_SHARE or
	BLADE_MIN_AWAY_SHARE (PM 2026-11-11: the idle blade hung level and vanished facing south)."""
	scene.set_rest(arm)
	bpy.context.view_layer.update()
	X = scene.evaluated(item_obj)[0]
	centre = X.mean(0)
	axis = numpy.linalg.svd(X - centre, full_matrices=False)[2][0]
	along = (X - centre) @ axis
	ends = [int(along.argmax()), int(along.argmin())]
	hand = numpy.array(arm.pose.bones[hand_bone].head[:])
	tip, base = sorted(ends, key=lambda i: -numpy.linalg.norm(X[i] - hand))
	cams = [cam_dir(f, GAME_PITCH_DEG) for f in FACINGS.values()]
	out = {"clips": {}, "failures": []}
	for clip, frame, doll in iterate_frames(arm, body_meshes, fist, sides, rig, clips):
		if doll:
			continue
		Y = scene.evaluated(item_obj)[0]
		d = Y[tip] - Y[base]
		d = d / numpy.linalg.norm(d)
		down = float(numpy.degrees(numpy.arcsin(numpy.clip(-d[2], -1.0, 1.0))))
		toward = min((float(numpy.sqrt(max(0.0, 1.0 - (d @ c) ** 2))) for c in cams if d @ c > 0.0), default=1.0)
		away = min((float(numpy.sqrt(max(0.0, 1.0 - (d @ c) ** 2))) for c in cams if d @ c <= 0.0), default=1.0)
		row = out["clips"].setdefault(clip, {"down_deg": [180.0, -180.0], "min_share_toward": 1.0, "min_share_away": 1.0})
		row["down_deg"] = [round(min(row["down_deg"][0], down), 1), round(max(row["down_deg"][1], down), 1)]
		row["min_share_toward"] = round(min(row["min_share_toward"], toward), 3)
		row["min_share_away"] = round(min(row["min_share_away"], away), 3)
		bad = blade_margin(clip, down, toward, away) < 0.0
		if clip in BLADE_IDLE_CLIPS and bad:
			out["failed_frames"] = out.get("failed_frames", 0) + 1
			if len(out["failures"]) < 8:
				out["failures"].append([clip, frame, round(down, 1), round(toward, 3), round(away, 3)])
	return out


# ---------------------------------------------------------------- cell extent

def cell_extent(arm, body_meshes, fist, sides, rig, clips, layers, body_layer, px_per_metre):
	"""Every checked frame and direction: the item vertices projected into the model cell (world px, the feet at
	CELL_ANCHOR) at the game camera, and into the doll's cell for the doll pose. Counts (layer, frame, direction)
	views where a worn item leaves the cell, with the worst overhang; the body and the underwear are counted apart
	(they are the base model, not the item under test)."""
	result = {"item_views_outside": 0, "worst_overhang_px": 0.0, "where": [], "body_views_outside": 0,
		"underwear_views_outside": 0}
	doll_ppm = None
	for clip, frame, doll in iterate_frames(arm, body_meshes, fist, sides, rig, clips):
		if doll:
			facings = {DOLL_DIR: (DOLL_FACING_DEG, DOLL_PITCH_DEG)}
		else:
			facings = {name: (f, GAME_PITCH_DEG) for name, f in FACINGS.items()}
		state = {l.name: scene.evaluated(l.obj)[0] for l in layers}
		for name, (facing, pitch) in facings.items():
			back = cam_dir(facing, pitch)
			up = cam_up(facing, pitch)
			right = -numpy.cross(back, up)
			ppm = px_per_metre
			if doll:
				if doll_ppm is None:
					span = state[body_layer.name] @ up
					doll_ppm = DOLL_ART_SPAN_PX / (span.max() - span.min()) / DOLL_ART_PX_PER_CELL_UNIT
				ppm = doll_ppm
			for l in layers:
				X = state[l.name]
				px = CELL_ANCHOR[0] + (X @ right) * ppm
				py = CELL_ANCHOR[1] - (X @ up) * ppm
				over = max(float(-px.min()), float(px.max() - CELL_WIDTH), float(-py.min()), float(py.max() - CELL_HEIGHT), 0.0)
				if over <= 0.0:
					continue
				# every skin layer (the body, and the skin under hidden underwear) is the base model, not an item
				if l.kind == BODY_KIND:
					result["body_views_outside"] += 1
					continue
				if l.kind == UNDERWEAR_KIND:
					result["underwear_views_outside"] += 1
					continue
				result["item_views_outside"] += 1
				result["worst_overhang_px"] = max(result["worst_overhang_px"], round(over, 1))
				if len(result["where"]) < 8:
					result["where"].append([l.name, clip, frame, name, round(over, 1)])
	result["doll_px_per_metre"] = round(doll_ppm, 3) if doll_ppm else None
	return result


# ---------------------------------------------------------------- the ratchet

def flatten(tree, prefix=""):
	out = {}
	for key, value in tree.items():
		path = prefix + "/" + key if prefix else key
		if isinstance(value, dict):
			out.update(flatten(value, path))
		elif isinstance(value, (int, float)) and not isinstance(value, bool):
			out[path] = value
	return out


def ratchet(counts, baseline):
	"""Every count against its baseline: a rise fails. Returns (failures, new keys)."""
	failures, new = [], []
	for key, value in sorted(flatten(counts).items()):
		if key not in baseline:
			new.append(key)
		elif value > baseline[key]:
			failures.append("%s rose %s -> %s" % (key, baseline[key], value))
	return failures, new
