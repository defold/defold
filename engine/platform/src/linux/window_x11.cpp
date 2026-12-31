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
#include "window_linux.h"
#include "x11_client.h"

#include <X11/Xatom.h>
#include <X11/Xproto.h>
#include <X11/cursorfont.h>
#include <dlfcn.h>
#include <dlib/atomic.h>
#include <dlib/dstrings.h>
#include <dlib/hash.h>
#include <dlib/math.h>
#include <cmath>
#include <dlib/array.h>
#include <jc/ringbuffer.h>
#include <limits.h>
#include <netdb.h>
#include <unistd.h>
#include <poll.h>
#include <pthread.h>
#include <locale.h>
#include <dlib/time.h>

struct X11ResizeRequest
{
    unsigned long m_Serial;
    int           m_Width;
    int           m_Height;
    uint32_t      m_Count;
};

enum XdndAtom
{
    XDND_AWARE, XDND_ENTER, XDND_POSITION, XDND_STATUS, XDND_LEAVE, XDND_DROP, XDND_FINISHED,
    XDND_SELECTION, XDND_TYPE_LIST, XDND_ACTION_COPY, XDND_URI_LIST, XDND_ATOM_COUNT
};

struct X11Drag
{
    Window m_Source;
    int    m_Version;
    bool   m_AcceptUris;
    bool   m_Pending;
    Time   m_Time;
};

struct X11KeyPress
{
    uint32_t m_Timestamp;
    uint64_t m_ExpiresAt;
};

struct X11Connection
{
    Display* m_Display;
    uint32_t m_References;
    uint32_t m_EGLUsers;
    bool     m_Polling;
};

struct LinuxX11
{
    X11Connection* m_Connection;

    Colormap      m_ColorMap;
    XIM           m_IM;
    XIC           m_IC;
    bool          m_IMRegistered;
    Cursor        m_Blank;
    Cursor        m_Hand;
    int           m_RandREventBase;
    int           m_XkbEventBase;
    int16_t       m_KeyCodes[256];
    X11KeyPress   m_LastKeyPress[256];
    int           m_LastCursorX;
    int           m_LastCursorY;
    int           m_RestoreCursorX;
    int           m_RestoreCursorY;
    int           m_WarpX;
    int           m_WarpY;
    unsigned long m_GrabSerial;
    unsigned long m_WarpSerial;
    unsigned long m_ConfigureSerial;
    unsigned long m_SizeReadSerial;
    uint64_t      m_LayoutHash;
    int           m_RequestX;
    int           m_RequestY;
    int           m_LastResizeWidth;
    int           m_LastResizeHeight;
    bool          m_RequestIsSize;
    bool          m_ClampAfterResize;
    bool          m_ClientMachinePending;
    bool          m_MetricsDirty;
    bool          m_LayoutDirty;
    Atom          m_Delete;
    Atom          m_Ping;
    Atom          m_Protocols;
    Atom          m_State;
    Atom          m_Clipboard;
    Atom          m_Targets;
    Atom          m_Utf8;
    Atom          m_ClipboardManager;
    Atom          m_SaveTargets;
    Atom          m_Multiple;
    Atom          m_AtomPair;
    Window        m_ClipboardWindow;
    Atom          m_Xdnd[XDND_ATOM_COUNT];
    X11Drag       m_Drag;
    Atom          m_WmState;
    Atom          m_HiddenAtom;
    Atom          m_MaxVert;
    Atom          m_MaxHorz;
    Atom          m_WorkArea;
    Atom          m_CurrentDesktop;
    dmArray<char> m_Text;

    jc::RingBuffer<X11ResizeRequest> m_ResizeRequests;
    jc::RingBuffer<unsigned long>    m_AppliedResizeSerials;
};

namespace dmPlatform
{
    XlibFunctions g_Xlib;

