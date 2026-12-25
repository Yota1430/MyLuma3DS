#include <3ds.h>
#include <string.h>
#include "draw.h"
#include "fmt.h"
#include "lang.h"
#include "menu.h"
#include "minisoc.h"
#include "menus/screen_stream_menu.h"
#include "qr.h"
#include "screen_stream.h"
#include "utils.h"

#define QR_SCALE    4
#define QR_MARGIN   4
#define QR_AREA     ((QR_SIZE + 2 * QR_MARGIN) * QR_SCALE)
#define QR_LEFT     (SCREEN_BOT_WIDTH - 10 - QR_AREA)
#define QR_TOP      58

Menu screenStreamMenu =
{
    "Screen streaming to PC",
    {
        { "Start streaming", METHOD, .method = &ScreenStreamMenu_StartStop },
        { "Quality: [Medium]", METHOD, .method = &ScreenStreamMenu_ChangeQuality },
        { "Show the address", METHOD, .method = &ScreenStreamMenu_ShowAddress, .visibility = &ScreenStreamMenu_IsRunning },
        {},
    }
};

bool    ScreenStreamMenu_IsRunning(void)
{
    return ScreenStream_IsRunning();
}

void    ScreenStreamMenu_Update(void)
{
    static const char *const qualities[STREAM_QUALITY_COUNT] =
    {
        "Quality: [Low (faster)]",
        "Quality: [Medium]",
        "Quality: [High (slower)]",
    };

    screenStreamMenu.items[0].title = ScreenStream_IsRunning() ? "Stop streaming" : "Start streaming";
    screenStreamMenu.items[1].title = qualities[ScreenStream_GetQuality()];
}

void    ScreenStreamMenu_ChangeQuality(void)
{
    ScreenStream_SetQuality(ScreenStream_GetQuality() + 1);
    ScreenStreamMenu_Update();
}

static void     ClearScreen(void)
{
    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();
}

static void     ShowMessage(const char *message, Result res)
{
    ClearScreen();
    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Screen streaming to PC");
        Draw_DrawFormattedString(10, 30, COLOR_WHITE, message, (u32)res);
        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while (!(waitInput() & KEY_B) && !menuShouldExit);
}

static void     DrawQrCode(const char *url)
{
    static QrCode   qr;
    static char     madeFor[QR_MAX_LENGTH + 1];

    if (strcmp(madeFor, url) != 0)
    {
        if (!Qr_Make(&qr, url))
            return;
        strcpy(madeFor, url);
    }
    for (u32 y = 0; y < QR_SIZE + 2 * QR_MARGIN; ++y)
        for (u32 x = 0; x < QR_SIZE + 2 * QR_MARGIN; ++x)
        {
            u32 row = y - QR_MARGIN;
            u32 column = x - QR_MARGIN;
            bool isDark = row < QR_SIZE && column < QR_SIZE && qr.dark[row][column];

            Draw_FillRect(QR_LEFT + x * QR_SCALE, QR_TOP + y * QR_SCALE, QR_SCALE, QR_SCALE, isDark ? COLOR_BLACK : COLOR_WHITE);
        }
}

void    ScreenStreamMenu_ShowAddress(void)
{
    ClearScreen();
    do
    {
        u32 address = (u32)socGethostid();
        u8 *bytes = (u8 *)&address;
        bool isReady = StreamHttp_IsReady() && address != 0 && address != 0xFFFFFFFF;
        char url[QR_MAX_LENGTH + 1] = "";

        if (isReady)
            sprintf(url, "http://%hhu.%hhu.%hhu.%hhu:%u/", bytes[0], bytes[1], bytes[2], bytes[3], SCREEN_STREAM_PORT);
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Screen streaming to PC");
        Draw_DrawFormattedString(10, 27, COLOR_WHITE, "%-48s",
            T(isReady ? "Open this in a browser on the same Wi-Fi:" : "Waiting for the Wi-Fi connection..."));
        Draw_DrawFormattedString(10, 40, COLOR_GREEN, "%-40s", url);
        if (isReady)
            DrawQrCode(url);
        else
            Draw_FillRect(QR_LEFT, QR_TOP, QR_AREA, QR_AREA, COLOR_BLACK);
        Draw_DrawString(10, QR_TOP, COLOR_WHITE,
            "PC: type the address.\nPhone: scan the code.\n\n"
            "Click or tap the page\nto switch between both\nscreens, top, bottom.\n\n"
            "Anyone on this Wi-Fi\ncan see the screens.\nStop it on a public\nWi-Fi.\n\n"
            "Sleep mode is off\nwhile streaming.");
        Draw_DrawString(10, 220, COLOR_WHITE, "B: Back");
        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while (!(waitInputWithTimeout(500) & KEY_B) && !menuShouldExit);
}

void    ScreenStreamMenu_StartStop(void)
{
    Result res;

    if (ScreenStream_IsRunning())
    {
        res = ScreenStream_Stop(5 * 1000 * 1000 * 1000LL);
        if (res != 0)
            ShowMessage("Failed to stop (0x%08lx).", res);
    }
    else if (!isServiceUsable("soc:U"))
        ShowMessage("The system has not finished loading yet.", 0);
    else
    {
        res = ScreenStream_Start();
        if (R_FAILED(res))
            ShowMessage("Failed to start (0x%08lx).", res);
        else
            ScreenStreamMenu_ShowAddress();
    }
    ScreenStreamMenu_Update();
}
