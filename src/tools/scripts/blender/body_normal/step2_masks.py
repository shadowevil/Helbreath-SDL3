"""Step 2 of the clean B bake: author the two masks (greyscale, 512, the game body's UVs). Deterministic.

Convention (as the skin and underwear masks): white = Tripo detail, black = fallback, grey = blend.
  <sex>_detail_mask.png   black = flat (the game body's own vertex normal: today's look)
  <sex>_sharp_mask.png    black = the Tripo detail low-passed (step 3, LOWPASS_SIGMA_M), white = as baked
A region is a hard CORE (rest-pose rules on the body's own landmarks); the mask is the smoothstep of the 3D surface
distance to the core over the region's feather, so it is continuous across UV seams. The PNGs may be touched up by
hand afterwards: step 3 reads only the PNGs. Outside the islands the masks are edge-padded (no meaning there).

inputs   <build>/<sex>_texels.npz, <build>/<sex>_step1.json (landmarks),
         <build>/<sex>_tripo_albedo_1024.png (the Tripo's sculpted underwear), <build>/<sex>_tripo_<src>_1024.png
outputs  <masks>/<sex>_detail_mask.png, <masks>/<sex>_sharp_mask.png, <masks>/<sex>_masks.json (core sizes)

usage: python step2_masks.py <sex> [--build DIR] [--masks DIR] [--src nm|geo]
"""
import argparse
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree

import bake_common as bc

HERE = Path(__file__).resolve().parent
WORK = HERE.parents[4] / ".claude" / "scratch" / "body_normal"  # intermediates, never next to the scripts
BAD_TILT_DEG = 70.0              # a bake texel tilted this far off the body is a wrong hit
MIN_ISLAND_TEXELS = 64           # islands smaller than 8 x 8 texels at 512 carry no usable detail (fingers, toes, ears)
CLOTH_MIN = 0.7                  # the Tripo's sculpted underwear: near-white, low chroma (the viewer's cloth test)
CLOTH_CHROMA = 0.16
FEATHER_M = {"head": 0.03, "hands": 0.03, "feet": 0.03, "islands": 0.02, "wrong_hits": 0.015, "tripo_cloth": 0.025,
	"groin": 0.04, "chest": 0.05, "shoulder_blades": 0.05}
PART_WEIGHT = 0.5                # a texel belongs to the head / hands / feet when most of its skin weight is there
CHEST_SEXES = ("female",)                         # user rule: no sexual anatomy, just the general sense
SHOULDER_BLADE_SEXES = ("male",)


def smoothstep(e0, e1, x):
	t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
	return t * t * (3.0 - 2.0 * t)


def cores(sex, tx, lm, cloth, bad):
	"""hard fallback regions, each a boolean over the covered texels (rest pose, Blender axes: z up, front = -y)"""
	p = tx["pos"].astype(np.float64)
	x, y, z = p[..., 0], p[..., 1], p[..., 2]
	L = {k: np.array(v) for k, v in lm.items()}
	out = {}
	# head, hands and feet: the texels bound mostly to those bones (the body's own skin weights)
	for part in ("head", "hands", "feet"):
		out[part] = tx["part_" + part] > PART_WEIGHT
	isl = tx["island"]
	counts = np.bincount(isl[tx["cover"]], minlength=isl.max() + 1)
	small = np.zeros(z.shape, bool)
	small[tx["cover"]] = counts[isl[tx["cover"]]] < MIN_ISLAND_TEXELS
	out["islands"] = small
	out["wrong_hits"] = bad
	out["tripo_cloth"] = cloth
	crotch = L["LeftUpLeg"][2] - 0.10
	out["groin"] = (y < L["Hips"][1]) & (np.abs(x) < 0.09) & (z > crotch) & (z < L["Hips"][2])
	if sex in CHEST_SEXES:
		out["chest"] = (y < L["Spine2"][1] - 0.02) & (z > L["Spine1"][2]) & (z < L["Neck"][2] - 0.03) & (np.abs(x) < 0.75 * L["LeftArm"][0])
	sharp = {}
	if sex in SHOULDER_BLADE_SEXES:
		sharp["shoulder_blades"] = (y > L["Spine2"][1] + 0.03) & (z > L["Spine1"][2] + 0.02) & (z < L["LeftShoulder"][2]) & \
			(np.abs(x) > 0.02) & (np.abs(x) < 0.85 * L["LeftArm"][0])
	cover = tx["cover"]
	return {k: v & cover for k, v in out.items()}, {k: v & cover for k, v in sharp.items()}


