"""One item onto one body: a rigid piece in a hand, or a soft garment conformed to the skin with the body's weights.

The fit happens in a fit pose (the arms swung down to match how the garments were generated); finish() turns the
fitted shape back into the bind pose through each vertex's own skin matrices, so the item is skinned like the body.
"""

import os

import bmesh
import bpy
import numpy
from mathutils import Vector
from mathutils.bvhtree import BVHTree

from . import gate, grip, scene, shape, writer, zones

# soft garment standoff off the skin and the underwear (user, 2026-11-11: a small gap is preferred to clipping):
# mail sits at offset + keep x its own relief, the relief capped at fold, i.e. 8-10 mm
MAIL_OFFSET_M = 0.008
MAIL_KEEP = 0.15
MAIL_FOLD_M = 0.015
MAIL_CLEAR_M = 0.004          # every other body part (hands at the cuffs, the neck) is cleared by this much
# refinement: split edges whose middle comes nearer the skin than this (half the standoff), at most this many rounds,
# never an edge already shorter than REFINE_MIN_EDGE_M
REFINE_GAP_M = 0.005
REFINE_ROUNDS = 4
REFINE_MIN_EDGE_M = 0.006
REFINE_WELD_M = 1e-7          # degenerate faces dissolved before each split round
BEYOND_START_M = 0.0005      # the cloth search starts this far off the skin ...
BEYOND_REACH_M = 0.05        # ... and looks this far out
UNDER_CLOTH_REACH_M = 0.05   # skin with underwear this close over it is not a conform target
BRIDGE_FADE_M = 0.08         # the wrap fades out over this height down to the crotch
BLADE_SEARCH_DIRECTIONS = 2000  # hand-space directions tried for the baked idle blade (about 4.5 deg apart)
BLADE_SEARCH_MARGIN = 0.03      # ... and the margin a direction keeps over the gate's blade rule in its worst frame
WIDTH_RAMP_M = 0.005            # the blade's width scale eases in over this length past the grip slab
BLADE_CELL_SLACK_DEG = 15.0    # how much further from the wish a direction may be to keep the tip in the cell
CLOTH_WEIGHT_REACH_M = 0.005  # underwear up to this far past a garment vertex still counts as under it
CUFF_BACK_M = 0.0             # the sleeve ends at the wrist joint (PM 2026-11-11: no short cuffs; the band keeps the hand out)
CUFF_LENGTH_M = 0.08          # the cuff: the last this much of a sleeve before the wrist ...
CUFF_RADIUS_M = 0.06         # ... within this of the forearm's axis (a wrist is ~3 cm across, plus the standoff)
SOURCE_ATTRIBUTE = "source_co"   # each vertex's source position, carried through cuts and splits for the stretch
WRAP_MARGIN = 1.0
WRAP_SMOOTH_STEPS = 4
WRAP_SMOOTH_FACTOR = 0.5
SKIRT_SMOOTH_STEPS = 12      # extra relaxing rounds below the hips (the folds of the robe's excess)
TUBE_ALPHA = 0.5             # skirt vertices wrapped less than this are the free tube, cleared radially ...
RADIAL_STEP_M = 0.002        # ... in steps of this ...
RADIAL_REACH_M = 0.12        # ... up to this far
# the free skirt is rebuilt as a clean hanging tube: per height the convex hull of the hips, legs and briefs seen from
# the hips axis, never narrower than the height above it (mail hangs; it does not tuck in between the legs)
TUBE_LEVEL_M = 0.01           # hull heights this far apart ...
TUBE_ANGLES = 72              # ... each sampled at this many angles round the axis (5 deg)
TUBE_FAR_M = 0.5              # the hull rays start this far out from the axis
TUBE_BODY_KEYS = ("Leg", "Hips")
# the source shell's inner wall below the crotch band is cut (drop_inner_wall)
INNER_WALL_DOT = 0.3          # a skirt face turned to the axis by more than this (cosine) ...
INNER_WALL_START_M = 0.0005   # ... with the garment again within reach straight outside it ...
INNER_WALL_REACH_M = 0.05     # ... is the source shell's inner wall
# the panel behind a front split (add_skirt_panel)
PANEL_HALF_DEG = 40.0         # it spans this far either side of straight ahead ...
PANEL_COLUMNS = 16            # ... in this many columns ...
PANEL_ROW_M = 0.02            # ... and rows this tall ...
PANEL_INSET_M = 0.003         # ... this far inside the skirt (it draws only through the split) ...
PANEL_ABOVE_CROTCH_M = 0.10   # ... from the hem up to this far above the crotch
PANEL_MIN_SPLIT_DEG = 15.0    # a front split is a gap in the skirt at least this wide round the axis ...
PANEL_SPLIT_LEVELS = 3        # ... in at least this many hull heights
# folded faces (untangle)
UNTANGLE_REACH_M = 0.06       # a face this near the skin and turned toward it is folded ...
UNTANGLE_DOT = 0.2            # ... by more than this (cosine) ...
SLEEVE_BAND_M = 0.016         # ... (a face this near the arm skin is a sleeve: its inside faces the torso by right)
UNTANGLE_STEPS = 3            # ... relaxed this many steps a round ...
UNTANGLE_ROUNDS = 8           # ... at most this many rounds
UNTANGLE_RING = 0.5           # the one-ring round a fold relaxes this much as fast as the fold itself
# garment weights
WEIGHT_SMOOTH_STEPS = 4       # rounds of relaxing the garment weights over its edges
SEAM_WELD_M = 1e-5            # vertices this close are one position (UV / zone seams) and share their weights:
                              # 10x the gate's 1e-6, since the bind pose moves near pairs closer (measured
                              # 2026-11-11: a sleeve pair 0.49 um apart at bind kept a 1.0e-4 weight difference)
# pinholes (fill_pinholes)
PINHOLE_MAX_SIDES = 12        # a boundary loop of at most this many edges ...
PINHOLE_MAX_PERIMETER_M = 0.02  # ... and at most this far round is a pinhole and filled
# webs between the sleeve and the body (cut_webbing)
WEB_LIMB_KEYS = ("ForeArm", "Hand")            # a face from these bones' skin ...
WEB_ARM_KEYS = ("Shoulder", "Arm", "Hand")     # ... to any bone outside the arm chain is a web
WEB_MIN_PIECE_FACES = 40      # a loose piece smaller than this left after the web cut is removed with it
# the hauberk reaches mid-thigh and covers the groin over the leggings' waist (user: no gap at the groin)
HAUBERK_DROP_M = 0.30
TOP_ABOVE_SHOULDER_M = 0.06
TORSO_KEYS = ("Spine", "Hips", "Shoulder", "Neck")
# sleeves: the fit pose's arm angle is searched over this range (deg below horizontal) for the most arm skin inside
# the placed garment's sleeves (the prototype's per-item arm angle fix)
SLEEVE_ANGLES_DEG = range(30, 86, 5)
SLEEVE_RAY_M = 0.03
SLEEVE_RAY_START_M = 0.001
SLEEVE_SAMPLE_STEP = 2
SLEEVE_BONES = {"short": ("LeftArm", "RightArm"), "long": ("LeftArm", "RightArm", "LeftForeArm", "RightForeArm")}
SLEEVE_PARTS = (("upper_arm", ("LeftArm", "RightArm")), ("forearm", ("LeftForeArm", "RightForeArm")))
SLEEVE_MIN_COVER = 0.6       # a sleeve covers at least this share of the arm skin it is meant to cover


