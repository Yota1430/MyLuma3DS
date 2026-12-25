#include <stdlib.h>
#include <string.h>
#include "qr.h"

#define DATA_WORDS      44
#define CHECK_WORDS     26
#define ALL_WORDS       (DATA_WORDS + CHECK_WORDS)
#define ALIGN_CENTER    (QR_SIZE - 7)

static u8   Multiply(u8 a, u8 b)
{
    u8 out = 0;

    for (; b != 0; b >>= 1)
    {
        if ((b & 1) != 0)
            out ^= a;
        a = (u8)(a << 1 ^ ((a & 0x80) != 0 ? 0x1D : 0));
    }
    return out;
}

static void     PutBits(u8 *words, u32 *used, u32 value, u32 bits)
{
    while (bits-- > 0)
    {
        if ((value >> bits & 1) != 0)
            words[*used / 8] |= 0x80 >> *used % 8;
        ++*used;
    }
}

static void     MakeWords(u8 *words, const char *text, u32 length)
{
    u8  divisor[CHECK_WORDS] = {0};
    u8 *check = words + DATA_WORDS;
    u32 used = 0;
    u8  root = 1;
    u8  filler = 0xEC;

    memset(words, 0, ALL_WORDS);
    PutBits(words, &used, 4, 4);
    PutBits(words, &used, length, 8);
    for (u32 i = 0; i < length; ++i)
        PutBits(words, &used, (u8)text[i], 8);
    used += 4;
    for (u32 i = (used + 7) / 8; i < DATA_WORDS; ++i, filler ^= 0xEC ^ 0x11)
        words[i] = filler;

    divisor[CHECK_WORDS - 1] = 1;
    for (u32 i = 0; i < CHECK_WORDS; ++i)
    {
        for (u32 j = 0; j < CHECK_WORDS; ++j)
        {
            divisor[j] = Multiply(divisor[j], root);
            if (j + 1 < CHECK_WORDS)
                divisor[j] ^= divisor[j + 1];
        }
        root = Multiply(root, 2);
    }
    for (u32 i = 0; i < DATA_WORDS; ++i)
    {
        u8 factor = words[i] ^ check[0];

        memmove(check, check + 1, CHECK_WORDS - 1);
        check[CHECK_WORDS - 1] = 0;
        for (u32 j = 0; j < CHECK_WORDS; ++j)
            check[j] ^= Multiply(divisor[j], factor);
    }
}

static void     Fix(QrCode *qr, int x, int y, bool dark)
{
    if (x < 0 || y < 0 || x >= QR_SIZE || y >= QR_SIZE)
        return;
    qr->dark[y][x] = dark;
    qr->fixed[y][x] = 1;
}

static void     DrawSquare(QrCode *qr, int centerX, int centerY, int radius, u32 lightRings)
{
    for (int y = -radius; y <= radius; ++y)
        for (int x = -radius; x <= radius; ++x)
        {
            int ring = abs(x) > abs(y) ? abs(x) : abs(y);

            Fix(qr, centerX + x, centerY + y, (lightRings >> ring & 1) == 0);
        }
}

static void     DrawFormat(QrCode *qr, u32 mask)
{
    u32 rest = mask << 10;
    u32 bits;
    int left = 0;

    for (int i = 14; i >= 10; --i)
        if ((rest >> i & 1) != 0)
            rest ^= 0x537u << (i - 10);
    bits = (mask << 10 | rest) ^ 0x5412;

    for (int i = 14; i >= 0; --i)
    {
        bool dark = (bits >> i & 1) != 0;

        if (i >= 7)
        {
            left += left == 6;
            Fix(qr, left++, 8, dark);
        }
        else
            Fix(qr, 8, i == 6 ? 7 : i, dark);
        if (i >= 8)
            Fix(qr, 8, QR_SIZE - 15 + i, dark);
        else
            Fix(qr, QR_SIZE - 1 - i, 8, dark);
    }
    Fix(qr, 8, QR_SIZE - 8, true);
}

