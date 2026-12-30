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

#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import <OpenGL/gl3.h>
#import <objc/runtime.h>
#include <dlfcn.h>
#include <pthread.h>
#include <jc_test/jc_test.h>
#include "../window_desktop.h"
#include "test_window_focus.h"
#include "test_window_placement_native.h"
#include <dlib/time.h>
#include "../macos/window_macos.h"
#include "../platform_window_osx.h"
#include "../platform_window_constants.h"

@interface DMTestPointerEvent : NSEvent
@property NSPoint movement;
@end
@implementation DMTestPointerEvent
- (BOOL)hasPreciseScrollingDeltas {
    return YES;
}

- (CGFloat)scrollingDeltaY {
    return 6;
}

- (CGFloat)deltaX {
    return self.movement.x;
}

- (CGFloat)deltaY {
    return self.movement.y;
}

@end

@interface DMTestOpenGLContext : NSOpenGLContext
@property(nonatomic) BOOL updated;
@end

@implementation DMTestOpenGLContext
- (void)update {
    [super update];
    self.updated = YES;
}

@end

struct WindowEvents
{
    int      m_Closes, m_Focus, m_FocusCount, m_Minimized;
    uint32_t m_DrawableWidth, m_DrawableHeight;
    bool     m_AllowClose;
    int      m_Characters[4];
    int      m_Count, m_MarkedUpdates;
    char     m_Marked[64];
};
static int CloseRequest(void* data)
{
    WindowEvents* events = (WindowEvents*)data;
    ++events->m_Closes;
    return events->m_AllowClose;
}

static void Focus(void* data, uint32_t value)
{
    WindowEvents* events = (WindowEvents*)data;
    events->m_Focus = value;
    ++events->m_FocusCount;
}

static void Minimize(void* data, uint32_t value)
{
    ((WindowEvents*)data)->m_Minimized = value;
}

static void Resize(void* data, uint32_t width, uint32_t height)
{
    WindowEvents* events = (WindowEvents*)data;
    events->m_DrawableWidth = width;
    events->m_DrawableHeight = height;
}

static void Character(void* data, int value)
{
    WindowEvents* events = (WindowEvents*)data;
    if (events->m_Count < 4)
    {
        events->m_Characters[events->m_Count++] = value;
    }
}

static void Marked(void* data, char* text)
{
    WindowEvents* events = (WindowEvents*)data;
    strlcpy(events->m_Marked, text, sizeof(events->m_Marked));
    ++events->m_MarkedUpdates;
}

class CocoaWindowTest : public jc_test_base_class
{
    protected:
    HWindow            window;
    WindowCreateParams params;
    WindowEvents       events;
    void SetUp()
    {
        window = dmPlatform::NewWindow();
        memset(&events, 0, sizeof(events));
        WindowCreateParamsInitialize(&params);
        params.m_Title = "Defold Cocoa test";
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_METAL;
        params.m_Hidden = true;
        params.m_FocusOnShow = true;
        params.m_CloseCallback = CloseRequest;
        params.m_CloseCallbackUserData = &events;
        params.m_FocusCallback = Focus;
        params.m_FocusCallbackUserData = &events;
        params.m_IconifyCallback = Minimize;
        params.m_IconifyCallbackUserData = &events;
    }

    void TearDown()
    {
        dmPlatform::CloseWindow(window);
        dmPlatform::DeleteWindow(window);
    }

    bool WaitFor(int* observed, int value)
    {
        uint64_t deadline = dmTime::GetMonotonicTime() + 3000000;
        while (*observed != value && dmTime::GetMonotonicTime() < deadline)
        {
            dmPlatform::PollEvents(window);
        }

        return *observed == value;
    }

};

@interface DMTestFileDrag : NSObject
@end

@implementation DMTestFileDrag
- (NSPoint)draggingLocation {
    return NSMakePoint(12, 16);
}

@end

// Native extensions can receive Finder drops on the game view, including after a reopen.
TEST_F(CocoaWindowTest, FileDropDestination)
{
    @autoreleasepool
    {
        id<NSDraggingInfo> drag = (id<NSDraggingInfo>)[[[DMTestFileDrag alloc] init] autorelease];
        for (unsigned i = 0; i < 2; ++i)
        {
            ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
            NSView* view = dmPlatform::GetOSXNSView(window);
            ASSERT_TRUE([view.registeredDraggedTypes containsObject:NSPasteboardTypeURL]);
            EXPECT_EQ(NSDragOperationGeneric, [view draggingEntered:drag]);
            window->m_CursorLocked = true;
            EXPECT_TRUE([view performDragOperation:drag]);
            EXPECT_EQ(12.0, window->m_VirtualCursor.x);
            EXPECT_EQ(NSMaxY(view.bounds) - 16.0, window->m_VirtualCursor.y);
            window->m_CursorLocked = false;
            dmPlatform::CloseWindow(window);
        }
    }
}

// Opening and reopening must show the window immediately and deliver focus after OpenWindow returns.
TEST_F(CocoaWindowTest, OpenVisibleWindow)
{
    @autoreleasepool
    {
        params.m_Hidden = false;
        for (int i = 0; i < 2; ++i)
        {
            events.m_Focus = -1;
            ASSERT_EQ(WINDOW_RESULT_OK, WindowOpen(window, &params));
            EXPECT_EQ(-1, events.m_Focus);
            NSWindow* native = dmPlatform::GetOSXNSWindow(window);
            ASSERT_TRUE(native.visible);
            ASSERT_TRUE(WaitFor(&events.m_Focus, 1));
            dmPlatform::CloseWindow(window);
        }
    }
}

// Opening a visible secondary window without focus must leave the first window key.
TEST_F(CocoaWindowTest, OpenVisibleWithoutFocus)
{
    params.m_Hidden = false;
    ASSERT_EQ(WINDOW_RESULT_OK, WindowOpen(window, &params));
    ASSERT_TRUE(WaitFor(&events.m_Focus, 1));
    NSWindow* first = dmPlatform::GetOSXNSWindow(window);
    HWindow second = dmPlatform::NewWindow();
    params.m_FocusOnShow = false;
    ASSERT_EQ(WINDOW_RESULT_OK, WindowOpen(second, &params));
    NSWindow* secondary = dmPlatform::GetOSXNSWindow(second);
    EXPECT_TRUE(secondary.visible);
    EXPECT_EQ(first, NSApp.keyWindow);
    WindowDelete(second);
}

// Polling the main window must deliver a queued focus gain to a secondary window.
TEST_F(CocoaWindowTest, PollSecondaryWindow)
{
    @autoreleasepool
    {
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        HWindow second = dmPlatform::NewWindow();
        WindowEvents secondary = {};
        params.m_FocusCallbackUserData = &secondary;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(second, params));
        NSWindow* native = dmPlatform::GetOSXNSWindow(second);
        [native.delegate windowDidBecomeKey:[NSNotification notificationWithName:NSWindowDidBecomeKeyNotification object:native]];
        EXPECT_EQ(0, secondary.m_FocusCount);
        dmPlatform::PollEvents(window);
        EXPECT_EQ(1, secondary.m_FocusCount);
        EXPECT_EQ(1, secondary.m_Focus);
        dmPlatform::DeleteWindow(second);
    }
}

struct CloseOpeningWindow
{
    HWindow m_Opening;
    int     m_Focused;
    bool    m_Delete;
};

static void CloseOpeningWindowOnBlur(void* data, uint32_t focused)
{
    CloseOpeningWindow* action = (CloseOpeningWindow*)data;
    action->m_Focused = focused;
    if (!focused && action->m_Opening)
    {
        HWindow opening = action->m_Opening;
        action->m_Opening = 0;
        if (action->m_Delete)
        {
            dmPlatform::DeleteWindow(opening);
        }
        else
        {
            dmPlatform::RequestClose(opening);
        }
    }
}