class body_context:
	"""The body sampled once per fit-pose arm angle: positions, triangles, weights, underwear and skin matrices."""

	def __init__(self, arm, body, meshes, fist, sides):
		self.arm, self.body, self.meshes, self.fist, self.sides = arm, body, meshes, fist, sides
		self.cache = {}

	def pose(self, degrees=scene.FIT_ARM_DOWN_DEG):
		scene.set_fit_pose(self.arm, degrees)
		scene.apply_fist(self.arm, self.fist, self.sides)
		bpy.context.view_layer.update()
		if degrees not in self.cache:
			P, T, W, names = scene.body_state(self.arm, self.body)
			under = {"top": [], "bottom": []}
			for name, o in self.meshes.items():
				if name.startswith(scene.UNDERWEAR_PREFIX):
					Pu, _n, Tu = scene.evaluated(o)
					under["top" if "top" in name else "bottom"].append((Pu, Tu, scene.weight_matrix(o, names)))
			self.cache[degrees] = {"P": P, "T": T, "W": W, "names": names, "under": under,
				"S": scene.skin_matrices(self.arm, names), "degrees": degrees}
		return self.cache[degrees]


def import_obj(path, name):
	before = set(bpy.data.objects)
	bpy.ops.wm.obj_import(filepath=path)
	obj = next(o for o in bpy.data.objects if o not in before)
	bpy.ops.object.select_all(action="DESELECT")
	obj.select_set(True)
	bpy.context.view_layer.objects.active = obj
	bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
	obj.name = name
	obj.data.name = name
	return obj


def store_source(obj):
	"""Each vertex's source position as a point attribute: cuts keep it, edge splits interpolate it."""
	attribute = obj.data.attributes.new(SOURCE_ATTRIBUTE, "FLOAT_VECTOR", "POINT")
	attribute.data.foreach_set("vector", shape.get_V(obj).reshape(-1))


def source_positions(obj):
	attribute = obj.data.attributes[SOURCE_ATTRIBUTE]
	out = numpy.empty(len(obj.data.vertices) * 3)
	attribute.data.foreach_get("vector", out)
	return out.reshape(-1, 3)


def fit_hand(obj, arm, ctx, side, grip_points, blade_local=None, width_scale=1.0):
	"""A rigid weapon: the handle centred and thinned, its axis along the closed hand's grip axis, weight 1.0 on the
	hand. blade_local (a unit vector in the hand bone's space) turns the blade about the grip centre to point there
	(the idle hang: the client has no hold layer, so the blade's angle to the hand is baked); width_scale widens the
	blade side across its axis (the handle keeps the hand's fit)."""
	V = shape.get_V(obj)
	c, g, f, _n = grip.grip_frame(arm, side, grip_points)
	V, radius, info = grip.prep_handle(V, centre_short_grip=side == "Right")
	blade_sign = 1.0 if V[:, 2].max() >= -V[:, 2].min() else -1.0
	if width_scale != 1.0:
		# eased in over WIDTH_RAMP_M past the grip slab: a step there sheared the faces across it
		t = numpy.clip((V[:, 2] * blade_sign - grip.GRIP_SLAB_HALF_M) / WIDTH_RAMP_M, 0.0, 1.0)
		ease = t * t * (3.0 - 2.0 * t)
		V[:, :2] *= (1.0 + (width_scale - 1.0) * ease)[:, None]
		info["blade_width_scale"] = width_scale
	V = grip.place_rigid(V, c, f, numpy.cross(g, f), g)
	if blade_local is not None:
		hand = numpy.array(arm.pose.bones[scene.BONE + side + "Hand"].matrix)[:3, :3]
		want = hand @ numpy.array(blade_local, float)
		turn = rotation_between(g * blade_sign, want / numpy.linalg.norm(want))
		V = (V - c) @ turn.T + c
		info["blade_turn_deg"] = round(float(numpy.degrees(numpy.arccos(numpy.clip((numpy.trace(turn) - 1) / 2, -1, 1)))), 1)
	info["blade_sign"] = blade_sign
	W = numpy.zeros((len(V), len(ctx["names"])))
	W[:, ctx["names"].index(scene.BONE + side + "Hand")] = 1.0
	info["grip_r_m"] = round(radius, 4)
	return V, W, info


def rotation_between(a, b):
	"""The smallest rotation matrix taking unit vector a onto unit vector b (Rodrigues)."""
	axis = numpy.cross(a, b)
	s = numpy.linalg.norm(axis)
	c = float(a @ b)
	if s < 1e-9:
		if c > 0:
			return numpy.eye(3)
		# anti-parallel: a half turn about any axis perpendicular to a (-I would mirror the mesh, not turn it)
		helper = numpy.array([1.0, 0.0, 0.0]) if abs(a[0]) < 0.9 else numpy.array([0.0, 1.0, 0.0])
		k = numpy.cross(a, helper)
		k = k / numpy.linalg.norm(k)
		return 2.0 * numpy.outer(k, k) - numpy.eye(3)
	k = axis / s
	K = numpy.array([[0, -k[2], k[1]], [k[2], 0, -k[0]], [-k[1], k[0], 0]])
	return numpy.eye(3) + s * K + (1 - c) * (K @ K)


def hand_matrices(arm, side, clips):
	"""{clip: [hand bone matrix (4x4, armature space)]} over the gate's sampled frames."""
	out = {}
	for clip in clips:
		action = scene.set_action(arm, clip)
		rows = []
		for frame in gate.clip_frames(action):
			bpy.context.scene.frame_set(frame)
			rows.append(numpy.array(arm.pose.bones[scene.BONE + side + "Hand"].matrix))
		out[clip] = rows
	return out


def cell_margins(matrices, grip_point, reach_m, U, px_per_metre):
	"""Per candidate direction (rows of U, hand space): the worst margin (cell widths) by which the blade tip stays
	inside the model cell over every frame and game camera (negative = it leaves the cell)."""
	worst = numpy.full(len(U), numpy.inf)
	views = [(gate.cam_dir(f, gate.GAME_PITCH_DEG), gate.cam_up(f, gate.GAME_PITCH_DEG)) for f in gate.FACINGS.values()]
	for M in matrices:
		centre = (M @ numpy.append(grip_point, 1.0))[:3]
		tips = centre + reach_m * (U @ M[:3, :3].T)
		for back, up in views:
			right = -numpy.cross(back, up)
			px = gate.CELL_ANCHOR[0] + (tips @ right) * px_per_metre
			py = gate.CELL_ANCHOR[1] - (tips @ up) * px_per_metre
			inside = numpy.minimum.reduce([px, gate.CELL_WIDTH - px, py, gate.CELL_HEIGHT - py]) / gate.CELL_WIDTH
			worst = numpy.minimum(worst, inside)
	return worst


def screen_shares(d, cams):
	"""(shortest on-screen share over the cameras the direction points toward, ... over those it points away from)."""
	toward = [float(numpy.sqrt(max(0.0, 1.0 - (d @ c) ** 2))) for c in cams if d @ c > 0.0]
	away = [float(numpy.sqrt(max(0.0, 1.0 - (d @ c) ** 2))) for c in cams if d @ c <= 0.0]
	return min(toward, default=1.0), min(away, default=1.0)


