#!/usr/bin/env python3
"""Drag and drop between Burrow and a real Qt app, with real pointer input on a private display.

    python3 tests/e2e/run_dnd.py x11|wayland build/burrow [--shots DIR]

x11 needs Xvfb, xdotool and PyQt6. wayland needs kwin_wayland, PyQt6, a C compiler, wayland-scanner and
KDE's fake-input.xml (package plasma-wayland-protocols, or FAKE_INPUT_XML=path); it runs a nested,
invisible KWin with its own D-Bus session, so nothing shows up on your desktop.
"""
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time

MODE, BIN = sys.argv[1], os.path.abspath(sys.argv[2])
HERE = os.path.dirname(os.path.abspath(__file__))
SHOTS = os.path.abspath(sys.argv[sys.argv.index("--shots") + 1]) if "--shots" in sys.argv else None
if MODE == "wayland" and "BURROW_DND_BUS" not in os.environ:
    # Its own runtime folder too: services this bus starts must not touch the real session's.
    bus = tempfile.mkdtemp(prefix="burrow-dnd-bus-")
    session = subprocess.Popen(["dbus-run-session", "--", sys.executable, *sys.argv], start_new_session=True,
                               env=dict(os.environ, BURROW_DND_BUS="1", XDG_RUNTIME_DIR=bus))
    rc = session.wait()
    try:
        os.killpg(session.pid, signal.SIGKILL)  # portals and other services the bus started
    except ProcessLookupError:
        pass
    subprocess.run(["fusermount3", "-uq", f"{bus}/doc"])
    shutil.rmtree(bus, ignore_errors=True)
    sys.exit(rc)
if SHOTS:
    os.makedirs(SHOTS, exist_ok=True)

root = tempfile.mkdtemp(prefix="burrow-dnd-")
home, other = f"{root}/home", f"{root}/other"
for d in ("Alpha", "Beta"):
    os.makedirs(f"{home}/{d}")
os.makedirs(f"{other}/folder in")
for path, text in ((f"{home}/one file.txt", "1"), (f"{home}/two.txt", "2"), (f"{home}/zed.txt", "z"),
                   (f"{other}/from qt.txt", "qt"), (f"{other}/folder in/deep.txt", "deep")):
    with open(path, "w") as f:
        f.write(text)
run = f"{root}/run"
os.makedirs(run, mode=0o700)
state, peer_log = f"{root}/state.txt", f"{root}/peer.txt"
env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY", "QT_QPA_PLATFORMTHEME", "SDL_VIDEODRIVER", "SDL_VIDEO_DRIVER")}
env.update(HOME=home, XDG_CONFIG_HOME=f"{home}/.config", XDG_DATA_HOME=f"{home}/.local/share", XDG_CACHE_HOME=f"{home}/.cache",
           XDG_RUNTIME_DIR=run, BURROW_SIZE="800x600", BURROW_UI_STATE=state, BURROW_SCALE="1")
procs = []
log = open(f"{root}/log.txt", "w")


def start(cmd, **kw):
    p = subprocess.Popen(cmd, env=env, stderr=log, **{"stdout": log, **kw})
    procs.append(p)
    return p


def wait_for(cond, timeout=5.0):
    end = time.time() + timeout
    while time.time() < end:
        if cond():
            return True
        time.sleep(0.05)
    return bool(cond())


def read(path):
    try:
        with open(path) as f:
            return f.read()
    except OSError:
        return ""


if MODE == "x11":
    env.update(DISPLAY=":88", QT_QPA_PLATFORM="xcb", SDL_VIDEO_DRIVER="x11")
    start(["Xvfb", ":88", "-screen", "0", "1280x800x24", "-nolisten", "tcp"])
    time.sleep(1)

    def move(x, y):
        subprocess.run(["xdotool", "mousemove", str(x), str(y)], env=env)

    def button(down):
        subprocess.run(["xdotool", "mousedown" if down else "mouseup", "1"], env=env)

    def key(name, down):
        subprocess.run(["xdotool", "keydown" if down else "keyup", {"ctrl": "ctrl", "esc": "Escape"}[name]], env=env)

    def shot(name):
        if SHOTS:
            subprocess.run(["import", "-window", "root", f"{SHOTS}/x11-{name}.png"], env=env)