// Losing focus can request an opening window to close or delete it before AppKit returns to OpenWindow.
TEST_F(CocoaWindowTest, FocusLossCanCloseOpeningWindow)
{
    params.m_Hidden = false;
    events.m_AllowClose = true;
    const WindowCreateParams secondary_params = params;
    CloseOpeningWindow action = {};
    params.m_FocusCallback = CloseOpeningWindowOnBlur;
    params.m_FocusCallbackUserData = &action;
    ASSERT_EQ(WINDOW_RESULT_OK, WindowOpen(window, &params));
    for (int i = 0; i < 2; ++i)
    {
        dmPlatform::ShowWindow(window);
        ASSERT_TRUE(WaitFor(&action.m_Focused, 1));
        HWindow secondary = dmPlatform::NewWindow();
        action.m_Opening = secondary;
        action.m_Delete = i == 1;
        WindowResult result = WindowOpen(secondary, &secondary_params);
        ASSERT_EQ((HWindow)0, action.m_Opening);
        if (!action.m_Delete)
        {
            ASSERT_EQ(0u, WindowGetStateParam(secondary, WINDOW_STATE_OPENED));
            dmPlatform::DeleteWindow(secondary);
        }

        EXPECT_EQ(WINDOW_RESULT_OK, result);
    }

    EXPECT_EQ(1, events.m_Closes);
    dmPlatform::CloseWindow(window);
}

// The reopened window must deliver both focus changes on its first poll.
TEST_F(CocoaWindowTest, FocusLostBeforeFirstPoll)
{
    @autoreleasepool
    {
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        dmWindowTest::SendFocusEvent(window, true);
        dmPlatform::PollEvents(window);
        ASSERT_EQ(1, events.m_FocusCount);
        ASSERT_EQ(1, events.m_Focus);
        dmPlatform::CloseWindow(window);

        events.m_FocusCount = 0;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        dmWindowTest::SendFocusEvent(window, true);
        dmWindowTest::SendFocusEvent(window, false);
        EXPECT_EQ(0, events.m_FocusCount);
        dmPlatform::PollEvents(window);
        EXPECT_EQ(2, events.m_FocusCount);
        EXPECT_EQ(0, events.m_Focus);
    }
}

// Closing and quitting must let the engine finish the frame, and the reopened fullscreen window must still minimize.
TEST_F(CocoaWindowTest, HiddenFocusMinimizeQuitAndReopen)
{
    @autoreleasepool
    {
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        NSWindow* native = dmPlatform::GetOSXNSWindow(window);
        ASSERT_FALSE(native.visible);
        ASSERT_FALSE(native.keyWindow);
        dmPlatform::ShowWindow(window);
        ASSERT_TRUE(WaitFor(&events.m_Focus, 1));
        dmPlatform::IconifyWindow(window);
        ASSERT_TRUE(WaitFor(&events.m_Minimized, 1));
        [native deminiaturize:nil];
        ASSERT_TRUE(WaitFor(&events.m_Minimized, 0));
        [native performClose:nil];
        ASSERT_EQ(1, events.m_Closes);
        ASSERT_TRUE(dmPlatform::GetWindowStateParam(window, WINDOW_STATE_OPENED));
        ASSERT_EQ((NSInteger)NSTerminateCancel, (NSInteger)[NSApp.delegate applicationShouldTerminate:NSApp]);
        ASSERT_EQ(2, events.m_Closes);
        events.m_AllowClose = true;
        [native performClose:nil];
        ASSERT_EQ(0u, dmPlatform::GetWindowStateParam(window, WINDOW_STATE_OPENED));
        ASSERT_EQ(dmPlatform::NATIVE_WINDOW_TYPE_NONE, dmPlatform::GetNativeWindowId(window).m_Type);
        // A fullscreen launch without a saved frame starts on the primary display.
        params.m_Title = "";
        params.m_Fullscreen = true;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        native = dmPlatform::GetOSXNSWindow(window);
        ASSERT_FALSE(native.styleMask & NSWindowStyleMaskTitled);
        ASSERT_TRUE(NSEqualRects(native.frame, [NSScreen screens].firstObject.frame));
        dmPlatform::ShowWindow(window);
        WindowIconify(window);
        ASSERT_TRUE(WaitFor(&events.m_Minimized, 1));
        ASSERT_TRUE(native.miniaturized);
    }
}

@interface DMTestVisibilityWindow : NSWindow
@property(nonatomic, assign) NSPointerArray* temporaries;
@end

@implementation DMTestVisibilityWindow
- (void)orderOut:(id)sender {
    [self.temporaries addPointer:[[[NSObject alloc] init] autorelease]];
}

- (void)miniaturize:(id)sender {
    [self.temporaries addPointer:[[[NSObject alloc] init] autorelease]];
}

@end

// Hiding and minimizing must drain Cocoa temporaries before returning to the engine loop.
TEST_F(CocoaWindowTest, VisibilityAutoreleasePools)
{
    @autoreleasepool
    {
        DMTestVisibilityWindow* native = [[[DMTestVisibilityWindow alloc] initWithContentRect:NSZeroRect
                                           styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:YES] autorelease];
        NSPointerArray* temporaries = [NSPointerArray weakObjectsPointerArray];
        native.temporaries = temporaries;
        dmWindow handle = {};
        handle.m_Window = native;
        dmPlatform::HideWindow(&handle);
        dmPlatform::IconifyWindow(&handle);
        native.temporaries = nil;
        ASSERT_EQ(2u, temporaries.count);
        EXPECT_EQ((void*)0, [temporaries pointerAtIndex:0]);
        EXPECT_EQ((void*)0, [temporaries pointerAtIndex:1]);
    }
}

struct NestedClose
{
    NSWindow* m_Window;
    int       m_Calls;
};

static int VetoFirstClose(void* data)
{
    NestedClose* close = (NestedClose*)data;
    if (++close->m_Calls == 1)
    {
        [close->m_Window performClose:nil];
        [NSApp.delegate applicationShouldTerminate:NSApp];
        return 0;
    }

    return 1;
}

// Close and Quit during a pending close must respect its veto and allow a later independent close.
TEST_F(CocoaWindowTest, NestedCloseRespectsVeto)
{
    @autoreleasepool
    {
        NestedClose close = {};
        params.m_CloseCallback = VetoFirstClose;
        params.m_CloseCallbackUserData = &close;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        close.m_Window = dmPlatform::GetOSXNSWindow(window);
        [close.m_Window performClose:nil];
        EXPECT_EQ(1, close.m_Calls);
        ASSERT_TRUE(dmPlatform::GetWindowStateParam(window, WINDOW_STATE_OPENED));

        [close.m_Window performClose:nil];
        EXPECT_EQ(2, close.m_Calls);
        EXPECT_FALSE(dmPlatform::GetWindowStateParam(window, WINDOW_STATE_OPENED));
    }
}

struct CloseAction
{
    HWindow             window;
    WindowCreateParams* reopen;
    WindowResult        result;
};

static int ReopenOrDeleteOnClose(void* data)
{
    CloseAction* action = (CloseAction*)data;
    if (action->reopen)
    {
        dmPlatform::CloseWindow(action->window);
        action->result = dmPlatform::OpenWindow(action->window, *action->reopen);
    }
    else
    {
        dmPlatform::DeleteWindow(action->window);
        action->window = 0;
    }

    return 1;
}

// A close callback can replace its native window or delete the handle before returning permission to close.
TEST_F(CocoaWindowTest, CloseCallbackCanReplaceOrDeleteWindow)
{
    @autoreleasepool
    {
        CloseAction action = { dmPlatform::NewWindow(), &params, WINDOW_RESULT_WINDOW_OPEN_ERROR };
        ASSERT_NE((HWindow)0, action.window);
        params.m_CloseCallback = ReopenOrDeleteOnClose;
        params.m_CloseCallbackUserData = &action;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(action.window, params));
        dmPlatform::RequestClose(action.window);
        ASSERT_EQ(WINDOW_RESULT_OK, action.result);
        ASSERT_EQ(1u, dmPlatform::GetWindowStateParam(action.window, WINDOW_STATE_OPENED));

        action.reopen = 0;
        [dmPlatform::GetOSXNSWindow(action.window) performClose:nil];
        EXPECT_EQ((HWindow)0, action.window);
    }
}

// A close request is harmless before open, closes by default and leaves the handle reusable.
TEST_F(CocoaWindowTest, RequestCloseWithoutCallback)
{
    dmPlatform::RequestClose(window);
    params.m_CloseCallback = 0;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
    dmPlatform::RequestClose(window);
    ASSERT_EQ(0u, dmPlatform::GetWindowStateParam(window, WINDOW_STATE_OPENED));
    dmPlatform::RequestClose(window);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
}

