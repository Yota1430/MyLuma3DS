#include <3ds.h>
#include <string.h>
#include "input_redirection.h"
#include "memory.h"
#include "stream_pad.h"
#include "yota_data.h"

#define INPUT_SIZE          20
#define INPUT_TIMEOUT       (2 * SYSCLOCK_ARM11)
#define HOLD_TIME           (SYSCLOCK_ARM11 / 20)

#define PAD_BUTTON_COUNT    12
#define PAD_MASK            0xFFF
#define TOUCH_PRESSED       0x01000000
#define TOUCH_MASK          0x00FFFFFF
#define CIRCLE_MASK         0x00FFFFFF
#define IR_BUTTON_SHIFT     9
#define IR_BUTTON_MASK      (3u << IR_BUTTON_SHIFT)
#define IR_STICK_MASK       0xFFFF0000
#define IR_FIXED_BITS       0x81

#define BUTTON_ZR           PAD_BUTTON_COUNT
#define BUTTON_HOME         (BUTTON_ZR + 2)
#define BUTTON_TOUCH        (BUTTON_HOME + 1)
#define BUTTON_COUNT        (BUTTON_TOUCH + 1)

#define FRAME_HEADER_SIZE   6
#define FRAME_BINARY        0x82
#define FRAME_CLOSE         0x88
#define FRAME_PING          0x89
#define FRAME_PONG          0x8A

typedef struct
{
    u32 pad;
    u32 touch;
    u32 circle;
    u32 ir;
    u32 special;
}   PadInput;

_Static_assert(sizeof(PadInput) == INPUT_SIZE, "PadInput must match the packet");

typedef struct
{
    u32 position;
    u8  opcode;
    u8  size;
    u8  mask[4];
    u8  payload[STREAM_PAD_MAX_PAYLOAD];
}   PadFrame;

static const PadInput   g_released =
{
    INPUT_RELEASED_PAD, INPUT_RELEASED_TOUCH, INPUT_RELEASED_CIRCLE, INPUT_RELEASED_IR, 0
};

static const char   g_letters[] = "abcdefghjkmnpqrstuvwxyz23456789";

static vu32         g_isEnabled;
static vu32         g_isCodeChanged;
static char         g_code[STREAM_PAD_CODE_SIZE + 1];
static PadFrame     g_frame;
static PadInput     g_input;
static PadInput     g_written;
static u32          g_buttons;
static u32          g_lastTouch;
static u64          g_holdUntil[BUTTON_COUNT];
static u64          g_lastInput;
static u32          g_specialButtons;

static Result   MakeCode(char *code)
{
    const u32   letterCount = sizeof(g_letters) - 1;
    u8          random[32];
    u32         length = 0;
    Result      res;

    res = psInit();
    if (R_FAILED(res))
        return res;
    while (length < STREAM_PAD_CODE_SIZE)
    {
        res = PS_GenerateRandomBytes(random, sizeof(random));
        if (R_FAILED(res))
            break;
        for (u32 i = 0; i < sizeof(random) && length < STREAM_PAD_CODE_SIZE; ++i)
            if (random[i] < 256 / letterCount * letterCount)
                code[length++] = g_letters[random[i] % letterCount];
    }
    psExit();
    return res;
}

static bool     IsCodeValid(const char *code)
{
    for (u32 i = 0; i < STREAM_PAD_CODE_SIZE; ++i)
        if (code[i] == 0 || strchr(g_letters, code[i]) == NULL)
            return false;
    return true;
}

Result  StreamPad_ChangeCode(void)
{
    char    code[STREAM_PAD_CODE_SIZE];
    Result  res = MakeCode(code);

    if (R_FAILED(res))
        return res;
    res = YotaData_Write(YOTADATA_SECTION_STREAM_CODE, code, sizeof(code));
    if (R_SUCCEEDED(res) || g_code[0] == 0)
    {
        memcpy(g_code, code, sizeof(code));
        g_isCodeChanged = true;
    }
    return res;
}

