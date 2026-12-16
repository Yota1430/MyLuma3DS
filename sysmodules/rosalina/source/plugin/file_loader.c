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
    bool    compatible;                 ///< The game is in its targets (or it has none)
    bool    hasPrev;                    ///< <name>.3gx.prev exists (previous version, see ApplyPendingUpdate)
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
static char         g_pendingPrevPath[256 + 5];

// The file replaced by a pending update is kept as <name>.3gx.prev (the 3gx menu can swap it back)
static const char  *g_prevSuffix = ".prev";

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

    if (len == 0 || len >= 256 - 5) // keep room for ".prev"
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

static bool     FileExists(const char *path);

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

    // The new file must exist
    if (valid && R_FAILED(FSUSER_OpenFile(&handle, sdmc, fsMakePath(PATH_ASCII, pending->src), FS_OPEN_READ, 0)))
        valid = false;
    if (handle)
        FSFILE_Close(handle);

    if (valid)
    {
        FS_Path srcPath = fsMakePath(PATH_ASCII, pending->src);
        FS_Path dstPath = fsMakePath(PATH_ASCII, pending->dst);
        FS_Path prevPath;
        bool    hadOld;

        strcpy(g_pendingPrevPath, pending->dst);
        strcat(g_pendingPrevPath, g_prevSuffix);
        prevPath = fsMakePath(PATH_ASCII, g_pendingPrevPath);

        // dst -> dst.prev (kept), src -> dst (roll back on failure).
        // If a power cut stopped this between the two renames, dst is missing and dst.prev is the old file:
        // keep it and only finish the second rename (the request is still there)
        hadOld = false;
        if (FileExists(pending->dst))
        {
            FSUSER_DeleteFile(sdmc, prevPath);
            hadOld = R_SUCCEEDED(FSUSER_RenameFile(sdmc, dstPath, sdmc, prevPath));
        }

        if (R_FAILED(FSUSER_RenameFile(sdmc, srcPath, sdmc, dstPath)) && hadOld)
            FSUSER_RenameFile(sdmc, prevPath, sdmc, dstPath);
    }

    // Done (or impossible): remove the request, so it isn't retried on every boot
    FSUSER_DeleteFile(sdmc, fsMakePath(PATH_ASCII, g_pendingUpdatePath));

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

static bool     FileExists(const char *path)
{
    IFile   file;

    if (R_FAILED(IFile_Open(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, path), FS_OPEN_READ)))
        return false;
    IFile_Close(&file);
    return true;
}

static char     g_prevPath[256 + 5];
static char     g_swapPath[256 + 5];

// path + ".prev" into g_prevPath (false if too long)
static bool     MakePrevPath(const char *path)
{
    if (strlen(path) + strlen(g_prevSuffix) >= sizeof(g_prevPath))
        return false;
    strcpy(g_prevPath, path);
    strcat(g_prevPath, g_prevSuffix);
    return true;
}

// Swap <name>.3gx and <name>.3gx.prev (going back to the previous version, or forward again)
static bool     SwapWithPrevious(const char *path)
{
    FS_Archive  sdmc = 0;
    bool        ok = false;

    if (!MakePrevPath(path) || strlen(path) + 5 >= sizeof(g_swapPath))
        return false;
    strcpy(g_swapPath, path);
    strcat(g_swapPath, ".swap");

    if (R_FAILED(FSUSER_OpenArchive(&sdmc, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""))))
        return false;

    FS_Path cur = fsMakePath(PATH_ASCII, path);
    FS_Path prev = fsMakePath(PATH_ASCII, g_prevPath);
    FS_Path tmp = fsMakePath(PATH_ASCII, g_swapPath);

    // cur -> tmp, prev -> cur, tmp -> prev (undo what was done on failure)
    FSUSER_DeleteFile(sdmc, tmp);
    if (R_SUCCEEDED(FSUSER_RenameFile(sdmc, cur, sdmc, tmp)))
    {
        if (R_SUCCEEDED(FSUSER_RenameFile(sdmc, prev, sdmc, cur)))
        {
            if (R_SUCCEEDED(FSUSER_RenameFile(sdmc, tmp, sdmc, prev)))
                ok = true;
            else
            {
                FSUSER_RenameFile(sdmc, cur, sdmc, prev);
                FSUSER_RenameFile(sdmc, tmp, sdmc, cur);
            }
        }
        else
            FSUSER_RenameFile(sdmc, tmp, sdmc, cur);
    }

    FSUSER_CloseArchive(sdmc);
    return ok;
}

