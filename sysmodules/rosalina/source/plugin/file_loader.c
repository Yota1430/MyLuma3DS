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
#include "yota_data.h"

// Use a global to avoid stack overflow, those structs are quite heavy
static FS_DirectoryEntry   g_entries[10];

static char        g_path[256];
static const char *g_dirPath = "/luma/plugins/%016llX";
static const char *g_defaultPath = "/luma/plugins/default.3gx";
// Fork extension: the Yota Plugin build made for every game, loaded for any title that has no plugin of its own
// (before default.3gx). The plugin keeps its per-title files in /YotaFiles/Nocheat/<title id>/
static const char *g_anyTitleDir = "/YotaFiles/";
static const char *g_anyTitlePath = "/YotaFiles/YotaPlugin-Nocheat.3gx";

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
#define PLUGIN_MENU_DETAIL_CHARS 50
#define COLOR_PLUGIN_VERSION    RGB565(0x14, 0x28, 0x14) // gray

#define RES_PLUGIN_NOT_FOUND        MAKERESULT(28, 4, 0, 1018)
#define RES_PLUGIN_SELECT_CANCELLED MAKERESULT(RL_PERMANENT, RS_CANCELED, RM_LDR, RD_CANCEL_REQUESTED)

// Names of the .3gx files found in the title's plugin folder (UTF-8)
static char g_pluginNames[MAX_PLUGIN_FILES][PLUGIN_NAME_SIZE];

// Infos read from each .3gx header, shown in the selection menu
#define PLUGIN_TITLE_SIZE       40
#define PLUGIN_AUTHOR_SIZE      24

typedef struct
{
    char    title[PLUGIN_TITLE_SIZE];   ///< Empty if unreadable or not displayable
    char    author[PLUGIN_AUTHOR_SIZE];
    u32     version;                    ///< SYSTEM_VERSION(major, minor, revision), 0 if none
}   PluginFileInfo;

static PluginFileInfo   g_pluginInfos[MAX_PLUGIN_FILES];
static _3gx_Header      g_infoHeader;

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

// ---------------------------------------------------------------------------
//  Last selected plugin (per title): section LAST_SELECTED of /luma/YotaLuma3DS_Data.bin
//  (it used to be /luma/plugins/<tid>/last_selected.txt: read once, then moved there)
// ---------------------------------------------------------------------------
#define LAST_SELECTED_MAX   24  // Titles remembered (the oldest one is forgotten)

typedef struct
{
    u64     titleId;
    char    name[PLUGIN_NAME_SIZE];     // File name of the .3gx (UTF-8)
}   LastSelected;

static LastSelected g_lastSelected[LAST_SELECTED_MAX];  // Most recent first

static const char  *g_legacyLastSelectedName = "last_selected.txt";

// Old /luma/plugins/<tid>/last_selected.txt (dirPath with the trailing slash). Deleted once read
static void     ReadLegacyLastSelected(const char *dirPath, char *out, u32 outSize)
{
    char        path[256];
    IFile       file;
    u64         total = 0;
    FS_Archive  sdmc = 0;

    out[0] = 0;
    if (strlen(dirPath) + strlen(g_legacyLastSelectedName) >= sizeof(path))
        return;

    strcpy(path, dirPath);
    strcat(path, g_legacyLastSelectedName);

    if (R_FAILED(IFile_Open(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, path), FS_OPEN_READ)))
        return;

    if (R_SUCCEEDED(IFile_Read(&file, &total, out, outSize - 1)))
        out[total] = 0;
    else
        out[0] = 0;
    IFile_Close(&file);

    // Stop at the first line break (the file may have been edited by hand)
    for (char *c = out; *c; ++c)
    {
        if (*c == '\r' || *c == '\n')
        {
            *c = 0;
            break;
        }
    }

    if (R_SUCCEEDED(FSUSER_OpenArchive(&sdmc, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""))))
    {
        FSUSER_DeleteFile(sdmc, fsMakePath(PATH_ASCII, path));
        FSUSER_CloseArchive(sdmc);
    }
}

