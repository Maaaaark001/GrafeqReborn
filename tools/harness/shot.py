import ctypes, ctypes.wintypes as W, sys, time, subprocess, os
try:
    ctypes.windll.shcore.SetProcessDpiAwareness(2)
except Exception:
    ctypes.windll.user32.SetProcessDPIAware()
u = ctypes.windll.user32
gdi = ctypes.windll.gdi32
class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [('biSize',W.DWORD),('biWidth',W.LONG),('biHeight',W.LONG),('biPlanes',W.WORD),
                ('biBitCount',W.WORD),('biCompression',W.DWORD),('biSizeImage',W.DWORD),
                ('biXPelsPerMeter',W.LONG),('biYPelsPerMeter',W.LONG),('biClrUsed',W.DWORD),
                ('biClrImportant',W.DWORD)]
class BITMAPINFO(ctypes.Structure):
    _fields_ = [('bmiHeader',BITMAPINFOHEADER),('bmiColors',W.DWORD*3)]
def find(cls):
    h = u.FindWindowW(cls, None)
    return h
def shot(hwnd, path):
    r = W.RECT(); u.GetWindowRect(hwnd, ctypes.byref(r))
    w = r.right-r.left; h = r.bottom-r.top
    hdc = u.GetWindowDC(hwnd)
    mdc = gdi.CreateCompatibleDC(hdc)
    bmp = gdi.CreateCompatibleBitmap(hdc, w, h)
    gdi.SelectObject(mdc, bmp)
    u.PrintWindow(hwnd, mdc, 2)
    bi = BITMAPINFO(); bi.bmiHeader.biSize = ctypes.sizeof(BITMAPINFOHEADER)
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1
    bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = 0
    buf = ctypes.create_string_buffer(w*h*4)
    gdi.GetDIBits(mdc, bmp, 0, h, buf, ctypes.byref(bi), 0)
    from PIL import Image
    img = Image.frombuffer('RGBA', (w,h), buf, 'raw', 'BGRA', 0, 1).convert('RGB')
    img.save(path)
    gdi.DeleteObject(bmp); gdi.DeleteDC(mdc); u.ReleaseDC(hwnd, hdc)
    return (w,h)
def main():
    out = sys.argv[1] if len(sys.argv)>1 else 'shot.png'
    exe = sys.argv[2] if len(sys.argv)>2 else 'release/GrafeqReborn.exe'
    args = sys.argv[3:]
    p = subprocess.Popen([exe]+args)
    hwnd = 0
    for _ in range(200):
        time.sleep(0.05)
        hwnd = find('GrafEqRebornMain')
        if hwnd: break
    if not hwnd:
        print('no window'); p.kill(); return 1
    u.ShowWindow(hwnd, 9); u.SetForegroundWindow(hwnd)
    time.sleep(float(os.environ.get('SHOT_WAIT','3.0')))
    print(shot(hwnd, out))
    p.terminate()
    try: p.wait(3)
    except Exception: p.kill()
    return 0
sys.exit(main())