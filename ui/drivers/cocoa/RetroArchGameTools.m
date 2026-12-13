/* RetroArch native game panels. Licensed under GPLv3 or later. */
#import "RetroArchGameTools.h"
#include <stdlib.h>
#include <stdio.h>
#include <defines/cocoa_defines.h>
#include "../../desktop_game_tools.h"
#include "../../../input/input_keymaps.h"
#include "../../../input/drivers/cocoa_input.h"

@interface RAGameToolsDocument : NSView
@end
@implementation RAGameToolsDocument
- (BOOL)isFlipped { return YES; }
@end

/* First-responder capture consumes keys before AppKit can activate a default
 * button or run a menu shortcut. It also receives modifier-only presses. */
@interface RAMappingButton : NSButton
{
   BOOL _listening;
}
- (void)setListening:(BOOL)listening;
@end
@implementation RAMappingButton
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event { (void)event; return YES; }
- (void)setListening:(BOOL)listening { _listening = listening; }
- (void)keyDown:(NSEvent *)event
{
   if ([event isARepeat]) return;
   if (_listening)
      [[self target] performSelector:@selector(mappingKeyEvent:) withObject:event];
   else [super keyDown:event];
}
- (void)flagsChanged:(NSEvent *)event
{
   if (_listening)
      [[self target] performSelector:@selector(mappingKeyEvent:) withObject:event];
   else [super flagsChanged:event];
}
@end

@interface RAMappingPanel : NSPanel
@end
@implementation RAMappingPanel
- (void)cancelOperation:(id)sender
{
   [[self delegate] performSelector:@selector(cancelMapping:) withObject:sender];
}
@end

/* Keep the ivars in a subclass so old Obj-C runtimes can build these panels. */
@interface RAGameToolsController : RetroArchGameTools
{
   desktop_button_mapping_t _mapping;
   NSPopUpButton *_mappingPort;
   RAMappingButton *_mappingKeys[DESKTOP_MAPPING_ROWS];
   RAMappingButton *_mappingPads[DESKTOP_MAPPING_ROWS];
   RAMappingButton *_mappingListener;
   desktop_mapping_capture_t _mappingCapture;
   NSTimer *_mappingTimer;
   id _mappingMonitor;
   NSTimeInterval _mappingDeadline;
   unsigned _mappingRow;
   BOOL _mappingKeyboard;
   unsigned _mappingPlayer;
   BOOL _mappingOpen;
   NSPanel *_mappingPanel;
   NSPanel *_cheatPanel;
   NSPanel *_savePanel;
   NSView *_cheatRows;
   NSView *_saveRows;
   NSTextField *_cheatStatus;
   NSTextField *_saveStatus;
   NSAlert *_saveAlert;
   unsigned _cheatGeneration;
   unsigned _saveGeneration;
   BOOL _cheatsRunning;
   BOOL _savesRunning;
   int _pendingSlot;
   NSTimeInterval _pendingModified;
   NSTimeInterval _pendingDeadline;
}
- (void)openButtonMapping;
- (void)saveMapping:(id)sender;
- (void)cancelMapping:(id)sender;
- (void)windowWillClose:(NSNotification *)notification;
- (void)mappingPortChanged:(id)sender;
- (void)stopMappingCapture;
- (void)beginMappingCapture:(id)sender;
- (void)resetMapping:(id)sender;
- (void)mappingKeyEvent:(NSEvent *)event;
- (void)pollMappingCapture:(NSTimer *)timer;
- (void)fillMappingControls;
- (void)openCheats;
- (void)openSaves;
- (void)refreshCheats;
- (void)refreshSaves;
- (void)poll:(NSTimer *)timer;
- (void)changeCheat:(id)sender;
- (void)saveAction:(id)sender;
- (void)performSaveForSlot:(unsigned)slot action:(unsigned)action;
- (void)saveAlertDidEnd:(NSAlert *)alert returnCode:(NSInteger)response
      contextInfo:(void *)contextInfo;
