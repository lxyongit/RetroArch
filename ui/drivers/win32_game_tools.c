/* RetroArch native game panels. Licensed under GPLv3 or later. */
#ifdef HAVE_CONFIG_H
#include "../../config.h"
#endif
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <compat/posix_string.h>
#include <encodings/utf.h>
#include <formats/image.h>
#include "win32_game_tools.h"
#include "../desktop_game_tools.h"

/* These short-lived buffers are used only by synchronous native UI calls.
 * A ring permits several localized arguments in the same Win32 call. */
const wchar_t *win32_game_tools_label(enum msg_hash_enums message)
{
   static wchar_t labels[8][1024];
   static unsigned next;
   wchar_t *result = labels[next++ % 8];
   wchar_t *wide = utf8_to_utf16_string_alloc(msg_hash_to_str(message));
   result[0] = L'\0';
   if (wide)
   {
      lstrcpynW(result, wide, 1024);
      free(wide);
   }
   return result;
}

#if defined(__WINRT__) || defined(_XBOX)
void win32_button_mapping_show(HWND owner) { (void)owner; }
void win32_game_tools_show(HWND owner, bool saves)
{
   (void)owner;
   (void)saves;
}
bool win32_game_tools_process_message(MSG *message)
{
   (void)message;
   return false;
}
void win32_game_tools_destroy(void) { }
#else

enum { DGTW_LIST = 6100, DGTW_PICKER, DGTW_TOGGLE,
       DGTW_LOAD, DGTW_WRITE, DGTW_DELETE };

typedef struct dgtw_panel
{
   HWND window, list, status, picker, toggle, preview, placeholder, time;
   HFONT font;
   HBITMAP bitmap;
   unsigned generation;
   int selected, dpi, pending_slot;
   FILETIME pending_modified;
   DWORD pending_deadline;
   bool saves, was_running;
} dgtw_panel_t;

static dgtw_panel_t dgtw_saves, dgtw_cheats;
static const wchar_t dgtw_class[] = L"RetroArchGameTools";

static void dgtw_text(HWND control, const char *text)
{
   wchar_t *wide = utf8_to_utf16_string_alloc(text ? text : "");
   if (wide)
   {
      SetWindowTextW(control, wide);
      free(wide);
   }
}

static void dgtw_add(HWND list, const char *text)
{
   wchar_t *wide = utf8_to_utf16_string_alloc(text ? text : "");
   if (wide)
   {
      SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)wide);
      free(wide);
   }
}

static HWND dgtw_control(dgtw_panel_t *panel, const wchar_t *type,
      const wchar_t *title, DWORD style, int x, int y, int w, int h, int id)
{
   HWND control = CreateWindowExW(0, type, title, WS_CHILD | WS_VISIBLE | style,
         MulDiv(x, panel->dpi, 96), MulDiv(y, panel->dpi, 96),
         MulDiv(w, panel->dpi, 96), MulDiv(h, panel->dpi, 96),
         panel->window, (HMENU)(INT_PTR)id, GetModuleHandle(NULL), NULL);
   SendMessageW(control, WM_SETFONT, (WPARAM)panel->font, TRUE);
   return control;
}

static FILETIME dgtw_modified(const char *path)
{
   FILETIME time = {0, 0};
   WIN32_FILE_ATTRIBUTE_DATA data;
   wchar_t *wide = utf8_to_utf16_string_alloc(path);
   if (wide && GetFileAttributesExW(wide, GetFileExInfoStandard, &data))
      time = data.ftLastWriteTime;
   free(wide);
   return time;
}

