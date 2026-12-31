// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

#include "window_macos.h"
#include "../window_desktop.h"
#import <Carbon/Carbon.h>
#include <math.h>

static int KeyCode(unsigned short native)
{
    using namespace dmPlatform;
    // Physical positions from the macOS virtual key table, independent of the active input source.
    static const int codes[] = {
        /* 0x00 */ PLATFORM_KEY_A,
        /* 0x01 */ PLATFORM_KEY_S,
        /* 0x02 */ PLATFORM_KEY_D,
        /* 0x03 */ PLATFORM_KEY_F,
        /* 0x04 */ PLATFORM_KEY_H,
        /* 0x05 */ PLATFORM_KEY_G,
        /* 0x06 */ PLATFORM_KEY_Z,
        /* 0x07 */ PLATFORM_KEY_X,
        /* 0x08 */ PLATFORM_KEY_C,
        /* 0x09 */ PLATFORM_KEY_V,
        /* 0x0A */ PLATFORM_KEY_NON_US_1,
        /* 0x0B */ PLATFORM_KEY_B,
        /* 0x0C */ PLATFORM_KEY_Q,
        /* 0x0D */ PLATFORM_KEY_W,
        /* 0x0E */ PLATFORM_KEY_E,
        /* 0x0F */ PLATFORM_KEY_R,
        /* 0x10 */ PLATFORM_KEY_Y,
        /* 0x11 */ PLATFORM_KEY_T,
        /* 0x12 */ PLATFORM_KEY_1,
        /* 0x13 */ PLATFORM_KEY_2,
        /* 0x14 */ PLATFORM_KEY_3,
        /* 0x15 */ PLATFORM_KEY_4,
        /* 0x16 */ PLATFORM_KEY_6,
        /* 0x17 */ PLATFORM_KEY_5,
        /* 0x18 */ PLATFORM_KEY_EQUALS,
        /* 0x19 */ PLATFORM_KEY_9,
        /* 0x1A */ PLATFORM_KEY_7,
        /* 0x1B */ PLATFORM_KEY_MINUS,
        /* 0x1C */ PLATFORM_KEY_8,
        /* 0x1D */ PLATFORM_KEY_0,
        /* 0x1E */ PLATFORM_KEY_RBRACKET,
        /* 0x1F */ PLATFORM_KEY_O,
        /* 0x20 */ PLATFORM_KEY_U,
        /* 0x21 */ PLATFORM_KEY_LBRACKET,
        /* 0x22 */ PLATFORM_KEY_I,
        /* 0x23 */ PLATFORM_KEY_P,
        /* 0x24 */ PLATFORM_KEY_ENTER,
        /* 0x25 */ PLATFORM_KEY_L,
        /* 0x26 */ PLATFORM_KEY_J,
        /* 0x27 */ PLATFORM_KEY_QUOTE,
        /* 0x28 */ PLATFORM_KEY_K,
        /* 0x29 */ PLATFORM_KEY_SEMICOLON,
        /* 0x2A */ PLATFORM_KEY_BACKSLASH,
        /* 0x2B */ PLATFORM_KEY_COMMA,
        /* 0x2C */ PLATFORM_KEY_SLASH,
        /* 0x2D */ PLATFORM_KEY_N,
        /* 0x2E */ PLATFORM_KEY_M,
        /* 0x2F */ PLATFORM_KEY_PERIOD,
        /* 0x30 */ PLATFORM_KEY_TAB,
        /* 0x31 */ PLATFORM_KEY_SPACE,
        /* 0x32 */ PLATFORM_KEY_BACKQUOTE,
        /* 0x33 */ PLATFORM_KEY_BACKSPACE,
        /* 0x34 */ -1,
        /* 0x35 */ PLATFORM_KEY_ESC,
        /* 0x36 */ PLATFORM_KEY_RSUPER,
        /* 0x37 */ PLATFORM_KEY_LSUPER,
        /* 0x38 */ PLATFORM_KEY_LSHIFT,
        /* 0x39 */ PLATFORM_KEY_CAPS_LOCK,
        /* 0x3A */ PLATFORM_KEY_LALT,
        /* 0x3B */ PLATFORM_KEY_LCTRL,
        /* 0x3C */ PLATFORM_KEY_RSHIFT,
        /* 0x3D */ PLATFORM_KEY_RALT,
        /* 0x3E */ PLATFORM_KEY_RCTRL,
        /* 0x3F */ -1,
        /* 0x40 */ PLATFORM_KEY_F17,
        /* 0x41 */ PLATFORM_KEY_KP_DECIMAL,
        /* 0x42 */ -1,
        /* 0x43 */ PLATFORM_KEY_KP_MULTIPLY,
        /* 0x44 */ -1,
        /* 0x45 */ PLATFORM_KEY_KP_ADD,
        /* 0x46 */ -1,
        /* 0x47 */ PLATFORM_KEY_KP_NUM_LOCK,
        /* 0x48 */ -1,
        /* 0x49 */ -1,
        /* 0x4A */ -1,
        /* 0x4B */ PLATFORM_KEY_KP_DIVIDE,
        /* 0x4C */ PLATFORM_KEY_KP_ENTER,
        /* 0x4D */ -1,
        /* 0x4E */ PLATFORM_KEY_KP_SUBTRACT,
        /* 0x4F */ PLATFORM_KEY_F18,
        /* 0x50 */ PLATFORM_KEY_F19,
        /* 0x51 */ PLATFORM_KEY_KP_EQUAL,
        /* 0x52 */ PLATFORM_KEY_KP_0,
        /* 0x53 */ PLATFORM_KEY_KP_1,
        /* 0x54 */ PLATFORM_KEY_KP_2,
        /* 0x55 */ PLATFORM_KEY_KP_3,
        /* 0x56 */ PLATFORM_KEY_KP_4,
        /* 0x57 */ PLATFORM_KEY_KP_5,
        /* 0x58 */ PLATFORM_KEY_KP_6,
        /* 0x59 */ PLATFORM_KEY_KP_7,
        /* 0x5A */ PLATFORM_KEY_F20,
        /* 0x5B */ PLATFORM_KEY_KP_8,
        /* 0x5C */ PLATFORM_KEY_KP_9,
        /* 0x5D */ -1,
        /* 0x5E */ -1,
        /* 0x5F */ -1,
        /* 0x60 */ PLATFORM_KEY_F5,
        /* 0x61 */ PLATFORM_KEY_F6,
        /* 0x62 */ PLATFORM_KEY_F7,
        /* 0x63 */ PLATFORM_KEY_F3,
        /* 0x64 */ PLATFORM_KEY_F8,
        /* 0x65 */ PLATFORM_KEY_F9,
        /* 0x66 */ -1,
        /* 0x67 */ PLATFORM_KEY_F11,
        /* 0x68 */ -1,
        /* 0x69 */ PLATFORM_KEY_PRINT_SCREEN,
        /* 0x6A */ PLATFORM_KEY_F16,
        /* 0x6B */ PLATFORM_KEY_F14,
        /* 0x6C */ -1,
        /* 0x6D */ PLATFORM_KEY_F10,
        /* 0x6E */ PLATFORM_KEY_MENU,
        /* 0x6F */ PLATFORM_KEY_F12,
        /* 0x70 */ -1,
        /* 0x71 */ PLATFORM_KEY_F15,
        /* 0x72 */ PLATFORM_KEY_INSERT,
        /* 0x73 */ PLATFORM_KEY_HOME,
        /* 0x74 */ PLATFORM_KEY_PAGEUP,
        /* 0x75 */ PLATFORM_KEY_DEL,
        /* 0x76 */ PLATFORM_KEY_F4,
        /* 0x77 */ PLATFORM_KEY_END,
        /* 0x78 */ PLATFORM_KEY_F2,
        /* 0x79 */ PLATFORM_KEY_PAGEDOWN,
        /* 0x7A */ PLATFORM_KEY_F1,
        /* 0x7B */ PLATFORM_KEY_LEFT,
        /* 0x7C */ PLATFORM_KEY_RIGHT,
        /* 0x7D */ PLATFORM_KEY_DOWN,
        /* 0x7E */ PLATFORM_KEY_UP,
        /* 0x7F */ -1,
    };
    return native < sizeof(codes) / sizeof(codes[0]) ? codes[native] : -1;
}

