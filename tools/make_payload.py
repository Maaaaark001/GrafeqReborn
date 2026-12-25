"""Pack the runtime DLLs into one compressed blob for the single-file build.

Format: "GQPL" | u32 version | u32 count | per entry {u32 nameLen, name,
u32 rawLen, u32 packedLen} | packed bytes in entry order.
"""
import os, struct, sys, zlib

def main(out, files):
    entries, blobs = [], []
    for path in files:
        name = os.path.basename(path)
        raw = open(path, "rb").read()
        packed = zlib.compress(raw, 9)
        entries.append((name, len(raw), len(packed)))
        blobs.append(packed)
    head = b"GQPL" + struct.pack("<II", 1, len(entries))
    for name, raw_len, packed_len in entries:
        nb = name.encode("utf-8")
        head += struct.pack("<I", len(nb)) + nb + struct.pack("<II", raw_len, packed_len)
    with open(out, "wb") as f:
        f.write(head)
        for b in blobs:
            f.write(b)
    total = os.path.getsize(out)
    print("payload %s: %d entries, %d bytes (raw %d)" % (
          out, len(entries), total, sum(e[1] for e in entries)))
    for name, raw_len, packed_len in entries:
        print("   %-22s %9d -> %9d" % (name, raw_len, packed_len))

if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2:])