// Read the title, author and version of a .3gx (path: full path of the file),
// and whether it's made for the title tid
static void     ReadPluginFileInfo(const char *path, u64 tid, PluginFileInfo *info)
{
    IFile   file;
    u16     headerSize = 0;

    memset(info, 0, sizeof(PluginFileInfo));
    info->compatible = true;
    info->hasPrev = MakePrevPath(path) && FileExists(g_prevPath);

    if (R_FAILED(IFile_Open(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, path), FS_OPEN_READ)))
        return;

    if (R_SUCCEEDED(Check_3gx_Magic(&file, &headerSize))
        && R_SUCCEEDED(Read_3gx_Header(&file, &g_infoHeader, headerSize)))
    {
        _3gx_Infos *infos = &g_infoHeader.infos;
        bool        compatible = true;

        if (R_SUCCEEDED(Read_3gx_IsTargetCompatible(&file, &g_infoHeader, (u32)tid, &compatible)))
            info->compatible = compatible;
        // A plugin for every game (no targets) may still say which game it's made for (e.g. Yota Plugin)
        if (info->compatible && R_SUCCEEDED(Read_3gx_IsMadeFor(&file, &g_infoHeader, (u32)tid, &compatible)))
            info->compatible = compatible;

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

// ---------------------------------------------------------------------------
//  Safe start (fork extension)
//  - SELECT held when the game starts: the 3gx menu is shown, even for one plugin
//  - A plugin that didn't get past its first seconds of play (the console froze
//    or crashed, then was rebooted): the same menu, the next time this game starts
//  Section CRASH_GUARD of /luma/YotaLuma3DS_Data.bin: the plugin being watched
// ---------------------------------------------------------------------------
#define CRASH_GUARD_MS      (20 * 1000) // Time of play after which the plugin is fine
#define CRASH_GUARD_GAP_MS  1000        // Bigger gap between two ticks: sleep / Rosalina busy, not counted

typedef enum
{
    MENU_NORMAL = 0,        ///< Several plugins in the folder
    MENU_SAFE_KEY,          ///< SELECT was held
    MENU_STOPPED_EARLY,     ///< The plugin of the last start stopped early
}   MenuReason;

typedef struct
{
    u64     titleId;
    char    path[256];
}   CrashGuard;

static CrashGuard   g_crashGuard;       // Used by the plugin loader thread only
static vu32         g_guardActive;      // Set by the plugin loader thread, cleared by the menu thread
static u32          g_guardElapsedMs;
static u32          g_guardLastMs;

static inline u32   NowMs(void)
{
    return (u32)(svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000));
}

// The last start of tid stopped early: its plugin's path in out
static bool     ReadCrashGuard(u64 tid, char *out, u32 outSize)
{
    memset(&g_crashGuard, 0, sizeof(CrashGuard));
    if (YotaData_Read(YOTADATA_SECTION_CRASH_GUARD, &g_crashGuard, sizeof(CrashGuard)) != sizeof(CrashGuard)
        || g_crashGuard.titleId != tid)
        return false;

    g_crashGuard.path[sizeof(g_crashGuard.path) - 1] = 0;
    strncpy(out, g_crashGuard.path, outSize - 1);
    out[outSize - 1] = 0;
    return true;
}

static void     ClearCrashGuard(void)
{
    g_guardActive = 0;
    YotaData_Write(YOTADATA_SECTION_CRASH_GUARD, NULL, 0);
}

