/*
*   This file is part of Luma3DS
*   Copyright (C) 2016-2020 Aurora Wright, TuxSH
*
*   This program is free software: you can redistribute it and/or modify
*   it under the terms of the GNU General Public License as published by
*   the Free Software Foundation, either version 3 of the License, or
*   (at your option) any later version.
*
*   This program is distributed in the hope that it will be useful,
*   but WITHOUT ANY WARRANTY; without even the implied warranty of
*   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
*   GNU General Public License for more details.
*
*   You should have received a copy of the GNU General Public License
*   along with this program.  If not, see <http://www.gnu.org/licenses/>.
*
*   Additional Terms 7.b and 7.c of GPLv3 apply to this file:
*       * Requiring preservation of specified reasonable legal notices or
*         author attributions in that material or in the Appropriate Legal
*         Notices displayed by works containing it.
*       * Prohibiting misrepresentation of the origin of that material,
*         or requiring that modified versions of such material be marked in
*         reasonable ways as different from the original version.
*/

#include <3ds.h>
#include <3ds/os.h>
#include "menus.h"
#include "menu.h"
#include "draw.h"
#include "menus/process_list.h"
#include "menus/n3ds.h"
#include "menus/debugger.h"
#include "menus/miscellaneous.h"
#include "menus/sysconfig.h"
#include "menus/screen_filters.h"
#include "plugin.h"
#include "ifile.h"
#include "memory.h"
#include "fmt.h"
#include "fork_revision.h"
#include "process_patches.h"
#include "luma_config.h"
#include "tiny_jpeg.h"
#include "yota_data.h"

Menu rosalinaMenu = {
    "Rosalina menu",
    {
        { "Take screenshot", METHOD, .method = &RosalinaMenu_TakeScreenshot },
        { "Screenshot layout: [Separate]", METHOD, .method = &RosalinaMenu_ToggleScreenshotLayout },
        { "Screen filters...", MENU, .menu = &screenFiltersMenu },
        { "Cheats...", METHOD, .method = &RosalinaMenu_Cheats },
        { "", METHOD, .method = PluginLoader__MenuCallback},
        { "New 3DS menu...", MENU, .menu = &N3DSMenu, .visibility = &menuCheckN3ds },
        { "Process list", METHOD, .method = &RosalinaMenu_ProcessList },
        { "Debugger options...", MENU, .menu = &debuggerMenu },
        { "System configuration...", MENU, .menu = &sysconfigMenu },
        { "Miscellaneous options...", MENU, .menu = &miscellaneousMenu },
        { "Save settings", METHOD, .method = &RosalinaMenu_SaveSettings },
        { "Return To HOME Menu", METHOD, .method = &RosalinaMenu_ReturnToHomeMenu },
        { "Power off / reboot", METHOD, .method = &RosalinaMenu_PowerOffOrReboot },
        { "System info", METHOD, .method = &RosalinaMenu_ShowSystemInfo },
        { "Credits", METHOD, .method = &RosalinaMenu_ShowCredits },
        { "Debug info", METHOD, .method = &RosalinaMenu_ShowDebugInfo, .visibility = &rosalinaMenuShouldShowDebugInfo },
        {},
    }
};

bool rosalinaMenuShouldShowDebugInfo(void)
{
    // Don't show on release builds

    s64 out;
    svcGetSystemInfo(&out, 0x10000, 0x200);
    return out == 0;
}

void RosalinaMenu_SaveSettings(void)
{
    Result res = LumaConfig_SaveSettings();
    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Save settings");
        if(R_SUCCEEDED(res))
            Draw_DrawString(10, 30, COLOR_WHITE, "Operation succeeded.");
        else
            Draw_DrawFormattedString(10, 30, COLOR_WHITE, "Operation failed (0x%08lx).", res);
        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while(!(waitInput() & KEY_B) && !menuShouldExit);
}

void RosalinaMenu_PowerOffOrReboot(void)
{
    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Power Off / Reboot");
        Draw_DrawString(10, 30, COLOR_WHITE, "Press A to power off.\nPress Y to reboot.\nPress B to go back.");
        Draw_FlushFramebuffer();
        Draw_Unlock();

        u32 pressed = waitInputWithTimeout(1000);

        if(pressed & KEY_Y)
        {
            menuLeave();
            APT_HardwareResetAsync();
            return;
        }
        else if(pressed & KEY_A)
        {
            // Soft shutdown
            menuLeave();
            srvPublishToSubscriber(0x203, 0);
            return;
        }
        else if(pressed & KEY_B)
            return;
    }
    while(!menuShouldExit);
}