static void dgtw_preview(dgtw_panel_t *panel)
{
   desktop_save_slot_t state;
   FILETIME modified, local;
   SYSTEMTIME time;
   char caption[128];
   struct texture_image image;
   BITMAPINFO info;
   void *pixels;
   HDC dc, target;
   HGDIOBJ old;
   int selected = (int)SendMessageW(panel->list, LB_GETCURSEL, 0, 0);
   int w = MulDiv(160, panel->dpi, 96), h = MulDiv(100, panel->dpi, 96);
   SendMessageW(panel->preview, STM_SETIMAGE, IMAGE_BITMAP, 0);
   if (panel->bitmap)
      DeleteObject(panel->bitmap);
   panel->bitmap = NULL;
   ShowWindow(panel->placeholder, SW_SHOWNA);
   SetWindowTextW(panel->time, win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_UNSAVED));
   memset(&state, 0, sizeof(state));
   if (selected >= 0)
      desktop_game_tools_save_slot((unsigned)selected, &state);
   EnableWindow(GetDlgItem(panel->window, DGTW_WRITE),
         selected >= 0 && desktop_game_tools_running() && !desktop_game_tools_save_busy());
   EnableWindow(GetDlgItem(panel->window, DGTW_LOAD),
         state.exists && !desktop_game_tools_save_busy());
   EnableWindow(GetDlgItem(panel->window, DGTW_DELETE),
         state.exists && !desktop_game_tools_save_busy());
   if (!state.exists)
      return;
   modified = dgtw_modified(state.path);
   if (FileTimeToLocalFileTime(&modified, &local) && FileTimeToSystemTime(&local, &time))
   {
      snprintf(caption, sizeof(caption),
            "%04u-%02u-%02u %02u:%02u:%02u", time.wYear, time.wMonth,
            time.wDay, time.wHour, time.wMinute, time.wSecond);
      dgtw_text(panel->time, caption);
   }
   memset(&image, 0, sizeof(image));
   if (!image_texture_load(&image, state.thumbnail) || !image.pixels ||
         !image.width || !image.height)
   {
      image_texture_free(&image);
      return;
   }
   memset(&info, 0, sizeof(info));
   info.bmiHeader.biSize = sizeof(info.bmiHeader);
   info.bmiHeader.biWidth = w;
   info.bmiHeader.biHeight = -h;
   info.bmiHeader.biPlanes = 1;
   info.bmiHeader.biBitCount = 32;
   info.bmiHeader.biCompression = BI_RGB;
   dc = GetDC(panel->preview);
   panel->bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
   target = CreateCompatibleDC(dc);
   if (panel->bitmap && target)
   {
      int draw_w = w, draw_h = h;
      RECT rect = {0, 0, w, h};
      old = SelectObject(target, panel->bitmap);
      FillRect(target, &rect, (HBRUSH)(COLOR_WINDOW + 1));
      if ((double)image.width / image.height > (double)w / h)
         draw_h = (int)((double)w * image.height / image.width);
      else
         draw_w = (int)((double)h * image.width / image.height);
      info.bmiHeader.biWidth = (LONG)image.width;
      info.bmiHeader.biHeight = -(LONG)image.height;
      SetStretchBltMode(target, HALFTONE);
      StretchDIBits(target, (w - draw_w) / 2, (h - draw_h) / 2, draw_w, draw_h,
            0, 0, image.width, image.height, image.pixels, &info, DIB_RGB_COLORS, SRCCOPY);
      SelectObject(target, old);
      ShowWindow(panel->placeholder, SW_HIDE);
      SendMessageW(panel->preview, STM_SETIMAGE, IMAGE_BITMAP, (LPARAM)panel->bitmap);
   }
   if (target)
      DeleteDC(target);
   ReleaseDC(panel->preview, dc);
   image_texture_free(&image);
}

static void dgtw_picker(dgtw_panel_t *panel)
{
   size_t count, j;
   const desktop_cheat_t *cheats = desktop_game_tools_cheats(&count);
   int selected = (int)SendMessageW(panel->list, LB_GETCURSEL, 0, 0);
   ShowWindow(panel->picker, SW_HIDE);
   ShowWindow(panel->toggle, SW_HIDE);
   if (selected < 0 || (size_t)selected >= count)
      return;
   panel->selected = selected;
   if (!cheats[selected].num_options)
   {
      SendMessageW(panel->toggle, BM_SETCHECK,
            cheats[selected].enabled ? BST_CHECKED : BST_UNCHECKED, 0);
      ShowWindow(panel->toggle, SW_SHOWNA);
      return;
   }
   SendMessageW(panel->picker, LB_RESETCONTENT, 0, 0);
   SendMessageW(panel->picker, LB_ADDSTRING, 0, (LPARAM)win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_OFF));
   for (j = 0; j < cheats[selected].num_options; j++)
      dgtw_add(panel->picker, cheats[selected].options[j].name);
   SendMessageW(panel->picker, LB_SETCURSEL,
         cheats[selected].enabled ? cheats[selected].selected + 1 : 0, 0);
   ShowWindow(panel->picker, SW_SHOWNA);
}

