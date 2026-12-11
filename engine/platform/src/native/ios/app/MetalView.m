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

#include "MetalView.h"
#import "TextUtil.h"
#import "AppDelegate.h"
#import <QuartzCore/CAMetalLayer.h>

#include "internal.h"

// AppDelegate.m
extern Nativewin         g_Savewin;
extern UIWindow*        g_ApplicationWindow;
extern AppDelegate*     g_ApplicationDelegate;

static MetalView*        g_MetalView = 0;

static CGSize GetDrawableSize(MetalView* view)
{
    CGRect view_bounds = view.bounds;
    CGFloat scale_factor = view.contentScaleFactor;

    if (view_bounds.size.width <= 0.0f || view_bounds.size.height <= 0.0f)
    {
        view_bounds = g_ApplicationWindow.bounds;
        scale_factor = g_ApplicationWindow.screen.scale;
    }

    return CGSizeMake(view_bounds.size.width * scale_factor, view_bounds.size.height * scale_factor);
}

static void UpdateWindowSize(MetalView* view, BOOL notify)
{
    CGSize drawable_size = GetDrawableSize(view);
    const int width = (int)(drawable_size.width + 0.5f);
    const int height = (int)(drawable_size.height + 0.5f);

    if (width <= 0 || height <= 0)
    {
        return;
    }

    const BOOL changed = dmNativeWin.width != width || dmNativeWin.height != height;
    [view setWindowWidth:width];
    [view setWindowHeight:height];
    ((CAMetalLayer*)view.layer).drawableSize = drawable_size;
    dmNativeWin.width = width;
    dmNativeWin.height = height;

    if (notify && changed && dmNativeWin.windowSizeCallback && !view.refreshingSafeArea)
    {
        dmNativeWin.windowSizeCallback(width, height);
    }
}

@implementation MetalView

/** Returns a Metal-compatible layer. */
+(Class) layerClass {
    return [CAMetalLayer class];
}

+ (BaseView*)createView:(CGRect)bounds recreate:(BOOL)recreate
{
    CGFloat scaleFactor = g_ApplicationWindow.screen.scale;
    g_MetalView = [[[MetalView alloc] initWithFrame: bounds] autorelease];
    g_MetalView.contentScaleFactor = scaleFactor;
    g_MetalView.layer.contentsScale = scaleFactor;
    return g_MetalView;
}

// called from initWithFrame
- (void)setupView
{
}

- (void)layoutSubviews
{
    [super layoutSubviews];
    UpdateWindowSize(self, YES);
}

// called from dealloc
- (void)teardownView
{
}


- (void)swapBuffers
{
}

- (void)dealloc
{
    [super dealloc];
}

@end

void* dmNativeOSAcquireAuxContextVulkan()
{
    return 0;
}

void dmNativeOSUnacquireAuxContextVulkan(void* context)
{
}

int dmNativeOSQueryAuxContextVulkan()
{
    return 0;
}

int  dmNativeOSOpenWindowVulkan( int width, int height,
                              const Nativewndconfig *wndconfig,
                              const Nativefbconfig *fbconfig )
{
    UpdateWindowSize(g_MetalView, NO);

    dmNativeWin.portrait = height > width ? GL_TRUE : GL_FALSE;

    // The desired orientation might have changed when rebooting to a new game
    g_Savewin.portrait = dmNativeWin.portrait;

    dmNativeWin.pixelFormat = nil;
    dmNativeWin.delegate = g_ApplicationDelegate;

    dmNativeWin.view = g_MetalView;
    dmNativeWin.window = g_ApplicationWindow;
    dmNativeWin.iconified = !dmNativeOSIsSceneActive();

    // opengl
    dmNativeWin.context = nil;
    dmNativeWin.aux_context = nil;

	// no API
    dmNativeWin.clientAPI = NATIVE_NO_API;

    return GL_TRUE;
}
