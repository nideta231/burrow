#!/usr/bin/env python3
"""Presses every shortcut of the F1 list in the real window and checks what it did.

    python3 tests/e2e/run_keys.py build/burrow [--shots DIR]

The list is read from src/app/dialogs.cpp: a row without a test here fails the run, so a shortcut
can't be advertised without having been pressed. Needs Xvfb and xdotool.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

BIN = os.path.abspath(sys.argv[1])
SHOTS = os.path.abspath(sys.argv[sys.argv.index("--shots") + 1]) if "--shots" in sys.argv else None
SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../src/app/dialogs.cpp")
root = tempfile.mkdtemp(prefix="burrow-keys-")
home = f"{root}/home"
for d in ("Alpha/Deep", "Beta"):
    os.makedirs(f"{home}/{d}")
for n in ("one.txt", "two.txt", ".secret"):
    open(f"{home}/{n}", "w").write(n)
os.makedirs(f"{root}/run", 0o700)
state, opened = f"{root}/state", f"{root}/opened"
for name, line in (("term", f'pwd >> "{opened}"'), ("viewer", f'echo "$1" >> "{opened}"')):
    with open(f"{root}/{name}", "w") as f:
        f.write(f"#!/bin/sh\n{line}\n")
    os.chmod(f"{root}/{name}", 0o755)
os.makedirs(f"{home}/.local/share/applications")
os.makedirs(f"{home}/.config/burrow")
with open(f"{home}/.local/share/applications/keys-viewer.desktop", "w") as f:
    f.write(f"[Desktop Entry]\nType=Application\nName=V\nExec={root}/viewer %f\nMimeType=text/plain;\n")
with open(f"{home}/.config/mimeapps.list", "w") as f:
    f.write("[Default Applications]\ntext/plain=keys-viewer.desktop\n")
with open(f"{home}/.config/burrow/index.conf", "w") as f:
    f.write(f"root = {home}\n")
env = {k: v for k, v in os.environ.items() if k != "WAYLAND_DISPLAY"}
env.update(HOME=home, XDG_CONFIG_HOME=f"{home}/.config", XDG_DATA_HOME=f"{home}/.local/share", XDG_CACHE_HOME=f"{home}/.cache",
           XDG_RUNTIME_DIR=f"{root}/run", DISPLAY=":186", SDL_VIDEO_DRIVER="x11", BURROW_SIZE="1280x800", TERMINAL=f"{root}/term",
           BURROW_UI_STATE=state)
xvfb = subprocess.Popen(["Xvfb", ":186", "-screen", "0", "1280x800x24", "-nolisten", "tcp"], stderr=subprocess.DEVNULL)
time.sleep(1)
app = subprocess.Popen([BIN, home], env=env, stderr=subprocess.DEVNULL)
failed = []


def xdo(*a):
    return subprocess.run(["xdotool", *a], env=env, capture_output=True, text=True).stdout


def key(*keys):
    for k in keys:
        *mods, last = k.split("+")
        for m in mods:
            xdo("keydown", m)
        time.sleep(0.05)
        xdo("key", "--delay", "50", last)
        time.sleep(0.05)
        for m in reversed(mods):
            xdo("keyup", m)
        time.sleep(0.22)


def text():
    if app.poll() is not None:
        raise SystemExit(f"FAIL Burrow is gone (exit {app.returncode})")  # the state file would still show the last frame
    try:
        return open(state).read()
    except OSError:
        return ""


def line(name):
    return next((l[len(name) + 1:] for l in text().splitlines() if l.startswith(name + "=")), "")


def word(name):
    m = re.search(rf"(?:^|\s){name}=(\S*)", text())
    return m.group(1) if m else ""


def wait(cond, t=4.0):
    end = time.time() + t
    while time.time() < end:
        if cond():
            return True
        time.sleep(0.05)
    return bool(cond())


def is_(**kw):
    return wait(lambda: all(word(k) == str(v) for k, v in kw.items()))


def here(rel):
    return wait(lambda: line("path") == (f"{home}/{rel}" if rel else home))


def sel():
    return sorted(os.path.basename(x) for x in line("selected").split(";") if x)


def pick(name):
    xdo("type", "--delay", "50", name[:3])
    return wait(lambda: sel() == [name])


def ls(rel=""):
    return sorted(n for n in os.listdir(f"{home}/{rel}") if not n.startswith("."))


def idle():
    wait(lambda: word("jobs") == "0")
    time.sleep(0.4)


def windows():
    return [int(p) for p in subprocess.run(["pgrep", "-f", f"^{BIN} {home}"], capture_output=True, text=True).stdout.split() if int(p) != app.pid]


def second_window(folder):
    ok = wait(lambda: any(open(f"/proc/{p}/cmdline").read().split("\0")[1] == folder for p in windows()), 6)
    time.sleep(0.8)
    for p in windows():
        os.kill(p, 9)
    time.sleep(0.4)
    xdo("windowfocus", wid)
    time.sleep(0.3)
    return ok


def view():  # back to a known state
    key("Escape")
    return True


def t_search():
    key("ctrl+f")
    a = is_(search=1, typing=1)
    key("Escape", "slash")
    b = is_(search=1, typing=1)
    key("Escape")
    return a and b and is_(search=0)


def t_search_in():
    key("ctrl+shift+f")
    xdo("type", "--delay", "50", "two.txt")
    a = wait(lambda: line("search").endswith("results=1"), 8)  # by content: only two.txt contains it
    key("Escape", "Escape")
    return a and is_(search=0)


def t_path():
    key("ctrl+l")
    a = is_(pathedit=1)
    key("Escape", "F6")
    b = is_(pathedit=1)
    key("Escape")
    return a and b and is_(pathedit=0)


def t_filter():
    key("ctrl+i")
    a = is_(filter=1)
    xdo("type", "two")
    b = wait(lambda: line("search").endswith("results=1"))
    key("Escape")
    return a and b and is_(filter=0)


def t_history():
    pick("Alpha"), key("Return"), here("Alpha")
    key("alt+Left")
    a = here("")
    key("alt+Right")
    b = here("Alpha")
    key("alt+Left")
    return a and b and here("")


def t_up():
    pick("Alpha"), key("Return"), here("Alpha"), key("alt+Up")
    a = here("")
    pick("Alpha"), key("Return"), here("Alpha"), key("BackSpace")
    return a and here("")


def t_home():
    pick("Beta"), key("Return"), here("Beta"), key("alt+Home")
    return here("")


def t_places():
    key("ctrl+p")
    a = wait(lambda: word("place") not in ("", "-1"))
    at = int(word("place"))
    key("Down")
    b = is_(place=at + 1)
    key("Up", "Escape")
    c = is_(place=-1)
    key("ctrl+p", "Return")
    return a and b and c and is_(place=-1) and here("")


def t_new_window():
    key("ctrl+n")
    return second_window(home)


def t_tabs():
    key("ctrl+t")
    a = is_(tabs=2, tab=1)
    key("ctrl+w")
    return a and is_(tabs=1)


def t_reopen():
    key("ctrl+t"), is_(tabs=2), key("ctrl+w"), is_(tabs=1), key("ctrl+shift+t")
    a = is_(tabs=2)
    key("ctrl+w")
    return a and is_(tabs=1)


def t_next_tab():
    key("ctrl+t", "ctrl+Tab")
    a = is_(tab=0)
    key("ctrl+Next")
    b = is_(tab=1)
    key("ctrl+Prior")
    c = is_(tab=0)
    key("ctrl+shift+Tab")
    d = is_(tab=1)
    key("ctrl+w")
    return a and b and c and d


def t_goto_tab():
    key("ctrl+t", "ctrl+t", "alt+2")
    a = is_(tab=1)
    key("alt+1")
    b = is_(tab=0)
    key("alt+0")
    c = is_(tab=2)
    key("ctrl+w", "ctrl+w")
    return a and b and c and is_(tabs=1)


def split_to_beta():
    key("F3"), is_(split=1)
    pick("Beta"), key("Return"), here("Beta")
    key("Tab")
    return here("") and line("other") == f"{home}/Beta"


def t_split():
    key("F3")
    a = is_(split=1)
    side = word("active")
    key("Tab")
    b = wait(lambda: word("active") != side)
    key("F3")
    return a and b and is_(split=0)


def t_other_pane():
    a = split_to_beta()
    pick("one.txt"), key("shift+F5")
    b = wait(lambda: os.path.exists(f"{home}/Beta/one.txt") and os.path.exists(f"{home}/one.txt"))
    idle()
    open(f"{home}/zz.txt", "w").write("z")
    time.sleep(0.6)
    pick("zz.txt"), key("shift+F6")
    c = wait(lambda: os.path.exists(f"{home}/Beta/zz.txt") and not os.path.exists(f"{home}/zz.txt"))
    idle()
    os.remove(f"{home}/Beta/one.txt"), os.remove(f"{home}/Beta/zz.txt")
    key("F3"), is_(split=0), key("alt+Home")
    return a and b and c and here("")


def t_pop_pane():
    split_to_beta(), key("Tab"), here("Beta")
    key("shift+F3")
    return second_window(f"{home}/Beta") and is_(split=0) and here("")


def flip(k, name):
    before = word(name)
    key(k)
    a = wait(lambda: word(name) not in ("", before))
    key(k)
    return a and wait(lambda: word(name) == before)


def t_menu():
    key("F10")
    a = is_(menu=1)
    key("Escape")
    return a and is_(menu=0)


def t_views():
    key("ctrl+2")
    a = is_(view="grid")
    key("ctrl+3")
    b = is_(view="compact")
    key("ctrl+1")
    return a and b and is_(view="details")


def t_zoom():
    key("ctrl+equal")
    a = is_(zoom=11)
    key("ctrl+minus", "ctrl+minus")
    b = is_(zoom=9)
    key("ctrl+0")
    return a and b and is_(zoom=10)


def t_open():
    pick("one.txt"), key("Return")
    return wait(lambda: f"{home}/one.txt" in open(opened).read() if os.path.exists(opened) else False)


def t_open_new():
    pick("Alpha"), key("ctrl+Return")
    a = is_(tabs=2, tab=0)
    key("alt+2")
    b = here("Alpha")
    key("ctrl+w")
    pick("Alpha"), key("shift+Return")
    return a and b and second_window(f"{home}/Alpha")


def t_props():
    pick("one.txt"), key("alt+Return")
    time.sleep(0.5)  # it must still be there: the same Enter used to close it at once
    a = is_(dialog="props")
    if SHOTS:
        subprocess.run(["import", "-window", "root", f"{SHOTS}/properties.png"], env=env)
    key("Return")
    b = is_(dialog="-")
    key("Escape")
    y = row_y("two.txt")
    xdo("mousemove", "420", str(y)), xdo("keydown", "alt"), time.sleep(0.1), xdo("click", "1"), time.sleep(0.1), xdo("keyup", "alt")
    time.sleep(0.5)
    c = is_(dialog="props") and sel() == ["two.txt"]
    key("Escape")
    return a and b and c and is_(dialog="-") and here("")


def row_y(name):
    # Rows are 32 px, folders first; the header sits right above the first one.
    top = int(line("header").split()[0]) + 15 + 8 + 16
    return top + 32 * ls().index(name)


def t_rename():
    pick("two.txt"), key("F2"), xdo("type", "--delay", "50", "ren"), key("Return")
    a = wait(lambda: os.path.exists(f"{home}/ren.txt"))
    key("ctrl+z")
    return a and wait(lambda: os.path.exists(f"{home}/two.txt"))


def t_clip():
    pick("one.txt"), key("ctrl+c"), pick("Alpha"), key("Return"), here("Alpha"), key("ctrl+v")
    a = wait(lambda: os.path.exists(f"{home}/Alpha/one.txt") and os.path.exists(f"{home}/one.txt"))
    idle()
    pick("one.txt"), key("ctrl+x", "BackSpace"), here(""), pick("Beta"), key("Return"), here("Beta"), key("ctrl+v")
    b = wait(lambda: os.path.exists(f"{home}/Beta/one.txt") and not os.path.exists(f"{home}/Alpha/one.txt"))
    idle()
    os.remove(f"{home}/Beta/one.txt")
    key("alt+Home")
    return a and b and here("")


def made(before, n=1):
    ok = wait(lambda: len(ls()) == len(before) + n)
    idle()
    key("ctrl+z")
    return ok and wait(lambda: ls() == before)


def t_dup():
    b = ls()
    pick("one.txt"), key("ctrl+shift+d")
    return made(b)


def t_link():
    b = ls()
    pick("one.txt"), key("ctrl+m")
    a = wait(lambda: os.path.islink(f"{home}/Link to one.txt") and open(f"{home}/Link to one.txt").read() == "one.txt")
    return made(b) and a


def t_copy_path():
    pick("one.txt"), key("ctrl+shift+c")
    return wait(lambda: "Copied the path" in line("toasts"))


def t_trash():
    pick("two.txt"), key("Delete")
    a = wait(lambda: not os.path.exists(f"{home}/two.txt"))
    idle()
    key("ctrl+z")
    return a and wait(lambda: os.path.exists(f"{home}/two.txt"))


def t_delete():
    open(f"{home}/xx.txt", "w").write("x")
    time.sleep(0.6)
    pick("xx.txt"), key("shift+Delete")
    a = is_(dialog="delete") and os.path.exists(f"{home}/xx.txt")
    key("Escape")
    b = is_(dialog="-") and os.path.exists(f"{home}/xx.txt")
    os.remove(f"{home}/xx.txt")
    time.sleep(0.6)
    return a and b


def t_undo():
    b = ls()
    pick("one.txt"), key("ctrl+shift+d"), wait(lambda: len(ls()) == len(b) + 1), idle(), key("ctrl+z")
    a = wait(lambda: ls() == b)
    key("ctrl+y")
    c = wait(lambda: len(ls()) == len(b) + 1)
    key("ctrl+z")
    return a and c and wait(lambda: ls() == b)


def create(k, kind):
    b = ls()
    key(k)
    a = is_(dialog=kind)
    key("Return")
    return a and made(b)


def t_new_folder():
    ok = create("ctrl+shift+n", "folder")
    # From the menu with Enter: it must ask for the name, not create at once.
    b = ls()
    key("F10", "Down", "Down", "Down", "Return")  # New tab, New window, Reopen closed tab, New folder
    time.sleep(0.4)
    asked = is_(dialog="folder") and ls() == b
    key("Escape", "Escape")
    return ok and asked and is_(dialog="-")


def t_all():
    key("ctrl+a")
    a = wait(lambda: sel() == ls())
    key("Escape")
    return a and wait(lambda: sel() == [])


def t_invert():
    pick("one.txt"), key("ctrl+shift+a")
    a = wait(lambda: sel() == [n for n in ls() if n != "one.txt"])
    key("Escape")
    return a


def t_pick():
    key("Home", "ctrl+Down", "ctrl+Down")
    a = sel() == ["Alpha"]
    key("ctrl+space")
    b = wait(lambda: sel() == ["Alpha", "one.txt"])
    key("Escape")
    return a and b


def t_bookmark():
    f = f"{home}/.config/gtk-3.0/bookmarks"
    look = lambda: "".join(open(os.path.join(d, n), errors="ignore").read() for d, _, ns in os.walk(f"{home}/.config") for n in ns if "bookmark" in n)
    before = look()
    key("ctrl+d")
    a = wait(lambda: look() != before)
    key("ctrl+d")
    return a


def t_item_menu():
    pick("one.txt"), key("shift+F10")
    a = is_(menu=1)
    key("Escape")
    return a and is_(menu=0)


def t_terminal():
    key("F4")
    return wait(lambda: os.path.exists(opened) and home in open(opened).read().splitlines())


def t_usage():
    key("ctrl+u")
    a = wait(lambda: line("usage").startswith(home), 8)
    key("Escape")
    return a and wait(lambda: line("usage") == "")


def t_reload():
    key("F5")
    return wait(lambda: line("search").endswith(f"results={len(ls())}"))


def dialog(k, name):
    key(k)
    a = is_(**{name: 1})
    key("Escape")
    return a and is_(**{name: 0})


TESTS = {
    "Ctrl F, /": t_search, "Ctrl Shift F": t_search_in, "Ctrl L, F6": t_path, "Ctrl I": t_filter, "Alt ← / →": t_history,
    "Alt ↑, Backspace": t_up, "Alt Home": t_home, "Ctrl P": t_places, "Ctrl N": t_new_window, "Ctrl T / W": t_tabs,
    "Ctrl Shift T": t_reopen, "Ctrl Tab, PgUp/Dn": t_next_tab, "Alt 1…9, 0": t_goto_tab, "F3, Tab": t_split,
    "Shift F5 / F6": t_other_pane, "Shift F3": t_pop_pane,
    "F9 / F11": lambda: flip("F9", "side") and flip("F11", "preview"), "F10": t_menu, "Ctrl 1 2 3": t_views,
    "Ctrl + / − / 0": t_zoom, "F12": lambda: flip("F12", "thumbs"), "Ctrl H": lambda: flip("ctrl+h", "hidden"),
    "Enter": t_open, "Ctrl / Shift Enter": t_open_new, "Alt Enter, Alt click": t_props, "F2": t_rename, "Ctrl C / X / V": t_clip,
    "Ctrl Shift D": t_dup, "Ctrl M": t_link, "Ctrl Shift C": t_copy_path, "Delete": t_trash, "Shift Delete": t_delete,
    "Ctrl Z / Y": t_undo, "Ctrl Shift N": t_new_folder, "Ctrl Alt N": lambda: create("ctrl+alt+n", "file"), "Ctrl A": t_all,
    "Ctrl Shift A": t_invert, "Ctrl ↑ ↓, Space": t_pick, "Ctrl D": t_bookmark, "Shift F10": t_item_menu, "F4": t_terminal,
    "Ctrl U": t_usage, "F5": t_reload, "Ctrl ,": lambda: dialog("ctrl+comma", "settings"),
}
# Also understood, for people coming from other file managers.
EXTRA = {"F1": lambda: dialog("F1", "help"), "Alt .": lambda: flip("alt+period", "hidden"),
         "Alt D": lambda: (key("alt+d"), is_(pathedit=1), key("Escape"))[1], "Ctrl E": lambda: (key("ctrl+e"), is_(search=1), key("Escape"))[1],
         "Alt Down": lambda: (pick("Alpha"), key("alt+Down"), here("Alpha"), key("alt+Home"))[2]}

source = open(SRC).read()
rows = re.findall(r'\{"([^"]+)", "([^"]+)"\}', source[source.index("static const K left[]"):source.index("constexpr int kRows")])
try:
    wait(lambda: line("path") == home and line("search").endswith("results=4"), 15)
    wid = xdo("search", "--name", "^Burrow$").split()[0]
    xdo("windowmove", wid, "0", "0"), xdo("windowfocus", wid), xdo("mousemove", "700", "700")
    time.sleep(0.8)
    todo = [(k, what, TESTS.get(k)) for k, what in rows] + [(k, "also", f) for k, f in EXTRA.items()]
    for k, what, test in todo:
        ok = bool(test and test())
        print(("PASS " if ok else "FAIL ") + f"{k:22} {what}" + ("" if test else "  (no test for this F1 row)"), flush=True)
        if not ok:
            failed.append(k)
            print("     " + text().replace(home, "~").replace("\n", " | ")[:900], flush=True)
            key("Escape", "Escape", "Escape")
        time.sleep(0.9)  # a new type-ahead word
finally:
    app.terminate()
    try:
        app.wait(5)
    except subprocess.TimeoutExpired:
        app.kill()
    subprocess.run(["pkill", "-f", f"^{BIN} daemon"])
    xvfb.terminate()
print(f"\n{len(todo) - len(failed)}/{len(todo)} shortcuts passed")
if not failed:
    shutil.rmtree(root, ignore_errors=True)
sys.exit(1 if failed else 0)