@end

typedef struct rat_confirmation
{
   unsigned slot;
   unsigned action;
   unsigned generation;
} rat_confirmation_t;

static NSString *rat_string(const char *text)
{
   NSString *result = text ? [NSString stringWithUTF8String:text] : nil;
   return result ? result : @"";
}

static NSString *rat_text(enum msg_hash_enums message)
{
   return rat_string(msg_hash_to_str(message));
}

static NSTextField *rat_label(NSView *parent, NSString *text, NSRect frame)
{
   NSTextField *label = [[NSTextField alloc] initWithFrame:frame];
   [label setStringValue:text];
   [label setEditable:NO];
   [label setSelectable:NO];
   [label setBezeled:NO];
   [label setDrawsBackground:NO];
   [parent addSubview:label];
   RARCH_AUTORELEASE(label);
   return label;
}

static void rat_clear_rows(NSView *view)
{
   NSArray *children = [[view subviews] copy];
   for (NSView *child in children)
      [child removeFromSuperview];
   RARCH_RELEASE(children);
}

static NSTimeInterval rat_modified(const char *path)
{
   NSDictionary *attributes = [[NSFileManager defaultManager]
         attributesOfItemAtPath:rat_string(path) error:NULL];
   return [[attributes objectForKey:NSFileModificationDate] timeIntervalSince1970];
}

@implementation RetroArchGameTools
+ (RAGameToolsController *)sharedTools
{
   static RAGameToolsController *tools = nil;
   if (!tools)
      tools = [[RAGameToolsController alloc] init];
   return tools;
}
+ (void)showButtonMapping { [[self sharedTools] openButtonMapping]; }
+ (void)showCheats { [[self sharedTools] openCheats]; }
+ (void)showSaves { [[self sharedTools] openSaves]; }
@end

