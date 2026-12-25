#include <string.h>
#include "plugin/plugin_guard.h"

#define TITLE_ID_LENGTH 16

static const char  *Inside(const char *path, const char *dir)
{
    u32 len = strlen(dir);

    if (strncmp(path, dir, len) != 0)
        return NULL;
    if (path[len] == 0)
        return path + len;
    return path[len] == '/' ? path + len + 1 : NULL;
}

static bool     ReadTitleId(const char *name, u64 *titleId)
{
    u64 value = 0;

    for (u32 i = 0; i < TITLE_ID_LENGTH; ++i)
    {
        char c = name[i];

        if (c >= '0' && c <= '9')
            value = (value << 4) | (u32)(c - '0');
        else if (c >= 'a' && c <= 'f')
            value = (value << 4) | (u32)(c - 'a' + 10);
        else
            return false;
    }
    *titleId = value;
    return name[TITLE_ID_LENGTH] == 0 || name[TITLE_ID_LENGTH] == '/';
}

static char     ToLower(char c)
{
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

static bool     IsOwnPlugin(const char *path, const char *ownPath)
{
    if (ownPath == NULL || ownPath[0] == 0)
        return false;

    for (; *ownPath != 0; ++path, ++ownPath)
    {
        if (*path != ToLower(*ownPath))
            return false;
    }
    return strchr(path, '/') == NULL;
}

bool    GuardRules_IsImportant(const char *path, u64 titleId, const char *ownPath)
{
    const char *rest;
    u64         folderTitleId;

    if ((rest = Inside(path, "/luma/plugins")) != NULL)
    {
        if (rest[0] == 0)
            return true;
        if (ReadTitleId(rest, &folderTitleId))
            return folderTitleId != titleId && !IsOwnPlugin(path, ownPath);
        if (strcmp(rest, "user_param.bin") == 0)
            return true;
        return strstr(rest, ".3gx") != NULL && !IsOwnPlugin(path, ownPath);
    }

    if ((rest = Inside(path, "/luma/titles")) != NULL)
        return !ReadTitleId(rest, &folderTitleId) || folderTitleId != titleId;

    return Inside(path, "/luma/dumps") == NULL && Inside(path, "/luma/screenshots") == NULL;
}

static bool     IsOwnFolder(const char *path, u64 titleId)
{
    const char *rest = Inside(path, "/luma/plugins");
    u64         folderTitleId;

    if (rest != NULL && ReadTitleId(rest, &folderTitleId) && folderTitleId == titleId)
        return true;
    rest = Inside(path, "/yotafiles");
    return rest != NULL && rest[0] != 0;
}

bool    GuardRules_ShouldAsk(u32 level, u32 op, const char *path, u64 titleId, const char *ownPath)
{
    u32 kind = op & GUARD_OP_MASK;

    if (level == GUARD_LEVEL_OFF)
        return false;
    if (kind >= GUARD_OP_NAND)
        return true;
    if ((op & GUARD_FLAG_CANDIDATE) && GuardRules_IsImportant(path, titleId, ownPath))
        return true;
    if (!(op & GUARD_FLAG_SD))
        return false;
    return level >= GUARD_LEVEL_ALL || (level == GUARD_LEVEL_DELETE && kind != GUARD_OP_WRITE && !IsOwnFolder(path, titleId));
}
