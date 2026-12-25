import sys
from PIL import Image
def bucket(c):
    r,g,b = c[:3]
    def near(t, tol=12): return abs(r-t[0])<=tol and abs(g-t[1])<=tol and abs(b-t[2])<=tol
    if r>=250 and g>=250 and b>=250: return " "  # surface white
    if near((246,247,249), 2): return "#"   # sidebar bg
    if near((229,72,77), 25): return "R"  # relation colour
    if near((244,180,182), 18): return "r"  # uncertain tint
    if near((46,107,230), 40): return "B"  # accent
    if near((27,33,48), 30): return "p"    # primary fill
    if near((227,231,236), 10): return "."  # hairline border
    if near((203,210,219), 12): return "-"  # strong border
    if near((102,112,133), 25): return "t"  # muted text
    if r<70 and g<70 and b<80: return "@"    # black text
    return "+"
im = Image.open(sys.argv[1]).convert("RGB")
x0,y0,x1,y1 = (int(v) for v in sys.argv[3:7]) if len(sys.argv)>6 else (0,0,im.size[0],im.size[1])
im = im.crop((x0,y0,x1,y1))
cols = int(sys.argv[2]) if len(sys.argv)>2 else 100
rows = max(1, int(cols*im.size[1]/im.size[0]/2))
sm = im.resize((cols,rows), Image.BOX)
print(im.size, cols, rows)
for y in range(rows):
    print("".join(bucket(sm.getpixel((x,y))) for x in range(cols)))