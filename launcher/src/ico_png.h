#pragma once
/* A minimal reader for the PNG images inside an .ico (the assets/icon wr-*.ico files store their sizes from 40 px
 * up as PNGs, tools/icon/make_icon.py): 8-bit non-interlaced RGBA or palette (PLTE + tRNS) PNGs,
 * zlib-compressed. Header only so a test can include it. Returns false on anything else or on any
 * damaged data; never reads outside [d, d + n). */
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace icopng {

struct Bits {
    const uint8_t *p;
    size_t n, pos = 0;
    uint32_t buf = 0;
    int cnt = 0;
    bool bad = false;
    uint32_t get(int k) {
        while (cnt < k) {
            if (pos >= n) { bad = true; return 0; }
            buf |= (uint32_t)p[pos++] << cnt, cnt += 8;
        }
        uint32_t v = buf & ((1u << k) - 1);
        buf >>= k, cnt -= k;
        return v;
    }
};

struct Huff {
    uint16_t count[16], sym[288];
    bool build(const uint8_t *len, int n) {
        memset(count, 0, sizeof count);
        for (int i = 0; i < n; i++) count[len[i]]++;
        count[0] = 0;
        int left = 1;
        for (int l = 1; l < 16; l++) {
            left = left * 2 - count[l];
            if (left < 0) return false;
        }
        uint16_t offs[16] = {0};
        for (int l = 1; l < 15; l++) offs[l + 1] = offs[l] + count[l];
        for (int i = 0; i < n; i++)
            if (len[i]) sym[offs[len[i]]++] = (uint16_t)i;
        return true;
    }
    int decode(Bits &b) const {
        int code = 0, first = 0, index = 0;
        for (int l = 1; l < 16; l++) {
            code |= (int)b.get(1);
            if (b.bad) return -1;
            int c = count[l];
            if (code - c < first) return sym[index + (code - first)];
            index += c, first += c, first <<= 1, code <<= 1;
        }
        return -1;
    }
};

/* Raw DEFLATE (RFC 1951); out must end up exactly want bytes long. */
inline bool inflate(const uint8_t *p, size_t n, std::vector<uint8_t> &out, size_t want) {
    static const uint16_t lbase[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint16_t lext[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t dbase[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const uint16_t dext[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    Bits b{p, n};
    out.clear();
    int last;
    do {
        last = (int)b.get(1);
        int type = (int)b.get(2);
        if (b.bad) return false;
        if (type == 0) {
            b.buf = 0, b.cnt = 0;
            if (b.pos + 4 > n) return false;
            size_t len = p[b.pos] | p[b.pos + 1] << 8;
            if ((size_t)(p[b.pos + 2] | p[b.pos + 3] << 8) != (~len & 0xFFFF)) return false;
            b.pos += 4;
            if (b.pos + len > n || out.size() + len > want) return false;
            out.insert(out.end(), p + b.pos, p + b.pos + len);
            b.pos += len;
        } else if (type == 1 || type == 2) {
            Huff lit, dist;
            uint8_t len[320];
            if (type == 1) {
                int i = 0;
                for (; i < 144; i++) len[i] = 8;
                for (; i < 256; i++) len[i] = 9;
                for (; i < 280; i++) len[i] = 7;
                for (; i < 288; i++) len[i] = 8;
                lit.build(len, 288);
                for (i = 0; i < 30; i++) len[i] = 5;
                dist.build(len, 30);
            } else {
                static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
                int nlen = (int)b.get(5) + 257, ndist = (int)b.get(5) + 1, ncode = (int)b.get(4) + 4;
                if (b.bad || nlen > 286 || ndist > 30) return false;
                uint8_t cl[19] = {0};
                for (int i = 0; i < ncode; i++) cl[order[i]] = (uint8_t)b.get(3);
                Huff ch;
                if (b.bad || !ch.build(cl, 19)) return false;
                int idx = 0;
                while (idx < nlen + ndist) {
                    int s = ch.decode(b);
                    if (s < 0) return false;
                    if (s < 16) { len[idx++] = (uint8_t)s; continue; }
                    int rep, val = 0;
                    if (s == 16) {
                        if (idx == 0) return false;
                        val = len[idx - 1], rep = 3 + (int)b.get(2);
                    } else rep = s == 17 ? 3 + (int)b.get(3) : 11 + (int)b.get(7);
                    if (b.bad || idx + rep > nlen + ndist) return false;
                    while (rep--) len[idx++] = (uint8_t)val;
                }
                if (!lit.build(len, nlen) || !dist.build(len + nlen, ndist)) return false;
            }
            for (;;) {
                int s = lit.decode(b);
                if (s < 0) return false;
                if (s < 256) {
                    if (out.size() >= want) return false;
                    out.push_back((uint8_t)s);
                } else if (s == 256) break;
                else {
                    s -= 257;
                    if (s >= 29) return false;
                    size_t l = lbase[s] + b.get(lext[s]);
                    int ds = dist.decode(b);
                    if (ds < 0 || ds >= 30) return false;
                    size_t dd = dbase[ds] + b.get(dext[ds]);
                    if (b.bad || dd > out.size() || out.size() + l > want) return false;
                    for (size_t i = 0; i < l; i++) out.push_back(out[out.size() - dd]);
                }
            }
        } else return false;
    } while (!last);
    return out.size() == want;
}

inline uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

/* A size x size PNG as top-down B G R A rows (px.size() = size * size * 4). */
inline bool decode(const uint8_t *d, size_t n, int size, std::vector<uint8_t> &px) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (n < 8 + 25 || memcmp(d, sig, 8) != 0) return false;
    int ctype = -1;
    uint8_t pal[256][4];
    memset(pal, 255, sizeof pal);
    std::vector<uint8_t> idat;
    bool have_hdr = false;
    for (size_t o = 8; o + 12 <= n;) {
        uint32_t len = be32(d + o);
        const uint8_t *t = d + o + 4, *c = d + o + 8;
        if (len > n - o - 12) return false;
        if (!memcmp(t, "IHDR", 4)) {
            if (len != 13 || be32(c) != (uint32_t)size || be32(c + 4) != (uint32_t)size || c[8] != 8 || c[10] || c[11] || c[12]) return false;
            ctype = c[9], have_hdr = true;
            if (ctype != 6 && ctype != 3) return false;
        } else if (!memcmp(t, "PLTE", 4)) {
            for (uint32_t i = 0; i < len / 3 && i < 256; i++) memcpy(pal[i], c + 3 * i, 3);
        } else if (!memcmp(t, "tRNS", 4)) {
            for (uint32_t i = 0; i < len && i < 256; i++) pal[i][3] = c[i];
        } else if (!memcmp(t, "IDAT", 4)) idat.insert(idat.end(), c, c + len);
        else if (!memcmp(t, "IEND", 4)) break;
        o += 12 + len;
    }
    if (!have_hdr || idat.size() < 6) return false;
    const size_t bpp = ctype == 6 ? 4 : 1, stride = (size_t)size * bpp;
    std::vector<uint8_t> raw;
    if (!inflate(idat.data() + 2, idat.size() - 2, raw, (stride + 1) * size)) return false;
    std::vector<uint8_t> img((size_t)size * stride);
    for (int y = 0; y < size; y++) {
        const uint8_t *src = &raw[(stride + 1) * y];
        uint8_t *row = &img[stride * y];
        const uint8_t *up = y ? row - stride : nullptr;
        for (size_t x = 0; x < stride; x++) {
            int a = x >= bpp ? row[x - bpp] : 0, b = up ? up[x] : 0, c = x >= bpp && up ? up[x - bpp] : 0, v = src[x + 1];
            switch (src[0]) {
            case 0: break;
            case 1: v += a; break;
            case 2: v += b; break;
            case 3: v += (a + b) / 2; break;
            case 4: {
                int pp = a + b - c, pa = abs(pp - a), pb = abs(pp - b), pc = abs(pp - c);
                v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
                break;
            }
            default: return false;
            }
            row[x] = (uint8_t)v;
        }
    }
    px.resize((size_t)size * size * 4);
    for (size_t i = 0; i < (size_t)size * size; i++) {
        uint8_t r, g, b, a;
        if (ctype == 6) r = img[4 * i], g = img[4 * i + 1], b = img[4 * i + 2], a = img[4 * i + 3];
        else r = pal[img[i]][0], g = pal[img[i]][1], b = pal[img[i]][2], a = pal[img[i]][3];
        px[4 * i] = b, px[4 * i + 1] = g, px[4 * i + 2] = r, px[4 * i + 3] = a;
    }
    return true;
}

} // namespace icopng
