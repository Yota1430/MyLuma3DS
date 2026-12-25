#include <3ds.h>
#include <string.h>
#include "MyThread.h"
#include "csvc.h"
#include "draw.h"
#include "fmt.h"
#include "fork_revision.h"
#include "lang.h"
#include "luma_update.h"
#include "menu.h"
#include "menus/luma_update_menu.h"
#include "minisoc.h"
#include "update_check.h"
#include "utils.h"

#define WORK_ADDRESS        0x0E200000
#define KEEP_FREE_SIZE      0x40000
#define THREAD_STACK        0x5000

typedef struct UpdaterMemory
{
    u8              stack[THREAD_STACK];
    LumaUpdateWork  work;
} UpdaterMemory;

#define MEMORY_SIZE         ((sizeof(UpdaterMemory) + 0xFFF) & ~0xFFFu)

static UpdaterMemory       *g_memory;
static MyThread             g_thread;
static LumaUpdateError      (*g_task)(LumaUpdateWork *work);
static LumaUpdateError      g_error;
static vu32                 g_isDone;
static char                 g_installedTag[LUMA_TAG_SIZE];

static void     ThreadMain(void)
{
    g_error = g_task(&g_memory->work);
    __dmb();
    g_isDone = 1;
}

static void     ClearScreen(void)
{
    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();
}

static u32      ShowPage(const char *text, u32 color, u32 keys)
{
    u32 pressed;

    ClearScreen();
    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Update MyLuma3DS");
        Draw_DrawString(10, 30, color, text);
        Draw_FlushFramebuffer();
        Draw_Unlock();
        pressed = waitInputWithTimeout(1000);
    }
    while ((pressed & keys) == 0 && !menuShouldExit);
    return menuShouldExit ? 0 : pressed & keys;
}

static void     DrawProgress(void)
{
    LumaUpdateWork *work = &g_memory->work;
    u32             total = work->total;
    char            text[64];

    if (work->cancel && work->step != LUMA_STEP_REPLACING)
        strcpy(text, T("Canceling..."));
    else if (work->step == LUMA_STEP_CONNECTING)
        strcpy(text, T("Connecting to GitHub..."));
    else if (work->step == LUMA_STEP_DOWNLOADING)
        sprintf(text, T("Downloading... %lu / %lu KB"), work->received / 1024, total / 1024);
    else if (work->step == LUMA_STEP_CHECKING)
        strcpy(text, T("Checking the file..."));
    else
        strcpy(text, T("Replacing boot.firm..."));

    Draw_Lock();
    Draw_DrawString(10, 10, COLOR_TITLE, "Update MyLuma3DS");
    Draw_DrawFormattedString(10, 30, COLOR_WHITE, "%-48s", text);
    Draw_DrawFormattedString(10, 60, COLOR_WHITE, "%-48s",
        T(work->step == LUMA_STEP_REPLACING ? "Do not turn the power off." : "B: Cancel"));
    Draw_FlushFramebuffer();
    Draw_Unlock();
}

static LumaUpdateError  RunTask(LumaUpdateError (*task)(LumaUpdateWork *work))
{
    LumaUpdateWork *work = &g_memory->work;
    Result          res;

    g_task = task;
    g_isDone = 0;
    work->cancel = false;
    work->step = LUMA_STEP_CONNECTING;
    ClearScreen();

    res = MyThread_Create(&g_thread, ThreadMain, g_memory->stack, THREAD_STACK, 0x3A, CORE_SYSTEM);
    if (R_FAILED(res))
    {
        work->sdResult = res;
        return LUMA_UPDATE_SD;
    }
    while (!g_isDone)
    {
        if (menuShouldExit)
            svcSleepThread(50 * 1000 * 1000LL);
        else
            DrawProgress();
        if ((waitInputWithTimeout(100) & KEY_B) != 0 || menuShouldExit)
            work->cancel = true;
    }
    MyThread_Join(&g_thread, -1LL);
    return g_error;
}

static const char   *GetHttpsText(HttpsError error)
{
    switch (error)
    {
        case HTTPS_NO_NETWORK:
            return "Not connected to the Internet.";
        case HTTPS_NO_HOST:
            return "The server was not found.";
        case HTTPS_NO_CONNECTION:
            return "Could not connect to the server.";
        case HTTPS_BAD_CERTIFICATE:
            return "The server could not be verified.";
        case HTTPS_TIMEOUT:
            return "The server did not reply.";
        case HTTPS_DISCONNECTED:
            return "The connection was lost.";
        case HTTPS_BAD_URL:
        case HTTPS_BAD_RESPONSE:
            return "The server sent an unexpected reply.";
        default:
            return "A secure connection could not be made.";
    }
}

