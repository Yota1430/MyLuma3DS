#pragma once

#include <3ds/types.h>

#define QR_SIZE         29
#define QR_MAX_LENGTH   42

typedef struct QrCode
{
    u8  dark[QR_SIZE][QR_SIZE];
    u8  fixed[QR_SIZE][QR_SIZE];
} QrCode;

bool    Qr_Make(QrCode *qr, const char *text);
