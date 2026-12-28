#pragma once

#include <3ds/types.h>

#define STREAM_PAD_CODE_SIZE        6
#define STREAM_PAD_KEY_SIZE         24
#define STREAM_PAD_ACCEPT_SIZE      28
#define STREAM_PAD_MAX_PAYLOAD      125

typedef enum
{
    STREAM_PAD_NONE = 0,
    STREAM_PAD_PING,
    STREAM_PAD_CLOSE,
    STREAM_PAD_ERROR,
}   StreamPadEvent;

Result          StreamPad_LoadCode(void);
Result          StreamPad_ChangeCode(void);
const char     *StreamPad_GetCode(void);
Result          StreamPad_Enable(void);
Result          StreamPad_Disable(void);
bool            StreamPad_IsEnabled(void);

void            StreamPad_MakeAccept(char *out, const char *key);
void            StreamPad_Open(void);
void            StreamPad_Close(void);
StreamPadEvent  StreamPad_Receive(u8 value);
const u8       *StreamPad_GetPayload(u32 *size);
bool            StreamPad_Update(void);