static void     StartCrashGuard(u64 tid, const char *path)
{
    memset(&g_crashGuard, 0, sizeof(CrashGuard));
    g_crashGuard.titleId = tid;
    strncpy(g_crashGuard.path, path, sizeof(g_crashGuard.path) - 1);

    g_guardActive = 0;
    if (R_FAILED(YotaData_Write(YOTADATA_SECTION_CRASH_GUARD, &g_crashGuard, sizeof(CrashGuard))))
        return;

    g_guardElapsedMs = 0;
    g_guardLastMs = NowMs();
    g_guardActive = 1;
}

void    PluginLoader__CrashGuardTick(void)
{
    if (!g_guardActive)
        return;

    u32 now = NowMs();
    u32 gap = now - g_guardLastMs;

    g_guardLastMs = now;

    // Only the time the game is played (not in the HOME Menu)
    if (PLG__GetConfigMemoryStatus() != PLG_CFG_RUNNING || gap > CRASH_GUARD_GAP_MS)
        return;

    g_guardElapsedMs += gap;
    if (g_guardElapsedMs >= CRASH_GUARD_MS)
        ClearCrashGuard();
}

void    PluginLoader__CrashGuardOnExit(void)
{
    if (g_guardActive)
        ClearCrashGuard();
}

// dir (with the trailing slash) + name into out
static bool     JoinPath(char *out, u32 outSize, const char *dir, const char *name)
{
    if (strlen(dir) + strlen(name) >= outSize)
        return false;
    strcpy(out, dir);
    strcat(out, name);
    return true;
}

// ---------------------------------------------------------------------------
//  Order of the 3gx menu, changed with X (section PLUGIN_SORT: the same for every title)
// ---------------------------------------------------------------------------
typedef enum
{
    SORT_FILE_NAME = 0,
    SORT_TITLE,
    SORT_NEWEST_VERSION,
    SORT_FOR_THIS_GAME,
    SORT_COUNT
}   PluginSort;

static const char  *g_sortNames[SORT_COUNT] = { "File name", "Title", "Newest version", "For this game first" };

// < 0: plugin a (index in g_pluginNames) comes first. Same place: by file name
static int      ComparePlugins(u32 a, u32 b, u32 sort)
{
    const PluginFileInfo *infoA = &g_pluginInfos[a];
    const PluginFileInfo *infoB = &g_pluginInfos[b];
    int     diff = 0;

    switch (sort)
    {
        case SORT_TITLE:
            diff = CompareNoCase(infoA->title[0] ? infoA->title : g_pluginNames[a], infoB->title[0] ? infoB->title : g_pluginNames[b]);
            break;
        case SORT_NEWEST_VERSION:
            diff = infoA->version == infoB->version ? 0 : (infoA->version > infoB->version ? -1 : 1);
            break;
        case SORT_FOR_THIS_GAME:
            diff = (int)infoB->compatible - (int)infoA->compatible;
            break;
        default:
            break;
    }

    return diff != 0 ? diff : CompareNoCase(g_pluginNames[a], g_pluginNames[b]);
}

static void     SortPlugins(u8 *order, u32 count, u32 sort)
{
    for (u32 i = 1; i < count; ++i)
    {
        u8  index = order[i];
        u32 pos = i;

        while (pos > 0 && ComparePlugins(order[pos - 1], index, sort) > 0)
        {
            order[pos] = order[pos - 1];
            --pos;
        }
        order[pos] = index;
    }
}

// Place of the plugin index (in g_pluginNames) in order (0 if not there)
static u32      FindInOrder(const u8 *order, u32 count, s32 index)
{
    for (u32 i = 0; i < count; ++i)
    {
        if (order[i] == index)
            return i;
    }
    return 0;
}