def blade_direction_local(arm, side, spec, grip_point, reach_m, px_per_metre, all_clips):
	"""The hand-space blade direction (the client has no hold layer, so it is baked). The wish: at frame 0 of
	spec["clip"] the blade hangs spec["down_deg"] below horizontal, forward, turned spec["out_deg"] to the hand's side
	(PM 2026-11-11: angled down and forward like the 1999 idle sprite). The search keeps, of the directions that pass
	the gate's blade rule in every sampled frame of the idle clips, the one nearest the wish; with none passing, the
	one whose worst frame is best. The tip must also stay inside the model cell in every sampled frame of every
	clip but the doll pose (the gate's cell rule; the blade hung out of it lying in dying). Returns (direction, report)."""
	clips = list(gate.BLADE_IDLE_CLIPS)
	missing = [k for k in ("clip", "down_deg", "out_deg") if k not in spec]
	if missing or spec.get("clip") not in clips:
		raise ValueError("idle_blade %s: needs clip (one of %s), down_deg and out_deg; missing %s" % (spec, clips, missing))
	matrices = hand_matrices(arm, side, [c for c in all_clips if c != scene.DOLL_CLIP])
	rotations = {clip: [M[:3, :3] for M in matrices[clip]] for clip in clips}
	wish_hand = rotations[spec["clip"]][0]
	outward = numpy.array([-1.0 if side == "Right" else 1.0, 0.0, 0.0])
	forward = numpy.array([0.0, -1.0, 0.0])
	down = numpy.array([0.0, 0.0, -1.0])
	a, o = numpy.radians(spec["down_deg"]), numpy.radians(spec["out_deg"])
	wish = wish_hand.T @ (numpy.cos(a) * (numpy.cos(o) * forward + numpy.sin(o) * outward) + numpy.sin(a) * down)
	cams = [gate.cam_dir(f, gate.GAME_PITCH_DEG) for f in gate.FACINGS.values()]
	golden = numpy.pi * (3.0 - numpy.sqrt(5.0))
	k = numpy.arange(BLADE_SEARCH_DIRECTIONS)
	zc = 1.0 - 2.0 * (k + 0.5) / BLADE_SEARCH_DIRECTIONS
	rc = numpy.sqrt(1.0 - zc ** 2)
	candidates = numpy.concatenate([[wish], numpy.stack([rc * numpy.cos(golden * k), rc * numpy.sin(golden * k), zc], 1)])
	frames = [(clip, R) for clip in clips for R in rotations[clip]]
	cell = cell_margins([M for rows in matrices.values() for M in rows], grip_point, reach_m, candidates, px_per_metre)
	# the idle look comes first (the PM's report): of the directions passing the blade rule, the nearest the wish that
	# also stays in the cell when one is within BLADE_CELL_SLACK_DEG of the nearest overall, else the nearest overall
	# (measured 2026-11-11: holding the cell in dying forced the idle blade ~75 deg off the wish, out sideways)
	rows = []
	for u, worst_cell in zip(candidates, cell):
		worst = 1.0
		for clip, R in frames:
			d = R @ u
			down_deg = float(numpy.degrees(numpy.arcsin(numpy.clip(-d[2], -1.0, 1.0))))
			toward, away = screen_shares(d, cams)
			worst = min(worst, gate.blade_margin(clip, down_deg, toward, away))
		distance = float(numpy.degrees(numpy.arccos(numpy.clip(u @ wish, -1.0, 1.0))))
		rows.append((distance, u, worst, float(worst_cell)))
	idle_ok = [r for r in rows if r[2] >= BLADE_SEARCH_MARGIN]
	if idle_ok:
		nearest = min(idle_ok, key=lambda r: r[0])
		both_ok = [r for r in idle_ok if r[3] >= 0.0 and r[0] <= nearest[0] + BLADE_CELL_SLACK_DEG]
		chosen = min(both_ok, key=lambda r: r[0]) if both_ok else nearest
	else:
		chosen = max(rows, key=lambda r: r[2])
	# what the wish became at the wish frame, in the same terms (down below horizontal, out to the hand's side)
	d = wish_hand @ chosen[1]
	got_down = float(numpy.degrees(numpy.arcsin(numpy.clip(-d[2], -1.0, 1.0))))
	got_out = float(numpy.degrees(numpy.arctan2(d @ outward, d @ forward)))
	return chosen[1], {"degrees_from_wish": round(chosen[0], 1), "achieved_down_deg": round(got_down, 1),
		"achieved_out_deg": round(got_out, 1), "blade_margin": round(chosen[2], 3),
		"cell_margin_widths": round(chosen[3], 3), "passes_blade": bool(idle_ok), "passes_cell": chosen[3] >= 0.0}


def hauberk_region(ctx, arm):
	W, names, P = ctx["W"], ctx["names"], ctx["P"]
	mask = shape.region_mask(W, names, TORSO_KEYS + ("Arm", "UpLeg"), exclude=("Hand", "Leg")) | shape.region_mask(W, names, ("UpLeg",))
	hips_z = scene.bone_head(arm, scene.BONE + "Hips")[2]
	shoulder_z = scene.bone_head(arm, scene.BONE + "LeftArm")[2]
	return mask, hips_z - HAUBERK_DROP_M, shoulder_z + TOP_ABOVE_SHOULDER_M


def place_wrap(obj, arm, ctx):
	mask, z0, z1 = hauberk_region(ctx, arm)
	low, high = shape.region_box(ctx["P"], mask, z0, z1, WRAP_MARGIN)
	V, scale = shape.box_fit(shape.get_V(obj), low, high)
	return V, scale, mask


def outward_wound(points, tris, skin):
	"""tris re-wound so each normal points away from the skin (the underwear meshes have ~11% of their faces wound
	inward, measured 2026-11-11, and a push along an inward normal drives the garment into the body)."""
	out = tris.copy()
	for k, t in enumerate(tris):
		a, b, c = points[t[0]], points[t[1]], points[t[2]]
		normal = Vector(numpy.cross(b - a, c - a))
		_location, skin_normal, _i, _d = skin.find_nearest(Vector((a + b + c) / 3))
		if skin_normal is not None and normal.dot(skin_normal) < 0:
			out[k] = (t[0], t[2], t[1])
	return out