static void dgtw_refresh(dgtw_panel_t *panel)
{
   size_t count = 0, i;
   const desktop_cheat_t *cheats;
   int selected = (int)SendMessageW(panel->list, LB_GETCURSEL, 0, 0);
   if (panel->generation != desktop_game_tools_generation())
      selected = 0;
   panel->generation = desktop_game_tools_generation();
   panel->was_running = desktop_game_tools_running();
   SendMessageW(panel->list, LB_RESETCONTENT, 0, 0);
   if (panel->saves)
   {
      if (panel->was_running)
         for (i = 0; i < 10; i++)
         {
            desktop_save_slot_t state;
            char caption[96];
            desktop_game_tools_save_slot((unsigned)i, &state);
            snprintf(caption, sizeof(caption), state.exists
                  ? msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_SLOT) : msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_EMPTY_SLOT), (unsigned)i);
            dgtw_add(panel->list, caption);
         }
      SendMessageW(panel->list, LB_SETCURSEL, selected < 0 ? 0 : selected, 0);
      dgtw_preview(panel);
   }
   else
   {
      cheats = desktop_game_tools_cheats(&count);
      for (i = 0; i < count; i++)
         dgtw_add(panel->list, cheats[i].title);
      SendMessageW(panel->list, LB_SETCURSEL,
            selected >= 0 && (size_t)selected < count ? selected : 0, 0);
      dgtw_picker(panel);
   }
   dgtw_text(panel->status, !panel->was_running ? msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_START_GAME)
         : (!panel->saves && *desktop_game_tools_cheat_error()
            ? desktop_game_tools_cheat_error() : (!panel->saves && !count
               ? msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_NO_CHEATS) : "")));
}

static void dgtw_action(dgtw_panel_t *panel, unsigned action)
{
   int selected = (int)SendMessageW(panel->list, LB_GETCURSEL, 0, 0);
   desktop_save_slot_t state;
   bool ok;
   if (panel->generation != desktop_game_tools_generation())
   {
      dgtw_refresh(panel);
      return;
   }
   if (panel->pending_slot >= 0)
   {
      dgtw_text(panel->status, msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_BUSY));
      return;
   }
   if (selected < 0 || !desktop_game_tools_save_slot((unsigned)selected, &state))
      return;
   if (state.exists && action != DGTW_LOAD &&
         MessageBoxW(panel->window, action == DGTW_DELETE
               ? win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_DELETE_CONFIRM)
               : win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_OVERWRITE_CONFIRM),
               action == DGTW_DELETE ? win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_DELETE_TITLE) : win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_OVERWRITE_TITLE),
               MB_OKCANCEL | MB_ICONQUESTION | MB_TOPMOST) != IDOK)
      return;
   panel->pending_modified = dgtw_modified(state.path);
   ok = action == DGTW_LOAD ? desktop_game_tools_load_save((unsigned)selected)
         : (action == DGTW_DELETE ? desktop_game_tools_delete_save((unsigned)selected)
            : desktop_game_tools_write_save((unsigned)selected));
   dgtw_refresh(panel);
   dgtw_text(panel->status, ok ? (action == DGTW_WRITE ? msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_SAVING)
         : (action == DGTW_LOAD ? msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_LOAD_REQUESTED) : msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_DELETED)))
         : desktop_game_tools_error());
   if (ok && action == DGTW_WRITE)
   {
      panel->pending_slot = selected;
      panel->pending_deadline = GetTickCount() + 8000;
   }
}

