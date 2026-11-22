"""A preview of the exported items on the body at the game camera (the export report's picture, not the sheet
renderer, which stays in working/): the game's light as an emission, the covered skin and underwear hidden as the
runtime hides them, the hold layer on."""

import math
import os

import bmesh
import bpy
import numpy
from mathutils import Matrix, Vector

from . import gate, grip, scene, zones

# the game's model light (src/client/shaders/skinned_mesh.hlsl): view space x right, y up, z toward the viewer;
# UNORM textures and target, so the product is taken on the stored (gamma) values (build_outfit.game_material)
KEY_DIR = (-0.45, 0.65, 0.6)
FILL_DIR = (0.7, 0.1, 0.45)
KEY_SHARE, FILL_SHARE, AMBIENT_SHARE = 0.85, 0.15, 0.15
SKIN_RGB = (224 / 255.0, 182 / 255.0, 150 / 255.0)       # the client's skin_base_color
UNDERWEAR_RGB = (70 / 255.0, 70 / 255.0, 70 / 255.0)     # the sprite comparison's underwear tint
TILE_SCALE = 4                 # preview px per world px
CAMERA_DISTANCE_M = 20.0
CLIP_END_M = 100.0
JPEG_QUALITY = 92
BACKGROUND = (0.42, 0.44, 0.40)
# (clip, phase of the loop, facing)
VIEWS = (("stand_peace", 0.0, "S"), ("stand_peace", 0.0, "SW"), ("walking_peace", 0.5, "SW"), ("walking_peace", 0.5, "E"))


def setup_render():
	sc = bpy.context.scene
	try:
		sc.render.engine = "BLENDER_EEVEE"
	except TypeError:
		sc.render.engine = "BLENDER_EEVEE_NEXT"
	sc.render.film_transparent = True
	sc.render.image_settings.file_format = "PNG"
	sc.render.image_settings.color_mode = "RGBA"
	sc.view_settings.view_transform = "Raw"
	sc.view_settings.look = "None"
	data = bpy.data.cameras.new("preview_camera")
	data.type = "ORTHO"
	camera = bpy.data.objects.new("preview_camera", data)
	sc.collection.objects.link(camera)
	sc.camera = camera
	return camera


def aim(camera, facing_deg, pitch_deg, px_per_metre, scale):
	"""Ortho camera at the game's pitch, the model origin at the cell anchor (model_gpu.h)."""
	sc = bpy.context.scene
	sc.render.resolution_x = gate.CELL_WIDTH * scale
	sc.render.resolution_y = gate.CELL_HEIGHT * scale
	camera.data.ortho_scale = max(gate.CELL_WIDTH, gate.CELL_HEIGHT) / px_per_metre
	back = Vector(gate.cam_dir(facing_deg, pitch_deg))
	up = Vector(gate.cam_up(facing_deg, pitch_deg))
	right = back.cross(up) * -1
	dx = (gate.CELL_WIDTH / 2 - gate.CELL_ANCHOR[0]) / px_per_metre
	dy = (gate.CELL_ANCHOR[1] - gate.CELL_HEIGHT / 2) / px_per_metre
	target = right * dx + up * dy
	camera.location = target + back * CAMERA_DISTANCE_M
	camera.rotation_euler = (-back).to_track_quat("-Z", "Y").to_euler()
	camera.data.clip_end = CLIP_END_M


def find_image(material):
	if material and material.node_tree:
		for node in material.node_tree.nodes:
			if node.type == "TEX_IMAGE" and node.image is not None:
				return node.image
	return None


def game_material(obj, flat=None):
	"""Every material of obj replaced by the client's light formula as an emission."""
	for slot in obj.material_slots:
		old = slot.material
		image = find_image(old)
		material = bpy.data.materials.new((old.name if old else obj.name) + "_game")
		material.use_nodes = True
		nodes = material.node_tree
		for node in list(nodes.nodes):
			nodes.nodes.remove(node)
		output = nodes.nodes.new("ShaderNodeOutputMaterial")
		emission = nodes.nodes.new("ShaderNodeEmission")
		nodes.links.new(emission.outputs[0], output.inputs["Surface"])
		if image is not None and flat is None:
			image.colorspace_settings.name = "Non-Color"
			texture = nodes.nodes.new("ShaderNodeTexImage")
			texture.image = image
			albedo = texture.outputs["Color"]
		else:
			rgb = nodes.nodes.new("ShaderNodeRGB")
			rgb.outputs[0].default_value = tuple(flat or (0.8, 0.8, 0.8)) + (1.0,)
			albedo = rgb.outputs[0]
		# Blender's shading normal already faces the viewer on a back face (the client's front_face flip); flipping it
		# again here drew every fold's under side dark (found 2026-11-11)
		geometry = nodes.nodes.new("ShaderNodeNewGeometry")
		to_camera = nodes.nodes.new("ShaderNodeVectorTransform")
		to_camera.vector_type = "NORMAL"
		to_camera.convert_from = "WORLD"
		to_camera.convert_to = "CAMERA"
		nodes.links.new(geometry.outputs["Normal"], to_camera.inputs[0])
		unit = nodes.nodes.new("ShaderNodeVectorMath")
		unit.operation = "NORMALIZE"
		nodes.links.new(to_camera.outputs[0], unit.inputs[0])
		total = None
		for direction, share in ((KEY_DIR, KEY_SHARE), (FILL_DIR, FILL_SHARE)):
			# Blender's camera space looks down -z; the shader's view space has z toward the viewer
			v = Vector((direction[0], direction[1], -direction[2])).normalized()
			dot = nodes.nodes.new("ShaderNodeVectorMath")
			dot.operation = "DOT_PRODUCT"
			nodes.links.new(unit.outputs[0], dot.inputs[0])
			dot.inputs[1].default_value = v[:]
			lit = nodes.nodes.new("ShaderNodeMath")
			lit.operation = "MAXIMUM"
			nodes.links.new(dot.outputs["Value"], lit.inputs[0])
			lit.inputs[1].default_value = 0.0
			add = nodes.nodes.new("ShaderNodeMath")
			add.operation = "MULTIPLY_ADD"
			nodes.links.new(lit.outputs[0], add.inputs[0])
			add.inputs[1].default_value = share
			if total is None:
				add.inputs[2].default_value = AMBIENT_SHARE
			else:
				nodes.links.new(total, add.inputs[2])
			total = add.outputs[0]
		multiply = nodes.nodes.new("ShaderNodeMix")
		multiply.data_type = "RGBA"
		multiply.blend_type = "MULTIPLY"
		multiply.inputs[0].default_value = 1.0
		nodes.links.new(albedo, multiply.inputs[6])
		grey = nodes.nodes.new("ShaderNodeCombineColor")
		for k in range(3):
			nodes.links.new(total, grey.inputs[k])
		nodes.links.new(grey.outputs[0], multiply.inputs[7])
		nodes.links.new(multiply.outputs[2], emission.inputs["Color"])
		slot.material = material


