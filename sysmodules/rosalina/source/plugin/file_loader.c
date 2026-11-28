#include <3ds.h>
#include <string.h>
#include <stdio.h>
#include "csvc.h"
#include "plugin.h"
#include "ifile.h"
#include "ifile.h"
#include "utils.h"
#include "menu.h"
#include "draw.h"

// Use a global to avoid stack overflow, those structs are quite heavy
static FS_DirectoryEntry   g_entries[10];

static char        g_path[256];
static const char *g_dirPath = "/luma/plugins/%016llX";
static const char *g_defaultPath = "/luma/plugins/default.3gx";

// pluginLoader.s
void        gamePatchFunc(void);

static u32     strlen16(const u16 *str)
{
    if (!str) return 0;

    const u16 *strEnd = str;

    while (*strEnd) ++strEnd;

    return strEnd - str;
}

#define MAX_PLUGIN_FILES        32
#define PLUGIN_NAME_SIZE        104
#define PLUGIN_MENU_VISIBLE     13
#define PLUGIN_MENU_NAME_CHARS  45

#define RES_PLUGIN_NOT_FOUND        MAKERESULT(28, 4, 0, 1018)
#define RES_PLUGIN_SELECT_CANCELLED MAKERESULT(RL_PERMANENT, RS_CANCELED, RM_LDR, RD_CANCEL_REQUESTED)

// Names of the .3gx files found in the title's plugin folder (UTF-8)
static char g_pluginNames[MAX_PLUGIN_FILES][PLUGIN_NAME_SIZE];

static int  CompareNoCase(const char *a, const char *b)
{
    while (*a && *b)
    {
        char ca = *a, cb = *b;

        if (ca >= 'A' && ca <= 'Z') ca += 'a' - 'A';
        if (cb >= 'A' && cb <= 'Z') cb += 'a' - 'A';
        if (ca != cb)
            return (int)(u8)ca - (int)(u8)cb;
        ++a;
        ++b;
    }

    return (int)(u8)*a - (int)(u8)*b;
}

// Shows a list of the plugins and lets the user pick one.
// Returns the index in g_pluginNames of the chosen plugin, or -1 if cancelled.
static s32  SelectPluginFile(u64 tid, const u8 *order, u32 count)
{
    char    buffer[64];
    u32     cursor = 0;
    u32     held = 0;
    s32     selected = -1;
    bool    redraw = true;

    menuEnter();
    Draw_Lock();

    // Don't take the A press used to launch the game as a selection
    do
    {
        waitInputWithTimeoutEx(&held, 1);
    } while ((held & KEY_A) && !preTerminationRequested && !menuShouldExit);

    while (!preTerminationRequested && !menuShouldExit)
    {
        if (redraw)
        {
            Draw_ClearFramebuffer();
            Draw_FlushFramebuffer();

            Draw_DrawString(10, 10, COLOR_TITLE, "Plugin loader");
            sprintf(buffer, "%lu/%lu", cursor + 1, count);
            Draw_DrawString(SCREEN_BOT_WIDTH - 10 - SPACING_X * strlen(buffer), 10, COLOR_TITLE, buffer);

            sprintf(buffer, "Several plugins found for %016llX.", tid);
            Draw_DrawString(10, 30, COLOR_WHITE, buffer);

            u32 first = cursor < PLUGIN_MENU_VISIBLE ? 0 : cursor - PLUGIN_MENU_VISIBLE + 1;
            u32 last = first + PLUGIN_MENU_VISIBLE;
            u32 posY = 50;

            if (last > count)
                last = count;

            for (u32 i = first; i < last; ++i, posY += SPACING_Y)
            {
                const char *name = g_pluginNames[order[i]];
                u32 len = strlen(name);

                if (len > PLUGIN_MENU_NAME_CHARS)
                {
                    memcpy(buffer, name, PLUGIN_MENU_NAME_CHARS - 3);
                    strcpy(buffer + PLUGIN_MENU_NAME_CHARS - 3, "...");
                    name = buffer;
                }

                if (i == cursor)
                    Draw_DrawCharacter(10, posY, COLOR_TITLE, '>');
                Draw_DrawString(30, posY, i == cursor ? COLOR_GREEN : COLOR_WHITE, name);
            }

            Draw_DrawString(10, 220, COLOR_TITLE, "[A] Load   [B] Start without plugin");
            redraw = false;
        }

        u32 pressed = waitInputWithTimeout(1000);

        if (pressed & KEY_A)
        {
            selected = order[cursor];
            break;
        }

        if (pressed & KEY_B)
            break;

        if (pressed & KEY_DOWN)
        {
            cursor = cursor + 1 >= count ? 0 : cursor + 1;
            redraw = true;
        }
        else if (pressed & KEY_UP)
        {
            cursor = cursor == 0 ? count - 1 : cursor - 1;
            redraw = true;
        }
        else if (pressed & KEY_RIGHT)
        {
            cursor = cursor + PLUGIN_MENU_VISIBLE >= count ? count - 1 : cursor + PLUGIN_MENU_VISIBLE;
            redraw = true;
        }
        else if (pressed & KEY_LEFT)
        {
            cursor = cursor < PLUGIN_MENU_VISIBLE ? 0 : cursor - PLUGIN_MENU_VISIBLE;
            redraw = true;
        }
    }

    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();
    menuLeave();

    return selected;
}

