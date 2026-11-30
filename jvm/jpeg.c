/* JPEG decoder for Image.createImage: baseline and progressive Huffman JPEG,
   grayscale or YCbCr, any sampling factors 1..2 (nearest upsampling),
   restart intervals. Output is RGB565.

   Phones decode JPEG in createImage, and games and Opera Mini rely on it
   (PES 2012: baseline 4:2:0 240x320 and a progressive image). A baseline image
   whose components are all in one scan is decoded MCU by MCU without
   storing coefficients; other images (progressive, or a component per scan)
   keep every coefficient in the work buffer until the last scan.

   jpeg_info parses the markers (in a state buffer of jpeg_state_size bytes)
   and says how many bytes of coefficients the image needs (0 for a
   single-scan baseline image); jpeg_decode then needs no other memory. */
#include "jpeg.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef int16_t i16;
typedef uint32_t u32;
typedef int32_t i32;

#define MAX_COMPONENTS 3
#define FAST_BITS 9

typedef struct Huffman {
    u8 fast_length[1 << FAST_BITS], fast_symbol[1 << FAST_BITS];
    u32 limit[18];   /* per length: one past the last code (left-aligned to 16 bits) */
    i32 delta[17];   /* per length: symbol index = code + delta */
    u8 values[256];
    u8 present;
} Huffman;

typedef struct Component {
    u8 id, h, v, quant, dc_table, ac_table;
    u32 blocks_w, blocks_h;   /* blocks of the padded MCU grid */
    i16 *coefficients;        /* progressive or multi-scan: blocks_w*blocks_h*64 */
    i32 dc;
} Component;

typedef struct Jpeg {
    const u8 *data;
    u32 size, at;
    u32 bits, bit_count;
    int marker_hit;
    u32 width, height, component_count, progressive, h_max, v_max, mcus_x, mcus_y, restart_interval;
    Component components[MAX_COMPONENTS];
    u16 quant[4][64];
    Huffman dc[4], ac[4];
    u32 eob_run;
    int stored;  /* coefficients kept for the end */
    u8 pixels[10][64];
    i16 block[64];
} Jpeg;

static const u8 natural[64+16] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
    63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63  /* run past 63 on corrupt data */
};

static u32 rd16(const u8 *p) { return (u32)p[0] << 8 | p[1]; }

/* ---------- bits ---------- */

static void fill(Jpeg *j) {
    while (j->bit_count <= 24) {
        u32 byte = 0;
        if (!j->marker_hit && j->at < j->size) {
            byte = j->data[j->at];
            if (byte == 0xff) {
                u32 next = j->at+1 < j->size ? j->data[j->at+1] : 0xd9;
                if (next == 0) j->at += 2;          /* stuffed 0xff */
                else { j->marker_hit = 1; byte = 0; }  /* a marker: feed zeros */
            } else j->at++;
        }
        j->bits |= byte << (24-j->bit_count);
        j->bit_count += 8;
    }
}

static u32 get_bits(Jpeg *j, u32 n) {
    if (!n) return 0;
    fill(j);
    u32 v = j->bits >> (32-n);
    j->bits <<= n;
    j->bit_count -= n;
    return v;
}

static i32 extend(u32 v, u32 n) { return n && v < (1u << (n-1)) ? (i32)v-(i32)(1u << n)+1 : (i32)v; }

static int decode(Jpeg *j, const Huffman *h) {
    fill(j);
    u32 peek = j->bits >> (32-FAST_BITS);
    u32 length = h->fast_length[peek];
    if (length) {
        j->bits <<= length;
        j->bit_count -= length;
        return h->fast_symbol[peek];
    }
    u32 code = j->bits >> 16;
    for (length = FAST_BITS+1; length <= 16; length++)
        if (code < h->limit[length]) {
            i32 index = (i32)(code >> (16-length))+h->delta[length];
            j->bits <<= length;
            j->bit_count -= length;
            return index >= 0 && index < 256 ? h->values[index] : 0;
        }
    j->bit_count = 0; j->bits = 0;  /* corrupt: no code matches */
    return 0;
}