@implementation RAGameToolsController
- (id)init
{
   self = [super init];
   if (self)
   {
      NSTimer *timer;
      _pendingSlot = -1;
      timer = [NSTimer timerWithTimeInterval:0.25 target:self
            selector:@selector(poll:) userInfo:nil repeats:YES];
      [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
   }
   return self;
}

- (void)fillMappingControls
{
   for (unsigned row = 0; row < DESKTOP_MAPPING_ROWS; row++)
   {
      char current[256];
      const struct retro_keybind *bind = &_mapping.binds[_mappingPlayer][row];
      desktop_mapping_key_name(bind->key, current, sizeof(current));
      [_mappingKeys[row] setTitle:rat_string(current)];
      desktop_mapping_current_name(_mappingPlayer, row, bind, current, sizeof(current));
      [_mappingPads[row] setTitle:rat_string(current)];
   }
}

- (void)stopMappingCapture
{
#if defined(MAC_OS_X_VERSION_10_6)
   if (_mappingMonitor) [NSEvent removeMonitor:_mappingMonitor];
   _mappingMonitor = nil;
#endif
   [_mappingTimer invalidate];
   RARCH_RELEASE(_mappingTimer);
   _mappingTimer = nil;
   [_mappingListener setListening:NO];
   _mappingListener = nil;
   [self fillMappingControls];
}

- (void)beginMappingCapture:(id)sender
{
   /* Controller-driven activation of the focused button must not restart
    * capture and turn the very press we want into a new baseline. */
   if (_mappingListener == sender) return;
   if (_mappingListener)
   {
      NSEventType type = [[NSApp currentEvent] type];
      if (type != NSLeftMouseDown && type != NSLeftMouseUp) return;
   }
   [self stopMappingCapture];
   _mappingRow = (unsigned)[sender tag];
   _mappingKeyboard = sender == _mappingKeys[_mappingRow];
   _mappingListener = sender;
   [_mappingListener setListening:YES];
   [_mappingListener setTitle:rat_text(_mappingKeyboard
         ? MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_WAIT_KEY
         : MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_WAIT_PAD)];
   [[sender window] makeFirstResponder:sender];
#if defined(MAC_OS_X_VERSION_10_6)
   /* A local monitor runs before menu equivalents and default alert buttons,
    * allowing Tab, Return and modifier keys to be recorded literally. */
   _mappingMonitor = [NSEvent addLocalMonitorForEventsMatchingMask:
         NSKeyDownMask | NSKeyUpMask | NSFlagsChangedMask handler:^NSEvent *(NSEvent *event) {
      if (_mappingListener && [_mappingPanel isVisible] && [NSApp isActive])
      {
         if ([event type] == NSFlagsChanged ||
             ([event type] == NSKeyDown && ![event isARepeat]))
            [self mappingKeyEvent:event];
         return nil;
      }
      return event;
   }];
#endif
   desktop_mapping_capture_begin(&_mappingCapture, _mappingPlayer);
   _mappingDeadline = [NSDate timeIntervalSinceReferenceDate] + 15;
   _mappingTimer = [[NSTimer alloc] initWithFireDate:[NSDate date]
         interval:0.016 target:self selector:@selector(pollMappingCapture:)
         userInfo:nil repeats:YES];
   [[NSRunLoop mainRunLoop] addTimer:_mappingTimer forMode:NSRunLoopCommonModes];
}

- (void)mappingKeyEvent:(NSEvent *)event
{
   if (!_mappingListener) return;
   /* Some controllers also emit navigation key events. Read their physical
    * state first, before interpreting a synthesized Escape/Return event. */
   if (!_mappingKeyboard && desktop_mapping_capture_poll(&_mappingCapture,
         &_mapping.binds[_mappingPlayer][_mappingRow]))
   {
      [self stopMappingCapture];
      return;
   }
   const struct rarch_key_map *map = rarch_key_map_apple_hid;
   unsigned hid = cocoa_input_keycode_to_hid([event keyCode]);
   enum retro_key key = RETROK_UNKNOWN;
   for (; map->rk != RETROK_UNKNOWN; map++)
      if (map->sym == hid) { key = map->rk; break; }
   if ([event type] == NSFlagsChanged)
   {
      NSUInteger mask = 0;
      switch (key)
      {
         case RETROK_LSHIFT: case RETROK_RSHIFT: mask = NSShiftKeyMask; break;
         case RETROK_LCTRL: case RETROK_RCTRL: mask = NSControlKeyMask; break;
         case RETROK_LALT: case RETROK_RALT: mask = NSAlternateKeyMask; break;
         case RETROK_LMETA: case RETROK_RMETA: case RETROK_LSUPER: case RETROK_RSUPER:
            mask = NSCommandKeyMask; break;
         case RETROK_CAPSLOCK: mask = NSAlphaShiftKeyMask; break;
         default: break;
      }
      if (!mask || !([event modifierFlags] & mask)) return;
   }
   if (key == RETROK_ESCAPE) { [self stopMappingCapture]; return; }
   if (!_mappingKeyboard || key == RETROK_UNKNOWN) return;
   _mapping.binds[_mappingPlayer][_mappingRow].key = key;
   [self stopMappingCapture];
}

- (void)pollMappingCapture:(NSTimer *)timer
{
   (void)timer;
   if (!_mappingListener) return;
   if (![NSApp isActive] || ![_mappingPanel isVisible])
   {
      [self stopMappingCapture];
      return;
   }
   if ([NSDate timeIntervalSinceReferenceDate] >= _mappingDeadline ||
       (!_mappingKeyboard && desktop_mapping_capture_poll(&_mappingCapture,
             &_mapping.binds[_mappingPlayer][_mappingRow])))
      [self stopMappingCapture];
}

- (void)resetMapping:(id)sender
{
   [self stopMappingCapture];
   unsigned tag = (unsigned)[sender tag];
   struct retro_keybind *bind = &_mapping.binds[_mappingPlayer][tag / 2];
   if (tag % 2) { bind->joykey = NO_BTN; bind->joyaxis = AXIS_NONE; }
   else bind->key = RETROK_UNKNOWN;
   [self fillMappingControls];
}

- (void)mappingPortChanged:(id)sender
{
   [self stopMappingCapture];
   _mappingPlayer = (unsigned)[_mappingPort indexOfSelectedItem];
   [self fillMappingControls];
}

- (void)openButtonMapping
{
   if (_mappingOpen)
   {
      [_mappingPanel makeKeyAndOrderFront:nil];
      return;
   }
   _mappingOpen = YES;
   desktop_mapping_session_begin();
   /* Keep the normal application run loop running. The HID manager and MFi
    * controller callbacks must continue delivering states while we listen. */
   _mappingPanel = [[RAMappingPanel alloc] initWithContentRect:NSMakeRect(0, 0, 760, 580)
         styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
         backing:NSBackingStoreBuffered defer:NO];
   [_mappingPanel setTitle:rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_TITLE)];
   [_mappingPanel setReleasedWhenClosed:NO];
   [_mappingPanel setHidesOnDeactivate:NO];
   [_mappingPanel setFloatingPanel:YES];
   [_mappingPanel setDelegate:(id)self];
   NSView *content = [_mappingPanel contentView];
   NSView *view = [[NSView alloc] initWithFrame:NSMakeRect(20, 60, 720, 450)];
   NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 720, 400)];
   NSView *rows = [[RAGameToolsDocument alloc] initWithFrame:NSMakeRect(0, 0, 700, DESKTOP_MAPPING_ROWS * 30)];
   desktop_mapping_read(&_mapping);
   _mappingPlayer = 0;
   rat_label(content, rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_CAPTURE_HINT),
         NSMakeRect(20, 520, 720, 48));
   _mappingPort = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0, 418, 210, 26) pullsDown:NO];
   for (unsigned port = 0; port < MAX_USERS; port++)
   {
      char title[128];
      snprintf(title, sizeof(title), msg_hash_to_str(MENU_ENUM_LABEL_VALUE_INPUT_USER_BINDS), port + 1);
      [_mappingPort addItemWithTitle:rat_string(title)];
   }
   [_mappingPort setTarget:self];
   [_mappingPort setAction:@selector(mappingPortChanged:)];
   [view addSubview:_mappingPort];
   rat_label(view, rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_KEYBOARD), NSMakeRect(240, 420, 180, 22));
   rat_label(view, rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_GAMEPAD), NSMakeRect(440, 420, 230, 22));
   for (unsigned row = 0; row < DESKTOP_MAPPING_ROWS; row++)
   {
      rat_label(rows, rat_string(desktop_mapping_label(row)), NSMakeRect(0, row * 30 + 4, 235, 22));
      _mappingKeys[row] = [[RAMappingButton alloc] initWithFrame:NSMakeRect(240, row * 30, 156, 26)];
      _mappingPads[row] = [[RAMappingButton alloc] initWithFrame:NSMakeRect(440, row * 30, 216, 26)];
      for (unsigned column = 0; column < 2; column++)
      {
         RAMappingButton *button = column ? _mappingPads[row] : _mappingKeys[row];
         [button setTag:row];
         [button setBezelStyle:NSRoundedBezelStyle];
         [button setFont:[NSFont systemFontOfSize:11]];
         [button setTarget:self];
         [button setAction:@selector(beginMappingCapture:)];
         NSButton *reset = [[NSButton alloc] initWithFrame:NSMakeRect(column ? 660 : 400, row * 30, 28, 26)];
         [reset setTitle:@"×"];
         [reset setToolTip:rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_RESET)];
         [reset setTag:row * 2 + column];
         [reset setTarget:self];
         [reset setAction:@selector(resetMapping:)];
         [rows addSubview:reset];
         RARCH_RELEASE(reset);
      }
      [rows addSubview:_mappingKeys[row]];
      [rows addSubview:_mappingPads[row]];
   }
   [self fillMappingControls];
   [scroll setDocumentView:rows];
   [scroll setHasVerticalScroller:YES];
   [view addSubview:scroll];
   [content addSubview:view];
   for (unsigned action = 0; action < 2; action++)
   {
      NSButton *button = [[NSButton alloc] initWithFrame:NSMakeRect(480 + action * 130, 16, 120, 30)];
      [button setTitle:rat_text(action ? MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_CANCEL
            : MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_SAVE)];
      [button setBezelStyle:NSRoundedBezelStyle];
      [button setTarget:self];
      [button setAction:action ? @selector(cancelMapping:) : @selector(saveMapping:)];
      if (!action) [button setKeyEquivalent:@"\r"];
      [content addSubview:button];
      RARCH_RELEASE(button);
   }
   RARCH_RELEASE(rows);
   RARCH_RELEASE(scroll);
   RARCH_RELEASE(view);
   [_mappingPanel center];
   [_mappingPanel makeKeyAndOrderFront:nil];
}

