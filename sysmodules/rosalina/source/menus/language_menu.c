#include <3ds.h>
#include "lang.h"
#include "menu.h"
#include "menus/language_menu.h"
#include "menus/n3ds.h"

Menu languageMenu =
{
    "Language",
    {
        { "English", METHOD, .method = &LanguageMenu_SetEnglish },
        { langJapaneseName, METHOD, .method = &LanguageMenu_SetJapanese },
        {},
    }
};

static void     SetLanguage(Language language)
{
    Lang_Set(language);
    if (isN3DS)
        N3DSMenu_UpdateStatus();
}

void    LanguageMenu_SetEnglish(void)
{
    SetLanguage(LANGUAGE_ENGLISH);
}

void    LanguageMenu_SetJapanese(void)
{
    SetLanguage(LANGUAGE_JAPANESE);
}
