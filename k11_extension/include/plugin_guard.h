#pragma once

#include "types.h"

typedef enum
{
    GUARD_OP_WRITE = 0,
    GUARD_OP_DELETE_FILE,
    GUARD_OP_DELETE_DIR,
    GUARD_OP_MOVE_FROM,
    GUARD_OP_MOVE_TO,
    GUARD_OP_NAND,
    GUARD_OP_WIPE_SD,
    GUARD_OP_WIPE_NAND,
}   GuardOp;

#define GUARD_OP_MASK       0xFF
#define GUARD_FLAG_SD       0x100
#define GUARD_FLAG_CANDIDATE 0x200

typedef enum
{
    GUARD_LEVEL_OFF = 0,
    GUARD_LEVEL_IMPORTANT,
    GUARD_LEVEL_DELETE,
    GUARD_LEVEL_ALL,
    GUARD_LEVEL_COUNT
}   GuardLevel;

#define GUARD_MSG_WORDS     48
#define GUARD_PATH_SIZE     ((GUARD_MSG_WORDS - 3) * 4)

typedef bool (*GuardCopyFunc)(void *dst, const void *src, u32 len);

bool    GuardPath_Normalize(char out[GUARD_PATH_SIZE], u32 *hash, GuardCopyFunc copy, const void *src, u32 size, bool isUtf16);
bool    GuardPath_IsCandidate(const char *path);

typedef enum
{
    GUARD_STAT_INIT_RESULT = 0,
    GUARD_STAT_HAS_SESSION,
    GUARD_STAT_IS_WATCHED,
    GUARD_STAT_LEVEL,
    GUARD_STAT_COMMANDS,
    GUARD_STAT_FS_COMMANDS,
    GUARD_STAT_SD_ARCHIVES,
    GUARD_STAT_ASKED,
    GUARD_STAT_DENIED,
    GUARD_STAT_COUNT
}   GuardStat;

#define GUARD_STAT_SYSTEM_INFO  0x500

extern u32  pluginGuardPid;
extern u32  pluginGuardStats[GUARD_STAT_COUNT];
u32     PluginGuard_GetStat(u32 index);
Result  PluginGuard_SetSession(Handle clientSession);
bool    PluginGuard_IsCommand(u32 header);
extern u32  pluginGuardLevel;
void    PluginGuard_SetProcess(u32 pid);
bool    PluginGuard_Handle(Result *res, Handle handle, u32 *cmdbuf);