// Shows a list of the plugins of the folder g_path and lets the user pick one.
// initialIndex: plugin (index in g_pluginNames) under the cursor at first, -1 for the first one.
// stoppedPath: plugin that stopped early last time (MENU_STOPPED_EARLY), else NULL.
// Returns the index in g_pluginNames of the chosen plugin, or -1 if cancelled.
static s32  SelectPluginFile(u64 tid, u8 *order, u32 count, s32 initialIndex, MenuReason reason, const char *stoppedPath)
{
    static char filePath[256];
    char    buffer[64];
    char    line[64];
    u32     posX;
    u32     cursor;
    u32     sort = SORT_FILE_NAME;
    bool    sortChanged = false;
    u32     held = 0;
    u32     prevHeld = 0;
    s32     selected = -1;
    bool    redraw = true;
    s32     swapResult = 0;     // Shown under the details until the cursor moves: 1 swapped, -1 failed

    // The order chosen last time, then the cursor on the plugin chosen last time
    if (YotaData_Read(YOTADATA_SECTION_PLUGIN_SORT, &sort, sizeof(sort)) != sizeof(sort) || sort >= SORT_COUNT)
        sort = SORT_FILE_NAME;
    SortPlugins(order, count, sort);
    cursor = initialIndex >= 0 ? FindInOrder(order, count, initialIndex) : 0;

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
        const PluginFileInfo *current = &g_pluginInfos[order[cursor]];

        if (redraw)
        {
            Draw_ClearFramebuffer();
            Draw_FlushFramebuffer();

            Draw_DrawString(10, 10, COLOR_TITLE, "Plugin loader");
            sprintf(buffer, "%lu/%lu", cursor + 1, count);
            Draw_DrawString(SCREEN_BOT_WIDTH - 10 - SPACING_X * strlen(buffer), 10, COLOR_TITLE, buffer);

            if (reason == MENU_STOPPED_EARLY)
            {
                sprintf(buffer, "Last start stopped early (%016llX).", tid);
                Draw_DrawString(10, 30, COLOR_RED, buffer);
            }
            else if (reason == MENU_SAFE_KEY)
            {
                sprintf(buffer, "Safe mode (%016llX).", tid);
                Draw_DrawString(10, 30, COLOR_WHITE, buffer);
            }
            else
            {
                sprintf(buffer, "Several plugins found for %016llX.", tid);
                Draw_DrawString(10, 30, COLOR_WHITE, buffer);
            }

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
                u32     color = i == cursor ? COLOR_GREEN : COLOR_WHITE;

                // Not made for this game: grayed out
                if (!info->compatible)
                    color = COLOR_PLUGIN_VERSION;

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
                Draw_DrawString(30, posY, color, line);
                posX = 30 + strlen(line) * SPACING_X; // Draw_DrawString returns the Y position
                if (versionLen)
                    Draw_DrawString(posX, posY, COLOR_PLUGIN_VERSION, version);
            }

            // Details of the plugin under the cursor
            {
                char    text[PLUGIN_NAME_SIZE + 8];
                bool    isStopped = stoppedPath && JoinPath(filePath, sizeof(filePath), g_path, g_pluginNames[order[cursor]])
                                    && strcmp(filePath, stoppedPath) == 0;

                snprintf(text, sizeof(text), "File: %s", g_pluginNames[order[cursor]]);
                FitString(line, sizeof(line), text, PLUGIN_MENU_DETAIL_CHARS);
                Draw_DrawString(10, 190, COLOR_WHITE, line);

                if (current->author[0])
                {
                    snprintf(text, sizeof(text), "Author: %s", current->author);
                    FitString(line, sizeof(line), text, PLUGIN_MENU_DETAIL_CHARS);
                    Draw_DrawString(10, 200, COLOR_WHITE, line);
                }

                if (swapResult > 0)
                    Draw_DrawString(10, 210, COLOR_GREEN, "Swapped with the .prev file.");
                else if (swapResult < 0)
                    Draw_DrawString(10, 210, COLOR_RED, "Couldn't swap the files.");
                else if (!current->compatible)
                    Draw_DrawString(10, 210, COLOR_RED, "Not made for this game.");
                else if (isStopped)
                    Draw_DrawString(10, 210, COLOR_RED, "This plugin stopped early last time.");
            }

            if (current->hasPrev)
                Draw_DrawString(10, 220, COLOR_TITLE, "[A] Load  [B] No plugin  [Y] Swap with .prev");
            else
                Draw_DrawString(10, 220, COLOR_TITLE, "[A] Load   [B] Start without plugin");

            if (count > 1)
            {
                sprintf(buffer, "[X] Sort: %s", g_sortNames[sort]);
                Draw_DrawString(10, 230, COLOR_TITLE, buffer);
            }
            redraw = false;
        }

        // Poll the held keys and only react on the press edge (isPressed),
        // so holding the D-Pad doesn't scroll past the wanted plugin
        waitInputWithTimeoutEx(&held, 1);
        u32 now = held;
        u32 before = prevHeld;
        u32 oldCursor = cursor;
        prevHeld = now;

        if (isPressed(now, before, KEY_A))
        {
            selected = order[cursor];
            break;
        }

        if (isPressed(now, before, KEY_B))
            break;

        if (isPressed(now, before, KEY_Y) && current->hasPrev)
        {
            u32 index = order[cursor];

            swapResult = JoinPath(filePath, sizeof(filePath), g_path, g_pluginNames[index]) && SwapWithPrevious(filePath) ? 1 : -1;
            if (swapResult > 0)
                ReadPluginFileInfo(filePath, tid, &g_pluginInfos[index]);
            redraw = true;
        }
        else if (isPressed(now, before, KEY_X) && count > 1)
        {
            // Next order, the cursor stays on the same plugin
            u8  index = order[cursor];

            sort = (sort + 1) % SORT_COUNT;
            sortChanged = true;
            SortPlugins(order, count, sort);
            cursor = FindInOrder(order, count, index);
            oldCursor = cursor;
            redraw = true;
        }
        else if (isPressed(now, before, KEY_DOWN))
            cursor = cursor + 1 >= count ? 0 : cursor + 1;
        else if (isPressed(now, before, KEY_UP))
            cursor = cursor == 0 ? count - 1 : cursor - 1;
        else if (isPressed(now, before, KEY_RIGHT))
            cursor = cursor + PLUGIN_MENU_VISIBLE >= count ? count - 1 : cursor + PLUGIN_MENU_VISIBLE;
        else if (isPressed(now, before, KEY_LEFT))
            cursor = cursor < PLUGIN_MENU_VISIBLE ? 0 : cursor - PLUGIN_MENU_VISIBLE;

        if (cursor != oldCursor)
        {
            swapResult = 0;
            redraw = true;
        }
    }

    Draw_ClearFramebuffer();
    Draw_FlushFramebuffer();
    Draw_Unlock();
    menuLeave();

    if (sortChanged)
        YotaData_Write(YOTADATA_SECTION_PLUGIN_SORT, &sort, sizeof(sort));

    return selected;
}

