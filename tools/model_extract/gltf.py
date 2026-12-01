"""Minimal glTF 2.0 binary (.glb) writer: one mesh, an optional texture, an optional skin and
optional material variants (KHR_materials_variants: one material per alternative skin)."""
import json
import struct

FLOAT, UBYTE, USHORT, UINT = 5126, 5121, 5123, 5125
ARRAY_BUFFER, ELEMENT_ARRAY_BUFFER = 34962, 34963
REPEAT, LINEAR, LINEAR_MIPMAP_LINEAR = 10497, 9729, 9987


class _Builder:
    def __init__(self):
        self.bin = bytearray()
        self.views, self.accessors = [], []

    def view(self, data, target=None):
        while len(self.bin) % 4:
            self.bin.append(0)
        v = {"buffer": 0, "byteOffset": len(self.bin), "byteLength": len(data)}
        if target:
            v["target"] = target
        self.bin += data
        self.views.append(v)
        return len(self.views) - 1

    def floats(self, rows, typ, minmax=False, target=ARRAY_BUFFER):
        n = len(rows[0])
        data = struct.pack("<%df" % (len(rows) * n), *(x for r in rows for x in r))
        acc = {"bufferView": self.view(data, target), "componentType": FLOAT,
               "count": len(rows), "type": typ}
        if minmax:
            acc["min"] = [min(r[k] for r in rows) for k in range(n)]
            acc["max"] = [max(r[k] for r in rows) for k in range(n)]
        self.accessors.append(acc)
        return len(self.accessors) - 1

    def ubytes(self, rows, typ):
        data = struct.pack("<%dB" % (len(rows) * len(rows[0])), *(x for r in rows for x in r))
        self.accessors.append({"bufferView": self.view(data, ARRAY_BUFFER), "componentType": UBYTE,
                               "count": len(rows), "type": typ})
        return len(self.accessors) - 1

    def indices(self, idx):
        big = max(idx) > 0xFFFF
        data = struct.pack("<%d%s" % (len(idx), "I" if big else "H"), *idx)
        self.accessors.append({"bufferView": self.view(data, ELEMENT_ARRAY_BUFFER),
                               "componentType": UINT if big else USHORT, "count": len(idx),
                               "type": "SCALAR", "min": [min(idx)], "max": [max(idx)]})
        return len(self.accessors) - 1


def _f32(v):
    """Round-trip through float32 so accessor min/max match the stored data exactly."""
    return struct.unpack("<f", struct.pack("<f", v))[0]


VARIANTS = "KHR_materials_variants"


def _textured_material(gl, b, png, alpha_mode, name, images):
    """Append an image (once per distinct PNG), texture and material; returns the material index."""
    if png not in images:
        img_view = b.view(png)
        gl.setdefault("images", []).append({"bufferView": img_view, "mimeType": "image/png", "name": name or "texture"})
        gl.setdefault("textures", []).append({"sampler": 0, "source": len(gl["images"]) - 1})
        images[png] = len(gl["textures"]) - 1
    if "samplers" not in gl:
        gl["samplers"] = [{"magFilter": LINEAR, "minFilter": LINEAR_MIPMAP_LINEAR, "wrapS": REPEAT, "wrapT": REPEAT}]
    mat = {"name": name or "material", "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 1.0,
                                                               "baseColorTexture": {"index": images[png], "texCoord": 0}}}
    if alpha_mode != "OPAQUE":
        mat["alphaMode"] = alpha_mode
        mat["doubleSided"] = True
        if alpha_mode == "MASK":
            mat["alphaCutoff"] = 0.5
    gl.setdefault("materials", []).append(mat)
    return len(gl["materials"]) - 1


