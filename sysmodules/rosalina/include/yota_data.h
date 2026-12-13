#pragma once

#include <3ds/types.h>

// Settings / records of this fork, all in one file: /luma/YotaLuma3DS_Data.bin
//
// The file is made of sections (type + size + data), so new features can add
// their own section without breaking the others. Unknown sections are kept.
//   header : u32 magic "YLD1", u32 version (1), u32 section count, u32 reserved
//   section: u32 type, u32 size, then size bytes (padded to 4 bytes)
//
// The whole file must fit in YOTADATA_MAX_SIZE bytes.

#define YOTADATA_PATH       "/luma/YotaLuma3DS_Data.bin"
#define YOTADATA_MAX_SIZE   4096

typedef enum
{
    YOTADATA_SECTION_LAST_SELECTED = 1,     ///< 3gx selection menu: last plugin chosen for each title (file_loader.c)
    YOTADATA_SECTION_CRASH_GUARD = 2,       ///< Plugin started and not yet past its first seconds (file_loader.c)
    YOTADATA_SECTION_PLUGIN_SORT = 3,       ///< 3gx selection menu: order of the list, changed with X (u32, file_loader.c)
    YOTADATA_SECTION_SCREENSHOT_LAYOUT = 4, ///< Rosalina screenshot: 0 = top and bottom in separate files, 1 = both in one image (u32, menus.c)
}   YotaDataSection;

/// Copy a section into out (at most maxSize bytes). Returns the size of the section, 0 if there is none.
u32     YotaData_Read(u32 type, void *out, u32 maxSize);

/// Replace or add a section (size 0 removes it) and save the file.
Result  YotaData_Write(u32 type, const void *data, u32 size);
