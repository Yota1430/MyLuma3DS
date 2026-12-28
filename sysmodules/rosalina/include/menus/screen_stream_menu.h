#pragma once

#include "menu.h"

extern Menu screenStreamMenu;

void    ScreenStreamMenu_Update(void);
void    ScreenStreamMenu_StartStop(void);
void    ScreenStreamMenu_ShowAddress(void);
void    ScreenStreamMenu_ChangeQuality(void);
void    ScreenStreamMenu_ChangeButtons(void);
void    ScreenStreamMenu_ChangeCode(void);
bool    ScreenStreamMenu_IsRunning(void);
