#pragma once

#include <3ds/types.h>

#define YOTADATA_PATH       "/luma/YotaLuma3DS_Data.bin"
#define YOTADATA_MAX_SIZE   4096

typedef enum
{
    YOTADATA_SECTION_LAST_SELECTED = 1,
    YOTADATA_SECTION_CRASH_GUARD = 2,
    YOTADATA_SECTION_PLUGIN_SORT = 3,
    YOTADATA_SECTION_SCREENSHOT_LAYOUT = 4,
    YOTADATA_SECTION_PLUGIN_GUARD = 5,
    YOTADATA_SECTION_STREAM_QUALITY = 6,
    YOTADATA_SECTION_LANGUAGE = 7,
    YOTADATA_SECTION_UPDATE_CHECK = 8,
    YOTADATA_SECTION_STREAM_BUTTONS = 9,
    YOTADATA_SECTION_STREAM_CODE = 10,
}   YotaDataSection;

u32     YotaData_Read(u32 type, void *out, u32 maxSize);

Result  YotaData_Write(u32 type, const void *data, u32 size);
