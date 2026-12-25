#include <string.h>
#include "stream_jpeg.h"

#pragma GCC optimize("O2")

#define HEADER_MAX_SIZE     640
#define MCU_MAX_SIZE        3200

typedef struct
{
    u8  counts[16];
    u8  values[162];
}   HuffmanSpec;

static const HuffmanSpec g_dcSpecs[2] =
{
    { { 0, 1, 5, 1, 1, 1, 1, 1, 1 }, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 } },
    { { 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 } },
};

static const HuffmanSpec g_acSpecs[2] =
{
    {
        { 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7D },
        {
            0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07,
            0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1, 0x08, 0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0,
            0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0A, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28,
            0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
            0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
            0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
            0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7,
            0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5,
            0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2,
            0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8,
            0xF9, 0xFA,
        },
    },
    {
        { 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 },
        {
            0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71,
            0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33, 0x52, 0xF0,
            0x15, 0x62, 0x72, 0xD1, 0x0A, 0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18, 0x19, 0x1A, 0x26,
            0x27, 0x28, 0x29, 0x2A, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
            0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
            0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
            0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5,
            0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3,
            0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA,
            0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8,
            0xF9, 0xFA,
        },
    },
};

static const u8 g_zigzag[64] =
{
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

static const u8 g_baseQuant[2][64] =
{
    {
        16, 11, 10, 16,  24,  40,  51,  61, 12, 12, 14, 19,  26,  58,  60,  55,
        14, 13, 16, 24,  40,  57,  69,  56, 14, 17, 22, 29,  51,  87,  80,  62,
        18, 22, 37, 56,  68, 109, 103,  77, 24, 35, 55, 64,  81, 104, 113,  92,
        49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103,  99,
    },
    {
        17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99,
        24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
    },
};

static const u16 g_aanScales[8] = { 16384, 22725, 21407, 19266, 16384, 12873, 8867, 4520 };

static u32  g_dcCodes[2][12];
static u32  g_acCodes[2][256];
static u8   g_quant[2][64];
static u32  g_reciprocals[2][64];

static void     BuildCodes(u32 *codes, const HuffmanSpec *spec)
{
    u32 code = 0;
    u32 index = 0;

    for (u32 length = 1; length <= 16; ++length)
    {
        for (u32 i = 0; i < spec->counts[length - 1]; ++i)
            codes[spec->values[index++]] = (code++ << 8) | length;
        code <<= 1;
    }
}

void    StreamJpeg_Init(void)
{
    for (u32 i = 0; i < 2; ++i)
    {
        BuildCodes(g_dcCodes[i], &g_dcSpecs[i]);
        BuildCodes(g_acCodes[i], &g_acSpecs[i]);
    }
}

void    StreamJpeg_SetQuality(u32 quality)
{
    u32 scale = quality < 50 ? 5000 / quality : 200 - quality * 2;

    for (u32 table = 0; table < 2; ++table)
    {
        for (u32 i = 0; i < 64; ++i)
        {
            u32 position = g_zigzag[i];
            u32 value = (g_baseQuant[table][position] * scale + 50) / 100;
            u32 aan = ((u32)g_aanScales[position >> 3] * g_aanScales[position & 7]) >> 14;

            if (value < 1)
                value = 1;
            if (value > 255)
                value = 255;
            g_quant[table][i] = (u8)value;
            g_reciprocals[table][i] = (1u << 30) / (value * 8 * aan);
        }
    }
}

static u8       *PutMarker(u8 *out, u32 marker, u32 length)
{
    *out++ = 0xFF;
    *out++ = (u8)marker;
    *out++ = (u8)(length >> 8);
    *out++ = (u8)length;
    return out;
}

static u8       *PutHuffman(u8 *out, u32 id, const HuffmanSpec *spec, u32 count)
{
    out = PutMarker(out, 0xC4, 3 + 16 + count);
    *out++ = (u8)id;
    memcpy(out, spec->counts, 16);
    memcpy(out + 16, spec->values, count);
    return out + 16 + count;
}

bool    StreamJpeg_Begin(StreamJpeg *jpeg, u8 *out, u32 size, u32 height)
{
    static const u8 app0[] = { 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0 };
    static const u8 components[] = { 3, 1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1 };
    static const u8 scan[] = { 3, 1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0 };

    memset(jpeg, 0, sizeof(*jpeg));
    jpeg->start = out;
    jpeg->end = out + size;
    jpeg->free = 32;
    if (size < HEADER_MAX_SIZE + MCU_MAX_SIZE)
    {
        jpeg->isOverflow = true;
        return false;
    }

    *out++ = 0xFF;
    *out++ = 0xD8;
    out = PutMarker(out, 0xE0, 2 + sizeof(app0));
    memcpy(out, app0, sizeof(app0));
    out += sizeof(app0);

    for (u32 i = 0; i < 2; ++i)
    {
        out = PutMarker(out, 0xDB, 2 + 65);
        *out++ = (u8)i;
        memcpy(out, g_quant[i], 64);
        out += 64;
    }

    out = PutMarker(out, 0xC0, 2 + 5 + sizeof(components));
    *out++ = 8;
    *out++ = (u8)(height >> 8);
    *out++ = (u8)height;
    *out++ = (u8)(STREAM_JPEG_WIDTH >> 8);
    *out++ = (u8)STREAM_JPEG_WIDTH;
    memcpy(out, components, sizeof(components));
    out += sizeof(components);

    for (u32 i = 0; i < 2; ++i)
    {
        out = PutHuffman(out, i, &g_dcSpecs[i], 12);
        out = PutHuffman(out, 0x10 | i, &g_acSpecs[i], 162);
    }

    out = PutMarker(out, 0xDA, 2 + sizeof(scan));
    memcpy(out, scan, sizeof(scan));
    jpeg->out = out + sizeof(scan);
    return true;
}

static inline void  EmitWord(StreamJpeg *jpeg, u32 word)
{
    u8 *out = jpeg->out;

    if (((word & 0x80808080) & ~(word + 0x01010101)) != 0)
    {
        for (s32 shift = 24; shift >= 0; shift -= 8)
        {
            u8 value = (u8)(word >> shift);

            *out++ = value;
            if (value == 0xFF)
                *out++ = 0;
        }
    }
    else
    {
        word = __builtin_bswap32(word);
        memcpy(out, &word, 4);
        out += 4;
    }
    jpeg->out = out;
}

static inline void  PutBits(StreamJpeg *jpeg, u32 bits, u32 count)
{
    s32 left = jpeg->free - (s32)count;

    if (left >= 0)
        jpeg->acc |= left == 32 ? 0 : bits << left;
    else
    {
        EmitWord(jpeg, jpeg->acc | (bits >> -left));
        left += 32;
        jpeg->acc = bits << left;
    }
    jpeg->free = left;
}

#define MULTIPLY(value, factor) (((value) * (factor)) >> 8)

static inline void  Transform(s32 *data, u32 step)
{
    s32 d0 = data[0], d1 = data[step], d2 = data[step * 2], d3 = data[step * 3];
    s32 d4 = data[step * 4], d5 = data[step * 5], d6 = data[step * 6], d7 = data[step * 7];
    s32 t0 = d0 + d7, t7 = d0 - d7;
    s32 t1 = d1 + d6, t6 = d1 - d6;
    s32 t2 = d2 + d5, t5 = d2 - d5;
    s32 t3 = d3 + d4, t4 = d3 - d4;
    s32 t10 = t0 + t3, t13 = t0 - t3;
    s32 t11 = t1 + t2, t12 = t1 - t2;
    s32 z1, z2, z3, z4, z5, z11, z13;

    data[0] = t10 + t11;
    data[step * 4] = t10 - t11;
    z1 = MULTIPLY(t12 + t13, 181);
    data[step * 2] = t13 + z1;
    data[step * 6] = t13 - z1;

    t10 = t4 + t5;
    t11 = t5 + t6;
    t12 = t6 + t7;
    z5 = MULTIPLY(t10 - t12, 98);
    z2 = MULTIPLY(t10, 139) + z5;
    z4 = MULTIPLY(t12, 334) + z5;
    z3 = MULTIPLY(t11, 181);
    z11 = t7 + z3;
    z13 = t7 - z3;
    data[step * 5] = z13 + z2;
    data[step * 3] = z13 - z2;
    data[step] = z11 + z4;
    data[step * 7] = z11 - z4;
}

static void     PutBlock(StreamJpeg *jpeg, s32 *block, u32 component)
{
    u32         table = component != 0;
    const u32  *reciprocals = g_reciprocals[table];
    const u32  *codes = g_acCodes[table];
    u32         run = 0;
    s32         dc, diff;
    u32         magnitude, bitCount, code;

    for (u32 i = 0; i < 8; ++i)
        Transform(block + i * 8, 1);
    for (u32 i = 0; i < 8; ++i)
        Transform(block + i, 8);

    dc = block[0];
    dc = dc < 0 ? -(s32)(((u32)-dc * reciprocals[0] + 0x8000) >> 16) : (s32)(((u32)dc * reciprocals[0] + 0x8000) >> 16);
    diff = dc - jpeg->lastDc[component];
    jpeg->lastDc[component] = dc;
    magnitude = diff < 0 ? -diff : diff;
    bitCount = magnitude == 0 ? 0 : 32 - __builtin_clz(magnitude);
    code = g_dcCodes[table][bitCount];
    if (diff < 0)
        diff += (1 << bitCount) - 1;
    PutBits(jpeg, ((code >> 8) << bitCount) | (u32)diff, (code & 0xFF) + bitCount);

    for (u32 i = 1; i < 64; ++i)
    {
        s32 value = block[g_zigzag[i]];
        u32 sign = (u32)(value >> 31);

        magnitude = ((((u32)value ^ sign) - sign) * reciprocals[i] + 0x8000) >> 16;
        if (magnitude == 0)
        {
            ++run;
            continue;
        }
        for (; run >= 16; run -= 16)
            PutBits(jpeg, codes[0xF0] >> 8, codes[0xF0] & 0xFF);

        bitCount = 32 - __builtin_clz(magnitude);
        code = codes[(run << 4) | bitCount];
        if (sign != 0)
            magnitude ^= (1u << bitCount) - 1;
        PutBits(jpeg, ((code >> 8) << bitCount) | magnitude, (code & 0xFF) + bitCount);
        run = 0;
    }
    if (run != 0)
        PutBits(jpeg, codes[0] >> 8, codes[0] & 0xFF);
}

static inline __attribute__((always_inline)) void   ReadPixel(const u8 *src, u32 format, s32 *r, s32 *g, s32 *b)
{
    u32 pixel;

    switch (format)
    {
        case 0:
            pixel = *(const u32 *)src;
            *r = pixel >> 24;
            *g = (pixel >> 16) & 0xFF;
            *b = (pixel >> 8) & 0xFF;
            break;
        case 1:
            *b = src[0];
            *g = src[1];
            *r = src[2];
            break;
        case 2:
            pixel = *(const u16 *)src;
            *r = ((pixel >> 8) & 0xF8) | (pixel >> 13);
            *g = ((pixel >> 3) & 0xFC) | ((pixel >> 9) & 3);
            *b = ((pixel << 3) & 0xF8) | ((pixel >> 2) & 7);
            break;
        case 3:
            pixel = *(const u16 *)src;
            *r = ((pixel >> 8) & 0xF8) | (pixel >> 13);
            *g = ((pixel >> 3) & 0xF8) | ((pixel >> 8) & 7);
            *b = ((pixel << 2) & 0xF8) | ((pixel >> 3) & 7);
            break;
        default:
            pixel = *(const u16 *)src;
            *r = (pixel >> 12) * 0x11;
            *g = ((pixel >> 8) & 0xF) * 0x11;
            *b = ((pixel >> 4) & 0xF) * 0x11;
            break;
    }
}

static inline s32   Luma(s32 r, s32 g, s32 b)
{
    return ((77 * r + 150 * g + 29 * b + 128) >> 8) - 128;
}

static inline s32   Chroma(s32 value)
{
    value = (value + 512) >> 10;
    return value > 127 ? 127 : value;
}

static inline __attribute__((always_inline)) void   ReadMcu(s32 blocks[6][64], const u8 *src, u32 lineSize, u32 format, u32 pixelSize)
{
    for (u32 y = 0; y < 16; y += 2, src += lineSize * 2)
    {
        for (u32 x = 0; x < 16; x += 2)
        {
            const u8   *upper = src + x * pixelSize;
            const u8   *lower = upper + lineSize;
            s32        *block = blocks[(y >> 3) * 2 + (x >> 3)] + (y & 7) * 8 + (x & 7);
            u32         index = (y >> 1) * 8 + (x >> 1);
            s32         r, g, b, sumR, sumG, sumB;

            ReadPixel(upper, format, &r, &g, &b);
            block[0] = Luma(r, g, b);
            sumR = r, sumG = g, sumB = b;
            ReadPixel(upper + pixelSize, format, &r, &g, &b);
            block[1] = Luma(r, g, b);
            sumR += r, sumG += g, sumB += b;
            ReadPixel(lower, format, &r, &g, &b);
            block[8] = Luma(r, g, b);
            sumR += r, sumG += g, sumB += b;
            ReadPixel(lower + pixelSize, format, &r, &g, &b);
            block[9] = Luma(r, g, b);
            sumR += r, sumG += g, sumB += b;

            blocks[4][index] = Chroma(-43 * sumR - 85 * sumG + 128 * sumB);
            blocks[5][index] = Chroma(128 * sumR - 107 * sumG - 21 * sumB);
        }
    }
}

void    StreamJpeg_AddLines(StreamJpeg *jpeg, const u8 *pixels, u32 lineSize, u32 format)
{
    static s32 blocks[6][64];

    for (u32 x = 0; x < STREAM_JPEG_WIDTH; x += 16)
    {
        if (jpeg->isOverflow || (u32)(jpeg->end - jpeg->out) < MCU_MAX_SIZE)
        {
            jpeg->isOverflow = true;
            return;
        }

        switch (format)
        {
            case 0: ReadMcu(blocks, pixels + x * 4, lineSize, 0, 4); break;
            case 1: ReadMcu(blocks, pixels + x * 3, lineSize, 1, 3); break;
            case 2: ReadMcu(blocks, pixels + x * 2, lineSize, 2, 2); break;
            case 3: ReadMcu(blocks, pixels + x * 2, lineSize, 3, 2); break;
            default: ReadMcu(blocks, pixels + x * 2, lineSize, 4, 2); break;
        }

        for (u32 i = 0; i < 4; ++i)
            PutBlock(jpeg, blocks[i], 0);
        PutBlock(jpeg, blocks[4], 1);
        PutBlock(jpeg, blocks[5], 2);
    }
}

u32     StreamJpeg_End(StreamJpeg *jpeg)
{
    u32 bitCount;

    if (jpeg->isOverflow || (u32)(jpeg->end - jpeg->out) < MCU_MAX_SIZE)
        return 0;

    if ((jpeg->free & 7) != 0)
        PutBits(jpeg, (1u << (jpeg->free & 7)) - 1, jpeg->free & 7);
    bitCount = 32 - jpeg->free;
    for (u32 shift = 24; bitCount != 0; bitCount -= 8, shift -= 8)
    {
        u8 value = (u8)(jpeg->acc >> shift);

        *jpeg->out++ = value;
        if (value == 0xFF)
            *jpeg->out++ = 0;
    }
    *jpeg->out++ = 0xFF;
    *jpeg->out++ = 0xD9;
    return (u32)(jpeg->out - jpeg->start);
}