static void DeleteOnResize(void* data, uint32_t, uint32_t)
{
    HWindow* window = (HWindow*)data;
    dmPlatform::DeleteWindow(*window);
    *window = 0;
}

// A synchronous resize callback can delete its window without SetWindowSize using the freed handle.
TEST_F(CocoaWindowTest, ResizeCallbackCanDeleteWindow)
{
    HWindow resized = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, resized);
    params.m_ResizeCallback = DeleteOnResize;
    params.m_ResizeCallbackUserData = &resized;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(resized, params));
    dmPlatform::SetWindowSize(resized, 517, 317);
    EXPECT_EQ((HWindow)0, resized);
}

// A synchronous screen-change resize callback can delete its window while SetWindowPosition is moving it.
TEST_F(CocoaWindowTest, PositionCallbackCanDeleteWindow)
{
    @autoreleasepool
    {
        HWindow moved = dmPlatform::NewWindow();
        ASSERT_NE((HWindow)0, moved);
        params.m_ResizeCallback = DeleteOnResize;
        params.m_ResizeCallbackUserData = &moved;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(moved, params));

        NSRect desktop = [NSScreen screens].firstObject.frame;
        for (NSScreen* screen in [NSScreen screens])
        {
            desktop = NSUnionRect(desktop, screen.frame);
        }

        // Make the cached scale stale so a single-display runner also emits a resize on screen change.
        moved->m_Scale = 0;
        dmPlatform::SetWindowPosition(moved, (int)NSMaxX(desktop) + 100, 50);
        bool deleted = moved == 0;
        if (moved)
        {
            dmPlatform::DeleteWindow(moved);
        }

        EXPECT_TRUE(deleted);
    }
}

@interface DMTestFullscreenTarget : NSObject
@property(nonatomic, assign) NSMenuItem* sender;
@end

@implementation DMTestFullscreenTarget
- (void)toggleFullScreen:(id)sender {
    self.sender = sender;
}

@end

// The Window menu must route Control-Command-F to AppKit's native fullscreen toggle.
TEST_F(CocoaWindowTest, FullscreenShortcut)
{
    @autoreleasepool
    {
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        NSWindow* native = dmPlatform::GetOSXNSWindow(window);
        NSEvent* shortcut = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:NSEventModifierFlagControl | NSEventModifierFlagCommand
                             timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:native.windowNumber context:nil
                             characters:@"f" charactersIgnoringModifiers:@"f" isARepeat:NO keyCode:kVK_ANSI_F];
        NSMenuItem* item = nil;
        for (NSMenuItem* candidate in NSApp.windowsMenu.itemArray)
        {
            if (candidate.keyEquivalentModifierMask == shortcut.modifierFlags && [candidate.keyEquivalent isEqualToString:shortcut.charactersIgnoringModifiers])
            {
                item = candidate;
                break;
            }
        }

        ASSERT_TRUE(item);
        ASSERT_TRUE(item.action == @selector(toggleFullScreen:));
        ASSERT_TRUE(item.target == nil);
        ASSERT_TRUE([native respondsToSelector:item.action]);
        // Observe the menu dispatch without switching the desktop to a fullscreen Space.
        DMTestFullscreenTarget* target = [[[DMTestFullscreenTarget alloc] init] autorelease];
        item.target = target;
        BOOL handled = [NSApp.mainMenu performKeyEquivalent:shortcut];
        item.target = nil;
        EXPECT_TRUE(handled);
        EXPECT_TRUE(target.sender == item);
    }
}

static bool SendFullscreenShortcut(NSWindow* window)
{
    NSEvent* event = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
                      modifierFlags:NSEventModifierFlagControl | NSEventModifierFlagCommand
                      timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:window.windowNumber context:nil
                      characters:@"f" charactersIgnoringModifiers:@"f" isARepeat:NO keyCode:kVK_ANSI_F];
    return [NSApp.mainMenu performKeyEquivalent:event];
}

void dmWindowTest::ExitFullscreenOnDisplay(HWindow window, int display)
{
    @autoreleasepool
    {
        NSWindow* native = dmPlatform::GetOSXNSWindow(window);
        // AppKit sends the menu shortcut to the key window, which can still be the previous window.
        const uint64_t deadline = dmTime::GetMonotonicTime() + 3000000;
        while (!native.keyWindow && dmTime::GetMonotonicTime() < deadline)
        {
            dmPlatform::PollEvents(window);
        }

        ASSERT_TRUE(native.keyWindow);
        NSScreen* screen = [NSScreen screens][display];
        EXPECT_TRUE(NSEqualRects(native.frame, screen.frame));
        EXPECT_FALSE(native.styleMask & NSWindowStyleMaskTitled);
        ASSERT_TRUE(SendFullscreenShortcut(native));
        EXPECT_TRUE(native.styleMask & NSWindowStyleMaskTitled);
    }
}

// Control-Command-F must toggle a borderless launch on its current screen and restore the exact player-selected frame.
TEST_F(CocoaWindowTest, BorderlessFullscreenShortcutRestoresWindowedFrame)
{
    @autoreleasepool
    {
        params.m_Title = "";
        params.m_Fullscreen = true;
        params.m_Width = 320;
        params.m_Height = 200;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        NSWindow* native = dmPlatform::GetOSXNSWindow(window);
        dmPlatform::ShowWindow(window);
        ASSERT_TRUE(WaitFor(&events.m_Focus, 1));
        NSInteger index = [NSApp.windowsMenu indexOfItemWithTarget:nil andAction:@selector(toggleFullScreen:)];
        ASSERT_GE(index, (NSInteger)0);
        NSMenuItem* toggle = [NSApp.windowsMenu itemAtIndex:index];
        ASSERT_TRUE(toggle);
        ASSERT_TRUE([native validateMenuItem:toggle]);
        EXPECT_TRUE([toggle.title isEqualToString:@"Exit Full Screen"]);
        EXPECT_FALSE(dmPlatform::IsWindowResizeSupported(window));
        ASSERT_TRUE(SendFullscreenShortcut(native));
        EXPECT_TRUE(native.styleMask & NSWindowStyleMaskTitled);
        EXPECT_TRUE(native.styleMask & NSWindowStyleMaskResizable);
        EXPECT_TRUE(native.hasShadow);
        dmWindowTest::SendFocusEvent(window, true);
        EXPECT_EQ((NSInteger)NSNormalWindowLevel, native.level);
        EXPECT_TRUE(dmPlatform::IsWindowResizeSupported(window));
        EXPECT_TRUE(dmPlatform::NormalPlacementWindow(window));
        EXPECT_TRUE(NSEqualSizes(native.contentView.bounds.size, NSMakeSize(320, 200)));
        ASSERT_TRUE([native validateMenuItem:toggle]);
        EXPECT_TRUE([toggle.title isEqualToString:@"Enter Full Screen"]);

        NSScreen* screen = [NSScreen screens].lastObject;
        NSRect area = screen.visibleFrame;
        NSRect moved = NSMakeRect(NSMinX(area) + 35, NSMinY(area) + 45, 431, 279);
        [native setFrame:moved display:YES];
        ASSERT_TRUE(SendFullscreenShortcut(native));
        EXPECT_TRUE(NSEqualRects(native.frame, screen.frame));
        EXPECT_FALSE(native.styleMask & NSWindowStyleMaskTitled);
        EXPECT_FALSE(native.hasShadow);
        EXPECT_EQ((NSInteger)NSMainMenuWindowLevel + 1, native.level);
        ASSERT_TRUE(SendFullscreenShortcut(native));
        EXPECT_TRUE(native == dmPlatform::GetOSXNSWindow(window));
        EXPECT_TRUE(NSEqualRects(native.frame, moved));
    }
}

// The first fullscreen exit must fit the window on the primary display even when the requested width exceeds it.
TEST_F(CocoaWindowTest, OversizedFullscreenExitFitsPrimaryDisplay)
{
    @autoreleasepool
    {
        NSScreen* primary = NSScreen.screens.firstObject;
        params.m_Title = "";
        params.m_Fullscreen = true;
        params.m_Width = (uint32_t)NSWidth(primary.frame) + 256;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        dmPlatform::ShowWindow(window);
        dmWindowTest::ExitFullscreenOnDisplay(window, 0);
        NSWindow* native = dmPlatform::GetOSXNSWindow(window);
        EXPECT_EQ(primary, native.screen);
        EXPECT_TRUE(NSContainsRect(primary.visibleFrame, native.frame));
    }
}

