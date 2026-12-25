#include <3ds.h>
#include <string.h>
#include "csvc.h"
#include "draw.h"
#include "fmt.h"
#include "memory.h"
#include "menu.h"
#include "minisoc.h"
#include "MyThread.h"
#include "screen_stream.h"
#include "stream_jpeg.h"
#include "utils.h"
#include "yota_data.h"

#define KERNPA2VA(a)        ((a) + (GET_VERSION_MINOR(osGetKernelVersion()) < 44 ? 0xD0000000 : 0xC0000000))

#define WORK_ADDRESS        0x0E000000
#define SNAPSHOT_ADDRESS    0x0E100000
#define MAX_LINE_SIZE       (STREAM_JPEG_WIDTH * 4)
#define MAX_LINES           400
#define FRAME_COUNT         2
#define FRAME_BUFFER_SIZE   0x10000
#define FRAME_TRAILER       "\r\n--frame\r\n"
#define FRAME_TRAILER_SIZE  (sizeof(FRAME_TRAILER) - 1)
#define THREAD_STACK        0x2000
#define SNAPSHOT_SIZE       ((MAX_LINE_SIZE * MAX_LINES + 0xFFF) & ~0xFFF)
#define KEEP_FREE_SIZE      0x60000
#define FALLBACK_QUALITY    15

#define TICKS_PER_MS        (SYSCLOCK_ARM11 / 1000)

typedef struct
{
    u8  frames[FRAME_COUNT][FRAME_BUFFER_SIZE];
    u8  lines[(MAX_LINE_SIZE * STREAM_JPEG_MCU_LINES + 0xFFF) & ~0xFFF];
    u8  encoderStack[THREAD_STACK];
    u8  serverStack[THREAD_STACK];
}   StreamWork;

typedef struct
{
    u32 address;
    u32 stride;
    u32 lineSize;
    u32 lineCount;
    u32 format;
}   ScreenSource;

typedef struct
{
    u8         *dst;
    const u8   *src;
    u32         lineSize;
    u32         stride;
    u32         count;
}   CopyArgs;

static StreamWork      *g_work;
static u8              *g_snapshot;
static MyThread         g_encoderThread;
static MyThread         g_serverThread;
static Handle           g_readyEvent;
static Handle           g_wakeEvent;

static vu32             g_isRunning;
static vu32             g_shouldStop;
static vu32             g_screenMask;
static vu32             g_isRequested[STREAM_SCREEN_COUNT];
static vu32             g_writeCount;
static vu32             g_readCount;
static vu32             g_encodeTime;

static StreamFrame      g_frames[FRAME_COUNT];
static u32              g_lastHash[STREAM_SCREEN_COUNT];
static bool             g_isRepeatNeeded[STREAM_SCREEN_COUNT];

static u32              g_quality = STREAM_QUALITY_MEDIUM;
static bool             g_isQualityLoaded;

bool    ScreenStream_IsRunning(void)
{
    return g_isRunning;
}

bool    ScreenStream_ShouldStop(void)
{
    return g_shouldStop || preTerminationRequested;
}

u32     ScreenStream_GetQuality(void)
{
    if (!g_isQualityLoaded)
    {
        u32 quality;

        if (YotaData_Read(YOTADATA_SECTION_STREAM_QUALITY, &quality, sizeof(quality)) == sizeof(quality)
            && quality < STREAM_QUALITY_COUNT)
            g_quality = quality;
        g_isQualityLoaded = true;
    }
    return g_quality;
}

void    ScreenStream_SetQuality(u32 quality)
{
    g_quality = quality % STREAM_QUALITY_COUNT;
    g_isQualityLoaded = true;
    YotaData_Write(YOTADATA_SECTION_STREAM_QUALITY, &g_quality, sizeof(g_quality));
}

void    ScreenStream_RequestScreen(u32 screen)
{
    g_isRequested[screen] = true;
}

void    ScreenStream_SetScreenMask(u32 mask)
{
    if (g_screenMask != mask)
    {
        g_screenMask = mask;
        svcSignalEvent(g_wakeEvent);
    }
}

void    ScreenStream_GetStats(u32 *encodeMicroseconds, u32 *isDirect)
{
    *encodeMicroseconds = g_encodeTime;
    *isDirect = g_snapshot == NULL;
}