Result  StreamPad_LoadCode(void)
{
    char    code[STREAM_PAD_CODE_SIZE];
    Result  res;

    if (g_code[0] != 0)
        return 0;
    if (YotaData_Read(YOTADATA_SECTION_STREAM_CODE, code, sizeof(code)) == sizeof(code) && IsCodeValid(code))
    {
        memcpy(g_code, code, sizeof(code));
        return 0;
    }
    res = StreamPad_ChangeCode();
    return g_code[0] != 0 ? 0 : res;
}

const char  *StreamPad_GetCode(void)
{
    return g_code;
}

Result  StreamPad_Enable(void)
{
    Result res = StreamPad_LoadCode();

    if (R_SUCCEEDED(res))
        res = InputRedirection_AddUser(INPUT_USER_BROWSER);
    if (R_SUCCEEDED(res))
        g_isEnabled = true;
    return res;
}

Result  StreamPad_Disable(void)
{
    if (g_isEnabled)
    {
        g_isEnabled = false;
        svcSleepThread(50 * 1000 * 1000LL);
    }
    return InputRedirection_RemoveUser(INPUT_USER_BROWSER);
}

bool    StreamPad_IsEnabled(void)
{
    return g_isEnabled;
}

static u32      RotateLeft(u32 value, u32 count)
{
    return (value << count) | (value >> (32 - count));
}

static void     HashBlock(u32 *state, const u8 *block)
{
    u32 words[16];
    u32 a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];

    for (u32 i = 0; i < 16; ++i)
        words[i] = ((u32)block[i * 4] << 24) | (block[i * 4 + 1] << 16) | (block[i * 4 + 2] << 8) | block[i * 4 + 3];
    for (u32 i = 0; i < 80; ++i)
    {
        u32 mix, next;

        if (i >= 16)
            words[i % 16] = RotateLeft(words[(i + 13) % 16] ^ words[(i + 8) % 16] ^ words[(i + 2) % 16] ^ words[i % 16], 1);
        if (i < 20)
            mix = ((b & c) | (~b & d)) + 0x5A827999;
        else if (i < 40)
            mix = (b ^ c ^ d) + 0x6ED9EBA1;
        else if (i < 60)
            mix = ((b & c) | (b & d) | (c & d)) + 0x8F1BBCDC;
        else
            mix = (b ^ c ^ d) + 0xCA62C1D6;
        next = RotateLeft(a, 5) + mix + e + words[i % 16];
        e = d;
        d = c;
        c = RotateLeft(b, 30);
        b = a;
        a = next;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}

void    StreamPad_MakeAccept(char *out, const char *key)
{
    static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    const u32   size = STREAM_PAD_KEY_SIZE + sizeof(guid) - 1;
    u32         state[] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    u8          text[128] = { 0 };
    u8          hash[21] = { 0 };

    memcpy(text, key, STREAM_PAD_KEY_SIZE);
    memcpy(text + STREAM_PAD_KEY_SIZE, guid, sizeof(guid) - 1);
    text[size] = 0x80;
    text[126] = (u8)(size * 8 >> 8);
    text[127] = (u8)(size * 8);
    HashBlock(state, text);
    HashBlock(state, text + 64);

    for (u32 i = 0; i < 20; ++i)
        hash[i] = (u8)(state[i / 4] >> (24 - i % 4 * 8));
    for (u32 i = 0; i < sizeof(hash); i += 3)
    {
        u32 bits = (hash[i] << 16) | (hash[i + 1] << 8) | hash[i + 2];

        for (u32 j = 0; j < 4; ++j)
            *out++ = letters[(bits >> (18 - j * 6)) & 63];
    }
    out[-1] = '=';
    *out = 0;
}

static void     WriteInput(const PadInput *input)
{
    if (memcmp(input, &g_written, sizeof(g_written)) == 0 && memcmp(input, &g_released, sizeof(g_released)) == 0)
        return;
    g_written = *input;
    InputRedirection_WriteInput(input, sizeof(*input), &g_specialButtons);
}