static int build_huffman(Huffman *h, const u8 *counts, const u8 *symbols, u32 total) {
    for (u32 i = 0; i < (1u << FAST_BITS); i++) h->fast_length[i] = 0;
    u32 code = 0, k = 0;
    for (u32 length = 1; length <= 16; length++) {
        h->delta[length] = (i32)k-(i32)code;
        for (u32 i = 0; i < counts[length-1]; i++, k++, code++) {
            if (length <= FAST_BITS) {
                u32 first = code << (FAST_BITS-length), count = 1u << (FAST_BITS-length);
                for (u32 m = 0; m < count; m++) { h->fast_length[first+m] = (u8)length; h->fast_symbol[first+m] = symbols[k]; }
            }
        }
        if (code > (1u << length)) return 0;
        h->limit[length] = code << (16-length);
        code <<= 1;
    }
    h->limit[17] = 0xffffffffu;
    for (u32 i = 0; i < total && i < 256; i++) h->values[i] = symbols[i];
    h->present = 1;
    return 1;
}

/* ---------- IDCT (integer, the LLM algorithm as in libjpeg's islow) ---------- */

#define F(x) ((i32)((x)*4096+0.5))
#define IDCT_1D(s0, s1, s2, s3, s4, s5, s6, s7) \
    i32 t0, t1, t2, t3, p1, p2, p3, p4, p5, x0, x1, x2, x3; \
    p2 = s2; p3 = s6; \
    p1 = (p2+p3)*F(0.5411961); \
    t2 = p1+p3*F(-1.847759065); \
    t3 = p1+p2*F(0.765366865); \
    p2 = s0; p3 = s4; \
    t0 = (p2+p3)*4096; t1 = (p2-p3)*4096; \
    x0 = t0+t3; x3 = t0-t3; x1 = t1+t2; x2 = t1-t2; \
    t0 = s7; t1 = s5; t2 = s3; t3 = s1; \
    p3 = t0+t2; p4 = t1+t3; p1 = t0+t3; p2 = t1+t2; \
    p5 = (p3+p4)*F(1.175875602); \
    t0 = t0*F(0.298631336); t1 = t1*F(2.053119869); \
    t2 = t2*F(3.072711026); t3 = t3*F(1.501321110); \
    p1 = p5+p1*F(-0.899976223); p2 = p5+p2*F(-2.562915447); \
    p3 = p3*F(-1.961570560); p4 = p4*F(-0.390180644); \
    t3 += p1+p4; t2 += p2+p3; t1 += p2+p4; t0 += p1+p3;

static u8 clamp(i32 v) { return v < 0 ? 0 : v > 255 ? 255 : (u8)v; }

/* in: dequantized coefficients in natural order; out: 8x8 samples */
static void idct(const i16 *in, u8 *out) {
    i32 v[64];
    for (u32 i = 0; i < 8; i++) {
        const i16 *d = in+i;
        if (!d[8] && !d[16] && !d[24] && !d[32] && !d[40] && !d[48] && !d[56]) {
            i32 dc = d[0]*4;
            for (u32 r = 0; r < 8; r++) v[i+r*8] = dc;
            continue;
        }
        IDCT_1D(d[0], d[8], d[16], d[24], d[32], d[40], d[48], d[56])
        x0 += 512; x1 += 512; x2 += 512; x3 += 512;
        v[i] = (x0+t3) >> 10; v[i+56] = (x0-t3) >> 10;
        v[i+8] = (x1+t2) >> 10; v[i+48] = (x1-t2) >> 10;
        v[i+16] = (x2+t1) >> 10; v[i+40] = (x2-t1) >> 10;
        v[i+24] = (x3+t0) >> 10; v[i+32] = (x3-t0) >> 10;
    }
    for (u32 r = 0; r < 8; r++) {
        const i32 *s = v+r*8;
        u8 *o = out+r*8;
        IDCT_1D(s[0], s[1], s[2], s[3], s[4], s[5], s[6], s[7])
        /* +128 level shift and rounding, scaled by 2^17 */
        x0 += 65536+(128 << 17); x1 += 65536+(128 << 17); x2 += 65536+(128 << 17); x3 += 65536+(128 << 17);
        o[0] = clamp((x0+t3) >> 17); o[7] = clamp((x0-t3) >> 17);
        o[1] = clamp((x1+t2) >> 17); o[6] = clamp((x1-t2) >> 17);
        o[2] = clamp((x2+t1) >> 17); o[5] = clamp((x2-t1) >> 17);
        o[3] = clamp((x3+t0) >> 17); o[4] = clamp((x3-t0) >> 17);
    }
}

/* ---------- markers ---------- */