void RosalinaMenu_ShowSystemInfo(void)
{
    u32 kver = osGetKernelVersion();

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Rosalina -- System info");

        u32 posY = 30;

        if (areScreenTypesInitialized)
        {
            posY = Draw_DrawFormattedString(10, posY, COLOR_WHITE, "Top screen type:    %s\n", topScreenType);
            posY = Draw_DrawFormattedString(10, posY, COLOR_WHITE, "Bottom screen type: %s\n\n", bottomScreenType);
        }

        // Fork extension: the version of Luma3DS this fork is based on, and the exact build of the fork
        {
            s64 out;
            svcGetSystemInfo(&out, 0x10000, 0);
            u32 lver = (u32)out;
            svcGetSystemInfo(&out, 0x10000, 1);
            u32 commitHash = (u32)out;

            posY = Draw_DrawFormattedString(10, posY, COLOR_WHITE, "Luma3DS version:    v%lu.%lu.%lu (%08lx)\n", GET_VERSION_MAJOR(lver), GET_VERSION_MINOR(lver), GET_VERSION_REVISION(lver), commitHash);
            posY = Draw_DrawFormattedString(10, posY, COLOR_WHITE, "MyLuma3DS build:    %s\n\n", forkRevision[0] != 0 ? forkRevision : "unknown");
        }

        posY = Draw_DrawFormattedString(10, posY, COLOR_WHITE, "Kernel version:     %lu.%lu-%lu\n\n", GET_VERSION_MAJOR(kver), GET_VERSION_MINOR(kver), GET_VERSION_REVISION(kver));
        if (mcuFwVersion != 0 && mcuInfoTableRead)
        {
            posY = Draw_DrawFormattedString(10, posY, COLOR_WHITE, "MCU FW version:     %lu.%lu\n", GET_VERSION_MAJOR(mcuFwVersion), GET_VERSION_MINOR(mcuFwVersion));
            posY = Draw_DrawFormattedString(10, posY, COLOR_WHITE, "PMIC vendor:        %hhu\n", mcuInfoTable[1]);
            posY = Draw_DrawFormattedString(10, posY, COLOR_WHITE, "Battery vendor:     %hhu\n\n", mcuInfoTable[2]);
        }

        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while(!(waitInput() & KEY_B) && !menuShouldExit);
}

void RosalinaMenu_ShowDebugInfo(void)
{
    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();

    char memoryMap[512];
    formatMemoryMapOfProcess(memoryMap, 511, CUR_PROCESS_HANDLE);

    s64 kextAddrSize;
    svcGetSystemInfo(&kextAddrSize, 0x10000, 0x300);
    u32 kextPa = (u32)((u64)kextAddrSize >> 32);
    u32 kextSize = (u32)kextAddrSize;

    FS_SdMmcSpeedInfo speedInfo;

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Rosalina -- Debug info");

        u32 posY = 30;

        posY = Draw_DrawString(10, posY, COLOR_WHITE, memoryMap);
        posY = Draw_DrawFormattedString(10, posY, COLOR_WHITE, "Kernel ext PA: %08lx - %08lx\n\n", kextPa, kextPa + kextSize);
        if (R_SUCCEEDED(FSUSER_GetSdmcSpeedInfo(&speedInfo)))
        {
            u32 clkDiv = 1 << (1 + (speedInfo.sdClkCtrl & 0xFF));
            posY = Draw_DrawFormattedString(
                10, posY, COLOR_WHITE, "SDMC speed: HS=%d %lukHz\n",
                (int)speedInfo.highSpeedModeEnabled, SYSCLOCK_SDMMC / (1000 * clkDiv)
            );
        }
        if (R_SUCCEEDED(FSUSER_GetNandSpeedInfo(&speedInfo)))
        {
            u32 clkDiv = 1 << (1 + (speedInfo.sdClkCtrl & 0xFF));
            posY = Draw_DrawFormattedString(
                10, posY, COLOR_WHITE, "NAND speed: HS=%d %lukHz\n",
                (int)speedInfo.highSpeedModeEnabled, SYSCLOCK_SDMMC / (1000 * clkDiv)
            );
        }
        {
            posY = Draw_DrawFormattedString(
                10, posY, COLOR_WHITE, "APPMEMTYPE: %lu\n",
                OS_KernelConfig->app_memtype
            );
        }
        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while(!(waitInput() & KEY_B) && !menuShouldExit);
}

