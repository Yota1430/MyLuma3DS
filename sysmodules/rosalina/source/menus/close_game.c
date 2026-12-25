#include <3ds.h>
#include "menu.h"
#include "draw.h"
#include "pmdbgext.h"
#include "menus/close_game.h"

#define CLOSE_TIMEOUT_NS    (3 * 1000 * 1000 * 1000LL)

static u32  g_pidToClose;

bool    CloseGame_Show(void)
{
    FS_ProgramInfo  programInfo;
    u32             pid = 0, launchFlags = 0;
    bool            isRunning = R_SUCCEEDED(PMDBG_GetCurrentAppInfo(&programInfo, &pid, &launchFlags));

    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Close the game");
        if (isRunning)
        {
            Draw_DrawFormattedString(10, 30, COLOR_WHITE, "Title ID: %016llX", programInfo.programId);
            Draw_DrawString(10, 50, COLOR_RED, "Unsaved progress will be lost.");
            Draw_DrawString(10, 70, COLOR_WHITE, "It may take up to 15 seconds.");
            Draw_DrawString(10, 90, COLOR_WHITE, "Press A to close the game.\nPress B to go back.");
        }
        else
            Draw_DrawString(10, 30, COLOR_WHITE, "No game is running.\nPress B to go back.");
        Draw_FlushFramebuffer();
        Draw_Unlock();

        u32 pressed = waitInputWithTimeout(1000);

        if ((pressed & KEY_A) && isRunning)
        {
            g_pidToClose = pid;
            menuRequestClose();
            return true;
        }
        if (pressed & KEY_B)
            return false;
    }
    while (!menuShouldExit);

    return false;
}

void    CloseGame_Tick(void)
{
    FS_ProgramInfo  programInfo;
    u32             pid = 0, launchFlags = 0;
    u32             target = g_pidToClose;

    if (target == 0)
        return;

    g_pidToClose = 0;
    if (R_SUCCEEDED(PMDBG_GetCurrentAppInfo(&programInfo, &pid, &launchFlags)) && pid == target)
        PMAPP_TerminateProcess(target, CLOSE_TIMEOUT_NS);
}
