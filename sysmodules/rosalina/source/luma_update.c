#include <3ds.h>
#include <string.h>
#include "ifile.h"
#include "luma_update.h"

#define BOOT_FIRM           "/boot.firm"
#define BOOT_FIRM_NEW       "/boot.firm.tmp"
#define BOOT_FIRM_OLD       "/boot.firm.old"
#define RELEASE_FILE        "/boot.firm"
#define RELEASE_LATEST      "https://github.com/Yota1430/MyLuma3DS/releases/latest/download/boot.firm"
#define RELEASE_DOWNLOAD    "https://github.com/Yota1430/MyLuma3DS/releases/download/"
#define FIRM_HEADER_SIZE    0x200
#define FIRM_MIN_SIZE       0x10000
#define FIRM_MAX_SIZE       0x400000
#define MAX_REDIRECTS       4

typedef struct LumaVersion
{
    u32     numbers[4];
    s32     extra;
} LumaVersion;

typedef struct Download
{
    LumaUpdateWork *work;
    FS_Archive      archive;
    IFile           file;
    bool            isOpen;
} Download;

static FS_Path  GetPath(const char *path)
{
    return fsMakePath(PATH_ASCII, path);
}

static Result   OpenSd(FS_Archive *archive)
{
    return FSUSER_OpenArchive(archive, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""));
}

bool    LumaUpdate_IsBootFirmUsed(void)
{
    static const char   expected[] = "sdmc:/boot.firm";
    s64                 value = 0;

    if (R_FAILED(svcGetSystemInfo(&value, 0x10000, 0x203)) || value == 0)
        return false;
    for (u32 i = 0; i < sizeof(expected); ++i)
    {
        u16     letters[4];
        u16     c;

        if (R_FAILED(svcGetSystemInfo(&value, 0x10000, 0x400 + (i * 2 & ~7u))))
            return false;
        memcpy(letters, &value, sizeof(letters));
        c = letters[i % 4];
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        if (c != (u8)expected[i])
            return false;
    }
    return true;
}

static bool     ReadNumber(const char **text, u32 *out)
{
    const char *c = *text;
    u32         value = 0;

    if (*c < '0' || *c > '9')
        return false;
    for (; *c >= '0' && *c <= '9'; ++c)
    {
        if (value > 100000)
            return false;
        value = value * 10 + (u32)(*c - '0');
    }
    *text = c;
    *out = value;
    return true;
}

static bool     ParseVersion(const char *text, LumaVersion *out)
{
    memset(out, 0, sizeof(*out));
    if (*text++ != 'v' || !ReadNumber(&text, &out->numbers[0]) || *text++ != '.' || !ReadNumber(&text, &out->numbers[1]))
        return false;
    if (*text == '.')
    {
        ++text;
        if (!ReadNumber(&text, &out->numbers[2]))
            return false;
    }
    if (strncmp(text, "-yota", 5) == 0)
    {
        text += 5;
        if (!ReadNumber(&text, &out->numbers[3]))
            return false;
    }
    if (strncmp(text, "-test", 5) == 0)
        out->extra = -1;
    else if (*text != 0)
        out->extra = 1;
    return true;
}

bool    LumaUpdate_IsNewer(const char *tag, const char *current)
{
    LumaVersion a, b;

    if (!ParseVersion(tag, &a))
        return false;
    if (!ParseVersion(current, &b))
        return true;
    for (u32 i = 0; i < 4; ++i)
        if (a.numbers[i] != b.numbers[i])
            return a.numbers[i] > b.numbers[i];
    return a.extra > b.extra;
}

static LumaUpdateError  FromHttps(LumaUpdateWork *work, HttpsError error)
{
    work->httpsError = error;
    if (error == HTTPS_OK)
        return LUMA_UPDATE_OK;
    if (error == HTTPS_CANCELED)
        return LUMA_UPDATE_CANCELED;
    return error == HTTPS_SINK_FAILED ? LUMA_UPDATE_SD : LUMA_UPDATE_NETWORK;
}