- (void)saveMapping:(id)sender
{
   (void)sender;
   [self stopMappingCapture];
   if (!desktop_mapping_save(&_mapping))
   {
      NSAlert *error = [[NSAlert alloc] init];
      [error setMessageText:rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_MAPPING_ERROR)];
      [error runModal];
      RARCH_RELEASE(error);
      return;
   }
   [_mappingPanel close];
}

- (void)cancelMapping:(id)sender
{
   (void)sender;
   [_mappingPanel close];
}

- (void)windowWillClose:(NSNotification *)notification
{
   if ([notification object] != _mappingPanel) return;
   [self stopMappingCapture];
   for (unsigned row = 0; row < DESKTOP_MAPPING_ROWS; row++)
   {
      RARCH_RELEASE(_mappingKeys[row]);
      RARCH_RELEASE(_mappingPads[row]);
      _mappingKeys[row] = nil;
      _mappingPads[row] = nil;
   }
   RARCH_RELEASE(_mappingPort);
   _mappingPort = nil;
   NSPanel *panel = _mappingPanel;
   [panel setDelegate:nil];
   _mappingPanel = nil;
   desktop_mapping_session_end();
   _mappingOpen = NO;
   RARCH_AUTORELEASE(panel);
}

- (NSPanel *)makePanel:(NSString *)title saves:(BOOL)saves
{
   NSPanel *panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 640, 500)
         styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
               NSNonactivatingPanelMask
         backing:NSBackingStoreBuffered defer:NO];
   NSView *content = [panel contentView];
   NSScrollView *scroll = [[NSScrollView alloc]
         initWithFrame:NSMakeRect(20, 20, 596, 394)];
   NSTextField *heading;
   NSTextField *status;
   NSView *rows;
   [panel setTitle:title];
   [panel setReleasedWhenClosed:NO];
   [panel setHidesOnDeactivate:NO];
   [panel setLevel:NSStatusWindowLevel];
