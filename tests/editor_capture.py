#!/usr/bin/env python3
"""Drive the map editor with scripted input in a private game instance and save screenshots.

Not a test in itself: a tool for looking at what the real renderer draws while
the pointer hovers, drags or types, which the headless tests cannot show.

The game runs in its own temporary directory with its own settings. A small
library preloaded into it feeds SDL the scripted pointer, buttons, keys and
text, and discards whatever the real keyboard and mouse send, so working at
the machine neither disturbs a capture nor is disturbed by one beyond a window
appearing. Screenshots are taken with the editor's own F12 action, so one can
be taken in the middle of a drag.

Requires Linux, a display, a C compiler, SDL development headers and the
stock Quake PAK files.

    capture = Capture('build/vkquake', '/path/to/id1')
    capture.click(20, 12)            # open the File menu
    capture.move(60, 12)             # hover-switch to Edit
    capture.shot('edit-menu')
    capture.run('out/')              # writes out/edit-menu.png

From the command line, each argument after the output directory is a step:

    editor_capture.py BINARY PAKDIR OUTDIR "move 30 39" "wait 45" "shot tooltip"

Steps: move X Y | down [BUTTON] | up [BUTTON] | click X Y | drag X0 Y0 X1 Y1 |
key NAME | press NAME | release NAME | chord MOD+...+NAME | text STRING |
wheel NOTCHES | wait FRAMES | shot NAME. Coordinates are window pixels.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

SHIM = r'''
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef USE_SDL3
#include <SDL3/SDL.h>
typedef bool poll_result;
#define EV_KEY_DOWN SDL_EVENT_KEY_DOWN
#define EV_KEY_UP SDL_EVENT_KEY_UP
#define EV_BUTTON_DOWN SDL_EVENT_MOUSE_BUTTON_DOWN
#define EV_BUTTON_UP SDL_EVENT_MOUSE_BUTTON_UP
#define EV_WHEEL SDL_EVENT_MOUSE_WHEEL
#define EV_MOTION SDL_EVENT_MOUSE_MOTION
#define EV_TEXT SDL_EVENT_TEXT_INPUT
#define EV_FOCUS_GAINED SDL_EVENT_WINDOW_FOCUS_GAINED
#else
#include <SDL2/SDL.h>
typedef int poll_result;
#define EV_KEY_DOWN SDL_KEYDOWN
#define EV_KEY_UP SDL_KEYUP
#define EV_BUTTON_DOWN SDL_MOUSEBUTTONDOWN
#define EV_BUTTON_UP SDL_MOUSEBUTTONUP
#define EV_WHEEL SDL_MOUSEWHEEL
#define EV_MOTION SDL_MOUSEMOTION
#define EV_TEXT SDL_TEXTINPUT
#endif

static float pointer_x = -1000, pointer_y = -1000;
static FILE *script, *report;
static int frames_to_skip, dropped, focus_gained;
static char text_storage[256];

/* The editor reads the pointer by polling, not from motion events. */
#ifdef USE_SDL3
SDL_MouseButtonFlags SDL_GetMouseState(float *x, float *y) {
    if (x) *x = pointer_x;
    if (y) *y = pointer_y;
    return 0;
}
#else
Uint32 SDL_GetMouseState(int *x, int *y) {
    if (x) *x = (int)pointer_x;
    if (y) *y = (int)pointer_y;
    return 0;
}
#endif

static int physical_input(Uint32 type) {
    return type == EV_KEY_DOWN || type == EV_KEY_UP || type == EV_BUTTON_DOWN || type == EV_BUTTON_UP ||
        type == EV_WHEEL || type == EV_MOTION || type == EV_TEXT;
}
static void note(void) {
    if (!report) return;
    rewind(report);
    fprintf(report, "dropped_input %d\nfocus_gained %d\n", dropped, focus_gained);
    fflush(report);
}
/* Turn one script line into an event. Returns 1 when event was filled in,
 * 0 for a line that only changes state, and -1 to end this frame's input. */
static int step(char *line, SDL_Event *event) {
    char name[64]; int a = 0, down = 0; float x = 0, y = 0;
    if (sscanf(line, "frame %d", &a) == 1) { frames_to_skip = a > 1 ? a - 1 : 0; return -1; }
    if (sscanf(line, "move %f %f", &x, &y) == 2) { pointer_x = x; pointer_y = y; return 0; }
    SDL_zero(*event);
    if (sscanf(line, "button %d %d", &a, &down) == 2) {
        event->type = down ? EV_BUTTON_DOWN : EV_BUTTON_UP;
        event->button.button = (Uint8)a; event->button.x = pointer_x; event->button.y = pointer_y; event->button.clicks = 1;
#ifdef USE_SDL3
        event->button.down = down != 0;
#else
        event->button.state = down ? SDL_PRESSED : SDL_RELEASED;
#endif
        return 1;
    }
    if (sscanf(line, "wheel %f", &y) == 1) { event->type = EV_WHEEL; event->wheel.y = y; return 1; }
    if (!strncmp(line, "text ", 5)) {
        snprintf(text_storage, sizeof(text_storage), "%s", line + 5);
        event->type = EV_TEXT;
#ifdef USE_SDL3
        event->text.text = text_storage;
#else
        snprintf(event->text.text, sizeof(event->text.text), "%s", text_storage);
#endif
        return 1;
    }
    if (sscanf(line, "key %d %63[^\n]", &down, name) == 2) {
        SDL_Scancode code = SDL_GetScancodeFromName(name);
        if (code == SDL_SCANCODE_UNKNOWN) { fprintf(stderr, "editor_capture: unknown key '%s'\n", name); return 0; }
        event->type = down ? EV_KEY_DOWN : EV_KEY_UP;
#ifdef USE_SDL3
        event->key.scancode = code; event->key.key = SDL_GetKeyFromScancode(code, SDL_KMOD_NONE, false); event->key.down = down != 0;
#else
        event->key.keysym.scancode = code; event->key.keysym.sym = SDL_GetKeyFromScancode(code); event->key.state = down ? SDL_PRESSED : SDL_RELEASED;
#endif
        return 1;
    }
    fprintf(stderr, "editor_capture: cannot read step '%s'\n", line);
    return 0;
}
poll_result SDL_PollEvent(SDL_Event *event) {
    static poll_result (*real_poll)(SDL_Event *);
    SDL_Event scratch;
    if (!real_poll) {
        real_poll = dlsym(RTLD_NEXT, "SDL_PollEvent");
        script = fopen(getenv("EDITOR_CAPTURE_SCRIPT"), "r");
        report = fopen(getenv("EDITOR_CAPTURE_REPORT"), "w");
    }
    if (!event) event = &scratch;
    /* Window and system events pass through; the real keyboard and mouse do not. */
    while (real_poll(event)) {
        if (physical_input(event->type)) { ++dropped; note(); continue; }
#ifdef USE_SDL3
        if (event->type == EV_FOCUS_GAINED) { ++focus_gained; note(); }
#else
        if (event->type == SDL_WINDOWEVENT && event->window.event == SDL_WINDOWEVENT_FOCUS_GAINED) { ++focus_gained; note(); }
#endif
        return 1;
    }
    if (frames_to_skip > 0) { --frames_to_skip; return 0; }
    char line[512];
    while (script && fgets(line, sizeof(line), script)) {
        line[strcspn(line, "\n")] = 0;
        int result = step(line, event);
        if (result > 0) return 1;
        if (result < 0) return 0;
    }
    return 0;
}
'''

KEY_NAMES = {'ctrl': 'Left Ctrl', 'shift': 'Left Shift', 'enter': 'Return', 'esc': 'Escape', 'del': 'Delete',
             'pgup': 'PageUp', 'pgdn': 'PageDown', 'space': 'Space', 'tab': 'Tab', 'backspace': 'Backspace',
             'up': 'Up', 'down': 'Down', 'left': 'Left', 'right': 'Right', 'home': 'Home', 'end': 'End'}
BOOT = ['vid_fullscreen 0', 'vid_vsync 1', 'cl_startdemos 0', 'cl_startmenu 0', 'developer 1', 'con_notifytime -1']


def other_games():
    """Process ids of running game executables."""
    found = []
    for entry in Path('/proc').iterdir():
        if entry.name.isdigit():
            try:
                if (entry / 'comm').read_text().strip() == 'vkquake':
                    found.append(entry.name)
            except OSError:
                pass
    return found


class Capture:
    """A scripted editor session. Build the script with the methods, then run()."""

    def __init__(self, binary, pakdir, width=1280, height=720, boot=('editor_new',), warmup=60, files=None):
        """files maps paths inside the game directory, such as 'maps/room.map', to their contents: text, or bytes for an image."""
        self.binary, self.pakdir = Path(binary).resolve(), Path(pakdir)
        self.width, self.height, self.boot, self.files = width, height, list(boot), dict(files or {})
        self.lines, self.shots = [f'frame {warmup}'], []

    def wait(self, frames=1):
        self.lines.append(f'frame {max(1, int(frames))}')
        return self

    def move(self, x, y, settle=2):
        self.lines.append(f'move {x} {y}')
        return self.wait(settle)

    def down(self, button=1):
        self.lines.append(f'button {button} 1')
        return self.wait()

    def up(self, button=1):
        self.lines.append(f'button {button} 0')
        return self.wait()

    def click(self, x, y, button=1):
        return self.move(x, y).down(button).up(button)

    def drag(self, x0, y0, x1, y1, button=1, steps=8, release=True):
        """Press at one point and move to another; release=False leaves the button held."""
        self.move(x0, y0).down(button)
        for i in range(1, steps + 1):
            self.move(x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps, settle=1)
        return self.up(button) if release else self

    def press(self, name):
        self.lines.append(f'key 1 {KEY_NAMES.get(name.lower(), name)}')
        return self.wait()

    def release(self, name):
        self.lines.append(f'key 0 {KEY_NAMES.get(name.lower(), name)}')
        return self.wait()

    def key(self, name):
        return self.press(name).release(name)

    def chord(self, combination):
        """Hold the modifiers of e.g. 'ctrl+shift+p' and tap the last key."""
        *modifiers, last = combination.split('+')
        for name in modifiers:
            self.press(name)
        self.key(last)
        for name in reversed(modifiers):
            self.release(name)
        return self

    def text(self, string):
        self.lines.append(f'text {string}')
        return self.wait()

    def wheel(self, notches):
        self.lines.append(f'wheel {notches}')
        return self.wait()

    def shot(self, name):
        self.shots.append(name)
        return self.key('F12').wait(6)

    def run(self, outdir, timeout=90, keep=False, beside_running_game=False):
        """Run the session; return {'shots': {name: path}, 'report': {...}, 'log': text}.

        A new window can take the keyboard focus, so this refuses to start
        while another copy of the game is running unless told otherwise."""
        others = other_games()
        if others and not beside_running_game:
            raise RuntimeError(f'the game is already running (pid {", ".join(others)}); not opening a window beside it')
        outdir = Path(outdir)
        outdir.mkdir(parents=True, exist_ok=True)
        work = Path(tempfile.mkdtemp(prefix='capture-', dir=outdir))
        try:
            return self._run(work, outdir, timeout)
        finally:
            if not keep:
                shutil.rmtree(work, ignore_errors=True)

    def _run(self, work, outdir, timeout):
        (work / 'id1').mkdir()
        (work / 'user').mkdir()
        paks = sorted(self.pakdir.glob('[pP][aA][kK]*.[pP][aA][kK]'))
        if not paks:
            raise RuntimeError(f'no Quake PAK files in {self.pakdir}')
        for pak in paks:
            (work / 'id1' / pak.name.lower()).symlink_to(pak.resolve())
        for name, text in self.files.items():
            target = work / 'id1' / name
            if work / 'id1' not in target.resolve().parents:
                raise ValueError(f'{name} is outside the game directory')
            target.parent.mkdir(parents=True, exist_ok=True)
            if isinstance(text, bytes):
                target.write_bytes(text)
            else:
                target.write_text(text)
        supplied = set(work.rglob('*.png'))
        (work / 'id1/boot.cfg').write_text('\n'.join(BOOT + self.boot) + '\n')
        (work / 'script.txt').write_text('\n'.join(self.lines) + '\n')
        sdl3 = 'libSDL3' in subprocess.check_output(['ldd', str(self.binary)], text=True)
        flags = subprocess.check_output(['pkg-config', '--cflags', 'sdl3' if sdl3 else 'sdl2'], text=True).split()
        (work / 'shim.c').write_text(SHIM)
        subprocess.run(['cc', '-O2', '-w', '-shared', '-fPIC', *flags, *(['-DUSE_SDL3'] if sdl3 else []),
                        str(work / 'shim.c'), '-o', str(work / 'shim.so'), '-ldl'], check=True)
        env = dict(os.environ, LD_PRELOAD=str(work / 'shim.so'), EDITOR_CAPTURE_SCRIPT=str(work / 'script.txt'),
                   EDITOR_CAPTURE_REPORT=str(work / 'report.txt'), XDG_DATA_HOME=str(work / 'xdg'),
                   XDG_CONFIG_HOME=str(work / 'config'), SDL_WINDOW_ACTIVATE_WHEN_SHOWN='0')
        # Compiling every pipeline from nothing takes tens of seconds; the smoke tests share this cache.
        cache = Path.home() / '.cache/quiver/harness-pipeline-cache.bin'
        if cache.is_file():
            (work / 'xdg/vkQuake').mkdir(parents=True)
            shutil.copy2(cache, work / 'xdg/vkQuake/vulkan-pipeline-cache.bin')
        with (work / 'output.log').open('wb') as log:
            process = subprocess.Popen(
                [str(self.binary), '-basedir', '.', '-userdir', 'user', '-window', '-width', str(self.width), '-height', str(self.height),
                 '-nosound', '-nojoy', '-nomouse', '-condebug', '+exec', 'boot.cfg'],
                cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
            deadline = time.time() + timeout
            images = []
            try:
                while time.time() < deadline and process.poll() is None:
                    # Screenshots are the images that were not put there for the game to read.
                    images = sorted((f for f in work.rglob('*.png') if f not in supplied), key=lambda f: (f.stat().st_mtime_ns, f.name))
                    if len(images) >= len(self.shots):
                        time.sleep(0.3)  # let the last file finish
                        break
                    time.sleep(0.1)
            finally:
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=10)
                    except subprocess.TimeoutExpired:
                        process.kill()
        log_text = (work / 'output.log').read_text(errors='replace')
        report = {}
        if (work / 'report.txt').is_file():
            for line in (work / 'report.txt').read_text().splitlines():
                key, _, value = line.partition(' ')
                report[key] = int(value) if value.isdigit() else value
        if len(images) < len(self.shots):
            raise RuntimeError(f'{len(images)} of {len(self.shots)} screenshots were written; report {report}; game output:\n{log_text[-2000:]}')
        shots = {}
        for name, image in zip(self.shots, images):
            shots[name] = outdir / f'{name}.png'
            shutil.copy2(image, shots[name])
        return {'shots': shots, 'report': report, 'log': log_text}

    def step(self, text):
        """Add one command-line step; see the module docstring."""
        word, _, rest = text.strip().partition(' ')
        numbers = lambda: [float(v) for v in rest.split()]
        if word == 'move': self.move(*numbers())
        elif word == 'down': self.down(int(rest or 1))
        elif word == 'up': self.up(int(rest or 1))
        elif word == 'click': self.click(*numbers())
        elif word == 'drag': self.drag(*numbers())
        elif word == 'key': self.key(rest)
        elif word == 'press': self.press(rest)
        elif word == 'release': self.release(rest)
        elif word == 'chord': self.chord(rest)
        elif word == 'text': self.text(rest)
        elif word == 'wheel': self.wheel(float(rest))
        elif word == 'wait': self.wait(int(rest))
        elif word == 'shot': self.shot(rest)
        else: raise ValueError(f'unknown step: {text}')
        return self


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('binary', type=Path)
    parser.add_argument('pakdir', type=Path, help='folder holding pak0.pak')
    parser.add_argument('outdir', type=Path)
    parser.add_argument('steps', nargs='+')
    parser.add_argument('--width', type=int, default=1280)
    parser.add_argument('--height', type=int, default=720)
    parser.add_argument('--boot', action='append', help='console command to run at start (default: editor_new); repeatable')
    parser.add_argument('--keep', action='store_true', help='keep the working directory')
    parser.add_argument('--beside-running-game', action='store_true', help='run even though the game is already running')
    args = parser.parse_args()
    capture = Capture(args.binary, args.pakdir, args.width, args.height, args.boot or ['editor_new'])
    for step in args.steps:
        capture.step(step)
    result = capture.run(args.outdir, keep=args.keep, beside_running_game=args.beside_running_game)
    for name, path in result['shots'].items():
        print(f'{name}: {path}')
    print('report:', result['report'])


if __name__ == '__main__':
    sys.exit(main())
