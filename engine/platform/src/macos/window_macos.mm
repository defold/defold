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

#include "../window_desktop.h"
#include "window_macos.h"
#import <QuartzCore/CAMetalLayer.h>
#include "../platform_window_osx.h"
#include <dlib/log.h>
#include <dlib/memprofile.h>
#include <math.h>
#include <string.h>
#include <new>

@interface DMGameWindow : NSWindow
@end

@interface DMWindowDelegate : NSObject <NSWindowDelegate>
{
    @public
    HWindow handle;
    BOOL    inCloseRequest;
}
@end

@implementation DMWindowDelegate
- (BOOL)windowShouldClose:(NSWindow*)sender
{
    dmPlatform::RequestClose(handle);
    return NO;
}

- (void)windowDidMove:(NSNotification*)notification
{
    // Moving the custom content view changes the OpenGL drawable's geometry even on the same display.
    [handle->m_Context update];
    dmPlatform::CenterLockedCursor(handle);
    dmPlatform::WindowPlacementChanged(handle);
}

- (void)windowDidResize:(NSNotification*)notification
{
    dmPlatform::CenterLockedCursor(handle);
    dmPlatform::UpdateWindowMetrics(handle, true);
}

- (void)windowDidChangeBackingProperties:(NSNotification*)notification
{
    dmPlatform::UpdateWindowMetrics(handle, true);
}

- (void)windowDidChangeScreen:(NSNotification*)notification
{
    dmPlatform::UpdateWindowMetrics(handle, true);
}

- (void)setFocused:(BOOL)focused
{
    [self retain];
    NSWindow* native = [handle->m_Window retain];
    if (handle->m_BorderlessFullscreen)
    {
        native.level = focused ? NSMainMenuWindowLevel + 1 : NSNormalWindowLevel;
    }

    dmPlatform::UpdateCursorMode(handle, focused);
    if (!focused)
    {
        NSView<NSTextInputClient>* view = (NSView<NSTextInputClient>*)handle->m_View;
        if (view.hasMarkedText)
        {
            // The marked-text listener can close the window or reopen its handle.
            [view retain];
            [view.inputContext discardMarkedText];
            if (native.delegate == self && view.hasMarkedText)
            {
                [view unmarkText];
            }

            [view release];
        }
    }

    if (native.delegate == self)
    {
        dmPlatform::WindowFocusChanged(handle->m_Focus, handle->m_Params, focused, handle->m_Input);
        if (!focused && native.delegate == self)
        {
            memset(&handle->m_Input, 0, sizeof(handle->m_Input));
        }
    }

    [native release];
    [self release];
}

- (void)windowDidBecomeKey:(NSNotification*)notification {
    [self setFocused:YES];
}

- (void)windowDidResignKey:(NSNotification*)notification {
    [self setFocused:NO];
}

- (void)setMinimized:(BOOL)minimized
{
    if (handle->m_Ready && handle->m_Params.m_IconifyCallback)
    {
        handle->m_Params.m_IconifyCallback(handle->m_Params.m_IconifyCallbackUserData, minimized);
    }
}

- (void)windowDidMiniaturize:(NSNotification*)notification {
    [self setMinimized:YES];
}

- (void)windowDidDeminiaturize:(NSNotification*)notification {
    [self setMinimized:NO];
}

@end

@interface DMGameApplicationDelegate : NSObject <NSApplicationDelegate>
@end
@implementation DMGameApplicationDelegate
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender
{
    // The engine's close callback requests orderly shutdown after the current frame.
    for (NSWindow* window in [sender windows])
    {
        if ([window.delegate isKindOfClass:[DMWindowDelegate class]])
        {
            dmPlatform::RequestClose(((DMWindowDelegate*)window.delegate)->handle);
        }
    }

    return NSTerminateCancel;
}

- (BOOL)applicationSupportsSecureRestorableState:(NSApplication*)app {
    return YES;
}

- (void)applicationDidChangeScreenParameters:(NSNotification*)notification
{
    dmPlatform::WindowPlacementMonitorsChanged();
}

@end

namespace dmPlatform
{
    static const NSWindowStyleMask WINDOWED_STYLE = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;