static Result   FindPluginFile(u64 tid)
{
    u32                 entriesNb = 0;
    u32                 count = 0;
    u8                  order[MAX_PLUGIN_FILES];
    s32                 selected = -1;
    Handle              dir = 0;
    Result              res;
    FS_Archive          sdmcArchive = 0;
    FS_DirectoryEntry * entries = g_entries;

    memset(entries, 0, sizeof(g_entries));
    sprintf(g_path, g_dirPath, tid);

    if (R_FAILED((res = FSUSER_OpenArchive(&sdmcArchive, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, "")))))
        goto exit;

    if (R_FAILED((res = FSUSER_OpenDirectory(&dir, sdmcArchive, fsMakePath(PATH_ASCII, g_path)))))
        goto exit;

    strcat(g_path, "/");

    // Collect every .3gx file of the folder
    while (count < MAX_PLUGIN_FILES && R_SUCCEEDED(FSDIR_Read(dir, &entriesNb, 10, entries)))
    {
        if (entriesNb == 0)
            break;

        static const u16 *   validExtension = u"3gx";

        for (u32 i = 0; i < entriesNb && count < MAX_PLUGIN_FILES; ++i)
        {
            FS_DirectoryEntry *entry = &entries[i];

            // If entry is a folder, skip it
            if (entry->attributes & 1)
                continue;

            // Check extension
            u32 size = strlen16(entry->name);
            if (size <= 5)
                continue;

            u16 *fileExt = entry->name + size - 3;

            if (memcmp(fileExt, validExtension, 3 * sizeof(u16)))
                continue;

            // Convert name from utf16 to utf8
            char *filename = g_pluginNames[count];
            int units = utf16_to_utf8((u8 *)filename, entry->name, PLUGIN_NAME_SIZE - 1);
            if (units == -1)
                continue;
            filename[units] = 0;

            // Keep the list sorted by name (insertion sort)
            u32 pos = count;
            while (pos > 0 && CompareNoCase(g_pluginNames[order[pos - 1]], filename) > 0)
            {
                order[pos] = order[pos - 1];
                --pos;
            }
            order[pos] = count++;
        }
    }

exit:
    FSDIR_Close(dir);
    FSUSER_CloseArchive(sdmcArchive);

    if (R_FAILED(res))
        return res;

    if (count == 0)
        return RES_PLUGIN_NOT_FOUND;

    if (count == 1)
        selected = order[0];
    else if ((selected = SelectPluginFile(tid, order, count)) < 0)
        return RES_PLUGIN_SELECT_CANCELLED;

    const char *filename = g_pluginNames[selected];
    u32 len = strlen(g_path);

    if (len + strlen(filename) >= sizeof(g_path))
        return RES_PLUGIN_NOT_FOUND;

    strcat(g_path, filename);
    PluginLoaderCtx.pluginPath = g_path;

    return 0;
}

static Result   OpenFile(IFile *file, const char *path)
{
    return IFile_Open(file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, path), FS_OPEN_READ);
}

static Result   OpenPluginFile(u64 tid, IFile *plugin)
{
    Result res = FindPluginFile(tid);

    // The user chose to start the game without a plugin
    if (res == RES_PLUGIN_SELECT_CANCELLED)
        return -1;

    if (R_FAILED(res) || OpenFile(plugin, g_path))
    {
        // Try to open default plugin
        if (OpenFile(plugin, g_defaultPath))
            return -1;

        PluginLoaderCtx.pluginPath = g_defaultPath;
        PluginLoaderCtx.header.isDefaultPlugin = 1;
        return 0;
    }

    return 0;
}

static Result   CheckPluginCompatibility(IFile *plugin, _3gx_Header *header, u32 processTitle)
{
    static char   errorBuf[0x100];
    char          title[0x40];
    char          author[0x40];
    bool          compatible = false;
    Result        res;

    if (R_FAILED((res = Read_3gx_IsTargetCompatible(plugin, header, processTitle, &compatible))))
    {
        PluginLoaderCtx.error.message = "Couldn't read file";
        return res;
    }

    if (compatible)
        return 0;

    Read_3gx_String(plugin, (u32)header->infos.titleMsg, header->infos.titleLen, title, sizeof(title));
    Read_3gx_String(plugin, (u32)header->infos.authorMsg, header->infos.authorLen, author, sizeof(author));

    snprintf(errorBuf, sizeof(errorBuf), "The plugin - %s -\nis not compatible with this game.\n" \
                      "Contact \"%s\" for more infos.", title, author);

    PluginLoaderCtx.error.message = errorBuf;

    return -1;
}

