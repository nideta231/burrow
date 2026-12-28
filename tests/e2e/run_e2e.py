#!/usr/bin/env python3
"""End-to-end test with real key presses: starts Burrow on a private X server (Xvfb) inside a
throw-away home folder, drives it with xdotool and checks what happened on disk.

    python3 tests/e2e/run_e2e.py build/burrow [--shots DIR]

Needs: Xvfb, xdotool, ImageMagick `import` (screenshots, optional).
"""
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time

BIN = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build/burrow")
SHOTS = None
if "--shots" in sys.argv:
    SHOTS = os.path.abspath(sys.argv[sys.argv.index("--shots") + 1])
    os.makedirs(SHOTS, exist_ok=True)

root = tempfile.mkdtemp(prefix="burrow-e2e-")
home = os.path.join(root, "home")
for d in ["Documents/Invoices", "Downloads", "Pictures", "Music", "Projects/app/src"]:
    os.makedirs(os.path.join(home, d))
files = {
    "report-q4.pdf": b"%PDF-1.4 demo",
    "notes.txt": b"meeting notes: the quarterly budget is approved\n",
    "Documents/Invoices/invoice-2026-11.pdf": b"%PDF-1.4",
    "Documents/Invoices/invoice-2026-12.pdf": b"%PDF-1.4",
    "Documents/plan.md": b"# Plan\nbudget review on friday\n",
    "Projects/app/src/main.cpp": b"int main() { return 0; }\n",
    "Downloads/photo.jpg": b"\xff\xd8\xff",
    "Downloads/big.iso": b"\0" * 3_000_000,
}
for rel, data in files.items():
    with open(os.path.join(home, rel), "wb") as f:
        f.write(data)

env = dict(os.environ)
env.update(HOME=home, XDG_CONFIG_HOME=f"{home}/.config", XDG_DATA_HOME=f"{home}/.local/share",
           XDG_CACHE_HOME=f"{home}/.cache", XDG_RUNTIME_DIR=f"{root}/run", DISPLAY=":187",
           BURROW_SIZE="1280x800", TERMINAL="true", BURROW_UI_STATE=os.path.join(root, "ui-state.txt"))
os.makedirs(env["XDG_RUNTIME_DIR"], mode=0o700)
os.makedirs(f"{home}/.config/burrow")
# A stand-in default app: "opening" a PDF or text file just records the path (no real viewer starts).
os.makedirs(f"{home}/.local/share/applications")
opened_log = os.path.join(root, "opened.txt")
viewer = os.path.join(root, "viewer.sh")
with open(viewer, "w") as f:
    f.write(f'#!/bin/sh\necho "$1" >> "{opened_log}"\n')
os.chmod(viewer, 0o755)
with open(f"{home}/.local/share/applications/burrow-e2e-viewer.desktop", "w") as f:
    f.write(f"[Desktop Entry]\nType=Application\nName=E2E Viewer\nExec={viewer} %f\nMimeType=application/pdf;text/plain;\n")
with open(f"{home}/.config/mimeapps.list", "w") as f:
    f.write("[Default Applications]\napplication/pdf=burrow-e2e-viewer.desktop\ntext/plain=burrow-e2e-viewer.desktop\n")
with open(f"{home}/.config/burrow/index.conf", "w") as f:
    f.write(f"root = {home}\n")