static LRESULT CALLBACK dgtw_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
   dgtw_panel_t *panel = (dgtw_panel_t*)GetWindowLongPtrW(window, GWLP_USERDATA);
   if (message == WM_CREATE)
   {
      panel = (dgtw_panel_t*)((CREATESTRUCTW*)lparam)->lpCreateParams;
      panel->window = window;
      SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)panel);
      panel->font = CreateFontW(-MulDiv(10, panel->dpi, 72), 0, 0, 0, FW_NORMAL,
            FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
            CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Segoe UI");
      dgtw_control(panel, L"STATIC", panel->saves ? win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_SAVES) : win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_CHEATS),
            0, 20, 18, 190, 24, 0);
      dgtw_control(panel, L"STATIC", panel->saves
            ? win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_SAVE_HINT)
            : win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_CHEAT_HINT),
            0, 330, 18, 300, 24, 0);
      panel->status = dgtw_control(panel, L"STATIC", L"", 0, 20, 48, 600, 24, 0);
      panel->list = dgtw_control(panel, L"LISTBOX", L"",
            WS_BORDER | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            20, 76, panel->saves ? 410 : 620, panel->saves ? 350 : 270, DGTW_LIST);
      if (panel->saves)
      {
         panel->preview = dgtw_control(panel, L"STATIC", L"", SS_BITMAP | SS_CENTERIMAGE,
               465, 100, 160, 100, 0);
         panel->placeholder = dgtw_control(panel, L"STATIC", win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_NO_THUMBNAIL),
               SS_CENTER | SS_CENTERIMAGE, 465, 100, 160, 100, 0);
         dgtw_control(panel, L"STATIC", win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_PREVIEW),
               0, 465, 76, 160, 20, 0);
         panel->time = dgtw_control(panel, L"STATIC", L"", 0, 465, 214, 170, 48, 0);
         dgtw_control(panel, L"BUTTON", win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_LOAD), WS_TABSTOP,
               120, 448, 90, 32, DGTW_LOAD);
         dgtw_control(panel, L"BUTTON", win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_WRITE), WS_TABSTOP,
               230, 448, 110, 32, DGTW_WRITE);
         dgtw_control(panel, L"BUTTON", win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_DELETE), WS_TABSTOP,
               360, 448, 90, 32, DGTW_DELETE);
      }
      else
      {
         dgtw_control(panel, L"STATIC", win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_CURRENT_OPTION), 0, 20, 370, 100, 24, 0);
         panel->picker = dgtw_control(panel, L"LISTBOX", L"",
               WS_BORDER | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
               130, 366, 470, 110, DGTW_PICKER);
         panel->toggle = dgtw_control(panel, L"BUTTON", win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_ENABLE), WS_TABSTOP | BS_AUTOCHECKBOX,
               510, 366, 90, 28, DGTW_TOGGLE);
      }
      SetTimer(window, 1, 250, NULL);
      dgtw_refresh(panel);
      return 0;
   }
   if (!panel)
      return DefWindowProcW(window, message, wparam, lparam);
   switch (message)
   {
      case WM_COMMAND:
         if (panel->generation != desktop_game_tools_generation())
         {
            dgtw_refresh(panel);
            return 0;
         }
         if (LOWORD(wparam) == DGTW_LIST && HIWORD(wparam) == LBN_SELCHANGE)
         {
            if (panel->saves)
               dgtw_preview(panel);
            else
               dgtw_picker(panel);
         }
         else if (LOWORD(wparam) >= DGTW_LOAD && LOWORD(wparam) <= DGTW_DELETE)
            dgtw_action(panel, LOWORD(wparam));
         else if ((LOWORD(wparam) == DGTW_PICKER && HIWORD(wparam) == LBN_SELCHANGE) ||
               (LOWORD(wparam) == DGTW_TOGGLE && HIWORD(wparam) == BN_CLICKED))
         {
            int choice = LOWORD(wparam) == DGTW_PICKER
                  ? (int)SendMessageW(panel->picker, LB_GETCURSEL, 0, 0) - 1
                  : (SendMessageW(panel->toggle, BM_GETCHECK, 0, 0) == BST_CHECKED ? 0 : -1);
            bool ok = desktop_game_tools_set_cheat((size_t)panel->selected, choice);
            dgtw_refresh(panel);
            if (!ok)
               dgtw_text(panel->status, desktop_game_tools_error());
         }
         return 0;
      case WM_TIMER:
         if (panel->generation != desktop_game_tools_generation() ||
               panel->was_running != desktop_game_tools_running())
         {
            panel->pending_slot = -1;
            dgtw_refresh(panel);
         }
         if (panel->pending_slot >= 0 && !desktop_game_tools_save_busy())
         {
            desktop_save_slot_t state;
            FILETIME modified;
            bool updated = desktop_game_tools_save_slot((unsigned)panel->pending_slot, &state) && state.exists;
            modified = dgtw_modified(state.path);
            updated = updated && CompareFileTime(&modified, &panel->pending_modified) != 0;
            if (updated || (LONG)(GetTickCount() - panel->pending_deadline) >= 0)
            {
               if (updated)
                  desktop_game_tools_capture_thumbnail((unsigned)panel->pending_slot);
               panel->pending_slot = -1;
               dgtw_refresh(panel);
               dgtw_text(panel->status, updated ? msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_SAVED) : msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_SAVE_FAILED));
            }
         }
         return 0;
      case WM_CLOSE:
         ShowWindow(window, SW_HIDE);
         return 0;
      case WM_DESTROY:
         KillTimer(window, 1);
         if (panel->bitmap)
            DeleteObject(panel->bitmap);
         if (panel->font)
            DeleteObject(panel->font);
         memset(panel, 0, sizeof(*panel));
         return 0;
   }
   return DefWindowProcW(window, message, wparam, lparam);
}