def build_glb(name, positions, indices, normals=None, uv0=None, uv1=None, colors=None,
              texture_png=None, alpha_mode="OPAQUE", texture_name=None, extras=None, skin=None,
              variants=None):
    """A .glb (bytes). Vertex data is used as given (convert coordinates before calling).

    variants: [{name, png, alpha_mode, texture_name}] material variants (KHR_materials_variants,
    optional for viewers). Each gets its own material; a variant whose PNG and alpha mode equal
    the default texture's reuses the default material, and each distinct PNG is stored once.
    Needs uv0; the default (texture_png) material stays the primitive's material.

    skin: dict(joints=[{name, parent, translation, rotation, scale}] with parents listed
    before children, inverse_bind=[16 floats column-major per joint], joints0=[4 ints per
    vertex], weights0=[4 floats per vertex]). Joint nodes follow the mesh node."""
    if not positions or not indices:
        raise ValueError("empty mesh")
    b = _Builder()
    pos = [tuple(_f32(c) for c in p) for p in positions]
    attrs = {"POSITION": b.floats(pos, "VEC3", minmax=True)}
    if normals:
        attrs["NORMAL"] = b.floats(normals, "VEC3")
    if uv0:
        attrs["TEXCOORD_0"] = b.floats(uv0, "VEC2")
    if uv1:
        attrs["TEXCOORD_1"] = b.floats(uv1, "VEC2")
    if colors:
        attrs["COLOR_0"] = b.floats(colors, "VEC4")
    if skin:
        attrs["JOINTS_0"] = b.ubytes(skin["joints0"], "VEC4")
        attrs["WEIGHTS_0"] = b.floats(skin["weights0"], "VEC4")
    prim = {"attributes": attrs, "indices": b.indices(indices), "mode": 4}

    gl = {"asset": {"version": "2.0", "generator": "warriors-port tools/model_extract"},
          "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": name}],
          "meshes": [{"name": name, "primitives": [prim]}]}
    if extras:
        gl["nodes"][0]["extras"] = extras
    if skin:
        joints = skin["joints"]
        base = len(gl["nodes"])
        for j, jt in enumerate(joints):
            node = {"name": jt["name"], "translation": [_f32(v) for v in jt["translation"]],
                    "rotation": [_f32(v) for v in jt["rotation"]]}
            if any(abs(v - 1.0) > 1e-6 for v in jt["scale"]):
                node["scale"] = [_f32(v) for v in jt["scale"]]
            gl["nodes"].append(node)
        for j, jt in enumerate(joints):
            if jt["parent"] >= 0:
                if jt["parent"] >= j:
                    raise ValueError("joint parents must come first")
                gl["nodes"][base + jt["parent"]].setdefault("children", []).append(base + j)
            else:
                gl["scenes"][0]["nodes"].append(base + j)
        roots = [base + j for j, jt in enumerate(joints) if jt["parent"] < 0]
        gl["skins"] = [{"name": name + "_skin", "joints": list(range(base, base + len(joints))),
                        "skeleton": roots[0],
                        "inverseBindMatrices": b.floats(skin["inverse_bind"], "MAT4", target=None)}]
        gl["nodes"][0]["skin"] = 0
    images = {}
    if texture_png is not None and uv0:
        prim["material"] = _textured_material(gl, b, texture_png, alpha_mode, texture_name or name, images)
    else:
        gl["materials"] = [{"name": texture_name or name, "pbrMetallicRoughness": {
            "metallicFactor": 0.0, "roughnessFactor": 1.0, "baseColorFactor": [0.8, 0.8, 0.8, 1.0]}}]
        prim["material"] = 0
    if variants and uv0:
        mappings, by_material = [], {}
        for k, v in enumerate(variants):
            same = texture_png is not None and v["png"] == texture_png and v.get("alpha_mode", "OPAQUE") == alpha_mode
            m = prim["material"] if same else _textured_material(gl, b, v["png"], v.get("alpha_mode", "OPAQUE"),
                                                                 v.get("texture_name") or v["name"], images)
            if m not in by_material:
                by_material[m] = {"material": m, "variants": []}
                mappings.append(by_material[m])
            by_material[m]["variants"].append(k)
        gl["extensionsUsed"] = [VARIANTS]
        gl["extensions"] = {VARIANTS: {"variants": [{"name": v["name"]} for v in variants]}}
        prim["extensions"] = {VARIANTS: {"mappings": mappings}}

    while len(b.bin) % 4:
        b.bin.append(0)
    gl["buffers"] = [{"byteLength": len(b.bin)}]
    gl["bufferViews"] = b.views
    gl["accessors"] = b.accessors
    js = json.dumps(gl, separators=(",", ":")).encode()
    js += b" " * (-len(js) % 4)
    total = 12 + 8 + len(js) + 8 + len(b.bin)
    return (struct.pack("<III", 0x46546C67, 2, total) + struct.pack("<II", len(js), 0x4E4F534A) + js
            + struct.pack("<II", len(b.bin), 0x004E4942) + bytes(b.bin))