// With no saved frame, leaving fullscreen must stay on the primary display even if another display was active at launch.
TEST_F(CocoaWindowTest, FreshFullscreenExitsOnPrimaryDisplay)
{
    @autoreleasepool
    {
        NSArray<NSScreen*>* screens = NSScreen.screens;
        if (screens.count < 2)
        {
            SKIP();
        }

        params.m_Title = "";
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        NSWindow* other = dmPlatform::GetOSXNSWindow(window);
        NSRect area = screens.lastObject.visibleFrame;
        [other setFrameOrigin:NSMakePoint(NSMinX(area) + 35, NSMinY(area) + 45)];
        dmPlatform::ShowWindow(window);

        // AppKit can deliver focus before it switches the screen used to center new windows.
        const uint64_t deadline = dmTime::GetMonotonicTime() + 3000000;
        while ((!events.m_Focus || NSScreen.mainScreen != other.screen) && dmTime::GetMonotonicTime() < deadline)
        {
            dmPlatform::PollEvents(window);
        }

        ASSERT_EQ(1, events.m_Focus);
        ASSERT_EQ(screens.lastObject, other.screen);
        ASSERT_EQ(other.screen, NSScreen.mainScreen);

        params.m_Fullscreen = true;
        HWindow fullscreen = dmPlatform::NewWindow();
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(fullscreen, params));
        dmPlatform::ShowWindow(fullscreen);
        dmWindowTest::ExitFullscreenOnDisplay(fullscreen, 0);
        NSWindow* native = dmPlatform::GetOSXNSWindow(fullscreen);
        EXPECT_EQ(screens.firstObject, native.screen);
        dmPlatform::DeleteWindow(fullscreen);
    }
}

// Fullscreen must fill the display of the frame restored by AppKit and return to that frame on exit.
TEST_F(CocoaWindowTest, BorderlessFullscreenRestoresSavedPlacement)
{
    @autoreleasepool
    {
        NSString* name = NSUUID.UUID.UUIDString;
        params.m_Title = name.UTF8String;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        NSWindow* native = dmPlatform::GetOSXNSWindow(window);
        NSRect frame = native.frame;
        frame.origin.x += 17;
        frame.size.width -= 41;
        [native setFrame:frame display:NO];
        NSScreen* screen = native.screen;
        [native saveFrameUsingName:name];
        dmPlatform::CloseWindow(window);
        params.m_Fullscreen = true;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        native = dmPlatform::GetOSXNSWindow(window);
        EXPECT_TRUE(NSEqualRects(native.frame, screen.frame));
        [native toggleFullScreen:nil];
        EXPECT_TRUE(NSEqualRects(native.frame, frame));
        [NSWindow removeFrameUsingName:name];
    }
}

// An unavailable OpenGL profile must release the partially opened window so the same handle can be used again.
TEST_F(CocoaWindowTest, FailedOpenThenReopen)
{
    @autoreleasepool
    {
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
        params.m_GraphicsApiVersionHint = 46;
        ASSERT_EQ(WINDOW_RESULT_WINDOW_OPEN_ERROR, dmPlatform::OpenWindow(window, params));
        ASSERT_EQ(dmPlatform::NATIVE_WINDOW_TYPE_NONE, dmPlatform::GetNativeWindowId(window).m_Type);
        ASSERT_TRUE(dmPlatform::GetOSXNSWindow(window) == nil);
        ASSERT_TRUE(dmPlatform::GetOSXNSView(window) == nil);
        params.m_GraphicsApiVersionHint = 33;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        ASSERT_EQ(dmPlatform::NATIVE_WINDOW_TYPE_COCOA, dmPlatform::GetNativeWindowId(window).m_Type);
    }
}

// The driver can round the same MSAA request differently on each virtual screen. Check the live framebuffer after switching.
TEST_F(CocoaWindowTest, OpenGLFramebufferSampleCount)
{
    @autoreleasepool
    {
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
        const uint32_t requests[] = { 1, 4, 0 };
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(requests); ++i)
        {
            params.m_Samples = requests[i];
            ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
            NSOpenGLContext* context = dmPlatform::GetOSXNSOpenGLContext(window);
            const GLint screen_count = context.pixelFormat.numberOfVirtualScreens;
            ASSERT_GT(screen_count, 0);
            for (GLint screen = 0; screen < screen_count; ++screen)
            {
                context.currentVirtualScreen = screen;
                ASSERT_EQ(screen, context.currentVirtualScreen);
                GLint samples = 0;
                glGetIntegerv(GL_SAMPLES, &samples);
                ASSERT_EQ(GL_NO_ERROR, glGetError());
                EXPECT_EQ(requests[i], WindowGetStateParam(window, WINDOW_STATE_FSAA_SAMPLES));
                EXPECT_EQ((uint32_t)MAX(1, samples), WindowGetStateParam(window, WINDOW_STATE_SAMPLE_COUNT));
            }

            dmPlatform::CloseWindow(window);
        }
    }
}

// Looking up a GL symbol must let the window release its main context before the caller's pool drains.
TEST_F(CocoaWindowTest, OpenGLProcAddressReleasesContext)
{
    @autoreleasepool
    {
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        NSHashTable* contexts = [NSHashTable weakObjectsHashTable];
        [contexts addObject:dmPlatform::GetOSXNSOpenGLContext(window)];
        ASSERT_NE((uintptr_t)0, dmPlatform::GetProcAddress(window, "glGetString"));
        dmPlatform::CloseWindow(window);
        EXPECT_EQ((NSUInteger)0, contexts.allObjects.count);
    }
}

// OpenGL functions are available with a current context and unavailable on Vulkan or after unbinding.
TEST_F(CocoaWindowTest, OpenGLProcAddressRequiresContext)
{
    @autoreleasepool
    {
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_VULKAN;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        EXPECT_EQ((uintptr_t)0, dmPlatform::GetProcAddress(window, "glGetString"));
        dmPlatform::CloseWindow(window);

        params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        EXPECT_NE((uintptr_t)0, dmPlatform::GetProcAddress(window, "glGetString"));
        [NSOpenGLContext clearCurrentContext];
        EXPECT_EQ((uintptr_t)0, dmPlatform::GetProcAddress(window, "glGetString"));
    }
}

// The client extension lets the test check EGL-only installations without initializing the application's display.
static bool ANGLEProvidesClientFunctions()
{
    void* library = dlopen("libEGL.dylib", RTLD_LAZY | RTLD_LOCAL | RTLD_NODELETE);
    if (!library)
    {
        return false;
    }

    typedef const char* (*QueryString)(void*, int);
    QueryString query = (QueryString)dlsym(library, "eglQueryString");
    const int EGL_EXTENSIONS = 0x3055;
    const char* extensions = query ? query(0, EGL_EXTENSIONS) : 0;
    NSArray* names = extensions ? [[NSString stringWithUTF8String:extensions] componentsSeparatedByString:@" "] : nil;
    dlclose(library);
    return [names containsObject:@"EGL_KHR_client_get_all_proc_addresses"];
}

