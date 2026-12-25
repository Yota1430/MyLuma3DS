#include <3ds.h>
#include <stdio.h>
#include <string.h>
#include "plugin.h"
#include "plugin/plugin_guard.h"
#include "menu.h"
#include "menus.h"
#include "draw.h"
#include "yota_data.h"
#include "lang.h"

#define GUARD_MAX_ANSWERS       128
#define GUARD_IGNORE_INPUT_NS   (1000 * 1000 * 1000LL)
#define GUARD_LINE_LENGTH       48

#define KERNELSETSTATE_GUARD    0x10009

typedef enum
{
    GUARD_ASK = 0,
    GUARD_ALLOW_ALL,
    GUARD_BLOCK_ALL,
}   GuardMode;

static MyThread     g_thread;
static u8 CTR_ALIGN(8) g_threadStack[0x2000];
static Handle       g_serverSession;

static bool         g_isReady;
static Result       g_initResult;
static u32          g_level = GUARD_LEVEL_IMPORTANT;
static vu32         g_isAsking;
static vu32         g_askCount;
static u64          g_titleId;

static u32          g_mode;
static u32          g_answerCount;
static struct
{
    u32     hash;
    bool    isAllowed;
}   g_answers[GUARD_MAX_ANSWERS];

static u32      Hash(const char *text)
{
    u32 hash = 0x811C9DC5;

    for (; *text != 0; ++text)
        hash = (hash ^ (u8)*text) * 0x01000193;
    return hash;
}

static void     DrawRequest(u32 op, const char *path)
{
    static const char *const ops[] =
    {
        "Write to this file:",
        "Delete this file:",
        "Delete this folder:",
        "Rename or move this:",
        "Replace this:",
        "Open the system memory (NAND) for writing.",
        "Erase the whole SD card.",
        "Erase data in the system memory (NAND).",
    };
    char    line[GUARD_LINE_LENGTH + 1];
    u32     posY = 70;

    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_DrawString(10, 10, COLOR_TITLE, "Plugin guard");
    Draw_DrawString(10, 30, COLOR_WHITE, "The plugin wants to do this:");
    Draw_DrawString(10, 50, COLOR_RED, op < sizeof(ops) / sizeof(ops[0]) ? ops[op] : "Unknown operation");

    for (u32 length = strlen(path); length != 0; posY += SPACING_Y)
    {
        u32 count = length < GUARD_LINE_LENGTH ? length : GUARD_LINE_LENGTH;

        memcpy(line, path, count);
        line[count] = 0;
        Draw_DrawString(10, posY, COLOR_WHITE, line);
        path += count;
        length -= count;
    }

    Draw_DrawString(10, 140, COLOR_WHITE, "Block it if you don't know why.");
    Draw_DrawString(10, 165, COLOR_WHITE, "A: Allow             B: Block\nY: Allow everything  X: Block everything");
    Draw_DrawString(10, 200, COLOR_WHITE, "The answer is kept until the game is closed.");
    Draw_FlushFramebuffer();
    Draw_Unlock();
}

static u32      AskUser(u32 op, const char *path)
{
    u32 answer = 0;

    while (answer == 0)
    {
        while (menuShouldExit || menuIsActive() || !isHidInitialized)
        {
            if (preTerminationRequested)
                return KEY_B;
            svcSleepThread(100 * 1000 * 1000LL);
        }

        g_isAsking = true;
        ++g_askCount;
        menuEnter();
        if (menuIsActive())
        {
            DrawRequest(op, path);
            svcSleepThread(GUARD_IGNORE_INPUT_NS);

            while (answer == 0 && !menuShouldExit && menuIsActive())
            {
                u32 keys = waitComboWithTimeout(1000);

                if (keys == KEY_A || keys == KEY_B || keys == KEY_X || keys == KEY_Y)
                    answer = keys;
            }

            if (menuIsActive())
                menuLeave();
        }
        g_isAsking = false;

        if (answer == 0)
            svcSleepThread(100 * 1000 * 1000LL);
    }
    return answer;
}

static bool     IsAllowed(u32 op, u32 textHash, const char *path)
{
    if (!GuardRules_ShouldAsk(g_level, op, path, g_titleId, PluginLoaderCtx.pluginPath))
        return true;

    op &= GUARD_OP_MASK;

    if (g_mode != GUARD_ASK)
        return g_mode == GUARD_ALLOW_ALL;

    u32 hash = op < GUARD_OP_NAND ? Hash(path) ^ textHash : op;

    for (u32 i = 0; i < g_answerCount; ++i)
    {
        if (g_answers[i].hash == hash)
            return g_answers[i].isAllowed;
    }

    u32     answer = AskUser(op, path);
    bool    isAllowed = answer == KEY_A || answer == KEY_Y;

    if (answer == KEY_X || answer == KEY_Y)
        g_mode = isAllowed ? GUARD_ALLOW_ALL : GUARD_BLOCK_ALL;
    else if (g_answerCount < GUARD_MAX_ANSWERS)
    {
        g_answers[g_answerCount].hash = hash;
        g_answers[g_answerCount].isAllowed = isAllowed;
        ++g_answerCount;
    }
    return isAllowed;
}

