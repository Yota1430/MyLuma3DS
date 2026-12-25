#pragma once

#include <3ds/types.h>
#include "MyThread.h"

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

bool    GuardRules_ShouldAsk(u32 level, u32 op, const char *path, u64 titleId, const char *ownPath);
bool    GuardRules_IsImportant(const char *path, u64 titleId, const char *ownPath);

void        PluginGuard__Init(void);
MyThread   *PluginGuard__CreateThread(void);
void        PluginGuard__Start(void);
void        PluginGuard__Stop(void);
bool        PluginGuard__IsAsking(void);
u32         PluginGuard__GetAskCount(void);
bool        PluginGuard__IsRefused(const char *path);
void        PluginGuard__MenuCallback(void);
void        PluginGuard__UpdateMenu(void);
