#include <3ds.h>
#include <string.h>
#include <stdio.h>
#include "plugin.h"
#include "menu.h"
#include "draw.h"
#include "ifile.h"
#include "lang.h"

#define WATCHDOG_MIN_TIMEOUT_SEC    5
#define WATCHDOG_MAX_TIMEOUT_SEC    600
#define WATCHDOG_TICK_GAP_MS        1000
#define WATCHDOG_MAX_THREADS        32

#define PLUGIN_REGION_START         0x07000000
#define PLUGIN_REGION_END           0x08000000

static const char  *g_reportPath = "/luma/plugins/freeze_report.txt";

static vu32 g_timeoutMs;
static vu32 g_lastBeatMs;
static vu32 g_beatCount;
static u32  g_lastTickMs;
static u32  g_lastStatus;
static bool g_reported;
static u32  g_reportedBeat;

typedef struct
{
    u32     id;
    u32     pc;
    u32     lr;
    u32     sp;
    u32     cpsr;
}   FrozenThread;

#define WATCHDOG_NOTE_SIZE          1024

static FrozenThread g_threads[WATCHDOG_MAX_THREADS];
static char         g_note[WATCHDOG_NOTE_SIZE];
static char         g_report[256 + WATCHDOG_NOTE_SIZE + 96 * WATCHDOG_MAX_THREADS];

static inline u32   NowMs(void)
{
    return (u32)(svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000));
}

static inline bool  IsPluginAddress(u32 addr)
{
    return addr >= PLUGIN_REGION_START && addr < PLUGIN_REGION_END;
}

Result  PluginWatchdog__Heartbeat(u32 timeoutSec)
{
    if (timeoutSec == 0)
    {
        g_timeoutMs = 0;
        return 0;
    }

    if (timeoutSec < WATCHDOG_MIN_TIMEOUT_SEC)
        timeoutSec = WATCHDOG_MIN_TIMEOUT_SEC;
    if (timeoutSec > WATCHDOG_MAX_TIMEOUT_SEC)
        timeoutSec = WATCHDOG_MAX_TIMEOUT_SEC;

    g_lastBeatMs = NowMs();
    g_timeoutMs = timeoutSec * 1000;
    ++g_beatCount;
    return 0;
}

Result  PluginWatchdog__SetNote(const char *text, u32 size)
{
    u32 len = 0;

    if (text == NULL)
        size = 0;
    if (size > WATCHDOG_NOTE_SIZE - 1)
        size = WATCHDOG_NOTE_SIZE - 1;

    for (; len < size && text[len] != 0; ++len)
        g_note[len] = (text[len] == '\r' || text[len] == '\n') ? ' ' : text[len];
    g_note[len] = 0;
    return 0;
}

void    PluginWatchdog__Reset(void)
{
    g_timeoutMs = 0;
    g_reported = false;
    g_note[0] = 0;
}

static u32  ReadThreads(Handle process)
{
    Handle  debug = 0;
    u32     pid = 0;
    u32     count = 0;

    if (R_FAILED(svcGetProcessId(&pid, process)) || R_FAILED(svcDebugActiveProcess(&debug, pid)))
        return 0;

    while (svcWaitSynchronization(debug, 100 * 1000 * 1000LL) == 0)
    {
        DebugEventInfo info;

        if (R_FAILED(svcGetProcessDebugEvent(&info, debug)))
            break;

        if (info.type == DBGEVENT_ATTACH_THREAD && count < WATCHDOG_MAX_THREADS)
        {
            ThreadContext ctx;

            if (R_SUCCEEDED(svcGetDebugThreadContext(&ctx, debug, info.thread_id, THREADCONTEXT_CONTROL_CPU_REGS)))
            {
                FrozenThread *t = &g_threads[count++];

                t->id = info.thread_id;
                t->pc = ctx.cpu_registers.pc;
                t->lr = ctx.cpu_registers.lr;
                t->sp = ctx.cpu_registers.sp;
                t->cpsr = ctx.cpu_registers.cpsr;
            }
        }

        if (info.flags & 1)
            svcContinueDebugEvent(debug, 0);
    }

    svcCloseHandle(debug);
    return count;
}