#if defined(MAC_OS_X_VERSION_10_7)
   [panel setCollectionBehavior:NSWindowCollectionBehaviorCanJoinAllSpaces |
         NSWindowCollectionBehaviorFullScreenAuxiliary];
#endif
   heading = rat_label(content, title, NSMakeRect(20, 452, 240, 26));
   [heading setFont:[NSFont boldSystemFontOfSize:18]];
   rat_label(content, saves
         ? rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_SAVE_HINT) : rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_CHEAT_HINT),
         NSMakeRect(340, 454, 276, 20));
   status = rat_label(content, @"", NSMakeRect(20, 426, 596, 20));
   [status setTextColor:[NSColor disabledControlTextColor]];
   rows = [[RAGameToolsDocument alloc] initWithFrame:NSMakeRect(0, 0, 578, 1)];
   [scroll setDocumentView:rows];
   if (saves)
   {
      _saveRows = rows;
      _saveStatus = status;
   }
   else
   {
      _cheatRows = rows;
      _cheatStatus = status;
   }
   RARCH_RELEASE(rows);
   [scroll setHasVerticalScroller:YES];
   [scroll setBorderType:NSBezelBorder];
   [content addSubview:scroll];
   RARCH_RELEASE(scroll);
   [panel center];
   return panel;
}

