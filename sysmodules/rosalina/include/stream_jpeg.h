#pragma once

#include <3ds/types.h>

#define STREAM_JPEG_WIDTH       240
#define STREAM_JPEG_MCU_LINES   16

typedef struct
{
    u8     *start;
    u8     *out;
    u8     *end;
    u32     acc;
    s32     free;
    s32     lastDc[3];
    bool    isOverflow;
}   StreamJpeg;

void    StreamJpeg_Init(void);
void    StreamJpeg_SetQuality(u32 quality);
bool    StreamJpeg_Begin(StreamJpeg *jpeg, u8 *out, u32 size, u32 height);
void    StreamJpeg_AddLines(StreamJpeg *jpeg, const u8 *pixels, u32 lineSize, u32 format);
u32     StreamJpeg_End(StreamJpeg *jpeg);
