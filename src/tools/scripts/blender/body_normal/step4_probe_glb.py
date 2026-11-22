"""Step 4 of the clean B bake (Blender 5.2, headless): a probe GLB of the game body carrying a normal map, for the
render harness (the exporter does the same inside export_player_glb.py: see implementation.md).

inputs   <build>/<sex>_game_body<tag>.blend   (step 1)
         <normal png>                          (step 3, or old B's map)
output   <out glb>   armature + skinned body, TEXCOORD_0 + TANGENT (MikkTSpace), base colour flat, normal map

usage: blender -b --factory-startup -P step4_probe_glb.py -- <sex> <normal png> <out glb> [--tag T] [--build DIR]
"""
import os
import sys

import bpy

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", "..", ".."))  # src/tools/scripts/blender/body_normal -> root


def main():
	args = sys.argv[sys.argv.index("--") + 1:]
	sex, normal_png, out_glb = args[0], os.path.abspath(args[1]), os.path.abspath(args[2])
	opt = lambda k, d: args[args.index(k) + 1] if k in args else d
	build = os.path.abspath(opt("--build", os.path.join(REPO, ".claude", "scratch", "body_normal", "build")))
	bpy.ops.wm.open_mainfile(filepath=os.path.join(build, "%s_game_body%s.blend" % (sex, opt("--tag", ""))))
	body = bpy.data.objects["body"]
	arm = next(o for o in bpy.data.objects if o.type == "ARMATURE")
	mat = body.data.materials[0]
	mat.use_nodes = True
	nodes, links = mat.node_tree.nodes, mat.node_tree.links
	bsdf = nodes.get("Principled BSDF")
	img = bpy.data.images.load(normal_png)
	img.colorspace_settings.name = "Non-Color"
	tex = nodes.new("ShaderNodeTexImage")
	tex.image = img
	nmap = nodes.new("ShaderNodeNormalMap")
	links.new(tex.outputs["Color"], nmap.inputs["Color"])
	links.new(nmap.outputs["Normal"], bsdf.inputs["Normal"])
	if "--base" in args:
		# diagnostics only: a greyscale (a mask) as base colour, rendered with the harness's luma albedo
		btex = nodes.new("ShaderNodeTexImage")
		btex.image = bpy.data.images.load(os.path.abspath(opt("--base", "")))
		links.new(btex.outputs["Color"], bsdf.inputs["Base Color"])
	bpy.ops.object.select_all(action="DESELECT")
	arm.select_set(True)
	body.select_set(True)
	bpy.context.view_layer.objects.active = body
	bpy.ops.export_scene.gltf(filepath=out_glb, export_format="GLB", use_selection=True, export_animations=False,
		export_texcoords=True, export_normals=True, export_tangents=True, export_materials="EXPORT", export_skins=True,
		export_image_format="AUTO", export_yup=True)
	print("step4", sex, out_glb, os.path.getsize(out_glb))


if __name__ == "__main__":
	main()
