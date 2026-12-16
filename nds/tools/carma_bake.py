#!/usr/bin/env python3
"""carma_bake: offline Carmageddon (CARMA/DATA) -> Frietje3D asset baker.

Parses BRender v1.3.2 binary assets (DRRENDER.PAL, .PIX, .MAT, .DAT) from
a local Carmageddon data directory (never committed) and emits:
  - carma_citya1.f3dm   (.f3dm v2 mesh pack: CITYA1 chunks + EAGLE)
  - carma_assets.c/.h   (embedded .f3dm, 4x4 .f3dt textures, chunk placement)
  - f3d_sin_lut.inc     (1024-entry 4.12 sine table via Frietje3D's f3d_bake)

Standard library only.
"""

import argparse
from collections import Counter, defaultdict
import math
import os
import struct
import sys

FX_ONE = 4096
CITY_CHUNK_SCALE = 4.0       # world = local * 4.0 (local = (v - center) * 0.25)
CITY_INV_SCALE = 0.25
EAGLE_SCALE = 1.0
MAX_TEX_SLOTS = 60           # < GX_MAX_TEXTURES (64) in Frietje3D nds_gx.c
MAX_TEX_DIM = 64             # cap textures at 64x64 for 4x4 VRAM economy

GX_PRIM_TRIANGLES = 0


def load_f3d_bake(frietje3d_dir):
    bake_dir = os.path.join(frietje3d_dir, "tools", "f3d_bake")
    if not os.path.isdir(bake_dir):
        raise FileNotFoundError(f"Frietje3D f3d_bake not found at {bake_dir}")
    if bake_dir not in sys.path:
        sys.path.insert(0, bake_dir)
    import f3d_bake
    return f3d_bake


def to_fx32(val):
    return int(round(val * FX_ONE))


def rgb15_from_rgb8(r, g, b):
    return (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10)


def parse_pal(path):
    """Parse BRender .PAL (chunk 0x03 + 0x21 XRGB_8888) into 256 BGR555 ints."""
    data = open(path, "rb").read()
    pos = 0
    while pos + 8 <= len(data):
        t, l = struct.unpack(">II", data[pos:pos + 8])
        pos += 8
        if t == 0x12:
            pos += l
        elif t == 0x03:
            pos = data.index(b"\x00", pos + 11) + 1
        elif t == 0x21:
            n, sz = struct.unpack(">II", data[pos:pos + 8])
            raw = data[pos + 8:pos + 8 + n * sz]
            pal = []
            for i in range(n):
                _, r, g, b = raw[i * 4:(i + 1) * 4]
                pal.append(rgb15_from_rgb8(r, g, b))
            return pal
        elif t == 0x00:
            pass
        else:
            break
    raise ValueError(f"Could not parse palette from {path}")


def parse_pix(path):
    """Parse BRender .PIX into {UPPER_NAME: (w, h, pm_type, row_bytes, bytes)}."""
    data = open(path, "rb").read()
    pos = 0
    pixmaps = {}
    cur = None
    while pos + 8 <= len(data):
        t, l = struct.unpack(">II", data[pos:pos + 8])
        pos += 8
        if t == 0x12:
            pos += l
        elif t == 0x03:
            pm_type = data[pos]
            row_bytes, w, h, _, _ = struct.unpack(">HHHHH", data[pos + 1:pos + 11])
            end = data.index(b"\x00", pos + 11)
            name = data[pos + 11:end].decode("ascii", "replace").upper()
            cur = [name, w, h, pm_type, row_bytes, b""]
            pos = end + 1
        elif t == 0x21:
            n, sz = struct.unpack(">II", data[pos:pos + 8])
            if cur is not None:
                cur[5] = data[pos + 8:pos + 8 + n * sz]
            pos += 8 + n * sz
        elif t == 0x00:
            if cur is not None:
                pixmaps[cur[0]] = (cur[1], cur[2], cur[3], cur[4], cur[5])
                cur = None
        else:
            break
    return pixmaps


def parse_mat(path):
    """Parse BRender .MAT into {UPPER_MAT_NAME: UPPER_PIX_NAME_OR_NONE}."""
    data = open(path, "rb").read()
    pos = 0
    mats = {}
    cur_name = None
    cur_pix = None
    while pos + 8 <= len(data):
        t, l = struct.unpack(">II", data[pos:pos + 8])
        pos += 8
        if t == 0x12:
            pos += l
        elif t == 0x04:
            end = data.index(b"\x00", pos + 48)
            s = end
            while s > pos + 40 and 32 <= data[s - 1] < 127:
                s -= 1
            cur_name = data[s:end].decode("ascii", "replace").upper()
            cur_pix = None
            pos = end + 1
        elif t == 0x1C:
            end = data.index(b"\x00", pos)
            cur_pix = data[pos:end].decode("ascii", "replace").upper()
            pos = end + 1
        elif t in (0x1D, 0x1E, 0x1F, 0x20):
            pos = data.index(b"\x00", pos) + 1
        elif t == 0x00:
            if cur_name is not None:
                mats[cur_name] = cur_pix
                cur_name = None
                cur_pix = None
        else:
            break
    return mats


