"""The item fitter: fits 3D item meshes onto the exported player bodies and checks them (export_item_glb.py drives it).

Modules by concern:
  glb       read and write .glb files, accessors as numpy arrays (standard library + numpy; no Blender)
  zones     the cover zone table and the per-face zone split shared by the bodies and the items (no Blender)
  scene     the body in Blender: import, clips, the fit pose, fists, skinning matrices
  shape     mesh geometry: BVH trees, wrap and push, smoothing, weight transfer
  grip      handles and the hand closing on them
  fit       one item onto one body (rigid in a hand, soft conformed)
  writer    the item .glb on the body's skeleton (inverse binds byte for byte)
  gate      the export gate: integrity, stretch, clip check, cell extent, covers, the ratchet
  preview   the report's picture at the game camera
"""
