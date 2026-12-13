#!/usr/bin/env python3
"""SVG から PNG と ICO を作る（Pillow と、Edge・Chrome・Chromium のどれかが必要）

使い方：python build_icons.py [ブラウザーの実行ファイル]
"""
import io
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile

from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
SIZES = (16, 20, 24, 32, 40, 48, 64, 128, 256, 512)
BROWSERS = (r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe", r"C:\Program Files\Google\Chrome\Application\chrome.exe",
            "google-chrome", "chromium", "chromium-browser")


def source(size):
    """小さい寸法では細い線がつぶれるため、簡単にした絵を使う"""
    return "pagiseal_tiny.svg" if size <= 24 else "pagiseal_small.svg" if size <= 40 else "pagiseal.svg"


def render(browser):
    """全部の寸法を 1 枚に並べて描き、切り分ける"""
    body, x, places = "", 0, {}
    for size in SIZES:
        uri = (HERE / source(size)).as_uri()
        body += f'<img src="{uri}" style="position:absolute;left:{x}px;top:0;width:{size}px;height:{size}px">'
        places[size] = (x, 0, x + size, size)
        x += size + 8
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        page, shot = pathlib.Path(folder, "icons.html"), pathlib.Path(folder, "icons.png")
        page.write_text(f'<body style="margin:0">{body}</body>', encoding="utf-8")
        subprocess.run([browser, "--headless", "--disable-gpu", f"--user-data-dir={folder}/profile", "--force-device-scale-factor=1",
                        "--default-background-color=00000000", f"--window-size={x},700", f"--screenshot={shot}", page.as_uri()],
                       check=True, capture_output=True)
        sheet = Image.open(shot).convert("RGBA")
    return {size: sheet.crop(box) for size, box in places.items()}


def write_ico(path, images):
    """256px は PNG、ほかは古いソフトでも読めるビットマップで入れる"""
    entries, data = b"", b""
    start = 6 + 16 * len(images)
    for image in images:
        buffer = io.BytesIO()
        image.save(buffer, "ICO", sizes=[image.size], bitmap_format="png" if image.width >= 256 else "bmp")
        single = buffer.getvalue()
        length, offset = struct.unpack("<II", single[14:22])
        entries += single[6:18] + struct.pack("<I", start + len(data))
        data += single[offset:offset + length]
    path.write_bytes(struct.pack("<HHH", 0, 1, len(images)) + entries + data)


def main():
    browser = next((p for p in sys.argv[1:2] or map(shutil.which, BROWSERS) if p), None)
    if not browser:
        sys.exit("Edge・Chrome・Chromium が見つかりません。実行ファイルの場所を指定してください。")
    images = render(browser)
    for size, image in images.items():
        image.save(HERE / f"pagiseal_{size}.png", optimize=True)
    write_ico(HERE / "pagiseal.ico", [images[s] for s in SIZES if s <= 256])


main()