static u32 align8(u32 n) { return (n+7) & ~7u; }

/* Headers up to and including the next SOS (or EOI). Returns the marker
   that stopped it (0xda, 0xd9) or 0 on error. */
static int read_headers(Jpeg *j) {
    while (j->at+4 <= j->size) {
        if (j->data[j->at] != 0xff) { j->at++; continue; }  /* tolerate fill/garbage between segments */
        u32 marker = j->data[j->at+1];
        if (marker == 0xff) { j->at++; continue; }
        if (marker == 0xd8 || (marker >= 0xd0 && marker <= 0xd7) || marker == 0x01) { j->at += 2; continue; }
        if (marker == 0xd9) return 0xd9;
        u32 length = rd16(j->data+j->at+2);
        if (length < 2 || j->at+2+length > j->size) return 0;
        const u8 *p = j->data+j->at+4;
        u32 n = length-2;
        if (marker == 0xdb) {          /* DQT */
            while (n >= 65) {
                u32 precision = p[0] >> 4, id = p[0] & 3, bytes = precision ? 129 : 65;
                if (n < bytes) return 0;
                for (u32 k = 0; k < 64; k++) j->quant[id][k] = (u16)(precision ? rd16(p+1+2*k) : p[1+k]);
                p += bytes; n -= bytes;
            }
        } else if (marker == 0xc4) {   /* DHT */
            while (n >= 17) {
                u32 type = p[0] >> 4, id = p[0] & 3, total = 0;
                for (u32 k = 0; k < 16; k++) total += p[1+k];
                if (type > 1 || total > 256 || n < 17+total) return 0;
                if (!build_huffman(type ? &j->ac[id] : &j->dc[id], p+1, p+17, total)) return 0;
                p += 17+total; n -= 17+total;
            }
        } else if (marker == 0xdd) {   /* DRI */
            if (n < 2) return 0;
            j->restart_interval = rd16(p);
        } else if (marker == 0xc0 || marker == 0xc1 || marker == 0xc2) {
            if (n < 6) return 0;
            j->progressive = marker == 0xc2;
            j->height = rd16(p+1); j->width = rd16(p+3);
            j->component_count = p[5];
            if (p[0] != 8 || !j->width || !j->height || j->width > 16384 || j->height > 16384 || j->width*j->height > (4u << 20) ||
                (j->component_count != 1 && j->component_count != 3) || n < 6+3*j->component_count) return 0;
            j->h_max = j->v_max = 1;
            for (u32 c = 0; c < j->component_count; c++) {
                Component *k = &j->components[c];
                k->id = p[6+3*c]; k->h = p[7+3*c] >> 4; k->v = p[7+3*c] & 15; k->quant = p[8+3*c] & 3;
                if (k->h < 1 || k->h > 2 || k->v < 1 || k->v > 2) return 0;
                if (k->h > j->h_max) j->h_max = k->h;
                if (k->v > j->v_max) j->v_max = k->v;
            }
            j->mcus_x = (j->width+8*j->h_max-1)/(8*j->h_max);
            j->mcus_y = (j->height+8*j->v_max-1)/(8*j->v_max);
            for (u32 c = 0; c < j->component_count; c++) {
                Component *k = &j->components[c];
                k->blocks_w = j->mcus_x*k->h; k->blocks_h = j->mcus_y*k->v;
            }
        } else if (marker >= 0xc3 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc) {
            return 0;  /* lossless, hierarchical or arithmetic coding */
        } else if (marker == 0xda) {
            return 0xda;
        }
        j->at += 2+length;
    }
    return 0;
}

/* Skips entropy-coded data to the next marker other than RSTn. */
static void skip_scan(Jpeg *j) {
    while (j->at+1 < j->size) {
        if (j->data[j->at] == 0xff) {
            u32 next = j->data[j->at+1];
            if (next != 0 && next != 0xff && !(next >= 0xd0 && next <= 0xd7)) return;
            j->at += next == 0xff ? 1 : 2;
        } else j->at++;
    }
}

static int setup(Jpeg *j, const u8 *data, u32 size) {
    u8 *raw = (u8 *)j;
    for (u32 i = 0; i < sizeof(Jpeg); i++) raw[i] = 0;
    j->data = data; j->size = size;
    return size > 4 && data[0] == 0xff && data[1] == 0xd8;
}

uint32_t jpeg_state_size(void) { return sizeof(Jpeg); }