void RosalinaMenu_ShowCredits(void)
{
    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Rosalina -- Luma3DS credits");

        u32 posY = Draw_DrawString(10, 30, COLOR_WHITE, "Luma3DS (c) 2016-2026 LumaTeam") + SPACING_Y;

        posY = Draw_DrawString(10, posY + SPACING_Y, COLOR_WHITE, "3DSX loading code by fincs");
        posY = Draw_DrawString(10, posY + SPACING_Y, COLOR_WHITE, "Networking code & basic GDB functionality by Stary");
        posY = Draw_DrawString(10, posY + SPACING_Y, COLOR_WHITE, "InputRedirection by Stary (PoC by ShinyQuagsire)");

        posY += 2 * SPACING_Y;

        Draw_DrawString(10, posY, COLOR_WHITE,
            (
                "Special thanks to:\n"
                "  fincs, WinterMute, mtheall, piepie62,\n"
                "  Luma3DS contributors, libctru contributors,\n"
                "  other people"
            ));

        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while(!(waitInput() & KEY_B) && !menuShouldExit);
}

#define TRY(expr) if(R_FAILED(res = (expr))) goto end;

static s64 timeSpentConvertingScreenshot = 0;
static s64 timeSpentWritingScreenshot = 0;

// スクリーンショットは JPEG で保存する（BMP だと 1 枚 288KB〜1.1MB になるため）。
// JPEG は 8x8 のブロックごとに作るので、画面を 8 行ずつ BGR8 に変換して、tiny_jpeg に 1 画素ずつわたす。
// 使うメモリは、tiny_jpeg の作業用（約 9KB）+ 8 行ぶん（800px のとき 19KB）+ 書き出し用（最大 16KB）。
#define SCREENSHOT_JPEG_QUALITY     2       // 1〜3（3 がいちばんきれいで大きい）
#define SCREENSHOT_BAND_LINES       8
#define SCREENSHOT_OUT_BUFFER_SIZE  0x4000
#define SCREENSHOT_OUT_BUFFER_MIN   0x400

// 画像の中の、1 つの画面を置く場所
typedef struct ScreenshotRegion
{
    u32 y;              // 画像の最初の行
    u32 x;              // 画像の最初の列
    u32 fbWidth;        // 画面の横の画素数（400・800・320）
    u32 scaleX;         // 画面の 1 画素を、画像の何画素にするか
    u32 scaleY;
    bool top;
    bool left;
} ScreenshotRegion;

typedef struct ScreenshotJpegContext
{
    IFile *file;
    Result res;
    u8 *band;           // SCREENSHOT_BAND_LINES 行ぶんの BGR8（下の行が先。横は画面の画素数のまま）
    u32 width;          // 画像の大きさ
    u32 height;
    ScreenshotRegion regions[2];    // 上から順に。下の画面は regions[1]（上下を 1 枚にするとき）
    u32 regionCount;
    s32 bandStart;      // band に入っている最初の行（上から数える）。-1 = まだ
    u8 *out;            // 書き出し用
    u32 outSize;
    u32 outCount;
} ScreenshotJpegContext;

static void RosalinaMenu_FlushScreenshotData(ScreenshotJpegContext *ctx)
{
    if (ctx->outCount == 0 || R_FAILED(ctx->res))
        return;

    u64 total;
    s64 t0 = svcGetSystemTick();
    ctx->res = IFile_Write(ctx->file, &total, ctx->out, ctx->outCount, 0);
    timeSpentWritingScreenshot += svcGetSystemTick() - t0;
    ctx->outCount = 0;
}