def parse_dat(path):
    """Parse BRender .DAT models: list of dicts {name, verts, uvs, faces, mats}."""
    data = open(path, "rb").read()
    pos = 0
    models = []
    cur = None
    while pos + 8 <= len(data):
        t, l = struct.unpack(">II", data[pos:pos + 8])
        pos += 8
        if t == 0x12:
            pos += l
        elif t == 0x36:
            end = data.index(b"\x00", pos + 2)
            name = data[pos + 2:end].decode("ascii", "replace")
            cur = {"name": name, "verts": [], "uvs": [], "faces": [], "mats": [], "face_mats": []}
            pos = end + 1
        elif t == 0x17:
            n = struct.unpack(">I", data[pos:pos + 4])[0]
            pos += 4
            cur["verts"] = [struct.unpack_from(">fff", data, pos + i * 12) for i in range(n)]
            pos += n * 12
        elif t == 0x18:
            n = struct.unpack(">I", data[pos:pos + 4])[0]
            pos += 4
            cur["uvs"] = [struct.unpack_from(">ff", data, pos + i * 8) for i in range(n)]
            pos += n * 8
        elif t == 0x35:
            n = struct.unpack(">I", data[pos:pos + 4])[0]
            pos += 4
            cur["faces"] = [struct.unpack_from(">HHH", data, pos + i * 9) for i in range(n)]
            pos += n * 9
        elif t == 0x16:
            n = struct.unpack(">I", data[pos:pos + 4])[0]
            pos += 4
            mats = []
            for _ in range(n):
                end = data.index(b"\x00", pos)
                mats.append(data[pos:end].decode("ascii", "replace").upper())
                pos = end + 1
            cur["mats"] = mats
        elif t == 0x1A:
            n, sz = struct.unpack(">II", data[pos:pos + 8])
            pos += 8
            if sz == 2:
                cur["face_mats"] = [struct.unpack_from(">H", data, pos + i * 2)[0] for i in range(n)]
            elif sz == 1:
                cur["face_mats"] = list(data[pos:pos + n])
            pos += n * sz
        elif t == 0x00:
            if cur is not None:
                models.append(cur)
                cur = None
        else:
            raise ValueError(f"Unknown BRender DAT chunk 0x{t:X} at {pos - 8} in {path}")
    return models


def nearest_pot(n, max_dim=MAX_TEX_DIM):
    """Pick power-of-two in {8, 16, 32, 64} closest to n (clamped)."""
    best = 8
    for p in (8, 16, 32, 64):
        if p <= max_dim and abs(p - n) < abs(best - n):
            best = p
        if p <= max_dim and p >= n and best < n:
            best = p
    return min(best, max_dim)