void win32_game_tools_show(HWND owner, bool saves)
{
   dgtw_panel_t *panel = saves ? &dgtw_saves : &dgtw_cheats;
   if (!panel->window)
   {
      WNDCLASSW type;
      HDC dc = GetDC(owner);
      RECT rect;
      memset(&type, 0, sizeof(type));
      type.lpfnWndProc = dgtw_proc;
      type.hInstance = GetModuleHandle(NULL);
      type.hCursor = LoadCursor(NULL, IDC_ARROW);
      type.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
      type.lpszClassName = dgtw_class;
      RegisterClassW(&type);
      panel->saves = saves;
      panel->pending_slot = -1;
      panel->dpi = GetDeviceCaps(dc, LOGPIXELSX);
      ReleaseDC(owner, dc);
      rect.left = rect.top = 0;
      rect.right = MulDiv(660, panel->dpi, 96);
      rect.bottom = MulDiv(500, panel->dpi, 96);
      AdjustWindowRectEx(&rect, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_TOOLWINDOW);
      panel->window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            dgtw_class, saves ? win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_SAVES) : win32_game_tools_label(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_CHEATS),
            WS_POPUP | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT,
            rect.right - rect.left, rect.bottom - rect.top, owner, NULL,
            GetModuleHandle(NULL), panel);
   }
   if (panel->window)
   {
      dgtw_refresh(panel);
      ShowWindow(panel->window, SW_SHOW);
      SetForegroundWindow(panel->window);
   }
}

bool win32_game_tools_process_message(MSG *message)
{
   return (dgtw_saves.window && IsWindowVisible(dgtw_saves.window) &&
         IsDialogMessageW(dgtw_saves.window, message)) ||
         (dgtw_cheats.window && IsWindowVisible(dgtw_cheats.window) &&
          IsDialogMessageW(dgtw_cheats.window, message));
}

void win32_game_tools_destroy(void)
{
   if (dgtw_saves.window)
      DestroyWindow(dgtw_saves.window);
   if (dgtw_cheats.window)
      DestroyWindow(dgtw_cheats.window);
}
/* A modal editor keeps the native input loop from dispatching game hotkeys. */
enum { DGTM_PORT = 6300, DGTM_ROWS, DGTM_KEY, DGTM_PAD, DGTM_RESET_KEY, DGTM_RESET_PAD };
typedef struct dgtm_dialog
{
   dgtw_panel_t panel;
   desktop_button_mapping_t mapping;
   unsigned port, row, capture_mode, consumed_key;
   DWORD capture_deadline;
   desktop_mapping_capture_t capture;
} dgtm_dialog_t;

static void dgtm_combo_add(HWND combo, const char *name, unsigned value)
{
   wchar_t *wide = utf8_to_utf16_string_alloc(name);
   if (wide)
   {
      LRESULT item = SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)wide);
      if (item >= 0) SendMessageW(combo, CB_SETITEMDATA, item, value);
      free(wide);
   }
}

static dgtm_dialog_t *dgtm_active;

static void dgtm_fill(dgtm_dialog_t *dialog)
{
   char text[256];
   const struct retro_keybind *bind = &dialog->mapping.binds[dialog->port][dialog->row];
   desktop_mapping_key_name(bind->key, text, sizeof(text));
   dgtw_text(GetDlgItem(dialog->panel.window, DGTM_KEY), text);
   desktop_mapping_current_name(dialog->port, dialog->row, bind, text, sizeof(text));
   dgtw_text(GetDlgItem(dialog->panel.window, DGTM_PAD), text);
}

static void dgtm_stop_capture(dgtm_dialog_t *dialog)
{
   dialog->capture_mode = 0;
   KillTimer(dialog->panel.window, 2);
   dgtm_fill(dialog);
}

