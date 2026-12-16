#include <3ds.h>
#include <string.h>
#include <stdio.h>
#include "plugin.h"
#include "ifile.h"
#include "utils.h"

u32  g_loadExeArgs[0x4];

#define _3GX_MAGIC_OLD_V2 (0x3230303024584733) /* "3GX$0002" */
#define _3GX_VERSION_V2_HEADER_SIZE (0x94)

// ---- Fork extension: old "3GX$0001" plugins ----
// Header written by 3gxtool from December 2018 (ElfConvert) until "3GX$0002".
// Its PluginHeader (0x07000000) and its events are the same as now: only the file
// header differs, and it has no loading / swap functions.
// The first "3GX$0001" files (November 2018, one raw binary) have another header: see _3gx_HeaderRaw.
#define _3GX_MAGIC_OLD_V1 (0x3130303024584733) /* "3GX$0001" */

typedef struct CTR_PACKED
{
    u64     magic;
    u32     version;
    u32     codeSize;
    u32     codeOffset;
    u32     rodataSize;
    u32     rodataOffset;
    u32     dataSize;
    u32     dataOffset;
    u32     bssSize;
    u32     nbSymbols;
    u32     symbolsOffset;
    u32     nameTableOffset;
    u32     authorLen;
    u32     authorMsg;
    u32     titleLen;
    u32     titleMsg;
    u32     summaryLen;
    u32     summaryMsg;
    u32     descriptionLen;
    u32     descriptionMsg;
    u32     targetsCount;
    u32     targetsTitles;
}   _3gx_HeaderV1;
_Static_assert(sizeof(_3gx_HeaderV1) == 0x5C, "Invalid _3gx_HeaderV1 size");

static _3gx_HeaderV1    g_headerV1;

// The first "3GX$0001" header (3gxtool of November 2018, CTRPluginFramework 0.5.1):
// the whole plugin (objcopy -O binary, loaded at 0x07000100) is one block at code.
typedef struct CTR_PACKED
{
    u64     magic;
    u32     version;
    u32     codeSize;
    u32     code;
    u32     authorLen;
    u32     authorMsg;
    u32     titleLen;
    u32     titleMsg;
    u32     summaryLen;
    u32     summaryMsg;
    u32     descriptionLen;
    u32     descriptionMsg;
    u32     targetsCount;
    u32     targetsTitles;
}   _3gx_HeaderRaw;
_Static_assert(sizeof(_3gx_HeaderRaw) == 0x3C, "Invalid _3gx_HeaderRaw size");

#define _3GX_RAW_LOAD_ADDRESS   (0x07000100)
#define _3GX_RAW_MAX_ADDRESS    (0x07000000 + 10 * 1024 * 1024)

static _3gx_HeaderRaw   g_headerRaw;
static u32              g_headerRawBssSize;

// The bootloader of CTRPluginFramework 0.5.1 clears the .bss with
//   0x0C: ldr r0, =__c_bss_start
//   0x10: ldr r1, =__c_bss_end
// The .bss is usually in the binary already: only what's after its end is returned.
static u32      Read_3gx_RawBssSize(IFile *file, const _3gx_HeaderRaw *raw)
{
    u32     code[0x60 / 4];
    u32     end = _3GX_RAW_LOAD_ADDRESS + raw->codeSize;
    u32     bssEnd = 0;
    u64     total = 0;

    file->pos = raw->code;
    if (R_FAILED(IFile_Read(file, &total, code, sizeof(code))) || total != sizeof(code))
        return 0;

    // ldr r1, [pc, #imm]: e59f1xxx
    if ((code[4] & 0xFFFFF000) != 0xE59F1000)
        return 0;

    u32 literal = 0x10 + 8 + (code[4] & 0xFFF);

    if (literal + 4 <= sizeof(code))
        bssEnd = code[literal / 4];
    else
    {
        file->pos = raw->code + literal;
        if (R_FAILED(IFile_Read(file, &total, &bssEnd, sizeof(u32))) || total != sizeof(u32))
            return 0;
    }

    return bssEnd > end && bssEnd < _3GX_RAW_MAX_ADDRESS ? bssEnd - end : 0;
}

