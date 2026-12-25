#include <3ds.h>
#include <string.h>
#include "MyThread.h"
#include "csvc.h"
#include "fork_revision.h"
#include "luma_update.h"
#include "menu.h"
#include "menus/luma_update_menu.h"
#include "menus/miscellaneous.h"
#include "minisoc.h"
#include "pmdbgext.h"
#include "update_check.h"
#include "utils.h"
#include "yota_data.h"

#define WORK_ADDRESS        0x0E300000
#define KEEP_FREE_SIZE      0x100000
#define THREAD_STACK        0x5000
#define MENU_ITEM           9

#define TICKS_PER_SECOND    ((u64)SYSCLOCK_ARM11)
#define START_DELAY         (20 * TICKS_PER_SECOND)
#define LOOK_INTERVAL       (10 * TICKS_PER_SECOND)
#define APP_INTERVAL        (TICKS_PER_SECOND / 2)
#define CANCEL_INTERVAL     (60 * TICKS_PER_SECOND)
#define RETRY_INTERVAL      (600 * TICKS_PER_SECOND)
#define MAX_FAILURES        3
#define MS_PER_DAY          (24 * 60 * 60 * 1000ULL)

typedef struct UpdateCheckMemory
{
    u8              stack[THREAD_STACK];
    LumaUpdateWork  work;
} UpdateCheckMemory;

typedef struct UpdateCheckData
{
    u32     isOff;
    u32     lastDay;
    char    tag[LUMA_TAG_SIZE];
} UpdateCheckData;

#define MEMORY_SIZE         ((sizeof(UpdateCheckMemory) + 0xFFF) & ~0xFFFu)

static UpdateCheckMemory   *g_memory;
static LightLock            g_lock = 1;
static MyThread             g_thread;
static LumaUpdateError      g_error;
static vu32                 g_isDone = 1;

static UpdateCheckData      g_data;
static bool                 g_isLoaded;
static u64                  g_nextLook;
static u32                  g_failures;

static u32      GetToday(void)
{
    return (u32)(osGetTime() / MS_PER_DAY);
}

static void     Load(void)
{
    if (g_isLoaded)
        return;
    if (YotaData_Read(YOTADATA_SECTION_UPDATE_CHECK, &g_data, sizeof(g_data)) != sizeof(g_data))
        memset(&g_data, 0, sizeof(g_data));
    g_data.tag[LUMA_TAG_SIZE - 1] = 0;
    g_isLoaded = true;
}

static void     Save(void)
{
    YotaData_Write(YOTADATA_SECTION_UPDATE_CHECK, &g_data, sizeof(g_data));
}

static bool     IsAppRunning(void)
{
    FS_ProgramInfo  info;
    u32             pid;
    u32             flags;

    return R_SUCCEEDED(PMDBG_GetCurrentAppInfo(&info, &pid, &flags));
}

static bool     IsWifiConnected(void)
{
    u32     wifi = 0;
    u32     status = 0;
    bool    isConnected;

    if (R_FAILED(acInit()))
        return false;
    isConnected = R_SUCCEEDED(ACU_GetWifiStatus(&wifi)) && wifi != 0 && R_SUCCEEDED(ACU_GetStatus(&status)) && status != 1;
    acExit();
    return isConnected;
}

static void     ThreadMain(void)
{
    LumaUpdateWork *work = &g_memory->work;

    g_error = LUMA_UPDATE_CANCELED;
    if (!work->cancel)
    {
        g_error = LUMA_UPDATE_NETWORK;
        if (R_SUCCEEDED(miniSocInit()))
        {
            g_error = LumaUpdate_Check(work);
            miniSocExit();
        }
    }
    __dmb();
    g_isDone = 1;
}

static void     FreeMemory(void)
{
    u32 tmp;

    LightLock_Lock(&g_lock);
    svcControlMemory(&tmp, (u32)g_memory, 0, MEMORY_SIZE, MEMOP_FREE, 0);
    g_memory = NULL;
    LightLock_Unlock(&g_lock);
}