static NSEventModifierFlags ModifierMask(unsigned short key)
{
    switch (key)
    {
        case kVK_Shift:
        case kVK_RightShift:
        {
            return NSEventModifierFlagShift;
        }
        case kVK_Control:
        case kVK_RightControl:
        {
            return NSEventModifierFlagControl;
        }
        case kVK_Command:
        case kVK_RightCommand:
        {
            return NSEventModifierFlagCommand;
        }
        case kVK_Option:
        case kVK_RightOption:
        {
            return NSEventModifierFlagOption;
        }
        case kVK_CapsLock:
        {
            return NSEventModifierFlagCapsLock;
        }
        default:
        {
            return 0;
        }
    }
}

static NSString* PlainText(id text)
{
    return [text isKindOfClass:[NSAttributedString class]] ? [text string] : text;
}

@interface DMInputView : NSView <NSTextInputClient, NSDraggingDestination>
{
    @public
    HWindow handle;
    NSString* marked;
    BOOL handCursor;
    NSRange selection;
}
@end

@implementation DMInputView
- (void)resetCursorRects
{
    [self addCursorRect:self.visibleRect cursor:(handCursor ? [NSCursor pointingHandCursor] : [NSCursor arrowCursor])];
}

- (BOOL)acceptsFirstResponder {
    return YES;
}