static Result   Read_3gx_HeaderRaw(IFile *file, _3gx_HeaderRaw *out)
{
    u64     total = 0;
    u64     fileSize = 0;
    Result  res;

    file->pos = 0;
    res = IFile_Read(file, &total, out, sizeof(_3gx_HeaderRaw));
    if (R_SUCCEEDED(res) && total != sizeof(_3gx_HeaderRaw))
        res = MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, 4);
    if (R_SUCCEEDED(res))
        res = IFile_GetSize(file, &fileSize);
    if (R_FAILED(res))
        return res;

    // The code is written last, 8 bytes aligned, after the strings and the titles
    if (out->codeSize < 0x60 || out->code < sizeof(_3gx_HeaderRaw) || (out->code & 7) != 0
        || (u64)out->code + out->codeSize > fileSize)
        return MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, 5);

    g_headerRawBssSize = Read_3gx_RawBssSize(file, out);
    return 0;
}

static Result   Read_3gx_HeaderV1(IFile *file, _3gx_HeaderV1 *out)
{
    u64     total = 0;
    Result  res;

    file->pos = 0;
    res = IFile_Read(file, &total, out, sizeof(_3gx_HeaderV1));
    if (R_SUCCEEDED(res) && total != sizeof(_3gx_HeaderV1))
        res = MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, 4);
    if (R_FAILED(res))
        return res;

    // The segments follow each other in the file (they are read in one go).
    // In the raw binary format, these words are the author's string instead.
    if (out->codeSize == 0 || out->rodataOffset != out->codeOffset + out->codeSize
        || out->dataOffset != out->rodataOffset + out->rodataSize)
        return MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, 5);

    return 0;
}

static inline u32 invertEndianness(u32 val)
{
    return ((val & 0xFF) << 24) | ((val & 0xFF00) << 8) | ((val & 0xFF0000) >> 8) | ((val & 0xFF000000) >> 24);
}

Result  Check_3gx_Magic(IFile *file, u16* headerSizeOut)
{
    u64     magic;
    u64     total;
    Result  res = 0;
    int     verDif;
    bool    hasHeaderSize = true;

    file->pos = 0;
    if (R_FAILED((res = IFile_Read(file, &total, &magic, sizeof(u64)))))
        return res;

    if (magic == _3GX_MAGIC_OLD_V1) {
        res = Read_3gx_HeaderV1(file, &g_headerV1);
        if (R_SUCCEEDED(res)) {
            *headerSizeOut = _3GX_LEGACY_HEADER_SIZE;
            return 0;
        }
        // Not the segments: the first format (one raw binary)?
        if (R_DESCRIPTION(res) == 5 && R_MODULE(res) == RM_LDR
            && R_SUCCEEDED((res = Read_3gx_HeaderRaw(file, &g_headerRaw)))) {
            *headerSizeOut = _3GX_LEGACY_RAW_HEADER_SIZE;
            return 0;
        }
        return res;
    }

    if (magic == _3GX_MAGIC_OLD_V2) {
        // Loader version 3 is backwards compatible with version 2
        magic = _3GX_MAGIC;
        hasHeaderSize = false;
        *headerSizeOut = _3GX_VERSION_V2_HEADER_SIZE;
    }

    if ((u32)magic != (u32)_3GX_MAGIC) //Invalid file type
        return MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, 1);

    else if ((verDif = invertEndianness((u32)(magic >> 32)) - invertEndianness((u32)(_3GX_MAGIC >> 32))) != 0) //Invalid plugin version (2 -> outdated plugin; 3 -> outdated loader)
        return MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, (verDif < 0) ? 2 : 3);

    if (hasHeaderSize) {
        file->pos = offsetof(_3gx_Header, headerSize);
        if (R_FAILED((res = IFile_Read(file, &total, headerSizeOut, sizeof(u16)))))
            return res;
        if (total != sizeof(u16) || *headerSizeOut < _3GX_VERSION_V2_HEADER_SIZE)
            return MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, 4);
    }

    return res;
}

