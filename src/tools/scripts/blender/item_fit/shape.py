"""Mesh geometry for the fit: BVH trees, wrapping onto the skin, pushing out, smoothing and weight transfer."""

import bmesh
import numpy
from mathutils import Vector
from mathutils.kdtree import KDTree
from mathutils.bvhtree import BVHTree

# a vertex this close to the surface has no reliable outward direction: the surface normal is used instead
DIRECTION_MIN_M = 1e-4


def tree(points, faces):
	return BVHTree.FromPolygons([Vector(p) for p in points], [tuple(int(i) for i in f) for f in faces])


def tree_of(P, T, vertex_mask=None):
	"""A tree over the triangles touching vertex_mask (all when None); returns (tree, those triangles)."""
	tris = T if vertex_mask is None else T[vertex_mask[T].any(1)]
	return tree(P, tris), tris


def combined_tree(parts):
	"""parts = [(points, faces)] -> one tree over all of them."""
	points, faces, base = [], [], 0
	for P, F in parts:
		points.extend(P)
		faces.extend([tuple(int(i) + base for i in f) for f in F])
		base += len(P)
	return tree(points, faces)


def outward(point, location, normal, distance):
	away = point - location
	if away.dot(normal) >= 0.0 and distance > DIRECTION_MIN_M:
		return away.normalized(), True
	return normal, away.dot(normal) >= 0.0


def push_out(V, surface, offset):
	"""Every vertex inside the surface or nearer than offset is moved out to offset along the surface normal."""
	moved = 0
	for i in range(len(V)):
		location, normal, _index, distance = surface.find_nearest(Vector(V[i]))
		if location is None:
			continue
		if (Vector(V[i]) - location).dot(normal) < 0.0 or distance < offset:
			V[i] = (location + normal * offset)[:]
			moved += 1
	return moved


def wrap(V, surface, alpha, offset, keep, fold_max):
	"""Conform to the surface: each vertex goes to offset off its nearest surface point plus keep of its own gap
	(at most fold_max), blended by alpha (a number or one per vertex)."""
	for i in range(len(V)):
		a = alpha[i] if hasattr(alpha, "__len__") else alpha
		if a <= 0:
			continue
		point = Vector(V[i])
		location, normal, _index, distance = surface.find_nearest(point)
		if location is None:
			continue
		direction, outside = outward(point, location, normal, distance)
		gap = min(distance, fold_max) if outside else 0.0
		target = location + direction * (offset + keep * gap)
		V[i] = point.lerp(target, a)[:]


def neighbours(mesh):
	out = [[] for _ in mesh.vertices]
	for edge in mesh.edges:
		a, b = edge.vertices
		out[a].append(b)
		out[b].append(a)
	return out


def weld_groups(V, distance):
	"""Lists of vertex indices within distance of one another (chained), only those with more than one member: the
	copies of a vertex at a UV or zone seam. A KD-tree, not a rounding grid, so two copies a hair apart either side of
	a grid line still meet."""
	tree = KDTree(len(V))
	for i, p in enumerate(V):
		tree.insert(Vector(p), i)
	tree.balance()
	parent = list(range(len(V)))

	def root(i):
		while parent[i] != i:
			parent[i] = parent[parent[i]]
			i = parent[i]
		return i

	for i, p in enumerate(V):
		for _co, j, _d in tree.find_range(Vector(p), distance):
			a, b = root(i), root(j)
			if a != b:
				parent[max(a, b)] = min(a, b)
	out = {}
	for i in range(len(V)):
		out.setdefault(root(i), []).append(i)
	return [members for members in out.values() if len(members) > 1]


def smooth_positions(V, near, iterations, factor, mask=None):
	for _ in range(iterations):
		mean = numpy.array([V[n].mean(0) if n else V[i] for i, n in enumerate(near)])
		f = factor if mask is None else factor * mask[:, None]
		V[:] = V * (1 - f) + mean * f


def barycentric(p, a, b, c):
	v0, v1, v2 = b - a, c - a, p - a
	d00, d01, d11 = v0 @ v0, v0 @ v1, v1 @ v1
	d20, d21 = v2 @ v0, v2 @ v1
	den = d00 * d11 - d01 * d01
	if abs(den) < 1e-12:
		return numpy.array([1.0, 0.0, 0.0])
	v = (d11 * d20 - d01 * d21) / den
	w = (d00 * d21 - d01 * d20) / den
	return numpy.clip(numpy.array([1 - v - w, v, w]), 0, 1)


def transfer_weights(V, P, surface, tris, W):
	"""Each vertex takes the barycentric blend of the weights of its nearest surface triangle."""
	out = numpy.zeros((len(V), W.shape[1]))
	for i in range(len(V)):
		location, _normal, index, _distance = surface.find_nearest(Vector(V[i]))
		if location is None:
			continue
		t = tris[index]
		out[i] = barycentric(numpy.array(location[:]), P[t[0]], P[t[1]], P[t[2]]) @ W[t]
	return out