- (BOOL)acceptsFirstMouse:(NSEvent*)event {
    return YES;
}

- (BOOL)isOpaque {
    return YES;
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender
{
    return handle ? NSDragOperationGeneric : NSDragOperationNone;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender
{
    if (handle && handle->m_CursorLocked)
    {
        NSPoint point = [self convertPoint:sender.draggingLocation fromView:nil];
        handle->m_VirtualCursor = NSMakePoint(point.x, NSMaxY(self.bounds) - point.y);
    }

    return handle != 0;
}

- (void)dealloc {
    [marked release];
    [super dealloc];
}

- (void)keyDown:(NSEvent*)event
{
    int code = KeyCode(event.keyCode);
    if (handle && code >= 0)
    {
        handle->m_Input.m_Keys[code] = 1;
    }

    if (handle)
    {
        [self interpretKeyEvents:@[event]];
    }
}

- (void)keyUp:(NSEvent*)event
{
    int code = KeyCode(event.keyCode);
    if (handle && code >= 0)
    {
        handle->m_Input.m_Keys[code] = 0;
    }
}

- (void)flagsChanged:(NSEvent*)event
{
    int code = KeyCode(event.keyCode);
    if (handle && code >= 0)
    {
        bool active = (event.modifierFlags & ModifierMask(event.keyCode)) != 0;
        // When both sides are held, AppKit keeps the aggregate flag set on the first release.
        handle->m_Input.m_Keys[code] = active && (event.keyCode == kVK_CapsLock || !handle->m_Input.m_Keys[code]);
    }
}

- (BOOL)hasMarkedText {
    return marked.length != 0;
}

- (NSRange)markedRange {
    return marked.length ? NSMakeRange(0, marked.length) : NSMakeRange(NSNotFound, 0);
}

- (NSRange)selectedRange {
    return marked.length ? selection : NSMakeRange(NSNotFound, 0);
}

- (NSArray*)validAttributesForMarkedText {
    return @[];
}

- (void)setMarkedText:(id)text selectedRange:(NSRange)range replacementRange:(NSRange)replacement
{
    NSString* next = [PlainText(text) copy];
    [marked release];
    marked = next;
    selection = range;
    if (handle && handle->m_InputCallbacks.m_MarkedCallback)
    {
        handle->m_InputCallbacks.m_MarkedCallback(handle->m_InputCallbacks.m_MarkedUserData, (char*)marked.UTF8String);
    }
}

- (void)unmarkText
{
    [marked release];
    marked = nil;
    if (handle && handle->m_InputCallbacks.m_MarkedCallback)
    {
        handle->m_InputCallbacks.m_MarkedCallback(handle->m_InputCallbacks.m_MarkedUserData, (char*)"");
    }
}

- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)actual
{
    NSRange intersection = NSIntersectionRange(range, NSMakeRange(0, marked.length));
    if (!intersection.length)
    {
        return nil;
    }

    if (actual)
    {
        *actual = intersection;
    }

    return [[[NSAttributedString alloc] initWithString:[marked substringWithRange:intersection]] autorelease];
}

- (NSUInteger)characterIndexForPoint:(NSPoint)point {
    return NSNotFound;
}

- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actual
{
    if (actual)
    {
        *actual = NSMakeRange(0, 0);
    }

    return [self.window convertRectToScreen:[self convertRect:NSMakeRect(0, 0, 1, 1) toView:nil]];
}

- (void)doCommandBySelector:(SEL)command
{
    if (command == @selector(cancelOperation:) && self.hasMarkedText)
    {
        [self unmarkText];
    }
}

- (void)insertText:(id)text replacementRange:(NSRange)replacement
{
    // Either text callback can close the window and release its content view.
    [self retain];
    if (self.hasMarkedText)
    {
        [self unmarkText];
    }

    if (NSApp.currentEvent.modifierFlags & NSEventModifierFlagCommand)
    {
        [self release];
        return;
    }

    NSString* string = PlainText(text);
    for (NSUInteger i = 0; handle && handle->m_InputCallbacks.m_CharCallback && i < string.length; ++i)
    {
        UTF32Char scalar = [string characterAtIndex:i];
        if (CFStringIsSurrogateHighCharacter(scalar) && i + 1 < string.length)
        {
            unichar low = [string characterAtIndex:i + 1];
            if (CFStringIsSurrogateLowCharacter(low))
            {
                scalar = CFStringGetLongCharacterForSurrogatePair(scalar, low);
                ++i;
            }
        }

        if (scalar >= 32 && !(scalar >= 127 && scalar < 160) && !(scalar >= 0xD800 && scalar <= 0xDFFF) &&
            !(scalar >= 0xF700 && scalar <= 0xF7FF))
        {
            handle->m_InputCallbacks.m_CharCallback(handle->m_InputCallbacks.m_CharUserData, (int)scalar);
        }
    }

    [self release];
}

- (void)setButton:(NSEvent*)event down:(BOOL)down
{
    NSInteger button = event.buttonNumber;
    if (handle && button >= 0 && button < sizeof(handle->m_Input.m_Buttons))
    {
        handle->m_Input.m_Buttons[button] = down;
    }
}

- (void)mouseDown:(NSEvent*)e {
    [self setButton:e down:YES];
}

- (void)mouseUp:(NSEvent*)e {
    [self setButton:e down:NO];
}

- (void)rightMouseDown:(NSEvent*)e {
    [self setButton:e down:YES];
}

- (void)rightMouseUp:(NSEvent*)e {
    [self setButton:e down:NO];
}

- (void)otherMouseDown:(NSEvent*)e {
    [self setButton:e down:YES];
}

- (void)otherMouseUp:(NSEvent*)e {
    [self setButton:e down:NO];
}

- (void)mouseMoved:(NSEvent*)e
{
    if (handle && handle->m_CursorDisabled)
    {
        // The first relative event includes the distance AppKit warped the pointer.
        handle->m_VirtualCursor.x += e.deltaX - handle->m_WarpDelta.x;
        handle->m_VirtualCursor.y += e.deltaY - handle->m_WarpDelta.y;
        handle->m_WarpDelta = NSZeroPoint;
    }
}

- (void)mouseDragged:(NSEvent*)e {
    [self mouseMoved:e];
}

- (void)rightMouseDragged:(NSEvent*)e {
    [self mouseMoved:e];
}

- (void)otherMouseDragged:(NSEvent*)e {
    [self mouseMoved:e];
}

- (void)scrollWheel:(NSEvent*)e
{
    if (handle)
    {
        handle->m_Scroll += e.scrollingDeltaY * (e.hasPreciseScrollingDeltas ? 0.1 : 1.0);
    }
}

@end

namespace dmPlatform
{
    void SetCursorShape(HWindow window, DesktopCursorShape shape)
    {
        if (window && window->m_View)
        {
            DMInputView* view = (DMInputView*)window->m_View;
            view->handCursor = shape == CURSOR_SHAPE_HAND;
            [window->m_Window invalidateCursorRectsForView:view];
        }
    }

    void SetClipboardText(HWindow window, const char* text, uint32_t length)
    {
        if (!window || !window->m_Window || !text)
        {
            return;
        }

        NSString* string = [[NSString alloc] initWithBytes:text length:length encoding:NSUTF8StringEncoding];
        if (string)
        {
            NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
            [pasteboard clearContents];
            [pasteboard setString:string forType:NSPasteboardTypeString];
            [string release];
        }
    }

    NSView* NewContentView(HWindow window, NSRect frame)
    {
        DMInputView* view = [[DMInputView alloc] initWithFrame:frame];
        if (view)
        {
            view->handle = window;
            [view registerForDraggedTypes:@[NSPasteboardTypeURL]];
        }

        return view;
    }

    void DetachContentView(NSView* view)
    {
        if (view)
        {
            ((DMInputView*)view)->handle = 0;
        }
    }

    static NSPoint CursorPosition(HWindow window)
    {
        NSPoint point = [window->m_View convertPoint:window->m_Window.mouseLocationOutsideOfEventStream fromView:nil];
        point.y = NSMaxY(window->m_View.bounds) - point.y;
        return point;
    }

    static CGError WarpCursor(NSPoint cocoa)
    {
        return CGWarpMouseCursorPosition(CGPointMake(cocoa.x, NSMaxY([NSScreen screens].firstObject.frame) - cocoa.y));
    }

    static NSPoint CursorPointToScreen(HWindow window, NSPoint point)
    {
        return [window->m_Window convertPointToScreen:[window->m_View convertPoint:point toView:nil]];
    }

    void CenterLockedCursor(HWindow window)
    {
        if (!window->m_CursorDisabled)
        {
            return;
        }

        NSRect bounds = window->m_View.bounds;
        NSPoint center = CursorPointToScreen(window, NSMakePoint(floor(NSMidX(bounds)), floor(NSMidY(bounds))));
        NSPoint previous = [NSEvent mouseLocation];
        if (!NSEqualPoints(center, previous) && WarpCursor(center) == kCGErrorSuccess)
        {
            // AppKit can combine several warps into the next relative mouse event.
            window->m_WarpDelta.x += center.x - previous.x;
            window->m_WarpDelta.y += previous.y - center.y;
        }
    }

    void UpdateCursorMode(HWindow window, bool focused)
    {
        bool disable = focused && window->m_CursorLocked;
        if (disable == window->m_CursorDisabled)
        {
            return;
        }

        window->m_CursorDisabled = disable;
        if (disable)
        {
            window->m_SavedCursor = CursorPosition(window);
            [NSCursor hide];
            CenterLockedCursor(window);
            CGAssociateMouseAndMouseCursorPosition(false);
        }
        else
        {
            // Window placement and height can both change while the cursor is locked.
            NSPoint point = window->m_SavedCursor;
            point.y = NSMaxY(window->m_View.bounds) - point.y;
            WarpCursor(CursorPointToScreen(window, point));
            CGAssociateMouseAndMouseCursorPosition(true);
            window->m_WarpDelta = NSZeroPoint;
            [NSCursor unhide];
        }
    }

    void GetMousePosition(HWindow window, int32_t* x, int32_t* y)
    {
        NSPoint point = window->m_CursorLocked ? window->m_VirtualCursor : CursorPosition(window);
        *x = (int32_t)(point.x * window->m_Scale);
        *y = (int32_t)(point.y * window->m_Scale);
    }

    int32_t GetKey(HWindow window, int32_t code)
    {
        const WindowPressedInput& input = ReportedWindowInput(window->m_Focus, window->m_Input);
        return (unsigned)code < sizeof(input.m_Keys) && input.m_Keys[code];
    }

    int32_t GetMouseButton(HWindow window, int32_t button)
    {
        const WindowPressedInput& input = ReportedWindowInput(window->m_Focus, window->m_Input);
        return (unsigned)button < sizeof(input.m_Buttons) && input.m_Buttons[button];
    }

    int32_t GetMouseWheel(HWindow window)
    {
        return (int32_t)round(window->m_Scroll);
    }

    void SetKeyboardCharCallback(HWindow window, FWindowAddKeyboardCharCallback cb, void* data)
    {
        window->m_InputCallbacks.m_CharCallback = cb;
        window->m_InputCallbacks.m_CharUserData = data;
    }

    void SetKeyboardMarkedTextCallback(HWindow window, FWindowSetMarkedTextCallback cb, void* data)
    {
        window->m_InputCallbacks.m_MarkedCallback = cb;
        window->m_InputCallbacks.m_MarkedUserData = data;
    }

    void SetKeyboardDeviceChangedCallback(HWindow, FWindowDeviceChangedCallback, void*)
    {
    }

    void SetDeviceState(HWindow window, WindowDeviceState state, bool value, bool)
    {
        if (state != WINDOW_DEVICE_STATE_CURSOR)
        {
            return;
        }

        @autoreleasepool
        {
            bool lock_cursor = !value;
            if (lock_cursor && !window->m_CursorLocked)
            {
                window->m_VirtualCursor = CursorPosition(window);
            }

            window->m_CursorLocked = lock_cursor;
            UpdateCursorMode(window, window->m_Window.keyWindow);
        }
    }

    void SetDeviceState(HWindow window, WindowDeviceState state, bool value)
    {
        SetDeviceState(window, state, value, false);
    }

    bool GetDeviceState(HWindow window, WindowDeviceState state, int32_t index)
    {
        if (state == WINDOW_DEVICE_STATE_JOYSTICK_PRESENT)
        {
            return JoystickPresent(index);
        }

        return state == WINDOW_DEVICE_STATE_CURSOR_LOCK && window->m_CursorLocked;
    }

    bool GetDeviceState(HWindow window, WindowDeviceState state)
    {
        return GetDeviceState(window, state, 0);
    }

}