else:
    xml = os.environ.get("FAKE_INPUT_XML", "/usr/share/plasma-wayland-protocols/fake-input.xml")
    for kind, out in (("client-header", "fake-input-client.h"), ("private-code", "fake-input.c")):
        subprocess.run(["wayland-scanner", kind, xml, f"{root}/{out}"], check=True)
    subprocess.run(["cc", "-w", f"-I{root}", f"{HERE}/fake_input.c", f"{root}/fake-input.c", "-lwayland-client", "-lm", "-o", f"{root}/fake_input"], check=True)
    env.update(WAYLAND_DISPLAY="burrow-dnd", QT_QPA_PLATFORM="wayland", SDL_VIDEO_DRIVER="wayland", KWIN_WAYLAND_NO_PERMISSION_CHECKS="1",
               KWIN_SCREENSHOT_NO_PERMISSION_CHECKS="1")
    kw = dict(env)
    kw.pop("QT_QPA_PLATFORM"), kw.pop("WAYLAND_DISPLAY")
    procs.append(subprocess.Popen(["kwin_wayland", "--virtual", "--socket", "burrow-dnd", "--width", "1280", "--height", "800", "--no-lockscreen"],
                                  env=kw, stdout=log, stderr=log))
    wait_for(lambda: os.path.exists(f"{run}/burrow-dnd"), 15)
    time.sleep(1)
    fake = start([f"{root}/fake_input"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def tell(line):
        fake.stdin.write(line + "\n")
        fake.stdin.flush()
        fake.stdout.readline()

    def move(x, y):
        tell(f"move {x} {y}")

    def button(down):
        tell(f"button {int(down)}")

    def key(name, down):
        tell(f"key {dict(ctrl=29, esc=1)[name]} {int(down)}")

    def shot(name):
        if SHOTS:
            subprocess.run(["spectacle", "-b", "-n", "-f", "-p", "-o", f"{SHOTS}/wayland-{name}.png"], env=env, stdout=log, stderr=log, timeout=20)

app = start([BIN, home])
peer = start([sys.executable, f"{HERE}/dnd_peer.py", peer_log, f"{other}/from qt.txt", f"{other}/folder in"])
results = []


def check(name, ok):
    results.append(ok)
    print(("PASS " if ok else "FAIL ") + name + ("" if ok else "\n     window: " + read(state).replace("\n", " | ") + "\n     peer: " + read(peer_log).replace("\n", " | ")), flush=True)


def drag(a, b, before_drop=None):
    move(*a)
    time.sleep(0.2)
    button(True)
    time.sleep(0.15)
    for i in range(1, 13):
        move(a[0] + (b[0] - a[0]) * i // 12, a[1] + (b[1] - a[1]) * i // 12)
        time.sleep(0.04)
    move(b[0] + 1, b[1] + 1)
    time.sleep(0.3)
    if before_drop:
        before_drop()
    button(False)
    time.sleep(0.4)


try:
    wait_for(lambda: "path=" in read(state) and "ready" in read(peer_log), 15)
    if MODE == "x11":
        for name, x in (("^Burrow$", 0), ("^dndpeer$", 820)):
            wid = subprocess.run(["xdotool", "search", "--name", name], env=env, capture_output=True, text=True).stdout.split()
            for w in wid:
                subprocess.run(["xdotool", "windowmove", w, str(x), "0"], env=env)
    else:
        js = f"{root}/place.js"
        with open(js, "w") as f:
            f.write("""for (const w of workspace.windowList()) {
                if (w.caption == "Burrow") { w.noBorder = true; w.frameGeometry = {x: 0, y: 0, width: 800, height: 600}; }
                if (w.caption == "dndpeer") { w.noBorder = true; w.frameGeometry = {x: 820, y: 0, width: 400, height: 600}; }
            }""")
        for args in (["/Scripting", "org.kde.kwin.Scripting.loadScript", f"string:{js}"], ["/Scripting", "org.kde.kwin.Scripting.start"]):
            subprocess.run(["dbus-send", "--session", "--print-reply", "--dest=org.kde.KWin", *args], env=env, stdout=log, stderr=log)
    time.sleep(1.5)
    shot("start")

    # Find the rows by clicking down the list; folders come first.
    rows = {}
    for y in range(100, 420, 8):
        move(420, y)
        button(True), button(False)
        time.sleep(0.12)
        for line in read(state).splitlines():
            if line.startswith("selected=") and line.count(";") == 1:
                rows.setdefault(os.path.basename(line[9:-1]), y + 8)
        if "zed.txt" in rows:
            break
    print("rows:", rows, flush=True)
    check("rows found", {"Alpha", "Beta", "one file.txt", "two.txt", "zed.txt"} <= set(rows))
    row = lambda n: (420, rows[n])
    target, source, empty = (1020, 450), (1020, 150), (420, 560)

    drag(row("one file.txt"), target, lambda: shot("out"))
    check("drag out: the other app gets the file", wait_for(lambda: f"drop {home}/one file.txt" in read(peer_log)))
    check("drag out leaves the file here", os.path.exists(f"{home}/one file.txt"))
    check("drag state is cleared", wait_for(lambda: "drag= external=0 system=0" in read(state)))

    move(*row("one file.txt"))
    button(True), button(False)
    time.sleep(0.6)
    key("ctrl", True)
    move(*row("two.txt"))
    button(True), button(False)
    time.sleep(0.2)
    key("ctrl", False)
    before = read(peer_log).count("drop ")
    drag(row("two.txt"), target)
    check("drag out two selected files", wait_for(lambda: read(peer_log).count("drop ") == before + 2))

    drag(source, empty, lambda: shot("in"))
    check("drop in: file copied to the open folder", wait_for(lambda: read(f"{home}/from qt.txt") == "qt"))
    check("drop in: folder copied with its contents", wait_for(lambda: read(f"{home}/folder in/deep.txt") == "deep"))
    check("drop in keeps the original", os.path.exists(f"{other}/from qt.txt"))
    time.sleep(0.6)

    drag(source, row("Alpha"), lambda: shot("in-folder"))
    check("drop in on a folder row", wait_for(lambda: read(f"{home}/Alpha/from qt.txt") == "qt" and read(f"{home}/Alpha/folder in/deep.txt") == "deep"))

    # Leaving without dropping must not copy anything later.
    count = sum(len(f) for _, _, f in os.walk(home + "/Beta"))
    move(*source)
    button(True)
    for p in ((1000, 170), (900, 200), row("Beta"), (430, rows["Beta"] + 2), (900, 200), source):
        move(*p)
        time.sleep(0.12)
    check("leaving the window ends the hover", wait_for(lambda: "drag= external=0" in read(state)))
    button(False)
    time.sleep(0.3)
    move(*row("Beta"))
    time.sleep(0.5)
    check("nothing is copied after leaving", sum(len(f) for _, _, f in os.walk(home + "/Beta")) == count)

    # Rows moved down by the new folder; the first two are still Alpha and Beta.
    rows2 = {}
    for y in range(rows["Beta"], 500, 8):
        move(420, y)
        button(True), button(False)
        time.sleep(0.12)
        for line in read(state).splitlines():
            if line.startswith("selected=") and line.count(";") == 1:
                rows2.setdefault(os.path.basename(line[9:-1]), y + 8)
        if "zed.txt" in rows2:
            break
    check("rows found again", {"two.txt", "zed.txt", "one file.txt"} <= set(rows2))
    drag((420, rows2["zed.txt"]), row("Beta"), lambda: shot("inside"))
    check("inside the window: drag moves", wait_for(lambda: os.path.exists(f"{home}/Beta/zed.txt") and not os.path.exists(f"{home}/zed.txt")))
    time.sleep(0.6)
    drag((420, rows2["two.txt"]), row("Alpha"), lambda: (key("ctrl", True), time.sleep(0.3)))
    key("ctrl", False)
    check("inside the window: Ctrl copies", wait_for(lambda: os.path.exists(f"{home}/Alpha/two.txt")) and os.path.exists(f"{home}/two.txt"))

    # Out over the other app and back in again, then drop on a folder.
    a = (420, rows2["one file.txt"])
    before = read(peer_log).count("drop ")
    move(*a)
    button(True)
    for p in ((500, 300), (700, 350), target, (1030, 440), (700, 350), row("Beta"), (424, rows["Beta"] + 2)):
        move(*p)
        time.sleep(0.2)
    button(False)
    check("out and back in: drops here, moved", wait_for(lambda: os.path.exists(f"{home}/Beta/one file.txt") and not os.path.exists(f"{home}/one file.txt")))
    check("out and back in: nothing dropped on the other app", read(peer_log).count("drop ") == before)
    time.sleep(0.6)

    # Esc cancels.
    move(420, rows2["one file.txt"])
    button(True), button(False)
    time.sleep(0.6)
    if MODE == "x11":  # no window manager here to give the clicked window the keyboard
        subprocess.run(["xdotool", "search", "--name", "^Burrow$", "windowfocus"], env=env)
    drag((420, rows["Beta"]), row("Alpha"), lambda: (key("esc", True), key("esc", False), time.sleep(0.3)))
    time.sleep(0.4)
    check("Esc cancels the drag", os.path.isdir(f"{home}/Beta") and "drag= " in read(state))
    check("both apps still running", app.poll() is None and peer.poll() is None)
finally:
    for p in reversed(procs):
        p.terminate()
        try:
            p.wait(timeout=5)
        except subprocess.TimeoutExpired:
            p.kill()
    subprocess.run(["pkill", "-f", f"{BIN} daemon"])
    log.close()
print(f"\n{sum(results)}/{len(results)} passed ({MODE})")
if all(results):
    shutil.rmtree(root, ignore_errors=True)
else:
    print("kept:", root)
sys.exit(0 if all(results) else 1)