xvfb = subprocess.Popen(["Xvfb", ":187", "-screen", "0", "1280x800x24", "-nolisten", "tcp"],
                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
time.sleep(0.8)
log = open(os.path.join(root, "burrow.log"), "w")
app = subprocess.Popen([BIN, home], env=env, stdout=log, stderr=subprocess.STDOUT)
results = []
step_no = [0]


def xdo(*args):
    subprocess.run(["xdotool", *args], env=env, check=False)


def key(*keys):
    for k in keys:
        # Combos are sent as separate steps (modifiers down, key, modifiers up) with small gaps:
        # `xdotool key ctrl+z` sends all four events within microseconds, and under load the window
        # sometimes saw the letter without the modifier.
        *mods, last = k.split("+")
        for m in mods:
            xdo("keydown", m)
        if mods:
            time.sleep(0.05)
        xdo("key", "--delay", "60", last)
        if mods:
            time.sleep(0.05)
        for m in reversed(mods):
            xdo("keyup", m)
        time.sleep(0.25)


def typ(text):
    xdo("type", "--delay", "60", text)
    time.sleep(0.5)


def shot(name):
    if not SHOTS:
        return
    step_no[0] += 1
    subprocess.run(["import", "-window", "root", os.path.join(SHOTS, f"{step_no[0]:02d}-{name}.png")], env=env)


def ui_state():
    try:
        with open(env["BURROW_UI_STATE"]) as f:
            return f.read().strip().replace("\n", " | ")
    except OSError:
        return "(no state file)"


def check(name, ok, detail=""):
    if app.poll() is not None and name != "window started":
        # The state file still shows the last frame before a crash: never test against that.
        print(f"FAIL {name}: Burrow is gone (exit {app.returncode})", flush=True)
        results.append((name, False, "crashed"))
        raise SystemExit(1)
    if not ok:
        detail = (detail + "  " if detail else "") + "window: " + ui_state()
    results.append((name, ok, detail))
    print(("PASS " if ok else "FAIL ") + name + (f"  ({detail})" if detail else ""), flush=True)


def wait_for(cond, timeout=4.0):
    end = time.time() + timeout
    while time.time() < end:
        if cond():
            return True
        time.sleep(0.1)
    return cond()


def p(rel):
    return os.path.join(home, rel)


def trash_files():
    d = f"{home}/.local/share/Trash/files"
    return sorted(os.listdir(d)) if os.path.isdir(d) else []


def rss_kb(pid):
    try:
        with open(f"/proc/{pid}/status") as f:
            for line in f:
                if line.startswith("VmRSS:"):
                    return int(line.split()[1])
    except OSError:
        return 0
    return 0


try:
    # Wait for the window and its first listing (a slow CI runner can take several seconds).
    wid = []
    for _ in range(150):
        wid = subprocess.run(["xdotool", "search", "--name", "^Burrow$"], env=env, capture_output=True, text=True).stdout.split()
        if wid and "path=" + home + "\n" in (open(env["BURROW_UI_STATE"]).read() if os.path.exists(env["BURROW_UI_STATE"]) else ""):
            break
        time.sleep(0.1)
    if wid:
        xdo("windowmove", wid[0], "0", "0")  # no window manager on Xvfb
        time.sleep(0.3)
        # Keyboard focus without a click: a click can land on a row (and a tap opens it at phone width).
        xdo("windowfocus", "--sync", wid[0])
    else:
        xdo("mousemove", "700", "600")
        xdo("click", "1")
    time.sleep(0.3)
    shot("start")
    check("window started", app.poll() is None)

    # New folder: Ctrl+Shift+N, type the name, Enter submits (Enter in the last field).
    # The dialog must be up before typing, or the letters go to type-ahead in the list ("Alpha" + Enter
    # would open Pictures). The very first key after focusing an Xvfb window is sometimes lost: retry.
    for _ in range(3):
        key("ctrl+shift+n")
        if wait_for(lambda: "namedlg=1" in open(env["BURROW_UI_STATE"]).read(), 2.0):
            break
    time.sleep(0.2)
    key("ctrl+a")
    typ("Alpha")
    key("Return")
    check("new folder with Enter", wait_for(lambda: os.path.isdir(p("Alpha"))))
    shot("new-folder")

    # Type-ahead selects, F2 renames with the name (not the extension) selected, Enter keeps it.
    key("Escape")
    typ("rep")
    key("F2")
    typ("summary")
    key("Return")
    check("rename keeps extension", wait_for(lambda: os.path.exists(p("summary.pdf"))), str(sorted(os.listdir(home))))
    shot("renamed")

    # Esc while renaming cancels.
    typ("not")
    key("F2")
    typ("zzz")
    key("Escape")
    time.sleep(0.5)
    check("Esc cancels rename", os.path.exists(p("notes.txt")) and not os.path.exists(p("zzz.txt")))

    # Delete moves to the Trash, Ctrl+Z brings it back.
    typ("not")
    key("Delete")
    check("Delete moves to Trash", wait_for(lambda: not os.path.exists(p("notes.txt")) and any(n.startswith("notes") for n in trash_files())))
    # The file is in the Trash a moment before the job reports done (and becomes undoable).
    wait_for(lambda: "jobs=0 " in open(env["BURROW_UI_STATE"]).read() and 'Moved "notes' in open(env["BURROW_UI_STATE"]).read(), 8)
    time.sleep(0.3)
    shot("trashed")
    key("ctrl+z")
    check("Ctrl+Z restores", wait_for(lambda: os.path.exists(p("notes.txt"))))

    # Copy a file, open a folder with Enter, paste.
    # (Each key waits for the window to catch up: the folder reloads after the undo, and type-ahead
    # typed during a reload only lands once the listing is in.)
    typ("sum")
    wait_for(lambda: "selected=" + p("summary.pdf") + ";" in open(env["BURROW_UI_STATE"]).read())
    key("ctrl+c")
    wait_for(lambda: "clipboard=1 " in open(env["BURROW_UI_STATE"]).read())
    typ("Alpha")
    wait_for(lambda: "selected=" + p("Alpha") + ";" in open(env["BURROW_UI_STATE"]).read())
    key("Return")
    wait_for(lambda: "path=" + p("Alpha") + "\n" in open(env["BURROW_UI_STATE"]).read())
    time.sleep(0.8)  # let the new folder's listing settle before pasting into it
    key("ctrl+v")
    check("copy and paste", wait_for(lambda: os.path.exists(p("Alpha/summary.pdf")), 8.0))
    shot("pasted")
    key("BackSpace")  # up one folder (Alt+Up does the same; Backspace avoids Xvfb keymap differences in CI)
    check("Backspace goes up", wait_for(lambda: "path=" + home + "\n" in open(env["BURROW_UI_STATE"]).read()))

    # Enter on a file opens it with the default app for its type.
    typ("notes")
    key("Return")
    shot("opened")
    check("Enter opens with the default app", wait_for(lambda: os.path.exists(opened_log) and "notes.txt" in open(opened_log).read()))

    # Search everything: Ctrl+F, type, results come from the index daemon.
    key("ctrl+f")
    typ("invoice")
    time.sleep(1.5)
    shot("search")
    # Enter on a result row goes to it; here we only check the window is still alive and the daemon answered.
    out = subprocess.run([BIN, "search", "invoice"], env=env, capture_output=True, text=True, timeout=20).stdout
    check("index finds files", "invoice-2026-12.pdf" in out and "invoice-2026-11.pdf" in out, out.strip().replace("\n", " | ")[:200])
    key("Escape")  # clears the text
    key("Escape")  # leaves search
    time.sleep(0.4)
    shot("search-closed")
    check("still running after search", app.poll() is None)

    # ---- the shortcuts and table columns every file manager has ----
    def st(name):
        try:
            text = open(env["BURROW_UI_STATE"]).read()
        except OSError:
            return ""
        return next((l[len(name) + 1:] for l in text.splitlines() if l.startswith(name + "=")), "")

    def num(name):  # "tabs=2 tab=1 redo=0 ...": one number out of a shared line
        for word in open(env["BURROW_UI_STATE"]).read().split():
            if word.startswith(name + "="):
                return int(word[len(name) + 1:])
        return -1

    def expect(what, cond, timeout=4.0):
        check(what, wait_for(cond, timeout))

    def selected():
        return sorted(os.path.basename(x) for x in st("selected").split(";") if x)

    names = lambda: sorted(n for n in os.listdir(home) if not n.startswith("."))

    # Tabs. (Opening one used to crash: the tab list moved in memory under the code using it.)
    key("ctrl+Tab")
    key("ctrl+a")
    expect("shortcuts still work after Ctrl+Tab", lambda: selected() == names())
    key("Escape")
    key("ctrl+t")
    expect("Ctrl+T opens a tab", lambda: num("tabs") == 2 and num("tab") == 1)
    key("ctrl+Tab")
    expect("Ctrl+Tab goes to the next tab", lambda: num("tab") == 0)
    key("ctrl+a")
    expect("Ctrl+A works in the other tab", lambda: selected() == names())
    key("Escape", "ctrl+shift+Tab")
    expect("Ctrl+Shift+Tab goes back", lambda: num("tab") == 1)
    key("alt+1")
    expect("Alt+1 goes to the first tab", lambda: num("tab") == 0)
    key("ctrl+Next")
    expect("Ctrl+PageDown goes to the next tab", lambda: num("tab") == 1)
    key("ctrl+w")
    expect("Ctrl+W closes the tab", lambda: num("tabs") == 1)
    key("ctrl+shift+t")
    expect("Ctrl+Shift+T reopens it", lambda: num("tabs") == 2)
    key("ctrl+w")

    # Selection from the keyboard.
    key("Home")
    first = selected()
    key("ctrl+Down", "ctrl+Down")
    expect("Ctrl+Down moves only the cursor", lambda: selected() == first and os.path.basename(st("focus")) != first[0])
    shot("key-cursor")
    key("ctrl+space")
    expect("Ctrl+Space adds the item", lambda: len(selected()) == 2)
    key("ctrl+shift+a")
    expect("Ctrl+Shift+A inverts the selection", lambda: len(selected()) == len(names()) - 2)
    key("Escape")

    # Duplicate, undo, redo.
    before = names()
    typ("notes")
    wait_for(lambda: selected() == ["notes.txt"])
    key("ctrl+shift+d")
    expect("Ctrl+Shift+D duplicates", lambda: len(names()) == len(before) + 1)
    wait_for(lambda: num("jobs") == 0 and num("undo") > 0)
    time.sleep(0.4)
    after = names()
    key("ctrl+z")
    expect("Ctrl+Z undoes the copy", lambda: names() == before)
    key("ctrl+y")
    expect("Ctrl+Y redoes it", lambda: names() == after)
    key("ctrl+z")
    expect("undo after redo", lambda: names() == before)
    key("ctrl+shift+z")
    expect("Ctrl+Shift+Z redoes too", lambda: names() == after)
    key("ctrl+z")
    wait_for(lambda: names() == before)
    typ("notes")
    wait_for(lambda: selected() == ["notes.txt"])
    key("F2")
    typ("renamed")
    key("Return")
    wait_for(lambda: os.path.exists(p("renamed.txt")))
    key("ctrl+z")
    wait_for(lambda: os.path.exists(p("notes.txt")))
    key("ctrl+y")
    expect("redo a rename", lambda: os.path.exists(p("renamed.txt")) and not os.path.exists(p("notes.txt")))
    key("ctrl+z")
    wait_for(lambda: os.path.exists(p("notes.txt")))
    typ("notes")
    key("Delete")
    wait_for(lambda: not os.path.exists(p("notes.txt")) and num("jobs") == 0)
    time.sleep(0.5)
    key("ctrl+z")
    wait_for(lambda: os.path.exists(p("notes.txt")))
    key("ctrl+y")
    expect("redo a delete (to the Trash)", lambda: not os.path.exists(p("notes.txt")) and any(n.startswith("notes") for n in trash_files()))
    key("ctrl+z")
    expect("and undo it again", lambda: os.path.exists(p("notes.txt")))

    # Search and address from the keyboard, menu without a mouse.
    key("slash")
    expect("/ opens search", lambda: num("typing") == 1 and "search=1" in open(env["BURROW_UI_STATE"]).read())
    key("Escape", "Escape")
    key("F6")
    expect("F6 edits the path", lambda: num("pathedit") == 1)
    key("Escape")
    expect("Esc leaves the path box", lambda: num("pathedit") == 0 and num("typing") == 0)
    key("F10")
    expect("F10 opens the menu", lambda: num("menu") == 1)
    key("Down")
    shot("menu-keys")
    tabs = num("tabs")
    key("Home", "Return")
    expect("arrow keys and Enter pick a menu row", lambda: num("menu") == 0 and num("tabs") == tabs + 1)
    key("ctrl+w")
    key("F3")
    wait_for(lambda: num("split") == 1)
    side = num("active")
    key("Tab")
    expect("Tab goes to the other pane", lambda: num("active") == 1 - side and num("typing") == 0)
    key("F3")
    key("ctrl+n")
    expect("Ctrl+N opens a second window", lambda: len(subprocess.run(["xdotool", "search", "--name", "^Burrow$"], env=env, capture_output=True, text=True).stdout.split()) >= 2, 8)
    for q in subprocess.run(["pgrep", "-f", f"^{BIN} {home}$"], capture_output=True, text=True).stdout.split():
        if int(q) != app.pid:
            os.kill(int(q), signal.SIGTERM)
    time.sleep(1)
    xdo("windowfocus", wid[0])
    time.sleep(0.4)

    # Columns: resize, fit, reorder, show, sort, reset. All with the mouse, as a person would.
    def header():
        y, *cells = st("header").split()
        return int(y), {c.split(":")[0]: (int(c.split(":")[1]), int(c.split(":")[2])) for c in cells}

    def pull(x0, x1, y):
        xdo("mousemove", str(x0), str(y))
        time.sleep(0.15)
        xdo("mousedown", "1")
        for i in range(1, 9):
            xdo("mousemove", str(x0 + (x1 - x0) * i // 8), str(y))
            time.sleep(0.04)
        time.sleep(0.15)
        xdo("mouseup", "1")
        time.sleep(0.3)

    y, h = header()
    check("the default columns are there", list(h)[:3] == ["name", "size", "modified"], str(h))
    x0, x1 = h["name"]
    pull(x1 + 8, x1 - 92, y)
    y, h2 = header()
    check("dragging a column edge resizes it", abs((h2["name"][1] - h2["name"][0]) - (x1 - x0 - 100)) <= 3, f"{h} -> {h2}")
    check("the next column follows, same width", abs((h2["size"][1] - h2["size"][0]) - (h["size"][1] - h["size"][0])) <= 2, str(h2))
    shot("column-resized")
    xdo("mousemove", str(h2["size"][1] + 8), str(y))
    time.sleep(0.2)
    xdo("click", "--repeat", "2", "--delay", "90", "1")
    time.sleep(0.4)
    fit = header()[1]["size"]
    check("double-click on the edge fits the column", 40 <= fit[1] - fit[0] != h2["size"][1] - h2["size"][0], str(fit))
    h3 = header()[1]
    sort_before = st("sort")
    pull((h3["modified"][0] + h3["modified"][1]) // 2, h3["size"][0] + 4, y)
    check("dragging a header reorders the columns", list(header()[1])[:3] == ["name", "modified", "size"], str(header()))
    check("dragging a header does not sort", st("sort") == sort_before, st("sort"))
    shot("column-moved")
    h4 = header()[1]
    xdo("mousemove", str((h4["size"][0] + h4["size"][1]) // 2), str(y))
    xdo("click", "1")
    expect("clicking a header sorts, biggest first", lambda: st("sort").startswith("size 1"))
    xdo("click", "1")
    expect("clicking again reverses", lambda: st("sort").startswith("size 0"))
    xdo("click", "3")
    expect("right click on the header opens the column menu", lambda: num("menu") == 1)
    shot("column-menu")
    key("Escape")
    expect("Esc closes it", lambda: num("menu") == 0)
    # Tick "Permissions" from the keyboard: Up from the top wraps to the last row.
    xdo("click", "3")
    time.sleep(0.4)
    key("End", "Up", "Up", "Up", "Up", "Up", "Return")
    expect("a ticked column appears", lambda: "permissions" in st("columns") or "owner" in st("columns") or "group" in st("columns"))
    check("the column menu stays open for more", num("menu") == 1)
    key("Escape")
    shot("column-added")
    layout = st("columns")
    conf = open(f"{home}/.config/burrow/settings.conf").read()
    check("the layout is saved", "columns = " + layout.split("|")[0] in conf, layout)
    # More columns than fit: the table scrolls sideways.
    y, h5 = header()
    pull(h5["name"][1] + 8, min(h5["name"][1] + 500, 1270), y)
    shot("column-overflow")
    xdo("mousemove", "600", "300")
    x_before = header()[1]["name"][0]
    xdo("keydown", "shift")
    xdo("click", "--repeat", "4", "--delay", "60", "5")
    xdo("keyup", "shift")
    expect("a table wider than the window scrolls sideways", lambda: header()[1]["name"][0] < x_before)
    shot("column-scrolled")
    key("F10", "Home")
    key("Escape")
    xdo("mousemove", "300", str(y))
    xdo("click", "3")
    time.sleep(0.4)
    key("End", "Up", "Return")
    expect("Reset columns restores the default", lambda: st("columns").split("|")[0] == "")
    key("ctrl+f")
    typ("i")
    wait_for(lambda: st("first") != "")
    key("Down")
    y, hs = header()
    xdo("mousemove", str(hs["size"][1] - 10), str(y))
    xdo("click", "1")
    expect("search results sort by size", lambda: st("sort").endswith("first=big.iso") or "searchsort=size 1 first=big.iso" in open(env["BURROW_UI_STATE"]).read())
    shot("search-sorted")
    key("Escape")
    wait_for(lambda: "search=0" in open(env["BURROW_UI_STATE"]).read())
    a_name = header()[1]["name"][0] + 10
    xdo("mousemove", str(a_name), str(y))
    xdo("click", "1")
    wait_for(lambda: st("sort").startswith("name 0"))
    xdo("mousemove", "700", "600")

    # Disk usage (Ctrl+U): keyboard through the size tree, Trash + Undo, rescan, map clicks, zoom, Back, Esc.
    def usage_field(name):
        st = open(env["BURROW_UI_STATE"]).read()
        line = next((l for l in st.splitlines() if l.startswith("usage=")), "")
        for part in line.split(" "):
            if part.startswith(name + "="):
                return part[len(name) + 1:]
        return None

    for _ in range(3):  # retried like Ctrl+Shift+N: opening twice is harmless, a lost key is not
        key("ctrl+u")
        if wait_for(lambda: usage_field("usage") == home, 2.0):
            break
    check("Ctrl+U opens disk usage", wait_for(lambda: usage_field("usage") == home and usage_field("done") == "1", 8))
    check("usage counts the big file", int(usage_field("size") or 0) >= 3_000_000, str(usage_field("size")))
    shot("usage")
    key("Down")
    check("Down selects the biggest folder", wait_for(lambda: usage_field("sel") == p("Downloads")), str(usage_field("sel")))
    key("Right", "Down")
    check("Right expands, Down goes in", wait_for(lambda: usage_field("sel") == p("Downloads/big.iso")), str(usage_field("sel")))
    key("Delete")
    check("Delete in usage moves to Trash", wait_for(lambda: not os.path.exists(p("Downloads/big.iso")) and any(n.startswith("big") for n in trash_files())))
    check("usage drops the trashed file", wait_for(lambda: int(usage_field("size") or 0) < 3_000_000), str(usage_field("size")))
    shot("usage-trashed")
    # Undo becomes possible when the Trash job reports done; a key pressed before that is ignored.
    wait_for(lambda: "jobs=0 " in open(env["BURROW_UI_STATE"]).read() and 'Moved "big.iso"' in open(env["BURROW_UI_STATE"]).read(), 8)
    time.sleep(0.3)
    key("ctrl+z")
    check("Ctrl+Z restores from usage", wait_for(lambda: os.path.exists(p("Downloads/big.iso"))))
    check("usage marks itself stale after undo", wait_for(lambda: usage_field("stale") == "1"))
    key("F5")
    check("F5 rescans", wait_for(lambda: usage_field("stale") == "0" and int(usage_field("size") or 0) >= 3_000_000, 8), str(usage_field("size")))
    xdo("mousemove", "700", "640")
    xdo("click", "1")
    check("click on the map selects", wait_for(lambda: usage_field("sel") == p("Downloads/big.iso")), str(usage_field("sel")))
    xdo("click", "3")
    check("right click on the map opens the menu", wait_for(lambda: usage_field("menu") == "1"))
    shot("usage-menu")
    key("Escape")
    check("Esc closes only the menu", wait_for(lambda: usage_field("menu") == "0" and usage_field("usage") == home))
    xdo("click", "--repeat", "2", "--delay", "80", "1")
    check("double click zooms into the folder", wait_for(lambda: usage_field("zoom") == p("Downloads")), str(usage_field("zoom")))
    shot("usage-zoomed")
    key("BackSpace")
    check("Backspace zooms out", wait_for(lambda: usage_field("zoom") == home), str(usage_field("zoom")))
    key("BackSpace")
    check("Backspace at the top closes disk usage", wait_for(lambda: usage_field("usage") is None))
    key("ctrl+u")
    wait_for(lambda: usage_field("done") == "1", 8)
    key("Escape")
    check("Esc closes disk usage", wait_for(lambda: usage_field("usage") is None))

    # Memory: window + index daemon.
    time.sleep(1.0)
    daemon = subprocess.run(["pgrep", "-f", f"{BIN} daemon"], capture_output=True, text=True).stdout.split()
    win_kb = rss_kb(app.pid)
    dmn_kb = sum(rss_kb(int(x)) for x in daemon)
    check("memory measured", win_kb > 0, f"window {win_kb/1024:.1f} MB, daemon {dmn_kb/1024:.1f} MB")
finally:
    if app.poll() is None:
        app.send_signal(signal.SIGTERM)
    try:
        app.wait(timeout=5)
    except subprocess.TimeoutExpired:
        app.kill()
    subprocess.run([BIN, "status"], env=env, capture_output=True)
    subprocess.run(["pkill", "-f", f"{BIN} daemon"])
    xvfb.terminate()
    log.close()

failed = [r for r in results if not r[1]]
print(f"\n{len(results) - len(failed)}/{len(results)} passed")
if failed:
    print("log:", os.path.join(root, "burrow.log"))
else:
    shutil.rmtree(root, ignore_errors=True)
sys.exit(1 if failed else 0)