// An SDK caller can render with ANGLE after native OpenGL used the same thread, and reuse the handle when ANGLE is unavailable.
TEST_F(CocoaWindowTest, OpenGLESWithOptionalANGLE)
{
    const bool has_egl = dlopen_preflight("libEGL.dylib");

    params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGLES;
    WindowResult result = WindowOpen(window, &params);
    if (result == WINDOW_RESULT_OK)
    {
        EXPECT_TRUE(has_egl);
        WindowClose(window);
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
        ASSERT_EQ(WINDOW_RESULT_OK, WindowOpen(window, &params));
        WindowClose(window);
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGLES;
        ASSERT_EQ(WINDOW_RESULT_OK, WindowOpen(window, &params));
        EXPECT_TRUE(dmPlatform::GetOSXNSOpenGLContext(window) == nil);
        typedef const GLubyte* (*GetString)(GLenum);
        typedef void           (*ClearColor)(GLfloat, GLfloat, GLfloat, GLfloat);
        typedef void           (*Clear)(GLbitfield);
        typedef void           (*ReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);
        GetString get_string = (GetString)WindowGetProcAddress(window, "glGetString");
        ClearColor clear_color = (ClearColor)WindowGetProcAddress(window, "glClearColor");
        Clear clear = (Clear)WindowGetProcAddress(window, "glClear");
        ReadPixels read_pixels = (ReadPixels)WindowGetProcAddress(window, "glReadPixels");
        ASSERT_TRUE(get_string && clear_color && clear && read_pixels);
        const char* version = (const char*)get_string(GL_VERSION);
        ASSERT_TRUE(version && strstr(version, "OpenGL ES"));
        clear_color(1, 0, 0, 1);
        clear(GL_COLOR_BUFFER_BIT);
        GLubyte pixel[4] = {};
        read_pixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        EXPECT_EQ(255u, pixel[0]);
        EXPECT_EQ(0u, pixel[1]);
        EXPECT_EQ(0u, pixel[2]);
        WindowSwapBuffers(window);
        if (WindowGetStateParam(window, WINDOW_STATE_AUX_CONTEXT))
        {
            void* aux = WindowAcquireAuxContext(window);
            ASSERT_NE((void*)0, aux);
            WindowUnacquireAuxContext(window, aux);
            EXPECT_EQ((uintptr_t)0, WindowGetProcAddress(window, "glGetString"));
        }

        WindowClose(window);
    }
    else
    {
        EXPECT_FALSE(has_egl && (dlopen_preflight("libGLESv2.dylib") || ANGLEProvidesClientFunctions()));
        ASSERT_EQ(WINDOW_RESULT_WINDOW_OPEN_ERROR, result);
    }

    EXPECT_EQ(0u, WindowGetStateParam(window, WINDOW_STATE_OPENED));
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_METAL;
    EXPECT_EQ(WINDOW_RESULT_OK, WindowOpen(window, &params));
}

// A move notification alone must update the OpenGL drawable when the window stays on the same display.
TEST_F(CocoaWindowTest, MoveUpdatesOpenGLContext)
{
    @autoreleasepool
    {
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        NSOpenGLContext* original = window->m_Context;
        DMTestOpenGLContext* context = [[[DMTestOpenGLContext alloc] initWithFormat:original.pixelFormat shareContext:nil] autorelease];
        ASSERT_TRUE(context);
        window->m_Context = context;
        context.updated = NO;
        NSWindow* native = window->m_Window;
        [native.delegate windowDidMove:[NSNotification notificationWithName:NSWindowDidMoveNotification object:native]];
        window->m_Context = original;
        ASSERT_TRUE(context.updated);
    }
}

// Moving between displays must update drawable pixels and deliver a resize while keeping the client size in points.
TEST_F(CocoaWindowTest, ChangeBackingScale)
{
    @autoreleasepool
    {
        NSScreen* primary = NSScreen.screens.firstObject;
        NSScreen* secondary = nil;
        for (NSScreen* screen in NSScreen.screens)
        {
            if (screen.backingScaleFactor != primary.backingScaleFactor)
            {
                secondary = screen;
            }
        }

        if (!secondary)
        {
            SKIP();
        }

        params.m_Width = 305;
        params.m_Height = 209;
        params.m_ResizeCallback = Resize;
        params.m_ResizeCallbackUserData = &events;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        dmPlatform::ShowWindow(window);
        dmPlatform::SetWindowSize(window, 305, 209);
        NSWindow* native = dmPlatform::GetOSXNSWindow(window);
        NSScreen* target = native.screen.backingScaleFactor == primary.backingScaleFactor ? secondary : primary;
        for (int i = 0; i < 2; ++i)
        {
            int x = NSMinX(target.visibleFrame) + 50;
            int y = NSMaxY(primary.frame) - NSMaxY(target.visibleFrame) + 70;
            dmPlatform::SetWindowPosition(window, x, y);
            uint32_t width = 305 * target.backingScaleFactor;
            uint32_t height = 209 * target.backingScaleFactor;
            uint64_t deadline = dmTime::GetMonotonicTime() + 3000000;
            while ((events.m_DrawableWidth != width || events.m_DrawableHeight != height) && dmTime::GetMonotonicTime() < deadline)
            {
                dmPlatform::PollEvents(window);
            }

            ASSERT_EQ(width, events.m_DrawableWidth);
            ASSERT_EQ(height, events.m_DrawableHeight);
            ASSERT_EQ(width, dmPlatform::GetWindowWidth(window));
            ASSERT_EQ(height, dmPlatform::GetWindowHeight(window));
            uint32_t client_width, client_height;
            ASSERT_TRUE(dmPlatform::GetWindowClientSize(window, &client_width, &client_height));
            ASSERT_EQ(305u, client_width);
            ASSERT_EQ(209u, client_height);
            target = target == primary ? secondary : primary;
        }
    }
}

// Standalone launches restore the saved top-left position and honor the newly requested content size.
TEST_F(CocoaWindowTest, StandaloneFrameAutosave)
{
    @autoreleasepool
    {
        if (getenv("DM_WINDOW_STATE"))
        {
            SKIP();
        }

        NSString* title = [@"Defold placement test " stringByAppendingString:NSUUID.UUID.UUIDString];
        params.m_Title = title.UTF8String;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        dmPlatform::ShowWindow(window);
        dmPlatform::SetWindowSize(window, 381, 247);
        NSWindow* native = dmPlatform::GetOSXNSWindow(window);
        // Keep both opens on the same display so AppKit does not remap the saved frame between screens.
        NSRect area = native.screen.visibleFrame;
        [native setFrameTopLeftPoint:NSMakePoint(NSMinX(area) + 85, NSMaxY(area) - 111)];
        NSRect saved = native.frame;
        ASSERT_TRUE([native.frameAutosaveName isEqualToString:title]);
        dmPlatform::CloseWindow(window);
        params.m_Width = 420;
        params.m_Height = 280;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        native = dmPlatform::GetOSXNSWindow(window);
        NSRect restored = native.frame;
        uint32_t width, height;
        ASSERT_TRUE(dmPlatform::GetWindowClientSize(window, &width, &height));
        dmPlatform::CloseWindow(window);
        [NSWindow removeFrameUsingName:title];
        ASSERT_EQ(NSMinX(saved), NSMinX(restored));
        ASSERT_EQ(NSMaxY(saved), NSMaxY(restored));
        ASSERT_EQ(params.m_Width, width);
        ASSERT_EQ(params.m_Height, height);
    }
}

@interface DMTestAutoreleaseWindow : NSWindow
@property (assign) NSHashTable* temporaries;
@end
@implementation DMTestAutoreleaseWindow
- (BOOL)isKeyWindow
{
    [self.temporaries addObject:[[[NSObject alloc] init] autorelease]];
    return [super isKeyWindow];
}

- (NSScreen*)screen
{
    [self.temporaries addObject:[[[NSObject alloc] init] autorelease]];
    return [super screen];
}

- (void)setTitle:(NSString*)title
{
    [self.temporaries addObject:title];
}

- (void)setContentSize:(NSSize)size
{
    [self.temporaries addObject:[[[NSObject alloc] init] autorelease]];
    [super setContentSize:size];
}

- (void)setFrameOrigin:(NSPoint)point
{
    [self.temporaries addObject:[[[NSObject alloc] init] autorelease]];
    [super setFrameOrigin:point];
}

@end

// Cursor lock and unlock calls between event polls must drain their AppKit temporaries on return.
TEST_F(CocoaWindowTest, CursorModeReleasesTemporaries)
{
    @autoreleasepool
    {
        DMTestAutoreleaseWindow* native = [[[DMTestAutoreleaseWindow alloc] initWithContentRect:NSMakeRect(0, 0, 100, 100)
                                            styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:YES] autorelease];
        NSHashTable* temporaries = [NSHashTable weakObjectsHashTable];
        native.temporaries = temporaries;
        dmWindow handle = {};
        handle.m_Window = native;
        handle.m_View = native.contentView;
        dmPlatform::SetDeviceState(&handle, WINDOW_DEVICE_STATE_CURSOR, false);
        EXPECT_EQ((NSUInteger)0, temporaries.allObjects.count);
        dmPlatform::SetDeviceState(&handle, WINDOW_DEVICE_STATE_CURSOR, true);
        EXPECT_EQ((NSUInteger)0, temporaries.allObjects.count);
        native.temporaries = nil;
    }
}

