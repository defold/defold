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

#ifndef DM_X11_CLIENT_H
#define DM_X11_CLIENT_H

#include <X11/XKBlib.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrandr.h>

#define DM_XLIB_FUNCTIONS(F) \
    F(XChangeProperty) \
    F(XChangeWindowAttributes) \
    F(XCheckIfEvent) \
    F(XCloseDisplay) \
    F(XCloseIM) \
    F(XConvertSelection) \
    F(XCreateBitmapFromData) \
    F(XCreateColormap) \
    F(XCreateFontCursor) \
    F(XCreateIC) \
    F(XCreatePixmapCursor) \
    F(XCreateSimpleWindow) \
    F(XCreateWindow) \
    F(XDefineCursor) \
    F(XDeleteProperty) \
    F(XDestroyIC) \
    F(XDestroyWindow) \
    F(XDisplayKeycodes) \
    F(XExtendedMaxRequestSize) \
    F(XFilterEvent) \
    F(XFlush) \
    F(XFree) \
    F(XFreeColormap) \
    F(XFreeCursor) \
    F(XFreePixmap) \
    F(XGetErrorText) \
    F(XGetICValues) \
    F(XGetKeyboardMapping) \
    F(XGetSelectionOwner) \
    F(XGetVisualInfo) \
    F(XGetWMNormalHints) \
    F(XGetWindowAttributes) \
    F(XGetWindowProperty) \
    F(XGrabPointer) \
    F(XIconifyWindow) \
    F(XInitThreads) \
    F(XInternAtom) \
    F(XInternAtoms) \
    F(XLookupString) \
    F(XMapWindow) \
    F(XMaxRequestSize) \
    F(XMoveWindow) \
    F(XNextEvent) \
    F(XOpenDisplay) \
    F(XOpenIM) \
    F(XPending) \
    F(XQueryKeymap) \
    F(XQueryPointer) \
    F(XRaiseWindow) \
    F(XRefreshKeyboardMapping) \
    F(XRegisterIMInstantiateCallback) \
    F(XResizeWindow) \
    F(XResourceManagerString) \
    F(XSelectInput) \
    F(XSendEvent) \
    F(XSetClassHint) \
    F(XSetErrorHandler) \
    F(XSetICFocus) \
    F(XSetIMValues) \
    F(XSetInputFocus) \
    F(XSetLocaleModifiers) \
    F(XSetSelectionOwner) \
    F(XSetTextProperty) \
    F(XSetWMClientMachine) \
    F(XSetWMIconName) \
    F(XSetWMName) \
    F(XSetWMNormalHints) \
    F(XSetWMProtocols) \
    F(XSupportsLocale) \
    F(XSync) \
    F(XTranslateCoordinates) \
    F(XUngrabPointer) \
    F(XUnmapWindow) \
    F(XUnregisterIMInstantiateCallback) \
    F(XUnsetICFocus) \
    F(XVisualIDFromVisual) \
    F(XWarpPointer) \
    F(XkbFreeKeyboard) \
    F(XkbGetMap) \
    F(XkbGetNames) \
    F(XkbQueryExtension) \
    F(XkbRefreshKeyboardMapping) \
    F(XkbSelectEvents) \
    F(XkbSetDetectableAutoRepeat) \
    F(XrmDestroyDatabase) \
    F(XrmGetResource) \
    F(XrmGetStringDatabase) \
    F(Xutf8LookupString) \
    F(Xutf8TextListToTextProperty)

namespace dmPlatform
{
    struct XlibFunctions
    {
#define DM_XLIB_FIELD(name) decltype(&::name) name;
        DM_XLIB_FUNCTIONS(DM_XLIB_FIELD)
#undef DM_XLIB_FIELD
        unsigned (*KeySymToUcs4)(KeySym);
        Cursor (*XcursorLibraryLoadCursor)(Display*, const char*);
    };

    extern XlibFunctions g_Xlib;
    int X11ModeRefreshRate(const XRRModeInfo& mode);
}

#endif