// A swap (SwapWithPrevious) stopped by a power cut leaves <name>.3gx.swap, and <name>.3gx or
// <name>.3gx.prev missing: put the file back where it is missing. dirPath ends with '/'
static void     RecoverInterruptedSwaps(FS_Archive sdmc, const char *dirPath)
{
    static char         names[4][PLUGIN_NAME_SIZE];
    static char         swapPath[256 + 5];
    static char         basePath[256 + 5];
    Handle              dir = 0;
    u32                 entriesNb = 0, found = 0;

    if (R_FAILED(FSUSER_OpenDirectory(&dir, sdmc, fsMakePath(PATH_ASCII, dirPath))))
        return;

    while (found < 4 && R_SUCCEEDED(FSDIR_Read(dir, &entriesNb, 10, g_entries)) && entriesNb != 0)
    {
        for (u32 i = 0; i < entriesNb && found < 4; ++i)
        {
            char    *name = names[found];
            int     units;

            if (g_entries[i].attributes & 1)
                continue;
            units = utf16_to_utf8((u8 *)name, g_entries[i].name, PLUGIN_NAME_SIZE - 1);
            if (units <= 0)
                continue;
            name[units] = 0;
            if (EndsWithNoCase(name, ".3gx.swap"))
                ++found;
        }
    }
    FSDIR_Close(dir);

    for (u32 i = 0; i < found; ++i)
    {
        if (strlen(dirPath) + strlen(names[i]) >= sizeof(swapPath))
            continue;
        strcpy(swapPath, dirPath);
        strcat(swapPath, names[i]);
        strcpy(basePath, swapPath);
        basePath[strlen(basePath) - 5] = 0; // drop ".swap"

        FS_Path swap = fsMakePath(PATH_ASCII, swapPath);

        if (!FileExists(basePath))
            FSUSER_RenameFile(sdmc, swap, sdmc, fsMakePath(PATH_ASCII, basePath));
        else if (MakePrevPath(basePath) && !FileExists(g_prevPath))
            FSUSER_RenameFile(sdmc, swap, sdmc, fsMakePath(PATH_ASCII, g_prevPath));
    }
}