static u32      LoadLastSelected(void)
{
    u32 size = YotaData_Read(YOTADATA_SECTION_LAST_SELECTED, g_lastSelected, sizeof(g_lastSelected));
    u32 count = size / sizeof(LastSelected);

    if (count > LAST_SELECTED_MAX)
        count = LAST_SELECTED_MAX;
    for (u32 i = 0; i < count; ++i)
        g_lastSelected[i].name[PLUGIN_NAME_SIZE - 1] = 0;
    return count;
}

static void     WriteLastSelected(u64 tid, const char *name)
{
    u32 count = LoadLastSelected();
    u32 index = count;

    // Its old place (or the last one, forgotten, when the list is full)
    for (u32 i = 0; i < count; ++i)
    {
        if (g_lastSelected[i].titleId == tid)
        {
            index = i;
            break;
        }
    }
    if (index == count)
    {
        if (count < LAST_SELECTED_MAX)
            ++count;
        else
            index = LAST_SELECTED_MAX - 1;
    }

    // Move it to the top
    memmove(&g_lastSelected[1], &g_lastSelected[0], index * sizeof(LastSelected));
    memset(&g_lastSelected[0], 0, sizeof(LastSelected));
    g_lastSelected[0].titleId = tid;
    strncpy(g_lastSelected[0].name, name, PLUGIN_NAME_SIZE - 1);

    YotaData_Write(YOTADATA_SECTION_LAST_SELECTED, g_lastSelected, count * sizeof(LastSelected));
}

// dirPath: "/luma/plugins/<tid>/" (with the trailing slash), only to read the old file
static void     ReadLastSelected(u64 tid, const char *dirPath, char *out, u32 outSize)
{
    u32 count = LoadLastSelected();

    out[0] = 0;
    for (u32 i = 0; i < count; ++i)
    {
        if (g_lastSelected[i].titleId == tid)
        {
            strncpy(out, g_lastSelected[i].name, outSize - 1);
            out[outSize - 1] = 0;
            return;
        }
    }

    // Not there yet: take the old last_selected.txt, and move it into the data file
    ReadLegacyLastSelected(dirPath, out, outSize);
    if (out[0])
        WriteLastSelected(tid, out);
}

// ---------------------------------------------------------------------------
//  Pending plugin update: /luma/plugins/pending_update.bin
//  A plugin (e.g. its updater) downloads the new version next to itself
//  (with an extension that isn't .3gx) and asks us to swap it in the next time
//  a plugin is loaded, when nobody has the old file open anymore.
// ---------------------------------------------------------------------------
#define PENDING_UPDATE_MAGIC    (0x44505550) /* "PUPD" */

typedef struct
{
    u32     magic;
    char    src[256];
    char    dst[256];
}   PendingUpdate;

static const char  *g_pendingUpdatePath = "/luma/plugins/pending_update.bin";
static PendingUpdate g_pendingUpdate;
static char         g_pendingBakPath[256 + 4];

static bool     EndsWithNoCase(const char *str, const char *suffix)
{
    u32 len = strlen(str), slen = strlen(suffix);

    return len >= slen && CompareNoCase(str + len - slen, suffix) == 0;
}

// Only allow files of the plugins folders, so a plugin can't use this to move system files around
static bool     IsValidPluginFilePath(const char *path)
{
    static const char *root = "/luma/plugins/";
    u32 len = strnlen(path, 256);

    if (len == 0 || len >= 256 - 4) // keep room for ".bak"
        return false;
    // /YotaFiles/ itself only (the build for any title and its update), not its sub folders
    if (strncmp(path, root, strlen(root)) != 0
        && (strncmp(path, g_anyTitleDir, strlen(g_anyTitleDir)) != 0 || strchr(path + strlen(g_anyTitleDir), '/') != NULL))
        return false;
    if (strstr(path, "..") != NULL || strchr(path, '\\') != NULL)
        return false;
    return true;
}