Result  Read_3gx_Header(IFile *file, _3gx_Header *header, u16 headerSize)
{
    u64     total;
    Result  res = 0;

    if (headerSize == _3GX_LEGACY_HEADER_SIZE) {
        _3gx_HeaderV1 *v1 = &g_headerV1;

        memset(header, 0, sizeof(_3gx_Header));
        if (R_FAILED((res = Read_3gx_HeaderV1(file, v1))))
            return res;

        // Flags stay 0: 5 MiB, console, no loading / swap functions, events handled by the loader
        header->magic = _3GX_MAGIC;
        header->version = v1->version;
        header->infos.authorLen = v1->authorLen;
        header->infos.authorMsg = (const char *)v1->authorMsg;
        header->infos.titleLen = v1->titleLen;
        header->infos.titleMsg = (const char *)v1->titleMsg;
        header->infos.summaryLen = v1->summaryLen;
        header->infos.summaryMsg = (const char *)v1->summaryMsg;
        header->infos.descriptionLen = v1->descriptionLen;
        header->infos.descriptionMsg = (const char *)v1->descriptionMsg;
        header->executable.codeOffset = v1->codeOffset;
        header->executable.rodataOffset = v1->rodataOffset;
        header->executable.dataOffset = v1->dataOffset;
        header->executable.codeSize = v1->codeSize;
        header->executable.rodataSize = v1->rodataSize;
        header->executable.dataSize = v1->dataSize;
        header->executable.bssSize = v1->bssSize;
        header->targets.count = v1->targetsCount;
        header->targets.titles = (u32 *)v1->targetsTitles;
        header->symtable.nbSymbols = v1->nbSymbols;
        header->symtable.symbolsOffset = v1->symbolsOffset;
        header->symtable.nameTableOffset = v1->nameTableOffset;
        return 0;
    }

    if (headerSize == _3GX_LEGACY_RAW_HEADER_SIZE) {
        _3gx_HeaderRaw *raw = &g_headerRaw;

        memset(header, 0, sizeof(_3gx_Header));
        if (R_FAILED((res = Read_3gx_HeaderRaw(file, raw))))
            return res;

        // One block (code + rodata + data, most of the time the .bss too), loaded at 0x07000100
        header->magic = _3GX_MAGIC;
        header->version = raw->version;
        header->infos.authorLen = raw->authorLen;
        header->infos.authorMsg = (const char *)raw->authorMsg;
        header->infos.titleLen = raw->titleLen;
        header->infos.titleMsg = (const char *)raw->titleMsg;
        header->infos.summaryLen = raw->summaryLen;
        header->infos.summaryMsg = (const char *)raw->summaryMsg;
        header->infos.descriptionLen = raw->descriptionLen;
        header->infos.descriptionMsg = (const char *)raw->descriptionMsg;
        header->executable.codeOffset = raw->code;
        header->executable.rodataOffset = raw->code + raw->codeSize;
        header->executable.dataOffset = raw->code + raw->codeSize;
        header->executable.codeSize = raw->codeSize;
        header->executable.bssSize = g_headerRawBssSize;
        header->targets.count = raw->targetsCount;
        header->targets.titles = (u32 *)raw->targetsTitles;
        return 0;
    }

    if (headerSize > sizeof(_3gx_Header)) {
        headerSize = sizeof(_3gx_Header);
    }

    memset(header, 0, sizeof(_3gx_Header));

    file->pos = 0;
    res = IFile_Read(file, &total, header, headerSize);
    if (R_SUCCEEDED(res) && total != headerSize)
        res = MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, RD_INVALID_SIZE);

    return res;
}

Result  Read_3gx_String(IFile *file, u32 offset, u32 len, char *out, u32 outSize)
{
    u64     total = 0;
    Result  res = 0;

    if (len >= outSize)
        len = outSize - 1;

    file->pos = offset;
    res = IFile_Read(file, &total, out, len);
    out[R_SUCCEEDED(res) ? (u32)total : 0] = '\0';

    return res;
}

// Is titleId in the list of listCount u32 at pos? (compatible is true for an empty list)
static Result   Read_3gx_IsTitleInList(IFile *file, u32 pos, u32 listCount, u32 titleId, bool *compatible)
{
    u32     titles[32];
    u32     left = listCount;
    u64     total;
    Result  res = 0;

    *compatible = left == 0;

    file->pos = pos;
    while (left != 0 && !*compatible)
    {
        u32 count = left < 32 ? left : 32;

        res = IFile_Read(file, &total, titles, count * sizeof(u32));
        if (R_SUCCEEDED(res) && total != count * sizeof(u32))
            res = MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, RD_INVALID_SIZE);
        if (R_FAILED(res))
            return res;

        for (u32 i = 0; i < count; ++i)
        {
            if (titles[i] == titleId)
                *compatible = true;
        }
        left -= count;
    }

    return res;
}

Result  Read_3gx_IsTargetCompatible(IFile *file, _3gx_Header *header, u32 titleId, bool *compatible)
{
    return Read_3gx_IsTitleInList(file, (u32)header->targets.titles, header->targets.count, titleId, compatible);
}

#define _3GX_MADE_FOR_MAGIC     (0x54475459) /* "YTGT" */
#define _3GX_MADE_FOR_MAX       (64)

