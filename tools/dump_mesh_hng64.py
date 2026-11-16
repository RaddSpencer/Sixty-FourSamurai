"""Export Hyper Neo Geo 64 polygon-ROM meshes to Wavefront OBJ (Python standard library only).

Usage:
  dump_mesh_hng64.py [--game sams64_2] [--roms C:\\dev\\hng64] [--out work/wr_models]
                     (--parts scene_NNNNN.parts | --rom 06A1B2,06A1C0,...) [--pal scene_NNNNN.pal]
                     [--palbase 0] [--posed]

A mesh is what one polygon-block packet (0x0100/0x0101) draws: the polygon ROM offset in that packet
points at a header of four chunk lists (address, count); each chunk is one triangle or one strip step
(recomp/runtime/video3d.cpp, recoverPolygonBlock, which follows MAME). Coordinates are the ROM's
16-bit fixed point (1.0 = 32768).

--rom writes one OBJ per offset, in the mesh's own (model) space: <out>/mesh_<offset>.obj.
--parts takes a SAMS_OBJDUMP parts list (one line per block the game drew in that frame, with its
object matrix): each block's mesh is written once, and with --posed also one OBJ of the whole frame
in world space (object matrices only, no camera): <out>/<scene>_posed.obj. That frame-by-frame list of
(mesh, matrix) is all an animation is to this hardware: the fighters are rigid parts.
Materials: with --pal (palette RAM of the same frame) each texture page is written in the colours of
each palette offset the meshes use (tex_P_palO.png, 1024x1024); without it, grey.
The output is game content: keep it under work/ (git-ignored).
"""
import os, struct, sys, zipfile, zlib

VERTS = {
    'sams64_2': ([('005vt01a.17', 0x0000000), ('005vt02a.18', 0x0000002), ('005vt03a.19', 0x0000004),
                  ('005vt04a.20', 0x0c00000), ('005vt05a.21', 0x0c00002), ('005vt06a.22', 0x0c00004)], 0x1800000,
                 [('005tx01a.1', 0x0000000), ('005tx02a.2', 0x0400000), ('005tx03a.3', 0x0800000), ('005tx04a.4', 0x0c00000)]),
    'sams64': ([('002-vt01a.17', 0x0000000), ('002-vt02a.18', 0x0000002), ('002-vt03a.19', 0x0000004),
                ('002-vt04a.20', 0x0c00000), ('002-vt05a.21', 0x0c00002), ('002-vt06a.22', 0x0c00004)], 0x1800000,
               [('002-tx01a.13', 0x0000000), ('002-tx02a.14', 0x0400000), ('002-tx03a.15', 0x0800000), ('002-tx04a.16', 0x0c00000)]),
}

def s16(v): return v - 0x10000 if v & 0x8000 else v
def uf(v): return s16(v) / 32768.0

