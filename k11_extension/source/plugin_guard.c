#include <string.h>

#include "plugin_guard.h"
#include "globals.h"
#include "kernel.h"
#include "utils.h"

#define GUARD_ERR_DENIED    0xE0C046F8

#define PATH_TYPE_ASCII     3
#define PATH_TYPE_UTF16     4

#define OPEN_WRITE_FLAGS    (2 | 4)

#define ARCHIVE_SDMC            0x00000009
#define ARCHIVE_SDMC_WRITE_ONLY 0x0000000A

#define MAX_SD_ARCHIVES         32

u32 pluginGuardPid = 0;
u32 pluginGuardLevel = 0;
u32 pluginGuardStats[GUARD_STAT_COUNT] = {0};

static u64  sdArchives[MAX_SD_ARCHIVES];
static u32  nbSdArchives = 0;
static bool isAnyArchiveSd = false;

static KAutoObject *guardSession = NULL;

Result  PluginGuard_SetSession(Handle clientSession)
{
    if (guardSession != NULL)
        return 0;

    KAutoObject *object = KProcessHandleTable__ToKAutoObject(handleTableOfProcess(currentCoreContext->objectContext.currentProcess), clientSession);

    if (object == NULL)
        return 0xD8E007F7;
    if (strcmp(classNameOfAutoObject(object), "KClientSession") != 0)
    {
        object->vtable->DecrementReferenceCount(object);
        return 0xD8E007F7;
    }

    guardSession = object;
    return 0;
}

u32     PluginGuard_GetStat(u32 index)
{
    switch (index)
    {
        case GUARD_STAT_HAS_SESSION:
            return guardSession != NULL;
        case GUARD_STAT_IS_WATCHED:
            return pluginGuardPid != 0 && idOfProcess(currentCoreContext->objectContext.currentProcess) == pluginGuardPid;
        case GUARD_STAT_LEVEL:
            return pluginGuardLevel;
        case GUARD_STAT_SD_ARCHIVES:
            return nbSdArchives;
        default:
            return index < GUARD_STAT_COUNT ? pluginGuardStats[index] : 0;
    }
}

bool    PluginGuard_IsCommand(u32 header)
{
    switch (header)
    {
        case 0x80201C2:
        case 0x8030204:
        case 0x8040142:
        case 0x8050244:
        case 0x8060142:
        case 0x8070142:
        case 0x8080202:
        case 0x80A0244:
        case 0x80C00C2:
        case 0x80E0080:
        case 0x8410000:
        case 0x8420040:
        case 0x8430000:
            return true;
        default:
            return false;
    }
}

void    PluginGuard_SetProcess(u32 pid)
{
    KRecursiveLock__Lock(criticalSectionLock);
    nbSdArchives = 0;
    isAnyArchiveSd = false;
    pluginGuardStats[GUARD_STAT_COMMANDS] = 0;
    pluginGuardStats[GUARD_STAT_FS_COMMANDS] = 0;
    pluginGuardStats[GUARD_STAT_ASKED] = 0;
    pluginGuardStats[GUARD_STAT_DENIED] = 0;
    pluginGuardPid = pid;
    KRecursiveLock__Unlock(criticalSectionLock);
}

static inline u64 MakeArchive(const u32 *words)
{
    return words[0] | ((u64)words[1] << 32);
}

static void AddSdArchive(u64 archive)
{
    KRecursiveLock__Lock(criticalSectionLock);
    if (nbSdArchives < MAX_SD_ARCHIVES)
        sdArchives[nbSdArchives++] = archive;
    else
        isAnyArchiveSd = true;
    KRecursiveLock__Unlock(criticalSectionLock);
}

static void RemoveSdArchive(u64 archive)
{
    KRecursiveLock__Lock(criticalSectionLock);
    for (u32 i = 0; i < nbSdArchives; i++)
    {
        if (sdArchives[i] == archive)
        {
            sdArchives[i] = sdArchives[--nbSdArchives];
            break;
        }
    }
    KRecursiveLock__Unlock(criticalSectionLock);
}

static bool IsSdArchive(u64 archive)
{
    bool isFound;

    KRecursiveLock__Lock(criticalSectionLock);
    isFound = isAnyArchiveSd;
    for (u32 i = 0; i < nbSdArchives && !isFound; i++)
        isFound = sdArchives[i] == archive;
    KRecursiveLock__Unlock(criticalSectionLock);
    return isFound;
}

static bool IsSdArchiveId(u32 archiveId)
{
    return archiveId == ARCHIVE_SDMC || archiveId == ARCHIVE_SDMC_WRITE_ONLY;
}

static bool IsWritableNand(u32 archiveId)
{
    return archiveId == 0x1234567D || archiveId == 0x1234567F
        || archiveId == 0x567890AB
        || archiveId == 0x567890AE || archiveId == 0x567890AF;
}

static bool Ask(u32 *cmdbuf, u32 op)
{
    Handle  handle;
    bool    isAllowed;

    pluginGuardStats[GUARD_STAT_ASKED]++;
    if (guardSession == NULL || createHandleForThisProcess(&handle, guardSession) < 0)
        return false;

    cmdbuf[0] = (1 << 16) | ((GUARD_MSG_WORDS - 1) << 6);
    cmdbuf[1] = op;
    isAllowed = SendSyncRequest(handle) >= 0 && (s32)cmdbuf[1] >= 0 && cmdbuf[2] != 0;
    CloseHandle(handle);
    return isAllowed;
}