def hide_zones(obj, hidden):
	"""Delete the faces of obj whose zone is hidden (the runtime clips them); returns the count."""
	attribute = obj.data.attributes.get(zones.ATTRIBUTE)
	if attribute is None or not hidden:
		return 0
	values = numpy.empty(len(obj.data.vertices), dtype=numpy.int64)
	attribute.data.foreach_get("value", values)
	mesh = bmesh.new()
	mesh.from_mesh(obj.data)
	kill = [f for f in mesh.faces if int(values[f.verts[0].index]) in hidden]
	bmesh.ops.delete(mesh, geom=kill, context="FACES_ONLY")
	mesh.to_mesh(obj.data)
	mesh.free()
	return len(kill)


def render_tiles(arm, meshes, fitted, covers, rig, fist, sides, px_per_metre, prefix, hidden_pieces=()):
	"""The VIEWS for one sex with every fitted item worn; returns the tile PNG paths. hidden_pieces: underwear pieces
	a worn item hides (hides_underwear): the piece is not drawn and the skin under it (body_under_<piece>) is."""
	hidden = set()
	for key, c in covers.items():
		hidden |= set(c.get("game", ()))
	for name, o in meshes.items():
		if name.startswith(scene.BODY_UNDER_PREFIX):
			if name[len(scene.BODY_UNDER_PREFIX):] not in hidden_pieces:
				o.hide_render = True
				continue
		elif name.startswith(scene.UNDERWEAR_PREFIX) and name[len(scene.UNDERWEAR_PREFIX) + 1:] in hidden_pieces:
			o.hide_render = True
			continue
		hide_zones(o, hidden)
		game_material(o, flat=SKIN_RGB if not name.startswith(scene.UNDERWEAR_PREFIX) else UNDERWEAR_RGB)
	for o in fitted.values():
		game_material(o)
	camera = setup_render()
	paths = []
	sc = bpy.context.scene
	for clip, phase, facing in VIEWS:
		action = scene.set_action(arm, clip)
		scene.apply_fist(arm, fist, sides)
		grip.set_rig(rig, grip.rig_state(clip))
		sc.frame_set(int(round(phase * scene.clip_length(action))))
		aim(camera, gate.FACINGS[facing], gate.GAME_PITCH_DEG, px_per_metre, TILE_SCALE)
		path = "%s_%s_%s.png" % (prefix, clip, facing)
		sc.render.filepath = path
		bpy.ops.render.render(write_still=True)
		paths.append(path)
	grip.set_rig(rig, "off")
	return paths


def compose(rows, out_path):
	"""rows of tile PNGs -> one JPEG over a flat background."""
	tiles = []
	for row in rows:
		line = []
		for path in row:
			image = bpy.data.images.load(path)
			w, h = image.size
			pixels = numpy.empty(w * h * 4, dtype=numpy.float32)
			image.pixels.foreach_get(pixels)
			bpy.data.images.remove(image)
			rgba = pixels.reshape(h, w, 4)
			alpha = rgba[..., 3:4]
			line.append(rgba[..., :3] * alpha + numpy.array(BACKGROUND, dtype=numpy.float32) * (1 - alpha))
		tiles.append(numpy.concatenate(line, 1))
	sheet = numpy.concatenate(tiles[::-1], 0)
	h, w = sheet.shape[:2]
	out = numpy.ones((h, w, 4), dtype=numpy.float32)
	out[..., :3] = sheet
	image = bpy.data.images.new(os.path.splitext(os.path.basename(out_path))[0], width=w, height=h, alpha=False)
	image.pixels.foreach_set(out.ravel())
	image.filepath_raw = out_path
	image.file_format = "JPEG"
	image.save(filepath=out_path, quality=JPEG_QUALITY)
	bpy.data.images.remove(image)
	for row in rows:
		for path in row:
			os.remove(path)
