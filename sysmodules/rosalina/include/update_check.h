#pragma once

#include <3ds/types.h>

void        UpdateCheck_Tick(void);
bool        UpdateCheck_Cancel(s64 timeout);
void        UpdateCheck_SetLatest(const char *tag);
const char *UpdateCheck_GetNewTag(void);

void        UpdateCheck_UpdateMenu(void);
void        UpdateCheck_MenuCallback(void);