- (void)openCheats
{
   if (!_cheatPanel)
      _cheatPanel = [self makePanel:rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_CHEATS) saves:NO];
   [self refreshCheats];
   [_cheatPanel makeKeyAndOrderFront:nil];
   [_cheatPanel orderFrontRegardless];
}

- (void)openSaves
{
   if (!_savePanel)
      _savePanel = [self makePanel:rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_SAVES) saves:YES];
   [self refreshSaves];
   [_savePanel makeKeyAndOrderFront:nil];
   [_savePanel orderFrontRegardless];
}

- (void)refreshCheats
{
   size_t i, count = 0;
   const desktop_cheat_t *cheats = desktop_game_tools_cheats(&count);
   _cheatGeneration = desktop_game_tools_generation();
   _cheatsRunning = desktop_game_tools_running();
   rat_clear_rows(_cheatRows);
   [_cheatStatus setStringValue:!desktop_game_tools_running()
         ? rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_START_GAME)
         : (*desktop_game_tools_cheat_error() ? rat_string(desktop_game_tools_cheat_error())
            : (count ? @"" : rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_NO_CHEATS)))];
   for (i = 0; i < count; i++)
   {
      NSView *row = [[NSView alloc] initWithFrame:NSMakeRect(0, i * 50, 578, 48)];
      rat_label(row, rat_string(cheats[i].title), NSMakeRect(14, 13, 330, 22));
      if (cheats[i].num_options)
      {
         size_t j;
         NSPopUpButton *picker = [[NSPopUpButton alloc]
               initWithFrame:NSMakeRect(350, 9, 210, 28) pullsDown:NO];
         [picker addItemWithTitle:rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_OFF)];
         for (j = 0; j < cheats[i].num_options; j++)
            [picker addItemWithTitle:rat_string(cheats[i].options[j].name)];
         [picker selectItemAtIndex:cheats[i].enabled ? cheats[i].selected + 1 : 0];
         [picker setTag:(NSInteger)i];
         [picker setTarget:self];
         [picker setAction:@selector(changeCheat:)];
         [row addSubview:picker];
         RARCH_RELEASE(picker);
      }
      else
      {
         NSButton *toggle = [[NSButton alloc] initWithFrame:NSMakeRect(482, 9, 78, 28)];
         [toggle setButtonType:NSSwitchButton];
         [toggle setTitle:rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_ENABLE)];
         [toggle setState:cheats[i].enabled ? NSOnState : NSOffState];
         [toggle setTag:(NSInteger)i];
         [toggle setTarget:self];
         [toggle setAction:@selector(changeCheat:)];
         [row addSubview:toggle];
         RARCH_RELEASE(toggle);
      }
      [_cheatRows addSubview:row];
      RARCH_RELEASE(row);
   }
   [_cheatRows setFrameSize:NSMakeSize(578, count ? count * 50 : 1)];
}

- (void)changeCheat:(id)sender
{
   NSString *error = nil;
   int choice;
   if (_cheatGeneration != desktop_game_tools_generation())
   {
      [self refreshCheats];
      return;
   }
   choice = [sender isKindOfClass:[NSPopUpButton class]]
         ? (int)[sender indexOfSelectedItem] - 1
         : ([sender state] == NSOnState ? 0 : -1);
   if (!desktop_game_tools_set_cheat((size_t)[sender tag], choice))
      error = rat_string(desktop_game_tools_error());
   [self refreshCheats];
   if (error)
      [_cheatStatus setStringValue:error];
}