    struct CocoaApplicationContext
    {
        unsigned                   m_WindowCount;
        DMGameApplicationDelegate* m_Delegate;
        id                         m_CommandKeyMonitor;
        // The application and its menu outlive the last Defold window.
        bool                       m_Launched;
        NSArray*                   m_MenuNibObjects;
    };

    static CocoaApplicationContext g_Application;

    static NSString* ApplicationName(NSBundle* bundle)
    {
        for (NSString* key in @[@"CFBundleDisplayName", @"CFBundleName"])
        {
            NSString* name = [bundle objectForInfoDictionaryKey:key];
            if ([name isKindOfClass:[NSString class]] && name.length)
            {
                return name;
            }
        }

        return NSProcessInfo.processInfo.processName;
    }

    static void InstallMenus()
    {
        if (NSApp.mainMenu)
        {
            return;
        }

        NSBundle* bundle = NSBundle.mainBundle;
        NSArray* objects = nil;
        if ([bundle URLForResource:@"MainMenu" withExtension:@"nib"] &&
            [bundle loadNibNamed:@"MainMenu" owner:NSApp topLevelObjects:&objects] && NSApp.mainMenu)
        {
            // Menu items do not retain their targets. The application menu survives window reopens.
            [g_Application.m_MenuNibObjects release];
            g_Application.m_MenuNibObjects = [objects retain];
            return;
        }

        NSString* name = ApplicationName(bundle);
        NSMenu* main = [[[NSMenu alloc] init] autorelease];

        NSMenu* app = [[[NSMenu alloc] initWithTitle:name] autorelease];
        [main addItemWithTitle:name action:nil keyEquivalent:@""].submenu = app;
        [app addItemWithTitle:[@"About " stringByAppendingString:name] action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
        [app addItem:[NSMenuItem separatorItem]];
        NSMenu* services = [[[NSMenu alloc] initWithTitle:@"Services"] autorelease];
        [app addItemWithTitle:@"Services" action:nil keyEquivalent:@""].submenu = services;
        NSApp.servicesMenu = services;
        [app addItem:[NSMenuItem separatorItem]];
        [app addItemWithTitle:[@"Hide " stringByAppendingString:name] action:@selector(hide:) keyEquivalent:@"h"];
        NSMenuItem* hide_others = [app addItemWithTitle:@"Hide Others" action:@selector(hideOtherApplications:) keyEquivalent:@"h"];
        hide_others.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagOption;
        [app addItemWithTitle:@"Show All" action:@selector(unhideAllApplications:) keyEquivalent:@""];
        [app addItem:[NSMenuItem separatorItem]];
        [app addItemWithTitle:[@"Quit " stringByAppendingString:name] action:@selector(terminate:) keyEquivalent:@"q"];

        NSMenu* file = [[[NSMenu alloc] initWithTitle:@"File"] autorelease];
        [main addItemWithTitle:@"File" action:nil keyEquivalent:@""].submenu = file;
        [file addItemWithTitle:@"Close" action:@selector(performClose:) keyEquivalent:@"w"];

        NSMenu* windows = [[[NSMenu alloc] initWithTitle:@"Window"] autorelease];
        [main addItemWithTitle:@"Window" action:nil keyEquivalent:@""].submenu = windows;
        [windows addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
        [windows addItemWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
        [windows addItem:[NSMenuItem separatorItem]];
        [windows addItemWithTitle:@"Bring All to Front" action:@selector(arrangeInFront:) keyEquivalent:@""];
        [windows addItem:[NSMenuItem separatorItem]];
        NSMenuItem* fullscreen = [windows addItemWithTitle:@"Enter Full Screen" action:@selector(toggleFullScreen:) keyEquivalent:@"f"];
        fullscreen.keyEquivalentModifierMask = NSEventModifierFlagControl | NSEventModifierFlagCommand;

        NSApp.windowsMenu = windows;
        NSApp.mainMenu = main;
    }

    HWindow NewWindow()
    {
        DM_MEMORY_SCOPE("Platform");
        DM_MEMORY_SCOPE("Window");
        @autoreleasepool
        {
            if (![NSThread isMainThread])
            {
                dmLogError("Cannot create a macOS window off the main thread.");
                return 0;
            }

            if (g_Application.m_WindowCount++ == 0)
            {
                // The AppKit accent picker consumes key repeats for letters such as 'e'.
                [NSUserDefaults.standardUserDefaults registerDefaults:@{ @"ApplePressAndHoldEnabled": @NO }];
                [NSApplication sharedApplication];
                if (!NSApp.delegate)
                {
                    g_Application.m_Delegate = [[DMGameApplicationDelegate alloc] init];
                    NSApp.delegate = g_Application.m_Delegate;
                }

                [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
                InstallMenus();
                if (!g_Application.m_Launched)
                {
                    if (!NSApp.running)
                    {
                        [NSApp finishLaunching];
                    }

                    g_Application.m_Launched = true;
                }

                // AppKit can consume a Command-key release before the content view receives it.
                g_Application.m_CommandKeyMonitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyUp handler:^NSEvent*(NSEvent* event) {
                                           if ((event.modifierFlags & NSEventModifierFlagCommand) && [NSApp.keyWindow.delegate isKindOfClass:[DMWindowDelegate class]])
                                           {
                                               [NSApp.keyWindow sendEvent:event];
                                               return nil;
                                           }

                                           return event;
                                       }];
            }

            return new dmWindow();
        }
    }

    void DeleteWindow(HWindow window)
    {
        if (window->m_Window)
        {
            CloseWindow(window);
        }

        SetGamepadEventCallback(window, 0, 0);
        delete window;
        if (--g_Application.m_WindowCount == 0)
        {
            ShutdownJoysticks();
            if (g_Application.m_CommandKeyMonitor)
            {
                [NSEvent removeMonitor:g_Application.m_CommandKeyMonitor];
            }

            g_Application.m_CommandKeyMonitor = nil;
            if (NSApp.delegate == g_Application.m_Delegate)
            {
                NSApp.delegate = nil;
            }

            [g_Application.m_Delegate release];
            g_Application.m_Delegate = nil;
        }
    }

    void UpdateWindowMetrics(HWindow window, bool notify)
    {
        if (window->m_ChangingFullscreen)
        {
            return;
        }

        NSRect bounds = window->m_View.bounds;
        NSSize drawable = [window->m_View convertRectToBacking:bounds].size;
        CGFloat scale = window->m_Window.backingScaleFactor;
        bool drawable_changed = !NSEqualSizes(drawable, window->m_DrawableSize);
        bool changed = drawable_changed || !NSEqualSizes(bounds.size, window->m_ClientSize) || window->m_Scale != scale;
        if (drawable_changed)
        {
            ++window->m_ResizeGeneration;
        }

        window->m_ClientSize = bounds.size;
        window->m_DrawableSize = drawable;
        window->m_Scale = scale;
        if (changed && window->m_View.layer)
        {
            window->m_View.layer.contentsScale = scale;
            if (window->m_Params.m_GraphicsApi == WINDOW_GRAPHICS_API_VULKAN && [window->m_View.layer isKindOfClass:[CAMetalLayer class]])
            {
                [(CAMetalLayer*)window->m_View.layer setDrawableSize:drawable];
            }
        }

        [window->m_Context update];
        if (changed && notify && window->m_Ready)
        {
            WindowPlacementChanged(window);
            if (!DeferWindowPlacementResize(window, window->m_ResizeCallbackCount))
            {
                NotifyWindowResize(window, window->m_Params, window->m_ResizeCallbackCount);
            }
        }
    }

    static bool ShowCocoaWindow(HWindow window)
    {
        // Either window's focus callback can delete the handle or reopen it with a different native window.
        NSWindow* native = [[window->m_Window retain] autorelease];
        DMWindowDelegate* delegate = [[window->m_Delegate retain] autorelease];
        if (window->m_Params.m_FocusOnShow)
        {
            [NSApp activateIgnoringOtherApps:YES];
            if (native.delegate != delegate)
            {
                return false;
            }

            [native makeKeyAndOrderFront:nil];
        }
        else
        {
            [native orderFront:nil];
        }

        if (!delegate || native.delegate != delegate)
        {
            return false;
        }

        WindowPlacementShown(window);
        return true;
    }

    static void SetBorderlessFullscreen(HWindow window, bool fullscreen, NSScreen* screen)
    {
        NSWindow* native = [[window->m_Window retain] autorelease];
        DMWindowDelegate* delegate = [[window->m_Delegate retain] autorelease];
        if (fullscreen)
        {
            if (!screen)
            {
                return;
            }

            UpdateWindowPlacement(window, true);
            if (native.delegate != delegate)
            {
                return;
            }

            window->m_WindowedFrame = native.frame;
        }

        const NSRect frame = fullscreen ? screen.frame : window->m_WindowedFrame;
        NSString* title = [[native.title copy] autorelease];
        window->m_ChangingFullscreen = true;
        window->m_BorderlessFullscreen = fullscreen;
        native.styleMask = fullscreen ? NSWindowStyleMaskBorderless | NSWindowStyleMaskMiniaturizable : WINDOWED_STYLE;
        if (native.delegate != delegate)
        {
            return;
        }

        native.title = title;
        native.hasShadow = !fullscreen;
        native.level = fullscreen && native.keyWindow ? NSMainMenuWindowLevel + 1 : NSNormalWindowLevel;
        [native setFrame:frame display:native.visible];
        if (native.delegate == delegate)
        {
            window->m_ChangingFullscreen = false;
            UpdateWindowMetrics(window, true);
        }
    }

    static bool IsWindowGraphicsApiSupported(WindowsGraphicsApi api)
    {
        switch (api)
        {
            case WINDOW_GRAPHICS_API_OPENGL:
            case WINDOW_GRAPHICS_API_OPENGLES:
            case WINDOW_GRAPHICS_API_METAL:
            case WINDOW_GRAPHICS_API_VULKAN:
            case WINDOW_GRAPHICS_API_WEBGPU:
            {
                return true;
            }
            default:
            {
                return false;
            }
        }
    }

    WindowResult OpenWindow(HWindow window, const WindowCreateParams& params)
    {
        DM_MEMORY_SCOPE("Platform");
        DM_MEMORY_SCOPE("Window");
        @autoreleasepool
        {
            if (window->m_Window)
            {
                return WINDOW_RESULT_WINDOW_ALREADY_OPENED;
            }

            if (!params.m_Fullscreen && (params.m_Width == 0 || params.m_Height == 0))
            {
                return WINDOW_RESULT_WINDOW_OPEN_ERROR;
            }

            if (!IsWindowGraphicsApiSupported(params.m_GraphicsApi))
            {
                return WINDOW_RESULT_WINDOW_OPEN_ERROR;
            }

            window->m_Params = params;
            window->m_Samples = params.m_Samples;
            InitWindowPlacement(window, params);
            WindowCreateParams defaults;
            WindowCreateParamsInitialize(&defaults);
            NSRect rect = NSMakeRect(0, 0, params.m_Width ? params.m_Width : defaults.m_Width, params.m_Height ? params.m_Height : defaults.m_Height);
            NSWindow* native = [[DMGameWindow alloc] initWithContentRect:rect styleMask:WINDOWED_STYLE backing:NSBackingStoreBuffered defer:NO];
            window->m_Window = native;
            if (!native)
            {
                DeleteWindowPlacement(window);
                return WINDOW_RESULT_WINDOW_OPEN_ERROR;
            }

            native.releasedWhenClosed = NO;
            native.acceptsMouseMovedEvents = YES;
            native.title = params.m_Title ? [NSString stringWithUTF8String:params.m_Title] : @"";
            native.tabbingMode = NSWindowTabbingModeDisallowed;
            window->m_View = NewContentView(window, NSMakeRect(0, 0, rect.size.width, rect.size.height));
            native.contentView = window->m_View;
            [native makeFirstResponder:window->m_View];
            [native center];
            bool restored_title_frame = false;
            if (!window->m_Placement && native.title.length)
            {
                if (params.m_Fullscreen)
                {
                    restored_title_frame = [native setFrameUsingName:native.title];
                }
                else
                {
                    [native setFrameAutosaveName:native.title];
                    [native setContentSize:rect.size];
                }
            }

            window->m_Delegate = [[DMWindowDelegate alloc] init];
            window->m_Delegate->handle = window;
            native.delegate = window->m_Delegate;
            const bool opengl = params.m_GraphicsApi == WINDOW_GRAPHICS_API_OPENGL || params.m_GraphicsApi == WINDOW_GRAPHICS_API_OPENGLES;
            if (!window->m_View || (opengl && !OpenGLCreateContexts(window)))
            {
                CloseWindow(window);
                return WINDOW_RESULT_WINDOW_OPEN_ERROR;
            }

            const bool restored_frame = RestoreWindowPlacement(window) || restored_title_frame;
            if (params.m_Fullscreen)
            {
                NSScreen* screen = restored_frame ? native.screen : nil;
                if (!screen)
                {
                    // AppKit can center the window on another display or leave it wider than the primary display.
                    screen = NSScreen.screens.firstObject;
                    NSRect area = screen.visibleFrame;
                    NSRect frame = native.frame;
                    if (screen && !NSContainsRect(area, frame))
                    {
                        frame.origin.x = floor(NSMidX(area) - NSWidth(frame) / 2);
                        frame.origin.y = floor(NSMidY(area) - NSHeight(frame) / 2);
                        [native setFrame:[native constrainFrameRect:frame toScreen:screen] display:NO];
                    }
                }

                SetBorderlessFullscreen(window, true, screen);
            }

            UpdateWindowMetrics(window, false);
            if (!params.m_Hidden && !ShowCocoaWindow(window))
            {
                // The focus listener may have closed or deleted the handle.
                return WINDOW_RESULT_OK;
            }

            window->m_Ready = true;
            return WINDOW_RESULT_OK;
        }
    }

    void SetWindowWillCloseCallback(HWindow window, WindowWillCloseCallback callback)
    {
        window->m_WillCloseCallback = callback;
    }

    void RequestClose(HWindow window)
    {
        NSWindow* native = window->m_Window;
        DMWindowDelegate* delegate = window->m_Delegate;
        // A modal dialog in the close callback can dispatch another Close or Quit.
        if (!delegate || native.delegate != delegate || delegate->inCloseRequest)
        {
            return;
        }

        // The callback can close, reopen or delete the handle. Only close the original window.
        [native retain];
        [delegate retain];
        delegate->inCloseRequest = YES;
        const WindowCreateParams& params = window->m_Params;
        if ((!params.m_CloseCallback || params.m_CloseCallback(params.m_CloseCallbackUserData)) && native.delegate == delegate)
        {
            CloseWindow(window);
        }

        delegate->inCloseRequest = NO;
        [native release];
        [delegate release];
    }

    void CloseWindow(HWindow window)
    {
        @autoreleasepool
        {
            if (!window->m_Window)
            {
                return;
            }

            UpdateWindowPlacement(window, true);
            DeleteWindowPlacement(window);
            window->m_Ready = false;
            window->m_Window.delegate = nil;
            window->m_WillCloseCallback.Run();
            UpdateCursorMode(window, false);
            DetachContentView(window->m_View);
            OpenGLDestroyContexts(window);
            [window->m_Window orderOut:nil];
            [window->m_Window close];
            [window->m_Delegate release];
            [window->m_View release];
            [window->m_Window release];
            // Input callbacks and the cumulative wheel position belong to the handle.
            WindowInputCallbacks callbacks = window->m_InputCallbacks;
            double scroll = window->m_Scroll;
            window->~dmWindow();
            new (window) dmWindow();
            window->m_InputCallbacks = callbacks;
            window->m_Scroll = scroll;
        }
    }

    void ShowWindow(HWindow window)
    {
        @autoreleasepool
        {
            ShowCocoaWindow(window);
        }
    }

    void HideWindow(HWindow window)
    {
        @autoreleasepool
        {
            [window->m_Window orderOut:nil];
        }
    }

    void IconifyWindow(HWindow window)
    {
        @autoreleasepool
        {
            [window->m_Window miniaturize:nil];
        }
    }

    static HWindow ReadyWindow(NSWindow* native)
    {
        DMWindowDelegate* delegate = (DMWindowDelegate*)native.delegate;
        return [delegate isKindOfClass:[DMWindowDelegate class]] && delegate->handle->m_Ready ? delegate->handle : 0;
    }

    void PollEvents(HWindow)
    {
        @autoreleasepool
        {
            if (![NSThread isMainThread])
            {
                dmLogError("AppKit events must be polled on the main thread.");
                return;
            }

            NSArray* windows = [NSApp windows];
            for (NSWindow* native in windows)
            {
                HWindow window = ReadyWindow(native);
                if (window)
                {
                    window->m_Focus.m_DispatchEnabled = true;
                }
            }

            DispatchPendingWindowFocus();

            {
                DM_MEMORY_SCOPE("Platform");
                DM_MEMORY_SCOPE("Events");
                NSEvent* event;
                while ((event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate distantPast] inMode:NSDefaultRunLoopMode dequeue:YES]))
                {
                    [NSApp sendEvent:event];
                }
            }

            for (NSWindow* native in windows)
            {
                HWindow window = ReadyWindow(native);
                if (window)
                {
                    UpdateWindowPlacement(window, false);
                    if (TakeWindowPlacementResize(window, window->m_ResizeCallbackCount))
                    {
                        NotifyWindowResize(window, window->m_Params, window->m_ResizeCallbackCount);
                    }
                }
            }
        }
    }

    void SetWindowTitle(HWindow window, const char* title)
    {
        @autoreleasepool
        {
            window->m_Window.title = [NSString stringWithUTF8String:title];
        }
    }

    void SetWindowSize(HWindow window, uint32_t width, uint32_t height)
    {
        @autoreleasepool
        {
            const uint32_t count = window->m_ResizeCallbackCount;
            NSWindow* native = [[window->m_Window retain] autorelease];
            DMWindowDelegate* delegate = [[window->m_Delegate retain] autorelease];
            WindowPlacementSizeRequested(window);
            [native setContentSize:NSMakeSize(width, height)];
            if (native.delegate != delegate)
            {
                return;
            }

            ClampWindowPlacement(window);
            if (native.delegate != delegate)
            {
                return;
            }

            UpdateWindowMetrics(window, true);
            if (native.delegate != delegate)
            {
                return;
            }

            if (window->m_Ready && window->m_ResizeCallbackCount == count)
            {
                NotifyWindowResize(window, window->m_Params, window->m_ResizeCallbackCount);
            }
        }
    }

    void SetWindowPosition(HWindow window, int32_t x, int32_t y)
    {
        @autoreleasepool
        {
            NSWindow* native = [[window->m_Window retain] autorelease];
            DMWindowDelegate* delegate = [[window->m_Delegate retain] autorelease];
            SetCocoaWindowPosition(window, x, y);
            if (native.delegate == delegate)
            {
                WindowPlacementChanged(window);
            }
        }
    }

    uint32_t GetWindowWidth(HWindow window)
    {
        return window->m_DrawableSize.width;
    }

    uint32_t GetWindowHeight(HWindow window)
    {
        return window->m_DrawableSize.height;
    }

    uint32_t GetWindowResizeGeneration(HWindow window)
    {
        return window->m_ResizeGeneration;
    }

    bool GetWindowClientSize(HWindow window, uint32_t* width, uint32_t* height)
    {
        if (!window->m_Ready)
        {
            return false;
        }

        *width = window->m_ClientSize.width;
        *height = window->m_ClientSize.height;
        return true;
    }

    bool IsWindowResizeSupported(HWindow window)
    {
        return window->m_Ready && !window->m_BorderlessFullscreen && !window->m_ChangingFullscreen &&
               !(window->m_Window.styleMask & NSWindowStyleMaskFullScreen);
    }

    float GetDisplayScaleFactor(HWindow window)
    {
        return window->m_Scale;
    }

    static CGDirectDisplayID DisplayId(NSScreen* screen)
    {
        return [screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
    }

    float GetDisplayDensity(HWindow window)
    {
        @autoreleasepool
        {
            NSScreen* screen = window->m_Window.screen ?: [NSScreen screens].firstObject;
            CGDirectDisplayID display = DisplayId(screen);
            CGFloat pixels = NSWidth(screen.frame) * screen.backingScaleFactor;
            return CalculateDisplayDensity(CGDisplayScreenSize(display).width, pixels);
        }
    }

    uint32_t GetWindowStateParam(HWindow window, WindowState state)
    {
        switch (state)
        {
            case WINDOW_STATE_OPENED:
            {
                return window->m_Ready;
            }
            case WINDOW_STATE_ACTIVE:
            {
                return window->m_Window.keyWindow;
            }
            case WINDOW_STATE_ICONIFIED:
            {
                return window->m_Window.miniaturized;
            }
            case WINDOW_STATE_HIGH_DPI:
            {
                return window->m_Params.m_HighDPI;
            }
            case WINDOW_STATE_SAMPLE_COUNT:
            {
                NSOpenGLContext* context = window->m_Context;
                if (!context)
                {
                    return window->m_Samples;
                }

                @autoreleasepool
                {
                    // Moving the window can switch OpenGL virtual screens after context creation.
                    GLint samples = 0;
                    [context.pixelFormat getValues:&samples forAttribute:NSOpenGLPFASamples forVirtualScreen:context.currentVirtualScreen];
                    return samples > 1 ? samples : 1;
                }
            }
            case WINDOW_STATE_FSAA_SAMPLES:
            {
                return window->m_Params.m_Samples;
            }
            case WINDOW_STATE_AUX_CONTEXT:
            {
                return window->m_AuxContext != nil || EGLHasAuxContext(window->m_EGL);
            }
            case WINDOW_STATE_REFRESH_RATE:
            {
                @autoreleasepool
                {
                    return window->m_Window.screen.maximumFramesPerSecond;
                }
            }
            default:
            {
                break;
            }
        }

        return window->m_EGL ? EGLGetConfigParam(window->m_EGL, state) : 0;
    }

    NativeWindowId GetNativeWindowId(HWindow window)
    {
        NativeWindowId id = {};
        if (window && window->m_Ready && window->m_Window.windowNumber > 0)
        {
            id.m_Type = NATIVE_WINDOW_TYPE_COCOA;
            id.m_Id = window->m_Window.windowNumber;
        }

        return id;
    }

    id GetOSXNSWindow(HWindow window)
    {
        return window->m_Window;
    }

    id GetOSXNSView(HWindow window)
    {
        return window->m_View;
    }

    id GetOSXNSOpenGLContext(HWindow window)
    {
        return window->m_Context;
    }

    bool GetSafeArea(HWindow window, WindowSafeArea* area)
    {
        *area = WindowSafeArea();
        area->m_Width = GetWindowWidth(window);
        area->m_Height = GetWindowHeight(window);
        return true;
    }

    uint32_t GetReservedAreas(HWindow, const WindowReservedArea** areas)
    {
        *areas = 0;
        return 0;
    }

    void GetReservedAreas(HWindow, dmArray<WindowReservedArea>& areas)
    {
        areas.SetSize(0);
    }

    uint32_t GetTouchData(HWindow, WindowTouchData*, uint32_t)
    {
        return 0;
    }

    bool GetAcceleration(HWindow, float*, float*, float*)
    {
        return false;
    }

    bool IsMouseLeftButtonFromTouch(HWindow)
    {
        return false;
    }

    bool IsMousePositionFromTouch(HWindow)
    {
        return false;
    }

    int32_t TriggerCloseCallback(HWindow window)
    {
        return window->m_Params.m_CloseCallback ? window->m_Params.m_CloseCallback(window->m_Params.m_CloseCallbackUserData) : 1;
    }

}

@implementation DMGameWindow
- (BOOL)canBecomeKeyWindow {
    return YES;
}

- (BOOL)canBecomeMainWindow {
    return YES;
}

- (void)toggleFullScreen:(id)sender
{
    HWindow window = dmPlatform::ReadyWindow(self);
    if (window && window->m_Params.m_Fullscreen)
    {
        if (!window->m_ChangingFullscreen)
        {
            dmPlatform::SetBorderlessFullscreen(window, !window->m_BorderlessFullscreen, self.screen ?: NSScreen.mainScreen);
        }

        return;
    }

    [super toggleFullScreen:sender];
}

- (BOOL)validateMenuItem:(NSMenuItem*)item
{
    HWindow window = dmPlatform::ReadyWindow(self);
    if (item.action == @selector(toggleFullScreen:) && window && window->m_Params.m_Fullscreen)
    {
        item.title = window->m_BorderlessFullscreen ? @"Exit Full Screen" : @"Enter Full Screen";
        return !window->m_ChangingFullscreen;
    }

    return [super validateMenuItem:item];
}

@end
