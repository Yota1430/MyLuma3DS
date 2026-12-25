#pragma once

#include <3ds/types.h>
#include "https.h"

#define LUMA_TAG_SIZE   32

typedef enum LumaUpdateError
{
    LUMA_UPDATE_OK = 0,
    LUMA_UPDATE_CANCELED,
    LUMA_UPDATE_NETWORK,
    LUMA_UPDATE_NO_RELEASE,
    LUMA_UPDATE_BAD_REPLY,
    LUMA_UPDATE_NOT_FROM_SD,
    LUMA_UPDATE_SD,
    LUMA_UPDATE_BAD_FILE,
    LUMA_UPDATE_NOT_REPLACED,
    LUMA_UPDATE_LOST,
} LumaUpdateError;

typedef enum LumaUpdateStep
{
    LUMA_STEP_CONNECTING,
    LUMA_STEP_DOWNLOADING,
    LUMA_STEP_CHECKING,
    LUMA_STEP_REPLACING,
} LumaUpdateStep;

typedef struct LumaUpdateWork
{
    HttpsWork       https;
    HttpsResponse   response;
    char            url[HTTPS_URL_SIZE];
    char            tag[LUMA_TAG_SIZE];
    u8              buffer[0x2000] CTR_ALIGN(4);
    volatile bool   cancel;
    vu32            step;
    vu32            received;
    vu32            total;
    HttpsError      httpsError;
    Result          sdResult;
} LumaUpdateWork;

bool    LumaUpdate_IsBootFirmUsed(void);
bool    LumaUpdate_IsNewer(const char *tag, const char *current);
LumaUpdateError     LumaUpdate_Check(LumaUpdateWork *work);
LumaUpdateError     LumaUpdate_Install(LumaUpdateWork *work);
