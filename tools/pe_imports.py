"""Minimal PE import-table reader used by the packaging and runtime checks.

No third-party modules: this only needs the import and delay-import
directories, which are small and stable parts of the PE format.
"""
import struct


def _u16(data, off):
    return struct.unpack_from("<H", data, off)[0]


def _u32(data, off):
    return struct.unpack_from("<I", data, off)[0]


def _sections(data, pe):
    coff = pe + 4
    nsections = _u16(data, coff + 2)
    opt_size = _u16(data, coff + 16)
    opt = coff + 20
    magic = _u16(data, opt)
    if magic == 0x20b:
        dd_off = opt + 112
    elif magic == 0x10b:
        dd_off = opt + 96
    else:
        raise ValueError("unknown PE optional-header magic 0x%x" % magic)
    num_dd = _u32(data, opt + (108 if magic == 0x20b else 92))
    sections = []
    sec = opt + opt_size
    for i in range(nsections):
        s = sec + i * 40
        vsize = _u32(data, s + 8)
        vaddr = _u32(data, s + 12)
        rawsize = _u32(data, s + 16)
        rawptr = _u32(data, s + 20)
        sections.append((vaddr, max(vsize, rawsize), rawptr))
    return sections, dd_off, num_dd


def imports(path, delay=False):
    """Return the DLL names imported by `path` (normal or delay imports)."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:2] != b"MZ":
        raise ValueError("%s is not a PE file" % path)
    pe = _u32(data, 0x3C)
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("%s has no PE signature" % path)
    sections, dd_off, num_dd = _sections(data, pe)
    index = 13 if delay else 1
    if num_dd <= index:
        return []

    def rva_to_off(rva):
        for vaddr, size, rawptr in sections:
            if vaddr <= rva < vaddr + size:
                return rawptr + (rva - vaddr)
        return None

    def cstr(rva):
        off = rva_to_off(rva)
        if off is None:
            return None
        end = data.find(b"\0", off)
        if end < 0:
            return None
        return data[off:end].decode("latin1", "replace")

    rva = _u32(data, dd_off + index * 8)
    if rva == 0:
        return []
    off = rva_to_off(rva)
    if off is None:
        raise ValueError("import directory of %s is outside its sections" % path)
    names = []
    step = 32 if delay else 20
    while off + step <= len(data):
        if not any(data[off:off + step]):
            break
        name_rva = _u32(data, off + (4 if delay else 12))
        name = cstr(name_rva)
        if name:
            names.append(name)
        off += step
    return names


def all_imports(path):
    return imports(path, False) + imports(path, True)


def read_payload_manifest(path):
    """Return the DLL names recorded in a GQPL payload blob."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"GQPL":
        raise ValueError("%s is not a GQPL payload" % path)
    version, count = struct.unpack_from("<II", data, 4)
    if version != 1:
        raise ValueError("unsupported payload format version %d" % version)
    off = 12
    names = []
    for _ in range(count):
        nlen = _u32(data, off)
        off += 4
        names.append(data[off:off + nlen].decode("utf-8"))
        off += nlen
        off += 8  # rawLen, packedLen
    return names


SYSTEM_DLLS = {
    "kernel32.dll", "user32.dll", "gdi32.dll", "comctl32.dll",
    "comdlg32.dll", "shell32.dll", "ole32.dll", "advapi32.dll",
    "msimg32.dll", "d3d11.dll", "d3dcompiler_47.dll", "dxgi.dll",
    "oleaut32.dll", "uuid.dll", "winspool.drv", "ntdll.dll",
    "ucrtbase.dll", "msvcrt.dll", "ws2_32.dll", "winmm.dll",
    "imm32.dll", "version.dll", "shlwapi.dll", "crypt32.dll",
    "bcrypt.dll",
}


def is_system(name):
    low = name.lower()
    return low in SYSTEM_DLLS or low.startswith("api-ms-win-") or low.startswith("ext-ms-win-")
