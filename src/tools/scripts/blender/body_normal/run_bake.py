"""The clean B bake, end to end, both sexes. Deterministic: a re-run reproduces the PNGs byte for byte.

  step 1  step1_bake.py (Blender)   FBX + Tripo GLB         -> build/<sex>_game_body.blend, _tripo_nm_1024.png,
                                                               _tripo_geo_1024.png, _tripo_albedo_1024.png, _texels.npz,
                                                               _step1.json
  step 2  step2_masks.py            build/*                 -> masks/<sex>_detail_mask.png, _sharp_mask.png, _masks.json
                                                               (skipped with --keep-masks: hand-edited masks survive)
  step 3  step3_compose.py          build/* + masks/*       -> maps/<sex>_normal_512.png, _normal_512.json
  step 4  step4_probe_glb.py        build/*.blend + maps/*  -> glb/<sex>_clean.glb (render probe only; --probe)

Folders are under --root (default: .claude/scratch/body_normal). build/ and glb/ are intermediates.

usage: python run_bake.py [--sexes male,female] [--root DIR] [--keep-masks] [--probe] [--blender EXE]
"""
import argparse
import hashlib
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
WORK = HERE.parents[4] / ".claude" / "scratch" / "body_normal"
BLENDER = r"C:\Program Files\Blender Foundation\Blender 5.2\blender.exe"
SOURCE = "nm"                     # the Tripo bake with its own normal map: +0.4 to +1.0 definition over geometry only


def run(cmd):
	r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
	tail = [l for l in r.stdout.splitlines() if l.startswith(("step1", "step2", "step3", "step4"))]
	print("\n".join(l[:160] for l in tail))
	if r.returncode != 0 or not tail:
		sys.exit("failed: %s\n%s" % (" ".join(cmd[:4]), (r.stderr or r.stdout)[-2000:]))


def blender(exe, script, *args):
	run([exe, "-b", "--factory-startup", "-P", str(HERE / script), "--"] + list(args))


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("--sexes", default="male,female")
	ap.add_argument("--root", default=str(WORK))
	ap.add_argument("--keep-masks", action="store_true")
	ap.add_argument("--probe", action="store_true")
	ap.add_argument("--blender", default=BLENDER)
	a = ap.parse_args()
	root = Path(a.root)
	build, masks, out, glb = root / "build", root / "masks", root / "maps", root / "glb"
	for sex in a.sexes.split(","):
		blender(a.blender, "step1_bake.py", sex, "--out", str(build))
		if not (a.keep_masks and (masks / ("%s_detail_mask.png" % sex)).is_file()):
			run([sys.executable, str(HERE / "step2_masks.py"), sex, "--build", str(build), "--masks", str(masks), "--src", SOURCE])
		run([sys.executable, str(HERE / "step3_compose.py"), sex, "--src", SOURCE, "--build", str(build), "--masks", str(masks),
			"--out", str(out)])
		if a.probe:
			glb.mkdir(parents=True, exist_ok=True)
			blender(a.blender, "step4_probe_glb.py", sex, str(out / ("%s_normal_512.png" % sex)), str(glb / ("%s_clean.glb" % sex)),
				"--build", str(build))
		for p in (out / ("%s_normal_512.png" % sex), masks / ("%s_detail_mask.png" % sex), masks / ("%s_sharp_mask.png" % sex)):
			print("sha256 %s %s" % (hashlib.sha256(p.read_bytes()).hexdigest()[:16], p.name))


if __name__ == "__main__":
	main()