int jpeg_info(const uint8_t *data, uint32_t size, uint8_t *state, JpegInfo *info) {
    Jpeg *j = (Jpeg *)state;
    if (!setup(j, data, size)) return 0;
    u32 scans = 0, single_scan = 1;
    for (;;) {
        int marker = read_headers(j);
        if (!marker && scans && j->at+4 > j->size) break;  /* no EOI at the end of the data */
        if (!marker) return 0;
        if (marker == 0xd9) break;
        if (!j->width) return 0;
        u32 count = j->data[j->at+4];
        if (count != j->component_count) single_scan = 0;
        scans++;
        j->at += 2+rd16(j->data+j->at+2);
        skip_scan(j);
    }
    if (!scans || !j->width) return 0;
    u32 bytes = 0;
    if (j->progressive || !single_scan || scans > 1)
        for (u32 c = 0; c < j->component_count; c++) bytes += align8(j->components[c].blocks_w*j->components[c].blocks_h*64*2);
    info->width = j->width;
    info->height = j->height;
    info->coefficient_size = bytes;
    return 1;
}

/* ---------- scans ---------- */

static void restart(Jpeg *j) {
    j->bits = 0; j->bit_count = 0; j->marker_hit = 0;
    while (j->at+1 < j->size && !(j->data[j->at] == 0xff && j->data[j->at+1] >= 0xd0 && j->data[j->at+1] <= 0xd7)) {
        if (j->data[j->at] == 0xff && j->data[j->at+1] != 0 && j->data[j->at+1] != 0xff) return;  /* a missing RST */
        j->at++;
    }
    if (j->at+1 < j->size) j->at += 2;
    for (u32 c = 0; c < j->component_count; c++) j->components[c].dc = 0;
    j->eob_run = 0;
}

/* Baseline: one block, dequantized, natural order. */
static void decode_block(Jpeg *j, Component *k, i16 *out) {
    const u16 *q = j->quant[k->quant];
    for (u32 i = 0; i < 64; i++) out[i] = 0;
    int t = decode(j, &j->dc[k->dc_table]);
    k->dc += extend(get_bits(j, (u32)t), (u32)t);
    out[0] = (i16)(k->dc*q[0]);
    for (u32 n = 1; n < 64;) {
        int rs = decode(j, &j->ac[k->ac_table]);
        u32 r = (u32)rs >> 4, s = (u32)rs & 15;
        if (!s) { if (r != 15) break; n += 16; continue; }
        n += r;
        if (n > 63) break;
        out[natural[n]] = (i16)(extend(get_bits(j, s), s)*q[n]);
        n++;
    }
}

/* Progressive (and stored baseline) scan parts on one block of coefficients
   (natural order, not yet dequantized; baseline stores them dequantized). */
static void block_dc_first(Jpeg *j, Component *k, i16 *c, u32 al) {
    int t = decode(j, &j->dc[k->dc_table]);
    k->dc += extend(get_bits(j, (u32)t), (u32)t);
    c[0] = (i16)(k->dc*(1 << al));
}

static void block_dc_refine(Jpeg *j, i16 *c, u32 al) {
    if (get_bits(j, 1)) c[0] |= (i16)(1 << al);
}

static void block_ac_first(Jpeg *j, Component *k, i16 *c, u32 ss, u32 se, u32 al) {
    if (j->eob_run) { j->eob_run--; return; }
    for (u32 n = ss; n <= se;) {
        int rs = decode(j, &j->ac[k->ac_table]);
        u32 r = (u32)rs >> 4, s = (u32)rs & 15;
        if (!s) {
            if (r < 15) { j->eob_run = (1u << r)-1; if (r) j->eob_run += get_bits(j, r); break; }
            n += 16;
            continue;
        }
        n += r;
        if (n > 63) break;
        c[natural[n]] = (i16)(extend(get_bits(j, s), s)*(1 << al));
        n++;
    }
}

static void refine(Jpeg *j, i16 *coefficient, i32 p1, i32 m1) {
    if (get_bits(j, 1) && (*coefficient & p1) == 0) *coefficient = (i16)(*coefficient+(*coefficient >= 0 ? p1 : m1));
}

