import ctypes, ctypes.wintypes as W
k32 = ctypes.windll.kernel32
u = ctypes.windll.user32
ver = ctypes.windll.version
path = r"release\GrafeqReborn.exe"
k32.LoadLibraryExW.restype = W.HMODULE
k32.LoadLibraryExW.argtypes = [W.LPCWSTR, W.HANDLE, W.DWORD]
h = k32.LoadLibraryExW(path, None, 0x2)
u.LoadImageW.restype = W.HANDLE
u.LoadImageW.argtypes = [W.HMODULE, ctypes.c_void_p, W.UINT, ctypes.c_int, ctypes.c_int, W.UINT]
for size in (16, 32, 48, 256):
    icon = u.LoadImageW(h, ctypes.c_void_p(101), 1, size, size, 0)
    print(size, "->", bool(icon))
n = ver.GetFileVersionInfoSizeW(path, None)
print("version info size", n)
buf = ctypes.create_string_buffer(n)
ver.GetFileVersionInfoW(path, 0, n, buf)
p = ctypes.c_void_p()
l = W.UINT()
ver.VerQueryValueW(buf, "\\StringFileInfo\\040904b0\\ProductName", ctypes.byref(p), ctypes.byref(l))
print("ProductName", ctypes.wstring_at(p, l.value // 2).rstrip(chr(0)))
ver.VerQueryValueW(buf, "\\StringFileInfo\\040904b0\\FileVersion", ctypes.byref(p), ctypes.byref(l))
print("FileVersion", ctypes.wstring_at(p, l.value // 2).rstrip(chr(0)))
k32.FreeLibrary(h)