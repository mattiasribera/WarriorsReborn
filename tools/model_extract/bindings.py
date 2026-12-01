"""Model -> texture bindings from the global resource list (Main.wad0/warriors.glr).

warriors.glr is a bare item. Its class-0x46 chunk is a table:
  {count, 0, 0, 0} then `count` records of 9 u32:
  {id, link, model, tex0, tex1, model_size, model_size, tex0_size, tex1_size}
model/tex0/tex1 are chunk name hashes (0 = none); sizes are item sizes (+0x20); `link` is
another record's id or 0. tex0 is the model's base colour texture.
Located by content: any bare item holding a 0x46 chunk whose records fit exactly.

Skinned characters are bound by the class-0x44 chunk of the same file instead:
  {count, 0, 0, 0} then `count` records of 8 u32:
  {id, group, model, tex, unknown, model_size, model_size, tex_size}
`id` is the hash of the character's 0x47 chunk for the record that pack ships with; `model`
is the character's item hash and `tex` a texture (0x2a) hash. A model has one record per
skin; `group` is shared by related skins (meaning unknown).
"""
import os
import struct
from collections import namedtuple

from .container import parse_bare

CLASS_BINDINGS = 0x46
CLASS_SKINS = 0x44
RECORD = 0x24
SKIN_RECORD = 0x20

Binding = namedtuple("Binding", "id link model tex0 tex1")
Skin = namedtuple("Skin", "id group model tex")


def parse_binding_chunk(payload):
    """Records of a 0x46 payload, or None when it doesn't look like the table."""
    if len(payload) < 16:
        return None
    n = struct.unpack_from("<I", payload, 0)[0]
    if 16 + n * RECORD > len(payload) or len(payload) - (16 + n * RECORD) >= 16:
        return None
    out = []
    for i in range(n):
        w = struct.unpack_from("<9I", payload, 16 + i * RECORD)
        if w[5] != w[6]:
            return None
        out.append(Binding(w[0], w[1], w[2], w[3], w[4]))
    return out


def parse_skin_chunk(payload):
    """Records of a 0x44 payload, or None when it doesn't look like the skin table."""
    if len(payload) < 16:
        return None
    n = struct.unpack_from("<I", payload, 0)[0]
    if 16 + n * SKIN_RECORD > len(payload) or len(payload) - (16 + n * SKIN_RECORD) >= 16:
        return None
    out = []
    for i in range(n):
        w = struct.unpack_from("<8I", payload, 16 + i * SKIN_RECORD)
        if w[5] != w[6]:
            return None
        out.append(Skin(w[0], w[1], w[2], w[3]))
    return out


def skins_for(records, chunk_hash, item_hash):
    """Skin records of one character: the record whose id is the 0x47 chunk hash first (exact
    match), then the other records of the same model item, in table order."""
    exact = [r for r in records if r.id == chunk_hash]
    return exact + [r for r in records if r.model == item_hash and r not in exact]


def load_bindings(root):
    """All binding records found under root, with the files they came from."""
    return _load_tables(root, CLASS_BINDINGS, parse_binding_chunk)


def load_skin_bindings(root):
    """All character skin records (0x44) found under root, with the files they came from."""
    return _load_tables(root, CLASS_SKINS, parse_skin_chunk)


def _load_tables(root, cls, parser):
    found, sources, seen = [], [], set()
    for dp, dn, fn in os.walk(root):
        dn.sort()
        for f in sorted(fn):
            path = os.path.join(dp, f)
            if os.path.getsize(path) < 64:
                continue
            with open(path, "rb") as fh:
                head = fh.read(32)
            n, total, zero, _ = struct.unpack_from("<IIII", head, 0)
            c = struct.unpack_from("<I", head, 16)[0]
            if zero or not 1 <= n <= 64 or c == 0x47:   # quick reject before a full read
                continue
            with open(path, "rb") as fh:
                buf = fh.read()
            item = parse_bare(buf)
            if not item:
                continue
            for ch in item.chunks:
                if ch.cls == cls:
                    payload = buf[ch.offset:ch.offset + ch.size]
                    recs = parser(payload)
                    if recs and payload not in seen:   # the glr is stored twice; count it once
                        seen.add(payload)
                        found += recs
                        sources.append(os.path.relpath(path, root))
    return found, sources


def textures_by_model(records):
    """model hash -> ordered unique list of (tex0, tex1) pairs, in table order."""
    out = {}
    for r in records:
        if not r.model:
            continue
        pairs = out.setdefault(r.model, [])
        pair = (r.tex0, r.tex1)
        if pair not in pairs:
            pairs.append(pair)
    return out