// Title / author / version of the plugins of the folder g_path, for the menu
static void     ReadPluginFileInfos(u64 tid, u32 count)
{
    static char filePath[256];

    for (u32 i = 0; i < count; ++i)
    {
        memset(&g_pluginInfos[i], 0, sizeof(PluginFileInfo));
        g_pluginInfos[i].compatible = true;
        if (JoinPath(filePath, sizeof(filePath), g_path, g_pluginNames[i]))
            ReadPluginFileInfo(filePath, tid, &g_pluginInfos[i]);
    }
}

static Result   FindPluginFile(u64 tid, MenuReason reason, const char *stoppedPath)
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
    RecoverInterruptedSwaps(sdmcArchive, g_path);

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

    if (count == 1 && reason == MENU_NORMAL)
        selected = order[0];
    else
    {
        // Put the cursor on the plugin chosen last time for this title
        static char lastName[PLUGIN_NAME_SIZE];
        s32         initialIndex = -1;

        ReadPluginFileInfos(tid, count);

        ReadLastSelected(tid, g_path, lastName, sizeof(lastName));
        for (u32 i = 0; lastName[0] && i < count; ++i)
        {
            if (strcmp(g_pluginNames[order[i]], lastName) == 0)
            {
                initialIndex = order[i];
                break;
            }
        }

        if ((selected = SelectPluginFile(tid, order, count, initialIndex, reason, stoppedPath)) < 0)
            return RES_PLUGIN_SELECT_CANCELLED;

        if (count > 1 && strcmp(g_pluginNames[selected], lastName) != 0)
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

// The menu for one plugin outside of the title's folder (path: full path). False if cancelled.
static bool     SelectSinglePluginFile(u64 tid, const char *path, MenuReason reason, const char *stoppedPath)
{
    const char *name = strrchr(path, '/');
    u8          order[1] = { 0 };
    u32         dirLen;

    if (name == NULL || strlen(name + 1) >= PLUGIN_NAME_SIZE)
        return true;

    ++name;
    dirLen = name - path;
    memcpy(g_path, path, dirLen);
    g_path[dirLen] = 0;
    strcpy(g_pluginNames[0], name);

    ReadPluginFileInfos(tid, 1);
    return SelectPluginFile(tid, order, 1, 0, reason, stoppedPath) >= 0;
}

static Result   OpenFile(IFile *file, const char *path)
{
    return IFile_Open(file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, path), FS_OPEN_READ);
}