static void     PlaceWords(QrCode *qr, const u8 *words)
{
    u32 used = 0;
    int y = QR_SIZE - 1;
    int step = -1;

    for (int right = QR_SIZE - 1; right > 0; right -= right == 8 ? 3 : 2)
    {
        for (; y >= 0 && y < QR_SIZE; y += step)
            for (int x = right; x >= right - 1; --x)
                if (!qr->fixed[y][x] && used < ALL_WORDS * 8)
                {
                    qr->dark[y][x] = words[used / 8] >> (7 - used % 8) & 1;
                    ++used;
                }
        step = -step;
        y += step;
    }
}

static bool     IsFlipped(u32 mask, int x, int y)
{
    int product = x * y;

    switch (mask)
    {
        case 0:     return (y + x) % 2 == 0;
        case 1:     return y % 2 == 0;
        case 2:     return x % 3 == 0;
        case 3:     return (y + x) % 3 == 0;
        case 4:     return (y / 2 + x / 3) % 2 == 0;
        case 5:     return product % 6 == 0;
        case 6:     return (product % 2 + product % 3) % 2 == 0;
        default:    return ((y + x) % 2 + product % 3) % 2 == 0;
    }
}

static void     Flip(QrCode *qr, u32 mask)
{
    for (int y = 0; y < QR_SIZE; ++y)
        for (int x = 0; x < QR_SIZE; ++x)
            if (!qr->fixed[y][x] && IsFlipped(mask, x, y))
                qr->dark[y][x] ^= 1;
}

static u32      Score(const QrCode *qr)
{
    u32 total = 0;
    int dark = 0;

    for (int direction = 0; direction < 2; ++direction)
        for (int i = 0; i < QR_SIZE; ++i)
        {
            u32 run = 0;
            u32 history = 0;
            u8  last = 2;

            for (int j = 0; j < QR_SIZE; ++j)
            {
                u8 now = direction == 0 ? qr->dark[i][j] : qr->dark[j][i];

                run = now == last ? run + 1 : 1;
                last = now;
                total += run == 5 ? 3 : run > 5;
                history = (history << 1 | now) & 0x7FF;
                if (j >= 10 && (history == 0x5D0 || history == 0x05D))
                    total += 40;
            }
        }
    for (int y = 0; y < QR_SIZE; ++y)
        for (int x = 0; x < QR_SIZE; ++x)
        {
            u8 now = qr->dark[y][x];

            dark += now;
            if (x + 1 < QR_SIZE && y + 1 < QR_SIZE && now == qr->dark[y][x + 1] && now == qr->dark[y + 1][x] && now == qr->dark[y + 1][x + 1])
                total += 3;
        }
    return total + (u32)(abs(dark * 100 / (QR_SIZE * QR_SIZE) - 50) / 5 * 10);
}

bool    Qr_Make(QrCode *qr, const char *text)
{
    u8  words[ALL_WORDS];
    u32 length = strlen(text);
    u32 best = 0;
    u32 bestScore = 0xFFFFFFFF;

    if (length == 0 || length > QR_MAX_LENGTH)
        return false;
    memset(qr, 0, sizeof(*qr));
    for (int i = 0; i < QR_SIZE; ++i)
    {
        Fix(qr, i, 6, i % 2 == 0);
        Fix(qr, 6, i, i % 2 == 0);
    }
    DrawSquare(qr, 3, 3, 4, 1 << 2 | 1 << 4);
    DrawSquare(qr, QR_SIZE - 4, 3, 4, 1 << 2 | 1 << 4);
    DrawSquare(qr, 3, QR_SIZE - 4, 4, 1 << 2 | 1 << 4);
    DrawSquare(qr, ALIGN_CENTER, ALIGN_CENTER, 2, 1 << 1);
    DrawFormat(qr, 0);
    MakeWords(words, text, length);
    PlaceWords(qr, words);

    for (u32 mask = 0; mask < 8; ++mask)
    {
        u32 score;

        Flip(qr, mask);
        DrawFormat(qr, mask);
        score = Score(qr);
        if (score < bestScore)
        {
            best = mask;
            bestScore = score;
        }
        Flip(qr, mask);
    }
    Flip(qr, best);
    DrawFormat(qr, best);
    return true;
}