bool     TryToLoadPlugin(Handle process, bool isHomebrew)
{
    u64             tid;
    u64             fileSize;
    u16             headerSize = 0;
    IFile           plugin;
    Result          res;
    _3gx_Header     fileHeader;
    _3gx_Header     *header = &fileHeader;
    _3gx_Executable *exeHdr = NULL;
    PluginLoaderContext *ctx = &PluginLoaderCtx;
    PluginHeader        *pluginHeader = &ctx->header;
    const u32           memRegionSizes[] = 
    {
        5 * 1024 * 1024, // 5 MiB
        2 * 1024 * 1024, // 2 MiB
        10 * 1024 * 1024,  // 10 MiB
        5 * 1024 * 1024, // 5 MiB (Reserved)
    };

    // Get title id
    svcGetProcessInfo((s64 *)&tid, process, 0x10001);

    memset(pluginHeader, 0, sizeof(PluginHeader));
    pluginHeader->magic = HeaderMagic;

    // Try to open plugin file
    if (ctx->useUserLoadParameters && (ctx->userLoadParameters.lowTitleId == 0 || (u32)tid == ctx->userLoadParameters.lowTitleId))
    {
        if (!ctx->userLoadParameters.persistent) ctx->useUserLoadParameters = false;
        ctx->pluginMemoryStrategy = ctx->userLoadParameters.pluginMemoryStrategy;
        if (OpenFile(&plugin, ctx->userLoadParameters.path))
            return false;

        ctx->pluginPath = ctx->userLoadParameters.path;

        memcpy(pluginHeader->config, ctx->userLoadParameters.config, 32 * sizeof(u32));
    }
    else
    {
        if (R_FAILED(OpenPluginFile(tid, &plugin)))
            return false;
    }

    if (R_FAILED((res = IFile_GetSize(&plugin, &fileSize))))
        ctx->error.message = "Couldn't get file size";

    if (!res && R_FAILED(res = Check_3gx_Magic(&plugin, &headerSize)))
    {
        const char * errors[] = 
        {
            "Couldn't read file.",
            "Invalid plugin file\nNot a valid 3GX plugin format!",
            "Outdated plugin file\nCheck for an updated plugin.",
            "Outdated plugin loader\nCheck for Luma3DS updates.",
            "Invalid plugin file\nThe 3GX header is invalid.",
        };

        ctx->error.message = errors[R_MODULE(res) == RM_LDR ? R_DESCRIPTION(res) : 0];
    }

    // Read header
    if (!res && R_FAILED((res = Read_3gx_Header(&plugin, &fileHeader, headerSize))))
        ctx->error.message = "Couldn't read file";

    // Check compatibility
    if (!res && fileHeader.infos.compatibility == PLG_COMPAT_EMULATOR) {
        ctx->error.message = "Plugin is only compatible with emulators";
        res = -1;
    }

    // Check if plugin can load on homebrew
    if (!res && (isHomebrew && !fileHeader.infos.allowHomebrewLoad)) {
        // Do not display message as this is a common case
        ctx->error.message = NULL;
        res = -1;
    }

    // Flags
    if (!res) {
        ctx->eventsSelfManaged = fileHeader.infos.eventsSelfManaged;
        ctx->isMemPrivate = fileHeader.infos.usePrivateMemory;
        if (ctx->pluginMemoryStrategy == PLG_STRATEGY_SWAP && fileHeader.infos.swapNotNeeded)
            ctx->pluginMemoryStrategy = PLG_STRATEGY_NONE;
    }

    // Set memory region size according to header
    if (!res && R_FAILED((res = MemoryBlock__SetSize(memRegionSizes[fileHeader.infos.memoryRegionSize])))) {
        ctx->error.message = "Couldn't set memblock size.";
    }
    
    // Ensure memory block is mounted
    if (!res && R_FAILED((res = MemoryBlock__IsReady())))
        ctx->error.message = "Failed to allocate memory.";

    // The executable must fit in the memory block
    if (!res) {
        exeHdr = &header->executable;
        u64 exeSize = (sizeof(PluginHeader) + (u64)exeHdr->codeSize + exeHdr->rodataSize + exeHdr->dataSize + exeHdr->bssSize + 0x1000) & ~0xFFFULL;
        if (exeSize > g_memBlockSize) {
            ctx->error.message = "Plugin is too big for its memory region.";
            res = MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, RD_TOO_LARGE);
        }
    }

    // Read embedded save/load functions
    if (!res && R_FAILED((res = Read_3gx_EmbeddedPayloads(&plugin, header))))
        ctx->error.message = "Invalid save/load payloads.";
    
    // Save exe checksum
    if (!res)
        ctx->exeLoadChecksum = header->infos.exeLoadChecksum;
    
    // Check titles compatibility
    if (!res) res = CheckPluginCompatibility(&plugin, header, (u32)tid);

    // Read code
    if (!res && R_FAILED(res = Read_3gx_LoadSegments(&plugin, header, ctx->memblock.memblock + sizeof(PluginHeader)))) {
        if (res == MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, RD_NO_DATA)) ctx->error.message = "This plugin requires a loading function.";
        else if (res == MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, RD_INVALID_ADDRESS)) ctx->error.message = "This plugin file is corrupted.";
        else ctx->error.message = "Couldn't read plugin's code";
    }

    if (!res && header->builtinData.builtInDataOffset != 0) {
        Handle subHandle = 0;
        res = FSFILE_OpenSubFile(plugin.handle, &subHandle, header->builtinData.builtInDataOffset, header->builtinData.builtInDataSize);
        if (R_FAILED(res)) {
            ctx->error.message = "Failed to open builtin data subfile";
        } else {
            Handle otherProcessSubHandle = 0;
            res = svcCopyHandle(&otherProcessSubHandle, process, subHandle, CUR_PROCESS_HANDLE);
            if (R_FAILED(res)) {
                ctx->error.message = "Failed to copy builtin data handle";
            } else {
                pluginHeader->builtinDataFileHandle = otherProcessSubHandle;
            }
            svcCloseHandle(subHandle);
        }
    }

    if (R_FAILED(res))
    {
        ctx->error.code = res;
        goto exitFail;
    }

    pluginHeader->version = header->version;
    pluginHeader->waitForReplyTimeout = 10000000000ULL;
    // Code size must be page aligned
    exeHdr = &header->executable;
    pluginHeader->exeSize = (sizeof(PluginHeader) + exeHdr->codeSize + exeHdr->rodataSize + exeHdr->dataSize + exeHdr->bssSize + 0x1000) & ~0xFFF;
    // Make heap VA congruent with its PA modulo 1 MiB, so the kernel can map it with sections and large pages.
    pluginHeader->heapVA = 0x06000000 | ((u32)PA_FROM_VA_PTR(ctx->memblock.memblock + pluginHeader->exeSize) & 0xFFFFF);
    pluginHeader->heapSize = g_memBlockSize - pluginHeader->exeSize;
    pluginHeader->plgldrEvent = ctx->plgEventPA;
    pluginHeader->plgldrReply = ctx->plgReplyPA;

    // Clear old event data
    PLG__NotifyEvent(PLG_OK, false);

    // Copy header to memblock
    memcpy(ctx->memblock.memblock, pluginHeader, sizeof(PluginHeader));
    // Clear heap
    memset(ctx->memblock.memblock + pluginHeader->exeSize, 0, pluginHeader->heapSize);

    // Enforce RWX mmu mapping
    svcControlProcess(process, PROCESSOP_SET_MMU_TO_RWX, 0, 0);
    // Ask the kernel to signal when the process is about to be terminated
    svcControlProcess(process, PROCESSOP_SIGNAL_ON_EXIT, 0, 0);

    // Mount the plugin memory in the process
    if (R_SUCCEEDED(MemoryBlock__MountInProcess()) &&
        // ForceRWXPages does not reach the 64 KiB aligned pages, force RWX again.
        R_SUCCEEDED(svcControlProcess(process, PROCESSOP_SET_MMU_TO_RWX, 0, 0)))
    // Install hook
    {
        u32  procStart = 0x00100000;
        u32 *game = (u32 *)procStart;

        extern u32  g_savedGameInstr[2];

        if (R_FAILED((res = svcMapProcessMemoryEx(CUR_PROCESS_HANDLE, procStart, process, procStart, 0x1000, 0))))
        {
            ctx->error.message = "Couldn't map process";
            ctx->error.code = res;
            goto exitFail;
        }

        g_savedGameInstr[0] = game[0];
        g_savedGameInstr[1] = game[1];

        game[0] = 0xE51FF004; // ldr pc, [pc, #-4]
        game[1] = (u32)PA_FROM_VA_PTR(gamePatchFunc);
        svcFlushEntireDataCache();
        svcUnmapProcessMemoryEx(CUR_PROCESS_HANDLE, procStart, 0x1000);
    }
    else
        goto exitFail;


    IFile_Close(&plugin);
    return true;

exitFail:
    IFile_Close(&plugin);
    MemoryBlock__Free();

    return false;
}