static void RosalinaMenu_WriteScreenshotData(void *context, void *data, int size)
{
    ScreenshotJpegContext *ctx = (ScreenshotJpegContext *)context;
    const u8 *src = (const u8 *)data;

    while (size > 0 && R_SUCCEEDED(ctx->res))
    {
        u32 n = ctx->outSize - ctx->outCount;
        if (n > (u32)size)
            n = (u32)size;
        memcpy(ctx->out + ctx->outCount, src, n);
        ctx->outCount += n;
        src += n;
        size -= (int)n;
        if (ctx->outCount == ctx->outSize)
            RosalinaMenu_FlushScreenshotData(ctx);
    }
}

// tiny_jpeg から呼ばれる。src は ScreenshotJpegContext
// 画面の境目（240・480 行）は 8 の倍数なので、8 行のまとまりが 2 つの画面にまたがることはない
void tje_custom_pixel(const unsigned char *src, int x, int y, uint8_t *r, uint8_t *g, uint8_t *b)
{
    ScreenshotJpegContext *ctx = (ScreenshotJpegContext *)src;
    const ScreenshotRegion *region = &ctx->regions[0];

    if (ctx->regionCount > 1 && (u32)y >= ctx->regions[1].y)
        region = &ctx->regions[1];

    if (ctx->bandStart < 0 || y < ctx->bandStart || y >= ctx->bandStart + SCREENSHOT_BAND_LINES)
    {
        // フレームバッファの行は下から数えるので、画面の上から n 行目は下から (高さ - 1 - n) 行目
        u32 start = (u32)y & ~(SCREENSHOT_BAND_LINES - 1);
        u32 regionHeight = 240 * region->scaleY;
        u32 firstFromBottom = regionHeight - SCREENSHOT_BAND_LINES - (start - region->y);
        Draw_ConvertFrameBufferLines(ctx->band, region->fbWidth, firstFromBottom / region->scaleY,
            SCREENSHOT_BAND_LINES / region->scaleY, region->scaleY, region->top, region->left);
        ctx->bandStart = (s32)start;
    }

    // 画面の横に余った所（上下を 1 枚にしたときの、下の画面の左右）は黒
    if ((u32)x < region->x || (u32)x >= region->x + region->fbWidth * region->scaleX)
    {
        *r = *g = *b = 0;
        return;
    }

    u32 fx = ((u32)x - region->x) / region->scaleX;
    u32 row = SCREENSHOT_BAND_LINES - 1 - (u32)(y - ctx->bandStart);
    const u8 *px = ctx->band + (fx + region->fbWidth * row) * 3;
    *b = px[0];
    *g = px[1];
    *r = px[2];
}

// 1 つの画面だけのとき：regions[0] だけ。上下を 1 枚にするとき：regions[0] が上、regions[1] が下
static Result RosalinaMenu_WriteScreenshotImage(IFile *file, const ScreenshotRegion *regions, u32 regionCount, u32 width, u32 height)
{
    Result res = 0;

    u32 maxFbWidth = 0;
    for (u32 i = 0; i < regionCount; i++)
        if (regions[i].fbWidth > maxFbWidth)
            maxFbWidth = regions[i].fbWidth;

    u32 stateSize = (tje_state_size() + 7) & ~7;
    u32 bandSize = 3 * maxFbWidth * SCREENSHOT_BAND_LINES;
    u32 wanted = (stateSize + bandSize + SCREENSHOT_OUT_BUFFER_SIZE + 0xFFF) & ~0xFFF;

    TRY(Draw_AllocateFramebufferCacheForScreenshot(wanted));

    u8 *work = (u8 *)Draw_GetFramebufferCache();
    u32 workSize = Draw_GetFramebufferCacheSize();
    if (work == NULL || workSize < stateSize + bandSize + SCREENSHOT_OUT_BUFFER_MIN)
    {
        res = MAKERESULT(RL_PERMANENT, RS_OUTOFRESOURCE, RM_APPLICATION, RD_OUT_OF_MEMORY);
        goto end;
    }

    ScreenshotJpegContext ctx = {
        .file = file,
        .res = 0,
        .band = work + stateSize,
        .width = width,
        .height = height,
        .regionCount = regionCount,
        .bandStart = -1,
        .out = work + stateSize + bandSize,
        .outSize = workSize - stateSize - bandSize,
        .outCount = 0,
    };
    for (u32 i = 0; i < regionCount; i++)
        ctx.regions[i] = regions[i];
    if (ctx.outSize > SCREENSHOT_OUT_BUFFER_SIZE)
        ctx.outSize = SCREENSHOT_OUT_BUFFER_SIZE;

    s64 t0 = svcGetSystemTick();
    s64 writing0 = timeSpentWritingScreenshot;
    int ok = tje_encode_with_state(work, RosalinaMenu_WriteScreenshotData, &ctx, SCREENSHOT_JPEG_QUALITY,
                                   (int)ctx.width, (int)ctx.height, 3, (const unsigned char *)&ctx);
    RosalinaMenu_FlushScreenshotData(&ctx);
    timeSpentConvertingScreenshot += (svcGetSystemTick() - t0) - (timeSpentWritingScreenshot - writing0);

    res = ctx.res;
    if (R_SUCCEEDED(res) && !ok)
        res = MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_APPLICATION, RD_INVALID_SIZE);

    end:

    Draw_FreeFramebufferCache();
    return res;
}

