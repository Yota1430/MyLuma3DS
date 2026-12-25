#pragma once

#include <3ds/types.h>

#define SCREEN_STREAM_PORT          8080
#define SCREEN_STREAM_HEADER_SIZE   64

typedef enum
{
    STREAM_SCREEN_TOP = 0,
    STREAM_SCREEN_BOTTOM,
    STREAM_SCREEN_COUNT,
}   StreamScreen;

typedef enum
{
    STREAM_QUALITY_LOW = 0,
    STREAM_QUALITY_MEDIUM,
    STREAM_QUALITY_HIGH,
    STREAM_QUALITY_COUNT,
}   StreamQuality;

typedef struct
{
    const u8   *data;
    u32         size;
    u32         screen;
}   StreamFrame;

Result  ScreenStream_Start(void);
Result  ScreenStream_Stop(s64 timeout);
bool    ScreenStream_IsRunning(void);
u32     ScreenStream_GetQuality(void);
void    ScreenStream_SetQuality(u32 quality);

bool                ScreenStream_ShouldStop(void);
void                ScreenStream_RequestScreen(u32 screen);
void                ScreenStream_SetScreenMask(u32 mask);
const StreamFrame  *ScreenStream_WaitFrame(s64 timeout);
void                ScreenStream_ReleaseFrame(void);
void                ScreenStream_GetStats(u32 *encodeMicroseconds, u32 *isDirect);

void    StreamHttp_Run(void);
bool    StreamHttp_IsReady(void);
