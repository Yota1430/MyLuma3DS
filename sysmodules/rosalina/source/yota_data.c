// /luma/YotaLuma3DS_Data.bin: settings / records of this fork (see yota_data.h)

#include <3ds.h>
#include <string.h>
#include "ifile.h"
#include "yota_data.h"

#define YOTADATA_MAGIC          (0x31444C59) /* "YLD1" */
#define YOTADATA_VERSION        (1)
#define YOTADATA_MAX_SECTIONS   (64)
#define YOTADATA_TEMP_PATH      "/luma/YotaLuma3DS_Data.tmp"

typedef struct
{
    u32     magic;
    u32     version;
    u32     sectionCount;
    u32     reserved;
}   YotaDataHeader;

typedef struct
{
    u32     type;
    u32     size;
}   YotaDataSectionHeader;

static u8 CTR_ALIGN(8)  g_buf[YOTADATA_MAX_SIZE];
static u32              g_size;
static LightLock        g_lock = 1; // Same as LightLock_Init

static inline u32   Align4(u32 x)
{
    return (x + 3) & ~3u;
}

static inline YotaDataHeader   *Header(void)
{
    return (YotaDataHeader *)g_buf;
}

static void     MakeEmpty(void)
{
    memset(g_buf, 0, sizeof(YotaDataHeader));
    Header()->magic = YOTADATA_MAGIC;
    Header()->version = YOTADATA_VERSION;
    g_size = sizeof(YotaDataHeader);
}

// The header is right and every section is inside the file
static bool     IsValid(void)
{
    YotaDataHeader *header = Header();
    u32             offset = sizeof(YotaDataHeader);

    if (g_size < sizeof(YotaDataHeader) || header->magic != YOTADATA_MAGIC || header->sectionCount > YOTADATA_MAX_SECTIONS)
        return false;

    for (u32 i = 0; i < header->sectionCount; ++i)
    {
        YotaDataSectionHeader *section = (YotaDataSectionHeader *)(g_buf + offset);

        if (offset + sizeof(YotaDataSectionHeader) > g_size || section->size > g_size)
            return false;
        offset += sizeof(YotaDataSectionHeader) + Align4(section->size);
        if (offset > g_size)
            return false;
    }
    return true;
}

// Read the file every time: something else (a plugin...) may have changed it
static void     Load(void)
{
    IFile   file;
    u64     fileSize = 0, total = 0;

    g_size = 0;

    // A power cut between deleting the file and renaming the new one (Save) leaves only the temporary file
    static const char *paths[] = { YOTADATA_PATH, YOTADATA_TEMP_PATH };

    for (u32 i = 0; i < 2 && g_size == 0; ++i)
    {
        if (R_FAILED(IFile_Open(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, paths[i]), FS_OPEN_READ)))
            continue;
        fileSize = total = 0;
        if (R_SUCCEEDED(IFile_GetSize(&file, &fileSize)) && fileSize >= sizeof(YotaDataHeader) && fileSize <= sizeof(g_buf)
            && R_SUCCEEDED(IFile_Read(&file, &total, g_buf, (u32)fileSize)) && total == fileSize)
            g_size = (u32)fileSize;
        IFile_Close(&file);
        if (g_size != 0 && !IsValid())
            g_size = 0;
    }

    if (!IsValid())
        MakeEmpty(); // No file yet, or a broken one
}

// Write to a temporary file first, then replace the real one (a power cut can't leave half a file)
static Result   Save(void)
{
    IFile       file;
    FS_Archive  sdmc = 0;
    u64         total = 0;
    Result      res;

    res = IFile_Open(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, YOTADATA_TEMP_PATH),
                     FS_OPEN_CREATE | FS_OPEN_WRITE);
    if (R_FAILED(res))
        return res;

    IFile_SetSize(&file, g_size);
    res = IFile_Write(&file, &total, g_buf, g_size, FS_WRITE_FLUSH);
    IFile_Close(&file);

    if (R_SUCCEEDED(res) && total != g_size)
        res = MAKERESULT(RL_PERMANENT, RS_INVALIDSTATE, RM_LDR, RD_NO_DATA);
    if (R_FAILED(res))
        return res;

    if (R_FAILED((res = FSUSER_OpenArchive(&sdmc, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, "")))))
        return res;

    FSUSER_DeleteFile(sdmc, fsMakePath(PATH_ASCII, YOTADATA_PATH));
    res = FSUSER_RenameFile(sdmc, fsMakePath(PATH_ASCII, YOTADATA_TEMP_PATH), sdmc, fsMakePath(PATH_ASCII, YOTADATA_PATH));
    FSUSER_CloseArchive(sdmc);
    return res;
}

// Offset of the section in g_buf, 0 if there is none
static u32      Find(u32 type)
{
    u32 offset = sizeof(YotaDataHeader);

    for (u32 i = 0; i < Header()->sectionCount; ++i)
    {
        YotaDataSectionHeader *section = (YotaDataSectionHeader *)(g_buf + offset);

        if (section->type == type)
            return offset;
        offset += sizeof(YotaDataSectionHeader) + Align4(section->size);
    }
    return 0;
}

u32     YotaData_Read(u32 type, void *out, u32 maxSize)
{
    u32 size = 0;

    LightLock_Lock(&g_lock);
    Load();

    u32 offset = Find(type);
    if (offset != 0)
    {
        YotaDataSectionHeader *section = (YotaDataSectionHeader *)(g_buf + offset);

        size = section->size;
        if (out != NULL)
            memcpy(out, section + 1, size < maxSize ? size : maxSize);
    }

    LightLock_Unlock(&g_lock);
    return size;
}

Result  YotaData_Write(u32 type, const void *data, u32 size)
{
    Result res = 0;

    LightLock_Lock(&g_lock);
    Load();

    // Remove the old one
    u32 offset = Find(type);
    if (offset != 0)
    {
        YotaDataSectionHeader *section = (YotaDataSectionHeader *)(g_buf + offset);
        u32 length = sizeof(YotaDataSectionHeader) + Align4(section->size);

        memmove(g_buf + offset, g_buf + offset + length, g_size - offset - length);
        g_size -= length;
        Header()->sectionCount--;
    }

    // Add the new one at the end
    if (size != 0)
    {
        if (data == NULL || g_size + sizeof(YotaDataSectionHeader) + Align4(size) > sizeof(g_buf)
            || Header()->sectionCount >= YOTADATA_MAX_SECTIONS)
            res = MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, RD_TOO_LARGE);
        else
        {
            YotaDataSectionHeader *section = (YotaDataSectionHeader *)(g_buf + g_size);

            section->type = type;
            section->size = size;
            memcpy(section + 1, data, size);
            memset((u8 *)(section + 1) + size, 0, Align4(size) - size);
            g_size += sizeof(YotaDataSectionHeader) + Align4(size);
            Header()->sectionCount++;
        }
    }

    if (R_SUCCEEDED(res))
    {
        Header()->version = YOTADATA_VERSION;
        res = Save();
    }

    LightLock_Unlock(&g_lock);
    return res;
}