// 1 つの画面を 1 枚の画像にする
static Result RosalinaMenu_WriteScreenshot(IFile *file, u32 width, bool top, bool left)
{
    // When dealing with 800px mode (800x240 with half-width pixels), duplicate each line
    // to restore aspect ratio and obtain faithful 800x480 screenshots
    u32 scaleFactorY = width > 400 ? 2 : 1;

    ScreenshotRegion region = { 0, 0, width, 1, scaleFactorY, top, left };
    return RosalinaMenu_WriteScreenshotImage(file, &region, 1, width, 240 * scaleFactorY);
}

// 上の画面の下に下の画面を置いて、1 枚の画像にする（400x480。800px モードのときは下の画面を 2 倍にして 800x960）
static Result RosalinaMenu_WriteCombinedScreenshot(IFile *file, u32 topWidth)
{
    u32 scale = topWidth > 400 ? 2 : 1;
    u32 topHeight = 240 * scale;

    ScreenshotRegion regions[2] = {
        { 0, 0, topWidth, 1, scale, true, true },
        { topHeight, (topWidth - 320 * scale) / 2, 320, scale, scale, false, true },
    };
    return RosalinaMenu_WriteScreenshotImage(file, regions, 2, topWidth, topHeight + 240 * scale);
}

// スクリーンショットの形（YOTADATA_SECTION_SCREENSHOT_LAYOUT）
#define SCREENSHOT_LAYOUT_SEPARATE  0
#define SCREENSHOT_LAYOUT_COMBINED  1

static u32 screenshotLayout = SCREENSHOT_LAYOUT_SEPARATE;
static bool screenshotLayoutLoaded = false;

void RosalinaMenu_UpdateScreenshotLayoutEntry(void)
{
    if (!screenshotLayoutLoaded)
    {
        u32 layout = SCREENSHOT_LAYOUT_SEPARATE;
        if (YotaData_Read(YOTADATA_SECTION_SCREENSHOT_LAYOUT, &layout, sizeof(layout)) == sizeof(layout)
            && layout <= SCREENSHOT_LAYOUT_COMBINED)
            screenshotLayout = layout;
        screenshotLayoutLoaded = true;
    }

    for (MenuItem *item = rosalinaMenu.items; item->action_type != MENU_END; ++item)
    {
        if (item->action_type == METHOD && item->method == RosalinaMenu_ToggleScreenshotLayout)
        {
            item->title = screenshotLayout == SCREENSHOT_LAYOUT_COMBINED ?
                "Screenshot layout: [Combined]" : "Screenshot layout: [Separate]";
            break;
        }
    }
}

void RosalinaMenu_ToggleScreenshotLayout(void)
{
    RosalinaMenu_UpdateScreenshotLayoutEntry(); // まだ読んでいなければ読む
    screenshotLayout = screenshotLayout == SCREENSHOT_LAYOUT_COMBINED ? SCREENSHOT_LAYOUT_SEPARATE : SCREENSHOT_LAYOUT_COMBINED;
    YotaData_Write(YOTADATA_SECTION_SCREENSHOT_LAYOUT, &screenshotLayout, sizeof(screenshotLayout));
    RosalinaMenu_UpdateScreenshotLayoutEntry();
}