def load(roms, game):
    files, size, texfiles = VERTS[game]
    z = zipfile.ZipFile(os.path.join(roms, game + '.zip'))
    words = [0] * (size // 2)
    for name, off in files:
        d = z.read(name)
        c, base = (off % 6) // 2, (off - off % 6) // 2
        ws = struct.unpack('<%dH' % (len(d) // 2), d)
        words[base + c:base + c + 3 * len(ws):3] = ws
    tex = bytearray(0x1000000)
    for name, off in texfiles:
        d = z.read(name)
        tex[off:off + len(d)] = d
    return words, tex

def decode_mesh(V, offset):
    """Triangles of the mesh at polygon-ROM offset: list of (material, [(x,y,z,s,t) * 3])."""
    h = offset * 3
    if h + 11 > len(V):
        return []
    mega = V[h + 2]
    addrs = [V[h + 0], V[h + 1], V[h + 3], V[h + 4]]
    sizes = [V[h + 6], V[h + 7], V[h + 9], V[h + 10]]
    tris = []
    for a, n in zip(addrs, sizes):
        p = (a | mega << 16) * 3
        last = None
        for _ in range(n):
            if p + 40 > len(V):
                break
            c0 = V[p]
            kind = c0 & 0xff
            if c0 & 0xff00:
                continue        # as MAME: skipped without advancing
            c1, c2 = V[p + 1], V[p + 2]
            flat = not (c1 & 0x8000)
            pal = ((c1 & 0x0ff0) >> 4) << 3
            def vert(q):
                x, y, z = uf(V[q]), uf(V[q + 1]), uf(V[q + 2])
                s, t = uf(V[q + 4]), uf(V[q + 5])
                return [x, y, z, s, t, V[q + 4] >> 5]
            q = p + 3
            if kind in (0x05, 0x0f):
                vs = []
                for m in range(3):
                    vs.append(vert(q)); q += 6 + 3
                q += 3
            elif kind in (0x04, 0x0e, 0x24, 0x2e):
                vs = []
                for m in range(3):
                    vs.append(vert(q)); q += 6
                q += 3
            elif kind in (0x87, 0x97, 0xd7, 0xc7) and last:
                vs = [vert(q), last[0], last[2]]; q += 6 + 3 + 3
            elif kind in (0x86, 0x96, 0xb6, 0xc6, 0xd6) and last:
                vs = [vert(q), last[0], last[2]]; q += 6 + 3
            else:
                p = q
                continue
            # material: (flat, palette offset, colour index, page, bits, sub-page word)
            mat = (flat, pal, vs[0][5], c1 & 15, 4 if c1 & 0x1000 else 8, c2)
            tris.append((mat, vs))
            last = vs
            p = q
    return tris

def for_block(tris, flags=0, pal3d=0, scale=(0x100, 0x100, 0x100)):
    """The mesh as one block draws it (video3d.cpp): flag 0x100 adds the 3D palette state to every
    palette offset, flag 0x40 scales the model (x by the z scale and z by the x scale, as MAME does)."""
    out = []
    for (flat, pal, ci, page, bits, sub), vs in tris:
        if flags & 0x100:
            pal |= ((pal3d >> 8) & 0x3f) * 0x80
        if flat:
            mat = 'flat_%03X' % ((pal + ci) & 0x7ff)
        else:
            mat = 'tex_%X_pal%03X_%d_sub%04X' % (page, pal & 0x7ff, bits, sub)
        if flags & 0x40:
            vs = [[v[0] * scale[2] / 256, v[1] * scale[1] / 256, v[2] * scale[0] / 256] + v[3:] for v in vs]
        out.append((mat, vs))
    return out

def write_obj(path, groups, mtl_name):
    with open(path, 'w') as f:
        f.write('mtllib %s\n' % mtl_name)
        n = 0
        for gname, tris in groups:
            f.write('g %s\n' % gname)
            cur = None
            for mat, vs in tris:
                if mat != cur:
                    f.write('usemtl %s\n' % mat); cur = mat
                for v in vs:
                    f.write('v %.6f %.6f %.6f\nvt %.6f %.6f\n' % (v[0], v[1], v[2], v[4], 1.0 - v[3]))
                f.write('f %d/%d %d/%d %d/%d\n' % (n + 1, n + 1, n + 2, n + 2, n + 3, n + 3))
                n += 3

def png_indexed(path, w, h, pix, plte):
    raw = b''.join(b'\0' + bytes(pix[y * w:(y + 1) * w]) for y in range(h))
    def chunk(k, b): return struct.pack('>I', len(b)) + k + b + struct.pack('>I', zlib.crc32(k + b) & 0xFFFFFFFF)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 3, 0, 0, 0))
                + chunk(b'PLTE', b''.join(bytes(c) for c in plte)) + chunk(b'tRNS', bytes([0] + [255] * 255))
                + chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))