def read_glb(data):
    """(json dict, bin bytes) of a .glb; raises ValueError on a malformed container."""
    if len(data) < 20:
        raise ValueError("too short")
    magic, ver, total = struct.unpack_from("<III", data, 0)
    if magic != 0x46546C67 or ver != 2 or total != len(data):
        raise ValueError("bad glb header")
    jl, jt = struct.unpack_from("<II", data, 12)
    if jt != 0x4E4F534A:
        raise ValueError("first chunk isn't JSON")
    gl = json.loads(data[20:20 + jl])
    p = 20 + jl
    binb = b""
    if p < len(data):
        bl, bt = struct.unpack_from("<II", data, p)
        if bt != 0x004E4942:
            raise ValueError("second chunk isn't BIN")
        binb = data[p + 8:p + 8 + bl]
    return gl, binb


COMPONENTS = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}
FORMATS = {5120: ("b", 127.0), 5121: ("B", 255.0), 5122: ("h", 32767.0), 5123: ("H", 65535.0),
           5125: ("I", None), 5126: ("f", None)}


def accessor(gl, binb, i):
    """Rows (tuples) of accessor i, normalized integers as floats."""
    a = gl["accessors"][i]
    if "sparse" in a or "bufferView" not in a:
        raise ValueError("accessor %d: sparse or bufferless accessors are not supported" % i)
    v = gl["bufferViews"][a["bufferView"]]
    if v.get("buffer", 0) != 0:
        raise ValueError("accessor %d: only the .glb's own buffer is supported" % i)
    fmt, scale = FORMATS[a["componentType"]]
    n = COMPONENTS[a["type"]]
    size = struct.calcsize(fmt)
    stride = v.get("byteStride") or n * size
    base = v.get("byteOffset", 0) + a.get("byteOffset", 0)
    rows = []
    for k in range(a["count"]):
        row = struct.unpack_from("<%d%s" % (n, fmt), binb, base + k * stride)
        if a.get("normalized") and scale:
            row = tuple(max(x / scale, -1.0) for x in row)
        rows.append(row)
    return rows


def skinned_node(gl, tag="wmesh_hash"):
    """The character's mesh node: the first skinned mesh node (else the first mesh node), preferring
    one whose extras carry `tag` (the wmesh hash this tool writes, see cli.py)."""
    nodes = gl.get("nodes", [])
    cands = [n for n in nodes if "mesh" in n and "skin" in n] or [n for n in nodes if "mesh" in n]
    if not cands:
        raise ValueError("no mesh in the .glb")
    tagged = [n for n in cands if tag in n.get("extras", {})]
    return (tagged or cands)[0]


def check_glb(data):
    """Structural validation: views inside the buffer, accessors inside their views, index
    values below the vertex count, POSITION min/max equal to the data. Returns a summary."""
    gl, binb = read_glb(data)
    if gl["buffers"][0]["byteLength"] > len(binb):
        raise ValueError("buffer longer than BIN chunk")
    for v in gl["bufferViews"]:
        if v["byteOffset"] + v["byteLength"] > len(binb):
            raise ValueError("bufferView outside buffer")
    comps = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}
    size = {FLOAT: 4, UBYTE: 1, USHORT: 2, UINT: 4}
    fmt = {FLOAT: "f", UBYTE: "B", USHORT: "H", UINT: "I"}

    def values(i):
        a = gl["accessors"][i]
        v = gl["bufferViews"][a["bufferView"]]
        n = a["count"] * comps[a["type"]]
        if a.get("byteOffset", 0) + n * size[a["componentType"]] > v["byteLength"]:
            raise ValueError("accessor %d outside its bufferView" % i)
        return a, struct.unpack_from("<%d%s" % (n, fmt[a["componentType"]]), binb,
                                     v["byteOffset"] + a.get("byteOffset", 0))

    prim = gl["meshes"][0]["primitives"][0]
    pa, pv = values(prim["attributes"]["POSITION"])
    nv = pa["count"]
    for k in range(3):
        col = pv[k::3]
        if min(col) != pa["min"][k] or max(col) != pa["max"][k]:
            raise ValueError("POSITION min/max don't match data")
    for name, acc in prim["attributes"].items():
        a, _ = values(acc)
        if a["count"] != nv:
            raise ValueError("%s count %d != %d" % (name, a["count"], nv))
    ia, iv = values(prim["indices"])
    if ia["count"] % 3 or max(iv) >= nv:
        raise ValueError("bad indices")
    info = {"vertices": nv, "triangles": ia["count"] // 3, "attributes": sorted(prim["attributes"]),
            "images": len(gl.get("images", [])), "alphaMode": gl["materials"][0].get("alphaMode", "OPAQUE")}
    for i in range(len(gl.get("images", []))):
        v = gl["bufferViews"][gl["images"][i]["bufferView"]]
        if binb[v["byteOffset"]:v["byteOffset"] + 8] != b"\x89PNG\r\n\x1a\n":
            raise ValueError("image %d isn't a PNG" % i)
    info["variants"] = check_variants(gl)
    if "skins" in gl:
        info.update(_check_skin(gl, prim, values))
    return info