void RosalinaMenu_ReturnToHomeMenu(void)
{
    Draw_Lock();
    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Return to HOME Menu");
        Draw_DrawString(10, 30, COLOR_WHITE, "Press A to confirm.\nPress B to go back.");
        Draw_FlushFramebuffer();
        Draw_Unlock();

        u32 pressed = waitInputWithTimeout(1000);

        if(pressed & KEY_A)
        {
            srvPublishToSubscriber(0x204, 0);
            menuRequestClose();
            return;
        }
        else if(pressed & KEY_B)
            return;
    }
    while(!menuShouldExit);
}

void RosalinaMenu_TakeScreenshot(void)
{
    IFile file = {0};
    Result res = 0;

    char filename[64];
    char dateTimeStr[32];

    FS_Archive archive;
    FS_ArchiveID archiveId;
    s64 out;
    bool isSdMode;

    timeSpentConvertingScreenshot = 0;
    timeSpentWritingScreenshot = 0;

    if(R_FAILED(svcGetSystemInfo(&out, 0x10000, 0x203))) svcBreak(USERBREAK_ASSERT);
    isSdMode = (bool)out;

    archiveId = isSdMode ? ARCHIVE_SDMC : ARCHIVE_NAND_RW;
    Draw_Lock();
    Draw_RestoreFramebuffer();
    Draw_FreeFramebufferCache();

    svcFlushEntireDataCache();

    bool is3d;
    u32 topWidth, bottomWidth; // actually Y-dim

    Draw_GetCurrentScreenInfo(&bottomWidth, &is3d, false);
    Draw_GetCurrentScreenInfo(&topWidth, &is3d, true);

    res = FSUSER_OpenArchive(&archive, archiveId, fsMakePath(PATH_EMPTY, ""));
    if(R_SUCCEEDED(res))
    {
        res = FSUSER_CreateDirectory(archive, fsMakePath(PATH_ASCII, "/luma/screenshots"), 0);
        if((u32)res == 0xC82044BE) // directory already exists
            res = 0;
        FSUSER_CloseArchive(archive);
    }
    else
    {
        archive = 0;
        goto end;
    }

    dateTimeToString(dateTimeStr, osGetTime(), true);

    RosalinaMenu_UpdateScreenshotLayoutEntry(); // まだ読んでいなければ読む

    if (screenshotLayout == SCREENSHOT_LAYOUT_COMBINED)
    {
        // 上下を 1 枚に（3D のときは左目の画像だけ）
        sprintf(filename, "/luma/screenshots/%s_combined.jpg", dateTimeStr);
        TRY(IFile_Open(&file, archiveId, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, filename), FS_OPEN_CREATE | FS_OPEN_WRITE));
        TRY(RosalinaMenu_WriteCombinedScreenshot(&file, topWidth));
        TRY(IFile_Close(&file));
        goto end;
    }

    sprintf(filename, "/luma/screenshots/%s_top.jpg", dateTimeStr);
    TRY(IFile_Open(&file, archiveId, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, filename), FS_OPEN_CREATE | FS_OPEN_WRITE));
    TRY(RosalinaMenu_WriteScreenshot(&file, topWidth, true, true));
    TRY(IFile_Close(&file));

    sprintf(filename, "/luma/screenshots/%s_bot.jpg", dateTimeStr);
    TRY(IFile_Open(&file, archiveId, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, filename), FS_OPEN_CREATE | FS_OPEN_WRITE));
    TRY(RosalinaMenu_WriteScreenshot(&file, bottomWidth, false, true));
    TRY(IFile_Close(&file));

    if(is3d && (Draw_GetCurrentFramebufferAddress(true, true) != Draw_GetCurrentFramebufferAddress(true, false)))
    {
        sprintf(filename, "/luma/screenshots/%s_top_right.jpg", dateTimeStr);
        TRY(IFile_Open(&file, archiveId, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, filename), FS_OPEN_CREATE | FS_OPEN_WRITE));
        TRY(RosalinaMenu_WriteScreenshot(&file, topWidth, true, false));
        TRY(IFile_Close(&file));
    }

