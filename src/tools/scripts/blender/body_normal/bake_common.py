"""Shared helpers for the clean B bake's numpy steps (step2_masks.py, step3_compose.py). Plain Python 3 + numpy, scipy,
opencv, Pillow. Every array is in image rows (row 0 = top = v 1), as the PNGs are."""
import json
from pathlib import Path

import cv2
import numpy as np
from PIL import Image

PAD_DILATE_STEPS = 8          # working/new_models/textures/pad.py: exact dilation first, push-pull for the rest


def load_rgb(path):
	return np.asarray(Image.open(path).convert("RGB")).astype(np.float64) / 255.0


def load_grey(path):
	return np.asarray(Image.open(path).convert("L")).astype(np.float64) / 255.0


def save_grey(path, a):
	Image.fromarray(np.clip(np.round(a * 255.0), 0, 255).astype(np.uint8), "L").save(path, optimize=True)


def save_normal(path, v):
	Image.fromarray(np.clip(np.round((v * 0.5 + 0.5) * 255.0), 0, 255).astype(np.uint8), "RGB").save(path, optimize=True)


def decode_normal(rgb):
	v = rgb * 2.0 - 1.0
	return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-9)


def unit(v):
	return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-9)


def frame(texels):
	"""the per-texel tangent frame the shader builds: N, T orthogonalised against N, B = cross(N, T) * sign"""
	n = unit(texels["nrm"].astype(np.float64))
	t = texels["tan"].astype(np.float64)
	t = unit(t - n * np.sum(n * t, axis=-1, keepdims=True))
	b = np.cross(n, t) * texels["sgn"][..., None]
	return t, b, n


def to_object(v, t, b, n):
	return unit(t * v[..., 0:1] + b * v[..., 1:2] + n * v[..., 2:3])


def to_tangent(o, t, b, n):
	return np.stack([np.sum(o * t, -1), np.sum(o * b, -1), np.sum(o * n, -1)], -1)


def edge_pad(values, mask):
	"""fill every texel outside mask from the islands: PAD_DILATE_STEPS exact 3x3 dilations, then push-pull (as pad.py)"""
	h, w = mask.shape
	m = mask.astype(np.float32)
	c = values.astype(np.float32) * m[..., None]
	for _ in range(PAD_DILATE_STEPS):
		mb = cv2.blur(m, (3, 3))
		cb = cv2.blur(c, (3, 3)).reshape(h, w, -1)
		new = (m == 0) & (mb > 0)
		c[new] = cb[new] / mb[new][:, None]
		m[new] = 1.0
	levels = [(c * m[..., None], m)]
	while levels[-1][1].shape[0] > 1:
		cp, mp = levels[-1]
		s = cp.shape[0] // 2
		levels.append((cv2.resize(cp, (s, s), interpolation=cv2.INTER_AREA).reshape(s, s, -1),
			cv2.resize(mp, (s, s), interpolation=cv2.INTER_AREA)))
	fill = levels[-1][0].reshape(1, 1, -1) / max(float(levels[-1][1].ravel()[0]), 1e-6)
	for cp, mp in reversed(levels[:-1]):
		size = cp.shape[0]
		up = cv2.resize(fill, (size, size), interpolation=cv2.INTER_LINEAR).reshape(size, size, -1)
		have = mp > 1e-4
		cur = up.copy()
		cur[have] = cp[have] / mp[have][:, None]
		fill = cur
	out = values.astype(np.float64).copy()
	out[~mask] = fill[~mask]
	return out


def read_json(path):
	return json.loads(Path(path).read_text(encoding="utf-8"))


def write_json(path, data):
	Path(path).write_text(json.dumps(data, indent="\t") + "\n", encoding="utf-8")