static void block_ac_refine(Jpeg *j, Component *k, i16 *c, u32 ss, u32 se, u32 al) {
    i32 p1 = 1 << al, m1 = -1*(1 << al);
    u32 n = ss;
    if (!j->eob_run) {
        for (; n <= se; n++) {
            int rs = decode(j, &j->ac[k->ac_table]);
            i32 r = rs >> 4, s = rs & 15;
            if (s) s = get_bits(j, 1) ? p1 : m1;
            else if (r != 15) {
                j->eob_run = 1u << r;
                if (r) j->eob_run += get_bits(j, (u32)r);
                break;
            }
            for (; n <= se; n++) {
                i16 *x = &c[natural[n]];
                if (*x) refine(j, x, p1, m1);
                else if (--r < 0) break;
            }
            if (s && n <= 63) c[natural[n]] = (i16)s;
        }
    }
    if (j->eob_run) {
        for (; n <= se; n++) {
            i16 *x = &c[natural[n]];
            if (*x) refine(j, x, p1, m1);
        }
        j->eob_run--;
    }
}

/* Writes one MCU of samples (pixels[block]) to the RGB565 output. */
static void put_mcu(Jpeg *j, u32 mx, u32 my, u16 *out) {
    u32 w = 8*j->h_max, h = 8*j->v_max, x0 = mx*w, y0 = my*h;
    u32 first[MAX_COMPONENTS], b = 0;
    for (u32 c = 0; c < j->component_count; c++) { first[c] = b; b += j->components[c].h*j->components[c].v; }
    for (u32 y = 0; y < h && y0+y < j->height; y++) {
        u16 *row = out+(y0+y)*j->width+x0;
        for (u32 x = 0; x < w && x0+x < j->width; x++) {
            u32 sample[MAX_COMPONENTS];
            for (u32 c = 0; c < j->component_count; c++) {
                const Component *k = &j->components[c];
                u32 sx = x*k->h/j->h_max, sy = y*k->v/j->v_max;
                sample[c] = j->pixels[first[c]+(sy >> 3)*k->h+(sx >> 3)][(sy & 7)*8+(sx & 7)];
            }
            u32 r, g, bl;
            if (j->component_count == 1) r = g = bl = sample[0];
            else {
                i32 yy = (i32)sample[0] << 16, cb = (i32)sample[1]-128, cr = (i32)sample[2]-128;
                r = clamp((yy+cr*91881+32768) >> 16);
                g = clamp((yy-cb*22554-cr*46802+32768) >> 16);
                bl = clamp((yy+cb*116130+32768) >> 16);
            }
            row[x] = (u16)((r >> 3) << 11 | (g >> 2) << 5 | bl >> 3);
        }
    }
}

