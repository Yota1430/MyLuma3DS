#pragma once

#include <3ds/types.h>
#include "MyThread.h"
#include "plgldr.h"
#include "utils.h"

void        PluginLoader__Init(void);
bool        PluginLoader__IsEnabled(void);
void        PluginLoader__MenuCallback(void);
void        PluginLoader__UpdateMenu(void);
void        PluginLoader__HandleKernelEvent(u32 notifId);
void        PluginLoader__HandleCommands(void *ctx);

void    PluginLoader__Error(const char *message, Result res);

Result     MemoryBlock__SetSize(u32 size);
Result     MemoryBlock__IsReady(void);
Result     MemoryBlock__Free(void);
Result     MemoryBlock__ToSwapFile(void);
Result     MemoryBlock__FromSwapFile(void);
Result     MemoryBlock__MountInProcess(void);
Result     MemoryBlock__UnmountFromProcess(void);
Result     MemoryBlock__SetSwapSettings(u32* func, bool isDec, u32* params);
void       MemoryBlock__ResetSwapSettings(void);
PluginHeader* MemoryBlock__GetMappedPluginHeader();

extern u32  g_loadSaveSwapArgs[0x4];
extern u32  g_loadExeArgs[0x4];
extern char g_swapFileName[256];
extern u32  g_memBlockSize;

u32         saveSwapFunc(void* startAddr, void* endAddr, void* args);
u32         loadSwapFunc(void* startAddr, void* endAddr, void* args);
u32		    loadExeFunc(void* startAddr, void* endAddr, void* args);

bool     TryToLoadPlugin(Handle process, bool isHomebrew);

#define PLGLDR_EXT_MAGIC            (0x584D4C59)
#define PLGLDR_EXT_VERSION          (1)
#define PLGLDR_EXT_FEAT_PENDING_UPD (1u << 0)
#define PLGLDR_EXT_FEAT_LAST_SELECT (1u << 1)
#define PLGLDR_EXT_FEAT_WATCHDOG    (1u << 2)
#define PLGLDR_EXT_FEAT_WD_NOTE     (1u << 3)
#define PLGLDR_EXT_FEAT_FORK_REV    (1u << 4)
#define PLGLDR_EXT_FEAT_ANY_TITLE   (1u << 5)
#define PLGLDR_EXT_FEAT_SAFE_START  (1u << 6)
#define PLGLDR_EXT_FEAT_KEEP_PREV   (1u << 7)
#define PLGLDR_EXT_FEAT_LEGACY_3GX  (1u << 8)
#define PLGLDR_EXT_FEAT_MADE_FOR    (1u << 9)
#define PLGLDR_EXT_FEAT_GUARD       (1u << 10)
#define PLGLDR_EXT_FEATURES         (PLGLDR_EXT_FEAT_PENDING_UPD | PLGLDR_EXT_FEAT_LAST_SELECT | PLGLDR_EXT_FEAT_WATCHDOG | PLGLDR_EXT_FEAT_WD_NOTE | PLGLDR_EXT_FEAT_FORK_REV | PLGLDR_EXT_FEAT_ANY_TITLE \
                                     | PLGLDR_EXT_FEAT_SAFE_START | PLGLDR_EXT_FEAT_KEEP_PREV | PLGLDR_EXT_FEAT_LEGACY_3GX | PLGLDR_EXT_FEAT_MADE_FOR | PLGLDR_EXT_FEAT_GUARD)

Result   PluginLoader__SetPendingUpdate(const char *src, const char *dst);

Result   PluginWatchdog__Heartbeat(u32 timeoutSec);
Result   PluginWatchdog__SetNote(const char *text, u32 size);
void     PluginWatchdog__Reset(void);
void     PluginWatchdog__Tick(void);

void     PluginLoader__CrashGuardTick(void);
void     PluginLoader__CrashGuardOnExit(void);
void    PLG__NotifyEvent(PLG_Event event, bool signal);
void     PLG__SetConfigMemoryStatus(u32 status);
u32      PLG__GetConfigMemoryStatus(void);
u32      PLG__GetConfigMemoryEvent(void);


typedef enum
{
    PLG_CFG_NONE = 0,
    PLG_CFG_RUNNING = 1,
    PLG_CFG_INHOME = 2,
    PLG_CFG_EXITING = 3,

    PLG_CFG_HOME_EVENT = 1 << 16,
    PLG_CFG_EXIT_EVENT = 2 << 16
}   PLG_CFG_STATUS;

typedef struct
{
    bool    isReady;
    bool    isAppRegion;
    u8 *    memblock;
}   MemoryBlock;

typedef struct
{
    Result          code;
    const char *    message;
}   Error;

typedef struct 
{
    bool            isEnabled;
    bool            pluginIsSwapped;
    bool            pluginIsHome;
    const char *    pluginPath;
    MemoryBlock     memblock;
    Error           error;
    PluginHeader    header;
    Handle          target;
    Handle          arbiter;
    Handle          kernelEvent;

    bool            useUserLoadParameters;
    PluginLoadParameters    userLoadParameters;

    s32          plgEvent;
    s32          plgReply;
    s32 *        plgEventPA;
    s32 *        plgReplyPA;
    
    bool            isExeLoadFunctionset;
    bool            isSwapFunctionset;
    u8              pluginMemoryStrategy;
    u32             exeLoadChecksum;
    u32             swapLoadChecksum;    

    bool            eventsSelfManaged;
    bool            isMemPrivate;
    bool            isLegacyPlugin;
    bool            isLegacyRawPlugin;
}   PluginLoaderContext;

extern PluginLoaderContext PluginLoaderCtx;

// Used by the custom loader command 0x101 (ControlApplicationMemoryModeOverride)
typedef struct ControlApplicationMemoryModeOverrideConfig {
    u32 query : 1; //< Only query the current configuration, do not update it.
    u32 enable_o3ds : 1; //< Enable o3ds memory mode override
    u32 enable_n3ds : 1; //< Enable n3ds memory mode override
    u32 o3ds_mode : 3; //< O3ds memory mode
    u32 n3ds_mode : 3; //< N3ds memory mode
} ControlApplicationMemoryModeOverrideConfig;