Result  PluginLoader__SetPendingUpdate(const char *src, const char *dst)
{
    PendingUpdate   *pending = &g_pendingUpdate;
    IFile           file;
    u64             total = 0;
    Result          res;

    if (src == NULL || dst == NULL || strnlen(src, 256) >= 256 || strnlen(dst, 256) >= 256)
        return MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, RD_INVALID_COMBINATION);

    // dst must be a plugin, src must not look like one (or the selection menu would list it)
    if (!IsValidPluginFilePath(src) || !IsValidPluginFilePath(dst)
        || !EndsWithNoCase(dst, ".3gx") || EndsWithNoCase(src, ".3gx") || strcmp(src, dst) == 0)
        return MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, RD_INVALID_COMBINATION);

    memset(pending, 0, sizeof(PendingUpdate));
    pending->magic = PENDING_UPDATE_MAGIC;
    strcpy(pending->src, src);
    strcpy(pending->dst, dst);

    res = IFile_Open(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, g_pendingUpdatePath),
                     FS_OPEN_CREATE | FS_OPEN_WRITE);
    if (R_FAILED(res))
        return res;

    IFile_SetSize(&file, sizeof(PendingUpdate));
    res = IFile_Write(&file, &total, pending, sizeof(PendingUpdate), FS_WRITE_FLUSH);
    IFile_Close(&file);

    if (R_SUCCEEDED(res) && total != sizeof(PendingUpdate))
        res = MAKERESULT(RL_PERMANENT, RS_INVALIDSTATE, RM_LDR, RD_NO_DATA);
    return res;
}

static void     ApplyPendingUpdate(void)
{
    PendingUpdate   *pending = &g_pendingUpdate;
    FS_Archive      sdmc = 0;
    Handle          handle = 0;
    IFile           file;
    u64             total = 0;
    bool            valid;

    if (R_FAILED(IFile_Open(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, g_pendingUpdatePath), FS_OPEN_READ)))
        return; // Nothing pending (the usual case)

    memset(pending, 0, sizeof(PendingUpdate));
    valid = R_SUCCEEDED(IFile_Read(&file, &total, pending, sizeof(PendingUpdate))) && total == sizeof(PendingUpdate);
    IFile_Close(&file);

    pending->src[255] = pending->dst[255] = 0;
    valid = valid && pending->magic == PENDING_UPDATE_MAGIC
            && IsValidPluginFilePath(pending->src) && IsValidPluginFilePath(pending->dst)
            && EndsWithNoCase(pending->dst, ".3gx") && !EndsWithNoCase(pending->src, ".3gx");

    if (R_FAILED(FSUSER_OpenArchive(&sdmc, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""))))
        return;

    // Remove the request first: if anything goes wrong we must not retry on every boot
    FSUSER_DeleteFile(sdmc, fsMakePath(PATH_ASCII, g_pendingUpdatePath));

    // The new file must exist
    if (valid && R_FAILED(FSUSER_OpenFile(&handle, sdmc, fsMakePath(PATH_ASCII, pending->src), FS_OPEN_READ, 0)))
        valid = false;
    if (handle)
        FSFILE_Close(handle);

    if (valid)
    {
        FS_Path srcPath = fsMakePath(PATH_ASCII, pending->src);
        FS_Path dstPath = fsMakePath(PATH_ASCII, pending->dst);
        FS_Path bakPath;
        bool    hadOld;

        strcpy(g_pendingBakPath, pending->dst);
        strcat(g_pendingBakPath, ".bak");
        bakPath = fsMakePath(PATH_ASCII, g_pendingBakPath);

        // dst -> dst.bak, src -> dst, then remove dst.bak (roll back on failure)
        FSUSER_DeleteFile(sdmc, bakPath);
        hadOld = R_SUCCEEDED(FSUSER_RenameFile(sdmc, dstPath, sdmc, bakPath));

        if (R_SUCCEEDED(FSUSER_RenameFile(sdmc, srcPath, sdmc, dstPath)))
            FSUSER_DeleteFile(sdmc, bakPath);
        else if (hadOld)
            FSUSER_RenameFile(sdmc, bakPath, sdmc, dstPath);
    }

    FSUSER_CloseArchive(sdmc);
}