static void     ShowError(LumaUpdateError error)
{
    const LumaUpdateWork   *work = &g_memory->work;
    char                    text[320];

    if (error == LUMA_UPDATE_CANCELED)
        return;
    switch (error)
    {
        case LUMA_UPDATE_NETWORK:
            sprintf(text, "%s (%d, %d)", T(GetHttpsText(work->httpsError)), (int)work->httpsError, work->response.tlsError);
            break;
        case LUMA_UPDATE_NO_RELEASE:
            strcpy(text, T("No release was found."));
            break;
        case LUMA_UPDATE_BAD_REPLY:
            sprintf(text, T("The server sent an unexpected reply.\n(HTTP %lu)"), work->response.status);
            break;
        case LUMA_UPDATE_BAD_FILE:
            strcpy(text, T("The downloaded file is damaged."));
            break;
        case LUMA_UPDATE_NOT_REPLACED:
            sprintf(text, T("boot.firm could not be replaced. (0x%08lx)"), (u32)work->sdResult);
            break;
        case LUMA_UPDATE_LOST:
            strcpy(text, T("boot.firm could not be put back.\n\n"
                "Turn the power off, then rename\n/boot.firm.old on the SD card to\nboot.firm on a PC.\n\nB: Back"));
            ShowPage(text, COLOR_RED, KEY_B);
            return;
        default:
            sprintf(text, T("The SD card could not be written. (0x%08lx)"), (u32)work->sdResult);
            break;
    }
    strcat(text, T("\n\nboot.firm was not changed.\n\nB: Back"));
    ShowPage(text, COLOR_WHITE, KEY_B);
}

static bool     AskReboot(void)
{
    char text[256];

    sprintf(text, T("%s was installed.\n\nIt is used after a reboot.\nUnsaved game progress is lost.\n\nA: Reboot now\nB: Later"), g_installedTag);
    return (ShowPage(text, COLOR_WHITE, KEY_A | KEY_B) & KEY_A) != 0;
}

static void     RunUpdate(void)
{
    LumaUpdateWork *work = &g_memory->work;
    const char     *current = forkRevision[0] != 0 ? forkRevision : T("(unknown)");
    LumaUpdateError error = RunTask(LumaUpdate_Check);
    char            text[320];

    if (error != LUMA_UPDATE_OK)
    {
        ShowError(error);
        return;
    }
    UpdateCheck_SetLatest(work->tag);
    if (!LumaUpdate_IsNewer(work->tag, forkRevision))
    {
        sprintf(text, T("Installed: %.40s\nLatest:    %s\n\nThis is the latest version.\n\nB: Back"), current, work->tag);
        ShowPage(text, COLOR_WHITE, KEY_B);
        return;
    }
    sprintf(text, T("Installed: %.40s\nLatest:    %s\n\n"
        "The current boot.firm is kept as\n/boot.firm.old.\n\n"
        "A: Update\nB: Back"), current, work->tag);
    if ((ShowPage(text, COLOR_WHITE, KEY_A | KEY_B) & KEY_A) == 0)
        return;

    error = RunTask(LumaUpdate_Install);
    if (error != LUMA_UPDATE_OK)
        ShowError(error);
    else
        strcpy(g_installedTag, work->tag);
}

static bool     StartUpdate(void)
{
    char    text[96];
    u32     tmp;
    Result  res;

    if (!isServiceUsable("soc:U") || !isServiceUsable("ps:ps"))
    {
        ShowPage("The system has not finished loading yet.\n\nB: Back", COLOR_WHITE, KEY_B);
        return false;
    }
    if (!LumaUpdate_IsBootFirmUsed())
    {
        ShowPage("Luma3DS was not started from\n/boot.firm on the SD card.\n\nB: Back", COLOR_WHITE, KEY_B);
        return false;
    }

    res = miniSocInit();
    if (R_FAILED(res))
    {
        sprintf(text, T("The network could not be started.\n(0x%08lx)\n\nB: Back"), (u32)res);
        ShowPage(text, COLOR_WHITE, KEY_B);
        return false;
    }
    res = -1;
    if ((u32)osGetMemRegionFree(MEMREGION_SYSTEM) >= MEMORY_SIZE + KEEP_FREE_SIZE)
        res = svcControlMemoryEx(&tmp, WORK_ADDRESS, 0, MEMORY_SIZE, MEMOP_ALLOC | MEMOP_REGION_SYSTEM, MEMPERM_READWRITE, true);
    if (R_FAILED(res))
    {
        miniSocExit();
        ShowPage("Not enough memory.\nTry again from the HOME Menu.\n\nB: Back", COLOR_WHITE, KEY_B);
        return false;
    }
    g_memory = (UpdaterMemory *)WORK_ADDRESS;
    memset(&g_memory->work, 0, sizeof(g_memory->work));
    return true;
}

static void     EndUpdate(void)
{
    u32 tmp;

    svcControlMemory(&tmp, (u32)g_memory, 0, MEMORY_SIZE, MEMOP_FREE, 0);
    g_memory = NULL;
    miniSocExit();
}

bool    LumaUpdateMenu_IsInstalled(void)
{
    return g_installedTag[0] != 0;
}

void    LumaUpdateMenu_Run(void)
{
    if (g_installedTag[0] == 0)
    {
        if (!StartUpdate())
            return;
        RunUpdate();
        EndUpdate();
    }
    if (g_installedTag[0] != 0 && AskReboot())
    {
        menuLeave();
        APT_HardwareResetAsync();
    }
}
