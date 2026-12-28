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
#include "stream_pad.h"
#include "utils.h"
#include "yota_data.h"

#define QR_SCALE    4
#define QR_MARGIN   4
#define QR_AREA     ((QR_SIZE + 2 * QR_MARGIN) * QR_SCALE)
#define QR_LEFT     (SCREEN_BOT_WIDTH - 10 - QR_AREA)
#define QR_TOP      58

_Static_assert(sizeof("http://255.255.255.255:65535/?") - 1 + STREAM_PAD_CODE_SIZE <= QR_MAX_LENGTH, "The address must fit in the QR code");

static bool g_isButtonsSettingOn = true;
static bool g_isButtonsSettingLoaded;

Menu screenStreamMenu =
{
    "Screen streaming to PC",
    {
        { "Start streaming", METHOD, .method = &ScreenStreamMenu_StartStop },
        { "Quality: [Medium]", METHOD, .method = &ScreenStreamMenu_ChangeQuality },
        { "Buttons in the browser: [On]", METHOD, .method = &ScreenStreamMenu_ChangeButtons },
        { "Show the address", METHOD, .method = &ScreenStreamMenu_ShowAddress, .visibility = &ScreenStreamMenu_IsRunning },
        { "Change the code in the address", METHOD, .method = &ScreenStreamMenu_ChangeCode },
        {},
    }
};

bool    ScreenStreamMenu_IsRunning(void)
{
    return ScreenStream_IsRunning();
}

static bool     AreButtonsOn(void)
{
    if (!g_isButtonsSettingLoaded)
    {
        u32 value;

        if (YotaData_Read(YOTADATA_SECTION_STREAM_BUTTONS, &value, sizeof(value)) == sizeof(value))
            g_isButtonsSettingOn = value != 0;
        g_isButtonsSettingLoaded = true;
    }
    return ScreenStream_IsRunning() ? StreamPad_IsEnabled() : g_isButtonsSettingOn;
}

static bool     CanUseButtons(void)
{
    return !isN3DS || isServiceUsable("ir:rst");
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
    screenStreamMenu.items[2].title = AreButtonsOn() ? "Buttons in the browser: [On]" : "Buttons in the browser: [Off]";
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

static bool     ShowPage(const char *message, Result res, u32 keys)
{
    u32 pressed;

    ClearScreen();
    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Screen streaming to PC");
        Draw_DrawFormattedString(10, 30, COLOR_WHITE, message, (u32)res);
        Draw_FlushFramebuffer();
        Draw_Unlock();
        pressed = waitInput();
    }
    while (!(pressed & keys) && !menuShouldExit);
    return (pressed & KEY_A) != 0;
}

static void     ShowMessage(const char *message, Result res)
{
    ShowPage(message, res, KEY_B);
}

void    ScreenStreamMenu_ChangeButtons(void)
{
    bool    isOn = !AreButtonsOn();
    u32     value = isOn;
    Result  res = 0;

    if (ScreenStream_IsRunning())
    {
        if (isOn && !CanUseButtons())
        {
            ShowMessage("The system has not finished loading yet.", 0);
            return;
        }
        res = isOn ? StreamPad_Enable() : StreamPad_Disable();
    }
    if (!isOn || R_SUCCEEDED(res))
    {
        g_isButtonsSettingOn = isOn;
        YotaData_Write(YOTADATA_SECTION_STREAM_BUTTONS, &value, sizeof(value));
    }
    ScreenStreamMenu_Update();
    if (R_FAILED(res))
        ShowMessage("Failed to switch the buttons (0x%08lx).", res);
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

void    ScreenStreamMenu_ChangeCode(void)
{
    Result res;

    if (!ShowPage("The address used until now can no longer\nplay on this console.\n\nA: Change\nB: Back", 0, KEY_A | KEY_B) || menuShouldExit)
        return;
    res = StreamPad_ChangeCode();
    if (R_FAILED(res))
        ShowMessage("Failed to change the code (0x%08lx).", res);
    else if (StreamPad_IsEnabled())
        ScreenStreamMenu_ShowAddress();
    else
        ShowMessage("The code was changed.\n\nB: Back", 0);
}

void    ScreenStreamMenu_ShowAddress(void)
{
    ClearScreen();
    do
    {
        u32 address = (u32)socGethostid();
        u8 *bytes = (u8 *)&address;
        bool isReady = StreamHttp_IsReady() && address != 0 && address != 0xFFFFFFFF;
        bool hasButtons = StreamPad_IsEnabled();
        char url[QR_MAX_LENGTH + 1] = "";

        if (isReady)
            sprintf(url, "http://%hhu.%hhu.%hhu.%hhu:%u/%s%s", bytes[0], bytes[1], bytes[2], bytes[3], SCREEN_STREAM_PORT,
                hasButtons ? "?" : "", hasButtons ? StreamPad_GetCode() : "");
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
            hasButtons ?
            "PC: type the address.\nPhone: scan the code.\n\n"
            "Play with the buttons\non the page. Only for\nthose with the address.\n\n"
            "Anyone on this Wi-Fi\ncan see the screens.\nStop it on a public\nWi-Fi.\n\n"
            "Sleep mode is off\nwhile streaming." :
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
    Result buttonsRes = 0;

    if (ScreenStream_IsRunning())
    {
        buttonsRes = StreamPad_Disable();
        res = ScreenStream_Stop(5 * 1000 * 1000 * 1000LL);
        if (R_FAILED(buttonsRes))
            ShowMessage("Failed to switch the buttons (0x%08lx).", buttonsRes);
        if (res != 0)
            ShowMessage("Failed to stop (0x%08lx).", res);
    }
    else if (!isServiceUsable("soc:U") || (AreButtonsOn() && !CanUseButtons()))
        ShowMessage("The system has not finished loading yet.", 0);
    else
    {
        bool isOn = AreButtonsOn();

        res = ScreenStream_Start();
        if (R_FAILED(res))
            ShowMessage("Failed to start (0x%08lx).", res);
        else
        {
            if (isOn)
                buttonsRes = StreamPad_Enable();
            if (R_FAILED(buttonsRes))
                ShowMessage("Failed to switch the buttons (0x%08lx).", buttonsRes);
            ScreenStreamMenu_ShowAddress();
        }
    }
    ScreenStreamMenu_Update();
}
