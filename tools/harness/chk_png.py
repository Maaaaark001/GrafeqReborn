import sys

from PIL import Image
im = Image.open(sys.argv[1] if len(sys.argv) > 1 else "out.png")
print(im.size, im.mode)
from collections import Counter
c = Counter(im.convert("RGB").getdata())
print(c.most_common(4))