"""Many screenshots on one page:  python tools/sheet.py OUT.png [-c COLUMNS] [-s SCALE] PICTURE_OR_FOLDER..."""
import argparse
import glob
import os
from PIL import Image, ImageDraw

ap = argparse.ArgumentParser()
ap.add_argument("out")
ap.add_argument("inputs", nargs="+")
ap.add_argument("-c", type=int, default=4)
ap.add_argument("-s", type=float, default=1)
args = ap.parse_args()
files = [f for p in args.inputs for f in (sorted(glob.glob(os.path.join(p, "*.bmp"))) if os.path.isdir(p) else [p])]
pictures = [Image.open(f).convert("RGB") for f in files]
w, h = (int(max(p.size[i] for p in pictures) * args.s) for i in (0, 1))
rows = -(-len(files) // args.c)
page = Image.new("RGB", (args.c * (w + 4), rows * (h + 14)), (60, 60, 60))
draw = ImageDraw.Draw(page)
for i, (f, p) in enumerate(zip(files, pictures)):
    x, y = i % args.c * (w + 4), i // args.c * (h + 14)
    page.paste(p.resize((int(p.width * args.s), int(p.height * args.s)), Image.NEAREST), (x, y + 12))
    draw.text((x + 2, y), os.path.splitext(os.path.basename(f))[0], (255, 255, 255))
page.save(args.out)