def fit_wrap(obj, arm, ctx):
	"""A soft upper-body garment: box-fitted to the torso and arms, conformed 8-10 mm off the skin and the underwear,
	smoothed, pushed clear, and weighted from the nearest body triangle."""
	V, scale, mask = place_wrap(obj, arm, ctx)
	shape.set_V(obj, V)
	trimmed = trim_cuffs(obj, arm, V)
	P, T, W = ctx["P"], ctx["T"], ctx["W"]
	crotch_z = crotch_height(P)
	axis_xy = scene.bone_head(arm, scene.BONE + "Hips")[:2]
	inner_cut = drop_inner_wall(obj, axis_xy, crotch_z + BRIDGE_FADE_M)
	V = shape.get_V(obj)
	placed = V.copy()
	whole_skin = shape.tree(P, T)
	under_parts = ctx["under"]["top"] + ctx["under"]["bottom"]
	extra = [(Pu, outward_wound(Pu, Tu, whole_skin)) for Pu, Tu, _Wu in under_parts]
	under_tree = shape.combined_tree(extra) if extra else None
	region = T[mask[T].any(1)]
	if under_tree is not None:
		region = region[~skin_under_cloth(P, region, under_tree)]
	surface = shape.combined_tree([(P, region)] + extra)
	near = shape.neighbours(obj.data)
	# below the crotch the skirt keeps its own tube (pushed clear of the thighs below) instead of wrapping each leg,
	# so it bridges the groin (user: no gap at the groin)
	alpha = numpy.clip((V[:, 2] - crotch_z) / BRIDGE_FADE_M, 0.0, 1.0)
	shape.wrap(V, surface, alpha, MAIL_OFFSET_M, MAIL_KEEP, MAIL_FOLD_M)
	shape.smooth_positions(V, near, WRAP_SMOOTH_STEPS, WRAP_SMOOTH_FACTOR)
	# the free skirt is cleared of the legs by moving straight out from the body's axis: a push along each leg's own
	# normal folded the tube back over itself along the hem (measured 2026-11-11, back faces turned to the camera)
	tube = numpy.nonzero(alpha < TUBE_ALPHA)[0]
	clearance = shape.combined_tree([(P, T[shape.region_mask(W, ctx["names"], TUBE_BODY_KEYS)[T].any(1)])] + extra)
	hung, tube_table = hang_tube(V, placed, tube, 1.0 - alpha[tube] / TUBE_ALPHA, clearance, axis_xy, MAIL_OFFSET_M,
		scene.bone_head(arm, scene.BONE + "Hips")[2])
	radial = push_radial(V, tube, surface, axis_xy, MAIL_OFFSET_M)
	pushed = shape.push_out(V, surface, MAIL_OFFSET_M)
	beyond = push_beyond(V, whole_skin, under_tree, MAIL_OFFSET_M) if under_tree else 0
	# the skirt below the hips relaxed further, then pushed clear again: the box-fitted robe's excess crumpled into
	# folds there (measured 2026-11-11: back faces turned to the camera along the hem, a ragged look)
	skirt = V[:, 2] < scene.bone_head(arm, scene.BONE + "Hips")[2]
	before = V.copy()
	shape.smooth_positions(V, near, SKIRT_SMOOTH_STEPS, WRAP_SMOOTH_FACTOR)
	V[~skirt] = before[~skirt]
	shape.push_out(V, surface, MAIL_OFFSET_M)
	if under_tree:
		push_beyond(V, whole_skin, under_tree, MAIL_OFFSET_M)
	# the cuffs and the neck: clear of every body part the wrap region leaves out (the hands, the neck), less far
	everything = shape.combined_tree([(P, T)] + extra)
	cleared = shape.push_out(V, everything, MAIL_CLEAR_M)
	# the cuffs reach the wrist: the hand is held out of them by the garment's band, not by a shorter sleeve
	# (only the cuffs: in the fit pose the hands hang by the skirt, and pushing the skirt off them dented it into the
	# underwear, measured 2026-11-11)
	hands, _hand_tris = shape.tree_of(P, T, shape.region_mask(W, ctx["names"], ("Hand",)))
	cuff = cuff_vertices(arm, V)
	V_cuff = V[cuff]
	cuffs = shape.push_out(V_cuff, hands, MAIL_OFFSET_M)
	V[cuff] = V_cuff
	V, refined = refine(obj, V, surface, everything, whole_skin, under_tree)
	pinholes = fill_pinholes(obj)
	oriented = orient_garment(obj, shape.get_V(obj), whole_skin)
	torso, _torso_tris = shape.tree_of(P, T, shape.region_mask(W, ctx["names"], TORSO_KEYS))
	arms, _arm_tris = shape.tree_of(P, T, shape.region_mask(W, ctx["names"], ("Arm", "Hand")))
	untangled = untangle(obj, whole_skin, surface, everything, torso, arms,
		scene.bone_head(arm, scene.BONE + "Hips")[2])
	panel = 0
	z_top, z_low = crotch_z + PANEL_ABOVE_CROTCH_M, float(shape.get_V(obj)[:, 2].min())
	split = front_split_levels(obj, axis_xy, z_top, z_low)
	if tube_table is not None and split >= PANEL_SPLIT_LEVELS:
		panel = add_skirt_panel(obj, tube_table, axis_xy, z_top, z_low, MAIL_OFFSET_M)
	V = shape.get_V(obj)
	Wi, from_cloth = garment_weights(V, P, T, W, mask, whole_skin, under_parts)
	# the weights relaxed over the garment's own edges: nearest-skin weights jump where the nearest bone changes (the
	# back of the armpit: arm on one vertex, spine on the next), and turning the fit pose back into the bind pose then
	# folded those faces into the shoulder-blade shards (2026-11-11)
	# over welded neighbours, so the copies of a vertex at a UV seam relax alike and keep one weight (the review:
	# a seam whose copies deform apart opens); the copies are then averaged, before the limit, so they limit alike
	groups = shape.weld_groups(V, SEAM_WELD_M)
	near = welded_neighbours(shape.neighbours(obj.data), groups)
	# (not the forearm sleeves: relaxed there the cuff stopped following the wrist and the forearm poked through)
	shape.smooth_positions(Wi, near, WEIGHT_SMOOTH_STEPS, WRAP_SMOOTH_FACTOR, mask=(~forearm_sleeve(arm, V)).astype(float))
	for members in groups:
		Wi[members] = Wi[members].mean(0)
	Wi = shape.limit_weights(Wi, writer.MAX_INFLUENCES)
	forearm_skin, _f = shape.tree_of(P, T, shape.region_mask(W, ctx["names"], ("ForeArm",)))
	body_skin, _b = shape.tree_of(P, T, shape.region_mask(W, ctx["names"], TORSO_KEYS + ("Leg",)))
	webs, kept = cut_webbing(obj, Wi, ctx["names"], V, forearm_skin, body_skin)
	V, Wi = shape.get_V(obj), Wi[kept]
	return V, Wi, {"webbing": webs, "pinholes_filled": pinholes, "folds_untangled": untangled,
		"front_split_levels": split, "split_panel_faces": panel,
		"scale": numpy.round(scale, 3).tolist(), "pushed": pushed, "cleared": cleared, "offset_m": MAIL_OFFSET_M,
		"refined": refined, "cuff_faces_trimmed": trimmed, "cuff_pushed_off_hands": cuffs, "pushed_over_underwear": beyond,
		"orientation": oriented, "weights_from_underwear": from_cloth, "skirt_pushed_radially": radial,
		"skirt_hung": hung, "skirt_inner_wall_cut": inner_cut}


def garment_weights(V, P, T, W, mask, whole_skin, under_parts):
	"""Weights from the nearest body triangle, except where underwear lies between the vertex and the skin: there
	from the underwear under it, so the garment keeps its standoff over the cloth as the body moves (measured
	2026-11-11: the briefs and the bra poked through the hauberk in stand / walk while the fit pose was clear, the
	skirt following the thigh skin and the briefs their own weights). Returns (weights, vertices taken from cloth)."""
	skin, tris = shape.tree_of(P, T, mask)
	out = shape.transfer_weights(V, P, skin, tris, W)
	cloth = [(Pu, Tu, Wu, shape.tree(Pu, Tu)) for Pu, Tu, Wu in under_parts]
	taken = 0
	for i in range(len(V)):
		point = Vector(V[i])
		location, normal, _f, distance = whole_skin.find_nearest(point)
		if location is None:
			continue
		direction, _outside = shape.outward(point, location, normal, distance)
		reach = (point - location).dot(direction)
		best = None
		for Pu, Tu, Wu, tree in cloth:
			hit = tree.ray_cast(location + direction * BEYOND_START_M, direction, max(reach, 0.0) + CLOTH_WEIGHT_REACH_M)
			if hit[0] is not None and (best is None or hit[3] < best[0]):
				best = (hit[3], hit, Pu, Tu, Wu)
		if best is None:
			continue
		_d, hit, Pu, Tu, Wu = best
		t = Tu[hit[2]]
		out[i] = shape.barycentric(numpy.array(hit[0][:]), Pu[t[0]], Pu[t[1]], Pu[t[2]]) @ Wu[t]
		taken += 1
	return shape.limit_weights(out, writer.MAX_INFLUENCES), taken


def orient_garment(obj, V, skin):
	"""One winding per connected piece, each piece turned to face away from the skin (area vote). Measured
	2026-11-11: after the conform 23% of the hauberk's faces faced the body (folds of the box-fitted robe) and, wound
	against their neighbours, averaged the normals wrong and drew dark patches through the skirt. Nothing is deleted:
	deleting the under side of each fold (tried the same day) opened about 1,400 edges, split the hauberk into ~35
	pieces and let the underwear through; the client draws two-sided and flips a back face's normal, so a fold
	consistent with its neighbours shades right. Returns the counts, with the faces still turned to the skin (folds)."""
	shape.set_V(obj, V)
	mesh = bmesh.new()
	mesh.from_mesh(obj.data)

	def away_from_skin(point):
		location, normal, _i, distance = skin.find_nearest(point)
		if location is None:
			return Vector()
		return shape.outward(point, location, normal, distance)[0]

	oriented = shape.orient_pieces(mesh, away_from_skin)
	folds = sum(1 for f in mesh.faces if f.normal.dot(away_from_skin(f.calc_center_median())) < 0.0)
	mesh.to_mesh(obj.data)
	mesh.free()
	return {"reoriented": oriented["flipped"], "pieces": oriented["pieces"], "orientation_conflicts": oriented["conflicts"],
		"faces_turned_to_skin": folds, "faces": len(obj.data.polygons)}