static void     ThreadMain(void)
{
    u32    *cmdbuf = getThreadCommandBuffer();
    Handle  replyTarget = 0;

    for (;;)
    {
        s32 index = -1;

        if (replyTarget == 0)
            cmdbuf[0] = 0xFFFF0000;

        Result res = svcReplyAndReceive(&index, &g_serverSession, 1, replyTarget);

        replyTarget = 0;
        if (R_FAILED(res))
        {
            svcSleepThread(10 * 1000 * 1000LL);
            continue;
        }

        char    path[GUARD_PATH_SIZE];
        u32     op = cmdbuf[1], textHash = cmdbuf[2];
        bool    isValid = cmdbuf[0] == IPC_MakeHeader(1, GUARD_MSG_WORDS - 1, 0);

        memcpy(path, cmdbuf + 3, sizeof(path));
        path[sizeof(path) - 1] = 0;

        bool    isAllowed = isValid && IsAllowed(op, textHash, path);

        cmdbuf[0] = IPC_MakeHeader(1, 2, 0);
        cmdbuf[1] = 0;
        cmdbuf[2] = isAllowed;
        replyTarget = g_serverSession;
    }
}

static Result   CreateGuardSession(void)
{
    Handle  serverPort = 0, clientPort = 0, clientSession = 0;
    Result  res = svcCreatePort(&serverPort, &clientPort, NULL, 1);

    if (R_SUCCEEDED(res))
        res = svcCreateSessionToPort(&clientSession, clientPort);
    if (R_SUCCEEDED(res))
        res = svcAcceptSession(&g_serverSession, serverPort);
    if (R_SUCCEEDED(res))
        res = svcKernelSetState(KERNELSETSTATE_GUARD, 0, clientSession, 0);
    if (clientSession != 0)
        svcCloseHandle(clientSession);
    return res;
}

void    PluginGuard__Init(void)
{
    u32     setting = 0;

    if (YotaData_Read(YOTADATA_SECTION_PLUGIN_GUARD, &setting, sizeof(setting)) == sizeof(setting)
        && setting < GUARD_LEVEL_COUNT)
        g_level = setting;

    Result res = CreateGuardSession();

    g_initResult = res;
    g_isReady = R_SUCCEEDED(res);
    svcKernelSetState(KERNELSETSTATE_GUARD, 3, res, 0);
    if (g_isReady)
        svcKernelSetState(KERNELSETSTATE_GUARD, 2, g_level, 0);
}

MyThread   *PluginGuard__CreateThread(void)
{
    if (g_isReady && R_FAILED(MyThread_Create(&g_thread, ThreadMain, g_threadStack, sizeof(g_threadStack), 52, CORE_SYSTEM)))
        svcBreak(USERBREAK_PANIC);
    return &g_thread;
}

void    PluginGuard__Start(void)
{
    u32 pid = 0;

    g_mode = GUARD_ASK;
    g_answerCount = 0;
    g_titleId = 0;
    svcGetProcessInfo((s64 *)&g_titleId, PluginLoaderCtx.target, 0x10001);
    if (g_isReady)
        svcGetProcessId(&pid, PluginLoaderCtx.target);
    svcKernelSetState(KERNELSETSTATE_GUARD, 1, pid, 0);
}

void    PluginGuard__Stop(void)
{
    svcKernelSetState(KERNELSETSTATE_GUARD, 1, 0, 0);
}

bool    PluginGuard__IsAsking(void)
{
    return g_isAsking;
}

u32     PluginGuard__GetAskCount(void)
{
    return g_askCount;
}

bool    PluginGuard__IsRefused(const char *path)
{
    char    lower[256];
    u32     i;

    if (g_level == GUARD_LEVEL_OFF || path == NULL || path[0] == 0)
        return false;

    for (i = 0; i < sizeof(lower) - 1 && path[i] != 0; ++i)
        lower[i] = path[i] >= 'A' && path[i] <= 'Z' ? path[i] + ('a' - 'A') : path[i];
    lower[i] = 0;

    if (lower[0] != '/' || strstr(lower, "//") != NULL || strstr(lower, "/./") != NULL || strstr(lower, "..") != NULL
        || strchr(lower, '\\') != NULL)
        return true;

    static const char *const others[] = { "/boot.firm", "/boot9strap", "/gm9", "/nintendo 3ds" };

    for (i = 0; i < sizeof(others) / sizeof(others[0]); ++i)
    {
        if (strncmp(lower, others[i], strlen(others[i])) == 0)
            return true;
    }
    return strncmp(lower, "/luma/", 6) == 0 && GuardRules_IsImportant(lower, g_titleId, PluginLoaderCtx.pluginPath);
}

void    PluginGuard__MenuCallback(void)
{
    g_level = (g_level + 1) % GUARD_LEVEL_COUNT;
    YotaData_Write(YOTADATA_SECTION_PLUGIN_GUARD, &g_level, sizeof(g_level));
    if (g_isReady)
        svcKernelSetState(KERNELSETSTATE_GUARD, 2, g_level, 0);
    PluginGuard__UpdateMenu();
}

void    PluginGuard__UpdateMenu(void)
{
    static const char *const titles[GUARD_LEVEL_COUNT] =
    {
        "Plugin guard: [Off]",
        "Plugin guard: [1: Important files]",
        "Plugin guard: [2: 1 + Any deletion]",
        "Plugin guard: [3: Whole SD card]",
    };

    static char error[96];

    if (!g_isReady)
        sprintf(error, T("Plugin guard: [Not working %08lx]"), g_initResult);

    for (MenuItem *item = rosalinaMenu.items; item->action_type != MENU_END; ++item)
    {
        if (item->action_type == METHOD && item->method == PluginGuard__MenuCallback)
        {
            item->title = g_isReady ? titles[g_level] : error;
            break;
        }
    }
}