static enum retro_key dgtm_keyboard_key(unsigned vk, LPARAM data)
{
   bool extended = (data & (1L << 24)) != 0;
   if (vk >= 'A' && vk <= 'Z') return (enum retro_key)(RETROK_a + vk - 'A');
   if (vk >= '0' && vk <= '9') return (enum retro_key)(RETROK_0 + vk - '0');
   if (vk >= VK_F1 && vk <= VK_F15) return (enum retro_key)(RETROK_F1 + vk - VK_F1);
   if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return (enum retro_key)(RETROK_KP0 + vk - VK_NUMPAD0);
   switch (vk)
   {
      case VK_ESCAPE: return RETROK_ESCAPE;
      case VK_TAB: return RETROK_TAB;
      case VK_SPACE: return RETROK_SPACE;
      case VK_RETURN: return extended ? RETROK_KP_ENTER : RETROK_RETURN;
      case VK_BACK: return RETROK_BACKSPACE;
      case VK_DELETE: return RETROK_DELETE;
      case VK_INSERT: return RETROK_INSERT;
      case VK_HOME: return RETROK_HOME;
      case VK_END: return RETROK_END;
      case VK_PRIOR: return RETROK_PAGEUP;
      case VK_NEXT: return RETROK_PAGEDOWN;
      case VK_LEFT: return RETROK_LEFT;
      case VK_RIGHT: return RETROK_RIGHT;
      case VK_UP: return RETROK_UP;
      case VK_DOWN: return RETROK_DOWN;
      case VK_SHIFT: return ((data >> 16) & 0xff) == 0x36 ? RETROK_RSHIFT : RETROK_LSHIFT;
      case VK_CONTROL: return extended ? RETROK_RCTRL : RETROK_LCTRL;
      case VK_MENU: return extended ? RETROK_RALT : RETROK_LALT;
      case VK_LSHIFT: return RETROK_LSHIFT;
      case VK_RSHIFT: return RETROK_RSHIFT;
      case VK_LCONTROL: return RETROK_LCTRL;
      case VK_RCONTROL: return RETROK_RCTRL;
      case VK_LMENU: return RETROK_LALT;
      case VK_RMENU: return RETROK_RALT;
      case VK_LWIN: return RETROK_LSUPER;
      case VK_RWIN: return RETROK_RSUPER;
      case VK_APPS: return RETROK_MENU;
      case VK_CAPITAL: return RETROK_CAPSLOCK;
      case VK_NUMLOCK: return RETROK_NUMLOCK;
      case VK_SCROLL: return RETROK_SCROLLOCK;
      case VK_PAUSE: return RETROK_PAUSE;
      case VK_SNAPSHOT: return RETROK_PRINT;
      case VK_ADD: return RETROK_KP_PLUS;
      case VK_SUBTRACT: return RETROK_KP_MINUS;
      case VK_MULTIPLY: return RETROK_KP_MULTIPLY;
      case VK_DIVIDE: return RETROK_KP_DIVIDE;
      case VK_DECIMAL: return RETROK_KP_PERIOD;
      case 0xba: return RETROK_SEMICOLON;
      case 0xbb: return RETROK_EQUALS;
      case 0xbc: return RETROK_COMMA;
      case 0xbd: return RETROK_MINUS;
      case 0xbe: return RETROK_PERIOD;
      case 0xbf: return RETROK_SLASH;
      case 0xc0: return RETROK_BACKQUOTE;
      case 0xdb: return RETROK_LEFTBRACKET;
      case 0xdc: return RETROK_BACKSLASH;
      case 0xdd: return RETROK_RIGHTBRACKET;
      case 0xde: return RETROK_QUOTE;
      case 0xe2: return RETROK_LESS;
   }
   return RETROK_UNKNOWN;
}

/* Intercept before DialogBox handles Tab navigation, Enter or Escape. The
 * hook belongs only to this UI thread and is removed when the dialog closes. */