def write_mtl(path, mats, tex, pal, palbase, out):
    made = set()
    have = set()   # materials already in the file (several runs into one folder add to it)
    if os.path.exists(path):
        have = {l.split()[1] for l in open(path) if l.startswith('newmtl ')}
    with open(path, 'a') as f:
        for m in sorted(mats - have):
            f.write('newmtl %s\n' % m)
            if m.startswith('flat_'):
                i = int(m[5:], 16)
                r, g, b = pal[(i | palbase) & 0xfff] if pal else (128, 128, 128)
                f.write('Kd %.3f %.3f %.3f\n\n' % (r / 255, g / 255, b / 255))
                continue
            _, page, palo, bits, _sub = m.split('_')
            page, palo = int(page, 16), int(palo[3:], 16)
            name = 'tex_%X_pal%03X_%s.png' % (page, palo, bits)
            if name not in made:
                made.add(name)
                d = tex[page * 0x100000:(page + 1) * 0x100000]
                n = 16 if bits == '4' else 256
                if pal:
                    plte = [pal[((palo + e) & 0x7ff) | palbase] for e in range(n)]
                else:
                    plte = [(e * 255 // (n - 1),) * 3 for e in range(n)]
                plte += [(0, 0, 0)] * (256 - n)
                if bits == '4':
                    pix = bytearray(0x200000)
                    pix[0::2] = d.translate(bytes(b & 15 for b in range(256)))
                    pix[1::2] = d.translate(bytes(b >> 4 for b in range(256)))
                    # 4 bpp texel (s, t) = byte s*512 + t/2: rows of 1024 texels, 2048 rows per page
                    png_indexed(os.path.join(out, name), 1024, 1024, pix[:1024 * 1024], plte)
                else:
                    png_indexed(os.path.join(out, name), 1024, 1024, d, plte)
            f.write('Kd 1 1 1\nmap_Kd %s\n\n' % name)

def main(argv):
    a = {'game': 'sams64_2', 'roms': r'C:\dev\hng64', 'out': os.path.join('work', 'wr_models'), 'palbase': '0'}
    flags = {'--posed'}
    i = 0
    while i < len(argv):
        if argv[i] in flags:
            a[argv[i][2:]] = True; i += 1
        elif argv[i].startswith('--') and i + 1 < len(argv):
            a[argv[i][2:]] = argv[i + 1]; i += 2
        else:
            raise SystemExit(__doc__)
    os.makedirs(a['out'], exist_ok=True)
    V, tex = load(a['roms'], a['game'])
    pal = None
    if a.get('pal'):
        d = open(a['pal'], 'rb').read()
        pal = [((w >> 16) & 255, (w >> 8) & 255, w & 255) for w in struct.unpack('>4096I', d[:16384])]
    palbase = int(a['palbase'], 0)
    blocks = []   # (rom offset, 4x4 object matrix or None)
    if a.get('rom'):
        blocks = [(int(x, 16), None) for x in a['rom'].split(',')]
    elif a.get('parts'):
        for line in open(a['parts']):
            t = line.split()
            m = [float(x) for x in t[t.index('obj') + 1:t.index('obj') + 17]]
            flags = int(t[t.index('flags') + 1], 16)
            pal3d = int(t[t.index('pal3d') + 1], 16) if 'pal3d' in t else 0
            sc = tuple(int(x, 16) for x in t[t.index('scale') + 1:t.index('scale') + 4]) if 'scale' in t else (256, 256, 256)
            blocks.append((int(t[t.index('rom') + 1], 16), (m, flags, pal3d, sc)))
    else:
        raise SystemExit(__doc__)
    mats, meshes = set(), {}
    for off, info in blocks:
        if off not in meshes:
            meshes[off] = decode_mesh(V, off)
            first = for_block(meshes[off], *info[1:]) if info else for_block(meshes[off])
            for mat, _ in first:
                mats.add(mat)
            write_obj(os.path.join(a['out'], 'mesh_%06X.obj' % off), [('rom%06X' % off, first)], 'materials.mtl')
    if a.get('posed') and a.get('parts'):
        groups = []
        for k, (off, (m, flags, pal3d, sc)) in enumerate(blocks):
            posed = []
            for mat, vs in for_block(meshes[off], flags, pal3d, sc):
                mats.add(mat)
                pv = []
                for v in vs:   # column-major 4x4 (OpenGL order, as video3d.cpp's vecmatmul4)
                    x, y, z = v[0], v[1], v[2]
                    pv.append([m[0] * x + m[4] * y + m[8] * z + m[12], m[1] * x + m[5] * y + m[9] * z + m[13],
                               m[2] * x + m[6] * y + m[10] * z + m[14], v[3], v[4], v[5]])
                posed.append((mat, pv))
            groups.append(('block%04d_rom%06X' % (k, off), posed))
        name = os.path.splitext(os.path.basename(a['parts']))[0]
        write_obj(os.path.join(a['out'], name + '_posed.obj'), groups, 'materials.mtl')
    write_mtl(os.path.join(a['out'], 'materials.mtl'), mats, tex, pal, palbase, a['out'])
    print('%d blocks, %d distinct meshes, %d triangles, %d materials -> %s' % (
        len(blocks), len(meshes), sum(len(t) for t in meshes.values()), len(mats), a['out']))

if __name__ == '__main__':
    main(sys.argv[1:])
