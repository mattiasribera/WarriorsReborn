"""Channel packing of the <hash>_n / <hash>_s companions (runtime/src/normal_maps.h). Change the
contract here only: every writer goes through pack_normal and pack_spec.

_n (both contracts): tangent-space normal, OpenGL convention (+Y = green up the image), rgb =
   n * 0.5 + 0.5, flat = (128, 128, 255); alpha 255 (no --parallax depth).
_s, contract "pbr" (proposal for the --char-pbr shader, T2a):
   R = roughness (0 mirror .. 255 fully rough, perceptual / GGX alpha = R^2),
   G = specular (F0) scale: F0 = 0.08 x G (G = 0.5 -> F0 0.04, Substance's "specular level"),
   B = material id x 16 (MATERIALS below; id = floor(B / 16)),
   A = hair anisotropy (0 none .. 255 full; strands run along the runtime's hair mask direction).
_s, contract "legacy" (what the runtime reads today, plus tools/material_shine.py's B / A):
   R = intensity, G = gloss (1 - roughness), B = shine (= R), A = gloss (= G).
_h (hair data, written next to the pbr _s; hair texels only, everything else (128, 128, 0, 0)):
   RG = strand flow: the root -> tip direction of the hair strands in the same tangent space as _n
        (R = +X = +u, right along the image; G = +Y = up the image, OpenGL), rg = f * 0.5 + 0.5, a
        unit vector on hair; (128, 128) = no direction (no hair);
   B  = hair length (shell height) 0 .. 255: 0 no hair, 255 the character's longest scalp hair;
        tapers to 0 over a few millimetres at every hairline (brows ~0.15, beards ~0.4, stubble lower),
        never at a UV island border; the shader scales its own world-space maximum by it;
   A  = strand id: per-strand noise, uniform 0 .. 255, constant along a strand (along RG) and
        changing every strand width across it; compare with a shell's / card's height fraction to
        cut strands (alpha = A >= shell fraction ^ k), or seed per-strand tint / shift.
"""
import numpy as np

MATERIALS = ("none", "skin", "hair", "eyes", "lips", "leather", "denim", "cotton", "metal")
MATERIAL_ID = {m: i for i, m in enumerate(MATERIALS)}
CONTRACTS = ("pbr", "legacy")


def _u8(x):
    return np.clip(np.round(np.asarray(x, dtype=np.float32) * 255.0), 0, 255).astype(np.uint8)


def pack_normal(n):
    """H x W x 3 float normals (any length) -> H x W x 4 uint8 _n texels."""
    n = np.asarray(n, dtype=np.float32)
    n = n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-8)
    out = np.empty(n.shape[:2] + (4,), dtype=np.uint8)
    out[..., :3] = np.clip(np.round(n * 127.5 + 127.5), 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def pack_spec(roughness, f0_scale, material, anisotropy, contract="pbr"):
    """H x W maps (roughness, F0 scale and anisotropy in 0..1, material ids) -> H x W x 4 uint8 _s texels."""
    if contract not in CONTRACTS:
        raise ValueError("unknown _s contract %r (one of %s)" % (contract, ", ".join(CONTRACTS)))
    r = np.clip(np.asarray(roughness, dtype=np.float32), 0, 1)
    out = np.empty(r.shape + (4,), dtype=np.uint8)
    if contract == "pbr":
        out[..., 0] = _u8(r)
        out[..., 1] = _u8(np.clip(f0_scale, 0, 1))
        out[..., 2] = np.clip(np.asarray(material, dtype=np.int32) * 16, 0, 255).astype(np.uint8)
        out[..., 3] = _u8(np.clip(anisotropy, 0, 1))
    else:
        gloss = 1.0 - r
        inten = np.clip(f0_scale, 0, 1) * (0.1 + 0.9 * gloss * gloss)
        out[..., 0] = out[..., 2] = _u8(inten)
        out[..., 1] = out[..., 3] = _u8(gloss)
    return out


def pack_hair(flow, length, strand):
    """_h texels: flow H x W x 2 in IMAGE axes (x right, y DOWN the image, root -> tip; any length,
    0 = none), length and strand id H x W in 0..1 -> H x W x 4 uint8 (RG tangent-space flow with
    +Y up the image, B length, A strand id)."""
    f = np.asarray(flow, dtype=np.float32)
    n = np.linalg.norm(f, axis=-1, keepdims=True)
    f = np.where(n > 1e-6, f / np.maximum(n, 1e-6), 0.0)
    out = np.empty(f.shape[:2] + (4,), dtype=np.uint8)
    out[..., 0] = np.clip(np.round(f[..., 0] * 127.5 + 127.5), 0, 255).astype(np.uint8)
    out[..., 1] = np.clip(np.round(-f[..., 1] * 127.5 + 127.5), 0, 255).astype(np.uint8)
    none = n[..., 0] <= 1e-6
    out[none, 0] = out[none, 1] = 128
    out[..., 2] = _u8(np.clip(length, 0, 1))
    out[..., 3] = _u8(np.clip(strand, 0, 1))
    return out


def unpack_hair(texels):
    """(flow H x W x 2 image axes, length, strand id) of _h texels (pack_hair's inverse, for previews)."""
    t = np.asarray(texels, dtype=np.float32)
    flow = np.stack([(t[..., 0] - 127.5) / 127.5, -(t[..., 1] - 127.5) / 127.5], axis=-1)
    flow[(texels[..., 0] == 128) & (texels[..., 1] == 128)] = 0.0
    return flow, t[..., 2] / 255.0, t[..., 3] / 255.0