static void WriteReport(PluginLoaderContext *ctx, u32 seconds)
{
    char   *buf = g_report;
    u32     size = sizeof(g_report);
    u32     n = 0;
    u64     tid = 0;
    u32     count = ReadThreads(ctx->target);
    IFile   file;
    u64     total = 0;

    svcGetProcessInfo((s64 *)&tid, ctx->target, 0x10001);

    n += snprintf(buf + n, size - n, "Luma3DS plugin freeze report v1\r\ntitle=%016llX\r\nplugin=%s\r\nseconds=%lu\r\n",
                  tid, ctx->pluginPath ? ctx->pluginPath : "", seconds);

    if (g_note[0])
        n += snprintf(buf + n, size - n, "note=%s\r\n", g_note);

    if (count == 0)
        n += snprintf(buf + n, size - n, "threads=unavailable\r\n");
    else
    {
        FrozenThread *summary = &g_threads[0];

        for (u32 i = 0; i < count; ++i)
        {
            if (IsPluginAddress(g_threads[i].pc))
            {
                summary = &g_threads[i];
                break;
            }
        }

        n += snprintf(buf + n, size - n, "summary thread=%lu pc=%08lX lr=%08lX sp=%08lX\r\n",
                      summary->id, summary->pc, summary->lr, summary->sp);

        for (u32 i = 0; i < count && n < size; ++i)
        {
            FrozenThread *t = &g_threads[i];

            n += snprintf(buf + n, size - n, "thread=%lu pc=%08lX lr=%08lX sp=%08lX cpsr=%08lX %s\r\n",
                          t->id, t->pc, t->lr, t->sp, t->cpsr, IsPluginAddress(t->pc) ? "plugin" : "game");
        }
    }

    if (n > size - 1)
        n = size - 1;

    if (R_FAILED(IFile_Open(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, g_reportPath),
                            FS_OPEN_CREATE | FS_OPEN_WRITE)))
        return;

    IFile_SetSize(&file, n);
    IFile_Write(&file, &total, buf, n, FS_WRITE_FLUSH);
    IFile_Close(&file);
}

static void ShowFreezeScreen(u32 seconds)
{
    char    line[64];

    menuEnter();

    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Plugin watchdog");
        sprintf(line, T("The plugin has not responded for %lu s."), seconds);
        Draw_DrawString(10, 30, COLOR_WHITE, line);
        Draw_DrawString(10, 40, COLOR_WHITE, "The game seems to be frozen.");
        Draw_DrawString(10, 60, COLOR_WHITE, "A report was saved. The plugin will\nask you to send it on the next start.");
        Draw_DrawString(10, 100, COLOR_WHITE, "Press A to reboot.\nPress B to keep waiting.");
        Draw_FlushFramebuffer();
        Draw_Unlock();

        u32 pressed = waitInputWithTimeout(1000);

        if (pressed & KEY_A)
        {
            menuLeave();
            APT_HardwareResetAsync();
            return;
        }
        if (pressed & KEY_B)
            break;
    }
    while (!menuShouldExit && !preTerminationRequested);

    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();
    menuLeave();
}

void    PluginWatchdog__Tick(void)
{
    PluginLoaderContext *ctx = &PluginLoaderCtx;
    u32     now = NowMs();
    u32     status = PLG__GetConfigMemoryStatus();
    bool    wasBusy = now - g_lastTickMs > WATCHDOG_TICK_GAP_MS;
    u32     timeout = g_timeoutMs;

    g_lastTickMs = now;

    if (timeout == 0 || ctx->target == 0)
        return;

    if (wasBusy || status != PLG_CFG_RUNNING || status != g_lastStatus || menuIsActive()
        || ctx->pluginIsSwapped || ctx->pluginIsHome)
    {
        g_lastStatus = status;
        g_lastBeatMs = now;
        return;
    }

    if (g_reported)
    {
        if (g_beatCount == g_reportedBeat)
            return;
        g_reported = false;
    }

    if (now - g_lastBeatMs < timeout)
        return;

    u32 seconds = (now - g_lastBeatMs) / 1000;

    g_reported = true;
    g_reportedBeat = g_beatCount;

    WriteReport(ctx, seconds);
    ShowFreezeScreen(seconds);

    g_lastTickMs = NowMs();
    g_lastBeatMs = g_lastTickMs;
}