// Moving completely offscreen must preserve the primary display's density when AppKit clears the window's screen.
TEST_F(CocoaWindowTest, OffscreenDisplayDensity)
{
    @autoreleasepool
    {
        params.m_Width = 100;
        params.m_Height = 100;
        ASSERT_EQ(WINDOW_RESULT_OK, WindowOpen(window, &params));
        NSScreen* primary = [NSScreen screens].firstObject;
        ASSERT_TRUE(primary);
        dmPlatform::SetWindowPosition(window, 50, 50);
        ASSERT_EQ(primary, window->m_Window.screen);
        float density = WindowGetDisplayDensity(window);

        NSRect desktop = primary.frame;
        for (NSScreen* screen in [NSScreen screens])
        {
            desktop = NSUnionRect(desktop, screen.frame);
        }

        dmPlatform::SetWindowPosition(window, (int)NSMaxX(desktop) + 100, 50);
        ASSERT_TRUE(window->m_Window.screen == nil);
        EXPECT_EQ(density, WindowGetDisplayDensity(window));
    }
}

// Display density and refresh-rate queries between event polls must release their Cocoa temporaries on return.
TEST_F(CocoaWindowTest, DisplayQueriesReleaseTemporaries)
{
    @autoreleasepool
    {
        DMTestAutoreleaseWindow* native = [[[DMTestAutoreleaseWindow alloc] initWithContentRect:NSMakeRect(0, 0, 100, 100)
                                            styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:YES] autorelease];
        const uint32_t refresh_rate = (uint32_t)native.screen.maximumFramesPerSecond;
        NSHashTable* temporaries = [NSHashTable weakObjectsHashTable];
        native.temporaries = temporaries;
        dmWindow handle = {};
        handle.m_Window = native;
        EXPECT_GT(dmPlatform::GetDisplayDensity(&handle), 0.0f);
        EXPECT_EQ((NSUInteger)0, temporaries.allObjects.count);
        EXPECT_EQ(refresh_rate, dmPlatform::GetWindowStateParam(&handle, WINDOW_STATE_REFRESH_RATE));
        native.temporaries = nil;
        EXPECT_EQ((NSUInteger)0, temporaries.allObjects.count);
    }
}

// A game can set the title between event polls. The temporary string must be released before returning.
TEST_F(CocoaWindowTest, SetWindowTitleReleasesTemporaryString)
{
    @autoreleasepool
    {
        DMTestAutoreleaseWindow* native = [[[DMTestAutoreleaseWindow alloc] initWithContentRect:NSMakeRect(0, 0, 100, 100)
                                            styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:YES] autorelease];
        NSHashTable* temporaries = [NSHashTable weakObjectsHashTable];
        native.temporaries = temporaries;
        dmWindow handle = {};
        handle.m_Window = native;
        dmPlatform::SetWindowTitle(&handle, "A dynamically allocated window title");
        native.temporaries = nil;
        ASSERT_EQ((NSUInteger)0, temporaries.allObjects.count);
    }
}

// Scripted geometry changes between event polls must drain AppKit's autoreleased objects.
TEST_F(CocoaWindowTest, SettingWindowGeometryReleasesTemporaries)
{
    @autoreleasepool
    {
        DMTestAutoreleaseWindow* native = [[[DMTestAutoreleaseWindow alloc] initWithContentRect:NSMakeRect(0, 0, 100, 100)
                                            styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:YES] autorelease];
        NSHashTable* temporaries = [NSHashTable weakObjectsHashTable];
        native.temporaries = temporaries;
        dmWindow handle = {};
        handle.m_Window = native;
        handle.m_View = native.contentView;
        dmPlatform::SetWindowPosition(&handle, 12, 34);
        ASSERT_EQ((NSUInteger)0, temporaries.allObjects.count);
        dmPlatform::SetWindowSize(&handle, 120, 80);
        ASSERT_EQ((NSUInteger)0, temporaries.allObjects.count);
        native.temporaries = nil;
    }
}

static NSEvent* KeyEvent(NSWindow* window, NSEventType type, unsigned short code, NSEventModifierFlags flags)
{
    return [NSEvent keyEventWithType:type location:NSZeroPoint modifierFlags:flags timestamp:0
            windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:code];
}

// AppKit can deliver a complete click before HID reads the button. Raw queries must not consume it (#14088).
TEST_F(CocoaWindowTest, MouseClickBetweenUpdates)
{
    @autoreleasepool
    {
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        NSWindow* native = dmPlatform::GetOSXNSWindow(window);
        NSEvent* down = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:NSZeroPoint
                         modifierFlags:0 timestamp:0 windowNumber:native.windowNumber context:nil
                         eventNumber:1 clickCount:1 pressure:1];
        NSEvent* up = [NSEvent mouseEventWithType:NSEventTypeLeftMouseUp location:NSZeroPoint
                       modifierFlags:0 timestamp:0 windowNumber:native.windowNumber context:nil
                       eventNumber:2 clickCount:1 pressure:0];
        [native.contentView mouseDown:down];
        [native.contentView mouseDown:down];
        [native.contentView mouseUp:up];
        ASSERT_EQ(0, dmPlatform::GetMouseButton(window, 0));
        ASSERT_TRUE(dmPlatform::ConsumeMouseButton(window, 0, false));
        ASSERT_FALSE(dmPlatform::ConsumeMouseButton(window, 0, true));
        ASSERT_FALSE(dmPlatform::ConsumeMouseButton(window, 0, false));

        [native.contentView mouseDown:down];
        [native.contentView mouseUp:up];
        dmWindowTest::SendFocusEvent(window, false);
        ASSERT_FALSE(dmPlatform::ConsumeMouseButton(window, 0, false));
    }
}

// AppKit focus-loss listeners can read held inputs in both the startup queue and normal dispatch.
TEST_F(CocoaWindowTest, FocusLossReportsPressedInput)
{
    @autoreleasepool
    {
        params.m_FocusCallback = dmWindowTest::FocusLossInput::Record;
        for (int poll_first = 0; poll_first <= 1; ++poll_first)
        {
            dmWindowTest::FocusLossInput observed = { window, 0, 0, 0 };
            params.m_FocusCallbackUserData = &observed;
            ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
            dmWindowTest::SendFocusEvent(window, true);
            NSWindow* native = dmPlatform::GetOSXNSWindow(window);
            if (poll_first)
            {
                dmPlatform::PollEvents(window);
            }

            [native.contentView keyDown:KeyEvent(native, NSEventTypeKeyDown, kVK_ANSI_A, 0)];
            [native.contentView mouseDown:[NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:NSZeroPoint
                                           modifierFlags:0 timestamp:0 windowNumber:native.windowNumber context:nil
                                           eventNumber:1 clickCount:1 pressure:1]];
            EXPECT_EQ(1, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_A));
            EXPECT_EQ(1, dmPlatform::GetMouseButton(window, 0));
            dmWindowTest::SendFocusEvent(window, false);
            EXPECT_EQ(poll_first, observed.m_Losses);
            EXPECT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_A));
            EXPECT_EQ(0, dmPlatform::GetMouseButton(window, 0));
            dmPlatform::PollEvents(window);
            EXPECT_EQ(1, observed.m_Losses);
            EXPECT_EQ(1, observed.m_Key);
            EXPECT_EQ(1, observed.m_Button);
            dmPlatform::CloseWindow(window);
        }
    }
}

// AppKit must default to repeating held letters even when they have accent alternatives.
TEST_F(CocoaWindowTest, HeldLettersRepeatByDefault)
{
    @autoreleasepool
    {
        NSDictionary* defaults = [NSUserDefaults.standardUserDefaults volatileDomainForName:NSRegistrationDomain];
        EXPECT_TRUE([defaults[@"ApplePressAndHoldEnabled"] isEqual:@NO]);
    }
}