- (void)refreshSaves
{
   unsigned slot;
   NSDateFormatter *formatter = [[NSDateFormatter alloc] init];
   [formatter setDateFormat:@"yyyy-MM-dd HH:mm:ss"];
   _saveGeneration = desktop_game_tools_generation();
   _savesRunning = desktop_game_tools_running();
   rat_clear_rows(_saveRows);
   [_saveStatus setStringValue:@""];
   if (!desktop_game_tools_running())
   {
      [_saveStatus setStringValue:rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_START_GAME)];
      [_saveRows setFrameSize:NSMakeSize(578, 1)];
      RARCH_RELEASE(formatter);
      return;
   }
   for (slot = 0; slot < 10; slot++)
   {
      unsigned action;
      desktop_save_slot_t state;
      NSView *row;
      NSImageView *preview;
      NSImage *image;
      NSDictionary *attrs;
      NSDate *modified;
      if (!desktop_game_tools_save_slot(slot, &state))
         continue;
      row = [[NSView alloc] initWithFrame:NSMakeRect(0, slot * 84, 578, 78)];
      preview = [[NSImageView alloc] initWithFrame:NSMakeRect(8, 7, 104, 64)];
      image = state.exists ? [[NSImage alloc] initWithContentsOfFile:rat_string(state.thumbnail)] : nil;
      [preview setImage:image];
      [preview setImageScaling:NSImageScaleProportionallyUpOrDown];
      [row addSubview:preview];
      RARCH_RELEASE(image);
      RARCH_RELEASE(preview);
      if (!image)
         rat_label(row, rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_NO_THUMBNAIL), NSMakeRect(14, 27, 98, 22));
      rat_label(row, [NSString stringWithFormat:state.exists
            ? rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_SLOT)
            : rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_EMPTY_SLOT), slot], NSMakeRect(124, 43, 170, 20));
      attrs = [[NSFileManager defaultManager] attributesOfItemAtPath:rat_string(state.path) error:NULL];
      modified = [attrs objectForKey:NSFileModificationDate];
      rat_label(row, modified ? [formatter stringFromDate:modified] : rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_UNSAVED),
            NSMakeRect(124, 20, 170, 20));
      for (action = 0; action < 3; action++)
      {
         NSButton *button = [[NSButton alloc]
               initWithFrame:NSMakeRect(300 + action * 90, 24, 84, 30)];
         [button setTitle:action == 0 ? rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_LOAD) : (action == 2
               ? rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_DELETE) : (state.exists ? rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_OVERWRITE) : rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_WRITE)))];
         [button setBezelStyle:NSRoundedBezelStyle];
         [button setEnabled:!desktop_game_tools_save_busy() &&
               (action == 1 || state.exists)];
         [button setTag:slot * 3 + action];
         [button setTarget:self];
         [button setAction:@selector(saveAction:)];
         [row addSubview:button];
         RARCH_RELEASE(button);
      }
      [_saveRows addSubview:row];
      RARCH_RELEASE(row);
   }
   [_saveRows setFrameSize:NSMakeSize(578, 840)];
   RARCH_RELEASE(formatter);
}