static LRESULT CALLBACK dgtm_keyboard_hook(int code, WPARAM wp, LPARAM lp)
{
   MSG *message = (MSG *)lp;
   dgtm_dialog_t *dialog = dgtm_active;
   if (code >= 0 && wp == PM_REMOVE && dialog &&
       (message->hwnd == dialog->panel.window || IsChild(dialog->panel.window, message->hwnd)))
   {
      bool down = message->message == WM_KEYDOWN || message->message == WM_SYSKEYDOWN;
      bool up = message->message == WM_KEYUP || message->message == WM_SYSKEYUP;
      if ((down || up) && (dialog->capture_mode || dialog->consumed_key == message->wParam))
      {
         if (down && dialog->capture_mode && !(message->lParam & (1L << 30)))
         {
            enum retro_key key = dgtm_keyboard_key((unsigned)message->wParam, message->lParam);
            dialog->consumed_key = (unsigned)message->wParam;
            if (key == RETROK_ESCAPE) dgtm_stop_capture(dialog);
            else if (dialog->capture_mode == 1 && key != RETROK_UNKNOWN)
            {
               dialog->mapping.binds[dialog->port][dialog->row].key = key;
               dgtm_stop_capture(dialog);
            }
         }
         if (up && dialog->consumed_key == message->wParam) dialog->consumed_key = 0;
         message->message = WM_NULL;
      }
   }
   return CallNextHookEx(NULL, code, wp, lp);
}