end:
    IFile_Close(&file);

    if (archive != 0)
        FSUSER_CloseArchive(archive);

    if (R_FAILED(Draw_AllocateFramebufferCache(FB_BOTTOM_SIZE)))
        __builtin_trap(); // We're f***ed if this happens

    svcFlushEntireDataCache();
    Draw_SetupFramebuffer();
    Draw_Unlock();

    do
    {
        Draw_Lock();
        Draw_DrawString(10, 10, COLOR_TITLE, "Screenshot");
        if(R_FAILED(res))
            Draw_DrawFormattedString(10, 30, COLOR_WHITE, "Operation failed (0x%08lx).", (u32)res);
        else
        {
            u32 t1 = (u32)(1000 * timeSpentConvertingScreenshot / SYSCLOCK_ARM11);
            u32 t2 = (u32)(1000 * timeSpentWritingScreenshot / SYSCLOCK_ARM11);
            u32 posY = 30;
            posY = Draw_DrawString(10, posY, COLOR_WHITE, "Operation succeeded.\n\n");
            posY = Draw_DrawFormattedString(10, posY, COLOR_WHITE, "Time spent encoding:      %5lums\n", t1);
            posY = Draw_DrawFormattedString(10, posY, COLOR_WHITE, "Time spent writing files: %5lums\n", t2);
        }

        Draw_FlushFramebuffer();
        Draw_Unlock();
    }
    while(!(waitInput() & KEY_B) && !menuShouldExit);
}

static Result menuWriteSelfScreenshot(IFile *file)
{
    u64 total;
    Result res = 0;

    u32 width = 320;
    u32 lineSize = 3 * width;

    u32 scaleFactorY = 1;
    u32 numLinesScaled = 240 * scaleFactorY;

    u32 addr = 0x0D800000; // keep this in check
    u32 tmp;

    u32 size = ((54 + lineSize * numLinesScaled * scaleFactorY) + 0xFFF) >> 12 << 12; // round-up
    u8 *buffer = NULL;

    TRY(svcControlMemoryEx(&tmp, addr, 0, size, MEMOP_ALLOC | MEMOP_REGION_SYSTEM, MEMPERM_READWRITE, true));
    buffer = (u8 *)addr;

    Draw_CreateBitmapHeader(buffer, width, numLinesScaled);

    Draw_ConvertFrameBufferLines(buffer + 54, width, 0, numLinesScaled, scaleFactorY, false, false);
    TRY(IFile_Write(file, &total, buffer, 54 + lineSize * numLinesScaled * scaleFactorY, 0)); // don't forget to write the header

end:
    if (buffer)
        svcControlMemoryEx(&tmp, addr, 0, size, MEMOP_FREE, MEMPERM_DONTCARE, false);

    return res;
}

void menuTakeSelfScreenshot(void)
{
    // Optimized for N3DS. May fail due to OOM.

    IFile file = {0};
    Result res = 0;

    char filename[100];
    char dateTimeStr[64];

    FS_Archive archive;
    FS_ArchiveID archiveId;
    s64 out;
    bool isSdMode;

    timeSpentConvertingScreenshot = 0;
    timeSpentWritingScreenshot = 0;

    if(R_FAILED(svcGetSystemInfo(&out, 0x10000, 0x203))) svcBreak(USERBREAK_ASSERT);
    isSdMode = (bool)out;

    archiveId = isSdMode ? ARCHIVE_SDMC : ARCHIVE_NAND_RW;
    Draw_Lock();
    svcFlushEntireDataCache();

    res = FSUSER_OpenArchive(&archive, archiveId, fsMakePath(PATH_EMPTY, ""));
    if(R_SUCCEEDED(res))
    {
        res = FSUSER_CreateDirectory(archive, fsMakePath(PATH_ASCII, "/luma/screenshots"), 0);
        if((u32)res == 0xC82044BE) // directory already exists
            res = 0;
        FSUSER_CloseArchive(archive);
    }
    else
    {
        archive = 0;
        goto end;
    }

    dateTimeToString(dateTimeStr, osGetTime(), true);

    sprintf(filename, "/luma/screenshots/rosalina_menu_%s.bmp", dateTimeStr);

    TRY(IFile_Open(&file, archiveId, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, filename), FS_OPEN_CREATE | FS_OPEN_WRITE));
    TRY(menuWriteSelfScreenshot(&file));

end:
    IFile_Close(&file);

    if (archive != 0)
        FSUSER_CloseArchive(archive);
}

#undef TRY
