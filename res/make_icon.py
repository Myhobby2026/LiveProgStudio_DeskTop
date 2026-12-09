"""Build desktop/res/app.ico from the generated source art.

Run from this folder:  python make_icon.py
Requires Pillow.
"""
from pathlib import Path

from PIL import Image

HERE = Path(__file__).resolve().parent
SOURCE = HERE / "app_icon_source.jpg"
TARGET = HERE / "app.ico"
SIZES = [(256, 256), (128, 128), (64, 64), (48, 48), (32, 32), (24, 24), (16, 16)]


def trim_border(img: Image.Image, tolerance: int = 18) -> Image.Image:
    """Crop the white matte around the rounded-square artwork."""
    rgb = img.convert("RGB")
    w, h = rgb.size
    px = rgb.load()

    def is_matte(x: int, y: int) -> bool:
        r, g, b = px[x, y]
        return r > 255 - tolerance and g > 255 - tolerance and b > 255 - tolerance

    left = 0
    while left < w and all(is_matte(left, y) for y in range(0, h, max(1, h // 64))):
        left += 1
    right = w - 1
    while right > left and all(is_matte(right, y) for y in range(0, h, max(1, h // 64))):
        right -= 1
    top = 0
    while top < h and all(is_matte(x, top) for x in range(0, w, max(1, w // 64))):
        top += 1
    bottom = h - 1
    while bottom > top and all(is_matte(x, bottom) for x in range(0, w, max(1, w // 64))):
        bottom -= 1

    pad = max(2, (right - left + 1) // 64)
    box = (max(0, left - pad), max(0, top - pad), min(w, right + 1 + pad), min(h, bottom + 1 + pad))
    cropped = img.crop(box)
    # Square it up so no size ends up stretched.
    side = max(cropped.size)
    square = Image.new("RGB", (side, side), (9, 10, 16))
    square.paste(cropped, ((side - cropped.width) // 2, (side - cropped.height) // 2))
    return square


def main() -> None:
    art = trim_border(Image.open(SOURCE))
    frames = [art.resize(size, Image.LANCZOS) for size in SIZES]
    frames[0].save(TARGET, format="ICO", sizes=SIZES, append_images=frames[1:])
    print(f"wrote {TARGET} ({TARGET.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