def limit_weights(W, count):
	"""At most count influences per vertex (the largest kept), normalised to sum 1."""
	W = W.copy()
	for i in range(len(W)):
		row = W[i]
		if numpy.count_nonzero(row) > count:
			cut = numpy.sort(row)[-count]
			row[row < cut] = 0
			if numpy.count_nonzero(row) > count:
				keep = numpy.argsort(row)[-count:]
				trimmed = numpy.zeros_like(row)
				trimmed[keep] = row[keep]
				row = trimmed
		total = row.sum()
		W[i] = row / total if total > 0 else row
	return W


def box_fit(V, low, high):
	"""Scale and move V per axis so its bounding box becomes [low, high]; returns (V, scales)."""
	lo, hi = V.min(0), V.max(0)
	scale = (numpy.array(high) - numpy.array(low)) / numpy.maximum(hi - lo, 1e-6)
	centre_src = (lo + hi) / 2
	centre_dst = (numpy.array(low) + numpy.array(high)) / 2
	return (V - centre_src) * scale + centre_dst, scale


def region_mask(W, names, keys, exclude=()):
	"""Vertices whose dominant bone's name holds one of keys (and none of exclude)."""
	columns = [i for i, n in enumerate(names) if any(k in n for k in keys) and not any(e in n for e in exclude)]
	return numpy.isin(W.argmax(1), columns)


def region_box(P, mask, z_low, z_high, margin_xy):
	chosen = P[mask & (P[:, 2] >= z_low) & (P[:, 2] <= z_high)]
	lo, hi = chosen.min(0), chosen.max(0)
	centre = (lo + hi) / 2
	half = (hi - lo) / 2 * margin_xy
	return numpy.array([centre[0] - half[0], centre[1] - half[1], z_low]), numpy.array([centre[0] + half[0], centre[1] + half[1], z_high])


def signed_distance(V, surface):
	out = numpy.full(len(V), 1.0)
	for i in range(len(V)):
		location, normal, _index, distance = surface.find_nearest(Vector(V[i]))
		if location is None:
			continue
		out[i] = distance if (Vector(V[i]) - location).dot(normal) >= 0 else -distance
	return out


def get_V(obj):
	out = numpy.empty(len(obj.data.vertices) * 3)
	obj.data.vertices.foreach_get("co", out)
	return out.reshape(-1, 3)


def set_V(obj, V):
	obj.data.vertices.foreach_set("co", numpy.ascontiguousarray(V, dtype=numpy.float64).reshape(-1))
	obj.data.update()


def delete_faces(obj, kill_face):
	"""Delete the faces where kill_face(bmesh face) is true and the vertices left loose; returns the count."""
	mesh = bmesh.new()
	mesh.from_mesh(obj.data)
	kill = [f for f in mesh.faces if kill_face(f)]
	bmesh.ops.delete(mesh, geom=kill, context="FACES")
	loose = [v for v in mesh.verts if not v.link_faces]
	bmesh.ops.delete(mesh, geom=loose, context="VERTS")
	mesh.to_mesh(obj.data)
	mesh.free()
	return len(kill)


def edge_runs_forward(face, edge):
	"""Does face walk edge from its first vertex to its second?"""
	a, b = edge.verts
	loop = next(l for l in face.loops if l.vert == a)
	return loop.link_loop_next.vert == b


def orient_pieces(mesh, away):
	"""Consistent winding per connected piece (across manifold edges), then each piece turned so its area-weighted
	normals agree with away(centre) -> outward Vector. Edits the bmesh; returns {"flipped": faces reversed,
	"pieces": n, "conflicts": manifold edges left inconsistent (a non-orientable piece)}."""
	mesh.faces.ensure_lookup_table()
	mesh.normal_update()
	flip = {}
	pieces = []
	for start in mesh.faces:
		if start.index in flip:
			continue
		flip[start.index] = False
		piece, stack = [start], [start]
		while stack:
			f = stack.pop()
			for e in f.edges:
				if len(e.link_faces) != 2:
					continue
				g = e.link_faces[0] if e.link_faces[1] == f else e.link_faces[1]
				if g.index in flip:
					continue
				# g must walk the shared edge against f's (corrected) direction
				f_forward = edge_runs_forward(f, e) != flip[f.index]
				flip[g.index] = edge_runs_forward(g, e) == f_forward
				piece.append(g)
				stack.append(g)
		pieces.append(piece)
	for piece in pieces:
		vote = 0.0
		for f in piece:
			sign = -1.0 if flip[f.index] else 1.0
			vote += sign * f.calc_area() * f.normal.dot(away(f.calc_center_median()))
		if vote < 0.0:
			for f in piece:
				flip[f.index] = not flip[f.index]
	reverse = [f for f in mesh.faces if flip[f.index]]
	bmesh.ops.reverse_faces(mesh, faces=reverse)
	mesh.normal_update()
	conflicts = 0
	for e in mesh.edges:
		if len(e.link_faces) == 2 and edge_runs_forward(e.link_faces[0], e) == edge_runs_forward(e.link_faces[1], e):
			conflicts += 1
	return {"flipped": len(reverse), "pieces": len(pieces), "conflicts": conflicts}
