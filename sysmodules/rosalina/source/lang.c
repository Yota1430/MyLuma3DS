#include <3ds.h>
#include "lang.h"
#include "yota_data.h"

static Language g_language = LANGUAGE_ENGLISH;

void        Lang_Load(void)
{
    u32 value = LANGUAGE_ENGLISH;

    if (YotaData_Read(YOTADATA_SECTION_LANGUAGE, &value, sizeof(value)) == sizeof(value) && value < LANGUAGE_COUNT)
        g_language = (Language)value;
}

void        Lang_Set(Language language)
{
    u32 value = language;

    if (language == g_language)
        return;
    g_language = language;
    YotaData_Write(YOTADATA_SECTION_LANGUAGE, &value, sizeof(value));
}

Language    Lang_Get(void)
{
    return g_language;
}

const char *T(const char *text)
{
    u32 hash = 0x811C9DC5;
    u32 first = 0;
    u32 last = langJapaneseCount;

    if (g_language != LANGUAGE_JAPANESE || text == NULL)
        return text;
    for (const char *c = text; *c != 0; ++c)
        hash = (hash ^ (u8)*c) * 0x01000193;
    while (first < last)
    {
        u32 middle = (first + last) / 2;

        if (langJapanese[middle].hash == hash)
            return langJapanese[middle].text;
        if (langJapanese[middle].hash < hash)
            first = middle + 1;
        else
            last = middle;
    }
    return text;
}

const u16  *Lang_GetGlyph(const char *text)
{
    u32 lead = (u8)text[0];
    u32 trail = (u8)text[1];
    u32 index;

    if (lead == 0 || lead > LANG_LEAD_COUNT || trail < 0x80)
        return NULL;
    index = (lead - 1) * LANG_TRAILS + trail - 0x80;
    return index < langGlyphCount ? langGlyphs[index] : NULL;
}