const StreamFrame  *ScreenStream_WaitFrame(s64 timeout)
{
    if (g_readCount == g_writeCount)
        svcWaitSynchronization(g_readyEvent, timeout);
    if (g_readCount == g_writeCount)
        return NULL;
    __dmb();
    return &g_frames[g_readCount % FRAME_COUNT];
}

void    ScreenStream_ReleaseFrame(void)
{
    __dmb();
    ++g_readCount;
    svcSignalEvent(g_wakeEvent);
}

static bool     GetSource(ScreenSource *source, u32 screen)
{
    static const u8 pixelSizes[] = { 4, 3, 2, 2, 2 };

    bool    isTop = screen == STREAM_SCREEN_TOP;
    u32     format = (isTop ? GPU_FB_TOP_FMT : GPU_FB_BOTTOM_FMT) & 7;
    u32     width;
    u32     end;
    bool    is3d;

    if (format >= sizeof(pixelSizes))
        return false;

    Draw_GetCurrentScreenInfo(&width, &is3d, isTop);
    source->address = isTop && (GPU_FB_TOP_SEL & 1) ? GPU_FB_TOP_LEFT_ADDR_2 :
                      isTop ? GPU_FB_TOP_LEFT_ADDR_1 : Draw_GetCurrentFramebufferAddress(false, true);
    source->stride = isTop ? GPU_FB_TOP_STRIDE : GPU_FB_BOTTOM_STRIDE;
    source->format = format;
    source->lineSize = STREAM_JPEG_WIDTH * pixelSizes[format];
    source->lineCount = isTop ? 400 : 320;
    if (width == 800)
        source->stride *= 2;

    if (source->stride < source->lineSize || source->stride > 0x2000)
        return false;
    end = source->address + source->stride * source->lineCount;
    if (source->address >= 0x18000000 && end <= 0x18600000)
        return true;
    return source->address >= 0x20000000 && end <= (isN3DS ? 0x30000000 : 0x28000000);
}

static void     CopyLinesKernel(const CopyArgs *args)
{
    u8         *dst = args->dst;
    const u8   *src = args->src;

    for (u32 i = 0; i < args->count; ++i, dst += args->lineSize, src += args->stride)
        memcpy(dst, src, args->lineSize);
}

static void     CopyLines(u8 *dst, const ScreenSource *source, u32 first, u32 count)
{
    CopyArgs args =
    {
        dst, (const u8 *)KERNPA2VA(source->address + first * source->stride), source->lineSize, source->stride, count
    };

    svcFlushDataCacheRange((void *)args.src, count * source->stride);
    svcCustomBackdoor(CopyLinesKernel, &args);
}

static u32      Hash(u32 hash, const u8 *data, u32 size)
{
    const u32 *words = (const u32 *)data;

    for (u32 i = 0; i < size / 4; ++i)
        hash = (hash ^ words[i]) * 0x01000193;
    return hash;
}

static u32      Encode(u8 *out, const ScreenSource *source, u32 *hash)
{
    static StreamJpeg jpeg;

    u32 value = 0x811C9DC5 ^ source->format;

    if (!StreamJpeg_Begin(&jpeg, out, FRAME_BUFFER_SIZE - SCREEN_STREAM_HEADER_SIZE - FRAME_TRAILER_SIZE, source->lineCount))
        return 0;

    for (u32 line = 0; line < source->lineCount && !jpeg.isOverflow; line += STREAM_JPEG_MCU_LINES)
    {
        const u8 *lines = g_work->lines;

        if (g_snapshot != NULL)
            lines = g_snapshot + line * source->lineSize;
        else
        {
            CopyLines(g_work->lines, source, line, STREAM_JPEG_MCU_LINES);
            value = Hash(value, lines, source->lineSize * STREAM_JPEG_MCU_LINES);
        }
        StreamJpeg_AddLines(&jpeg, lines, source->lineSize, source->format);
    }
    if (g_snapshot == NULL)
        *hash = value;
    return StreamJpeg_End(&jpeg);
}

static void     WaitForFlip(u32 screen, ScreenSource *source)
{
    u32 address = source->address;

    for (u32 i = 0; i < 17 && source->address == address; ++i)
    {
        svcSleepThread(1000 * 1000LL);
        if (!GetSource(source, screen))
            return;
    }
}

