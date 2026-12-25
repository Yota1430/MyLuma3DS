#pragma once

#include <3ds/types.h>

#define LANG_GLYPH_WIDTH    10
#define LANG_GLYPH_HEIGHT   11
#define LANG_TRAILS         128
#define LANG_LEAD_COUNT     7

typedef enum Language
{
    LANGUAGE_ENGLISH = 0,
    LANGUAGE_JAPANESE,
    LANGUAGE_COUNT
} Language;

typedef struct LangEntry
{
    u32         hash;
    const char *text;
} LangEntry;

extern const LangEntry  langJapanese[];
extern const u32        langJapaneseCount;
extern const u16        langGlyphs[][LANG_GLYPH_HEIGHT];
extern const u32        langGlyphCount;
extern const char       langJapaneseName[];
extern const char       langMenuEntry[];

void        Lang_Load(void);
void        Lang_Set(Language language);
Language    Lang_Get(void);
const char *T(const char *text) __attribute__((format_arg(1)));
const u16  *Lang_GetGlyph(const char *text);
