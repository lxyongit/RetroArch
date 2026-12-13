#ifndef RETROARCH_GAME_TOOLS_WIN32_H
#define RETROARCH_GAME_TOOLS_WIN32_H
#include <windows.h>
#include <boolean.h>
#include "../../msg_hash.h"

const wchar_t *win32_game_tools_label(enum msg_hash_enums message);
void win32_button_mapping_show(HWND owner);
void win32_game_tools_show(HWND owner, bool saves);
bool win32_game_tools_process_message(MSG *message);
void win32_game_tools_destroy(void);
#endif