def skin_under_cloth(P, tris, cloth):
	"""Per skin triangle: does its outward normal meet the underwear within UNDER_CLOTH_REACH_M? Those triangles
	leave the conform surface, so the garment conforms to the cloth over them, never between it and the skin."""
	out = numpy.zeros(len(tris), dtype=bool)
	for k, t in enumerate(tris):
		a, b, c = P[t[0]], P[t[1]], P[t[2]]
		normal = numpy.cross(b - a, c - a)
		length = numpy.linalg.norm(normal)
		if length <= 0.0:
			continue
		n = Vector(normal / length)
		start = Vector((a + b + c) / 3) + n * BEYOND_START_M
		out[k] = cloth.ray_cast(start, n, UNDER_CLOTH_REACH_M)[0] is not None
	return out


def push_beyond(V, skin, cloth, offset):
	"""Every vertex outside the cloth layer under it: along the line from its nearest skin point out through it, a
	cloth surface further out than the vertex moves it to offset past that surface. The nearest-surface push misses
	underwear that stands well off the skin (the male briefs' front stands 9-35 mm off, measured 2026-11-11): there
	the skin is nearer, so the garment was conformed between the skin and the cloth. Returns the vertices moved."""
	moved = 0
	for i in range(len(V)):
		point = Vector(V[i])
		location, normal, _f, distance = skin.find_nearest(point)
		if location is None:
			continue
		direction, _outside = shape.outward(point, location, normal, distance)
		hit = cloth.ray_cast(location + direction * BEYOND_START_M, direction, BEYOND_REACH_M)
		if hit[0] is None:
			continue
		reach = hit[3] + BEYOND_START_M + offset
		if (point - location).dot(direction) < reach:
			V[i] = (location + direction * reach)[:]
			moved += 1
	return moved


def project_box_uvs(obj, tile_m):
	"""New UVs for a repeating texture, laid on the conformed mesh (bind pose) at one density everywhere: each face
	projected along the axis its normal is nearest, tile_m metres to one texture repeat. Measured 2026-11-11: the
	source UVs carried the conform's stretch (~45% of faces outside 0.5-2 area ratio) and the source atlas has
	smeared gutters; the bust, belly and the groin bridge drew as blotchy, torn patches. A cylindrical projection
	(seamless round the body) was tried and streaked over the robe's side folds, so the box stays (the live test read
	it as clean mail). Returns the faces by axis."""
	mesh = obj.data
	layer = mesh.uv_layers.active or mesh.uv_layers.new(name="UVMap")
	co = numpy.empty(len(mesh.vertices) * 3)
	mesh.vertices.foreach_get("co", co)
	co = co.reshape(-1, 3)
	loop_vertex = numpy.empty(len(mesh.loops), dtype=numpy.int64)
	mesh.loops.foreach_get("vertex_index", loop_vertex)
	uv = numpy.zeros((len(mesh.loops), 2))
	counts = [0, 0, 0]
	# per dominant axis: the two coordinates laid out as (u, v), v up where the axis is horizontal
	planes = {0: (1, 2), 1: (0, 2), 2: (0, 1)}
	for polygon in mesh.polygons:
		axis = int(numpy.argmax(numpy.abs(numpy.array(polygon.normal[:]))))
		counts[axis] += 1
		a, b = planes[axis]
		for loop in polygon.loop_indices:
			p = co[loop_vertex[loop]]
			uv[loop] = (p[a] / tile_m, p[b] / tile_m)
	layer.data.foreach_set("uv", uv.reshape(-1))
	return {"x": counts[0], "y": counts[1], "z": counts[2], "tile_m": tile_m}


def push_radial(V, indices, surface, axis_xy, offset):
	"""Each vertex in indices moved straight out from the vertical axis through axis_xy, in RADIAL_STEP_M steps (at
	most RADIAL_REACH_M), until it stands offset outside surface. Returns the vertices moved."""
	moved = 0
	for i in indices:
		out = V[i, :2] - axis_xy
		length = numpy.linalg.norm(out)
		if length < 1e-6:
			continue
		step = numpy.append(out / length, 0.0) * RADIAL_STEP_M
		travelled = 0.0
		while surface_gap(surface, V[i]) < offset and travelled < RADIAL_REACH_M:
			V[i] = V[i] + step
			travelled += RADIAL_STEP_M
		moved += travelled > 0.0
	return int(moved)


def convex_hull(points):
	"""Monotone chain hull of 2D points, counter-clockwise."""
	pts = sorted(set(map(tuple, numpy.round(points, 6))))
	if len(pts) < 3:
		return numpy.array(pts)

	def cross(o, a, b):
		return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0])

	lower, upper = [], []
	for p in pts:
		while len(lower) >= 2 and cross(lower[-2], lower[-1], p) <= 0:
			lower.pop()
		lower.append(p)
	for p in reversed(pts):
		while len(upper) >= 2 and cross(upper[-2], upper[-1], p) <= 0:
			upper.pop()
		upper.append(p)
	return numpy.array(lower[:-1] + upper[:-1])


def hull_radius(hull, direction):
	"""Distance from the origin to the hull boundary along direction (0 when the origin is outside or no hit)."""
	best = 0.0
	for k in range(len(hull)):
		a, b = hull[k], hull[(k + 1) % len(hull)]
		edge = b - a
		det = direction[0] * (-edge[1]) + direction[1] * edge[0]
		if abs(det) < 1e-12:
			continue
		t = (a[0] * (-edge[1]) + a[1] * edge[0]) / det
		s = (direction[0] * a[1] - direction[1] * a[0]) / det
		if t > 0.0 and -1e-9 <= s <= 1.0 + 1e-9:
			best = max(best, t)
	return best


def hang_tube(V, placed, indices, blend, clearance, axis_xy, offset, envelope_top):
	"""Vertices in indices moved (by blend) onto a clean hanging tube round the hips axis: each keeps its placed
	angle and height, its radius is the clearance hull's at that height plus offset, never less than any height above, from envelope_top
	(the seat's widest point: below it the mail hangs straight, measured 2026-11-11: starting at the tube's own top
	creased the skirt under the seat) (measured 2026-11-11: the conformed robe's free skirt crumpled over the legs, back faces along a ragged hem).
	Returns (vertices moved, the tube table for tube_radius)."""
	if len(indices) == 0:
		return 0, None
	z_top = max(float(placed[indices, 2].max()), envelope_top)
	z_low = float(placed[indices, 2].min())
	levels = numpy.arange(z_top, z_low - TUBE_LEVEL_M, -TUBE_LEVEL_M)
	angles = numpy.linspace(0.0, 2.0 * numpy.pi, TUBE_ANGLES, endpoint=False)
	dirs = numpy.stack([numpy.cos(angles), numpy.sin(angles)], 1)
	radius = numpy.zeros((len(levels), TUBE_ANGLES))
	for li, z in enumerate(levels):
		hits = []
		for d in dirs:
			start = Vector((axis_xy[0] + d[0] * TUBE_FAR_M, axis_xy[1] + d[1] * TUBE_FAR_M, z))
			location, _n, _i, _dist = clearance.ray_cast(start, Vector((-d[0], -d[1], 0.0)), TUBE_FAR_M)
			if location is not None:
				hits.append(numpy.array(location[:2]) - axis_xy)
		if len(hits) >= 3:
			hull = convex_hull(numpy.array(hits))
			if len(hull) >= 3:
				radius[li] = [hull_radius(hull, d) for d in dirs]
		if li > 0:
			radius[li] = numpy.maximum(radius[li], radius[li - 1])
	# (the source shell's inner wall is already cut, drop_inner_wall, so one radius per angle and height is right)
	out_xy = placed[indices, :2] - axis_xy
	lengths = numpy.linalg.norm(out_xy, axis=1)
	thetas = numpy.arctan2(out_xy[:, 1], out_xy[:, 0]) % (2.0 * numpy.pi)
	cells_l = numpy.clip(numpy.round((z_top - placed[indices, 2]) / TUBE_LEVEL_M).astype(int), 0, len(levels) - 1)
	moved = 0
	for n, (i, w) in enumerate(zip(indices, blend)):
		length = lengths[n]
		if length < 1e-6 or w <= 0.0:
			continue
		li = cells_l[n]
		k = thetas[n] / (2.0 * numpy.pi) * TUBE_ANGLES
		k0 = int(k) % TUBE_ANGLES
		k1 = (k0 + 1) % TUBE_ANGLES
		f = k - int(k)
		r = radius[li, k0] * (1.0 - f) + radius[li, k1] * f
		if r <= 0.0:
			continue
		target = numpy.append(axis_xy + out_xy[n] / length * (r + offset), placed[i, 2])
		V[i] = V[i] * (1.0 - w) + target * w
		moved += 1
	return moved, {"z_top": z_top, "z_low": z_low, "radius": radius}