static bool     Start(void)
{
    u32     tmp;
    Result  res;

    if ((u32)osGetMemRegionFree(MEMREGION_SYSTEM) < MEMORY_SIZE + KEEP_FREE_SIZE)
        return false;
    res = svcControlMemoryEx(&tmp, WORK_ADDRESS, 0, MEMORY_SIZE, MEMOP_ALLOC | MEMOP_REGION_SYSTEM, MEMPERM_READWRITE, true);
    if (R_FAILED(res))
        return false;

    LightLock_Lock(&g_lock);
    g_memory = (UpdateCheckMemory *)WORK_ADDRESS;
    memset(&g_memory->work, 0, sizeof(g_memory->work));
    g_isDone = 0;
    g_memory->work.cancel = menuShouldExit || preTerminationRequested;
    res = MyThread_Create(&g_thread, ThreadMain, g_memory->stack, THREAD_STACK, 0x3A, CORE_SYSTEM);
    if (R_FAILED(res))
        g_isDone = 1;
    LightLock_Unlock(&g_lock);

    if (R_FAILED(res))
        FreeMemory();
    return R_SUCCEEDED(res);
}

static void     Finish(void)
{
    MyThread_Join(&g_thread, -1LL);
    if (g_error == LUMA_UPDATE_OK)
    {
        g_failures = 0;
        UpdateCheck_SetLatest(g_memory->work.tag);
    }
    else if (g_error != LUMA_UPDATE_CANCELED)
        ++g_failures;
    g_nextLook = svcGetSystemTick() + (g_error == LUMA_UPDATE_CANCELED ? CANCEL_INTERVAL : RETRY_INTERVAL);
    FreeMemory();
}

bool    UpdateCheck_Cancel(s64 timeout)
{
    LightLock_Lock(&g_lock);
    if (g_memory != NULL)
        g_memory->work.cancel = true;
    LightLock_Unlock(&g_lock);

    for (; !g_isDone && timeout > 0; timeout -= 10 * 1000 * 1000LL)
        svcSleepThread(10 * 1000 * 1000LL);
    return g_isDone;
}

void    UpdateCheck_Tick(void)
{
    static u64  nextAppCheck;
    u64         now = svcGetSystemTick();

    if (g_memory != NULL)
    {
        if (g_isDone)
            Finish();
        else if (now >= nextAppCheck)
        {
            nextAppCheck = now + APP_INTERVAL;
            if (IsAppRunning())
                UpdateCheck_Cancel(0);
        }
        return;
    }

    if (g_nextLook == 0)
        g_nextLook = now + START_DELAY;
    if (now < g_nextLook)
        return;
    g_nextLook = now + LOOK_INTERVAL;

    Load();
    if (g_data.isOff || g_data.lastDay == GetToday() || g_failures >= MAX_FAILURES || forkRevision[0] == 0)
        return;
    if (IsAppRunning() || !isServiceUsable("soc:U") || !isServiceUsable("ps:ps") || !LumaUpdate_IsBootFirmUsed() || !IsWifiConnected())
        return;
    if (!Start())
        g_nextLook = now + CANCEL_INTERVAL;
}

void    UpdateCheck_SetLatest(const char *tag)
{
    Load();
    strcpy(g_data.tag, tag);
    g_data.lastDay = GetToday();
    Save();
}

const char *UpdateCheck_GetNewTag(void)
{
    if (!g_isLoaded || g_data.isOff || forkRevision[0] == 0 || LumaUpdateMenu_IsInstalled())
        return NULL;
    return LumaUpdate_IsNewer(g_data.tag, forkRevision) ? g_data.tag : NULL;
}

void    UpdateCheck_UpdateMenu(void)
{
    Load();
    miscellaneousMenu.items[MENU_ITEM].title = g_data.isOff ? "Check for updates daily: [Off]" : "Check for updates daily: [On]";
}

void    UpdateCheck_MenuCallback(void)
{
    Load();
    g_data.isOff = !g_data.isOff;
    if (g_data.isOff)
        UpdateCheck_Cancel(0);
    Save();
    UpdateCheck_UpdateMenu();
}
