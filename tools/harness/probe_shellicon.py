import ctypes, ctypes.wintypes as W
from collections import Counter

shell32 = ctypes.windll.shell32
user32 = ctypes.windll.user32
gdi = ctypes.windll.gdi32

class SHFILEINFO(ctypes.Structure):
    _fields_ = [("hIcon", ctypes.c_void_p), ("iIcon", ctypes.c_int),
                ("dwAttributes", W.DWORD), ("szDisplayName", W.WCHAR * 260),
                ("szTypeName", W.WCHAR * 80)]
shell32.SHGetFileInfoW.argtypes = [W.LPCWSTR, W.DWORD, ctypes.POINTER(SHFILEINFO), W.UINT, W.UINT]
shell32.SHGetFileInfoW.restype = ctypes.c_size_t

class ICONINFO(ctypes.Structure):
    _fields_ = [("fIcon", W.BOOL), ("xHotspot", W.DWORD), ("yHotspot", W.DWORD),
                ("hbmMask", ctypes.c_void_p), ("hbmColor", ctypes.c_void_p)]
user32.GetIconInfo.argtypes = [ctypes.c_void_p, ctypes.POINTER(ICONINFO)]

class BITMAP(ctypes.Structure):
    _fields_ = [("bmType", W.LONG), ("bmWidth", W.LONG), ("bmHeight", W.LONG),
                ("bmWidthBytes", W.LONG), ("bmPlanes", W.WORD), ("bmBitsPixel", W.WORD),
                ("bmBits", ctypes.c_void_p)]
gdi.GetObjectW.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p]

class BMIH(ctypes.Structure):
    _fields_ = [("biSize", W.DWORD), ("biWidth", W.LONG), ("biHeight", W.LONG),
                ("biPlanes", W.WORD), ("biBitCount", W.WORD), ("biCompression", W.DWORD),
                ("biSizeImage", W.DWORD), ("biXPelsPerMeter", W.LONG),
                ("biYPelsPerMeter", W.LONG), ("biClrUsed", W.DWORD), ("biClrImportant", W.DWORD)]
gdi.GetDIBits.argtypes = [ctypes.c_void_p, ctypes.c_void_p, W.UINT, W.UINT,
                          ctypes.c_void_p, ctypes.POINTER(BMIH), W.UINT]
user32.GetDC.restype = ctypes.c_void_p

def shell_icon(path):
    info = SHFILEINFO()
    shell32.SHGetFileInfoW(path, 0, ctypes.byref(info), ctypes.sizeof(info), 0x100)
    return info.hIcon

def dominant(hicon):
    ii = ICONINFO()
    if not hicon or not user32.GetIconInfo(hicon, ctypes.byref(ii)):
        return None
    bm = BITMAP()
    gdi.GetObjectW(ii.hbmColor, ctypes.sizeof(bm), ctypes.byref(bm))
    w, h = bm.bmWidth, bm.bmHeight
    bih = BMIH()
    bih.biSize = ctypes.sizeof(BMIH)
    bih.biWidth, bih.biHeight = w, -h
    bih.biPlanes, bih.biBitCount = 1, 32
    buf = ctypes.create_string_buffer(w * h * 4)
    gdi.GetDIBits(user32.GetDC(0), ii.hbmColor, 0, h, buf, ctypes.byref(bih), 0)
    c = Counter()
    raw = buf.raw
    for i in range(0, w * h * 4, 4):
        b, g, r, a = raw[i], raw[i+1], raw[i+2], raw[i+3]
        if a > 128:
            c[(r, g, b)] += 1
    return w, h, c.most_common(3)

for p in (r"release\GrafeqReborn.exe", r"release\gqcli.exe", r"build\GrafeqReborn.exe"):
    print(p, "->", dominant(shell_icon(p)))