def tube_radius(table, theta, z):
	"""The hung tube's clearance radius (before the standoff) at angle theta round the axis and height z."""
	radius = table["radius"]
	li = int(numpy.clip(round((table["z_top"] - z) / TUBE_LEVEL_M), 0, len(radius) - 1))
	k = (theta % (2.0 * numpy.pi)) / (2.0 * numpy.pi) * TUBE_ANGLES
	k0 = int(k) % TUBE_ANGLES
	f = k - int(k)
	return radius[li, k0] * (1.0 - f) + radius[li, (k0 + 1) % TUBE_ANGLES] * f


def front_split_levels(obj, axis_xy, z_top, z_low):
	"""The hull heights between z_low and z_top at which the skirt has a gap at least PANEL_MIN_SPLIT_DEG wide within
	PANEL_HALF_DEG of straight ahead: the angles round the axis where the garment's edges cross each height, sorted,
	and the widest step between them (no crossing at all is a gap the whole width). The panel is added only for a
	source that is split in front (the review: a closed robe needs none)."""
	V = shape.get_V(obj)
	edges = numpy.array([e.vertices[:] for e in obj.data.edges], dtype=int).reshape(-1, 2)
	a, b = V[edges[:, 0]], V[edges[:, 1]]
	front = numpy.arctan2(-1.0, 0.0)
	half = numpy.radians(PANEL_HALF_DEG)
	least = numpy.radians(PANEL_MIN_SPLIT_DEG)
	split = 0
	for z in numpy.arange(z_low + TUBE_LEVEL_M, z_top, TUBE_LEVEL_M):
		crossing = (a[:, 2] - z) * (b[:, 2] - z) < 0
		t = ((z - a[crossing, 2]) / (b[crossing, 2] - a[crossing, 2]))[:, None]
		points = a[crossing] + (b[crossing] - a[crossing]) * t
		angles = numpy.arctan2(points[:, 1] - axis_xy[1], points[:, 0] - axis_xy[0])
		ahead = numpy.sort((angles - front + numpy.pi) % (2.0 * numpy.pi) - numpy.pi)
		ahead = ahead[numpy.abs(ahead) <= half]
		widest = 2.0 * half if len(ahead) < 2 else float(numpy.diff(ahead).max())
		if widest >= least:
			split += 1
	return split


def add_skirt_panel(obj, table, axis_xy, z_top, z_low, offset):
	"""A panel behind the skirt's front split, PANEL_INSET_M inside the hung tube, from z_low (the hem) up to z_top:
	the source robe is split in front from the hem to the crotch, and the briefs showed through it at the game camera
	in stand and run (live test 2026-11-11). Behind the skirt it draws only where the split is. Returns the faces
	added."""
	columns = PANEL_COLUMNS
	rows = max(2, int(numpy.ceil((z_top - z_low) / PANEL_ROW_M)) + 1)
	first_new = len(obj.data.vertices)
	front = numpy.arctan2(-1.0, 0.0)
	half = numpy.radians(PANEL_HALF_DEG)
	mesh = bmesh.new()
	mesh.from_mesh(obj.data)
	grid = []
	for i in range(columns + 1):
		theta = front - half + 2.0 * half * i / columns
		column = []
		for j in range(rows):
			z = z_low + (z_top - z_low) * j / (rows - 1)
			r = tube_radius(table, theta, z) + offset - PANEL_INSET_M
			# no tube there (an empty hull height): the panel leaves that point out rather than fold through the axis
			column.append(mesh.verts.new((axis_xy[0] + r * numpy.cos(theta), axis_xy[1] + r * numpy.sin(theta), z))
				if r > 0 else None)
		grid.append(column)
	added = 0
	for i in range(columns):
		for j in range(rows - 1):
			# theta then height: the normal points away from the axis
			a, b, c, d = grid[i][j], grid[i + 1][j], grid[i + 1][j + 1], grid[i][j + 1]
			if a is None or c is None:
				continue
			if b is not None:
				mesh.faces.new((a, b, c))
				added += 1
			if d is not None:
				mesh.faces.new((a, c, d))
				added += 1
	for vert in [v for column in grid for v in column if v is not None and not v.link_faces]:
		mesh.verts.remove(vert)
	mesh.to_mesh(obj.data)
	mesh.free()
	# the panel is its own source: its stretch is measured against the shape it was built in, not the origin (bmesh
	# gives new vertices a zero source position)
	V = shape.get_V(obj)
	attribute = obj.data.attributes[SOURCE_ATTRIBUTE]
	source = source_positions(obj)
	source[first_new:] = V[first_new:]
	attribute.data.foreach_set("vector", source.reshape(-1))
	return added


def turned_in(normal, centre, tree, length):
	location, toward, _i, distance = tree.find_nearest(Vector(centre))
	return location is not None and distance < UNTANGLE_REACH_M and normal @ numpy.array(toward) < -UNTANGLE_DOT * length


def folded_faces(V, faces, skin, torso, arms):
	"""Faces within UNTANGLE_REACH_M of the skin turned toward it (the conform folded them over their neighbours);
	also faces turned toward the torso that are not part of a sleeve (further than SLEEVE_BAND_M from the arms): the
	female shoulder-blade shards had the arm as their nearest skin and passed the first test (2026-11-11)."""
	a, b, c = V[faces[:, 0]], V[faces[:, 1]], V[faces[:, 2]]
	normals = numpy.cross(b - a, c - a)
	centres = (a + b + c) / 3.0
	out = []
	for k in range(len(faces)):
		length = numpy.linalg.norm(normals[k])
		if length < 1e-12:
			continue
		if turned_in(normals[k], centres[k], skin, length):
			out.append(k)
			continue
		if turned_in(normals[k], centres[k], torso, length):
			location, _n, _i, distance = arms.find_nearest(Vector(centres[k]))
			if location is None or distance > SLEEVE_BAND_M:
				out.append(k)
	return out


def untangle(obj, skin, surface, everything, torso, arms, z_snap):
	"""Folded-over faces (after orient_garment their winding is the piece's, so a fold faces the skin) are relaxed
	with their one-ring and pushed clear again, at most UNTANGLE_ROUNDS times. Live test 2026-11-11: specks and
	shards on the lower back and the hem mid-melee were such folds, drawn as back faces. Folds still left above z_snap
	(the torso; the free skirt below keeps its hang) are laid onto the surface at the standoff: the female
	shoulder-blade shards stood 2-5 cm off the back and relaxing did not unfold them. Returns {before, after, snapped}."""
	V = shape.get_V(obj)
	faces = numpy.array([p.vertices[:] for p in obj.data.polygons], dtype=numpy.int64)
	near = shape.neighbours(obj.data)
	folded = folded_faces(V, faces, skin, torso, arms)
	first = len(folded)
	for _round in range(UNTANGLE_ROUNDS):
		if not folded:
			break
		mask = numpy.zeros(len(V))
		mask[faces[folded].ravel()] = 1.0
		for i in numpy.nonzero(mask)[0]:
			mask[near[i]] = numpy.maximum(mask[near[i]], UNTANGLE_RING)
		shape.smooth_positions(V, near, UNTANGLE_STEPS, WRAP_SMOOTH_FACTOR, mask=mask)
		shape.push_out(V, surface, MAIL_OFFSET_M)
		shape.push_out(V, everything, MAIL_CLEAR_M)
		folded = folded_faces(V, faces, skin, torso, arms)
	snap = sorted({int(i) for k in folded for i in faces[k] if V[faces[k], 2].mean() > z_snap})
	for i in snap:
		location, normal, _f, _d = surface.find_nearest(Vector(V[i]))
		if location is not None:
			V[i] = numpy.array(location) + numpy.array(normal) * MAIL_OFFSET_M
	if snap:
		mask = numpy.zeros(len(V))
		mask[snap] = 1.0
		shape.smooth_positions(V, near, UNTANGLE_STEPS, WRAP_SMOOTH_FACTOR, mask=mask)
		shape.push_out(V, surface, MAIL_OFFSET_M)
		folded = folded_faces(V, faces, skin, torso, arms)
	shape.set_V(obj, V)
	return {"before": first, "after": len(folded), "snapped": len(snap)}