int jpeg_decode(const uint8_t *data, uint32_t size, uint8_t *state, uint8_t *coefficients, uint16_t *out) {
    Jpeg *j = (Jpeg *)state;
    JpegInfo info;
    if (!jpeg_info(data, size, state, &info)) return 0;
    if (!setup(j, data, size)) return 0;
    j->stored = info.coefficient_size != 0;
    if (j->stored && !coefficients) return 0;
    u8 *free_space = coefficients;
    u32 scans = 0;
    for (;;) {
        int marker = read_headers(j);
        if (!marker && scans && j->at+4 > j->size) break;
        if (!marker) return 0;
        if (marker == 0xd9) break;
        scans++;
        if (j->stored && !j->components[0].coefficients) {
            for (u32 c = 0; c < j->component_count; c++) {
                Component *k = &j->components[c];
                u32 bytes = k->blocks_w*k->blocks_h*64*2;
                k->coefficients = (i16 *)free_space;
                for (u32 i = 0; i < bytes; i++) free_space[i] = 0;
                free_space += align8(bytes);
            }
        }
        /* SOS */
        const u8 *p = j->data+j->at+4;
        u32 count = p[0];
        Component *scan[MAX_COMPONENTS];
        if (!count || count > j->component_count) return 0;
        for (u32 i = 0; i < count; i++) {
            scan[i] = 0;
            for (u32 c = 0; c < j->component_count; c++)
                if (j->components[c].id == p[1+2*i]) scan[i] = &j->components[c];
            if (!scan[i]) return 0;
            scan[i]->dc_table = p[2+2*i] >> 4;
            scan[i]->ac_table = p[2+2*i] & 3;
        }
        u32 ss = p[1+2*count], se = p[2+2*count], ah = p[3+2*count] >> 4, al = p[3+2*count] & 15;
        if (!j->progressive) { ss = 0; se = 63; ah = al = 0; }
        if (se > 63 || ss > se) return 0;
        j->at += 2+rd16(j->data+j->at+2);
        j->bits = j->bit_count = 0; j->marker_hit = 0; j->eob_run = 0;
        for (u32 c = 0; c < j->component_count; c++) j->components[c].dc = 0;
        for (u32 i = 0; i < count; i++) {
            if (ss == 0 && !j->dc[scan[i]->dc_table].present) return 0;
            if (se > 0 && (j->progressive ? ss > 0 : 1) && !j->ac[scan[i]->ac_table].present) return 0;
        }
        u32 done = 0;
        if (count == 1) {
            /* Non-interleaved: the component's own blocks, no MCU padding. */
            Component *k = scan[0];
            u32 bw = (j->width*k->h+8*j->h_max-1)/(8*j->h_max), bh = (j->height*k->v+8*j->v_max-1)/(8*j->v_max);
            for (u32 by = 0; by < bh; by++)
                for (u32 bx = 0; bx < bw; bx++) {
                    if (j->restart_interval && done && done % j->restart_interval == 0) restart(j);
                    if (!j->stored) {
                        /* Grey image in one scan: each block straight to the output. */
                        decode_block(j, k, j->block);
                        idct(j->block, j->pixels[0]);
                        for (u32 y = 0; y < 8 && by*8+y < j->height; y++)
                            for (u32 x = 0; x < 8 && bx*8+x < j->width; x++) {
                                u32 v = j->pixels[0][y*8+x];
                                out[(by*8+y)*j->width+bx*8+x] = (u16)((v >> 3) << 11 | (v >> 2) << 5 | v >> 3);
                            }
                        done++;
                        continue;
                    }
                    i16 *c = k->coefficients+(by*k->blocks_w+bx)*64;
                    if (!j->progressive) {
                        decode_block(j, k, j->block);
                        for (u32 n = 0; n < 64; n++) c[n] = j->block[n];
                    } else if (ss == 0) {
                        if (!ah) block_dc_first(j, k, c, al); else block_dc_refine(j, c, al);
                    } else if (!ah) block_ac_first(j, k, c, ss, se, al);
                    else block_ac_refine(j, k, c, ss, se, al);
                    done++;
                }
        } else {
            for (u32 my = 0; my < j->mcus_y; my++)
                for (u32 mx = 0; mx < j->mcus_x; mx++) {
                    if (j->restart_interval && done && done % j->restart_interval == 0) restart(j);
                    u32 b = 0;
                    for (u32 i = 0; i < count; i++) {
                        Component *k = scan[i];
                        for (u32 v = 0; v < k->v; v++)
                            for (u32 h = 0; h < k->h; h++, b++) {
                                if (!j->stored) {
                                    decode_block(j, k, j->block);
                                    idct(j->block, j->pixels[b]);
                                    continue;
                                }
                                i16 *c = k->coefficients+((my*k->v+v)*k->blocks_w+mx*k->h+h)*64;
                                if (!j->progressive) {
                                    decode_block(j, k, j->block);
                                    for (u32 n = 0; n < 64; n++) c[n] = j->block[n];
                                } else if (!ah) block_dc_first(j, k, c, al);
                                else block_dc_refine(j, c, al);
                            }
                    }
                    if (!j->stored) put_mcu(j, mx, my, out);
                    done++;
                }
        }
        skip_scan(j);
    }
    if (!j->stored) return 1;
    /* Stored coefficients: dequantize (progressive), IDCT and convert per MCU. */
    for (u32 my = 0; my < j->mcus_y; my++)
        for (u32 mx = 0; mx < j->mcus_x; mx++) {
            u32 b = 0;
            for (u32 c = 0; c < j->component_count; c++) {
                Component *k = &j->components[c];
                const u16 *q = j->quant[k->quant];
                for (u32 v = 0; v < k->v; v++)
                    for (u32 h = 0; h < k->h; h++, b++) {
                        const i16 *coefficients = k->coefficients+((my*k->v+v)*k->blocks_w+mx*k->h+h)*64;
                        if (j->progressive) {
                            for (u32 n = 0; n < 64; n++) j->block[natural[n]] = (i16)(coefficients[natural[n]]*q[n]);
                            idct(j->block, j->pixels[b]);
                        } else idct(coefficients, j->pixels[b]);
                    }
            }
            put_mcu(j, mx, my, out);
        }
    return 1;
}