static bool     MakeFrame(u32 screen)
{
    static const u8 qualities[STREAM_QUALITY_COUNT] = { 35, 60, 85 };

    StreamFrame    *frame = &g_frames[g_writeCount % FRAME_COUNT];
    u8             *buffer = g_work->frames[g_writeCount % FRAME_COUNT];
    u8             *image = buffer + SCREEN_STREAM_HEADER_SIZE;
    bool            isRequested = g_isRequested[screen];
    u32             hash = 0;
    ScreenSource    source;
    char            header[SCREEN_STREAM_HEADER_SIZE];
    u32             headerSize, size;
    u64             start;

    if (!GetSource(&source, screen))
        return false;
    g_isRequested[screen] = false;

    if (g_snapshot == NULL)
    {
        WaitForFlip(screen, &source);
        if (!GetSource(&source, screen))
            return false;
    }

    start = svcGetSystemTick();
    if (g_snapshot != NULL)
    {
        for (u32 line = 0; line < source.lineCount; line += STREAM_JPEG_MCU_LINES)
            CopyLines(g_snapshot + line * source.lineSize, &source, line, STREAM_JPEG_MCU_LINES);
        hash = Hash(0x811C9DC5 ^ source.format, g_snapshot, source.lineSize * source.lineCount);
        if (!isRequested && !g_isRepeatNeeded[screen] && hash == g_lastHash[screen])
            return false;
    }

    StreamJpeg_SetQuality(qualities[g_quality]);
    size = Encode(image, &source, &hash);
    if (size == 0)
    {
        StreamJpeg_SetQuality(FALLBACK_QUALITY);
        size = Encode(image, &source, &hash);
    }
    g_encodeTime = (u32)((svcGetSystemTick() - start) * 1000 / TICKS_PER_MS);
    if (size == 0)
    {
        g_isRequested[screen] = g_isRequested[screen] || isRequested;
        return false;
    }
    if (!isRequested && !g_isRepeatNeeded[screen] && hash == g_lastHash[screen])
        return false;
    g_isRepeatNeeded[screen] = isRequested || hash != g_lastHash[screen];
    g_lastHash[screen] = hash;

    headerSize = (u32)sprintf(header, "Content-Type: image/jpeg\r\nContent-Length: %lu\r\n\r\n", size);
    memcpy(image - headerSize, header, headerSize);
    memcpy(image + size, FRAME_TRAILER, FRAME_TRAILER_SIZE);
    frame->data = image - headerSize;
    frame->size = headerSize + size + FRAME_TRAILER_SIZE;
    frame->screen = screen;
    __dmb();
    ++g_writeCount;
    svcSignalEvent(g_readyEvent);
    return true;
}

static void     EncoderMain(void)
{
    u64 interval = (isN3DS ? 16 : 40) * TICKS_PER_MS;
    u64 next[STREAM_SCREEN_COUNT] = { 0 };

    StreamJpeg_Init();
    while (!ScreenStream_ShouldStop())
    {
        u32 mask = g_screenMask;
        u32 screen;
        u64 now;

        if (mask == 0 || g_writeCount - g_readCount == FRAME_COUNT)
        {
            svcWaitSynchronization(g_wakeEvent, 50 * 1000 * 1000LL);
            continue;
        }

        screen = next[STREAM_SCREEN_BOTTOM] < next[STREAM_SCREEN_TOP] ? STREAM_SCREEN_BOTTOM : STREAM_SCREEN_TOP;
        if ((mask & (1u << screen)) == 0)
            screen ^= 1;

        now = svcGetSystemTick();
        if (now < next[screen])
        {
            svcSleepThread((s64)((next[screen] - now) * 1000 / TICKS_PER_MS) * 1000);
            continue;
        }

        next[screen] = now + interval;
        if (!MakeFrame(screen) && !isN3DS)
            next[screen] += interval;
        if (!isN3DS)
            svcSleepThread(2 * 1000 * 1000LL);
    }
}