static bool     IsRedirect(u32 status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

static bool     ReadTag(LumaUpdateWork *work)
{
    const char     *tag = work->response.location + sizeof(RELEASE_DOWNLOAD) - 1;
    const char     *end;
    LumaVersion     version;
    u32             size;

    if (strncmp(work->response.location, RELEASE_DOWNLOAD, sizeof(RELEASE_DOWNLOAD) - 1) != 0)
        return false;
    end = strchr(tag, '/');
    if (end == NULL || strcmp(end, RELEASE_FILE) != 0)
        return false;
    size = (u32)(end - tag);
    if (size == 0 || size >= LUMA_TAG_SIZE)
        return false;
    for (u32 i = 0; i < size; ++i)
        if (!((tag[i] >= 'a' && tag[i] <= 'z') || (tag[i] >= '0' && tag[i] <= '9') || tag[i] == '.' || tag[i] == '-'))
            return false;
    memcpy(work->tag, tag, size);
    work->tag[size] = 0;
    return ParseVersion(work->tag, &version);
}

LumaUpdateError     LumaUpdate_Check(LumaUpdateWork *work)
{
    LumaUpdateError error;

    work->step = LUMA_STEP_CONNECTING;
    work->tag[0] = 0;
    error = FromHttps(work, Https_Get(&work->https, RELEASE_LATEST, &work->response, NULL, NULL, &work->cancel));
    if (error != LUMA_UPDATE_OK)
        return error;
    if (work->response.status == 404)
        return LUMA_UPDATE_NO_RELEASE;
    return IsRedirect(work->response.status) && ReadTag(work) ? LUMA_UPDATE_OK : LUMA_UPDATE_BAD_REPLY;
}

static bool     IsAllowedUrl(const char *url)
{
    static const char   scheme[] = "https://";
    static const char   exact[] = "github.com";
    static const char   suffix[] = ".githubusercontent.com";
    const char         *host = url + sizeof(scheme) - 1;
    const char         *end;
    u32                 size;

    if (strncmp(url, scheme, sizeof(scheme) - 1) != 0 || (end = strchr(host, '/')) == NULL)
        return false;
    size = (u32)(end - host);
    if (size == sizeof(exact) - 1 && memcmp(host, exact, size) == 0)
        return true;
    return size > sizeof(suffix) - 1 && memcmp(end - (sizeof(suffix) - 1), suffix, sizeof(suffix) - 1) == 0;
}

static bool     WriteDownload(void *arg, const u8 *data, u32 size)
{
    Download       *download = (Download *)arg;
    LumaUpdateWork *work = download->work;
    u64             written = 0;

    if (!download->isOpen)
    {
        work->sdResult = IFile_OpenFromArchive(&download->file, download->archive, GetPath(BOOT_FIRM_NEW), FS_OPEN_CREATE | FS_OPEN_WRITE);
        if (R_FAILED(work->sdResult))
            return false;
        download->isOpen = true;
        work->sdResult = IFile_SetSize(&download->file, 0);
        if (R_FAILED(work->sdResult))
            return false;
        work->total = work->response.length;
        work->received = 0;
        work->step = LUMA_STEP_DOWNLOADING;
    }
    if (work->response.length < FIRM_MIN_SIZE || work->response.length > FIRM_MAX_SIZE)
        return false;
    work->sdResult = IFile_Write(&download->file, &written, data, size, 0);
    if (R_FAILED(work->sdResult) || written != size)
        return false;
    work->received += size;
    return true;
}

static LumaUpdateError  DownloadFirm(LumaUpdateWork *work, FS_Archive archive)
{
    Download        download = { .work = work, .archive = archive };
    LumaUpdateError error = LUMA_UPDATE_BAD_REPLY;
    Result          res;

    strcpy(work->url, RELEASE_DOWNLOAD);
    strcat(work->url, work->tag);
    strcat(work->url, RELEASE_FILE);
    for (u32 i = 0; i <= MAX_REDIRECTS; ++i)
    {
        error = FromHttps(work, Https_Get(&work->https, work->url, &work->response, WriteDownload, &download, &work->cancel));
        if (error != LUMA_UPDATE_OK || work->response.status == 200)
            break;
        error = work->response.status == 404 ? LUMA_UPDATE_NO_RELEASE : LUMA_UPDATE_BAD_REPLY;
        if (!IsRedirect(work->response.status) || !IsAllowedUrl(work->response.location))
            break;
        strcpy(work->url, work->response.location);
    }

    if (!download.isOpen)
        return error == LUMA_UPDATE_OK ? LUMA_UPDATE_BAD_REPLY : error;
    res = IFile_Flush(&download.file);
    IFile_Close(&download.file);
    if (error == LUMA_UPDATE_OK && R_FAILED(res))
    {
        work->sdResult = res;
        error = LUMA_UPDATE_SD;
    }
    return error;
}

static bool     ReadAt(IFile *file, u32 offset, void *out, u32 size, Result *res)
{
    u64 total = 0;

    file->pos = offset;
    *res = IFile_Read(file, &total, out, size);
    return R_SUCCEEDED(*res) && total == size;
}

static bool     IsSectionValid(LumaUpdateWork *work, IFile *file, const u8 *info, u32 fileSize)
{
    br_sha256_context   sha;
    u8                  hash[br_sha256_SIZE];
    u32                 offset, size;

    memcpy(&offset, info, sizeof(offset));
    memcpy(&size, info + 8, sizeof(size));
    if (size == 0)
        return true;
    if (offset < FIRM_HEADER_SIZE || offset > fileSize || size > fileSize - offset)
        return false;

    br_sha256_init(&sha);
    for (u32 done = 0; done < size; )
    {
        u32 count = size - done < sizeof(work->buffer) ? size - done : sizeof(work->buffer);

        if (!ReadAt(file, offset + done, work->buffer, count, &work->sdResult))
            return false;
        br_sha256_update(&sha, work->buffer, count);
        done += count;
    }
    br_sha256_out(&sha, hash);
    return memcmp(hash, info + 0x10, sizeof(hash)) == 0;
}

static bool     HasLumaName(LumaUpdateWork *work, IFile *file, u32 fileSize)
{
    static const char   name[] = "Luma3DS";
    const u32           nameSize = sizeof(name) - 1;

    for (u32 offset = 0; offset + nameSize <= fileSize; offset += sizeof(work->buffer) - nameSize)
    {
        u32 count = fileSize - offset < sizeof(work->buffer) ? fileSize - offset : sizeof(work->buffer);

        if (!ReadAt(file, offset, work->buffer, count, &work->sdResult))
            return false;
        for (u32 i = 0; i + nameSize <= count; ++i)
            if (work->buffer[i] == 'L' && memcmp(work->buffer + i, name, nameSize) == 0)
                return true;
    }
    return false;
}

static bool     IsFirmValid(LumaUpdateWork *work, FS_Archive archive, const char *path, u32 expectedSize)
{
    IFile   file;
    u8      header[FIRM_HEADER_SIZE];
    u64     size = 0;
    u32     firstSize;
    bool    isValid;

    work->sdResult = IFile_OpenFromArchive(&file, archive, GetPath(path), FS_OPEN_READ);
    if (R_FAILED(work->sdResult))
        return false;
    isValid = R_SUCCEEDED(work->sdResult = IFile_GetSize(&file, &size)) && size == expectedSize
        && ReadAt(&file, 0, header, sizeof(header), &work->sdResult) && memcmp(header, "FIRM", 4) == 0;
    if (isValid)
    {
        memcpy(&firstSize, header + 0x48, sizeof(firstSize));
        isValid = firstSize != 0;
    }
    for (u32 i = 0; isValid && i < 4; ++i)
        isValid = IsSectionValid(work, &file, header + 0x40 + i * 0x30, expectedSize);
    isValid = isValid && HasLumaName(work, &file, expectedSize);
    IFile_Close(&file);
    return isValid;
}

static bool     Exists(FS_Archive archive, const char *path)
{
    IFile file;

    if (R_FAILED(IFile_OpenFromArchive(&file, archive, GetPath(path), FS_OPEN_READ)))
        return false;
    IFile_Close(&file);
    return true;
}

static Result   Rename(FS_Archive archive, const char *from, const char *to)
{
    return FSUSER_RenameFile(archive, GetPath(from), archive, GetPath(to));
}

static LumaUpdateError  Restore(FS_Archive archive)
{
    bool isMoved = false;

    if (Exists(archive, BOOT_FIRM))
    {
        FSUSER_DeleteFile(archive, GetPath(BOOT_FIRM_NEW));
        if (R_FAILED(Rename(archive, BOOT_FIRM, BOOT_FIRM_NEW)))
            return LUMA_UPDATE_LOST;
        isMoved = true;
    }
    if (R_SUCCEEDED(Rename(archive, BOOT_FIRM_OLD, BOOT_FIRM)))
        return LUMA_UPDATE_NOT_REPLACED;
    if (isMoved)
        Rename(archive, BOOT_FIRM_NEW, BOOT_FIRM);
    return LUMA_UPDATE_LOST;
}

static LumaUpdateError  ReplaceFirm(LumaUpdateWork *work, FS_Archive archive, u32 size)
{
    if (!Exists(archive, BOOT_FIRM))
        return LUMA_UPDATE_NOT_REPLACED;
    if (Exists(archive, BOOT_FIRM_OLD))
    {
        work->sdResult = FSUSER_DeleteFile(archive, GetPath(BOOT_FIRM_OLD));
        if (R_FAILED(work->sdResult))
            return LUMA_UPDATE_NOT_REPLACED;
    }
    work->sdResult = Rename(archive, BOOT_FIRM, BOOT_FIRM_OLD);
    if (R_FAILED(work->sdResult))
        return LUMA_UPDATE_NOT_REPLACED;
    work->sdResult = Rename(archive, BOOT_FIRM_NEW, BOOT_FIRM);
    if (R_FAILED(work->sdResult) || !IsFirmValid(work, archive, BOOT_FIRM, size))
        return Restore(archive);
    return LUMA_UPDATE_OK;
}

LumaUpdateError     LumaUpdate_Install(LumaUpdateWork *work)
{
    LumaUpdateError error;
    FS_Archive      archive;
    u32             size;

    work->step = LUMA_STEP_CONNECTING;
    work->received = 0;
    work->total = 0;
    work->sdResult = OpenSd(&archive);
    if (R_FAILED(work->sdResult))
        return LUMA_UPDATE_SD;

    error = DownloadFirm(work, archive);
    size = work->total;
    if (error == LUMA_UPDATE_OK)
    {
        work->step = LUMA_STEP_CHECKING;
        if (!IsFirmValid(work, archive, BOOT_FIRM_NEW, size))
            error = LUMA_UPDATE_BAD_FILE;
        else if (work->cancel)
            error = LUMA_UPDATE_CANCELED;
        else
        {
            work->step = LUMA_STEP_REPLACING;
            error = ReplaceFirm(work, archive, size);
        }
    }
    if (error != LUMA_UPDATE_OK && error != LUMA_UPDATE_LOST)
        FSUSER_DeleteFile(archive, GetPath(BOOT_FIRM_NEW));
    FSUSER_CloseArchive(archive);
    return error;
}
