# Dovakarn: the same records as inflate_test.cpp through zlib (Python's), for a speed and output comparison.
# python -I inflate_zlib.py <plugin> [...]
import struct, sys, time, zlib
recs = inb = outb = 0; secs = 0.0; s = 1
for path in sys.argv[1:]:
    f = open(path, 'rb').read(); p = 0
    while p + 24 <= len(f):
        typ = f[p:p+4]; size, flags = struct.unpack_from('<II', f, p + 4)
        if typ == b'GRUP': p += 24; continue
        if flags & 0x40000 and size > 4:
            declared = struct.unpack_from('<I', f, p + 24)[0]; src = f[p+28:p+24+size]
            t = time.perf_counter(); out = zlib.decompress(src); secs += time.perf_counter() - t
            assert len(out) == declared
            s = zlib.adler32(out, s); recs += 1; inb += len(src); outb += declared
        p += 24 + size
print('zlib %s: records %d, in %.1f MB, out %.1f MB, inflate %.1f ms, %.0f MB/s out, adler32 of all output %08x' % (zlib.ZLIB_RUNTIME_VERSION, recs, inb/1048576, outb/1048576, secs*1000, outb/1048576/secs, s))