// The menu font only has ASCII: drop strings that can't be drawn properly
// (the file name is shown instead), and trim spaces/line breaks around them
static void     MakeDisplayable(char *str)
{
    char *start = str, *end;

    for (char *c = str; *c; ++c)
    {
        if ((u8)*c >= 0x80)
        {
            str[0] = 0;
            return;
        }
        if (*c < 0x20)
            *c = ' ';
    }

    while (*start == ' ')
        ++start;
    end = start + strlen(start);
    while (end > start && end[-1] == ' ')
        --end;
    *end = 0;
    memmove(str, start, end - start + 1);
}

// Read the title, author and version of a .3gx (path: full path of the file)
static void     ReadPluginFileInfo(const char *path, PluginFileInfo *info)
{
    IFile   file;
    u16     headerSize = 0;

    memset(info, 0, sizeof(PluginFileInfo));

    if (R_FAILED(IFile_Open(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, path), FS_OPEN_READ)))
        return;

    if (R_SUCCEEDED(Check_3gx_Magic(&file, &headerSize))
        && R_SUCCEEDED(Read_3gx_Header(&file, &g_infoHeader, headerSize)))
    {
        _3gx_Infos *infos = &g_infoHeader.infos;

        info->version = g_infoHeader.version;
        if (infos->titleLen)
            Read_3gx_String(&file, (u32)infos->titleMsg, infos->titleLen, info->title, sizeof(info->title));
        if (infos->authorLen)
            Read_3gx_String(&file, (u32)infos->authorMsg, infos->authorLen, info->author, sizeof(info->author));

        MakeDisplayable(info->title);
        MakeDisplayable(info->author);
    }

    IFile_Close(&file);
}

// Copy str into out, cut with "..." so it fits in maxChars characters
static void     FitString(char *out, u32 outSize, const char *str, u32 maxChars)
{
    u32 len = strlen(str);

    if (maxChars >= outSize)
        maxChars = outSize - 1;

    if (len <= maxChars)
    {
        strcpy(out, str);
        return;
    }

    memcpy(out, str, maxChars - 3);
    strcpy(out + maxChars - 3, "...");
}

// True only on the frame the key goes from released to pressed (no auto-repeat)
static inline bool isPressed(u32 held, u32 prevHeld, u32 key)
{
    return (held & key) && !(prevHeld & key);
}