static bool CheckPath(u32 *cmdbuf, u32 op, bool isSd, u32 type, u32 size, u32 address)
{
    char    *path = (char *)(cmdbuf + 3);
    bool    isCandidate;

    if (type != PATH_TYPE_ASCII && type != PATH_TYPE_UTF16)
        return true;

    memset(path, 0, GUARD_PATH_SIZE);
    if (!GuardPath_Normalize(path, cmdbuf + 2, usrToKernelMemcpy8, (const void *)address, size, type == PATH_TYPE_UTF16))
        return true;

    isCandidate = GuardPath_IsCandidate(path);
    isSd = isSd && pluginGuardLevel >= (op == GUARD_OP_WRITE ? GUARD_LEVEL_ALL : GUARD_LEVEL_DELETE);
    if (!isCandidate && !isSd)
        return true;
    return Ask(cmdbuf, op | (isSd ? GUARD_FLAG_SD : 0) | (isCandidate ? GUARD_FLAG_CANDIDATE : 0));
}

static bool CheckNoPath(u32 *cmdbuf, u32 op)
{
    memset(cmdbuf + 2, 0, 4 + GUARD_PATH_SIZE);
    return Ask(cmdbuf, op);
}

static bool IsAllowed(u32 *cmdbuf)
{
    u32     req[GUARD_MSG_WORDS];
    bool    isAllowed = true;

    if (pluginGuardLevel == GUARD_LEVEL_OFF)
        return true;

    memcpy(req, cmdbuf, sizeof(req));

    switch (req[0])
    {
        case 0x80201C2:
            if (req[6] & OPEN_WRITE_FLAGS)
                isAllowed = CheckPath(cmdbuf, GUARD_OP_WRITE, IsSdArchive(MakeArchive(req + 2)), req[4], req[5], req[9]);
            break;
        case 0x8030204:
            if (!(req[7] & OPEN_WRITE_FLAGS))
                break;
            if (IsWritableNand(req[2]))
                isAllowed = CheckNoPath(cmdbuf, GUARD_OP_NAND);
            else
                isAllowed = CheckPath(cmdbuf, GUARD_OP_WRITE, IsSdArchiveId(req[2]), req[5], req[6], req[12]);
            break;
        case 0x8040142:
            isAllowed = CheckPath(cmdbuf, GUARD_OP_DELETE_FILE, IsSdArchive(MakeArchive(req + 2)), req[4], req[5], req[7]);
            break;
        case 0x8060142:
        case 0x8070142:
            isAllowed = CheckPath(cmdbuf, GUARD_OP_DELETE_DIR, IsSdArchive(MakeArchive(req + 2)), req[4], req[5], req[7]);
            break;
        case 0x8050244:
        case 0x80A0244:
            isAllowed = CheckPath(cmdbuf, GUARD_OP_MOVE_FROM, IsSdArchive(MakeArchive(req + 2)), req[4], req[5], req[11])
                     && CheckPath(cmdbuf, GUARD_OP_MOVE_TO, IsSdArchive(MakeArchive(req + 6)), req[8], req[9], req[13]);
            break;
        case 0x8080202:
            isAllowed = CheckPath(cmdbuf, GUARD_OP_WRITE, IsSdArchive(MakeArchive(req + 2)), req[4], req[5], req[10]);
            break;
        case 0x80C00C2:
            if (IsWritableNand(req[1]))
                isAllowed = CheckNoPath(cmdbuf, GUARD_OP_NAND);
            break;
        case 0x8410000:
            isAllowed = CheckNoPath(cmdbuf, GUARD_OP_WIPE_SD);
            break;
        case 0x8420040:
        case 0x8430000:
            isAllowed = CheckNoPath(cmdbuf, GUARD_OP_WIPE_NAND);
            break;
    }

    memcpy(cmdbuf, req, sizeof(req));

    if (!isAllowed)
    {
        cmdbuf[0] = (req[0] & 0xFFFF0000) | 0x40;
        cmdbuf[1] = GUARD_ERR_DENIED;
        cmdbuf[2] = 0;
        cmdbuf[3] = 0;
    }
    return isAllowed;
}

bool    PluginGuard_Handle(Result *res, Handle handle, u32 *cmdbuf)
{
    u32 header = cmdbuf[0], archiveId = cmdbuf[1];

    pluginGuardStats[GUARD_STAT_FS_COMMANDS]++;
    if (!IsAllowed(cmdbuf))
    {
        pluginGuardStats[GUARD_STAT_DENIED]++;
        *res = 0;
        return true;
    }

    if (header == 0x80C00C2 && IsSdArchiveId(archiveId))
    {
        *res = SendSyncRequest(handle);
        if (*res >= 0 && (s32)cmdbuf[1] >= 0)
            AddSdArchive(MakeArchive(cmdbuf + 2));
        return true;
    }
    if (header == 0x80E0080)
    {
        u64 archive = MakeArchive(cmdbuf + 1);

        *res = SendSyncRequest(handle);
        if (*res >= 0 && (s32)cmdbuf[1] >= 0)
            RemoveSdArchive(archive);
        return true;
    }
    return false;
}