def feathered(core_sets, tx):
	"""1 far from every core, 0 inside one, smoothstep over each core's feather (3D surface distance)"""
	cover = tx["cover"]
	pos = tx["pos"][cover].astype(np.float64)
	m = np.ones(cover.shape)
	vals = np.ones(len(pos))
	for name, core in core_sets.items():
		if not core.any():
			continue
		d, _ = cKDTree(tx["pos"][core].astype(np.float64)).query(pos, k=1, distance_upper_bound=FEATHER_M[name] * 1.01)
		d = np.where(np.isinf(d), FEATHER_M[name], d)
		vals = np.minimum(vals, smoothstep(0.0, FEATHER_M[name], d))
	m[cover] = vals
	return m


def downsample_any(flag1024):
	h = flag1024.shape[0] // 2
	return flag1024.reshape(h, 2, h, 2).any(axis=(1, 3))


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("sex")
	ap.add_argument("--build", default=str(WORK / "build"))
	ap.add_argument("--masks", default=str(WORK / "masks"))
	ap.add_argument("--src", default="nm")
	a = ap.parse_args()
	build, masks = Path(a.build), Path(a.masks)
	masks.mkdir(parents=True, exist_ok=True)
	tx = dict(np.load(build / ("%s_texels.npz" % a.sex)))
	lm = bc.read_json(build / ("%s_step1.json" % a.sex))["landmarks"]
	alb = bc.load_rgb(build / ("%s_tripo_albedo_1024.png" % a.sex))
	lo, hi = alb.min(-1), alb.max(-1)
	cloth = downsample_any((lo > CLOTH_MIN) & (hi - lo < CLOTH_CHROMA) & tx["cover1024"])
	raw = bc.decode_normal(bc.load_rgb(build / ("%s_tripo_%s_1024.png" % (a.sex, a.src))))
	bad = downsample_any((raw[..., 2] < np.cos(np.radians(BAD_TILT_DEG))) & tx["cover1024"])
	detail_cores, sharp_cores = cores(a.sex, tx, lm, cloth, bad)
	detail = feathered(detail_cores, tx)
	sharp = feathered(sharp_cores, tx)
	cover = tx["cover"]
	for name, m in (("detail", detail), ("sharp", sharp)):
		padded = bc.edge_pad(m[..., None], cover)[..., 0]
		bc.save_grey(masks / ("%s_%s_mask.png" % (a.sex, name)), padded)
	n = int(cover.sum())
	report = {"sex": a.sex, "src_for_wrong_hits": a.src, "covered_texels": n,
		"detail_cores": {k: round(float(v.sum() / n), 4) for k, v in detail_cores.items()},
		"sharp_cores": {k: round(float(v.sum() / n), 4) for k, v in sharp_cores.items()},
		"detail_mask_mean": round(float(detail[cover].mean()), 4), "detail_full_fraction": round(float((detail[cover] > 0.999).mean()), 4),
		"sharp_mask_mean": round(float(sharp[cover].mean()), 4),
		"small_islands": int((np.bincount(tx["island"][cover]) < MIN_ISLAND_TEXELS).sum()),
		"small_island_texels_off_head_hands_feet": round(float((detail_cores["islands"] & ~detail_cores["head"] & ~detail_cores["hands"]
			& ~detail_cores["feet"]).sum() / n), 4)}
	bc.write_json(masks / ("%s_masks.json" % a.sex), report)
	print("step2", a.sex, report)


if __name__ == "__main__":
	main()