// Shows a list of the plugins and lets the user pick one.
// Returns the index in g_pluginNames of the chosen plugin, or -1 if cancelled.
static s32  SelectPluginFile(u64 tid, const u8 *order, u32 count, u32 initialCursor)
{
    char    buffer[64];
    char    line[64];
    u32     posX;
    u32     cursor = initialCursor < count ? initialCursor : 0;
    u32     held = 0;
    u32     prevHeld = 0;
    s32     selected = -1;
    bool    redraw = true;

    menuEnter();
    Draw_Lock();

    // Don't take the A press used to launch the game as a selection
    do
    {
        waitInputWithTimeoutEx(&held, 1);
    } while ((held & KEY_A) && !preTerminationRequested && !menuShouldExit);

    prevHeld = held;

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
                const PluginFileInfo *info = &g_pluginInfos[order[i]];
                char    version[40] = "";
                u32     versionLen = 0;

                // "Title  v1.2.3" (the file name if the plugin has no displayable title)
                if (info->version)
                {
                    sprintf(version, " v%lu.%lu.%lu", GET_VERSION_MAJOR(info->version),
                            GET_VERSION_MINOR(info->version), GET_VERSION_REVISION(info->version));
                    versionLen = strlen(version);
                }

                FitString(line, sizeof(line), info->title[0] ? info->title : g_pluginNames[order[i]],
                          PLUGIN_MENU_NAME_CHARS - versionLen);

                if (i == cursor)
                    Draw_DrawCharacter(10, posY, COLOR_TITLE, '>');
                Draw_DrawString(30, posY, i == cursor ? COLOR_GREEN : COLOR_WHITE, line);
                posX = 30 + strlen(line) * SPACING_X; // Draw_DrawString returns the Y position
                if (versionLen)
                    Draw_DrawString(posX, posY, COLOR_PLUGIN_VERSION, version);
            }

            // Details of the plugin under the cursor
            {
                const PluginFileInfo *info = &g_pluginInfos[order[cursor]];
                char    text[PLUGIN_NAME_SIZE + 8];

                snprintf(text, sizeof(text), "File: %s", g_pluginNames[order[cursor]]);
                FitString(line, sizeof(line), text, PLUGIN_MENU_DETAIL_CHARS);
                Draw_DrawString(10, 190, COLOR_WHITE, line);

                if (info->author[0])
                {
                    snprintf(text, sizeof(text), "Author: %s", info->author);
                    FitString(line, sizeof(line), text, PLUGIN_MENU_DETAIL_CHARS);
                    Draw_DrawString(10, 200, COLOR_WHITE, line);
                }
            }

            Draw_DrawString(10, 220, COLOR_TITLE, "[A] Load   [B] Start without plugin");
            redraw = false;
        }

        // Poll the held keys and only react on the press edge (isPressed),
        // so holding the D-Pad doesn't scroll past the wanted plugin
        waitInputWithTimeoutEx(&held, 1);
        u32 now = held;
        u32 before = prevHeld;
        prevHeld = now;

        if (isPressed(now, before, KEY_A))
        {
            selected = order[cursor];
            break;
        }

        if (isPressed(now, before, KEY_B))
            break;

        if (isPressed(now, before, KEY_DOWN))
        {
            cursor = cursor + 1 >= count ? 0 : cursor + 1;
            redraw = true;
        }
        else if (isPressed(now, before, KEY_UP))
        {
            cursor = cursor == 0 ? count - 1 : cursor - 1;
            redraw = true;
        }
        else if (isPressed(now, before, KEY_RIGHT))
        {
            cursor = cursor + PLUGIN_MENU_VISIBLE >= count ? count - 1 : cursor + PLUGIN_MENU_VISIBLE;
            redraw = true;
        }
        else if (isPressed(now, before, KEY_LEFT))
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
    else
    {
        // Put the cursor on the plugin chosen last time for this title
        static char lastName[PLUGIN_NAME_SIZE];
        u32         initialCursor = 0;

        // Title / author / version of each plugin for the menu
        {
            static char filePath[256];
            u32         dirLen = strlen(g_path);

            for (u32 i = 0; i < count; ++i)
            {
                memset(&g_pluginInfos[i], 0, sizeof(PluginFileInfo));
                if (dirLen + strlen(g_pluginNames[i]) >= sizeof(filePath))
                    continue;
                strcpy(filePath, g_path);
                strcat(filePath, g_pluginNames[i]);
                ReadPluginFileInfo(filePath, &g_pluginInfos[i]);
            }
        }

        ReadLastSelected(tid, g_path, lastName, sizeof(lastName));
        for (u32 i = 0; lastName[0] && i < count; ++i)
        {
            if (strcmp(g_pluginNames[order[i]], lastName) == 0)
            {
                initialCursor = i;
                break;
            }
        }

        if ((selected = SelectPluginFile(tid, order, count, initialCursor)) < 0)
            return RES_PLUGIN_SELECT_CANCELLED;

        if (strcmp(g_pluginNames[selected], lastName) != 0)
            WriteLastSelected(tid, g_pluginNames[selected]);
    }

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
        // No plugin for this title: the build made for any game, if it's there
        if (!OpenFile(plugin, g_anyTitlePath))
        {
            PluginLoaderCtx.pluginPath = g_anyTitlePath;
            return 0;
        }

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

    // A plugin asked to replace its file with a newer version: do it now, before opening it
    ApplyPendingUpdate();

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