static void     ReleaseInput(void)
{
    g_input = g_released;
    g_buttons = 0;
    memset(g_holdUntil, 0, sizeof(g_holdUntil));
    WriteInput(&g_released);
}

void    StreamPad_Open(void)
{
    ReleaseInput();
    g_isCodeChanged = false;
    g_frame.position = 0;
    g_lastInput = svcGetSystemTick();
}

void    StreamPad_Close(void)
{
    ReleaseInput();
}

static void     SetInput(const PadInput *input)
{
    u64 now = svcGetSystemTick();
    u32 buttons = ~input->pad & PAD_MASK;
    u32 pressed;

    buttons |= ((input->ir >> IR_BUTTON_SHIFT) & 3) << BUTTON_ZR;
    buttons |= (input->special & 1) << BUTTON_HOME;
    if (input->touch & TOUCH_PRESSED)
    {
        buttons |= 1u << BUTTON_TOUCH;
        g_lastTouch = TOUCH_PRESSED | (input->touch & TOUCH_MASK);
    }

    pressed = buttons & ~g_buttons;
    for (u32 i = 0; i < BUTTON_COUNT; ++i)
        if (pressed & (1u << i))
            g_holdUntil[i] = now + HOLD_TIME;
    g_buttons = buttons;
    g_input = *input;
    g_lastInput = now;
}

bool    StreamPad_Update(void)
{
    u64         now = svcGetSystemTick();
    u32         buttons = g_buttons;
    PadInput    input;

    if (!g_isEnabled || g_isCodeChanged || now - g_lastInput > INPUT_TIMEOUT)
        return false;

    for (u32 i = 0; i < BUTTON_COUNT; ++i)
        if (now < g_holdUntil[i])
            buttons |= 1u << i;

    input.pad = ~buttons & PAD_MASK;
    input.touch = buttons & (1u << BUTTON_TOUCH) ? g_lastTouch : INPUT_RELEASED_TOUCH;
    input.circle = g_input.circle & CIRCLE_MASK;
    input.ir = (g_input.ir & IR_STICK_MASK) | (((buttons >> BUTTON_ZR) << IR_BUTTON_SHIFT) & IR_BUTTON_MASK) | IR_FIXED_BITS;
    input.special = (buttons >> BUTTON_HOME) & 1;
    WriteInput(&input);
    return true;
}

StreamPadEvent  StreamPad_Receive(u8 value)
{
    PadInput input;

    if (g_frame.position == 0)
    {
        if (value != FRAME_BINARY && value != FRAME_CLOSE && value != FRAME_PING && value != FRAME_PONG)
            return STREAM_PAD_ERROR;
        g_frame.opcode = value;
    }
    else if (g_frame.position == 1)
    {
        g_frame.size = value & 0x7F;
        if ((value & 0x80) == 0 || g_frame.size > STREAM_PAD_MAX_PAYLOAD
            || (g_frame.opcode == FRAME_BINARY && g_frame.size != INPUT_SIZE))
            return STREAM_PAD_ERROR;
    }
    else if (g_frame.position < FRAME_HEADER_SIZE)
        g_frame.mask[g_frame.position - 2] = value;
    else
    {
        u32 index = g_frame.position - FRAME_HEADER_SIZE;

        g_frame.payload[index] = value ^ g_frame.mask[index % 4];
    }

    if (++g_frame.position < FRAME_HEADER_SIZE + (u32)g_frame.size || g_frame.position < FRAME_HEADER_SIZE)
        return STREAM_PAD_NONE;

    g_frame.position = 0;
    if (g_frame.opcode == FRAME_PING)
        return STREAM_PAD_PING;
    if (g_frame.opcode == FRAME_CLOSE)
        return STREAM_PAD_CLOSE;
    if (g_frame.opcode == FRAME_BINARY)
    {
        memcpy(&input, g_frame.payload, sizeof(input));
        SetInput(&input);
    }
    return STREAM_PAD_NONE;
}

const u8    *StreamPad_GetPayload(u32 *size)
{
    *size = g_frame.size;
    return g_frame.payload;
}