Result  Read_3gx_IsMadeFor(IFile *file, _3gx_Header *header, u32 titleId, bool *compatible)
{
    u32     offset = header->headerSize | ((u32)header->reserved << 16);
    u32     head[2] = {0};
    u64     total = 0;
    Result  res;

    *compatible = true;

    // Only "3GX$0002" (Read_3gx_Header keeps its magic): in "3GX$0003" these bytes are the header size
    if (header->magic != _3GX_MAGIC_OLD_V2 || offset < _3GX_VERSION_V2_HEADER_SIZE)
        return 0;

    file->pos = offset;
    res = IFile_Read(file, &total, head, sizeof(head));
    if (R_FAILED(res) || total != sizeof(head) || head[0] != _3GX_MADE_FOR_MAGIC
        || head[1] == 0 || head[1] > _3GX_MADE_FOR_MAX)
        return res;

    return Read_3gx_IsTitleInList(file, offset + sizeof(head), head[1], titleId, compatible);
}

Result  Read_3gx_LoadSegments(IFile *file, _3gx_Header *header, void *dst)
{
    u32                 size;
    u64                 total;
    Result              res = 0;
    _3gx_Executable     *exeHdr = &header->executable;
    PluginLoaderContext *ctx = &PluginLoaderCtx;

    file->pos = exeHdr->codeOffset;
    size = exeHdr->codeSize + exeHdr->rodataSize + exeHdr->dataSize;
    res = IFile_Read(file, &total, dst, size);
    if (!res && total != size)
        res = MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, RD_INVALID_SIZE);

    // Old "3GX$0001" plugin: no loading function, the code is used as it is
    if (ctx->isLegacyPlugin) {
        Reset_3gx_LoadParams();
        return res;
    }

    if (!res && !ctx->isExeLoadFunctionset) return MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, RD_NO_DATA);
    u32 checksum = 0;
    if (!res) checksum = loadExeFunc(dst, dst + size, g_loadExeArgs);
    if (!res && checksum != ctx->exeLoadChecksum) res = MAKERESULT(RL_PERMANENT, RS_INVALIDARG, RM_LDR, RD_INVALID_ADDRESS);
    Reset_3gx_LoadParams();
    return res;
}

Result Read_3gx_EmbeddedPayloads(IFile *file, _3gx_Header *header)
{
    u32                 tempBuff[32];
    u32                 tempBuff2[4];
    u64                 total;
    Result              res = 0;
    PluginLoaderContext *ctx = &PluginLoaderCtx;
    
    if (header->infos.embeddedExeLoadFunc) {
        file->pos = header->executable.exeLoadFuncOffset;
        res = IFile_Read(file, &total, tempBuff, sizeof(tempBuff));
        memcpy(tempBuff2, header->infos.builtInLoadExeArgs, sizeof(tempBuff2));
        if (!res) res = Set_3gx_LoadParams(tempBuff, tempBuff2);
        if (!res) ctx->isExeLoadFunctionset = true;
    }
    if (!res && header->infos.embeddedSwapSaveLoadFunc) {
        file->pos = header->executable.swapSaveFuncOffset;
        res = IFile_Read(file, &total, tempBuff, sizeof(tempBuff));
        memcpy(tempBuff2, header->infos.builtInSwapSaveLoadArgs, sizeof(tempBuff2));
        if (!res) res = MemoryBlock__SetSwapSettings(tempBuff, false, tempBuff2);
        file->pos = header->executable.swapLoadFuncOffset;
        if (!res) res = IFile_Read(file, &total, tempBuff, sizeof(tempBuff));
        if (!res) res = MemoryBlock__SetSwapSettings(tempBuff, true, tempBuff2);
        if (!res) ctx->isSwapFunctionset = true;
    }
    return res;
}

Result    Set_3gx_LoadParams(u32* loadFunc, u32* params)
{
    u32* loadExeFuncAddr = PA_FROM_VA_PTR((u32)loadExeFunc); //Bypass mem permissions

	memcpy(g_loadExeArgs, params, sizeof(g_loadExeArgs));
    
    int i = 0;
    for (; i < 32 && loadFunc[i] != 0xE320F000; i++)
        loadExeFuncAddr[i] = loadFunc[i];

    if (i >= 32) {
        return -1;
    }
    return 0;
}

void       Reset_3gx_LoadParams(void)
{
    PluginLoaderContext *ctx = &PluginLoaderCtx;
	u32* loadExeFuncAddr = PA_FROM_VA_PTR((u32)loadExeFunc); //Bypass mem permissions

	memset(g_loadExeArgs, 0, sizeof(g_loadExeArgs));

	loadExeFuncAddr[0] = 0xE12FFF1E; // BX LR

	for (int i = 1; i < 32; i++) {
		loadExeFuncAddr[i] = 0xE320F000; // NOP
	}
    
    ctx->isExeLoadFunctionset = false;

	svcInvalidateEntireInstructionCache();
}