def check_variants(gl):
    """KHR_materials_variants: every mapping names an existing material and variant, and each
    variant is mapped at most once per primitive. Returns the number of variants (0 = none)."""
    ext = gl.get("extensions", {}).get(VARIANTS)
    if ext is None:
        return 0
    if VARIANTS not in gl.get("extensionsUsed", []):
        raise ValueError("%s used but not listed in extensionsUsed" % VARIANTS)
    n = len(ext["variants"])
    nmat = len(gl.get("materials", []))
    tex = len(gl.get("textures", []))
    for m in gl.get("materials", []):
        t = m["pbrMetallicRoughness"].get("baseColorTexture")
        if t and not 0 <= t["index"] < tex:
            raise ValueError("material texture out of range")
    for mesh in gl["meshes"]:
        for prim in mesh["primitives"]:
            seen = set()
            for mp in prim.get("extensions", {}).get(VARIANTS, {}).get("mappings", []):
                if not 0 <= mp["material"] < nmat:
                    raise ValueError("variant mapping to missing material %d" % mp["material"])
                for v in mp["variants"]:
                    if not 0 <= v < n or v in seen:
                        raise ValueError("bad or repeated variant index %d" % v)
                    seen.add(v)
    return n


def _node_matrix(n):
    """Column-vector 4x4 (rows) of a node's TRS."""
    t = n.get("translation", [0.0, 0.0, 0.0])
    x, y, z, w = n.get("rotation", [0.0, 0.0, 0.0, 1.0])
    s = n.get("scale", [1.0, 1.0, 1.0])
    r = [[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
         [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
         [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]
    return [[r[i][0] * s[0], r[i][1] * s[1], r[i][2] * s[2], t[i]] for i in range(3)] + [[0.0, 0.0, 0.0, 1.0]]


def _mul(a, b):
    return [[sum(a[r][k] * b[k][c] for k in range(4)) for c in range(4)] for r in range(4)]


def _check_skin(gl, prim, values):
    """Skin validation: joints are distinct nodes in one acyclic tree, one MAT4 IBM per joint,
    JOINTS_0 inside the joint list, WEIGHTS_0 summing to 1, and world x IBM = identity at the
    stored (bind) pose. Returns joints count and the worst bind error."""
    sk = gl["skins"][0]
    joints = sk["joints"]
    nodes = gl["nodes"]
    if len(set(joints)) != len(joints) or any(not 0 <= j < len(nodes) for j in joints):
        raise ValueError("bad skin joint list")
    parent = {}
    for i, n in enumerate(nodes):
        for c in n.get("children", []):
            if c in parent:
                raise ValueError("node %d has two parents" % c)
            parent[c] = i
    world = {}

    def node_world(i, depth=0):
        if depth > len(nodes):
            raise ValueError("node cycle")
        if i not in world:
            m = _node_matrix(nodes[i])
            world[i] = m if i not in parent else _mul(node_world(parent[i], depth + 1), m)
        return world[i]

    ia, ibm = values(sk["inverseBindMatrices"])
    if ia["type"] != "MAT4" or ia["count"] != len(joints):
        raise ValueError("inverseBindMatrices must be one MAT4 per joint")
    err = 0.0
    for k, j in enumerate(joints):
        inv = [[ibm[16 * k + c * 4 + r] for c in range(4)] for r in range(4)]
        prod = _mul(node_world(j), inv)
        err = max(err, max(abs(prod[r][c] - (1.0 if r == c else 0.0)) for r in range(4) for c in range(4)))
    _, jv = values(prim["attributes"]["JOINTS_0"])
    if max(jv) >= len(joints):
        raise ValueError("JOINTS_0 outside the skin's joint list")
    _, wv = values(prim["attributes"]["WEIGHTS_0"])
    for i in range(0, len(wv), 4):
        if abs(sum(wv[i:i + 4]) - 1.0) > 1e-3 or min(wv[i:i + 4]) < 0:
            raise ValueError("WEIGHTS_0 not normalized at vertex %d" % (i // 4))
    if err > 1e-3:
        raise ValueError("world x inverse bind isn't identity (error %.3g)" % err)
    return {"joints": len(joints), "bind_error": err}