- (void)saveAction:(id)sender
{
   unsigned slot = (unsigned)[sender tag] / 3;
   unsigned action = (unsigned)[sender tag] % 3;
   desktop_save_slot_t state;
   if (_saveGeneration != desktop_game_tools_generation())
   {
      [self refreshSaves];
      return;
   }
   if (_pendingSlot >= 0)
   {
      [_saveStatus setStringValue:rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_BUSY)];
      return;
   }
   if (!desktop_game_tools_save_slot(slot, &state))
      return;
   if (state.exists && action != 0)
   {
      rat_confirmation_t *confirmation;
      if (_saveAlert)
         return;
      confirmation = (rat_confirmation_t*)malloc(sizeof(*confirmation));
      if (!confirmation)
         return;
      confirmation->slot       = slot;
      confirmation->action     = action;
      confirmation->generation = _saveGeneration;
      _saveAlert = [[NSAlert alloc] init];
      [_saveAlert setMessageText:action == 2 ? rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_DELETE_TITLE) : rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_OVERWRITE_TITLE)];
      [_saveAlert setInformativeText:rat_string(msg_hash_to_str(action == 2
            ? MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_DELETE_CONFIRM
            : MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_OVERWRITE_CONFIRM))];
      [_saveAlert addButtonWithTitle:rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_CONFIRM)];
      [_saveAlert addButtonWithTitle:rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_CANCEL)];
      [_saveAlert beginSheetModalForWindow:_savePanel modalDelegate:self
            didEndSelector:@selector(saveAlertDidEnd:returnCode:contextInfo:)
            contextInfo:confirmation];
      return;
   }
   [self performSaveForSlot:slot action:action];
}

- (void)saveAlertDidEnd:(NSAlert *)alert returnCode:(NSInteger)response
      contextInfo:(void *)contextInfo
{
   rat_confirmation_t confirmation = *(rat_confirmation_t*)contextInfo;
   free(contextInfo);
   [[alert window] orderOut:nil];
   RARCH_RELEASE(_saveAlert);
   _saveAlert = nil;
   if (response == NSAlertFirstButtonReturn &&
         confirmation.generation == desktop_game_tools_generation())
      [self performSaveForSlot:confirmation.slot action:confirmation.action];
   else if (response == NSAlertFirstButtonReturn)
      [_saveStatus setStringValue:rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_GAME_CHANGED)];
}

- (void)performSaveForSlot:(unsigned)slot action:(unsigned)action
{
   desktop_save_slot_t state;
   bool ok;
   if (_pendingSlot >= 0 || !desktop_game_tools_save_slot(slot, &state))
      return;
   _pendingModified = rat_modified(state.path);
   ok = action == 0 ? desktop_game_tools_load_save(slot)
         : (action == 2 ? desktop_game_tools_delete_save(slot)
            : desktop_game_tools_write_save(slot));
   [self refreshSaves];
   [_saveStatus setStringValue:ok ? (action == 1 ? rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_SAVING)
         : (action == 0 ? rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_LOAD_REQUESTED) : rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_DELETED)))
         : rat_string(desktop_game_tools_error())];
   if (ok && action == 1)
   {
      _pendingSlot = (int)slot;
      _pendingDeadline = [NSDate timeIntervalSinceReferenceDate] + 8;
   }
}

- (void)poll:(NSTimer *)timer
{
   (void)timer;
   if ((_cheatGeneration != desktop_game_tools_generation() ||
         _cheatsRunning != desktop_game_tools_running()) && [_cheatPanel isVisible])
      [self refreshCheats];
   if (_saveGeneration != desktop_game_tools_generation() ||
         _savesRunning != desktop_game_tools_running())
   {
      _pendingSlot = -1;
      if ([_savePanel isVisible])
         [self refreshSaves];
   }
   if (_pendingSlot >= 0 && !desktop_game_tools_save_busy())
   {
      desktop_save_slot_t state;
      bool updated = desktop_game_tools_save_slot((unsigned)_pendingSlot, &state) &&
            state.exists && rat_modified(state.path) != _pendingModified;
      if (updated || [NSDate timeIntervalSinceReferenceDate] >= _pendingDeadline)
      {
         if (updated)
            desktop_game_tools_capture_thumbnail((unsigned)_pendingSlot);
         _pendingSlot = -1;
         [self refreshSaves];
         [_saveStatus setStringValue:updated ? rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_SAVED) : rat_text(MENU_ENUM_LABEL_VALUE_DESKTOP_TOOLS_SAVE_FAILED)];
      }
   }
}
@end