def fill_pinholes(obj):
	"""Boundary loops of at most PINHOLE_MAX_SIDES edges are filled: the cuts and the degenerate repair left a few
	pinholes, seen as specks on the lower back and the hem mid-melee (live test 2026-11-11). The hem, the neck, the
	cuffs and the front split are far longer loops and stay open; a loop is filled only when it is also at most
	PINHOLE_MAX_PERIMETER_M round, so no ring is ever capped. Returns the filled loops as [edges, perimeter mm]."""
	mesh = bmesh.new()
	mesh.from_mesh(obj.data)
	# seeded in a fixed order (by the edge's lowest vertex index), so the loops and the log read the same every run
	seeds = sorted((e for e in mesh.edges if e.is_boundary), key=lambda e: tuple(sorted(v.index for v in e.verts)))
	boundary = set(seeds)
	filled = []
	for start in seeds:
		if start not in boundary:
			continue
		# one loop: the boundary edges connected through their vertices
		boundary.discard(start)
		loop, stack = [start], [start]
		while stack:
			edge = stack.pop()
			for v in edge.verts:
				for other in v.link_edges:
					if other in boundary:
						boundary.discard(other)
						loop.append(other)
						stack.append(other)
		perimeter = sum(e.calc_length() for e in loop)
		if len(loop) <= PINHOLE_MAX_SIDES and perimeter <= PINHOLE_MAX_PERIMETER_M:
			bmesh.ops.holes_fill(mesh, edges=loop, sides=PINHOLE_MAX_SIDES)
			filled.append([len(loop), round(perimeter * gate.MM, 1)])
	bmesh.ops.triangulate(mesh, faces=[f for f in mesh.faces if len(f.verts) > 3])
	mesh.to_mesh(obj.data)
	mesh.free()
	return filled


def cut_webbing(obj, Wi, names, V, forearm_skin, body_skin):
	"""Faces joining a forearm or hand to the body (hips, legs, spine) are cut: the source robe's sleeve ends touch
	its sides, and once the arm lifted those faces stretched into 24 cm webs (measured 2026-11-11, female, bind pose).
	Pieces left loose by the cut and smaller than WEB_MIN_PIECE_FACES go too, each listed. Returns ({webs, slivers:
	[{faces, centre_m}]}, mask of the vertices kept, in order). Also cut: the web's body side left standing as a fin,
	faces whose every vertex is weighted to the body yet lies nearer the forearm skin than the torso and legs (the
	female right hip, where the forearm poked through it in every locomotion frame, 2026-11-11).
	"""
	dominant = Wi.argmax(1)
	limb = numpy.array([any(k in n for k in WEB_LIMB_KEYS) for n in names])
	arm = numpy.array([any(k in n for k in WEB_ARM_KEYS) for n in names])
	on_limb = limb[dominant]
	on_body = ~arm[dominant]
	faces = [tuple(p.vertices) for p in obj.data.polygons]
	webs = [bool(on_limb[list(f)].any() and on_body[list(f)].any()) for f in faces]
	near_arm = numpy.array([forearm_skin.find_nearest(Vector(p))[3] < body_skin.find_nearest(Vector(p))[3] for p in V])
	fin = on_body & near_arm
	fins = [bool(fin[list(f)].all()) and not w for f, w in zip(faces, webs)]
	webs_only = int(sum(webs))
	webs = [w or k for w, k in zip(webs, fins)]
	parent = list(range(len(Wi)))

	def root(a):
		while parent[a] != a:
			parent[a] = parent[parent[a]]
			a = parent[a]
		return a

	for f, k in zip(faces, webs):
		if not k:
			for v in f[1:]:
				parent[root(v)] = root(f[0])
	pieces = {}
	for n, (f, k) in enumerate(zip(faces, webs)):
		if not k:
			pieces.setdefault(root(f[0]), []).append(n)
	slivers = [members for members in pieces.values() if len(members) < WEB_MIN_PIECE_FACES]
	kill = list(webs)
	report = []
	for members in slivers:
		for n in members:
			kill[n] = True
		corners = sorted({v for n in members for v in faces[n]})
		report.append({"faces": len(members), "centre_m": numpy.round(V[corners].mean(0), 3).tolist()})
	used = numpy.zeros(len(Wi), dtype=bool)
	for f, k in zip(faces, kill):
		if not k:
			used[list(f)] = True
	shape.delete_faces(obj, lambda f: kill[f.index])
	return {"webs": webs_only, "fins": int(sum(fins)), "slivers": report}, used


def drop_inner_wall(obj, axis_xy, z_max):
	"""The source robe is a thick closed shell; below z_max its inner wall (faces turned to the axis, with more of the
	garment straight outside them) is cut on the clean placed shape, leaving a single-walled
	skirt open at the hem (measured 2026-11-11: after the conform both walls landed at the standoff and the inner one
	showed through as back faces; a normal-only test also cut crumpled outer faces into holes). Returns the faces cut."""
	mesh = bmesh.new()
	mesh.from_mesh(obj.data)
	garment = BVHTree.FromBMesh(mesh)
	mesh.free()

	def inner(f):
		centre = f.calc_center_median()
		if centre.z >= z_max:
			return False
		out = Vector((centre.x - axis_xy[0], centre.y - axis_xy[1], 0.0))
		if out.length < 1e-6:
			return False
		out.normalize()
		f.normal_update()
		if f.normal.dot(out) >= -INNER_WALL_DOT:
			return False
		hit = garment.ray_cast(centre + out * INNER_WALL_START_M, out, INNER_WALL_REACH_M)
		return hit[0] is not None

	return shape.delete_faces(obj, inner)


def welded_neighbours(near, groups):
	"""Each vertex's neighbours joined over every copy of it at its position."""
	out = [list(n) for n in near]
	for members in groups:
		joined = sorted({j for i in members for j in near[i]})
		for i in members:
			out[i] = joined
	return out


def forearm_sleeve(arm, V):
	"""Vertices within CUFF_RADIUS_M of a forearm's axis between the elbow and the wrist."""
	out = numpy.zeros(len(V), dtype=bool)
	for side in ("Left", "Right"):
		wrist = scene.bone_head(arm, scene.BONE + side + "Hand")
		elbow = scene.bone_head(arm, scene.BONE + side + "ForeArm")
		axis = (wrist - elbow) / numpy.linalg.norm(wrist - elbow)
		along = (V - elbow) @ axis
		off_axis = numpy.linalg.norm((V - elbow) - numpy.outer(along, axis), axis=1)
		out |= (along > 0.0) & (along < numpy.linalg.norm(wrist - elbow)) & (off_axis < CUFF_RADIUS_M)
	return out