static Result   OpenPluginFile(u64 tid, IFile *plugin, MenuReason reason, const char *stoppedPath)
{
    Result res = FindPluginFile(tid, reason, stoppedPath);

    // The user chose to start the game without a plugin
    if (res == RES_PLUGIN_SELECT_CANCELLED)
        return -1;

    if (R_FAILED(res) || OpenFile(plugin, g_path))
    {
        // No plugin for this title: the build made for any game if it's there, else default.3gx
        const char *path = FileExists(g_anyTitlePath) ? g_anyTitlePath : g_defaultPath;

        // The menu of the safe start wasn't shown yet (no folder for this title)
        if (reason != MENU_NORMAL && R_FAILED(res) && FileExists(path)
            && !SelectSinglePluginFile(tid, path, reason, stoppedPath))
            return -1;

        if (OpenFile(plugin, path))
            return -1;

        PluginLoaderCtx.pluginPath = path;
        if (path == g_defaultPath)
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
    bool                guarded = false;    // Watched for its first seconds of play (safe start)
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
    ctx->isLegacyPlugin = false;
    ctx->isLegacyRawPlugin = false;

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
        static char stoppedPath[256];
        MenuReason  reason = MENU_NORMAL;
        u32         keys = HID_PAD;

        // Safe start (not for homebrew: most of them don't take a plugin)
        if (!isHomebrew)
        {
            if (ReadCrashGuard(tid, stoppedPath, sizeof(stoppedPath)))
                reason = MENU_STOPPED_EARLY;
            else if ((keys & KEY_SELECT) && !(keys & KEY_L)) // L + SELECT: maybe the Rosalina menu combo
                reason = MENU_SAFE_KEY;
        }

        res = OpenPluginFile(tid, &plugin, reason, reason == MENU_STOPPED_EARLY ? stoppedPath : NULL);

        // Warned once: the choice made in the menu is watched again from here
        if (reason == MENU_STOPPED_EARLY)
            ClearCrashGuard();

        if (R_FAILED(res))
            return false;

        guarded = !isHomebrew;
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
            "Unsupported plugin file\nThis old 3GX format can't be loaded.",
        };
        u32 index = R_MODULE(res) == RM_LDR ? R_DESCRIPTION(res) : 0;

        ctx->error.message = errors[index < sizeof(errors) / sizeof(errors[0]) ? index : 0];
    }

    // Old "3GX$0001" plugin: its header is converted, it has no loading / swap functions
    if (!res) {
        ctx->isLegacyRawPlugin = headerSize == _3GX_LEGACY_RAW_HEADER_SIZE;
        ctx->isLegacyPlugin = headerSize == _3GX_LEGACY_HEADER_SIZE || ctx->isLegacyRawPlugin;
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
        // The default swap functions (BX LR) keep the memory as it is, as the old plugin loader did
        if (ctx->isLegacyPlugin) {
            MemoryBlock__ResetSwapSettings(); // not the swap functions of a plugin that failed to load before
            ctx->isSwapFunctionset = true;
        }
        // The first format doesn't answer the events, and can't be swapped out in the HOME Menu:
        // it maps its hooks (0x01E80000) from its heap once, which must stay where it is
        if (ctx->isLegacyRawPlugin) {
            ctx->eventsSelfManaged = true;
            if (ctx->pluginMemoryStrategy == PLG_STRATEGY_SWAP)
                ctx->pluginMemoryStrategy = PLG_STRATEGY_NONE;
        }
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

    // The first "3GX$0001" format has the PluginHeader of before December 2018:
    //   0x10 pluginSize, 0x14 pluginPathPA, 0x18 isDefaultPlugin, 0x1C - 0x7F reserved, 0x80 config
    if (ctx->isLegacyRawPlugin) {
        u32 *oldHeader = (u32 *)ctx->memblock.memblock;

        memset(&oldHeader[5], 0, 0x80 - 5 * sizeof(u32));
        oldHeader[6] = pluginHeader->isDefaultPlugin;
    }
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

    if (guarded)
        StartCrashGuard(tid, ctx->pluginPath);
    return true;

exitFail:
    IFile_Close(&plugin);
    MemoryBlock__Free();

    return false;
}
