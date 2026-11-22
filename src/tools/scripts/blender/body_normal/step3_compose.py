"""Step 3 of the clean B bake: compose the shipped 512 tangent-space normal map. Deterministic.

  1. the 1024 Tripo bake: wrong hits (tilt past BAD_TILT_DEG) -> flat; 2 x 2 average over the covered texels -> 512
  2. to object space on the body's own frame (N, T orthogonalised, B = cross(N, T) * sign: what the shader builds);
     detail d = baked normal - vertex normal
  3. sharp mask < 1: d blends toward its 3D low-pass (Gaussian LOWPASS_SIGMA_M over the surface, seam-free)
  4. detail mask: d scaled by the mask (0 = the flat vertex normal), n = normalize(N + d)
  5. back to tangent space, z kept >= MIN_Z; edge-padded outside the islands (pad.py push-pull); 8-bit PNG

inputs   <build>/<sex>_tripo_<src>_1024.png, <build>/<sex>_texels.npz,
         <masks>/<sex>_detail_mask.png, <masks>/<sex>_sharp_mask.png
outputs  <out>/<sex>_normal_512.png, <out>/<sex>_normal_512.json

usage: python step3_compose.py <sex> [--src nm|geo] [--build DIR] [--masks DIR] [--out DIR] [--no-masks]
"""
import argparse
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree

import bake_common as bc

HERE = Path(__file__).resolve().parent
WORK = HERE.parents[4] / ".claude" / "scratch" / "body_normal"  # intermediates, never next to the scripts
BAD_TILT_DEG = 70.0
LOWPASS_SIGMA_M = 0.012          # 1.2 cm: the shoulder-blade swirls (2-4 cm) keep < 25%, the back masses (8-15 cm) > 75%
LOWPASS_RADIUS_SIGMAS = 3.0
MIN_Z = 0.05


def downsample(v1024, cover1024):
	h = v1024.shape[0] // 2
	w = cover1024.astype(np.float64)[..., None]
	s = (v1024 * w).reshape(h, 2, h, 2, 3).sum(axis=(1, 3))
	c = w.reshape(h, 2, h, 2, 1).sum(axis=(1, 3))
	out = np.where(c > 0, s / np.maximum(c, 1e-9), np.array([0.0, 0.0, 1.0]))
	return bc.unit(out)


def lowpass_detail(d, pos, cover, where, sigma):
	"""Gaussian-weighted mean of the object-space detail over the 3D surface neighbourhood, at the texels in `where`"""
	idx = np.flatnonzero(cover.ravel())
	pts = pos.reshape(-1, 3)[idx]
	dd = d.reshape(-1, 3)[idx]
	tree = cKDTree(pts)
	out = d.copy().reshape(-1, 3)
	targets = np.flatnonzero((where & cover).ravel())
	radius = sigma * LOWPASS_RADIUS_SIGMAS
	for t, nb in zip(targets, tree.query_ball_point(pos.reshape(-1, 3)[targets], r=radius)):
		nb = np.asarray(nb)
		w = np.exp(-np.sum((pts[nb] - pos.reshape(-1, 3)[t]) ** 2, -1) / (2.0 * sigma ** 2))
		out[t] = (dd[nb] * w[:, None]).sum(0) / w.sum()
	return out.reshape(d.shape)


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("sex")
	ap.add_argument("--src", default="nm")
	ap.add_argument("--build", default=str(WORK / "build"))
	ap.add_argument("--masks", default=str(WORK / "masks"))
	ap.add_argument("--out", default=str(WORK / "maps"))
	ap.add_argument("--name", default=None)
	ap.add_argument("--no-masks", action="store_true")
	ap.add_argument("--lp-sigma", type=float, default=LOWPASS_SIGMA_M)
	a = ap.parse_args()
	build, masks, out = Path(a.build), Path(a.masks), Path(a.out)
	out.mkdir(parents=True, exist_ok=True)
	tx = dict(np.load(build / ("%s_texels.npz" % a.sex)))
	cover, c1024 = tx["cover"], tx["cover1024"]
	raw = bc.decode_normal(bc.load_rgb(build / ("%s_tripo_%s_1024.png" % (a.sex, a.src))))
	bad = (raw[..., 2] < np.cos(np.radians(BAD_TILT_DEG))) & c1024
	raw[bad] = (0.0, 0.0, 1.0)
	v = downsample(raw, c1024)
	t, b, n = bc.frame(tx)
	o = bc.to_object(v, t, b, n)
	d = o - n
	if a.no_masks:
		detail = np.ones(cover.shape)
		sharp = np.ones(cover.shape)
	else:
		detail = bc.load_grey(masks / ("%s_detail_mask.png" % a.sex))
		sharp = bc.load_grey(masks / ("%s_sharp_mask.png" % a.sex))
	soft = (sharp < 0.999) & cover
	if soft.any():
		d_lp = lowpass_detail(d, tx["pos"].astype(np.float64), cover, soft, a.lp_sigma)
		d = sharp[..., None] * d + (1.0 - sharp[..., None]) * d_lp
	d = d * detail[..., None]
	o = bc.unit(n + d)
	v = bc.to_tangent(o, t, b, n)
	v[..., 2] = np.maximum(v[..., 2], MIN_Z)
	v = bc.unit(v)
	v[~cover] = (0.0, 0.0, 1.0)
	v = bc.unit(bc.edge_pad(v, cover))
	name = a.name or ("%s_normal_512" % a.sex)
	bc.save_normal(out / (name + ".png"), v)
	tilt = np.degrees(np.arccos(np.clip(v[..., 2][cover], -1, 1)))
	step1 = bc.read_json(build / ("%s_step1.json" % a.sex))
	report = {"sex": a.sex, "uv_sha256": step1["uv_sha256"], "unwrap": {"angle_deg": step1["angle_deg"], "island_margin": step1["margin"],
		"margin_method": step1["margin_method"], "islands": step1.get("islands")},
		"src": a.src, "masks": not a.no_masks, "wrong_hits_1024": round(float(bad.sum() / c1024.sum()), 4),
		"tilt_deg_p50": round(float(np.median(tilt)), 2), "tilt_deg_p90": round(float(np.percentile(tilt, 90)), 2),
		"lowpassed_texels": int(soft.sum())}
	bc.write_json(out / (name + ".json"), report)
	print("step3", name, report)


if __name__ == "__main__":
	main()
