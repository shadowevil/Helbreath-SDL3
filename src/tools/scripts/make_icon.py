"""Bake src/client/resources/helbreath.ico from helbreath_icon.png (Lanczos downscales)."""
import sys
import time
from pathlib import Path

from PIL import Image

ICON_SIZES = (16, 24, 32, 48, 64, 128, 256)
ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "src" / "client" / "resources" / "helbreath_icon.png"
TARGET = ROOT / "src" / "client" / "resources" / "helbreath.ico"


def main() -> int:
    start = time.perf_counter()
    base = Image.open(SOURCE).convert("RGBA")
    frames = [base.resize((s, s), Image.LANCZOS) for s in ICON_SIZES]
    frames[-1].save(TARGET, format="ICO", sizes=[(s, s) for s in ICON_SIZES], append_images=frames[:-1])
    ms = (time.perf_counter() - start) * 1000.0
    print(f"baked {TARGET.name}: {len(ICON_SIZES)} sizes, {TARGET.stat().st_size} bytes, {ms:.0f} ms")
    return 0


if __name__ == "__main__":
    sys.exit(main())