    static bool LoadXlib()
    {
        void* library = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
        if (!library)
        {
            return false;
        }

        XlibFunctions functions = {};
        bool complete = true;
#define LOAD(name) \
        functions.name = (decltype(functions.name))dlsym(library, #name); \
        complete &= functions.name != 0;
        DM_XLIB_FUNCTIONS(LOAD)
#undef LOAD
        if (!complete)
        {
            dlclose(library);
            return false;
        }

        // Older Xlib versions may omit the legacy keysym-to-Unicode table.
        functions.KeySymToUcs4 = (decltype(functions.KeySymToUcs4))dlsym(library, "KeySymToUcs4");
        void* xcursor = dlopen("libXcursor.so.1", RTLD_NOW | RTLD_LOCAL);
        if (xcursor)
        {
            functions.XcursorLibraryLoadCursor = (decltype(functions.XcursorLibraryLoadCursor))dlsym(xcursor, "XcursorLibraryLoadCursor");
            if (!functions.XcursorLibraryLoadCursor)
            {
                dlclose(xcursor);
            }
        }

        functions.XInitThreads();
        g_Xlib = functions;
        return true;
    }

#define RANDR_FUNCTIONS(F) \
    F(QueryExtension) \
    F(QueryVersion) \
    F(SelectInput) \
    F(UpdateConfiguration) \
    F(GetScreenResourcesCurrent) \
    F(FreeScreenResources) \
    F(GetOutputPrimary) \
    F(GetOutputInfo) \
    F(FreeOutputInfo) \
    F(GetCrtcInfo) \
    F(FreeCrtcInfo)

    struct RandRFunctions
    {
#define FIELD(name) __typeof__(&XRR##name) name;
        RANDR_FUNCTIONS(FIELD)
#undef FIELD
    };
    static RandRFunctions g_RandR;

    static bool LoadRandR()
    {
        void* library = dlopen("libXrandr.so.2", RTLD_NOW | RTLD_LOCAL);
        if (!library)
        {
            return false;
        }

        RandRFunctions functions;
        bool complete = true;
#define LOAD(name) \
        functions.name = (__typeof__(functions.name))dlsym(library, "XRR" #name); \
        complete &= functions.name != 0;
        RANDR_FUNCTIONS(LOAD)
#undef LOAD
#undef RANDR_FUNCTIONS
        if (!complete)
        {
            dlclose(library);
            return false;
        }

        // Xlib keeps RandR callbacks on each display. Keep their library loaded across windows.
        g_RandR = functions;
        return true;
    }

    // Xlib uses a process-wide handler for asynchronous errors, including a drag source exiting during a reply.
    static pthread_mutex_t g_XErrorLock = PTHREAD_MUTEX_INITIALIZER;
    static Display* g_TrappedDisplay;
    static int* g_TrappedError;
    static int (*g_PreviousError)(Display*, XErrorEvent*);
    static int TrapXError(Display* display, XErrorEvent* event)
    {
        if (display != g_TrappedDisplay)
        {
            return g_PreviousError(display, event);
        }

        if (!*g_TrappedError)
        {
            *g_TrappedError = event->error_code;
        }

        return 0;
    }

    void X11BeginErrorTrap(Display* d, int* error)
    {
        pthread_mutex_lock(&g_XErrorLock);
        g_Xlib.XSync(d, False);
        g_TrappedDisplay = d;
        *error = 0;
        g_TrappedError = error;
        g_PreviousError = g_Xlib.XSetErrorHandler(TrapXError);
    }

    void X11EndErrorTrap(Display* d)
    {
        g_Xlib.XSync(d, False);
        g_Xlib.XSetErrorHandler(g_PreviousError);
        g_TrappedDisplay = 0;
        g_TrappedError = 0;
        pthread_mutex_unlock(&g_XErrorLock);
    }

    static Atom AtomFor(HWindow w, const char* name)
    {
        return g_Xlib.XInternAtom(w->m_Display, name, False);
    }

    static Window Root(HWindow w)
    {
        return DefaultRootWindow(w->m_Display);
    }

    static bool ReadProperty(HWindow w, Window owner, Atom atom, Atom type, long limit, dmArray<unsigned long>& result)
    {
        Atom actual;
        int format;
        unsigned long length, left;
        unsigned char* data = 0;
        result.SetSize(0);
        bool valid = g_Xlib.XGetWindowProperty(w->m_Display, owner, atom, 0, limit, False, type, &actual, &format, &length, &left, &data) == Success &&
                     data && actual == type && format == 32;
        if (valid)
        {
            result.EnsureSize(length);
            if (length)
            {
                memcpy(result.Begin(), data, length * sizeof(unsigned long));
            }
        }

        g_Xlib.XFree(data);
        return valid && !left;
    }

    static void RequestActivation(HWindow w, Atom active)
    {
        XEvent event = {};
        event.xclient.type = ClientMessage;
        event.xclient.window = w->m_Xid;
        event.xclient.message_type = active;
        event.xclient.format = 32;
        event.xclient.data.l[0] = 1; // Application request
        event.xclient.data.l[1] = CurrentTime;
        g_Xlib.XSendEvent(w->m_Display, Root(w), False, SubstructureRedirectMask | SubstructureNotifyMask, &event);
    }

    static float Scale(HWindow w)
    {
        char* resources = g_Xlib.XResourceManagerString(w->m_Display);
        XrmDatabase db = resources ? g_Xlib.XrmGetStringDatabase(resources) : 0;
        float scale = 1.0f;
        XrmValue value;
        char* type;
        if (db && g_Xlib.XrmGetResource(db, "Xft.dpi", "Xft.Dpi", &type, &value) && value.addr)
        {
            float dpi = strtof(value.addr, 0);
            if (dpi >= 24 && dpi <= 1536)
            {
                scale = dpi / 96.0f;
            }
        }

        if (db)
        {
            g_Xlib.XrmDestroyDatabase(db);
        }

        return scale;
    }

    int X11ModeRefreshRate(const XRRModeInfo& mode)
    {
        if (!mode.hTotal || !mode.vTotal)
        {
            return 0;
        }

        const unsigned fields_per_frame = (mode.modeFlags & RR_Interlace) ? 2 : 1;
        const unsigned scans_per_line = (mode.modeFlags & RR_DoubleScan) ? 2 : 1;
        return (int)lround((double)mode.dotClock * fields_per_frame / mode.hTotal / mode.vTotal / scans_per_line);
    }

    struct Output
    {
        WindowPlacement::Monitor m_Monitor;
        WindowPlacement::Rect    m_Bounds;
        int                      m_MM;
        int                      m_Refresh;
        bool                     m_Primary;
    };
    static void Outputs(HWindow w, dmArray<Output>& outputs)
    {
        Display* display = w->m_Display;
        Window root = Root(w);
        float scale = Scale(w);
        XRRScreenResources* resources = w->m_X11->m_RandREventBase ? g_RandR.GetScreenResourcesCurrent(display, root) : 0;
        outputs.SetCapacity(resources ? resources->noutput + 1 : 1);
        if (resources)
        {
            RROutput primary = g_RandR.GetOutputPrimary(display, root);
            for (int i = 0; i < resources->noutput; ++i)
            {
                RROutput handle = resources->outputs[i];
                XRROutputInfo* info = g_RandR.GetOutputInfo(display, resources, handle);
                XRRCrtcInfo* crtc = info && info->connection == RR_Connected && info->crtc ? g_RandR.GetCrtcInfo(display, resources, info->crtc) : 0;
                if (crtc && crtc->width && crtc->height)
                {
                    Output o = {};
                    o.m_Bounds = { crtc->x, crtc->y, (int)crtc->width, (int)crtc->height };
                    o.m_Monitor.m_NameHash = dmHashBuffer64(info->name, info->nameLen);
                    o.m_Primary = handle == primary;
                    o.m_MM = crtc->rotation & (RR_Rotate_90 | RR_Rotate_270) ? info->mm_height : info->mm_width;
                    for (int m = 0; m < resources->nmode; ++m)
                    {
                        const XRRModeInfo& mode = resources->modes[m];
                        if (mode.id == crtc->mode)
                        {
                            o.m_Refresh = X11ModeRefreshRate(mode);
                            break;
                        }
                    }

                    outputs.Push(o);
                    if (o.m_Primary)
                    {
                        outputs[outputs.Size() - 1] = outputs[0];
                        outputs[0] = o;
                    }
                }

                if (crtc)
                {
                    g_RandR.FreeCrtcInfo(crtc);
                }

                if (info)
                {
                    g_RandR.FreeOutputInfo(info);
                }
            }

            g_RandR.FreeScreenResources(resources);
        }

        if (outputs.Empty())
        {
            Output o = {};
            int screen = DefaultScreen(display);
            o.m_Bounds = { 0, 0, DisplayWidth(display, screen), DisplayHeight(display, screen) };
            o.m_MM = DisplayWidthMM(display, screen);
            o.m_Monitor.m_NameHash = dmHashString64("Display");
            outputs.Push(o);
        }

        dmArray<unsigned long> areas;
        ReadProperty(w, root, w->m_X11->m_WorkArea, XA_CARDINAL, 4096, areas);
        dmArray<unsigned long> desktop;
        ReadProperty(w, root, w->m_X11->m_CurrentDesktop, XA_CARDINAL, 1, desktop);
        size_t index = desktop.Empty() ? 0 : desktop[0];
        for (uint32_t i = 0; i < outputs.Size(); ++i)
        {
            Output& o = outputs[i];
            WindowPlacement::Rect area = o.m_Bounds;
            if (index < areas.Size() / 4)
            {
                const unsigned long* work = &areas[index * 4];
                int x = dmMath::Max(area.m_X, (int)work[0]), y = dmMath::Max(area.m_Y, (int)work[1]);
                int right = dmMath::Min(area.m_X + area.m_Width, (int)(work[0] + work[2]));
                int bottom = dmMath::Min(area.m_Y + area.m_Height, (int)(work[1] + work[3]));
                if (right > x && bottom > y)
                {
                    area = { x, y, right - x, bottom - y };
                }
            }

            o.m_Monitor.m_WorkArea = area;
            o.m_Monitor.m_ScaleX = o.m_Monitor.m_ScaleY = scale;
        }
    }

    void X11Monitors(HWindow w, dmArray<WindowPlacement::Monitor>& monitors)
    {
        dmArray<Output> outputs;
        Outputs(w, outputs);
        monitors.SetCapacity(outputs.Size());
        for (uint32_t i = 0; i < outputs.Size(); ++i)
        {
            const Output& o = outputs[i];
            monitors.Push(o.m_Monitor);
        }
    }

    void X11FrameExtents(HWindow w, int* left, int* top, int* right, int* bottom)
    {
        dmArray<unsigned long> frame;
        ReadProperty(w, w->m_Xid, AtomFor(w, "_NET_FRAME_EXTENTS"), XA_CARDINAL, 4, frame);
        if (frame.Size() == 4)
        {
            *left = frame[0];
            *right = frame[1];
            *top = frame[2];
            *bottom = frame[3];
        }
    }

    void X11GetPosition(HWindow w, int* x, int* y)
    {
        Window child;
        g_Xlib.XTranslateCoordinates(w->m_Display, w->m_Xid, Root(w), 0, 0, x, y, &child);
    }

    static bool WaitForMap(HWindow w)
    {
        uint64_t end = dmTime::GetMonotonicTime() + 250000;
        XWindowAttributes attrs;
        while (g_Xlib.XGetWindowAttributes(w->m_Display, w->m_Xid, &attrs))
        {
            if (attrs.map_state == IsViewable)
            {
                return true;
            }

            uint64_t now = dmTime::GetMonotonicTime();
            if (now >= end)
            {
                break;
            }

            pollfd descriptor = { ConnectionNumber(w->m_Display), POLLIN, 0 };
            poll(&descriptor, 1, dmMath::Min(10, (int)((end - now) / 1000) + 1));
        }

        return false;
    }

    static void RecordGeometryRequest(HWindow w, bool size, int x, int y)
    {
        if (w->m_Placement && w->m_Shown)
        {
            LinuxX11* state = w->m_X11;
            state->m_ConfigureSerial = NextRequest(w->m_Display);
            state->m_RequestIsSize = size;
            state->m_RequestX = x;
            state->m_RequestY = y;
            state->m_ClampAfterResize |= size;
        }
    }

    struct ConfigureQuery
    {
        Window        m_Window;
        unsigned long m_Serial;
        bool          m_Found;
    };

    static Bool ObserveConfigure(Display*, XEvent* event, XPointer data)
    {
        ConfigureQuery* query = (ConfigureQuery*)data;
        if (event->type == ConfigureNotify && event->xconfigure.window == query->m_Window &&
            event->xconfigure.serial >= query->m_Serial)
        {
            query->m_Found = true;
        }

        // Leave the event in order for normal input and resize callback dispatch.
        return False;
    }

    static bool HasQueuedConfigure(HWindow w, unsigned long serial)
    {
        ConfigureQuery query = { w->m_Xid, serial, false };
        XEvent unused;
        g_Xlib.XCheckIfEvent(w->m_Display, &unused, ObserveConfigure, reinterpret_cast<XPointer>(&query));
        return query.m_Found;
    }

    struct ResizeReplyQuery
    {
        HWindow       m_Window;
        unsigned long m_ReadSerial;
        uint32_t      m_Next;
        int           m_Width;
        int           m_Height;
    };

    static bool IsResizeReply(const X11ResizeRequest& request, unsigned long serial, bool changed, bool synthetic)
    {
        // A manager that declines a resize sends a synthetic ConfigureNotify with the retained size.
        return serial >= request.m_Serial && (changed || synthetic);
    }

    // Count the replies Poll will dispatch, leaving all events in their original order.
    static Bool ObserveResizeReply(Display*, XEvent* event, XPointer data)
    {
        ResizeReplyQuery* query = (ResizeReplyQuery*)data;
        HWindow w = query->m_Window;
        const XConfigureEvent& e = event->xconfigure;
        if (event->type == ConfigureNotify && e.event == w->m_Xid && e.window == w->m_Xid &&
            e.serial >= w->m_X11->m_SizeReadSerial && e.serial < query->m_ReadSerial)
        {
            const jc::RingBuffer<X11ResizeRequest>& requests = w->m_X11->m_ResizeRequests;
            const bool changed = e.width != query->m_Width || e.height != query->m_Height;
            if (query->m_Next < requests.Size() && IsResizeReply(requests[query->m_Next], e.serial, changed, e.send_event))
            {
                ++query->m_Next;
            }

            query->m_Width = e.width;
            query->m_Height = e.height;
        }

        return False;
    }

    static void CompleteGeometryRequest(HWindow w)
    {
        LinuxX11* state = w->m_X11;
        state->m_ConfigureSerial = 0;
        if (state->m_ClampAfterResize)
        {
            state->m_ClampAfterResize = false;
            ClampWindowPlacement(w);
        }
    }

    static bool ReadDrawableSize(HWindow w)
    {
        XWindowAttributes attrs;
        if (g_Xlib.XGetWindowAttributes(w->m_Display, w->m_Xid, &attrs))
        {
            // Keep the last dispatched size until ConfigureNotify acknowledges each request.
            LinuxSetDrawableSize(w, attrs.width, attrs.height);
            return true;
        }

        return false;
    }

    void X11FlushPlacement(HWindow w)
    {
        LinuxX11* state = w->m_X11;
        ReadDrawableSize(w);
        if (!state->m_ConfigureSerial)
        {
            return;
        }

        // Only a forced placement save (for instance, on close) needs to wait for
        // the WM. A ConfigureNotify with a constrained size or position is final.
        int x, y;
        if (state->m_RequestIsSize)
        {
            x = w->m_PixelWidth;
            y = w->m_PixelHeight;
        }
        else
        {
            X11GetPosition(w, &x, &y);
        }

        if (x != state->m_RequestX || y != state->m_RequestY)
        {
            uint64_t end = dmTime::GetMonotonicTime() + 250000;
            for (;;)
            {
                if (HasQueuedConfigure(w, state->m_ConfigureSerial))
                {
                    state->m_ConfigureSerial = 0;
                }

                uint64_t now = dmTime::GetMonotonicTime();
                if (!state->m_ConfigureSerial || now >= end)
                {
                    break;
                }

                pollfd fd = { ConnectionNumber(w->m_Display), POLLIN, 0 };
                poll(&fd, 1, (int)((end - now) / 1000) + 1);
            }

            ReadDrawableSize(w);
        }

        CompleteGeometryRequest(w);
        if (state->m_ConfigureSerial)
        {
            // Clamping a resized window can issue one final move before saving.
            X11FlushPlacement(w);
        }
    }

    void X11SetPosition(HWindow w, int x, int y)
    {
        if (!w->m_Shown)
        {
            XSizeHints hints = {};
            long supplied;
            g_Xlib.XGetWMNormalHints(w->m_Display, w->m_Xid, &hints, &supplied);
            hints.flags |= PPosition;
            hints.x = x;
            hints.y = y;
            g_Xlib.XSetWMNormalHints(w->m_Display, w->m_Xid, &hints);
        }

        RecordGeometryRequest(w, false, x, y);
        g_Xlib.XMoveWindow(w->m_Display, w->m_Xid, x, y);
        g_Xlib.XFlush(w->m_Display);
        WindowPlacementChanged(w);
    }

    static void ReportSize(HWindow w, int width, int height, unsigned long serial, bool synthetic)
    {
        jc::RingBuffer<X11ResizeRequest>& requests = w->m_X11->m_ResizeRequests;
        bool changed = width != w->m_Width || height != w->m_Height;
        uint32_t acknowledgements = 0;
        if (!requests.Empty() && IsResizeReply(requests[0], serial, changed, synthetic))
        {
            acknowledgements = requests.Pop().m_Count;
            if (changed)
            {
                --acknowledgements; // LinuxUpdateSize reports the size change itself.
            }
        }

        const uint32_t generation = w->m_OpenGeneration;
        LinuxUpdateSize(w, width, height, w->m_Scale);
        for (uint32_t i = 0; i < acknowledgements; ++i)
        {
            if (!w->m_Open || w->m_DeletePending || w->m_OpenGeneration != generation)
            {
                break;
            }

            NotifyWindowResize(w, w->m_Params, w->m_ResizeCallbackCount);
        }
    }

    static void DispatchAppliedResizes(HWindow w, unsigned long serial)
    {
        jc::RingBuffer<unsigned long>& applied = w->m_X11->m_AppliedResizeSerials;
        while (!applied.Empty() && applied[0] <= serial && !w->m_DeletePending)
        {
            applied.Pop();
            // A subsequent request may already have updated the drawable size exposed to queries.
            LinuxSetDrawableSize(w, w->m_Width, w->m_Height);
            NotifyWindowResize(w, w->m_Params, w->m_ResizeCallbackCount);
        }
    }

    static void DisplayChanged(HWindow w, bool check_layout)
    {
        dmArray<Output> outputs;
        Outputs(w, outputs);
        if (check_layout && w->m_Placement)
        {
            uint64_t hash = outputs.Size();
            for (uint32_t i = 0; i < outputs.Size(); ++i)
            {
                const Output& o = outputs[i];
                // Only geometry and output identity affect placement. RandR may enumerate outputs in a different order.
                struct Geometry
                {
                    uint64_t              m_Name;
                    uint64_t              m_Primary;
                    WindowPlacement::Rect m_Bounds, m_WorkArea;
                } geometry = { o.m_Monitor.m_NameHash, o.m_Primary, o.m_Bounds, o.m_Monitor.m_WorkArea };
                hash += dmHashBufferNoReverse64(&geometry, sizeof(geometry));
            }

            if (w->m_Open && w->m_X11->m_LayoutHash != hash)
            {
                WindowPlacementMonitorsChanged(w);
            }

            w->m_X11->m_LayoutHash = hash;
        }

        int x, y;
        X11GetPosition(w, &x, &y);
        const Output* best = &outputs[0];
        int64_t overlap = 0;
        for (uint32_t i = 0; i < outputs.Size(); ++i)
        {
            const Output& o = outputs[i];
            const WindowPlacement::Rect& r = o.m_Bounds;
            int width = dmMath::Min(x + w->m_Width, r.m_X + r.m_Width) - dmMath::Max(x, r.m_X);
            int height = dmMath::Min(y + w->m_Height, r.m_Y + r.m_Height) - dmMath::Max(y, r.m_Y);
            if (width > 0 && height > 0 && (int64_t)width * height > overlap)
            {
                overlap = (int64_t)width * height;
                best = &o;
            }
        }

        float scale = best->m_Monitor.m_ScaleX;
        w->m_Density = CalculateDisplayDensity(best->m_MM, best->m_Bounds.m_Width * scale);
        w->m_RefreshRate = best->m_Refresh;
        LinuxUpdateSize(w, w->m_Width, w->m_Height, scale);
    }

    // The resolver only writes process-owned data. Each live window publishes the result on its event thread.
    static pthread_once_t g_ClientHostnameOnce = PTHREAD_ONCE_INIT;
    static char g_ClientHostname[HOST_NAME_MAX + 1];
    static char g_CanonicalHostname[NI_MAXHOST];
    static int32_atomic_t g_ClientHostnameResolved;

    static void* ResolveClientHostname(void*)
    {
        addrinfo hints = {};
        hints.ai_flags = AI_CANONNAME;
        addrinfo* address = 0;
        if (getaddrinfo(g_ClientHostname, 0, &hints, &address) == 0)
        {
            if (address->ai_canonname && strchr(address->ai_canonname, '.'))
            {
                dmStrlCpy(g_CanonicalHostname, address->ai_canonname, sizeof(g_CanonicalHostname));
            }

            freeaddrinfo(address);
        }

        dmAtomicStoreRelease32(&g_ClientHostnameResolved, 1);
        return 0;
    }

    static void InitClientHostname()
    {
        if (gethostname(g_ClientHostname, sizeof(g_ClientHostname)) != 0)
        {
            g_ClientHostname[0] = 0;
        }
        else if (g_ClientHostname[0] && !strchr(g_ClientHostname, '.'))
        {
            pthread_t thread;
            if (pthread_create(&thread, 0, ResolveClientHostname, 0) == 0)
            {
                pthread_detach(thread);
                return;
            }
        }

        dmAtomicStoreRelease32(&g_ClientHostnameResolved, 1);
    }

    static void SetClientMachine(HWindow w, const char* name)
    {
        XTextProperty machine = { (unsigned char*)name, XA_STRING, 8, strlen(name) };
        g_Xlib.XSetWMClientMachine(w->m_Display, w->m_Xid, &machine);
    }

    static void SetClientIdentity(HWindow w)
    {
        pthread_once(&g_ClientHostnameOnce, InitClientHostname);
        if (!g_ClientHostname[0])
        {
            return;
        }

        w->m_X11->m_ClientMachinePending = !dmAtomicLoadAcquire32(&g_ClientHostnameResolved);
        SetClientMachine(w, !w->m_X11->m_ClientMachinePending && g_CanonicalHostname[0] ? g_CanonicalHostname : g_ClientHostname);
        unsigned long pid = getpid();
        g_Xlib.XChangeProperty(w->m_Display, w->m_Xid, AtomFor(w, "_NET_WM_PID"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&pid, 1);
    }

    static void Title(HWindow w, const char* title)
    {
        if (!title)
        {
            title = "";
        }

        XTextProperty utf8 = { (unsigned char*)title, w->m_X11->m_Utf8, 8, strlen(title) };
        XTextProperty legacy = {};
        char* text = (char*)title;
        int result = g_Xlib.Xutf8TextListToTextProperty(w->m_Display, &text, 1, XStdICCTextStyle, &legacy);
        XTextProperty* name = result == Success ? &legacy : &utf8;
        g_Xlib.XSetWMName(w->m_Display, w->m_Xid, name);
        g_Xlib.XSetWMIconName(w->m_Display, w->m_Xid, name);
        if (legacy.value)
        {
            g_Xlib.XFree(legacy.value);
        }

        g_Xlib.XSetTextProperty(w->m_Display, w->m_Xid, &utf8, AtomFor(w, "_NET_WM_NAME"));
        g_Xlib.XSetTextProperty(w->m_Display, w->m_Xid, &utf8, AtomFor(w, "_NET_WM_ICON_NAME"));
        g_Xlib.XFlush(w->m_Display);
    }

    bool X11QueryPointer(HWindow w, int* x, int* y)
    {
        Window root, child;
        int root_x, root_y;
        unsigned int mask;
        return g_Xlib.XQueryPointer(w->m_Display, w->m_Xid, &root, &child, &root_x, &root_y, x, y, &mask);
    }

    static void WarpCursor(HWindow w, int cursor_x, int cursor_y)
    {
        LinuxX11* x = w->m_X11;
        x->m_WarpX = cursor_x;
        x->m_WarpY = cursor_y;
        x->m_WarpSerial = NextRequest(w->m_Display);
        g_Xlib.XWarpPointer(w->m_Display, None, w->m_Xid, 0, 0, 0, 0, cursor_x, cursor_y);
    }

    static void ReleaseCursor(HWindow w)
    {
        LinuxX11* x = w->m_X11;
        g_Xlib.XUngrabPointer(w->m_Display, CurrentTime);
        // A restore outside the window may send no motion event. Its serial still marks the end of grabbed input.
        WarpCursor(w, x->m_RestoreCursorX, x->m_RestoreCursorY);
        x->m_GrabSerial = 0;
        if (!w->m_Locked)
        {
            w->m_MouseX = x->m_RestoreCursorX;
            w->m_MouseY = x->m_RestoreCursorY;
        }
    }

    static void CursorMode(HWindow w)
    {
        LinuxX11* x = w->m_X11;
        if (!w->m_Xid)
        {
            return;
        }

        bool grab = w->m_Focused && w->m_Locked;
        if (grab && !x->m_GrabSerial)
        {
            X11QueryPointer(w, &x->m_RestoreCursorX, &x->m_RestoreCursorY);
            if (g_Xlib.XGrabPointer(w->m_Display, w->m_Xid, True, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                                    GrabModeAsync, GrabModeAsync, w->m_Xid, x->m_Blank, CurrentTime) == GrabSuccess)
            {
                WarpCursor(w, w->m_Width / 2, w->m_Height / 2);
                // Ignore motion from before capture, including any warp caused by confinement.
                x->m_GrabSerial = x->m_WarpSerial;
            }
        }
        else if (!grab && x->m_GrabSerial)
        {
            ReleaseCursor(w);
        }

        // None makes the normal cursor inherit the parent's current cursor.
        Cursor cursor = w->m_LinkCursor ? x->m_Hand : None;
        g_Xlib.XDefineCursor(w->m_Display, w->m_Xid, grab ? x->m_Blank : cursor);
        g_Xlib.XFlush(w->m_Display);
    }

    static const long XDND_VERSION = 5;

    static void RegisterFileDrops(HWindow w)
    {
        Atom* atoms = w->m_X11->m_Xdnd;
        if (!atoms[XDND_AWARE])
        {
            const char* names[XDND_ATOM_COUNT] = { "XdndAware", "XdndEnter", "XdndPosition", "XdndStatus", "XdndLeave", "XdndDrop", "XdndFinished",
                                                   "XdndSelection", "XdndTypeList", "XdndActionCopy", "text/uri-list" };
            g_Xlib.XInternAtoms(w->m_Display, (char**)names, XDND_ATOM_COUNT, False, atoms);
        }

        g_Xlib.XChangeProperty(w->m_Display, w->m_Xid, atoms[XDND_AWARE], XA_ATOM, 32, PropModeReplace, (const unsigned char*)&XDND_VERSION, 1);
    }

    static void DropReply(HWindow w, XdndAtom message, bool accepted)
    {
        LinuxX11* x = w->m_X11;
        XEvent reply = {};
        reply.xclient.type = ClientMessage;
        reply.xclient.format = 32;
        reply.xclient.window = x->m_Drag.m_Source;
        reply.xclient.message_type = x->m_Xdnd[message];
        reply.xclient.data.l[0] = w->m_Xid;
        reply.xclient.data.l[1] = accepted;
        if (accepted && x->m_Drag.m_Version >= 2)
        {
            reply.xclient.data.l[message == XDND_STATUS ? 4 : 2] = x->m_Xdnd[XDND_ACTION_COPY];
        }

        int error;
        X11BeginErrorTrap(w->m_Display, &error);
        g_Xlib.XSendEvent(w->m_Display, reply.xclient.window, False, NoEventMask, &reply);
        X11EndErrorTrap(w->m_Display);
        if (error)
        {
            x->m_Drag.m_Source = None;
        }
    }

    static void FinishDrop(HWindow w, bool accepted)
    {
        X11Drag& drag = w->m_X11->m_Drag;
        if (drag.m_Version >= 2)
        {
            DropReply(w, XDND_FINISHED, accepted);
        }

        drag.m_Source = None;
    }

    static bool OffersFileUris(HWindow w, const XClientMessageEvent& event)
    {
        Atom* atoms = w->m_X11->m_Xdnd;
        Atom uri = atoms[XDND_URI_LIST];
        if (!(event.data.l[1] & 1))
        {
            return (Atom)event.data.l[2] == uri || (Atom)event.data.l[3] == uri || (Atom)event.data.l[4] == uri;
        }

        // Offers with more than three types keep the whole list on the source window.
        dmArray<Atom> types;
        int error;
        X11BeginErrorTrap(w->m_Display, &error);
        bool valid = ReadProperty(w, event.data.l[0], atoms[XDND_TYPE_LIST], XA_ATOM, g_Xlib.XMaxRequestSize(w->m_Display), types);
        X11EndErrorTrap(w->m_Display);
        if (valid && !error)
        {
            for (unsigned i = 0; i < types.Size(); ++i)
            {
                if (types[i] == uri)
                {
                    return true;
                }
            }
        }

        return false;
    }

    static void HandleDropMessage(HWindow w, const XClientMessageEvent& event)
    {
        Atom* atoms = w->m_X11->m_Xdnd;
        X11Drag& drag = w->m_X11->m_Drag;
        Window source = event.data.l[0];
        if (event.format != 32 || !source)
        {
            return;
        }

        if (event.message_type == atoms[XDND_ENTER])
        {
            drag.m_Version = ((uint32_t)event.data.l[1]) >> 24;
            drag.m_Source = drag.m_Version <= XDND_VERSION ? source : None;
            drag.m_Pending = false;
            drag.m_AcceptUris = drag.m_Source && OffersFileUris(w, event);
            return;
        }

        if (source != drag.m_Source)
        {
            return;
        }

        if (event.message_type == atoms[XDND_POSITION])
        {
            int x, y;
            Window child;
            uint32_t point = (uint32_t)event.data.l[2];
            if (g_Xlib.XTranslateCoordinates(w->m_Display, Root(w), w->m_Xid, (int16_t)(point >> 16), (int16_t)point, &x, &y, &child))
            {
                w->m_MouseX = x;
                w->m_MouseY = y;
            }

            DropReply(w, XDND_STATUS, drag.m_AcceptUris);
        }
        else if (event.message_type == atoms[XDND_LEAVE])
        {
            drag.m_Source = None;
        }
        else if (event.message_type == atoms[XDND_DROP] && !drag.m_Pending)
        {
            if (!drag.m_AcceptUris)
            {
                FinishDrop(w, false);
                return;
            }

            drag.m_Pending = true;
            drag.m_Time = drag.m_Version >= 1 ? event.data.l[2] : CurrentTime;
            g_Xlib.XDeleteProperty(w->m_Display, w->m_Xid, atoms[XDND_SELECTION]);
            g_Xlib.XConvertSelection(w->m_Display, atoms[XDND_SELECTION], atoms[XDND_URI_LIST], atoms[XDND_SELECTION], w->m_Xid, drag.m_Time);
            g_Xlib.XFlush(w->m_Display);
        }
    }

    static void HandleDropSelection(HWindow w, const XSelectionEvent& event)
    {
        Atom* atoms = w->m_X11->m_Xdnd;
        const X11Drag& drag = w->m_X11->m_Drag;
        if (!drag.m_Source || !drag.m_Pending || event.selection != atoms[XDND_SELECTION] || event.target != atoms[XDND_URI_LIST] ||
            (drag.m_Time != CurrentTime && event.time != drag.m_Time))
        {
            return;
        }

        // Keep the URI list on the native window for extensions. Its type and length suffice for the acknowledgement.
        Atom type;
        int format;
        unsigned long items, bytes;
        unsigned char* data = 0;
        bool accepted = event.property == atoms[XDND_SELECTION] &&
                        g_Xlib.XGetWindowProperty(w->m_Display, w->m_Xid, event.property, 0, 0, False, atoms[XDND_URI_LIST],
                                                  &type, &format, &items, &bytes, &data) == Success && type == atoms[XDND_URI_LIST] && format == 8 && bytes > 0;
        g_Xlib.XFree(data);
        FinishDrop(w, accepted);
    }

    static bool WriteSelection(HWindow w, Window requestor, Atom target, Atom dest)
    {
        LinuxX11* x = w->m_X11;
        if (target == x->m_Targets)
        {
            Atom formats[] = { x->m_Targets, x->m_Multiple, x->m_SaveTargets, x->m_Utf8, XA_STRING };
            g_Xlib.XChangeProperty(w->m_Display, requestor, dest, XA_ATOM, 32, PropModeReplace, (unsigned char*)formats, DM_ARRAY_SIZE(formats));
            return true;
        }

        if (target == x->m_SaveTargets)
        {
            // On CLIPBOARD, SAVE_TARGETS is a capability marker with an empty result.
            g_Xlib.XChangeProperty(w->m_Display, requestor, dest, AtomFor(w, "NULL"), 32, PropModeReplace, 0, 0);
            return true;
        }

        if (target != x->m_Utf8 && target != XA_STRING)
        {
            return false;
        }

        // BIG-REQUESTS adds one length word to the regular ChangeProperty header.
        long extended_words = g_Xlib.XExtendedMaxRequestSize(w->m_Display);
        unsigned long request_words = extended_words ? extended_words - 1 : g_Xlib.XMaxRequestSize(w->m_Display);
        if (x->m_Text.Size() > INT_MAX || x->m_Text.Size() > request_words * 4 - sz_xChangePropertyReq)
        {
            return false;
        }

        g_Xlib.XChangeProperty(w->m_Display, requestor, dest, target, 8, PropModeReplace, (const unsigned char*)x->m_Text.Begin(), x->m_Text.Size());
        return true;
    }

    static bool Selection(HWindow w, const XSelectionRequestEvent& req)
    {
        LinuxX11* x = w->m_X11;
        XEvent reply = {};
        reply.xselection.type = SelectionNotify;
        reply.xselection.requestor = req.requestor;
        reply.xselection.selection = req.selection;
        reply.xselection.target = req.target;
        reply.xselection.time = req.time;
        Atom dest = req.property ? req.property : req.target;
        // The requesting client can close its window before we service the paste.
        int error;
        X11BeginErrorTrap(w->m_Display, &error);
        if (req.target == x->m_Multiple)
        {
            dmArray<Atom> pairs;
            if (req.property && ReadProperty(w, req.requestor, req.property, x->m_AtomPair, g_Xlib.XMaxRequestSize(w->m_Display) - 16, pairs) && !(pairs.Size() % 2))
            {
                for (unsigned i = 0; i < pairs.Size(); i += 2)
                {
                    if (!pairs[i + 1] || !WriteSelection(w, req.requestor, pairs[i], pairs[i + 1]))
                    {
                        pairs[i + 1] = None;
                    }
                }

                g_Xlib.XChangeProperty(w->m_Display, req.requestor, dest, x->m_AtomPair, 32, PropModeReplace, (unsigned char*)pairs.Begin(), pairs.Size());
                reply.xselection.property = dest;
            }
        }
        else if (WriteSelection(w, req.requestor, req.target, dest))
        {
            reply.xselection.property = dest;
        }

        g_Xlib.XSendEvent(w->m_Display, req.requestor, False, 0, &reply);
        X11EndErrorTrap(w->m_Display);
        return !error && reply.xselection.property != None;
    }

    static Bool ClipboardHandoffEvent(Display*, XEvent* e, XPointer data)
    {
        HWindow w = (HWindow)data;
        LinuxX11* x = w->m_X11;
        if (e->type == SelectionRequest)
        {
            return e->xselectionrequest.owner == x->m_ClipboardWindow && e->xselectionrequest.selection == x->m_Clipboard;
        }

        return e->type == SelectionNotify && e->xselection.requestor == x->m_ClipboardWindow &&
               e->xselection.selection == x->m_ClipboardManager && e->xselection.target == x->m_SaveTargets;
    }

    static void SaveClipboard(HWindow w)
    {
        Display* d = w->m_Display;
        LinuxX11* x = w->m_X11;
        if (g_Xlib.XGetSelectionOwner(d, x->m_Clipboard) != x->m_ClipboardWindow || !g_Xlib.XGetSelectionOwner(d, x->m_ClipboardManager))
        {
            return;
        }

        Atom formats[] = { x->m_Utf8, XA_STRING };
        g_Xlib.XChangeProperty(d, x->m_ClipboardWindow, x->m_SaveTargets, XA_ATOM, 32, PropModeReplace, (unsigned char*)formats, 2);
        g_Xlib.XConvertSelection(d, x->m_ClipboardManager, x->m_SaveTargets, x->m_SaveTargets, x->m_ClipboardWindow, CurrentTime);
        g_Xlib.XFlush(d);
        // The manager can request several formats before acknowledging SAVE_TARGETS.
        const uint64_t idle_timeout = 1000000;
        uint64_t deadline = dmTime::GetMonotonicTime() + idle_timeout;
        uint64_t now;
        while ((now = dmTime::GetMonotonicTime()) < deadline)
        {
            XEvent event;
            if (g_Xlib.XCheckIfEvent(d, &event, ClipboardHandoffEvent, (XPointer)w))
            {
                if (event.type == SelectionNotify)
                {
                    return;
                }

                if (Selection(w, event.xselectionrequest))
                {
                    deadline = dmTime::GetMonotonicTime() + idle_timeout;
                }
            }
            else
            {
                pollfd fd = { ConnectionNumber(d), POLLIN, 0 };
                poll(&fd, 1, (int)((deadline - now) / 1000) + 1);
            }
        }
    }

    static void Clipboard(HWindow w, const char* text, unsigned length)
    {
        LinuxX11* x = w->m_X11;
        if (!x->m_ClipboardWindow)
        {
            // Selection requests must still have an owner after the game window closes.
            x->m_ClipboardWindow = g_Xlib.XCreateSimpleWindow(w->m_Display, Root(w), 0, 0, 1, 1, 0, 0, 0);
        }

        x->m_Text.EnsureSize(length);
        if (length)
        {
            memcpy(x->m_Text.Begin(), text, length);
        }

        g_Xlib.XSetSelectionOwner(w->m_Display, x->m_Clipboard, x->m_ClipboardWindow, CurrentTime);
        g_Xlib.XFlush(w->m_Display);
    }

    unsigned X11LookupCharacter(XKeyEvent* event)
    {
        // XLookupString returns Latin-1, including keypad digits, regardless of the locale.
        char byte;
        KeySym sym = NoSymbol;
        unsigned c = 0;
        if (g_Xlib.XLookupString(event, &byte, 1, &sym, 0) == 1)
        {
            c = (unsigned char)byte;
        }
        else if ((sym & 0xff000000) == 0x01000000)
        {
            c = sym & 0xffffff;
        }
        else
        {
            // Use Xlib's legacy keysym table even on installations without libxkbcommon.
            if (g_Xlib.KeySymToUcs4)
            {
                c = g_Xlib.KeySymToUcs4(sym);
            }
        }

        return c >= 32 && !(c >= 127 && c < 160) && !(c >= 0xd800 && c <= 0xdfff) && c <= 0x10ffff ? c : 0;
    }

    static bool AcceptXIMKeyPress(X11KeyPress& last, uint32_t timestamp)
    {
        if (timestamp == CurrentTime)
        {
            return true;
        }

        // X server timestamps wrap in 32 bits. After half a cycle of inactivity either order is possible.
        const uint64_t now = dmTime::GetMonotonicTime();
        if (now < last.m_ExpiresAt && (int32_t)(timestamp - last.m_Timestamp) <= 0)
        {
            return false;
        }

        last.m_Timestamp = timestamp;
        last.m_ExpiresAt = now + (1ULL << 31) * 1000;
        return true;
    }

    static void KeyEvent(HWindow w, unsigned keycode, XKeyEvent& e, bool down, bool filtered)
    {
        LinuxX11* x = w->m_X11;
        // An input method can replay a press after release to commit text.
        if (keycode < DM_ARRAY_SIZE(x->m_KeyCodes) &&
            (!down || !x->m_IC || AcceptXIMKeyPress(x->m_LastKeyPress[keycode], (uint32_t)e.time)))
        {
            int code = x->m_KeyCodes[keycode];
            if (code >= 0)
            {
                w->m_Keys[code] = down;
            }
        }

        if (!down || filtered || !w->m_Char || (e.state & (ControlMask | Mod1Mask)))
        {
            return;
        }

        if (!x->m_IC)
        {
            unsigned c = X11LookupCharacter(&e);
            if (c)
            {
                w->m_Char(w->m_CharData, c);
            }

            return;
        }

        KeySym sym;
        Status status;
        char buf[64];
        int n = g_Xlib.Xutf8LookupString(x->m_IC, &e, buf, sizeof(buf), &sym, &status);
        if (status == XBufferOverflow)
        {
            dmArray<char> large;
            large.EnsureSize(n + 1);
            n = g_Xlib.Xutf8LookupString(x->m_IC, &e, large.Begin(), large.Size(), &sym, &status);
            if (n > 0)
            {
                LinuxText(w, large.Begin(), n);
            }
        }
        else if (n > 0)
        {
            LinuxText(w, buf, n);
        }
    }

    static void RefreshKeymap(HWindow w)
    {
        int16_t* codes = w->m_X11->m_KeyCodes;
        X11ReadKeymap(w->m_Display, codes);
        if (w->m_Focused)
        {
            char down[32];
            g_Xlib.XQueryKeymap(w->m_Display, down);
            memset(w->m_Keys, 0, sizeof(w->m_Keys));
            for (unsigned i = 0; i < 256; ++i)
            {
                if (codes[i] >= 0 && (down[i / 8] & (1 << (i % 8))))
                {
                    w->m_Keys[codes[i]] = 1;
                }
            }
        }
    }

    static HWindow FindEventWindow(Display* d, Window xid)
    {
        for (HWindow w = LinuxActiveWindow(); w; w = w->m_Next)
        {
            if (w->m_Display == d && !w->m_DeletePending && xid && (w->m_Xid == xid || w->m_X11->m_ClipboardWindow == xid))
            {
                return w;
            }
        }

        return 0;
    }

    static void PollDisplay(HWindow owner)
    {
        Display* d = owner->m_Display;
        LinuxX11* backend = owner->m_X11;
        while (g_Xlib.XPending(d))
        {
            XEvent e;
            g_Xlib.XNextEvent(d, &e);
            // Some input methods clear the keycode when they consume an event for text composition.
            unsigned keycode = (e.type == KeyPress || e.type == KeyRelease) ? e.xkey.keycode : 0;
            bool filtered = g_Xlib.XFilterEvent(&e, None);
            bool keymap = false, layout = false;
            if (backend->m_XkbEventBase && e.type == backend->m_XkbEventBase)
            {
                XkbEvent* event = (XkbEvent*)&e;
                if (event->any.xkb_type == XkbMapNotify)
                {
                    g_Xlib.XkbRefreshKeyboardMapping(&event->map);
                }

                keymap = event->any.xkb_type == XkbMapNotify || event->any.xkb_type == XkbNewKeyboardNotify ||
                         event->any.xkb_type == XkbNamesNotify;
            }
            else if (e.type == MappingNotify && e.xmapping.request != MappingPointer)
            {
                g_Xlib.XRefreshKeyboardMapping(&e.xmapping);
                keymap = true;
            }
            else if (backend->m_RandREventBase &&
                     (e.type == backend->m_RandREventBase + RRScreenChangeNotify || e.type == backend->m_RandREventBase + RRNotify))
            {
                g_RandR.UpdateConfiguration(&e);
                layout = true;
            }
            else if (e.type == PropertyNotify && e.xproperty.window == Root(owner) &&
                     (e.xproperty.atom == backend->m_WorkArea || e.xproperty.atom == backend->m_CurrentDesktop))
            {
                layout = true;
            }

            if (keymap || layout)
            {
                for (HWindow w = LinuxActiveWindow(); w; w = w->m_Next)
                {
                    if (w->m_Display == d && !w->m_DeletePending)
                    {
                        if (keymap)
                        {
                            RefreshKeymap(w);
                        }

                        w->m_X11->m_LayoutDirty |= layout;
                    }
                }

                continue;
            }

            HWindow w = FindEventWindow(d, e.xany.window);
            if (!w)
            {
                continue;
            }

            LinuxX11* x = w->m_X11;
            if (x->m_ClipboardWindow && e.xany.window == x->m_ClipboardWindow)
            {
                if (e.type == SelectionRequest && e.xselectionrequest.selection == x->m_Clipboard)
                {
                    Selection(w, e.xselectionrequest);
                }
                else if (e.type == SelectionClear && e.xselectionclear.selection == x->m_Clipboard &&
                         g_Xlib.XGetSelectionOwner(d, x->m_Clipboard) != x->m_ClipboardWindow)
                {
                    x->m_Text.SetSize(0);
                }

                continue;
            }

            // A callback may close or delete its window, including a sibling of the window being polled.
            ++w->m_DispatchDepth;
            DispatchAppliedResizes(w, e.xany.serial);
            if (w->m_DeletePending || e.xany.window != w->m_Xid)
            {
                LinuxEndWindowDispatch(w);
                continue;
            }

            switch (e.type)
            {
                case KeyPress:
                case KeyRelease:
                {
                    KeyEvent(w, keycode, e.xkey, e.type == KeyPress, filtered);
                    break;
                }
                case ButtonPress:
                case ButtonRelease:
                {
                    unsigned b = e.xbutton.button;
                    bool down = e.type == ButtonPress;
                    if (b == 4 || b == 5)
                    {
                        if (down)
                        {
                            w->m_Wheel += b == 4 ? 1 : -1;
                        }
                    }
                    else if (b == 1 || b == 2 || b == 3 || (b >= 8 && b <= 12))
                    {
                        w->m_Buttons[b == 1 ? 0 : b == 2 ? 2 : b == 3 ? 1 : b - 5] = down;
                    }

                    break;
                }
                case MotionNotify:
                {
                    if (x->m_GrabSerial && e.xmotion.serial >= x->m_GrabSerial)
                    {
                        // Motion already queued before our warp still uses the old pointer position.
                        if (x->m_WarpSerial && e.xmotion.serial >= x->m_WarpSerial)
                        {
                            x->m_LastCursorX = x->m_WarpX;
                            x->m_LastCursorY = x->m_WarpY;
                            x->m_WarpSerial = 0;
                        }

                        w->m_MouseX += e.xmotion.x - x->m_LastCursorX;
                        w->m_MouseY += e.xmotion.y - x->m_LastCursorY;
                        x->m_LastCursorX = e.xmotion.x;
                        x->m_LastCursorY = e.xmotion.y;
                    }
                    else if (!w->m_Locked && e.xmotion.serial >= x->m_WarpSerial)
                    {
                        x->m_WarpSerial = 0;
                        w->m_MouseX = e.xmotion.x;
                        w->m_MouseY = e.xmotion.y;
                    }

                    break;
                }
                case FocusIn:
                case FocusOut:
                {
                    if (e.xfocus.mode != NotifyGrab && e.xfocus.mode != NotifyUngrab)
                    {
                        if (x->m_IC)
                        {
                            if (e.type == FocusIn)
                            {
                                g_Xlib.XSetICFocus(x->m_IC);
                            }
                            else
                            {
                                g_Xlib.XUnsetICFocus(x->m_IC);
                            }
                        }

                        LinuxFocus(w, e.type == FocusIn);
                    }

                    break;
                }
                case ConfigureNotify:
                {
                    if (e.xconfigure.serial >= x->m_SizeReadSerial)
                    {
                        ReportSize(w, e.xconfigure.width, e.xconfigure.height, e.xconfigure.serial, e.xconfigure.send_event);
                        if (w->m_DeletePending || e.xconfigure.window != w->m_Xid)
                        {
                            break;
                        }
                    }

                    if (x->m_ConfigureSerial && e.xconfigure.serial >= x->m_ConfigureSerial)
                    {
                        CompleteGeometryRequest(w);
                    }

                    WindowPlacementChanged(w);
                    x->m_MetricsDirty = true;
                    break;
                }
                case PropertyNotify:
                {
                    if (e.xproperty.atom == x->m_State || e.xproperty.atom == x->m_WmState)
                    {
                        dmArray<unsigned long> state;
                        ReadProperty(w, w->m_Xid, x->m_State, XA_ATOM, 64, state);
                        bool hidden = false;
                        w->m_Maximized = false;
                        for (uint32_t i = 0; i < state.Size(); ++i)
                        {
                            hidden |= state[i] == x->m_HiddenAtom;
                            w->m_Maximized |= state[i] == x->m_MaxVert || state[i] == x->m_MaxHorz;
                        }

                        ReadProperty(w, w->m_Xid, x->m_WmState, x->m_WmState, 2, state);
                        LinuxIconify(w, hidden || (state.Size() && state[0] == IconicState));
                    }

                    break;
                }
                case SelectionNotify:
                {
                    HandleDropSelection(w, e.xselection);
                    break;
                }
                case ClientMessage:
                {
                    if (e.xclient.message_type == x->m_Protocols)
                    {
                        if ((Atom)e.xclient.data.l[0] == x->m_Delete)
                        {
                            RequestClose(w);
                        }

                        if ((Atom)e.xclient.data.l[0] == x->m_Ping)
                        {
                            e.xclient.window = Root(w);
                            g_Xlib.XSendEvent(d, Root(w), False, SubstructureNotifyMask | SubstructureRedirectMask, &e);
                        }
                    }
                    else
                    {
                        HandleDropMessage(w, e.xclient);
                    }

                    break;
                }
            }

            LinuxEndWindowDispatch(w);
        }
    }

    static void Poll(HWindow w)
    {
        LinuxX11* x = w->m_X11;
        if (x->m_Connection->m_Polling)
        {
            return;
        }

        if (w->m_Xid && x->m_ClientMachinePending && dmAtomicLoadAcquire32(&g_ClientHostnameResolved))
        {
            x->m_ClientMachinePending = false;
            if (g_CanonicalHostname[0])
            {
                SetClientMachine(w, g_CanonicalHostname);
            }
        }

        Display* d = w->m_Display;
        x->m_Connection->m_Polling = true;
        PollDisplay(w);
        x->m_Connection->m_Polling = false;
        DispatchAppliedResizes(w, LastKnownRequestProcessed(d));
        const int cx = w->m_Width / 2, cy = w->m_Height / 2;
        if (x->m_GrabSerial && !x->m_WarpSerial && (x->m_LastCursorX != cx || x->m_LastCursorY != cy))
        {
            WarpCursor(w, cx, cy);
            g_Xlib.XFlush(d);
        }

        if ((x->m_MetricsDirty || x->m_LayoutDirty) && w->m_Xid)
        {
            bool check_layout = x->m_LayoutDirty;
            x->m_MetricsDirty = x->m_LayoutDirty = false;
            DisplayChanged(w, check_layout);
        }
    }

    static void CreateInputContext(HWindow w)
    {
        LinuxX11* x = w->m_X11;
        if (!x->m_IM || !w->m_Xid || x->m_IC)
        {
            return;
        }

        x->m_IC = g_Xlib.XCreateIC(x->m_IM, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                                   XNClientWindow, w->m_Xid, XNFocusWindow, w->m_Xid, NULL);
        if (x->m_IC)
        {
            long mask = 0;
            XWindowAttributes attrs;
            if (!g_Xlib.XGetICValues(x->m_IC, XNFilterEvents, &mask, NULL) && mask && g_Xlib.XGetWindowAttributes(w->m_Display, w->m_Xid, &attrs))
            {
                g_Xlib.XSelectInput(w->m_Display, w->m_Xid, attrs.your_event_mask | mask);
            }

            if (w->m_Focused)
            {
                g_Xlib.XSetICFocus(x->m_IC);
            }
        }
    }

    static void InputMethodDestroyed(XIM, XPointer data, XPointer)
    {
        LinuxX11* x = ((HWindow)data)->m_X11;
        // Xlib destroys the method and all its contexts after this callback.
        x->m_IM = 0;
        x->m_IC = 0;
    }

    static void OpenInputMethod(Display* display, XPointer data, XPointer)
    {
        HWindow w = (HWindow)data;
        if (w->m_X11->m_IM)
        {
            return;
        }

        XIM im = g_Xlib.XOpenIM(display, 0, 0, 0);
        if (im)
        {
            XIMCallback destroy = { data, InputMethodDestroyed };
            if (g_Xlib.XSetIMValues(im, XNDestroyCallback, &destroy, NULL))
            {
                g_Xlib.XCloseIM(im);
                return;
            }

            w->m_X11->m_IM = im;
            CreateInputContext(w);
        }
    }

    static bool Open(HWindow w)
    {
        Display* d = w->m_Display;
        LinuxX11* x = w->m_X11;
        int screen = DefaultScreen(d);
        VisualID visual;
        if (!LinuxPrepareGL(w, &visual))
        {
            return false;
        }

        XVisualInfo pattern = {};
        pattern.visualid = visual ? visual : g_Xlib.XVisualIDFromVisual(DefaultVisual(d, screen));
        int count;
        XVisualInfo* vi = g_Xlib.XGetVisualInfo(d, VisualIDMask, &pattern, &count);
        if (!vi)
        {
            return false;
        }

        x->m_ColorMap = g_Xlib.XCreateColormap(d, Root(w), vi->visual, AllocNone);
        XSetWindowAttributes attrs = {};
        attrs.colormap = x->m_ColorMap;
        attrs.event_mask = StructureNotifyMask | FocusChangeMask | KeyPressMask | KeyReleaseMask | PointerMotionMask |
                           ButtonPressMask | ButtonReleaseMask | PropertyChangeMask;
        int left = 0, top = 0;
        float scale = Scale(w);
        int width = dmMath::Max(1, (int)lround(w->m_Width * scale)), height = dmMath::Max(1, (int)lround(w->m_Height * scale));
        if (w->m_Params.m_Fullscreen)
        {
            dmArray<Output> outputs;
            Outputs(w, outputs);
            WindowPlacement::Rect r = outputs[0].m_Bounds;
            left = r.m_X;
            top = r.m_Y;
            width = r.m_Width;
            height = r.m_Height;
        }

        w->m_Xid = g_Xlib.XCreateWindow(d, Root(w), left, top, width, height, 0, vi->depth, InputOutput, vi->visual,
                                        CWColormap | CWBorderPixel | CWEventMask, &attrs);
        g_Xlib.XFree(vi);
        if (!w->m_Xid)
        {
            return false;
        }

        Atom protocols[] = { x->m_Delete, x->m_Ping };
        g_Xlib.XSetWMProtocols(d, w->m_Xid, protocols, 2);
        RegisterFileDrops(w);
        XSizeHints hints = {};
        hints.flags = PWinGravity;
        hints.win_gravity = StaticGravity;
        if (w->m_Params.m_Fullscreen)
        {
            // Window managers use PPosition to honor the primary output's origin when first mapping a fullscreen game.
            hints.flags |= PPosition;
            hints.x = left;
            hints.y = top;
        }

        g_Xlib.XSetWMNormalHints(d, w->m_Xid, &hints);
        const char* title = w->m_Params.m_Title;
        const char* resource = getenv("RESOURCE_NAME");
        XClassHint class_hint = { (char*)(title && *title ? title : "defold"), (char*)(title && *title ? title : "Defold") };
        if (resource && *resource)
        {
            class_hint.res_name = (char*)resource;
        }

        g_Xlib.XSetClassHint(d, w->m_Xid, &class_hint);
        if (!w->m_Params.m_FocusOnShow)
        {
            // EWMH uses a zero user time for windows that should not take focus when mapped.
            unsigned long user_time = 0;
            g_Xlib.XChangeProperty(d, w->m_Xid, AtomFor(w, "_NET_WM_USER_TIME"), XA_CARDINAL, 32,
                                   PropModeReplace, (unsigned char*)&user_time, 1);
        }

        SetClientIdentity(w);
        Title(w, w->m_Params.m_Title);
        if (w->m_Params.m_Fullscreen)
        {
            Atom fullscreen = AtomFor(w, "_NET_WM_STATE_FULLSCREEN");
            g_Xlib.XChangeProperty(d, w->m_Xid, x->m_State, XA_ATOM, 32, PropModeReplace, (unsigned char*)&fullscreen, 1);
            // Motif window managers use the decorations field even without EWMH fullscreen support.
            const unsigned long MWM_HINTS_DECORATIONS = 1ul << 1;
            const unsigned long motif_hints[] = { MWM_HINTS_DECORATIONS, 0, 0, 0, 0 };
            Atom motif = AtomFor(w, "_MOTIF_WM_HINTS");
            g_Xlib.XChangeProperty(d, w->m_Xid, motif, motif, 32, PropModeReplace, (const unsigned char*)motif_hints, 5);
        }

        CreateInputContext(w);
        LinuxUpdateSize(w, width, height, scale);
        DisplayChanged(w, true);
        return true;
    }

    static void Close(HWindow w)
    {
        LinuxX11* x = w->m_X11;
        x->m_Drag.m_Source = None;
        if (x->m_GrabSerial)
        {
            ReleaseCursor(w);
        }

        if (x->m_IC)
        {
            g_Xlib.XDestroyIC(x->m_IC);
            x->m_IC = 0;
        }

        if (w->m_Xid)
        {
            g_Xlib.XDestroyWindow(w->m_Display, w->m_Xid);
            w->m_Xid = 0;
        }

        if (x->m_ColorMap)
        {
            g_Xlib.XFreeColormap(w->m_Display, x->m_ColorMap);
            x->m_ColorMap = 0;
        }

        memset(x->m_LastKeyPress, 0, sizeof(x->m_LastKeyPress));
        x->m_ResizeRequests.Clear();
        x->m_AppliedResizeSerials.Clear();
        x->m_LastResizeWidth = x->m_LastResizeHeight = 0;
        x->m_ConfigureSerial = 0;
        x->m_ClampAfterResize = false;
        x->m_MetricsDirty = x->m_LayoutDirty = false;
        g_Xlib.XSync(w->m_Display, False);
    }

    static void Focus(HWindow w, bool viewable)
    {
        Atom active = AtomFor(w, "_NET_ACTIVE_WINDOW");
        dmArray<Atom> supported;
        ReadProperty(w, Root(w), AtomFor(w, "_NET_SUPPORTED"), XA_ATOM, g_Xlib.XMaxRequestSize(w->m_Display), supported);
        for (uint32_t i = 0; i < supported.Size(); ++i)
        {
            if (supported[i] == active)
            {
                RequestActivation(w, active);
                return;
            }
        }

        // Bare X servers and older window managers need an explicit focus change on a viewable window.
        if (viewable)
        {
            g_Xlib.XRaiseWindow(w->m_Display, w->m_Xid);
            g_Xlib.XSetInputFocus(w->m_Display, w->m_Xid, RevertToParent, CurrentTime);
        }
    }

    static bool Show(HWindow w, bool on)
    {
        if (on)
        {
            g_Xlib.XMapWindow(w->m_Display, w->m_Xid);
            bool viewable = WaitForMap(w);
            if (w->m_Params.m_FocusOnShow)
            {
                Focus(w, viewable);
            }
        }
        else
        {
            g_Xlib.XUnmapWindow(w->m_Display, w->m_Xid);
        }

        g_Xlib.XFlush(w->m_Display);
        return true;
    }

    static void SendResize(HWindow w, int width, int height)
    {
        g_Xlib.XResizeWindow(w->m_Display, w->m_Xid, width, height);
        w->m_X11->m_LastResizeWidth = width;
        w->m_X11->m_LastResizeHeight = height;
    }

    static void ReassertResize(HWindow w, int width, int height)
    {
        // ConfigureNotify describes the geometry. The manager can still be holding an older request.
        LinuxX11* x = w->m_X11;
        if (x->m_LastResizeWidth && (x->m_LastResizeWidth != width || x->m_LastResizeHeight != height))
        {
            SendResize(w, width, height);
            g_Xlib.XFlush(w->m_Display);
        }
    }

    static void Size(HWindow w, int width, int height)
    {
        if (!w->m_Shown)
        {
            // A hidden renderer needs the new drawable before its first frame.
            // Apply the resize directly while the window is withdrawn.
            XSetWindowAttributes attributes = {};
            attributes.override_redirect = True;
            g_Xlib.XChangeWindowAttributes(w->m_Display, w->m_Xid, CWOverrideRedirect, &attributes);
            g_Xlib.XResizeWindow(w->m_Display, w->m_Xid, width, height);
            attributes.override_redirect = False;
            g_Xlib.XChangeWindowAttributes(w->m_Display, w->m_Xid, CWOverrideRedirect, &attributes);
            // The synchronous read includes all earlier ConfigureNotify events, including placement restoration.
            w->m_X11->m_SizeReadSerial = NextRequest(w->m_Display);
            if (ReadDrawableSize(w))
            {
                ReportSize(w, w->m_PixelWidth, w->m_PixelHeight, LastKnownRequestProcessed(w->m_Display), false);
            }

            return;
        }

        RecordGeometryRequest(w, true, width, height);
        SendResize(w, width, height);
        ReadDrawableSize(w);
        WindowPlacementChanged(w);
    }

    void X11RequestWindowSize(HWindow w, int width, int height)
    {
        if (w->m_Params.m_ResizeCallback)
        {
            jc::RingBuffer<X11ResizeRequest>& requests = w->m_X11->m_ResizeRequests;
            const bool have_size = ReadDrawableSize(w);
            const bool applied = have_size && w->m_PixelWidth == width && w->m_PixelHeight == height;
            const unsigned long read_serial = LastKnownRequestProcessed(w->m_Display);
            if (requests.Empty() && applied)
            {
                const Window xid = w->m_Xid;
                const uint32_t count = w->m_ResizeCallbackCount;
                ReassertResize(w, width, height);
                // The read includes earlier resizes. A later external change can carry the read's own serial.
                w->m_X11->m_SizeReadSerial = read_serial;
                LinuxUpdateSize(w, width, height, w->m_Scale);
                if (w->m_DeletePending || w->m_Xid != xid)
                {
                    return;
                }

                // A pending move must settle before clamping the final client position.
                w->m_X11->m_ClampAfterResize = true;
                if (!w->m_X11->m_ConfigureSerial)
                {
                    CompleteGeometryRequest(w);
                }

                if (w->m_ResizeCallbackCount == count)
                {
                    NotifyWindowResize(w, w->m_Params, w->m_ResizeCallbackCount);
                }

                return;
            }

            if (!requests.Empty() && have_size)
            {
                X11ResizeRequest& last = requests[requests.Size() - 1];
                if (last.m_Width == width && last.m_Height == height)
                {
                    // Share the acknowledgement while the resize is pending or its size still holds.
                    // A later external resize can supersede the request before we poll its ConfigureNotify.
                    if (applied || !HasQueuedConfigure(w, last.m_Serial))
                    {
                        ReassertResize(w, width, height);
                        ++last.m_Count;
                        return;
                    }
                }
                else if (applied)
                {
                    ResizeReplyQuery query = { w, read_serial, 0, w->m_Width, w->m_Height };
                    XEvent event = {};
                    g_Xlib.XCheckIfEvent(w->m_Display, &event, ObserveResizeReply, reinterpret_cast<XPointer>(&query));
                    if (query.m_Next == requests.Size())
                    {
                        // An unchanged resize may produce no ConfigureNotify. Dispatch its callback
                        // after the queued changes, independently of forwarding the request.
                        ReassertResize(w, width, height);
                        jc::RingBuffer<unsigned long>& applied_serials = w->m_X11->m_AppliedResizeSerials;
                        if (applied_serials.Full())
                        {
                            applied_serials.OffsetCapacity(4);
                        }

                        applied_serials.Push(read_serial);
                        return;
                    }
                }
            }

            if (requests.Full())
            {
                requests.OffsetCapacity(4);
            }

            X11ResizeRequest request = { NextRequest(w->m_Display), width, height, 1 };
            requests.Push(request);
        }

        Size(w, width, height);
    }

    static void Iconify(HWindow w)
    {
        g_Xlib.XIconifyWindow(w->m_Display, w->m_Xid, DefaultScreen(w->m_Display));
        g_Xlib.XFlush(w->m_Display);
    }

    static void Disconnect(HWindow w)
    {
        LinuxX11* x = w->m_X11;
        if (x->m_ClipboardWindow)
        {
            SaveClipboard(w);
            g_Xlib.XDestroyWindow(w->m_Display, x->m_ClipboardWindow);
        }

        g_Xlib.XFreeCursor(w->m_Display, x->m_Blank);
        g_Xlib.XFreeCursor(w->m_Display, x->m_Hand);
        if (x->m_IMRegistered)
        {
            g_Xlib.XUnregisterIMInstantiateCallback(w->m_Display, 0, 0, 0, OpenInputMethod, (XPointer)w);
        }

        if (x->m_IM)
        {
            g_Xlib.XCloseIM(x->m_IM);
        }

        X11Connection* connection = x->m_Connection;
        if (--connection->m_References == 0)
        {
            g_Xlib.XCloseDisplay(connection->m_Display);
            delete connection;
        }

        delete x;
    }

    uint32_t& X11EGLUsers(HWindow w)
    {
        return w->m_X11->m_Connection->m_EGLUsers;
    }

    static X11Connection* Connect(const char* display_name)
    {
        // Windows polled by one thread need a single queue to preserve the X server's event order.
        for (HWindow w = LinuxActiveWindow(); w; w = w->m_Next)
        {
            if (w->m_X11 && !w->m_DeletePending && pthread_equal(w->m_EventThread, pthread_self()) &&
                strcmp(DisplayString(w->m_Display), display_name) == 0)
            {
                ++w->m_X11->m_Connection->m_References;
                return w->m_X11->m_Connection;
            }
        }

        Display* d = g_Xlib.XOpenDisplay(display_name);
        if (!d)
        {
            return 0;
        }

        X11Connection* connection = new X11Connection();
        connection->m_Display = d;
        connection->m_References = 1;
        return connection;
    }

    bool LinuxConnectX11(HWindow w)
    {
        const char* display_name = getenv("DISPLAY");
        if (!display_name || !*display_name)
        {
            return false;
        }

        static const bool available = LoadXlib();
        if (!available)
        {
            return false;
        }

        X11Connection* connection = Connect(display_name);
        if (!connection)
        {
            return false;
        }

        static const LinuxWindowOps ops = { "x11", Open, Close, Disconnect, Poll, Show, Iconify, Title, Size, CursorMode, Clipboard };
        Display* d = w->m_Display = connection->m_Display;
        w->m_Ops = &ops;
        LinuxX11* x = w->m_X11 = new LinuxX11();
        x->m_Connection = connection;
        x->m_WorkArea = AtomFor(w, "_NET_WORKAREA");
        x->m_CurrentDesktop = AtomFor(w, "_NET_CURRENT_DESKTOP");
        g_Xlib.XSelectInput(d, Root(w), PropertyChangeMask);
        int error, event, major = 1, minor = 3;
        static const bool has_randr = LoadRandR();
        if (has_randr && g_RandR.QueryExtension(d, &event, &error) && g_RandR.QueryVersion(d, &major, &minor) &&
            (major > 1 || (major == 1 && minor >= 3)))
        {
            x->m_RandREventBase = event;
            g_RandR.SelectInput(d, Root(w), RRScreenChangeNotifyMask | RROutputChangeNotifyMask | RRCrtcChangeNotifyMask);
        }

        int opcode, xkb_major = XkbMajorVersion, xkb_minor = XkbMinorVersion, xkb_event;
        if (g_Xlib.XkbQueryExtension(d, &opcode, &xkb_event, &error, &xkb_major, &xkb_minor))
        {
            unsigned int events = XkbNewKeyboardNotifyMask | XkbMapNotifyMask | XkbNamesNotifyMask;
            g_Xlib.XkbSelectEvents(d, XkbUseCoreKbd, events, events);
            x->m_XkbEventBase = xkb_event;
        }

        RefreshKeymap(w);
        Bool repeat;
        g_Xlib.XkbSetDetectableAutoRepeat(d, True, &repeat);
        const char* locale = setlocale(LC_CTYPE, 0);
        if (locale && !strcmp(locale, "C"))
        {
            setlocale(LC_CTYPE, "");
        }

        if (g_Xlib.XSupportsLocale())
        {
            g_Xlib.XSetLocaleModifiers("");
            x->m_IMRegistered = g_Xlib.XRegisterIMInstantiateCallback(d, 0, 0, 0, OpenInputMethod, (XPointer)w);
            if (!x->m_IMRegistered)
            {
                OpenInputMethod(d, (XPointer)w, 0);
            }
        }

        x->m_Delete = AtomFor(w, "WM_DELETE_WINDOW");
        x->m_Protocols = AtomFor(w, "WM_PROTOCOLS");
        x->m_Ping = AtomFor(w, "_NET_WM_PING");
        x->m_State = AtomFor(w, "_NET_WM_STATE");
        x->m_WmState = AtomFor(w, "WM_STATE");
        x->m_HiddenAtom = AtomFor(w, "_NET_WM_STATE_HIDDEN");
        x->m_MaxVert = AtomFor(w, "_NET_WM_STATE_MAXIMIZED_VERT");
        x->m_MaxHorz = AtomFor(w, "_NET_WM_STATE_MAXIMIZED_HORZ");
        x->m_Clipboard = AtomFor(w, "CLIPBOARD");
        x->m_ClipboardManager = AtomFor(w, "CLIPBOARD_MANAGER");
        x->m_SaveTargets = AtomFor(w, "SAVE_TARGETS");
        x->m_Multiple = AtomFor(w, "MULTIPLE");
        x->m_AtomPair = AtomFor(w, "ATOM_PAIR");
        x->m_Targets = AtomFor(w, "TARGETS");
        x->m_Utf8 = AtomFor(w, "UTF8_STRING");
        x->m_Hand = g_Xlib.XcursorLibraryLoadCursor ? g_Xlib.XcursorLibraryLoadCursor(d, "pointer") : None;
        if (!x->m_Hand)
        {
            x->m_Hand = g_Xlib.XCreateFontCursor(d, XC_hand2);
        }

        const char empty = 0;
        Pixmap pixmap = g_Xlib.XCreateBitmapFromData(d, Root(w), &empty, 1, 1);
        XColor color = {};
        x->m_Blank = g_Xlib.XCreatePixmapCursor(d, pixmap, pixmap, &color, &color, 0, 0);
        g_Xlib.XFreePixmap(d, pixmap);
        return true;
    }

}
