#include "im.h"
#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void put32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v;
}

#if defined(HAVE_LIBDEFLATE)
#include <libdeflate.h>
const char *const deflate_name = "libdeflate";
int im_zinflate(const uint8_t *s, size_t n, uint8_t *d, size_t dn) {
  struct libdeflate_decompressor *z = libdeflate_alloc_decompressor();
  size_t got = 0, used = 0;
  int r =
      z && libdeflate_zlib_decompress_ex(z, s, n, d, dn, &used, &got) == LIBDEFLATE_SUCCESS && got == dn && used == n
          ? 0
          : -1;
  libdeflate_free_decompressor(z);
  return r;
}
static int zdeflate(const uint8_t *s, size_t n, int effort, buf *o) {
  struct libdeflate_compressor *z = libdeflate_alloc_compressor(effort < 0    ? 6
                                                                : effort == 0 ? 1
                                                                : effort == 9 ? 12
                                                                              : effort);
  if (!z)
    return -1;
  size_t cap = libdeflate_zlib_compress_bound(z, n), got = 0;
  uint8_t *dst = cap >= n ? buf_try_room(o, cap) : NULL;
  if (dst)
    got = libdeflate_zlib_compress(z, s, n, dst, cap);
  libdeflate_free_compressor(z);
  o->n += got;
  return got ? 0 : -1;
}
#elif defined(HAVE_ZLIB)
#include <zlib.h>
const char *const deflate_name = "zlib";
int im_zinflate(const uint8_t *s, size_t n, uint8_t *d, size_t dn) {
  uLongf got = (uLongf)dn;
  uLong used = (uLong)n;
  if ((size_t)got != dn || (size_t)used != n)
    return -1;
  return uncompress2(d, &got, s, &used) == Z_OK && got == dn && used == n ? 0 : -1;
}
static int zdeflate(const uint8_t *s, size_t n, int effort, buf *o) {
  if (n > ULONG_MAX)
    return -1;
  uLongf got = compressBound((uLong)n);
  uint8_t *dst = got >= n && got <= SIZE_MAX ? buf_try_room(o, (size_t)got) : NULL;
  if (!dst || compress2(dst, &got, s, (uLong)n, effort < 0 ? 6 : effort ? effort : 1) != Z_OK)
    return -1;
  o->n += got;
  return 0;
}
#else
const char *const deflate_name = "built-in";
static const uint16_t lbase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                   31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t dbase[30] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                   33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                   1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t dext[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
static const uint8_t clorder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

// Inflate uses a 9-bit lookup table with a bitwise fallback for longer Huffman codes.
typedef struct {
  const uint8_t *s, *e;
  uint64_t bits;
  int nb, over;
} bitin;
typedef struct {
  uint16_t fast[512], count[16], sym[288];
} huff;
static void need(bitin *b, int n) {
  for (; b->nb < n && b->s < b->e; b->nb += 8)
    b->bits |= (uint64_t)*b->s++ << b->nb;
}
static unsigned bits(bitin *b, int n) {
  need(b, n);
  if (b->nb < n) {
    b->over = 1;
    return 0;
  }
  unsigned v = (unsigned)(b->bits & ((1u << n) - 1));
  b->bits >>= n, b->nb -= n;
  return v;
}
static int build(huff *h, const uint8_t *len, int n, int complete) {
  uint16_t off[16];
  int max = 0, left = 1;
  memset(h, 0, sizeof *h);
  for (int i = 0; i < n; i++) {
    if (len[i] > 15)
      return -1;
    h->count[len[i]]++;
    if (len[i] > max)
      max = len[i];
  }
  h->count[0] = 0;
  for (int i = 1; i <= 15; i++)
    if ((left = 2 * left - h->count[i]) < 0)
      return -1;
  // Require a complete code-length tree and one-bit codes for single-symbol literal or distance trees.
  if (left && (complete || max > 1))
    return -1;
  off[1] = 0;
  for (int i = 1; i < 15; i++)
    off[i + 1] = off[i] + h->count[i];
  for (int i = 0; i < n; i++)
    if (len[i])
      h->sym[off[len[i]]++] = (uint16_t)i;
  for (int l = 1, code = 0, k = 0; l <= 9; l++, code <<= 1)
    for (int c = 0; c < h->count[l]; c++, code++, k++) {
      int rev = 0;
      for (int i = 0; i < l; i++)
        rev |= ((code >> i) & 1) << (l - 1 - i);
      for (int j = rev; j < 512; j += 1 << l)
        h->fast[j] = (uint16_t)(h->sym[k] << 4 | l);
    }
  return 0;
}
static int decode(bitin *b, const huff *h) {
  need(b, 9);
  unsigned e = h->fast[b->bits & 511];
  if (e && b->nb >= (int)(e & 15)) {
    b->bits >>= e & 15;
    b->nb -= e & 15;
    return (int)(e >> 4);
  }
  for (int l = 1, code = 0, first = 0, index = 0; l <= 15; l++) {
    code |= (int)bits(b, 1);
    if (b->over)
      return -1;
    if (code >= first && code - first < h->count[l])
      return h->sym[index + code - first];
    index += h->count[l], first = (first + h->count[l]) << 1, code <<= 1;
  }
  return -1;
}
static uint32_t adler(const uint8_t *s, size_t n) {
  uint32_t a = 1, b = 0;
  for (size_t i = 0; i < n;) {
    size_t step = n - i < 5552 ? n - i : 5552;
    for (size_t e = i + step; i < e; i++)
      a += s[i], b += a;
    a %= 65521, b %= 65521;
  }
  return b << 16 | a;
}
int im_zinflate(const uint8_t *s, size_t n, uint8_t *d, size_t dn) {
  if (n < 6 || (s[0] & 15) != 8 || s[0] >> 4 > 7 || (s[1] & 32) || (s[0] << 8 | s[1]) % 31)
    return -1;
  bitin b = {s + 2, s + n - 4, 0, 0, 0};
  size_t o = 0;
  for (int last = 0; !last;) {
    last = (int)bits(&b, 1);
    int type = (int)bits(&b, 2);
    if (b.over)
      return -1;
    if (type == 0) {
      b.bits >>= b.nb & 7, b.nb -= b.nb & 7;
      unsigned len = bits(&b, 16), inv = bits(&b, 16);
      if (b.over || (len ^ inv) != 65535)
        return -1;
      while (len && b.nb) {
        if (o >= dn)
          return -1;
        d[o++] = (uint8_t)bits(&b, 8);
        len--;
      }
      if (len > (size_t)(b.e - b.s) || len > dn - o)
        return -1;
      memcpy(d + o, b.s, len), b.s += len, o += len;
      continue;
    }
    huff h[2];
    uint8_t len[320] = {0};
    if (type == 1) {
      for (int i = 0; i < 288; i++)
        len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
      for (int i = 0; i < 32; i++)
        len[288 + i] = 5;
      if (build(&h[0], len, 288, 0) || build(&h[1], len + 288, 32, 0))
        return -1;
    } else if (type == 2) {
      int nl = (int)bits(&b, 5) + 257, nd = (int)bits(&b, 5) + 1, nc = (int)bits(&b, 4) + 4;
      if (b.over || nl > 286)
        return -1;
      uint8_t cl[19] = {0};
      for (int i = 0; i < nc; i++)
        cl[clorder[i]] = (uint8_t)bits(&b, 3);
      if (b.over || build(&h[0], cl, 19, 1))
        return -1;
      for (int i = 0; i < nl + nd;) {
        int sym = decode(&b, &h[0]), rep = 0, val = 0;
        if (sym < 0)
          return -1;
        if (sym < 16) {
          len[i++] = (uint8_t)sym;
          continue;
        }
        if (sym == 16) {
          if (!i)
            return -1;
          val = len[i - 1], rep = 3 + (int)bits(&b, 2);
        } else
          rep = sym == 17 ? 3 + (int)bits(&b, 3) : 11 + (int)bits(&b, 7);
        if (i + rep > nl + nd)
          return -1;
        while (rep--)
          len[i++] = (uint8_t)val;
      }
      if (b.over || !len[256] || build(&h[0], len, nl, 0) || build(&h[1], len + nl, nd, 0))
        return -1;
    } else
      return -1;
    for (;;) {
      int sym = decode(&b, &h[0]);
      if (sym < 256) {
        if (sym < 0 || o >= dn)
          return -1;
        d[o++] = (uint8_t)sym;
        continue;
      }
      if (sym == 256)
        break;
      if ((sym -= 257) >= 29)
        return -1;
      size_t l = lbase[sym] + bits(&b, lext[sym]);
      int ds = decode(&b, &h[1]);
      if (ds < 0 || ds >= 30)
        return -1;
      size_t dist = dbase[ds] + bits(&b, dext[ds]);
      if (b.over || dist > o || dist > (1u << ((s[0] >> 4) + 8)) || l > dn - o)
        return -1;
      for (uint8_t *p = d + o, *q = p - dist; l--; o++)
        *p++ = *q++;
    }
  }
  return !b.over && o == dn && b.s == b.e && b.nb < 8 && adler(d, dn) == be32(s + n - 4) ? 0 : -1;
}

// Deflate uses hash-chain LZ77 and dynamic Huffman blocks of up to 64K symbols.
typedef struct {
  buf *o;
  uint64_t bits;
  int nb, failed;
} bitout;
static void put(bitout *w, unsigned v, int n) {
  if (w->failed)
    return;
  w->bits |= (uint64_t)v << w->nb, w->nb += n;
  while (w->nb >= 8) {
    if (w->o->n == w->o->cap && !buf_try_room(w->o, 1)) {
      w->failed = 1;
      return;
    }
    w->o->p[w->o->n++] = (uint8_t)w->bits;
    w->bits >>= 8, w->nb -= 8;
  }
}
typedef struct {
  uint32_t f;
  int s;
} leaf;
static int leafcmp(const void *a, const void *b) {
  const leaf *x = a, *y = b;
  return x->f != y->f ? (x->f < y->f ? -1 : 1) : x->s - y->s;
}
// Rescale frequencies until the Huffman code lengths fit within maxbits.
static void lengths(uint32_t *freq, int n, int maxbits, uint8_t *len) {
  int used = 0;
  for (int i = 0; i < n; i++)
    used += freq[i] > 0;
  for (int i = 0; used < 2; i++)
    if (!freq[i])
      freq[i] = 1, used++;
  memset(len, 0, (size_t)n);
  for (int shift = 0;; shift++) {
    leaf L[288];
    uint32_t w[576];
    int parent[576], depth[576], m = 0;
    for (int i = 0; i < n; i++)
      if (freq[i])
        L[m] = (leaf){(freq[i] >> shift) | 1, i}, m++;
    qsort(L, (size_t)m, sizeof *L, leafcmp);
    for (int i = 0; i < m; i++)
      w[i] = L[i].f;
    for (int a = 0, b = m, next = m; next < 2 * m - 1; next++) {
      int x = a < m && (b >= next || w[a] <= w[b]) ? a++ : b++;
      int y = a < m && (b >= next || w[a] <= w[b]) ? a++ : b++;
      w[next] = w[x] + w[y], parent[x] = parent[y] = next;
    }
    int mx = depth[2 * m - 2] = 0;
    for (int i = 2 * m - 3; i >= 0; i--)
      if ((depth[i] = depth[parent[i]] + 1) > mx && i < m)
        mx = depth[i];
    if (mx <= maxbits) {
      for (int i = 0; i < m; i++)
        len[L[i].s] = (uint8_t)depth[i];
      return;
    }
  }
}
static void codes(const uint8_t *len, int n, uint16_t *code) {
  int count[16] = {0}, next[16] = {0};
  for (int i = 0; i < n; i++)
    count[len[i]]++;
  count[0] = 0;
  for (int b = 1, c = 0; b < 16; b++)
    next[b] = c = (c + count[b - 1]) << 1;
  for (int i = 0; i < n; i++)
    if (len[i]) {
      int c = next[len[i]]++, r = 0;
      for (int k = 0; k < len[i]; k++)
        r |= ((c >> k) & 1) << (len[i] - 1 - k);
      code[i] = (uint16_t)r;
    }
}
static int lcode(int l) {
  int i = 28;
  while (lbase[i] > l)
    i--;
  return i;
}
static int dcode(int d) {
  int i = 29;
  while (dbase[i] > d)
    i--;
  return i;
}
static void block(bitout *w, const uint32_t *sym, int ns, int last) {
  uint32_t lf[286] = {0}, df[30] = {0}, cf[19] = {0};
  for (int i = 0; i < ns; i++)
    if (sym[i] < 256)
      lf[sym[i]]++;
    else
      lf[257 + lcode((int)(sym[i] >> 16))]++, df[dcode((int)(sym[i] & 0xffff))]++;
  lf[256] = 1;
  uint8_t len[316], cl[19], rle[316], extra[316];
  uint16_t lc[286] = {0}, dc[30] = {0}, cc[19] = {0};
  lengths(lf, 286, 15, len), lengths(df, 30, 15, len + 286);
  int nl = 286, nd = 30, nr = 0, nc = 19;
  while (nl > 257 && !len[nl - 1])
    nl--;
  while (nd > 1 && !len[286 + nd - 1])
    nd--;
  uint8_t all[316];
  memcpy(all, len, (size_t)nl), memcpy(all + nl, len + 286, (size_t)nd);
  // Run-length encode the Huffman code lengths.
  for (int i = 0, n = nl + nd; i < n;) {
    int v = all[i], run = 1;
    while (i + run < n && all[i + run] == v)
      run++;
    if (v == 0 && run >= 3) {
      int r = run > 138 ? 138 : run;
      rle[nr] = r >= 11 ? 18 : 17, extra[nr++] = (uint8_t)(r >= 11 ? r - 11 : r - 3);
      i += r;
    } else if (v && run >= 4) {
      int r = run - 1 > 6 ? 6 : run - 1;
      rle[nr] = (uint8_t)v, extra[nr++] = 0, rle[nr] = 16, extra[nr++] = (uint8_t)(r - 3);
      i += r + 1;
    } else
      rle[nr] = (uint8_t)v, extra[nr++] = 0, i++;
  }
  for (int i = 0; i < nr; i++)
    cf[rle[i]]++;
  lengths(cf, 19, 7, cl);
  codes(len, 286, lc), codes(len + 286, 30, dc), codes(cl, 19, cc);
  while (nc > 4 && !cl[clorder[nc - 1]])
    nc--;
  put(w, (unsigned)last, 1), put(w, 2, 2), put(w, (unsigned)nl - 257, 5), put(w, (unsigned)nd - 1, 5),
      put(w, (unsigned)nc - 4, 4);
  for (int i = 0; i < nc; i++)
    put(w, cl[clorder[i]], 3);
  for (int i = 0; i < nr; i++) {
    put(w, cc[rle[i]], cl[rle[i]]);
    if (rle[i] >= 16)
      put(w, extra[i], rle[i] == 16 ? 2 : rle[i] == 17 ? 3 : 7);
  }
  for (int i = 0; i < ns; i++) {
    if (sym[i] < 256) {
      put(w, lc[sym[i]], len[sym[i]]);
      continue;
    }
    int l = (int)(sym[i] >> 16), d = (int)(sym[i] & 0xffff), a = lcode(l), b = dcode(d);
    put(w, lc[257 + a], len[257 + a]), put(w, (unsigned)(l - lbase[a]), lext[a]);
    put(w, dc[b], len[286 + b]), put(w, (unsigned)(d - dbase[b]), dext[b]);
  }
  put(w, lc[256], len[256]);
}
static int zdeflate(const uint8_t *s, size_t n, int effort, buf *o) {
  if (n > INT32_MAX)
    return -1;
  enum { HB = 15, WIN = 32768, BLK = 65536 };
  static const int chains[10] = {2, 4, 8, 16, 32, 64, 128, 256, 1024, 4096};
  int chain = chains[effort < 0 ? 5 : effort > 9 ? 9 : effort];
  int32_t *head = malloc(sizeof(int32_t) << HB), *prev = malloc(sizeof(int32_t) * WIN);
  uint32_t *sym = malloc(sizeof(uint32_t) * BLK);
  if (!head || !prev || !sym) {
    free(head), free(prev), free(sym);
    return -1;
  }
  memset(head, 0xff, sizeof(int32_t) << HB);
  bitout w = {.o = o};
  put(&w, 0x78, 8), put(&w, 0x9c, 8);
  int ns = 0;
#define HASH(p) (((uint32_t)(p)[0] << 16 | (p)[1] << 8 | (p)[2]) * 2654435761u >> (32 - HB))
  for (size_t i = 0; i < n;) {
    int best = 0, bd = 0;
    if (i + 3 <= n) {
      uint32_t h = HASH(s + i);
      int32_t cur = head[h];
      size_t max = n - i < 258 ? n - i : 258;
      for (int t = chain; cur >= 0 && i - (size_t)cur <= WIN && t--;) {
        const uint8_t *a = s + cur, *b = s + i;
        if (a[best] == b[best]) {
          int l = 0;
          while ((size_t)l < max && a[l] == b[l])
            l++;
          if (l > best) {
            best = l, bd = (int)(i - (size_t)cur);
            if ((size_t)l == max)
              break;
          }
        }
        int32_t nx = prev[cur & (WIN - 1)];
        if (nx >= cur)
          break;
        cur = nx;
      }
      prev[i & (WIN - 1)] = head[h], head[h] = (int32_t)i;
    }
    if (best >= 3) {
      sym[ns++] = (uint32_t)best << 16 | (uint32_t)bd;
      for (size_t k = i + 1; k < i + (size_t)best && k + 3 <= n; k++) {
        uint32_t h = HASH(s + k);
        prev[k & (WIN - 1)] = head[h], head[h] = (int32_t)k;
      }
      i += (size_t)best;
    } else
      sym[ns++] = s[i++];
    if (ns == BLK) {
      block(&w, sym, ns, 0);
      if (w.failed)
        break;
      ns = 0;
    }
  }
  if (!w.failed)
    block(&w, sym, ns, 1);
  if (w.nb && !w.failed)
    put(&w, 0, 8 - w.nb);
  uint8_t *tail = w.failed ? NULL : buf_try_room(o, 4);
  if (tail) {
    put32(tail, adler(s, n));
    o->n += 4;
  }
  free(head), free(prev), free(sym);
  return tail ? 0 : -1;
}
#endif

static uint32_t crc(const uint8_t *p, size_t n) {
#ifdef HAVE_LIBDEFLATE
  return libdeflate_crc32(0, p, n);
#elif defined(HAVE_ZLIB)
  // The PNG chunk limits keep the checksum input length within uInt.
  return (uint32_t)crc32(0, p, (uInt)n);
#else
  static const uint32_t t[256] = {
      0x00000000u, 0x77073096u, 0xee0e612cu, 0x990951bau, 0x076dc419u, 0x706af48fu, 0xe963a535u, 0x9e6495a3u,
      0x0edb8832u, 0x79dcb8a4u, 0xe0d5e91eu, 0x97d2d988u, 0x09b64c2bu, 0x7eb17cbdu, 0xe7b82d07u, 0x90bf1d91u,
      0x1db71064u, 0x6ab020f2u, 0xf3b97148u, 0x84be41deu, 0x1adad47du, 0x6ddde4ebu, 0xf4d4b551u, 0x83d385c7u,
      0x136c9856u, 0x646ba8c0u, 0xfd62f97au, 0x8a65c9ecu, 0x14015c4fu, 0x63066cd9u, 0xfa0f3d63u, 0x8d080df5u,
      0x3b6e20c8u, 0x4c69105eu, 0xd56041e4u, 0xa2677172u, 0x3c03e4d1u, 0x4b04d447u, 0xd20d85fdu, 0xa50ab56bu,
      0x35b5a8fau, 0x42b2986cu, 0xdbbbc9d6u, 0xacbcf940u, 0x32d86ce3u, 0x45df5c75u, 0xdcd60dcfu, 0xabd13d59u,
      0x26d930acu, 0x51de003au, 0xc8d75180u, 0xbfd06116u, 0x21b4f4b5u, 0x56b3c423u, 0xcfba9599u, 0xb8bda50fu,
      0x2802b89eu, 0x5f058808u, 0xc60cd9b2u, 0xb10be924u, 0x2f6f7c87u, 0x58684c11u, 0xc1611dabu, 0xb6662d3du,
      0x76dc4190u, 0x01db7106u, 0x98d220bcu, 0xefd5102au, 0x71b18589u, 0x06b6b51fu, 0x9fbfe4a5u, 0xe8b8d433u,
      0x7807c9a2u, 0x0f00f934u, 0x9609a88eu, 0xe10e9818u, 0x7f6a0dbbu, 0x086d3d2du, 0x91646c97u, 0xe6635c01u,
      0x6b6b51f4u, 0x1c6c6162u, 0x856530d8u, 0xf262004eu, 0x6c0695edu, 0x1b01a57bu, 0x8208f4c1u, 0xf50fc457u,
      0x65b0d9c6u, 0x12b7e950u, 0x8bbeb8eau, 0xfcb9887cu, 0x62dd1ddfu, 0x15da2d49u, 0x8cd37cf3u, 0xfbd44c65u,
      0x4db26158u, 0x3ab551ceu, 0xa3bc0074u, 0xd4bb30e2u, 0x4adfa541u, 0x3dd895d7u, 0xa4d1c46du, 0xd3d6f4fbu,
      0x4369e96au, 0x346ed9fcu, 0xad678846u, 0xda60b8d0u, 0x44042d73u, 0x33031de5u, 0xaa0a4c5fu, 0xdd0d7cc9u,
      0x5005713cu, 0x270241aau, 0xbe0b1010u, 0xc90c2086u, 0x5768b525u, 0x206f85b3u, 0xb966d409u, 0xce61e49fu,
      0x5edef90eu, 0x29d9c998u, 0xb0d09822u, 0xc7d7a8b4u, 0x59b33d17u, 0x2eb40d81u, 0xb7bd5c3bu, 0xc0ba6cadu,
      0xedb88320u, 0x9abfb3b6u, 0x03b6e20cu, 0x74b1d29au, 0xead54739u, 0x9dd277afu, 0x04db2615u, 0x73dc1683u,
      0xe3630b12u, 0x94643b84u, 0x0d6d6a3eu, 0x7a6a5aa8u, 0xe40ecf0bu, 0x9309ff9du, 0x0a00ae27u, 0x7d079eb1u,
      0xf00f9344u, 0x8708a3d2u, 0x1e01f268u, 0x6906c2feu, 0xf762575du, 0x806567cbu, 0x196c3671u, 0x6e6b06e7u,
      0xfed41b76u, 0x89d32be0u, 0x10da7a5au, 0x67dd4accu, 0xf9b9df6fu, 0x8ebeeff9u, 0x17b7be43u, 0x60b08ed5u,
      0xd6d6a3e8u, 0xa1d1937eu, 0x38d8c2c4u, 0x4fdff252u, 0xd1bb67f1u, 0xa6bc5767u, 0x3fb506ddu, 0x48b2364bu,
      0xd80d2bdau, 0xaf0a1b4cu, 0x36034af6u, 0x41047a60u, 0xdf60efc3u, 0xa867df55u, 0x316e8eefu, 0x4669be79u,
      0xcb61b38cu, 0xbc66831au, 0x256fd2a0u, 0x5268e236u, 0xcc0c7795u, 0xbb0b4703u, 0x220216b9u, 0x5505262fu,
      0xc5ba3bbeu, 0xb2bd0b28u, 0x2bb45a92u, 0x5cb36a04u, 0xc2d7ffa7u, 0xb5d0cf31u, 0x2cd99e8bu, 0x5bdeae1du,
      0x9b64c2b0u, 0xec63f226u, 0x756aa39cu, 0x026d930au, 0x9c0906a9u, 0xeb0e363fu, 0x72076785u, 0x05005713u,
      0x95bf4a82u, 0xe2b87a14u, 0x7bb12baeu, 0x0cb61b38u, 0x92d28e9bu, 0xe5d5be0du, 0x7cdcefb7u, 0x0bdbdf21u,
      0x86d3d2d4u, 0xf1d4e242u, 0x68ddb3f8u, 0x1fda836eu, 0x81be16cdu, 0xf6b9265bu, 0x6fb077e1u, 0x18b74777u,
      0x88085ae6u, 0xff0f6a70u, 0x66063bcau, 0x11010b5cu, 0x8f659effu, 0xf862ae69u, 0x616bffd3u, 0x166ccf45u,
      0xa00ae278u, 0xd70dd2eeu, 0x4e048354u, 0x3903b3c2u, 0xa7672661u, 0xd06016f7u, 0x4969474du, 0x3e6e77dbu,
      0xaed16a4au, 0xd9d65adcu, 0x40df0b66u, 0x37d83bf0u, 0xa9bcae53u, 0xdebb9ec5u, 0x47b2cf7fu, 0x30b5ffe9u,
      0xbdbdf21cu, 0xcabac28au, 0x53b39330u, 0x24b4a3a6u, 0xbad03605u, 0xcdd70693u, 0x54de5729u, 0x23d967bfu,
      0xb3667a2eu, 0xc4614ab8u, 0x5d681b02u, 0x2a6f2b94u, 0xb40bbe37u, 0xc30c8ea1u, 0x5a05df1bu, 0x2d02ef8du,
  };
  uint32_t c = ~0u;
  while (n--)
    c = t[(c ^ *p++) & 255] ^ (c >> 8);
  return ~c;
#endif
}

static int paeth(int a, int b, int c) {
  int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
  return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}
static void unfilter(uint8_t *r, const uint8_t *p, size_t n, size_t bpp, int type) {
  size_t i = 0;
  switch (type) {
  case 1:
    for (i = bpp; i < n; i++)
      r[i] += r[i - bpp];
    break;
  case 2:
    for (; i < n; i++)
      r[i] += p[i];
    break;
  case 3:
    for (; i < n; i++)
      r[i] += (uint8_t)(((i >= bpp ? r[i - bpp] : 0) + p[i]) / 2);
    break;
  case 4:
    for (; i < bpp && i < n; i++)
      r[i] += p[i];
    for (; i < n; i++)
      r[i] += (uint8_t)paeth(r[i - bpp], p[i], p[i - bpp]);
  }
}
static unsigned sample(const uint8_t *row, size_t i, int depth) {
  if (depth == 8)
    return row[i];
  if (depth == 16)
    return (unsigned)row[2 * i] << 8 | row[2 * i + 1];
  return (row[i * depth / 8] >> (8 - depth - i * depth % 8)) & ((1u << depth) - 1);
}

int png_dec(const uint8_t *d, size_t n, img *o) {
  if (n < 33 || memcmp(d, "\x89PNG\r\n\x1a\n", 8))
    return -1;
  int w = 0, h = 0, depth = 0, ct = 0, il = 0, ntrns = 0, npal = 0, idat = 0, end = 0;
  uint8_t pal[256][4], *r = NULL, *zero = NULL;
  unsigned key[3] = {~0u, ~0u, ~0u};
  const uint8_t *compressed = NULL;
  buf z = {0};
  img out = {0};
  memset(pal, 255, sizeof pal);
  for (size_t p = 8; n - p >= 12;) {
    size_t len = be32(d + p);
    const uint8_t *type = d + p + 4, *c = d + p + 8;
    if (len > INT32_MAX || len > n - p - 12 || crc(type, len + 4) != be32(c + len))
      goto fail;
    for (int i = 0; i < 4; i++)
      if (!((type[i] >= 'A' && type[i] <= 'Z') || (type[i] >= 'a' && type[i] <= 'z')))
        goto fail;
    if (type[2] & 32)
      goto fail;
    if (!memcmp(type, "IHDR", 4)) {
      if (p != 8 || len != 13 || !be32(c) || !be32(c + 4) || be32(c) > INT_MAX || be32(c + 4) > INT_MAX)
        goto fail;
      w = (int)be32(c), h = (int)be32(c + 4), depth = c[8], ct = c[9], il = c[12];
      if (!img_size_ok(w, h) || c[10] || c[11] || il > 1 ||
          !((ct == 0 && (depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16)) ||
            (ct == 3 && (depth == 1 || depth == 2 || depth == 4 || depth == 8)) ||
            ((ct == 2 || ct == 4 || ct == 6) && (depth == 8 || depth == 16))))
        goto fail;
    } else {
      if (!w)
        goto fail;
      if (idat == 1 && memcmp(type, "IDAT", 4))
        idat = 2;
      if (!memcmp(type, "PLTE", 4)) {
        if (npal || ntrns || idat || ct == 0 || ct == 4 || !len || len % 3 || len > 768 ||
            (ct == 3 && len / 3 > (1u << depth)))
          goto fail;
        npal = (int)(len / 3);
        for (int i = 0; i < npal; i++)
          memcpy(pal[i], c + 3 * i, 3);
      } else if (!memcmp(type, "tRNS", 4)) {
        if (ntrns || idat)
          goto fail;
        if (ct == 3) {
          if (!npal || !len || len > (size_t)npal)
            goto fail;
          for (size_t i = 0; i < len; i++)
            pal[i][3] = c[i];
        } else {
          if (!((ct == 0 && len == 2) || (ct == 2 && len == 6)))
            goto fail;
          unsigned mask = (1u << depth) - 1;
          for (size_t i = 0; i < len / 2; i++)
            key[i] = ((unsigned)c[2 * i] << 8 | c[2 * i + 1]) & mask;
        }
        ntrns = 1;
      } else if (!memcmp(type, "IDAT", 4)) {
        if (idat == 2 || (ct == 3 && !npal) || len > n - z.n)
          goto fail;
        idat = 1;
        // Borrow the first payload and allocate only when another chunk adds data.
        if (len && !z.n) {
          compressed = c;
          z.n = len;
        } else if (len) {
          size_t total = z.n + len;
          if (total > z.cap) {
            size_t cap = z.cap < n / 2 ? z.cap * 2 : n;
            if (cap < total)
              cap = total;
            uint8_t *p = realloc(z.p, cap);
            if (!p)
              goto fail;
            if (!z.cap)
              memcpy(p, compressed, z.n);
            compressed = p;
            z.p = p, z.cap = cap;
          }
          memcpy(z.p + z.n, c, len), z.n = total;
        }
      } else if (!memcmp(type, "IEND", 4)) {
        if (len || !idat || p + 12 != n)
          goto fail;
        end = 1;
        break;
      } else if (!(type[0] & 32))
        goto fail; // PNG requires decoders to reject unknown critical chunks.
    }
    p += len + 12;
  }
  if (!end || !z.n)
    goto fail;
  static const int chans[7] = {1, 0, 3, 1, 2, 0, 4};
  int ch = chans[ct], bits = ch * depth, bpp = (bits + 7) / 8;
  static const int x0[7] = {0, 4, 0, 2, 0, 1, 0}, y0[7] = {0, 0, 4, 0, 2, 0, 1}, dx[7] = {8, 8, 4, 4, 2, 2, 1},
                   dy[7] = {8, 8, 8, 4, 4, 2, 2};
  size_t raw = 0, maxrb = 0, widths[7] = {0}, heights[7] = {0}, rows[7] = {0};
  for (int pass = il ? 0 : 6; pass < 7; pass++) {
    size_t pw = il ? (size_t)(w - x0[pass] + dx[pass] - 1) / dx[pass] : (size_t)w,
           ph = il ? (size_t)(h - y0[pass] + dy[pass] - 1) / dy[pass] : (size_t)h;
    if (!pw || !ph)
      continue;
    if (pw > (SIZE_MAX - 7) / bits)
      goto fail;
    size_t rb = (pw * bits + 7) / 8;
    if (ph > (SIZE_MAX - raw) / (rb + 1))
      goto fail;
    raw += ph * (rb + 1);
    widths[pass] = pw, heights[pass] = ph, rows[pass] = rb;
    if (rb > maxrb)
      maxrb = rb;
  }
  r = malloc(raw);
  if (!r || im_zinflate(compressed, z.n, r, raw))
    goto fail;
  free(z.p);
  z.p = NULL;
  zero = calloc(maxrb, 1);
  if (!zero || img_alloc(&out, w, h))
    goto fail;
#define TO8(v) (uint8_t)(depth == 16 ? (v) >> 8 : depth == 8 ? (v) : (v) * 255 / ((1u << depth) - 1))
  uint8_t *q = r;
  for (int pass = il ? 0 : 6; pass < 7; pass++) {
    int X0 = il ? x0[pass] : 0, Y0 = il ? y0[pass] : 0, DX = il ? dx[pass] : 1, DY = il ? dy[pass] : 1;
    size_t pw = widths[pass], ph = heights[pass], rb = rows[pass];
    for (size_t y = 0; y < ph; y++, q += rb + 1) {
      if (q[0] > 4)
        goto fail;
      unfilter(q + 1, y ? q - rb : zero, rb, (size_t)bpp, q[0]);
      uint8_t *outrow = out.p + ((Y0 + y * DY) * (size_t)w + X0) * 4;
      if (depth == 8 && ct != 3 && !ntrns && DX == 1) {
        unpack_pixels(outrow, q + 1, pw, ch);
        continue;
      }
      for (size_t x = 0; x < pw; x++) {
        uint8_t *pixel = outrow + x * 4 * DX;
        unsigned v[4] = {0};
        for (int c = 0; c < ch; c++)
          v[c] = sample(q + 1, x * ch + c, depth);
        if (ct == 3) {
          if (v[0] >= (unsigned)npal)
            goto fail;
          memcpy(pixel, pal[v[0]], 4);
        } else if (ch <= 2)
          pixel[0] = pixel[1] = pixel[2] = TO8(v[0]), pixel[3] = ch == 2 ? TO8(v[1]) : 255;
        else
          for (int c = 0; c < 4; c++)
            pixel[c] = c < ch ? TO8(v[c]) : 255;
        if (ntrns && ct != 3 && ch != 2 && ch != 4 && v[0] == key[0] && (ch < 3 || (v[1] == key[1] && v[2] == key[2])))
          pixel[3] = 0;
      }
    }
  }
#undef TO8
  free(z.p), free(r), free(zero);
  *o = out;
  return 0;
fail:
  free(z.p), free(r), free(zero), free(out.p);
  return -1;
}

static int chunk(buf *o, const char *type, const uint8_t *d, size_t n) {
  uint8_t *p = buf_try_room(o, n + 12);
  if (!p)
    return -1;
  put32(p, (uint32_t)n), memcpy(p + 4, type, 4);
  if (n)
    memcpy(p + 8, d, n);
  put32(p + 8 + n, crc(p + 4, n + 4));
  o->n += n + 12;
  return 0;
}
typedef struct {
  const img *im;
  uint8_t *f;
  int nc;
  atomic_int failed;
} pngf;
#if defined(__GNUC__) && !defined(__clang__)
// GCC's default -O2 cost model skips vectorizing variable-length row loops.
#pragma GCC push_options
#pragma GCC optimize("tree-vectorize", "vect-cost-model=dynamic")
#endif
static unsigned residual_cost(uint8_t v) { return v < 128 ? v : 256 - v; }

// Separate the filter loops and their leading pixels so the byte reductions can vectorize.
static uint64_t filter_cost(const uint8_t *cur, const uint8_t *prev, size_t rb, size_t bpp, int type) {
  uint64_t sum = 0;
  switch (type) {
  case 0:
    for (size_t i = 0; i < rb; i++)
      sum += residual_cost(cur[i]);
    break;
  case 1:
    for (size_t i = 0; i < bpp; i++)
      sum += residual_cost(cur[i]);
    for (size_t i = bpp; i < rb; i++)
      sum += residual_cost((uint8_t)(cur[i] - cur[i - bpp]));
    break;
  case 2:
    for (size_t i = 0; i < rb; i++)
      sum += residual_cost((uint8_t)(cur[i] - prev[i]));
    break;
  case 3:
    if (prev) {
      for (size_t i = 0; i < bpp; i++)
        sum += residual_cost((uint8_t)(cur[i] - prev[i] / 2));
      for (size_t i = bpp; i < rb; i++)
        sum += residual_cost((uint8_t)(cur[i] - (cur[i - bpp] + prev[i]) / 2));
    } else {
      for (size_t i = 0; i < bpp; i++)
        sum += residual_cost(cur[i]);
      for (size_t i = bpp; i < rb; i++)
        sum += residual_cost((uint8_t)(cur[i] - cur[i - bpp] / 2));
    }
    break;
  case 4:
    for (size_t i = 0; i < bpp; i++)
      sum += residual_cost((uint8_t)(cur[i] - prev[i]));
    for (size_t i = bpp; i < rb; i++)
      sum += residual_cost((uint8_t)(cur[i] - paeth(cur[i - bpp], prev[i], prev[i - bpp])));
    break;
  }
  return sum;
}

static void filter_row(uint8_t *restrict out, const uint8_t *cur, const uint8_t *prev, size_t rb, size_t bpp) {
  if (prev && !memcmp(cur, prev, rb)) {
    // Up scores zero for repeated rows, with None winning the tie for an all-zero row.
    out[0] = cur[0] || filter_cost(cur, NULL, rb, bpp, 0) ? 2 : 0;
    memset(out + 1, 0, rb);
    return;
  }
  int best = 0;
  uint64_t cost = filter_cost(cur, NULL, rb, bpp, 0);
  for (int type = 1; cost && type <= (prev ? 4 : 3); type++) {
    if (!prev && type == 2)
      continue; // On the first row, Up is None and Paeth is Sub.
    uint64_t score = filter_cost(cur, prev, rb, bpp, type);
    if (score < cost)
      best = type, cost = score;
  }
  out[0] = (uint8_t)best;
  out++;
  switch (best) {
  case 0:
    memcpy(out, cur, rb);
    break;
  case 1:
    memcpy(out, cur, bpp);
    for (size_t i = bpp; i < rb; i++)
      out[i] = (uint8_t)(cur[i] - cur[i - bpp]);
    break;
  case 2:
    for (size_t i = 0; i < rb; i++)
      out[i] = (uint8_t)(cur[i] - prev[i]);
    break;
  case 3:
    if (prev) {
      for (size_t i = 0; i < bpp; i++)
        out[i] = (uint8_t)(cur[i] - prev[i] / 2);
      for (size_t i = bpp; i < rb; i++)
        out[i] = (uint8_t)(cur[i] - (cur[i - bpp] + prev[i]) / 2);
    } else {
      memcpy(out, cur, bpp);
      for (size_t i = bpp; i < rb; i++)
        out[i] = (uint8_t)(cur[i] - cur[i - bpp] / 2);
    }
    break;
  case 4:
    for (size_t i = 0; i < bpp; i++)
      out[i] = (uint8_t)(cur[i] - prev[i]);
    for (size_t i = bpp; i < rb; i++)
      out[i] = (uint8_t)(cur[i] - paeth(cur[i - bpp], prev[i], prev[i - bpp]));
    break;
  }
}

static void filter_rows(void *c, int y0, int y1) {
  pngf *t = c;
  size_t stride = (size_t)t->im->w * 4, rb = (size_t)t->im->w * t->nc;
  const uint8_t *row = t->im->p + (size_t)y0 * stride;
  const uint8_t *prev = y0 ? row - stride : NULL;
  if (t->nc == 4) {
    for (int y = y0; y < y1; y++, row += stride) {
      filter_row(t->f + (size_t)y * (rb + 1), row, prev, rb, 4);
      prev = row;
    }
    return;
  }

  uint8_t *packed = malloc(rb * 2);
  if (!packed) {
    atomic_store(&t->failed, 1);
    return;
  }
  uint8_t *cur = packed, *back = packed + rb;
  if (prev)
    pack_row(back, prev, t->im->w, t->nc);
  for (int y = y0; y < y1; y++, row += stride) {
    pack_row(cur, row, t->im->w, t->nc);
    filter_row(t->f + (size_t)y * (rb + 1), cur, y ? back : NULL, rb, (size_t)t->nc);
    uint8_t *next = back;
    back = cur, cur = next;
  }
  free(packed);
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif

int png_enc(const img *im, int effort, buf *o) {
  int nc = img_channels(im);
  static const uint8_t ctype[5] = {0, 0, 4, 2, 6};
  size_t rb = (size_t)im->w * nc;
  if ((size_t)im->h > SIZE_MAX / (rb + 1))
    return -1;
  size_t n = (rb + 1) * im->h;
  pngf t = {im, malloc(n), nc, 0};
  if (!t.f)
    return -1;
  if ((uint64_t)im->h * rb * 5 < (1u << 17))
    filter_rows(&t, 0, im->h);
  else
    par(im->h, filter_rows, &t);
  if (atomic_load(&t.failed)) {
    free(t.f);
    return -1;
  }
  uint8_t hdr[13];
  put32(hdr, (uint32_t)im->w), put32(hdr + 4, (uint32_t)im->h);
  hdr[8] = 8, hdr[9] = ctype[nc], hdr[10] = hdr[11] = hdr[12] = 0;
  size_t original_len = o->n;
  buf z = {0};
  int r = zdeflate(t.f, n, effort, &z);
  free(t.f);
  if (!r) {
    uint8_t *signature = buf_try_room(o, 8);
    if (!signature)
      r = -1;
    else {
      memcpy(signature, "\x89PNG\r\n\x1a\n", 8);
      o->n += 8;
      r = chunk(o, "IHDR", hdr, sizeof hdr);
    }
  }
  for (size_t p = 0; !r && p < z.n;) {
    size_t len = z.n - p < 1u << 30 ? z.n - p : 1u << 30;
    r = chunk(o, "IDAT", z.p + p, len);
    p += len;
  }
  if (!r)
    r = chunk(o, "IEND", NULL, 0);
  if (r)
    o->n = original_len;
  free(z.p);
  return r;
}