// Input reports modifier sides and Unicode text, clears marked text on blur and preserves locked pointer deltas.
TEST_F(CocoaWindowTest, TextModifiersAndPointer)
{
    @autoreleasepool
    {
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        dmPlatform::ShowWindow(window);
        ASSERT_TRUE(WaitFor(&events.m_Focus, 1));
        NSWindow* native = dmPlatform::GetOSXNSWindow(window);
        NSView<NSTextInputClient>* view = (NSView<NSTextInputClient>*)native.contentView;
        dmPlatform::SetKeyboardCharCallback(window, Character, &events);
        dmPlatform::SetKeyboardMarkedTextCallback(window, Marked, &events);
        NSRange empty = NSMakeRange(NSNotFound, 0);
        [view setMarkedText:@"かな" selectedRange:NSMakeRange(1, 0) replacementRange:empty];
        ASSERT_STREQ("かな", events.m_Marked);
        ASSERT_EQ(2u, (unsigned)view.markedRange.length);
        [view insertText:@"日🌍" replacementRange:empty];
        ASSERT_EQ(2, events.m_Count);
        ASSERT_EQ(0x65e5, events.m_Characters[0]);
        ASSERT_EQ(0x1f30d, events.m_Characters[1]);
        ASSERT_STREQ("", events.m_Marked);
        [view setMarkedText:@"x" selectedRange:NSMakeRange(0, 1) replacementRange:empty];
        [view unmarkText];
        ASSERT_FALSE(view.hasMarkedText);
        ASSERT_EQ(4, events.m_MarkedUpdates);
        [view flagsChanged:KeyEvent(native, NSEventTypeFlagsChanged, kVK_Shift, NSEventModifierFlagShift)];
        [view flagsChanged:KeyEvent(native, NSEventTypeFlagsChanged, kVK_RightShift, NSEventModifierFlagShift)];
        [view flagsChanged:KeyEvent(native, NSEventTypeFlagsChanged, kVK_Shift, NSEventModifierFlagShift)];
        ASSERT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_LSHIFT));
        ASSERT_EQ(1, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_RSHIFT));
        [view flagsChanged:KeyEvent(native, NSEventTypeFlagsChanged, kVK_RightShift, 0)];
        ASSERT_EQ(0, dmPlatform::GetKey(window, dmPlatform::PLATFORM_KEY_RSHIFT));
        DMTestPointerEvent* pointer = [[[DMTestPointerEvent alloc] init] autorelease];
        [view scrollWheel:pointer];
        [view scrollWheel:pointer];
        [view scrollWheel:pointer];
        ASSERT_EQ(2, dmPlatform::GetMouseWheel(window));
        dmPlatform::SetDeviceState(window, WINDOW_DEVICE_STATE_CURSOR, false);
        ASSERT_TRUE(dmPlatform::GetDeviceState(window, WINDOW_DEVICE_STATE_CURSOR_LOCK));
        // Model the warp included in the first relative event independently of the physical mouse.
        window->m_VirtualCursor = NSMakePoint(20, 20);
        window->m_WarpDelta = NSMakePoint(13, -8);
        pointer.movement = NSMakePoint(20, -13);
        int32_t x0, y0, x1, y1;
        dmPlatform::GetMousePosition(window, &x0, &y0);
        [view mouseMoved:pointer];
        dmPlatform::GetMousePosition(window, &x1, &y1);
        ASSERT_EQ((int)(7 * native.backingScaleFactor), x1 - x0);
        ASSERT_EQ((int)(-5 * native.backingScaleFactor), y1 - y0);
        pointer.movement = NSMakePoint(3, 2);
        [view mouseMoved:pointer];
        dmPlatform::GetMousePosition(window, &x1, &y1);
        ASSERT_EQ((int)(10 * native.backingScaleFactor), x1 - x0);
        ASSERT_EQ((int)(-3 * native.backingScaleFactor), y1 - y0);
        [view setMarkedText:@"x" selectedRange:NSMakeRange(0, 1) replacementRange:empty];
        [native orderOut:nil];
        ASSERT_TRUE(WaitFor(&events.m_Focus, 0));
        ASSERT_FALSE(view.hasMarkedText);
        ASSERT_STREQ("", events.m_Marked);
        dmPlatform::GetMousePosition(window, &x0, &y0);
        ASSERT_EQ(x1, x0);
        ASSERT_EQ(y1, y0);
        dmPlatform::SetDeviceState(window, WINDOW_DEVICE_STATE_CURSOR, false);
        dmPlatform::ShowWindow(window);
        ASSERT_TRUE(WaitFor(&events.m_Focus, 1));
        dmPlatform::GetMousePosition(window, &x0, &y0);
        ASSERT_EQ(x1, x0);
        ASSERT_EQ(y1, y0);
        dmPlatform::SetDeviceState(window, WINDOW_DEVICE_STATE_CURSOR, true);
        ASSERT_FALSE(dmPlatform::GetDeviceState(window, WINDOW_DEVICE_STATE_CURSOR_LOCK));

        dmPlatform::CloseWindow(window);
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        view = (NSView<NSTextInputClient>*)dmPlatform::GetOSXNSView(window);
        ASSERT_EQ(2, dmPlatform::GetMouseWheel(window));
        [view scrollWheel:pointer];
        ASSERT_EQ(2, dmPlatform::GetMouseWheel(window)); // Four precise events total 2.4 steps.
        [view setMarkedText:@"y" selectedRange:NSMakeRange(0, 1) replacementRange:empty];
        ASSERT_STREQ("y", events.m_Marked);
        [view insertText:@"z" replacementRange:empty];
        ASSERT_EQ(3, events.m_Count);
        ASSERT_EQ('z', events.m_Characters[2]);
    }
}

static void ReopenOnUnmark(void* data, char* text)
{
    if (!text[0])
    {
        ReopenOrDeleteOnClose(data);
    }
}

// Reopening from an IME listener during blur must retire the old focus callback and preserve the new window's focus.
TEST_F(CocoaWindowTest, MarkedTextListenerReopensOnBlur)
{
    @autoreleasepool
    {
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        dmPlatform::ShowWindow(window);
        ASSERT_TRUE(WaitFor(&events.m_Focus, 1));
        CloseAction action = { window, &params, WINDOW_RESULT_WINDOW_OPEN_ERROR };
        dmPlatform::SetKeyboardMarkedTextCallback(window, ReopenOnUnmark, &action);
        NSWindow* native = dmPlatform::GetOSXNSWindow(window);
        NSView<NSTextInputClient>* view = (NSView<NSTextInputClient>*)native.contentView;
        [view setMarkedText:@"かな" selectedRange:NSMakeRange(0, 1) replacementRange:NSMakeRange(NSNotFound, 0)];

        const int originalFocusCount = events.m_FocusCount;
        WindowEvents replacement = {};
        params.m_Hidden = false;
        params.m_FocusCallbackUserData = &replacement;
        [native orderOut:nil];
        ASSERT_EQ(WINDOW_RESULT_OK, action.result);
        // A stale blur can overwrite the replacement's focus before its queued callbacks run.
        NSWindow* reopened = dmPlatform::GetOSXNSWindow(window);
        EXPECT_EQ((bool)reopened.keyWindow, window->m_Focus.m_Focused);
        EXPECT_TRUE(WaitFor(&replacement.m_Focus, 1));
        EXPECT_EQ(originalFocusCount, events.m_FocusCount);
        dmPlatform::CloseWindow(window);
    }
}

struct TextAction
{
    HWindow m_Window;
    int     m_Character;
    bool    m_Close;
};

static void StopTextInput(void* data, int character)
{
    TextAction* action = (TextAction*)data;
    action->m_Character = character;
    if (action->m_Close)
    {
        dmPlatform::CloseWindow(action->m_Window);
    }
    else
    {
        dmPlatform::SetKeyboardCharCallback(action->m_Window, 0, 0);
    }
}

// An IME commit stops delivering characters when its first callback unregisters or closes the window.
TEST_F(CocoaWindowTest, TextListenerChangesDuringCommit)
{
    @autoreleasepool
    {
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        NSView<NSTextInputClient>* view = (NSView<NSTextInputClient>*)dmPlatform::GetOSXNSView(window);
        for (int close = 0; close < 2; ++close)
        {
            TextAction action = { window, 0, close != 0 };
            dmPlatform::SetKeyboardCharCallback(window, StopTextInput, &action);
            [view insertText:@"ab" replacementRange:NSMakeRange(NSNotFound, 0)];
            EXPECT_EQ('a', action.m_Character);
        }
    }
}

static NSPoint ContentCenter(NSWindow* window)
{
    NSRect content = [window contentRectForFrameRect:window.frame];
    return NSMakePoint(NSMidX(content), NSMidY(content));
}