static INT_PTR CALLBACK dgtm_proc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
   dgtm_dialog_t *dialog = (dgtm_dialog_t *)GetWindowLongPtr(window, DWLP_USER);
   if (message == WM_INITDIALOG)
   {
      unsigned port, row;
      char text[128];
      HWND control;
      HDC dc = GetDC(window);
      RECT rect = {0, 0, 720, 510};
      dialog = (dgtm_dialog_t *)lp;
      SetWindowLongPtr(window, DWLP_USER, lp);
      dialog->panel.window = window;
      dialog->panel.dpi = GetDeviceCaps(dc, LOGPIXELSX);
      ReleaseDC(window, dc);
      rect.right = MulDiv(720, dialog->panel.dpi, 96);
      rect.bottom = MulDiv(510, dialog->panel.dpi, 96);
      dialog->panel.font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
      AdjustWindowRectEx(&rect, GetWindowLong(window, GWL_STYLE), FALSE, GetWindowLong(window, GWL_EXSTYLE));
      SetWindowPos(window, NULL, 0, 0, rect.right - rect.left, rect.bottom - rect.top, SWP_NOMOVE | SWP_NOZORDER);
      dgtw_text(window, msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_TITLE));
      control = dgtw_control(&dialog->panel, L"STATIC", L"", 0, 16, 12, 685, 42, 0);
      dgtw_text(control, msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_CAPTURE_HINT));
      control = dgtw_control(&dialog->panel, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 16, 58, 270, 240, DGTM_PORT);
      for (port = 0; port < MAX_USERS; port++)
      {
         snprintf(text, sizeof(text), msg_hash_to_str(MENU_ENUM_LABEL_VALUE_INPUT_USER_BINDS), port + 1);
         dgtm_combo_add(control, text, port);
      }
      SendMessageW(control, CB_SETCURSEL, 0, 0);
      control = dgtw_control(&dialog->panel, L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 16, 94, 270, 350, DGTM_ROWS);
      for (row = 0; row < DESKTOP_MAPPING_ROWS; row++)
         dgtw_add(control, desktop_mapping_label(row));
      SendMessageW(control, LB_SETCURSEL, 0, 0);
      control = dgtw_control(&dialog->panel, L"STATIC", L"", 0, 310, 104, 380, 24, 0);
      dgtw_text(control, msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_KEYBOARD));
      dgtw_control(&dialog->panel, L"BUTTON", L"", WS_TABSTOP, 310, 136, 328, 32, DGTM_KEY);
      dgtw_control(&dialog->panel, L"BUTTON", L"\u00d7", WS_TABSTOP, 650, 136, 40, 32, DGTM_RESET_KEY);
      control = dgtw_control(&dialog->panel, L"STATIC", L"", 0, 310, 190, 380, 24, 0);
      dgtw_text(control, msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_GAMEPAD));
      dgtw_control(&dialog->panel, L"BUTTON", L"", WS_TABSTOP, 310, 222, 328, 32, DGTM_PAD);
      dgtw_control(&dialog->panel, L"BUTTON", L"\u00d7", WS_TABSTOP, 650, 222, 40, 32, DGTM_RESET_PAD);
      control = dgtw_control(&dialog->panel, L"BUTTON", L"", WS_TABSTOP | BS_DEFPUSHBUTTON, 446, 464, 120, 30, IDOK);
      dgtw_text(control, msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_SAVE));
      control = dgtw_control(&dialog->panel, L"BUTTON", L"", WS_TABSTOP, 578, 464, 120, 30, IDCANCEL);
      dgtw_text(control, msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_CANCEL));
      dgtm_fill(dialog);
      return TRUE;
   }
   if (!dialog) return FALSE;
   if (message == WM_TIMER && wp == 2)
   {
      if ((LONG)(GetTickCount() - dialog->capture_deadline) >= 0 ||
          (dialog->capture_mode == 2 && desktop_mapping_capture_poll(&dialog->capture,
                &dialog->mapping.binds[dialog->port][dialog->row])))
         dgtm_stop_capture(dialog);
      return TRUE;
   }
   if (message == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE)
      dgtm_stop_capture(dialog);
   if (message == WM_COMMAND)
   {
      unsigned id = LOWORD(wp);
      if ((id == DGTM_KEY || id == DGTM_PAD) && HIWORD(wp) == BN_CLICKED)
      {
         dgtm_stop_capture(dialog);
         dialog->capture_mode = id == DGTM_KEY ? 1 : 2;
         dialog->capture_deadline = GetTickCount() + 15000;
         desktop_mapping_capture_begin(&dialog->capture, dialog->port);
         dgtw_text(GetDlgItem(window, id), msg_hash_to_str(id == DGTM_KEY
               ? MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_WAIT_KEY
               : MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_WAIT_PAD));
         SetTimer(window, 2, 16, NULL);
         return TRUE;
      }
      if (id == DGTM_RESET_KEY || id == DGTM_RESET_PAD)
      {
         struct retro_keybind *bind = &dialog->mapping.binds[dialog->port][dialog->row];
         dgtm_stop_capture(dialog);
         if (id == DGTM_RESET_KEY) bind->key = RETROK_UNKNOWN;
         else { bind->joykey = NO_BTN; bind->joyaxis = AXIS_NONE; }
         dgtm_fill(dialog);
         return TRUE;
      }
      if ((id == DGTM_PORT && HIWORD(wp) == CBN_SELCHANGE) ||
          (id == DGTM_ROWS && HIWORD(wp) == LBN_SELCHANGE))
      {
         dgtm_stop_capture(dialog);
         dialog->port = (unsigned)SendMessageW(GetDlgItem(window, DGTM_PORT), CB_GETCURSEL, 0, 0);
         dialog->row = (unsigned)SendMessageW(GetDlgItem(window, DGTM_ROWS), LB_GETCURSEL, 0, 0);
         if (dialog->port >= MAX_USERS) dialog->port = 0;
         if (dialog->row >= DESKTOP_MAPPING_ROWS) dialog->row = 0;
         dgtm_fill(dialog);
         return TRUE;
      }
      if (id == IDOK)
      {
         dgtm_stop_capture(dialog);
         if (!desktop_mapping_save(&dialog->mapping))
         {
            wchar_t *error = utf8_to_utf16_string_alloc(msg_hash_to_str(MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_ERROR));
            MessageBoxW(window, error ? error : L"", L"RetroArch", MB_OK | MB_ICONERROR);
            free(error);
            dgtm_fill(dialog);
            return TRUE;
         }
      }
      if (id == IDOK || id == IDCANCEL)
      {
         dgtm_stop_capture(dialog);
         EndDialog(window, id);
         return TRUE;
      }
   }
   if (message == WM_CLOSE) { dgtm_stop_capture(dialog); EndDialog(window, IDCANCEL); return TRUE; }
   return FALSE;
}

void win32_button_mapping_show(HWND owner)
{
   struct { DLGTEMPLATE dialog; WORD menu, window_class, title; } layout;
   HHOOK hook;
   dgtm_dialog_t *dialog;
   if (dgtm_active) return;
   dialog = (dgtm_dialog_t *)calloc(1, sizeof(*dialog));
   if (!dialog) return;
   memset(&layout, 0, sizeof(layout));
   layout.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
   layout.dialog.cx = 440;
   layout.dialog.cy = 310;
   desktop_mapping_read(&dialog->mapping);
   dgtm_active = dialog;
   desktop_mapping_session_begin();
   hook = SetWindowsHookExW(WH_GETMESSAGE, dgtm_keyboard_hook, NULL, GetCurrentThreadId());
   DialogBoxIndirectParamW(GetModuleHandle(NULL), &layout.dialog, owner, dgtm_proc, (LPARAM)dialog);
   if (hook) UnhookWindowsHookEx(hook);
   dgtm_active = NULL;
   desktop_mapping_session_end();
   free(dialog);
}

#endif