def resample_pix_to_rgb15(pm, pal):
    """Convert 8-bit indexed pixelmap to POT BGR555 pixels (<= 64x64) + avg BGR555."""
    w, h, pm_type, row_bytes, raw = pm
    tw = nearest_pot(w)
    th = nearest_pot(h)
    pixels = [0] * (tw * th)
    r_sum = g_sum = b_sum = 0
    for y in range(th):
        sy = min(h - 1, (y * h) // th)
        row_off = sy * row_bytes
        for x in range(tw):
            sx = min(w - 1, (x * w) // tw)
            if pm_type == 3 and row_off + sx < len(raw):
                c = pal[raw[row_off + sx]]
            else:
                c = 0x3DEF
            pixels[y * tw + x] = c
            r_sum += c & 31
            g_sum += (c >> 5) & 31
            b_sum += (c >> 10) & 31
    cnt = tw * th
    avg = (r_sum // cnt) | ((g_sum // cnt) << 5) | ((b_sum // cnt) << 10)
    return pixels, tw, th, avg


def make_dl_class(f3d_bake):
    class TriDisplayList(f3d_bake.DisplayList):
        def begin_tris(self):
            self.cmd(f3d_bake.GX_BEGIN_VTXS, GX_PRIM_TRIANGLES)

        def tri_done(self):
            self.polys += 1

        def texcoord_f(self, u, v, tw, th):
            # Full signed 16-bit 12.4 range [-32767, 32767]; DS GX wraps via REPEAT_S/T.
            s_px = u * tw
            t_px = v * th
            si = max(-32767, min(32767, int(round(s_px * 16.0))))
            ti = max(-32767, min(32767, int(round(t_px * 16.0))))
            self.cmd(f3d_bake.GX_TEXCOORD, (si & 0xFFFF) | ((ti & 0xFFFF) << 16))
    return TriDisplayList


def face_normal(v0, v1, v2):
    ax, ay, az = v1[0] - v0[0], v1[1] - v0[1], v1[2] - v0[2]
    bx, by, bz = v2[0] - v0[0], v2[1] - v0[1], v2[2] - v0[2]
    nx = ay * bz - az * by
    ny = az * bx - ax * bz
    nz = ax * by - ay * bx
    length = math.sqrt(nx * nx + ny * ny + nz * nz)
    if length < 1e-8:
        return (0.0, 1.0, 0.0)
    return (nx / length, ny / length, nz / length)


def build_mesh_from_dat(model, center, inv_scale, mat_lookup, tex_dims, f3d_bake, dl_cls):
    verts = model["verts"]
    uvs = model["uvs"]
    faces = model["faces"]
    mnames = model["mats"]
    fmats = model["face_mats"]

    # Group faces by material name (skip transparent/invisible !SEE.MAT)
    by_mat = defaultdict(list)
    for idx, f in enumerate(faces):
        mi = fmats[idx] if idx < len(fmats) else 0
        mname = mnames[mi - 1] if (1 <= mi <= len(mnames)) else "__DEFAULT__"
        if mname.startswith("!"):
            continue
        by_mat[mname].append(f)

    mesh = f3d_bake.Mesh(list_class=dl_cls)
    cx, cy, cz = center
    for mname, mfaces in by_mat.items():
        mat_obj, tex_slot = mat_lookup.get(mname, mat_lookup["__DEFAULT__"])
        tw, th = tex_dims.get(tex_slot, (64, 64))
        dl = mesh.part(mat_obj)
        dl.begin_tris()
        for v0i, v1i, v2i in mfaces:
            p0 = verts[v0i]
            p1 = verts[v1i]
            p2 = verts[v2i]
            nx, ny, nz = face_normal(p0, p1, p2)
            dl.normal(nx, ny, nz)
            u_base = v_base = 0.0
            if v0i < len(uvs) and v1i < len(uvs) and v2i < len(uvs):
                u_base = math.floor(min(uvs[v0i][0], uvs[v1i][0], uvs[v2i][0]))
                v_base = math.floor(min(uvs[v0i][1], uvs[v1i][1], uvs[v2i][1]))
            for vi in (v0i, v1i, v2i):
                if vi < len(uvs):
                    u, v = uvs[vi]
                    dl.texcoord_f(u - u_base, v - v_base, tw, th)
                else:
                    dl.texcoord(0, 0)
                vx = (verts[vi][0] - cx) * inv_scale
                vy = (verts[vi][1] - cy) * inv_scale
                vz = (verts[vi][2] - cz) * inv_scale
                dl.vertex(vx, vy, vz)
            dl.tri_done()
    return mesh


def decode_carma_txt(txt_path):
    """Decrypt a Carmageddon race/track .TXT file (DecodeLine2 XOR cipher)."""
    key = [0x6C, 0x1B, 0x99, 0x5F, 0xB9, 0xCD, 0x5F, 0x13,
           0xCB, 0x04, 0x20, 0x0E, 0x5E, 0x1C, 0xA1, 0x0E]
    raw = open(txt_path, "rb").read()
    lines = []
    for line in raw.splitlines():
        if line.startswith(b"@"):
            s = line[1:].rstrip(b"\r\n")
            seed = len(s) % 16
            dec = bytearray()
            for b in s:
                if b == 9:
                    b = 0x9F
                dec.append((((b - 32) ^ key[seed]) & 0x7F) + 32)
                seed = (seed + 7) % 16
            txt = dec.decode("ascii", "replace")
        else:
            txt = line.decode("ascii", "replace")
        txt = txt.split("//")[0].strip()
        if txt:
            lines.append(txt)
    return lines


def clean_floats(line_str, expected_count=3):
    parts = line_str.split(",")
    if expected_count is not None and len(parts) != expected_count:
        return None
    vals = []
    for p in parts:
        cleaned = "".join(ch for ch in p if ch in "0123456789.-+eE")
        if not cleaned:
            return None
        try:
            vals.append(float(cleaned))
        except ValueError:
            return None
    return vals


def parse_city_checkpoints(txt_path, col_tris):
    """Extract race checkpoints with road height from CITYA1.TXT."""
    lines = decode_carma_txt(txt_path)

    checkpoints = []
    idx = 0
    while idx < len(lines) - 6 and len(checkpoints) < 8:
        quad = []
        for k in range(4):
            v = clean_floats(lines[idx + k])
            if v is None:
                break
            quad.append(v)
        if len(quad) == 4:
            cx = sum(p[0] for p in quad) * 0.25
            cz = sum(p[2] for p in quad) * 0.25
            # Sample baked ground tris at (cx, cz)
            best_y = -8.5
            best_diff = 1e9
            for v0, v1, v2, nx, ny, nz, fl in col_tris:
                    if fl != 1:
                        continue
                    # 2D barycentric in XZ
                    x0, z0 = v0[0] / 16.0, v0[2] / 16.0
                    x1, z1 = v1[0] / 16.0, v1[2] / 16.0
                    x2, z2 = v2[0] / 16.0, v2[2] / 16.0
                    d0 = (x1 - x0) * (cz - z0) - (z1 - z0) * (cx - x0)
                    d1 = (x2 - x1) * (cz - z1) - (z2 - z1) * (cx - x1)
                    d2 = (x0 - x2) * (cz - z2) - (z0 - z2) * (cx - x2)
                    if (d0 >= 0 and d1 >= 0 and d2 >= 0) or (d0 <= 0 and d1 <= 0 and d2 <= 0):
                        area = (x1 - x0) * (z2 - z0) - (z1 - z0) * (x2 - x0)
                        if abs(area) > 1e-6:
                            w0 = ((x1 - cx) * (z2 - cz) - (z1 - cz) * (x2 - cx)) / area
                            w1 = ((x2 - cx) * (z0 - cz) - (z2 - cz) * (x0 - cx)) / area
                            w2 = 1.0 - w0 - w1
                            ty = (w0 * v0[1] + w1 * v1[1] + w2 * v2[1]) / 16.0
                            if abs(ty - (-8.5)) < best_diff:
                                best_diff = abs(ty - (-8.5))
                                best_y = ty
            checkpoints.append((cx, best_y, cz, 5.5))
            idx += 6
            continue
        idx += 1
    return checkpoints


def parse_city_paths(txt_path):
    """Extract Bleak City OPPONENT PATHS node graph and directed edges."""
    lines = decode_carma_txt(txt_path)
    try:
        start = lines.index("START OF OPPONENT PATHS")
        end = lines.index("END OF OPPONENT PATHS")
    except ValueError:
        return [], []

    block = lines[start + 1:end]
    if not block:
        return [], []

    def clean_int(token):
        cleaned = "".join(ch for ch in token if ch in "0123456789-")
        return int(cleaned)

    n_nodes = clean_int(block[0])
    node_coords = []
    for i in range(n_nodes):
        vals = clean_floats(block[1 + i], 3)
        if vals is None:
            raise ValueError(f"Bad path node line {i}: {block[1 + i]}")
        node_coords.append(tuple(vals))

    n_secs = clean_int(block[1 + n_nodes])
    adj = [[] for _ in range(n_nodes)]
    for i in range(n_secs):
        vals = clean_floats(block[2 + n_nodes + i], 8)
        if vals is None:
            raise ValueError(f"Bad path section line {i}: {block[2 + n_nodes + i]}")
        a = int(round(vals[0]))
        b = int(round(vals[1]))
        max_ab = max(20, min(255, int(round(vals[3]))))
        max_ba = max(20, min(255, int(round(vals[5]))))
        one_way = int(round(vals[7]))
        if 0 <= a < n_nodes and 0 <= b < n_nodes:
            adj[a].append((b, max_ab))
            if one_way == 0:
                adj[b].append((a, max_ba))

    nodes = []
    edges = []
    for ni, (x, y, z) in enumerate(node_coords):
        first = len(edges)
        for to_node, max_spd in adj[ni]:
            edges.append((to_node, max_spd))
        nodes.append((x, y, z, first, len(adj[ni])))
    return nodes, edges


def build_beacon_mesh(f3d_bake, dl_cls):
    """Translucent-style yellow-gold checkpoint beacon pillar."""
    mesh = f3d_bake.Mesh(list_class=dl_cls)
    poly_attr = f3d_bake.POLY_FRONT | f3d_bake.POLY_BACK | (14 << 16)
    dl = mesh.part(f3d_bake.Material.unlit(f3d_bake.rgb15(31, 26, 4), poly_attr))
    dl.begin_quads()
    r = 0.85
    h = 4.5
    col = f3d_bake.rgb15(31, 25, 4)
    for (x0, z0), (x1, z1) in (((-r, -r), (r, -r)), ((r, -r), (r, r)),
                                ((r, r), (-r, r)), ((-r, r), (-r, -r))):
        dl.color(col)
        dl.vertex(x0, 0.0, z0)
        dl.vertex(x1, 0.0, z1)
        dl.vertex(x1, h, z1)
        dl.vertex(x0, h, z0)
        dl.quad_done()
    return mesh


def build_arrow_mesh(f3d_bake, dl_cls):
    """Green-yellow 3D waypoint arrow pointing along -Z at yaw=0."""
    mesh = f3d_bake.Mesh(list_class=dl_cls)
    poly_attr = f3d_bake.POLY_FRONT | f3d_bake.POLY_BACK | f3d_bake.POLY_ALPHA_OPAQUE
    dl = mesh.part(f3d_bake.Material.unlit(f3d_bake.rgb15(8, 31, 8), poly_attr))
    dl.begin_tris()
    tip = (0.0, 0.0, -0.35)
    bl = (-0.18, 0.0, 0.15)
    br = (0.18, 0.0, 0.15)
    top = (0.0, 0.09, 0.05)
    for a, b, c, col in (
        (tip, bl, br, f3d_bake.rgb15(6, 26, 6)),
        (tip, top, bl, f3d_bake.rgb15(14, 31, 10)),
        (tip, br, top, f3d_bake.rgb15(10, 31, 8)),
        (bl, top, br, f3d_bake.rgb15(4, 20, 4)),
    ):
        dl.color(col)
        dl.vertex(*a)
        dl.vertex(*b)
        dl.vertex(*c)
        dl.tri_done()
    return mesh


def build_particle_mesh(f3d_bake, dl_cls, radius, diff_rgb15, amb_rgb15):
    """Tiny 8-triangle octahedron mesh for sparks and smoke puffs."""
    mesh = f3d_bake.Mesh(list_class=dl_cls)
    poly_attr = f3d_bake.POLY_FRONT | f3d_bake.POLY_BACK | f3d_bake.POLY_ALPHA_OPAQUE
    dl = mesh.part(f3d_bake.Material.unlit(diff_rgb15, poly_attr))
    dl.begin_tris()
    r = radius
    top = (0.0, r, 0.0)
    bot = (0.0, -r, 0.0)
    ring = ((r, 0.0, 0.0), (0.0, 0.0, r), (-r, 0.0, 0.0), (0.0, 0.0, -r))
    for i in range(4):
        p1 = ring[i]
        p2 = ring[(i + 1) & 3]
        dl.color(diff_rgb15)
        dl.vertex(*top)
        dl.vertex(*p1)
        dl.vertex(*p2)
        dl.tri_done()
        dl.color(amb_rgb15)
        dl.vertex(*bot)
        dl.vertex(*p2)
        dl.vertex(*p1)
        dl.tri_done()
    return mesh


def main():
    parser = argparse.ArgumentParser(description="Bake Carmageddon CITYA1 + EAGLE for Frietje3D")
    parser.add_argument("--data", default="/Users/arnovan/Games/Carmageddon/data/dethrace/CARMA/DATA")
    parser.add_argument("--frietje3d", default="/Users/arnovan/work/nintendo_ds/Frietje3D")
    parser.add_argument("--out", default=os.path.join(os.path.dirname(__file__), "..", "build", "assets"))
    parser.add_argument("--gen", default=os.path.join(os.path.dirname(__file__), "..", "build", "gen"))
    args = parser.parse_args()

    f3d_bake = load_f3d_bake(args.frietje3d)
    dl_cls = make_dl_class(f3d_bake)

    pal = parse_pal(os.path.join(args.data, "REG", "PALETTES", "DRRENDER.PAL"))
    pixmaps = {}
    for pix_rel in ("PIXELMAP/CITYA.PIX", "PIXELMAP/CITYA2.PIX", "PIXELMAP/EAGLE1.PIX"):
        p = os.path.join(args.data, pix_rel)
        if os.path.isfile(p):
            pixmaps.update(parse_pix(p))

    mats_to_pix = {}
    for mat_rel in ("MATERIAL/CITYA2.MAT", "MATERIAL/CITYA.MAT"):
        p = os.path.join(args.data, mat_rel)
        if os.path.isfile(p):
            mats_to_pix.update(parse_mat(p))

    opp_names = ("HAMMER", "VLAD", "APC")
    opp_data = []
    for oname in opp_names:
        opix = os.path.join(args.data, "PIXELMAP", f"{oname}.PIX")
        omat = os.path.join(args.data, "MATERIAL", f"{oname}.MAT")
        odat = os.path.join(args.data, "MODELS", f"{oname}.DAT")
        if os.path.isfile(opix):
            pixmaps.update(parse_pix(opix))
        if os.path.isfile(omat):
            mats_to_pix.update(parse_mat(omat))
        oms = [m for m in parse_dat(odat) if m["faces"]]
        for om in oms:
            for mname in om["mats"]:
                if mname not in mats_to_pix:
                    stem = mname.rsplit(".", 1)[0] + ".PIX"
                    if stem in pixmaps:
                        mats_to_pix[mname] = stem
        opp_data.append((oname, oms))

    city_models = [m for m in parse_dat(os.path.join(args.data, "MODELS", "CITYA1.DAT"))
                   if m["faces"] and not m["name"].startswith("&")]
    eagle_models = [m for m in parse_dat(os.path.join(args.data, "MODELS", "EAGLE.DAT")) if m["faces"]]

    # Map EAGLE material names -> EAGLE1.PIX by stem (plus BGLWEEL for WHEEL.DAT)
    for em in eagle_models:
        for mname in em["mats"]:
            if mname not in mats_to_pix:
                stem = mname.rsplit(".", 1)[0] + ".PIX"
                if stem in pixmaps:
                    mats_to_pix[mname] = stem
    if "BGLWEEL.PIX" in pixmaps:
        mats_to_pix["__WHEEL__"] = "BGLWEEL.PIX"

    # Count texture usage across Eagle first, then up to 4 per opponent, then City
    selected_pix = []
    for pname in (["BGLWEEL.PIX"] if "BGLWEEL.PIX" in pixmaps else []):
        selected_pix.append(pname)
    for em in eagle_models:
        for mname in em["mats"]:
            pname = mats_to_pix.get(mname)
            if pname and pname in pixmaps and pname not in selected_pix:
                selected_pix.append(pname)

    for _, oms in opp_data:
        op_counts = Counter()
        om = oms[0]
        mnames = om["mats"]
        for idx in range(len(om["faces"])):
            mi = om["face_mats"][idx] if idx < len(om["face_mats"]) else 0
            if 1 <= mi <= len(mnames):
                pname = mats_to_pix.get(mnames[mi - 1])
                if pname and pname in pixmaps and pname not in selected_pix:
                    op_counts[pname] += 1
        for pname, _ in op_counts.most_common(4):
            if len(selected_pix) < MAX_TEX_SLOTS:
                selected_pix.append(pname)

    city_pix_counts = Counter()
    for cm in city_models:
        mnames = cm["mats"]
        for idx in range(len(cm["faces"])):
            mi = cm["face_mats"][idx] if idx < len(cm["face_mats"]) else 0
            if 1 <= mi <= len(mnames):
                pname = mats_to_pix.get(mnames[mi - 1])
                if pname and pname in pixmaps and pname not in selected_pix:
                    city_pix_counts[pname] += 1

    for pname, _ in city_pix_counts.most_common(MAX_TEX_SLOTS - len(selected_pix)):
        selected_pix.append(pname)

    # Encode selected textures as 4x4 .f3dt with REPEAT_S | REPEAT_T (flags=0x03)
    tex_entries = []
    pix_to_slot = {}
    pix_avg_color = {}
    tex_dims = {}
    for slot, pname in enumerate(selected_pix):
        rgb15_px, tw, th, avg = resample_pix_to_rgb15(pixmaps[pname], pal)
        texels, idx_bytes, tex_pal = f3d_bake.encode_tex4x4(rgb15_px, tw, th)
        f3dt_bytes = f3d_bake.build_f3dt(texels, tex_pal, tw, th, f3d_bake.GX_TEXFMT_COMP4X4,
                                         idx=idx_bytes, flags=0x03)
        tex_entries.append((pname, f3dt_bytes, avg))
        pix_to_slot[pname] = slot
        pix_avg_color[pname] = avg
        tex_dims[slot] = (tw, th)

    # Also compute fallback average colors for unselected pixmaps
    for pname, pm in pixmaps.items():
        if pname not in pix_avg_color:
            _, _, _, avg = resample_pix_to_rgb15(pm, pal)
            pix_avg_color[pname] = avg

    poly_flags = f3d_bake.POLY_LIGHT0 | f3d_bake.POLY_FRONT | f3d_bake.POLY_BACK | f3d_bake.POLY_ALPHA_OPAQUE
    white = f3d_bake.rgb15(31, 31, 31)
    amb_lit = f3d_bake.rgb15(14, 14, 14)

    mat_lookup = {}
    default_col = f3d_bake.rgb15(16, 16, 16)
    mat_lookup["__DEFAULT__"] = (f3d_bake.Material.lit(default_col, f3d_bake.rgb15(7, 7, 7), poly_flags, texture=-1), -1)

    for mname, pname in mats_to_pix.items():
        if pname and pname in pix_to_slot:
            slot = pix_to_slot[pname]
            mat_lookup[mname] = (f3d_bake.Material.lit(white, amb_lit, poly_flags, texture=slot), slot)
        else:
            col = pix_avg_color.get(pname, default_col)
            amb = f3d_bake.rgb15((col & 31) // 2, ((col >> 5) & 31) // 2, ((col >> 10) & 31) // 2)
            mat_lookup[mname] = (f3d_bake.Material.lit(col, amb, poly_flags, texture=-1), -1)

    # Build city chunk meshes + collision tris
    meshes = []
    chunks = []
    col_tris = []

    for cm in city_models:
        vs = cm["verts"]
        xs = [v[0] for v in vs]
        ys = [v[1] for v in vs]
        zs = [v[2] for v in vs]
        min_x, max_x = min(xs), max(xs)
        min_z, max_z = min(zs), max(zs)
        cx = 0.5 * (min_x + max_x)
        cy = 0.5 * (min(ys) + max(ys))
        cz = 0.5 * (min_z + max_z)
        mesh = build_mesh_from_dat(cm, (cx, cy, cz), CITY_INV_SCALE, mat_lookup, tex_dims, f3d_bake, dl_cls)
        if mesh.polys == 0:
            continue

        col_first = len(col_tris)
        mnames = cm["mats"]
        fmats = cm["face_mats"]
        for fidx, (v0i, v1i, v2i) in enumerate(cm["faces"]):
            mi = fmats[fidx] if fidx < len(fmats) else 0
            mname = mnames[mi - 1] if (1 <= mi <= len(mnames)) else "__DEFAULT__"
            if mname.startswith("!"):
                continue
            p0, p1, p2 = vs[v0i], vs[v1i], vs[v2i]
            nx, ny, nz = face_normal(p0, p1, p2)
            if abs(ny) > 0.45:
                flags = 1  # ground
                if ny < 0:
                    nx, ny, nz = -nx, -ny, -nz
            else:
                flags = 2  # wall
            q0 = tuple(max(-32767, min(32767, int(round(c * 16.0)))) for c in p0)
            q1 = tuple(max(-32767, min(32767, int(round(c * 16.0)))) for c in p1)
            q2 = tuple(max(-32767, min(32767, int(round(c * 16.0)))) for c in p2)
            inx = max(-127, min(127, int(round(nx * 127.0))))
            iny = max(-127, min(127, int(round(ny * 127.0))))
            inz = max(-127, min(127, int(round(nz * 127.0))))
            col_tris.append((q0, q1, q2, inx, iny, inz, flags))
        col_count = len(col_tris) - col_first

        mesh_idx = len(meshes)
        meshes.append(mesh)
        chunks.append((cx, cy, cz, CITY_CHUNK_SCALE, min_x, max_x, min_z, max_z,
                       mesh_idx, mesh.polys, col_first, col_count))

    checkpoints = parse_city_checkpoints(os.path.join(args.data, "RACES", "CITYA1.TXT"), col_tris)
    if not checkpoints:
        checkpoints = [(159.94, -8.5, -154.85, 5.5)]
    path_nodes, path_edges = parse_city_paths(os.path.join(args.data, "RACES", "CITYA1.TXT"))

    # Bleak City (CITYA1.TXT) real start-grid coordinates facing Checkpoint 1 (180 deg)
    spawn_candidate = (159.94, -8.45, -225.67)
    spawn_yaw = 0x8000

    # Build Eagle mesh (body model + 4 wheels from eagle_models[1])
    em = eagle_models[0]
    evs = em["verts"]
    ey_min = min(v[1] for v in evs)
    eagle_mesh = build_mesh_from_dat(em, (0.0, ey_min, 0.0), EAGLE_SCALE, mat_lookup, tex_dims, f3d_bake, dl_cls)
    if len(eagle_models) > 1:
        wm = eagle_models[1]
        w_mat, w_slot = mat_lookup.get("__WHEEL__", mat_lookup["__DEFAULT__"])
        w_tw, w_th = tex_dims.get(w_slot, (64, 64))
        wdl = eagle_mesh.part(w_mat)
        wdl.begin_tris()
        for wx, wy, wz in ((0.145, 0.071, -0.175), (-0.145, 0.071, -0.175),
                           (0.145, 0.071, 0.205), (-0.145, 0.071, 0.205)):
            for v0i, v1i, v2i in wm["faces"]:
                p0, p1, p2 = wm["verts"][v0i], wm["verts"][v1i], wm["verts"][v2i]
                wdl.normal(*face_normal(p0, p1, p2))
                for vi in (v0i, v1i, v2i):
                    if vi < len(wm["uvs"]):
                        wdl.texcoord_f(wm["uvs"][vi][0], wm["uvs"][vi][1], w_tw, w_th)
                    else:
                        wdl.texcoord(0, 0)
                    vx, vy, vz = wm["verts"][vi]
                    wdl.vertex(vx + wx, vy + wy, vz + wz)
                wdl.tri_done()
    eagle_mesh_idx = len(meshes)
    meshes.append(eagle_mesh)
    cp_mesh_idx = len(meshes)
    meshes.append(build_beacon_mesh(f3d_bake, dl_cls))
    arrow_mesh_idx = len(meshes)
    meshes.append(build_arrow_mesh(f3d_bake, dl_cls))
    spark_mesh_idx = len(meshes)
    meshes.append(build_particle_mesh(f3d_bake, dl_cls, 0.09,
                                      f3d_bake.rgb15(31, 24, 4),
                                      f3d_bake.rgb15(24, 14, 2)))
    smoke_mesh_idx = len(meshes)
    meshes.append(build_particle_mesh(f3d_bake, dl_cls, 0.16,
                                      f3d_bake.rgb15(8, 8, 9),
                                      f3d_bake.rgb15(4, 4, 5)))

    opp_mesh_indices = []
    opp_polys = []
    wheel_model = eagle_models[1] if len(eagle_models) > 1 else None
    for oname, oms in opp_data:
        om = oms[0]
        ovs = om["verts"]
        oy_min = min(v[1] for v in ovs)
        ox_half = 0.42 * (max(v[0] for v in ovs) - min(v[0] for v in ovs))
        oz_half = 0.34 * (max(v[2] for v in ovs) - min(v[2] for v in ovs))
        omesh = build_mesh_from_dat(om, (0.0, oy_min, 0.0), 1.0, mat_lookup, tex_dims, f3d_bake, dl_cls)
        if wheel_model is not None:
            w_mat, w_slot = mat_lookup.get("__WHEEL__", mat_lookup["__DEFAULT__"])
            w_tw, w_th = tex_dims.get(w_slot, (64, 64))
            wdl = omesh.part(w_mat)
            wdl.begin_tris()
            for wx, wy, wz in ((ox_half, 0.071, -oz_half), (-ox_half, 0.071, -oz_half),
                               (ox_half, 0.071, oz_half), (-ox_half, 0.071, oz_half)):
                for v0i, v1i, v2i in wheel_model["faces"]:
                    p0, p1, p2 = wheel_model["verts"][v0i], wheel_model["verts"][v1i], wheel_model["verts"][v2i]
                    wdl.normal(*face_normal(p0, p1, p2))
                    for vi in (v0i, v1i, v2i):
                        if vi < len(wheel_model["uvs"]):
                            wdl.texcoord_f(wheel_model["uvs"][vi][0], wheel_model["uvs"][vi][1], w_tw, w_th)
                        else:
                            wdl.texcoord(0, 0)
                        vx, vy, vz = wheel_model["verts"][vi]
                        wdl.vertex(vx + wx, vy + wy, vz + wz)
                    wdl.tri_done()
        opp_mesh_indices.append(len(meshes))
        opp_polys.append(omesh.polys)
        meshes.append(omesh)

    f3dm_bytes = f3d_bake.build_f3dm(meshes)
    sin_lut = f3d_bake.build_sin_lut()

    os.makedirs(args.out, exist_ok=True)
    os.makedirs(args.gen, exist_ok=True)
    f3d_bake.write_if_changed(os.path.join(args.out, "carma_citya1.f3dm"), f3dm_bytes)
    f3d_bake.write_if_changed(os.path.join(args.gen, "f3d_sin_lut.inc"), sin_lut)

    # Emit carma_assets.h and carma_assets.c
    h_lines = [
        "#ifndef CARMA_ASSETS_H",
        "#define CARMA_ASSETS_H",
        "#include <stdint.h>",
        "#include \"fx32.h\"",
        "",
        f"#define CARMA_CHUNK_COUNT      {len(chunks)}",
        f"#define CARMA_TEX_COUNT        {len(tex_entries)}",
        f"#define CARMA_COL_TRI_COUNT    {len(col_tris)}",
        f"#define CARMA_CHECKPOINT_COUNT {len(checkpoints)}",
        f"#define CARMA_PATH_NODE_COUNT  {len(path_nodes)}",
        f"#define CARMA_PATH_EDGE_COUNT  {len(path_edges)}",
        f"#define CARMA_EAGLE_MESH       {eagle_mesh_idx}",
        f"#define CARMA_CP_MESH          {cp_mesh_idx}",
        f"#define CARMA_ARROW_MESH       {arrow_mesh_idx}",
        f"#define CARMA_SPARK_MESH       {spark_mesh_idx}",
        f"#define CARMA_SMOKE_MESH       {smoke_mesh_idx}",
        f"#define CARMA_OPP_COUNT        {len(opp_mesh_indices)}",
        f"#define CARMA_SPAWN_X          ((fx32){to_fx32(spawn_candidate[0])})",
        f"#define CARMA_SPAWN_Y          ((fx32){to_fx32(spawn_candidate[1])})",
        f"#define CARMA_SPAWN_Z          ((fx32){to_fx32(spawn_candidate[2])})",
        f"#define CARMA_SPAWN_YAW        0x{spawn_yaw:04X}u",
        "",
        "typedef struct {",
        "    fx32 cx, cy, cz;",
        "    fx32 scale;",
        "    fx32 min_x, max_x, min_z, max_z;",
        "    uint16_t mesh_idx;",
        "    uint16_t polys;",
        "    uint16_t col_first;",
        "    uint16_t col_count;",
        "} carma_chunk_t;",
        "",
        "typedef struct {",
        "    int16_t v[3][3];",
        "    int8_t nx, ny, nz;",
        "    uint8_t flags;",
        "} carma_col_tri_t;",
        "",
        "typedef struct {",
        "    fx32 x, y, z, radius;",
        "} carma_checkpoint_t;",
        "",
        "typedef struct {",
        "    fx32 x, y, z;",
        "    uint16_t first_edge;",
        "    uint16_t edge_count;",
        "} carma_path_node_t;",
        "",
        "typedef struct {",
        "    uint8_t to_node;",
        "    uint8_t max_speed;",
        "} carma_path_edge_t;",
        "",
        "typedef struct {",
        "    const uint8_t *data;",
        "    uint32_t size;",
        "    uint16_t placeholder_color;",
        "} carma_tex_t;",
        "",
        "extern const uint8_t carma_f3dm_data[];",
        "extern const uint32_t carma_f3dm_size;",
        "extern const carma_chunk_t carma_chunks[CARMA_CHUNK_COUNT];",
        "extern const carma_col_tri_t carma_col_tris[CARMA_COL_TRI_COUNT];",
        "extern const carma_checkpoint_t carma_checkpoints[CARMA_CHECKPOINT_COUNT];",
        "extern const carma_path_node_t carma_path_nodes[CARMA_PATH_NODE_COUNT];",
        "extern const carma_path_edge_t carma_path_edges[CARMA_PATH_EDGE_COUNT];",
        "extern const carma_tex_t carma_textures[CARMA_TEX_COUNT];",
        "extern const uint16_t carma_opp_meshes[CARMA_OPP_COUNT];",
        "extern const uint16_t carma_opp_polys[CARMA_OPP_COUNT];",
        "",
        "#endif",
    ]
    f3d_bake.write_if_changed(os.path.join(args.out, "carma_assets.h"), "\n".join(h_lines) + "\n")

    def fmt_bytes(name, blob):
        out = [f"_Alignas(4) const uint8_t {name}[] = {{"]
        for i in range(0, len(blob), 16):
            out.append("    " + ", ".join(f"0x{b:02X}" for b in blob[i:i + 16]) + ",")
        out.append("};")
        return "\n".join(out)

    c_parts = [
        "#include \"carma_assets.h\"",
        "",
        fmt_bytes("carma_f3dm_data", f3dm_bytes),
        f"const uint32_t carma_f3dm_size = {len(f3dm_bytes)}u;",
        "",
    ]
    for i, (pname, blob, _) in enumerate(tex_entries):
        c_parts.append(f"/* {pname} */")
        c_parts.append(fmt_bytes(f"carma_tex_{i}_data", blob))
    c_parts.append("")
    c_parts.append("const carma_tex_t carma_textures[CARMA_TEX_COUNT] = {")
    for i, (_, blob, avg) in enumerate(tex_entries):
        c_parts.append(f"    {{ carma_tex_{i}_data, {len(blob)}u, 0x{avg:04X}u }},")
    c_parts.append("};")
    c_parts.append("")
    c_parts.append("const carma_chunk_t carma_chunks[CARMA_CHUNK_COUNT] = {")
    for cx, cy, cz, sc, minx, maxx, minz, maxz, midx, polys, cf, cc in chunks:
        c_parts.append(f"    {{ {to_fx32(cx)}, {to_fx32(cy)}, {to_fx32(cz)}, {to_fx32(sc)}, "
                       f"{to_fx32(minx)}, {to_fx32(maxx)}, {to_fx32(minz)}, {to_fx32(maxz)}, "
                       f"{midx}u, {polys}u, {cf}u, {cc}u }},")
    c_parts.append("};")
    c_parts.append("")
    c_parts.append("const carma_col_tri_t carma_col_tris[CARMA_COL_TRI_COUNT] = {")
    for q0, q1, q2, nx, ny, nz, fl in col_tris:
        c_parts.append(f"    {{ {{{{{q0[0]},{q0[1]},{q0[2]}}}, {{{q1[0]},{q1[1]},{q1[2]}}}, {{{q2[0]},{q2[1]},{q2[2]}}}}}, "
                       f"{nx}, {ny}, {nz}, {fl}u }},")
    c_parts.append("};")
    c_parts.append("")
    c_parts.append("const carma_checkpoint_t carma_checkpoints[CARMA_CHECKPOINT_COUNT] = {")
    for x, y, z, r in checkpoints:
        c_parts.append(f"    {{ {to_fx32(x)}, {to_fx32(y)}, {to_fx32(z)}, {to_fx32(r)} }},")
    c_parts.append("};")
    c_parts.append("")
    c_parts.append("const carma_path_node_t carma_path_nodes[CARMA_PATH_NODE_COUNT] = {")
    for x, y, z, first, cnt in path_nodes:
        c_parts.append(f"    {{ {to_fx32(x)}, {to_fx32(y)}, {to_fx32(z)}, {first}u, {cnt}u }},")
    c_parts.append("};")
    c_parts.append("")
    c_parts.append("const carma_path_edge_t carma_path_edges[CARMA_PATH_EDGE_COUNT] = {")
    for to_node, max_spd in path_edges:
        c_parts.append(f"    {{ {to_node}u, {max_spd}u }},")
    c_parts.append("};")
    c_parts.append("")
    c_parts.append("const uint16_t carma_opp_meshes[CARMA_OPP_COUNT] = { " +
                   ", ".join(f"{idx}u" for idx in opp_mesh_indices) + " };")
    c_parts.append("const uint16_t carma_opp_polys[CARMA_OPP_COUNT] = { " +
                   ", ".join(f"{p}u" for p in opp_polys) + " };")
    f3d_bake.write_if_changed(os.path.join(args.out, "carma_assets.c"), "\n".join(c_parts) + "\n")

    tot_tex_bytes = sum(len(b) for _, b, _ in tex_entries)
    print(f"carma_bake: {len(chunks)} city chunks + Eagle + beacon + arrow, {len(col_tris)} col tris, {len(checkpoints)} checkpoints, {len(path_nodes)} path nodes/{len(path_edges)} edges")
    print(f"  f3dm: {len(f3dm_bytes)} B ({len(f3dm_bytes)/1024:.1f} KiB)")
    print(f"  f3dt: {len(tex_entries)} 4x4 textures, {tot_tex_bytes} B ({tot_tex_bytes/1024:.1f} KiB)")
    print(f"  spawn: ({spawn_candidate[0]:.2f}, {spawn_candidate[1]:.2f}, {spawn_candidate[2]:.2f})")


if __name__ == "__main__":
    main()