def cuff_vertices(arm, V):
	"""Vertices of the sleeve ends: within CUFF_RADIUS_M of a forearm's axis, from CUFF_LENGTH_M before the wrist to
	the wrist (the skirt beside a hanging hand is further out; measured 2026-11-11, a wider test spiked the skirt)."""
	out = numpy.zeros(len(V), dtype=bool)
	for side in ("Left", "Right"):
		wrist = scene.bone_head(arm, scene.BONE + side + "Hand")
		elbow = scene.bone_head(arm, scene.BONE + side + "ForeArm")
		axis = (wrist - elbow) / numpy.linalg.norm(wrist - elbow)
		along = (V - wrist) @ axis
		off_axis = numpy.linalg.norm((V - elbow) - numpy.outer((V - elbow) @ axis, axis), axis=1)
		out |= (along > -CUFF_LENGTH_M) & (along < 0.0) & (off_axis < CUFF_RADIUS_M)
	return out


def trim_cuffs(obj, arm, V):
	"""Sleeves end CUFF_BACK_M short of the wrist joint (0: at it): faces wholly past that plane and within
	CUFF_RADIUS_M of the forearm are cut (wider cut the skirt beside the hanging hand), so no sleeve hangs over the hand. Returns the faces cut."""
	cut = numpy.zeros(len(V), dtype=bool)
	for side in ("Left", "Right"):
		wrist = scene.bone_head(arm, scene.BONE + side + "Hand")
		elbow = scene.bone_head(arm, scene.BONE + side + "ForeArm")
		axis = (wrist - elbow) / numpy.linalg.norm(wrist - elbow)
		along = (V - wrist) @ axis
		off_axis = numpy.linalg.norm((V - elbow) - numpy.outer((V - elbow) @ axis, axis), axis=1)
		cut |= (along > -CUFF_BACK_M) & (off_axis < CUFF_RADIUS_M)
	return shape.delete_faces(obj, lambda f: all(cut[v.index] for v in f.verts))


def crotch_height(P):
	"""The lowest body point near the midline (zones.CROTCH_* in the armature's axes)."""
	near = P[(numpy.abs(P[:, 0]) < zones.CROTCH_HALF_WIDTH_M) & (P[:, 2] > zones.CROTCH_SEARCH_Y[0]) & (P[:, 2] < zones.CROTCH_SEARCH_Y[1])]
	return float(near[:, 2].min())


def surface_gap(surface, point):
	location, normal, _i, distance = surface.find_nearest(Vector(point))
	if location is None:
		return 1.0
	return distance if (Vector(point) - location).dot(normal) >= 0 else -distance


def refine(obj, V, surface, everything, skin, cloth):
	"""Edges whose midpoint (or whose face's centre) dips nearer the skin than REFINE_GAP_M are split and the new
	vertices pushed out to the standoff: the source mesh's 2-10 cm edges cut through the skin between their ends once
	conformed (measured 2026-11-11: pokes up to 24 mm on the chest). Returns (V, {round: edges split})."""
	shape.set_V(obj, V)
	done = {}

	def gap(point):
		nearest = surface_gap(surface, point)
		if cloth is None:
			return nearest
		p = Vector(point)
		location, normal, _f, distance = skin.find_nearest(p)
		if location is None:
			return nearest
		direction, _outside = shape.outward(p, location, normal, distance)
		hit = cloth.ray_cast(location + direction * BEYOND_START_M, direction, BEYOND_REACH_M)
		if hit[0] is None:
			return nearest
		return min(nearest, (p - location).dot(direction) - hit[3] - BEYOND_START_M)

	for step in range(REFINE_ROUNDS):
		mesh = bmesh.new()
		mesh.from_mesh(obj.data)
		chosen = set()
		for e in mesh.edges:
			if e.calc_length() > REFINE_MIN_EDGE_M and gap((e.verts[0].co + e.verts[1].co) / 2) < REFINE_GAP_M:
				chosen.add(e)
		for f in mesh.faces:
			if gap(f.calc_center_median()) < REFINE_GAP_M:
				chosen.update(e for e in f.edges if e.calc_length() > REFINE_MIN_EDGE_M)
		if not chosen:
			mesh.free()
			break
		# no grid fill: Blender 5.2's three-edge triangle pattern crashed (BM_face_split, female hauberk, 2026-11-11);
		# the split faces become n-gons and are triangulated below
		bmesh.ops.dissolve_degenerate(mesh, dist=REFINE_WELD_M, edges=mesh.edges[:])
		chosen = [e for e in chosen if e.is_valid]
		bmesh.ops.subdivide_edges(mesh, edges=chosen, cuts=1, use_grid_fill=False)
		bmesh.ops.triangulate(mesh, faces=[f for f in mesh.faces if len(f.verts) > 3])
		mesh.to_mesh(obj.data)
		mesh.free()
		V = shape.get_V(obj)
		shape.push_out(V, surface, MAIL_OFFSET_M)
		if cloth is not None:
			push_beyond(V, skin, cloth, MAIL_OFFSET_M)
		shape.push_out(V, everything, MAIL_CLEAR_M)
		shape.set_V(obj, V)
		done[str(step)] = len(chosen)
	return shape.get_V(obj), done


def arm_cover(ctx, body, arm, V, faces, keys):
	"""Share of the arm skin (dominant bone in keys) whose outward normal ray meets the garment within SLEEVE_RAY_M."""
	tree = BVHTree.FromPolygons([Vector(p) for p in V], faces)
	idx = numpy.nonzero(shape.region_mask(ctx["W"], ctx["names"], keys))[0][::SLEEVE_SAMPLE_STEP]
	_P, N, _T = scene.evaluated(body)
	hits = 0
	for i in idx:
		o = Vector(ctx["P"][i])
		d = Vector(N[i])
		if tree.ray_cast(o + d * SLEEVE_RAY_START_M, d, SLEEVE_RAY_M)[0] is not None:
			hits += 1
	return hits / max(len(idx), 1)


def sleeve_angle(obj, arm, body, contexts, kind):
	"""The fit-pose arm angle that puts the arms inside the source mesh's sleeves (before any wrap)."""
	scores = {}
	faces = scene.polygons(obj)
	for degrees in SLEEVE_ANGLES_DEG:
		ctx = contexts.pose(degrees)
		V, _scale, _mask = place_wrap(obj, arm, ctx)
		scores[degrees] = round(arm_cover(ctx, body, arm, V, faces, SLEEVE_BONES[kind]), 3)
	best = max(scores, key=lambda k: (scores[k], -abs(k - scene.FIT_ARM_DOWN_DEG)))
	return best, scores


def sleeve_report(ctx, body, arm, V, faces, kind):
	"""Sleeved garments in their fit pose: the covered share per arm part; pass = every expected part >= 60%."""
	result = {"expected": kind}
	for part, keys in SLEEVE_PARTS:
		result[part + "_covered"] = round(arm_cover(ctx, body, arm, V, faces, keys), 3)
	need = ("upper_arm",) if kind == "short" else ("upper_arm", "forearm")
	result["pass"] = all(result[k + "_covered"] >= SLEEVE_MIN_COVER for k in need)
	return result


def finish(obj, arm, V, Wi, ctx):
	"""The fitted shape back to the bind pose, skinned to the armature with Wi."""
	shape.set_V(obj, scene.unpose(V, Wi, ctx["S"]))
	obj.matrix_world = arm.matrix_world
	obj.parent = arm
	obj.matrix_parent_inverse = arm.matrix_world.inverted()
	for j, name in enumerate(ctx["names"]):
		idx = numpy.nonzero(Wi[:, j] > 0)[0]
		if len(idx) == 0:
			continue
		group = obj.vertex_groups.new(name=name)
		for i in idx:
			group.add([int(i)], float(Wi[i, j]), "REPLACE")
	modifier = obj.modifiers.new("armature", "ARMATURE")
	modifier.object = arm
	bpy.ops.object.select_all(action="DESELECT")
	obj.select_set(True)
	bpy.context.view_layer.objects.active = obj
	bpy.ops.object.shade_smooth()


def source_path(root, relative):
	path = os.path.join(root, relative)
	if not os.path.isfile(path):
		raise FileNotFoundError(path)
	return path
