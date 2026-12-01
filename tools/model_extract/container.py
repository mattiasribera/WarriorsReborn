"""Rockstar Toronto asset container walker (packs and bare items).

Pack file:  {count, total, 0, 0xDE686795} followed by `count` items.
Item:       {nchunks, S, 0, namehash} followed by class chunks
            {class, size, 0, hash} + payload[size] until the payload sizes sum to S.
Bare item:  a single item at offset 0 (no pack header).

File names from the WAD extraction can't be trusted, so everything here classifies by
content (chunk class, and the head of 0x47 meshes).
"""
import os
import struct
from collections import namedtuple

PACK_MAGIC = 0xDE686795

CLASS_MESH = 0x47
CLASS_TEXTURE = 0x2A
CLASS_POSE = 0x28

Chunk = namedtuple("Chunk", "cls hash offset size")   # offset: payload start in the file buffer
Item = namedtuple("Item", "hash chunks")


def _read_item(buf, p):
    """Parse one item at p. Returns (Item, next_offset) or None when it doesn't fit."""
    if p + 16 > len(buf):
        return None
    n, total, zero, h = struct.unpack_from("<IIII", buf, p)
    if zero:
        return None
    p += 16
    acc, chunks = 0, []
    while acc < total:
        if p + 16 > len(buf):
            return None
        c, s, z2, h2 = struct.unpack_from("<IIII", buf, p)
        if z2 or acc + s > total or p + 16 + s > len(buf):
            return None
        chunks.append(Chunk(c, h2, p + 16, s))
        acc += s
        p += 16 + s
    if not chunks:
        return None
    return Item(h, chunks), p


def parse_pack(buf):
    """Items of a pack file, or None when buf isn't a well-formed pack."""
    if len(buf) < 16:
        return None
    n, total, zero, magic = struct.unpack_from("<IIII", buf, 0)
    if zero or magic != PACK_MAGIC:
        return None
    p, out = 16, []
    for _ in range(n):
        r = _read_item(buf, p)
        if r is None:
            return None
        item, p = r
        out.append(item)
    return out


def parse_bare(buf):
    """A bare item (single item at offset 0), or None."""
    if len(buf) < 32:
        return None
    r = _read_item(buf, 0)
    return r[0] if r else None


def parse_items(buf):
    """Items in a file: pack first, then bare item; [] when neither."""
    items = parse_pack(buf)
    if items is not None:
        return items
    item = parse_bare(buf)
    return [item] if item else []


def classify(buf, chunk):
    """Content kind of a chunk: prop/char/multipart/mesh, texture, pose or class_0xNN."""
    if chunk.cls == CLASS_MESH and chunk.size >= 8:
        head0, head1 = struct.unpack_from("<II", buf, chunk.offset)
        return {(2, 0x6D): "prop", (1, 0x76): "char", (3, 0x67): "multipart"}.get((head0, head1), "mesh")
    if chunk.cls == CLASS_TEXTURE:
        return "texture"
    if chunk.cls == CLASS_POSE:
        return "pose"
    return "class_%#04x" % chunk.cls


class Asset:
    """One unique (kind, hash) asset, with the first source that held it."""

    __slots__ = ("kind", "hash", "source", "data", "copies", "variants", "item", "sources", "siblings")

    def __init__(self, kind, h, source, data, item=None, siblings=None):
        self.kind, self.hash, self.source, self.data = kind, h, source, data
        self.copies = 1      # occurrences across all files
        self.variants = 1    # distinct byte contents seen under this hash
        self.item = item     # hash of the item that held the first copy
        self.sources = [source]   # every file holding a copy, in walk order
        self.siblings = siblings or {}   # class -> payload of the other chunks of the first item


def walk(root, kinds=None):
    """Walk every pack and bare item under root and deduplicate by (kind, name hash).

    Returns (assets, stats): assets maps (kind, hash) -> Asset; stats counts files.
    `kinds` limits which payloads are kept in memory (all are still counted).
    """
    assets, stats = {}, {"files": 0, "packs": 0, "bare": 0, "other": 0}
    seen_digest = {}
    for dp, dn, fn in os.walk(root):
        dn.sort()
        for f in sorted(fn):
            path = os.path.join(dp, f)
            stats["files"] += 1
            with open(path, "rb") as fh:
                buf = fh.read()
            items = parse_pack(buf)
            if items is not None:
                stats["packs"] += 1
            else:
                bare = parse_bare(buf)
                items = [bare] if bare else []
                stats["bare" if bare else "other"] += 1
            rel = os.path.relpath(path, root)
            for item in items:
                for ch in item.chunks:
                    kind = classify(buf, ch)
                    key = (kind, ch.hash)
                    keep = kinds is None or kind in kinds
                    data = buf[ch.offset:ch.offset + ch.size] if keep else None
                    a = assets.get(key)
                    if a is None:
                        sib = ({c.cls: buf[c.offset:c.offset + c.size] for c in item.chunks if c is not ch}
                               if keep and kind == "char" else None)
                        assets[key] = Asset(kind, ch.hash, rel, data, item.hash, sib)
                        seen_digest[key] = {hash(data)} if keep else set()
                    else:
                        a.copies += 1
                        a.sources.append(rel)
                        if keep:
                            d = hash(data)
                            if d not in seen_digest[key]:
                                seen_digest[key].add(d)
                                a.variants += 1
    return assets, stats