static void     FreeMemory(void)
{
    u32 tmp;

    if (g_snapshot != NULL)
        svcControlMemory(&tmp, (u32)g_snapshot, 0, SNAPSHOT_SIZE, MEMOP_FREE, 0);
    if (g_work != NULL)
        svcControlMemory(&tmp, (u32)g_work, 0, sizeof(StreamWork), MEMOP_FREE, 0);
    g_snapshot = NULL;
    g_work = NULL;
}

static u32      GetFreeMemory(void)
{
    return (u32)osGetMemRegionFree(MEMREGION_SYSTEM);
}

static Result   AllocateMemory(void)
{
    u32     tmp;
    Result  res;

    if (GetFreeMemory() < sizeof(StreamWork) + KEEP_FREE_SIZE)
        return MAKERESULT(RL_PERMANENT, RS_OUTOFRESOURCE, RM_APPLICATION, RD_OUT_OF_MEMORY);

    res = svcControlMemoryEx(&tmp, WORK_ADDRESS, 0, sizeof(StreamWork), MEMOP_ALLOC | MEMOP_REGION_SYSTEM, MEMPERM_READWRITE, true);
    if (R_FAILED(res))
        return res;
    g_work = (StreamWork *)WORK_ADDRESS;

    if (isN3DS && GetFreeMemory() >= SNAPSHOT_SIZE + KEEP_FREE_SIZE
        && R_SUCCEEDED(svcControlMemoryEx(&tmp, SNAPSHOT_ADDRESS, 0, SNAPSHOT_SIZE, MEMOP_ALLOC | MEMOP_REGION_SYSTEM, MEMPERM_READWRITE, true)))
        g_snapshot = (u8 *)SNAPSHOT_ADDRESS;
    return 0;
}

static void     CloseEvents(void)
{
    svcCloseHandle(g_readyEvent);
    svcCloseHandle(g_wakeEvent);
    g_readyEvent = 0;
    g_wakeEvent = 0;
}

Result  ScreenStream_Start(void)
{
    Result res;

    if (g_isRunning)
        return 0;

    ScreenStream_GetQuality();
    g_shouldStop = false;
    g_screenMask = 0;
    g_writeCount = 0;
    g_readCount = 0;
    g_encodeTime = 0;
    memset(g_lastHash, 0, sizeof(g_lastHash));
    memset(g_isRepeatNeeded, 0, sizeof(g_isRepeatNeeded));

    res = miniSocInit();
    if (R_FAILED(res))
        return res;

    res = AllocateMemory();
    if (R_SUCCEEDED(res))
        res = svcCreateEvent(&g_readyEvent, RESET_ONESHOT);
    if (R_SUCCEEDED(res))
        res = svcCreateEvent(&g_wakeEvent, RESET_ONESHOT);
    if (R_SUCCEEDED(res))
        res = MyThread_Create(&g_serverThread, StreamHttp_Run, g_work->serverStack, THREAD_STACK, 0x20, CORE_SYSTEM);
    if (R_SUCCEEDED(res))
    {
        res = -1;
        if (isN3DS)
            res = MyThread_Create(&g_encoderThread, EncoderMain, g_work->encoderStack, THREAD_STACK, 0x30, 2);
        if (R_FAILED(res))
            res = MyThread_Create(&g_encoderThread, EncoderMain, g_work->encoderStack, THREAD_STACK, 0x3A, CORE_SYSTEM);
        if (R_FAILED(res))
        {
            g_shouldStop = true;
            MyThread_Join(&g_serverThread, -1LL);
        }
    }

    if (R_FAILED(res))
    {
        CloseEvents();
        FreeMemory();
        miniSocExit();
        return res;
    }
    g_isRunning = true;
    return 0;
}

Result  ScreenStream_Stop(s64 timeout)
{
    Result res;

    if (!g_isRunning)
        return 0;

    g_shouldStop = true;
    svcSignalEvent(g_wakeEvent);
    svcSignalEvent(g_readyEvent);
    if (g_encoderThread.handle != 0)
    {
        res = MyThread_Join(&g_encoderThread, timeout);
        if (res != 0)
            return res;
    }
    if (g_serverThread.handle != 0)
    {
        res = MyThread_Join(&g_serverThread, timeout);
        if (res != 0)
            return res;
    }

    CloseEvents();
    FreeMemory();
    miniSocExit();
    g_isRunning = false;
    return 0;
}
