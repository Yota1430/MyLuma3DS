#include <string.h>

#include "plugin_guard.h"

#define GUARD_PATH_MAX_BYTES    0x400

static u32  FinishComponent(char *out, u32 start, u32 len)
{
    u32 size = len - start;

    if (size == 0 || (size == 1 && out[start] == '.'))
        return start;

    if (size == 2 && out[start] == '.' && out[start + 1] == '.')
    {
        if (start <= 1)
            return 1;
        for (start--; start > 1 && out[start - 1] != '/'; start--);
        return start;
    }

    while (len > start && (out[len - 1] == '.' || out[len - 1] == ' '))
        len--;
    if (len != start)
        out[len++] = '/';
    return len;
}

bool    GuardPath_Normalize(char out[GUARD_PATH_SIZE], u32 *hash, GuardCopyFunc copy, const void *src, u32 size, bool isUtf16)
{
    u8      chunk[32];
    u32     step = isUtf16 ? 2 : 1;
    u32     start = 1, len = 1;
    u32     dots = 0, others = 0;
    bool    isFull = false, isLost = false, isEnd = false, isAscii = true;
    u32     sum = 0x811C9DC5;

    out[0] = '/';
    size &= ~(step - 1);
    if (size > GUARD_PATH_MAX_BYTES)
        size = GUARD_PATH_MAX_BYTES;

    for (u32 pos = 0; pos < size && !isEnd; pos += sizeof(chunk))
    {
        u32 count = size - pos < sizeof(chunk) ? size - pos : sizeof(chunk);

        if (!copy(chunk, (const u8 *)src + pos, count))
            return false;

        for (u32 i = 0; i < count; i += step)
        {
            u32 c = isUtf16 ? (u32)(chunk[i] | (chunk[i + 1] << 8)) : chunk[i];

            if (c == 0)
            {
                isEnd = true;
                break;
            }
            if (c == '\\')
                c = '/';
            else if (c >= 'A' && c <= 'Z')
                c += 'a' - 'A';
            sum = (sum ^ c) * 0x01000193;
            if (c < 0x20 || c > 0x7E)
            {
                c = '?';
                isAscii = false;
            }

            if (isFull)
            {
                if (c == '/')
                {
                    isLost |= dots == 2 && others == 0;
                    dots = others = 0;
                }
                else if (c == '.')
                    dots++;
                else
                    others++;
            }
            else if (c == '/')
            {
                len = FinishComponent(out, start, len);
                start = len;
            }
            else if (len < GUARD_PATH_SIZE - 2)
                out[len++] = (char)c;
            else
            {
                isFull = true;
                for (u32 j = start; j < len; j++)
                {
                    if (out[j] == '.')
                        dots++;
                    else
                        others++;
                }
                if (c == '.')
                    dots++;
                else
                    others++;
            }
        }
    }

    *hash = isAscii && !isFull ? 0 : sum;

    if (isLost || (isFull && dots == 2 && others == 0))
    {
        strcpy(out, "/..");
        return true;
    }

    len = FinishComponent(out, start, len);
    if (len > 1)
        len--;
    out[len] = 0;
    return true;
}

static bool IsInside(const char *path, const char *dir)
{
    u32 len = strlen(dir);

    return strncmp(path, dir, len) == 0 && (path[len] == 0 || path[len] == '/');
}

bool    GuardPath_IsCandidate(const char *path)
{
    static const char *const names[] = { "/..", "/luma", "/boot.firm", "/boot9strap", "/gm9", "/nintendo 3ds" };

    if (path[1] == 0)
        return true;

    for (u32 i = 0; i < sizeof(names) / sizeof(names[0]); i++)
    {
        if (IsInside(path, names[i]))
            return true;
    }
    return false;
}