// Moving and resizing a locked window must preserve virtual motion and restore its original content-relative position.
TEST_F(CocoaWindowTest, LockedCursorFollowsWindow)
{
    @autoreleasepool
    {
        params.m_Title = "";
        params.m_Width = 200;
        params.m_Height = 120;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        dmPlatform::SetWindowPosition(window, 50, 80);
        dmPlatform::ShowWindow(window);
        ASSERT_TRUE(WaitFor(&events.m_Focus, 1));
        NSWindow* native = dmPlatform::GetOSXNSWindow(window);
        NSPoint original = [NSEvent mouseLocation];
        CGFloat screenTop = NSMaxY([NSScreen screens].firstObject.frame);
        NSRect content = [native contentRectForFrameRect:native.frame];
        NSPoint saved = NSMakePoint(NSMinX(content) + 40, NSMaxY(content) - 30);
        ASSERT_EQ(kCGErrorSuccess, CGWarpMouseCursorPosition(CGPointMake(saved.x, screenTop - saved.y)));
        dmPlatform::SetDeviceState(window, WINDOW_DEVICE_STATE_CURSOR, false);
        int32_t x0, y0, x1, y1;
        dmPlatform::GetMousePosition(window, &x0, &y0);
        dmPlatform::SetWindowPosition(window, 300, 110);
        ASSERT_TRUE(NSEqualPoints(ContentCenter(native), [NSEvent mouseLocation]));
        dmPlatform::SetWindowSize(window, 160, 100);
        NSPoint center = [NSEvent mouseLocation];
        ASSERT_TRUE(NSEqualPoints(ContentCenter(native), center));
        DMTestPointerEvent* pointer = [[[DMTestPointerEvent alloc] init] autorelease];
        pointer.movement = NSMakePoint(center.x - saved.x, saved.y - center.y);
        [native.contentView mouseMoved:pointer];
        dmPlatform::GetMousePosition(window, &x1, &y1);
        ASSERT_EQ(x0, x1);
        ASSERT_EQ(y0, y1);
        dmPlatform::SetDeviceState(window, WINDOW_DEVICE_STATE_CURSOR, true);
        NSPoint restored = [NSEvent mouseLocation];
        CGWarpMouseCursorPosition(CGPointMake(original.x, screenTop - original.y));
        content = [native contentRectForFrameRect:native.frame];
        // Quartz can round a fractional mouse location when warping it back.
        ASSERT_NEAR(40.0, restored.x - NSMinX(content), 1.0);
        ASSERT_NEAR(30.0, NSMaxY(content) - restored.y, 1.0);
    }
}

struct WorkerUpload
{
    HWindow window;
    GLuint  texture;
    GLubyte framebuffer[4];
    GLenum  error;
};
static void* Upload(void* data)
{
    @autoreleasepool
    {
        WorkerUpload* upload = (WorkerUpload*)data;
        void* context = dmPlatform::AcquireAuxContext(upload->window);
        if (context)
        {
            glGenTextures(1, &upload->texture);
            glBindTexture(GL_TEXTURE_2D, upload->texture);
            const GLubyte pixel[] = { 3, 147, 255, 255 };
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
            glClearColor(1, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, upload->framebuffer);
            upload->error = glGetError();
            glFinish();
            dmPlatform::UnacquireAuxContext(upload->window, context);
        }
    }
    return 0;
}

static IMP g_InitOpenGLContext;

static id InitContextWithoutVsync(id self, SEL selector, NSOpenGLPixelFormat* format, NSOpenGLContext* share)
{
    typedef id (*InitContext)(id, SEL, NSOpenGLPixelFormat*, NSOpenGLContext*);
    NSOpenGLContext* context = ((InitContext)g_InitOpenGLContext)(self, selector, format, share);
    GLint interval = 0;
    [context setValues:&interval forParameter:NSOpenGLContextParameterSwapInterval];
    return context;
}

// Each new main context starts with vsync enabled, even when the native context starts with a zero interval.
TEST_F(CocoaWindowTest, DefaultOpenGLSwapInterval)
{
    @autoreleasepool
    {
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
        Method init = class_getInstanceMethod([NSOpenGLContext class], @selector(initWithFormat:shareContext:));
        for (int i = 0; i < 2; ++i)
        {
            g_InitOpenGLContext = method_setImplementation(init, (IMP)InitContextWithoutVsync);
            WindowResult result = dmPlatform::OpenWindow(window, params);
            method_setImplementation(init, g_InitOpenGLContext);
            ASSERT_EQ(WINDOW_RESULT_OK, result);
            NSOpenGLContext* context = dmPlatform::GetOSXNSOpenGLContext(window);
            ASSERT_NE((NSOpenGLContext*)nil, context);
            GLint interval = -1;
            [context getValues:&interval forParameter:NSOpenGLContextParameterSwapInterval];
            EXPECT_EQ(1, interval);
            dmPlatform::SetSwapInterval(window, 0);
            [context getValues:&interval forParameter:NSOpenGLContextParameterSwapInterval];
            EXPECT_EQ(0, interval);
            dmPlatform::CloseWindow(window);
        }
    }
}

// A hidden OpenGL window must still wait for refresh intervals when vsync is enabled.
TEST_F(CocoaWindowTest, OccludedOpenGLSwapInterval)
{
    @autoreleasepool
    {
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        NSWindow* native = dmPlatform::GetOSXNSWindow(window);
        ASSERT_FALSE(native.occlusionState & NSWindowOcclusionStateVisible);
        dmPlatform::SetSwapInterval(window, 1);
        NSInteger refresh_rate = native.screen.maximumFramesPerSecond;
        uint64_t period = 1000000 / (refresh_rate > 0 ? refresh_rate : 60);
        uint64_t start = dmTime::GetMonotonicTime();
        for (int i = 0; i < 6; ++i)
        {
            dmPlatform::SwapBuffers(window);
        }

        // The first swap can fall anywhere within a refresh period.
        ASSERT_GE(dmTime::GetMonotonicTime() - start, 5 * period);
    }
}

// An acquire/release pair must let a closed window release its auxiliary context and drawable.
TEST_F(CocoaWindowTest, AuxiliaryOpenGLContextReleasesDrawable)
{
    @autoreleasepool
    {
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        NSHashTable* objects = [NSHashTable weakObjectsHashTable];
        void* auxiliary = dmPlatform::AcquireAuxContext(window);
        ASSERT_NE((void*)0, auxiliary);
        @autoreleasepool
        {
            NSOpenGLContext* current = [NSOpenGLContext currentContext];
            ASSERT_TRUE(current != nil && current.view != nil);
            [objects addObject:current];
            [objects addObject:current.view];
        }

        dmPlatform::UnacquireAuxContext(window, auxiliary);
        dmPlatform::CloseWindow(window);
        EXPECT_EQ((NSUInteger)0, objects.allObjects.count);
    }
}

// The worker shares textures with the main context but renders to its own default framebuffer.
TEST_F(CocoaWindowTest, SharedOpenGLUpload)
{
    @autoreleasepool
    {
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
        params.m_Samples = 0;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));
        ASSERT_TRUE(dmPlatform::GetProcAddress(window, "glTexImage2D") != 0);
        ASSERT_TRUE(dmPlatform::GetWindowStateParam(window, WINDOW_STATE_AUX_CONTEXT));
        glClearColor(0, 1, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        WorkerUpload upload = { window };
        pthread_t worker;
        ASSERT_EQ(0, pthread_create(&worker, 0, Upload, &upload));
        ASSERT_EQ(0, pthread_join(worker, 0));
        ASSERT_EQ((GLenum)GL_NO_ERROR, upload.error);
        ASSERT_EQ(255u, (unsigned)upload.framebuffer[0]);
        ASSERT_EQ(0u, (unsigned)upload.framebuffer[1]);
        ASSERT_TRUE(glIsTexture(upload.texture));
        glBindTexture(GL_TEXTURE_2D, upload.texture);
        GLubyte pixel[4] = {};
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        ASSERT_EQ(147u, (unsigned)pixel[1]);
        glDeleteTextures(1, &upload.texture);
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        ASSERT_EQ(0u, (unsigned)pixel[0]);
        ASSERT_EQ(255u, (unsigned)pixel[1]);
        dmPlatform::SetSwapInterval(window, 0);
        dmPlatform::SwapBuffers(window);
    }
}
