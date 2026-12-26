#include "platform/dragout.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_system.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstring>
#include <thread>

#include "fs/fmt.h"

#ifdef BURROW_WAYLAND
#include <wayland-client.h>
#endif
#ifdef BURROW_X11
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#endif

namespace dragout {
namespace {

SDL_Window* gWindow = nullptr;
Backend gBackend = Backend::Off;

// Only text/uri-list is offered: SDL (Burrow itself, games, other SDL apps) reads the plain-text
// version instead when there is one, and then finds no files in it.
std::string uriList(const std::vector<std::string>& paths) {
    std::string s;
    for (auto& p : paths) s += burrow::fs::toFileUri(p) + "\r\n";
    return s;
}

#ifdef BURROW_WAYLAND
// ---------------------------------------------------------------- Wayland

struct Wl {
    wl_display* display = nullptr;
    wl_event_queue* queue = nullptr;  // registry + pointer, dispatched by pump() on the main thread
    wl_registry* registry = nullptr;
    wl_seat* seat = nullptr;
    wl_pointer* pointer = nullptr;
    wl_compositor* compositor = nullptr;
    wl_shm* shm = nullptr;
    wl_data_device_manager* manager = nullptr;
    uint32_t pressSerial = 0;  // start_drag needs the serial of the button press that began it
    bool pressed = false;
} wl;

// One drag. Its source lives on its own queue, served by a thread: when files are dropped back on
// Burrow, SDL blocks the main thread reading the data that this side has to write.
struct WlDrag {
    wl_event_queue* queue = nullptr;
    wl_data_source* source = nullptr;
    wl_surface* icon = nullptr;
    wl_buffer* buffer = nullptr;
    std::string uris;
    std::atomic<bool> held{true}, done{false}, stop{false};
    std::thread thread;
};
WlDrag* gWlDrag = nullptr;

void wakeLoop() {
    SDL_Event e{};
    e.type = SDL_EVENT_USER;  // any event makes the main loop run once more
    SDL_PushEvent(&e);
}

void writeAll(int fd, const std::string& s) {
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    size_t at = 0;
    while (at < s.size()) {
        ssize_t n = write(fd, s.data() + at, s.size() - at);
        if (n > 0) {
            at += size_t(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        pollfd p{fd, POLLOUT, 0};
        if (n < 0 && errno == EAGAIN && poll(&p, 1, 3000) > 0 && !(p.revents & (POLLERR | POLLHUP))) continue;
        break;
    }
    close(fd);
}

const wl_data_source_listener kSourceListener = {
    [](void*, wl_data_source*, const char*) {},  // which type the app under the pointer takes
    [](void* d, wl_data_source*, const char*, int32_t fd) { writeAll(fd, static_cast<WlDrag*>(d)->uris); },
    [](void* d, wl_data_source*) {  // cancelled
        auto* w = static_cast<WlDrag*>(d);
        w->held = false;
        w->done = true;
        wakeLoop();
    },
    [](void* d, wl_data_source*) {  // dropped; the target may still ask for the data
        static_cast<WlDrag*>(d)->held = false;
        wakeLoop();
    },
    [](void* d, wl_data_source*) { static_cast<WlDrag*>(d)->done = true; },
    [](void*, wl_data_source*, uint32_t) {},  // chosen action: the target does the copy or move itself
};

// The seat is bound at version 1, so later events (frame, axis_source...) are never sent.
const wl_pointer_listener kPointerListener = [] {
    wl_pointer_listener l{};
    l.enter = [](void*, wl_pointer*, uint32_t, wl_surface*, wl_fixed_t, wl_fixed_t) {};
    l.leave = [](void*, wl_pointer*, uint32_t, wl_surface*) { wl.pressed = false; };
    l.motion = [](void*, wl_pointer*, uint32_t, wl_fixed_t, wl_fixed_t) {};
    l.button = [](void*, wl_pointer*, uint32_t serial, uint32_t, uint32_t button, uint32_t state) {
        if (button != 0x110) return;  // BTN_LEFT
        wl.pressed = state == WL_POINTER_BUTTON_STATE_PRESSED;
        if (wl.pressed) wl.pressSerial = serial;
    };
    l.axis = [](void*, wl_pointer*, uint32_t, uint32_t, wl_fixed_t) {};
    return l;
}();

const wl_seat_listener kSeatListener = {
    [](void*, wl_seat* seat, uint32_t caps) {
        bool has = caps & WL_SEAT_CAPABILITY_POINTER;
        if (has && !wl.pointer) {
            wl.pointer = wl_seat_get_pointer(seat);
            wl_pointer_add_listener(wl.pointer, &kPointerListener, nullptr);
        } else if (!has && wl.pointer) {
            wl_pointer_destroy(wl.pointer);
            wl.pointer = nullptr;
            wl.pressed = false;
        }
    },
    [](void*, wl_seat*, const char*) {},
};

const wl_registry_listener kRegistryListener = {
    [](void*, wl_registry* r, uint32_t name, const char* iface, uint32_t version) {
        if (!std::strcmp(iface, wl_seat_interface.name) && !wl.seat) {
            wl.seat = static_cast<wl_seat*>(wl_registry_bind(r, name, &wl_seat_interface, 1));
            wl_seat_add_listener(wl.seat, &kSeatListener, nullptr);
        } else if (!std::strcmp(iface, wl_compositor_interface.name) && version >= 3) {
            wl.compositor = static_cast<wl_compositor*>(wl_registry_bind(r, name, &wl_compositor_interface, 3));
        } else if (!std::strcmp(iface, wl_shm_interface.name)) {
            wl.shm = static_cast<wl_shm*>(wl_registry_bind(r, name, &wl_shm_interface, 1));
        } else if (!std::strcmp(iface, wl_data_device_manager_interface.name) && version >= 3) {
            wl.manager =
                static_cast<wl_data_device_manager*>(wl_registry_bind(r, name, &wl_data_device_manager_interface, 3));
        }
    },
    [](void*, wl_registry*, uint32_t) {},
};

// The same object, but whatever it creates reports to `q` (set before creation, so no event is lost).
template <class T>
T* onQueue(T* proxy, wl_event_queue* q) {
    T* w = static_cast<T*>(wl_proxy_create_wrapper(proxy));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(w), q);
    return w;
}

bool wlInit() {
    wl.display = static_cast<wl_display*>(
        SDL_GetPointerProperty(SDL_GetWindowProperties(gWindow), SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr));
    if (!wl.display) return false;
    wl.queue = wl_display_create_queue(wl.display);
    wl_display* d = onQueue(wl.display, wl.queue);
    wl.registry = wl_display_get_registry(d);
    wl_proxy_wrapper_destroy(d);
    wl_registry_add_listener(wl.registry, &kRegistryListener, nullptr);
    wl_display_roundtrip_queue(wl.display, wl.queue);  // globals
    wl_display_roundtrip_queue(wl.display, wl.queue);  // seat capabilities
    return wl.seat && wl.manager;
}

void wlEndDrag() {
    if (!gWlDrag) return;
    WlDrag* w = gWlDrag;
    gWlDrag = nullptr;
    w->stop = true;
    w->thread.join();
    wl_data_source_destroy(w->source);
    if (w->icon) wl_surface_destroy(w->icon);
    if (w->buffer) wl_buffer_destroy(w->buffer);
    wl_event_queue_destroy(w->queue);
    wl_display_flush(wl.display);
    delete w;
}

void wlShutdown() {
    wlEndDrag();
    if (wl.pointer) wl_pointer_destroy(wl.pointer);
    if (wl.seat) wl_seat_destroy(wl.seat);
    if (wl.compositor) wl_compositor_destroy(wl.compositor);
    if (wl.shm) wl_shm_destroy(wl.shm);
    if (wl.manager) wl_data_device_manager_destroy(wl.manager);
    if (wl.registry) wl_registry_destroy(wl.registry);
    if (wl.queue) wl_event_queue_destroy(wl.queue);
    wl = Wl{};
}

void wlMakeIcon(WlDrag* w, const Icon& ic) {
    if (!wl.compositor || !wl.shm || ic.px.empty()) return;
    // The card's distance to the pointer is transparent padding: placing the icon with an attach
    // offset is not handled the same way by every compositor.
    int s = ic.scale, pw = ic.w * s, ph = ic.h * s, ox = ic.offX * s, oy = ic.offY * s;
    int W = pw + ox, H = ph + oy;
    size_t bytes = size_t(W) * size_t(H) * 4;
    int fd = memfd_create("burrow-drag", MFD_CLOEXEC);
    if (fd < 0) return;
    void* m = ftruncate(fd, off_t(bytes)) == 0 ? mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    if (m != MAP_FAILED) {  // a new memfd is all zero = transparent
        for (int y = 0; y < ph; ++y)
            std::memcpy(static_cast<uint32_t*>(m) + size_t(y + oy) * size_t(W) + ox, &ic.px[size_t(y) * size_t(pw)], size_t(pw) * 4);
        munmap(m, bytes);
        wl_shm_pool* pool = wl_shm_create_pool(wl.shm, fd, int32_t(bytes));
        w->buffer = wl_shm_pool_create_buffer(pool, 0, W, H, W * 4, WL_SHM_FORMAT_ARGB8888);
        wl_shm_pool_destroy(pool);
        w->icon = wl_compositor_create_surface(wl.compositor);
    }
    close(fd);
}

void wlServe(WlDrag* w) {
    while (!w->stop) {
        while (wl_display_prepare_read_queue(wl.display, w->queue) != 0) wl_display_dispatch_queue_pending(wl.display, w->queue);
        wl_display_flush(wl.display);
        pollfd p{wl_display_get_fd(wl.display), POLLIN, 0};
        if (poll(&p, 1, 50) > 0 && (p.revents & POLLIN)) wl_display_read_events(wl.display);
        else wl_display_cancel_read(wl.display);
        if (wl_display_dispatch_queue_pending(wl.display, w->queue) < 0) {  // the connection is gone
            w->held = false;
            w->done = true;
            return;
        }
    }
}

bool wlBegin(const std::vector<std::string>& paths, const Icon& icon) {
    wl_display_dispatch_queue_pending(wl.display, wl.queue);
    auto* surface = static_cast<wl_surface*>(
        SDL_GetPointerProperty(SDL_GetWindowProperties(gWindow), SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr));
    if (!wl.pressed || !surface) return false;
    wlEndDrag();
    auto* w = new WlDrag;
    w->uris = uriList(paths);
    w->queue = wl_display_create_queue(wl.display);
    auto* m = onQueue(wl.manager, w->queue);
    w->source = wl_data_device_manager_create_data_source(m);
    wl_proxy_wrapper_destroy(m);
    wl_data_source_add_listener(w->source, &kSourceListener, w);
    wl_data_source_offer(w->source, "text/uri-list");
    wl_data_source_set_actions(w->source, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY | WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE |
                                              WL_DATA_DEVICE_MANAGER_DND_ACTION_ASK);
    wlMakeIcon(w, icon);
    // The data device goes away again at once: some compositors send clipboard and drop events to
    // only one device per app, and that has to stay SDL's.
    wl_data_device* dev = wl_data_device_manager_get_data_device(wl.manager, wl.seat);
    wl_data_device_start_drag(dev, w->source, surface, w->icon, wl.pressSerial);
    if (w->icon) {
        wl_surface_set_buffer_scale(w->icon, icon.scale);
        wl_surface_attach(w->icon, w->buffer, 0, 0);
        wl_surface_damage(w->icon, 0, 0, INT32_MAX, INT32_MAX);
        wl_surface_commit(w->icon);
    }
    wl_data_device_release(dev);
    wl_display_flush(wl.display);
    wl.pressed = false;
    gWlDrag = w;
    w->thread = std::thread(wlServe, w);
    return true;
}
#endif  // BURROW_WAYLAND

#ifdef BURROW_X11
// ---------------------------------------------------------------- X11 (XDND version 5)

struct X {
    Display* d = nullptr;
    Window self = 0, root = 0, source = 0, icon = 0;
    Atom aware, proxy, selection, enter, position, status, leave, drop, finished, copy, move, actionList, uriList, targets;
    std::string uris;
    bool active = false;      // button held
    bool serving = false;     // dropped: the target may still be reading
    Window target = 0, msgTo = 0;  // app window under the pointer, and where its messages go (XdndProxy)
    int version = 5;
    bool waiting = false, accepted = false, dropPending = false;
    int px = 0, py = 0, sentX = -1, sentY = -1;
    Uint64 deadline = 0;      // give up waiting for a target that went silent
    int offX = 0, offY = 0;
} x;

// Windows of other apps can vanish between two requests; Xlib's default handler would exit().
struct Quiet {
    XErrorHandler old;
    Quiet() { XSync(x.d, False), old = XSetErrorHandler([](Display*, XErrorEvent*) { return 0; }); }
    ~Quiet() { XSync(x.d, False), XSetErrorHandler(old); }
};

bool readProp(Window w, Atom prop, Atom type, unsigned long& out) {
    Atom t = 0;
    int fmt = 0;
    unsigned long n = 0, left = 0;
    unsigned char* data = nullptr;
    bool ok = XGetWindowProperty(x.d, w, prop, 0, 1, False, type, &t, &fmt, &n, &left, &data) == Success && t == type && fmt == 32 && n;
    if (ok) out = *reinterpret_cast<unsigned long*>(data);
    if (data) XFree(data);
    return ok;
}

void send(Atom type, long l1 = 0, long l2 = 0, long l3 = 0, long l4 = 0) {
    XEvent e{};
    e.xclient.type = ClientMessage;
    e.xclient.window = x.target;
    e.xclient.message_type = type;
    e.xclient.format = 32;
    long l[5] = {long(x.source), l1, l2, l3, l4};
    std::memcpy(e.xclient.data.l, l, sizeof l);
    XSendEvent(x.d, x.msgTo, False, NoEventMask, &e);
}

void sendPosition() {
    x.sentX = x.px;
    x.sentY = x.py;
    x.waiting = true;
    send(x.position, 0, (long(x.px) << 16) | (x.py & 0xffff), CurrentTime,
         long(SDL_GetModState() & SDL_KMOD_SHIFT ? x.move : x.copy));
}

void stopServing() {
    x.serving = x.dropPending = false;
    x.target = 0;
}

void sendDrop() {
    x.dropPending = false;
    if (x.accepted) {
        send(x.drop, 0, CurrentTime);
        x.deadline = SDL_GetTicks() + 10000;
    } else {
        send(x.leave);
        stopServing();
    }
}

bool x11Hook(void*, XEvent* e) {
    if (!x.source || e->xany.window != x.source) return true;
    Quiet q;
    if (e->type == SelectionRequest) {
        const XSelectionRequestEvent& r = e->xselectionrequest;
        XEvent n{};
        n.xselection.type = SelectionNotify;
        n.xselection.requestor = r.requestor;
        n.xselection.selection = r.selection;
        n.xselection.target = r.target;
        n.xselection.time = r.time;
        Atom prop = r.property ? r.property : r.target;
        if (r.target == x.targets) {
            Atom list[] = {x.targets, x.uriList};
            XChangeProperty(x.d, r.requestor, prop, XA_ATOM, 32, PropModeReplace, reinterpret_cast<unsigned char*>(list), 2);
            n.xselection.property = prop;
        } else if (r.target == x.uriList) {
            XChangeProperty(x.d, r.requestor, prop, x.uriList, 8, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(x.uris.data()), int(x.uris.size()));
            n.xselection.property = prop;
        }
        XSendEvent(x.d, r.requestor, False, NoEventMask, &n);
    } else if (e->type == ClientMessage && Window(e->xclient.data.l[0]) == x.target && x.target) {
        if (e->xclient.message_type == x.status) {
            x.waiting = false;
            x.accepted = e->xclient.data.l[1] & 1;
            if (x.dropPending) sendDrop();
            else if (x.active && (x.px != x.sentX || x.py != x.sentY)) sendPosition();
        } else if (e->xclient.message_type == x.finished) {
            stopServing();
        }
    }
    return false;
}

bool x11Init() {
    SDL_PropertiesID p = SDL_GetWindowProperties(gWindow);
    x.d = static_cast<Display*>(SDL_GetPointerProperty(p, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr));
    x.self = Window(SDL_GetNumberProperty(p, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    if (!x.d || !x.self) return false;
    XWindowAttributes wa;
    if (!XGetWindowAttributes(x.d, x.self, &wa)) return false;
    x.root = wa.root;
    auto atom = [](const char* n) { return XInternAtom(x.d, n, False); };
    x.aware = atom("XdndAware");
    x.proxy = atom("XdndProxy");
    x.selection = atom("XdndSelection");
    x.enter = atom("XdndEnter");
    x.position = atom("XdndPosition");
    x.status = atom("XdndStatus");
    x.leave = atom("XdndLeave");
    x.drop = atom("XdndDrop");
    x.finished = atom("XdndFinished");
    x.copy = atom("XdndActionCopy");
    x.move = atom("XdndActionMove");
    x.actionList = atom("XdndActionList");
    x.uriList = atom("text/uri-list");
    x.targets = atom("TARGETS");
    XSetWindowAttributes a{};
    a.override_redirect = True;
    x.source = XCreateWindow(x.d, x.root, -10, -10, 1, 1, 0, 0, InputOnly, nullptr, CWOverrideRedirect, &a);
    Atom actions[] = {x.copy, x.move};
    XChangeProperty(x.d, x.source, x.actionList, XA_ATOM, 32, PropModeReplace, reinterpret_cast<unsigned char*>(actions), 2);
    SDL_SetX11EventHook(x11Hook, nullptr);
    return true;
}

void x11HideIcon() {
    if (x.icon) XUnmapWindow(x.d, x.icon);
}

void x11MakeIcon(const Icon& ic) {
    if (x.icon) XDestroyWindow(x.d, x.icon);
    x.icon = 0;
    XVisualInfo vi;
    if (ic.px.empty() || !XMatchVisualInfo(x.d, DefaultScreen(x.d), 32, TrueColor, &vi)) return;
    int w = ic.w * ic.scale, h = ic.h * ic.scale;
    XSetWindowAttributes a{};
    a.override_redirect = True;
    a.colormap = XCreateColormap(x.d, x.root, vi.visual, AllocNone);
    Pixmap pm = XCreatePixmap(x.d, x.root, unsigned(w), unsigned(h), 32);
    XImage* im = XCreateImage(x.d, vi.visual, 32, ZPixmap, 0, reinterpret_cast<char*>(const_cast<uint32_t*>(ic.px.data())),
                              unsigned(w), unsigned(h), 32, w * 4);
    if (im) {
        const uint32_t probe = 1;
        im->byte_order = *reinterpret_cast<const char*>(&probe) ? LSBFirst : MSBFirst;
        GC gc = XCreateGC(x.d, pm, 0, nullptr);
        XPutImage(x.d, pm, gc, im, 0, 0, 0, 0, unsigned(w), unsigned(h));
        XFreeGC(x.d, gc);
        im->data = nullptr;  // the pixels belong to the caller
        XDestroyImage(im);
    }
    a.background_pixmap = pm;
    x.icon = XCreateWindow(x.d, x.root, -w, -h, unsigned(w), unsigned(h), 0, 32, InputOutput, vi.visual,
                           CWOverrideRedirect | CWColormap | CWBackPixmap | CWBorderPixel, &a);
    XFreePixmap(x.d, pm);
    XFreeColormap(x.d, a.colormap);
    x.offX = ic.offX * ic.scale;
    x.offY = ic.offY * ic.scale;
}

bool x11Begin(const std::vector<std::string>& paths, const Icon& icon) {
    Quiet q;
    x.uris = uriList(paths);
    x.serving = x.dropPending = x.waiting = x.accepted = false;
    x.target = 0;
    XSetSelectionOwner(x.d, x.selection, x.source, CurrentTime);
    x11MakeIcon(icon);
    x.active = true;
    return true;
}

bool x11Track() {
    if (!x.active) return false;
    Quiet q;
    Window r, child, target = 0, msgTo = 0;
    int wx, wy;
    unsigned mask;
    unsigned long version = 0;
    if (!XQueryPointer(x.d, x.root, &r, &child, &x.px, &x.py, &wx, &wy, &mask)) return false;
    bool self = false;
    for (Window w = x.root; XTranslateCoordinates(x.d, x.root, w, x.px, x.py, &wx, &wy, &child) && child; w = child) {
        if (child == x.self) {
            self = true;
            break;
        }
        unsigned long pr = 0, prSelf = 0;
        Window to = child;
        if (readProp(child, x.proxy, XA_WINDOW, pr) && readProp(pr, x.proxy, XA_WINDOW, prSelf) && prSelf == pr) to = Window(pr);
        if (readProp(to, x.aware, XA_ATOM, version)) {
            target = child;
            msgTo = to;
            break;
        }
    }
    if (target != x.target) {
        if (x.target) send(x.leave);
        x.target = target;
        x.msgTo = msgTo;
        x.waiting = x.accepted = false;
        x.sentX = x.sentY = -1;
        if (target) {
            x.version = int(version < 5 ? version : 5);
            send(x.enter, long(x.version) << 24, long(x.uriList));
        }
    }
    if (x.target && !x.waiting && (x.px != x.sentX || x.py != x.sentY)) sendPosition();
    if (self) x11HideIcon();
    else if (x.icon) {
        XMoveWindow(x.d, x.icon, x.px + x.offX, x.py + x.offY);
        XMapRaised(x.d, x.icon);
    }
    return !self;
}

void x11Release() {
    if (!x.active) return;
    Quiet q;
    x11HideIcon();
    x.active = false;
    if (!x.target) return;
    x.serving = true;
    x.deadline = SDL_GetTicks() + 3000;
    if (x.waiting) x.dropPending = true;  // drop as soon as the target has answered
    else sendDrop();
}

void x11Cancel() {
    if (!x.active) return;
    Quiet q;
    x11HideIcon();
    if (x.target) send(x.leave);
    x.target = 0;
    x.active = false;
}

void x11Shutdown() {
    x11Cancel();
    SDL_SetX11EventHook(nullptr, nullptr);
    if (x.icon) XDestroyWindow(x.d, x.icon);
    if (x.source) XDestroyWindow(x.d, x.source);
    x = X{};
}
#endif  // BURROW_X11

}  // namespace

void init(SDL_Window* window) {
    gWindow = window;
    const char* driver = SDL_GetCurrentVideoDriver();
    if (!driver) return;
#ifdef BURROW_WAYLAND
    if (!std::strcmp(driver, "wayland") && wlInit()) gBackend = Backend::Wayland;
#endif
#ifdef BURROW_X11
    if (!std::strcmp(driver, "x11") && x11Init()) gBackend = Backend::X11;
#endif
}

void shutdown() {
#ifdef BURROW_WAYLAND
    if (wl.display) wlShutdown();
#endif
#ifdef BURROW_X11
    if (gBackend == Backend::X11) x11Shutdown();
#endif
    gBackend = Backend::Off;
}

Backend backend() { return gBackend; }

void pump() {
#ifdef BURROW_WAYLAND
    if (gBackend == Backend::Wayland) {
        wl_display_dispatch_queue_pending(wl.display, wl.queue);
        if (gWlDrag && gWlDrag->done) wlEndDrag();
    }
#endif
#ifdef BURROW_X11
    if (gBackend == Backend::X11 && x.serving && SDL_GetTicks() > x.deadline) stopServing();
#endif
}

bool begin(const std::vector<std::string>& paths, const Icon& icon) {
#ifdef BURROW_WAYLAND
    if (gBackend == Backend::Wayland) return wlBegin(paths, icon);
#endif
#ifdef BURROW_X11
    if (gBackend == Backend::X11) return x11Begin(paths, icon);
#endif
    return false;
}

bool active() {
#ifdef BURROW_WAYLAND
    if (gBackend == Backend::Wayland) return gWlDrag && gWlDrag->held;
#endif
#ifdef BURROW_X11
    if (gBackend == Backend::X11) return x.active;
#endif
    return false;
}

bool track() {
#ifdef BURROW_X11
    if (gBackend == Backend::X11) return x11Track();
#endif
    return false;
}

void release() {
#ifdef BURROW_X11
    if (gBackend == Backend::X11) x11Release();
#endif
}

void cancel() {
#ifdef BURROW_X11
    if (gBackend == Backend::X11) x11Cancel();
#endif
}

}  // namespace dragout
