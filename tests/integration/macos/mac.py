# SPDX-License-Identifier: LGPL-2.1-or-later

import json
import os
import shutil
import signal
import subprocess
import time
from dataclasses import dataclass
from pathlib import Path

import pytest

SYSTEM_PATH = "/usr/bin:/bin:/usr/sbin:/sbin"
BREW = Path("/opt/homebrew" if Path("/opt/homebrew").is_dir() else "/usr/local")
PROBES = Path(__file__).resolve().parent / "probes"


def output(*args, **kwargs):
    return subprocess.check_output(args, text=True, timeout=90, **kwargs).strip()


def required(name):
    value = os.getenv(name)
    if not value:
        pytest.skip(f"{name} not supplied")
    return Path(value).expanduser().absolute()


def isolated_command(*blocked):
    # Deny access to the original build even when testing on the packager's Mac.
    paths = [Path("/usr/local"), Path("/opt/homebrew"), *blocked]
    if os.getenv("FREECAD_BUILD_ROOT"):
        paths.append(required("FREECAD_BUILD_ROOT"))
    rules = " ".join(f"(subpath {json.dumps(str(p.resolve()), ensure_ascii=False)})" for p in paths)
    return ["/usr/bin/sandbox-exec", "-p", f"(version 1)(allow default)(deny file-read* {rules})"]


def environment(root):
    root.mkdir(parents=True, exist_ok=True)
    return dict(
        FREECAD_USER_HOME=str(root),
        FREECAD_USER_DATA=str(root),
        FREECAD_USER_TEMP=str(root),
        TMPDIR=str(root) + "/",
        PATH=SYSTEM_PATH,
        PYTHONNOUSERSITE="1",
    )


def read(path):
    return path.read_text(errors="replace") if path.exists() else ""


def wait_until(condition, seconds=30):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if condition():
            return True
        time.sleep(0.15)
    return False


def stop_probe(script):
    # A hung Qt event loop can't run its own timeout. Match only our isolated launch.
    for line in output("ps", "-axww", "-o", "pid=,command=").splitlines():
        if not line.rstrip().endswith(str(script)) and f"{script} --safe-mode" not in line:
            continue
        try:
            os.kill(int(line.split()[0]), signal.SIGTERM)
        except ProcessLookupError:
            pass


def running(pid):
    return subprocess.run(["ps", "-p", str(pid)], stdout=subprocess.DEVNULL).returncode == 0


def attribute(item, name):
    import ApplicationServices as ax

    return ax.AXUIElementCopyAttributeValue(item, name, None)[1]


def ax_app(identifier):
    import ApplicationServices as ax
    from AppKit import NSRunningApplication

    assert ax.AXIsProcessTrusted(), "Accessibility permission required"
    (app,) = NSRunningApplication.runningApplicationsWithBundleIdentifier_(identifier)
    return ax.AXUIElementCreateApplication(app.processIdentifier())


def frame(item):
    import ApplicationServices as ax

    _, point = ax.AXValueGetValue(attribute(item, "AXPosition"), ax.kAXValueCGPointType, None)
    _, size = ax.AXValueGetValue(attribute(item, "AXSize"), ax.kAXValueCGSizeType, None)
    return point.x, point.y, size.width, size.height


def dock_frame(bundle):
    shelf = attribute(ax_app("com.apple.dock"), "AXChildren")[0]
    for item in attribute(shelf, "AXChildren"):
        url = attribute(item, "AXURL")
        if not url or Path(url.path()).resolve() != bundle.resolve():
            continue
        return frame(item)
    pytest.fail(f"No Dock entry for {bundle}")


def foreground(pid):
    from AppKit import NSWorkspace
    from Foundation import NSDate, NSRunLoop

    def active():
        NSRunLoop.currentRunLoop().runUntilDate_(NSDate.dateWithTimeIntervalSinceNow_(0.05))
        return NSWorkspace.sharedWorkspace().frontmostApplication().processIdentifier() == pid

    assert wait_until(active, 3), f"FreeCAD {pid} is not frontmost"


def reveal_dock(bundle):
    import Quartz as q

    x, y, w, h = dock_frame(bundle)
    bounds = q.CGDisplayBounds(q.CGMainDisplayID()).size
    if 0 <= x <= bounds.width - w and 0 <= y <= bounds.height - h:
        return x, y, w, h

    # An auto-hidden Dock reports its tiles outside the display.
    edge = (max(0, min(x + w / 2, bounds.width - 1)), max(0, min(y + h / 2, bounds.height - 1)))
    q.CGEventPost(q.kCGHIDEventTap, q.CGEventCreateMouseEvent(None, q.kCGEventMouseMoved, edge, 0))
    time.sleep(0.8)
    return dock_frame(bundle)


def drag_document(path, bundle, pid):
    import ApplicationServices as ax

    foreground(pid)
    finder = ax_app("com.apple.finder")
    subprocess.run(["open", "-R", path], check=True, timeout=5)

    def selected(item):
        if attribute(item, "AXSelected") and attribute(item, "AXRole") in (
            "AXTextField",
            "AXImage",
        ):
            if (
                attribute(item, "AXValue") in (path.name, path.stem)
                or attribute(item, "AXTitle") == path.name
            ):
                return item
        for child in attribute(item, "AXChildren") or []:
            match = selected(child)
            if match:
                return match

    def opened():
        window = attribute(finder, "AXFocusedWindow")
        return window and attribute(window, "AXTitle") == path.parent.name

    assert wait_until(opened, 5), path
    window = attribute(finder, "AXFocusedWindow")
    try:
        assert wait_until(lambda: selected(window), 5), path
        x, y, w, h = frame(selected(window))
        drag((x + w / 2, y + h / 2), bundle)
    finally:
        ax.AXUIElementPerformAction(attribute(window, "AXCloseButton"), "AXPress")


def drag(start, bundle):
    import Quartz as q

    x, y, w, h = dock_frame(bundle)
    bounds = q.CGDisplayBounds(q.CGMainDisplayID()).size
    target = (max(0, min(x + w / 2, bounds.width - 1)), max(0, min(y + h / 2, bounds.height - 1)))

    def post(kind, point):
        event = q.CGEventCreateMouseEvent(None, kind, point, q.kCGMouseButtonLeft)
        q.CGEventPost(q.kCGHIDEventTap, event)
        time.sleep(0.04)

    def move(source, dest):
        for i in range(1, 21):
            point = tuple(a + (b - a) * i / 20 for a, b in zip(source, dest))
            post(q.kCGEventLeftMouseDragged, point)

    original = q.CGEventGetLocation(q.CGEventCreate(None))
    post(q.kCGEventMouseMoved, start)
    post(q.kCGEventLeftMouseDown, start)
    try:
        move(start, target)
        time.sleep(0.8)
        x, y, w, h = dock_frame(bundle)
        assert 0 <= y < bounds.height and 0 <= x < bounds.width, (x, y, w, h)
        # Finder needs drag events over the revealed tile before it accepts the drop.
        center = (x + w / 2, y + h / 2)
        move(target, center)
        target = center
        time.sleep(0.3)
    finally:
        post(q.kCGEventLeftMouseUp, target)
        time.sleep(0.6)
        post(q.kCGEventMouseMoved, original)


def capture(root, frame):
    import cv2
    import Quartz as q

    assert q.CGPreflightScreenCaptureAccess(), "Screen Recording permission required"
    path = root / "capture.png"
    region = ",".join(str(round(n)) for n in frame)
    try:
        subprocess.run(["screencapture", "-x", "-R" + region, path], check=True, timeout=5)
        return cv2.imread(str(path))
    finally:
        path.unlink(missing_ok=True)


def contains_image(screen, image, widths):
    import cv2

    # Compare only opaque pixels so the desktop background cannot affect the match.
    for width in widths:
        sample = cv2.resize(image, (width, width), interpolation=cv2.INTER_AREA)
        mask = (sample[:, :, 3] > 220).astype("uint8")
        if not mask.any() or width > min(screen.shape[:2]):
            continue
        diff = cv2.matchTemplate(screen, sample[:, :, :3], cv2.TM_SQDIFF, mask=mask)
        if diff.min() / (3 * mask.sum()) < 30**2:
            return True
    return False


def switcher(root, pid, name, icon):
    import cv2
    import Quartz as q
    import Vision
    from Foundation import NSData, NSDictionary

    def key(code, down, flags):
        event = q.CGEventCreateKeyboardEvent(None, code, down)
        q.CGEventSetFlags(event, flags)
        q.CGEventPost(q.kCGHIDEventTap, event)
        time.sleep(0.08)

    foreground(pid)
    assert q.CGPreflightPostEventAccess(), "Accessibility permission required"
    cmd = q.kCGEventFlagMaskCommand
    bounds = q.CGDisplayBounds(q.CGMainDisplayID()).size
    try:
        # Cmd+Tab selects the previous app. Shift+Tab selects FreeCAD again.
        key(55, True, cmd)
        for flags in (cmd, cmd | q.kCGEventFlagMaskShift):
            key(48, True, flags)
            key(48, False, flags)
            time.sleep(0.35)
        height = min(320, bounds.height)
        screen = capture(root, (0, (bounds.height - height) / 2, bounds.width, height))
    finally:
        key(53, True, cmd)
        key(53, False, cmd)
        key(55, False, 0)

    request = Vision.VNRecognizeTextRequest.alloc().init()
    request.setUsesLanguageCorrection_(False)
    raw = cv2.imencode(".png", screen)[1].tobytes()
    data = NSData.dataWithBytes_length_(raw, len(raw))
    handler = Vision.VNImageRequestHandler.alloc().initWithData_options_(
        data, NSDictionary.dictionary()
    )
    ok, error = handler.performRequests_error_([request], None)
    assert ok, error
    labels = []
    for obs in request.results():
        box = obs.boundingBox()
        h, w = screen.shape[:2]
        center = round((box.origin.x + box.size.width / 2) * w)
        bottom = round((1 - box.origin.y) * h)
        scale = w / bounds.width
        if bottom < h / 2 or bottom > h * 0.91:
            continue
        radius = round(86 * scale)
        area = screen[:bottom, max(0, center - radius) : center + radius]
        if contains_image(area, icon, range(round(36 * scale), 2 * radius, 4)):
            label = obs.topCandidates_(1)[0].string()
            labels.append(label)
            if label.casefold() == name.casefold():
                return
    pytest.fail(f"Expected switcher label {name!r} under the product icon, got {labels!r}")


@dataclass(frozen=True)
class Install:
    exe: Path
    home: Path
    app: Path | None = None

    @classmethod
    def bundle(cls, app):
        contents = app / "Contents"
        return cls(contents / "MacOS/FreeCAD", contents / "Resources", app)

    def console(self, root, *args):
        return output(
            self.home / "bin/freecadcmd", *args, cwd=root, env={**os.environ, **environment(root)}
        )

    def run(
        self, root, case, *params, direct=None, env=None, documents=(), command=(), desktop=None
    ):
        root = root.resolve()
        settings = environment(root)
        if not self.app or self.home.name == "Contents":
            settings["PATH"] = f"{BREW}/bin:{SYSTEM_PATH}"
        settings.update(env or {})
        # The relocation sandbox may deny access to this checkout.
        probes = PROBES
        if command:
            probes = shutil.copytree(
                PROBES, root / "probes", ignore=shutil.ignore_patterns("__pycache__")
            )

        script = root / "probe.py"
        script.write_text(
            f"import sys\nsys.path.insert(0, {str(probes)!r})\n"
            f"import driver\ndriver.start({str(root)!r}, {case!r}, {params!r})\n"
        )
        args = ["--log-file", root / "fc.log"]
        if case == "restart.migrated":
            # Custom FreeCAD paths disable migration. Isolate the macOS home instead.
            del settings["FREECAD_USER_HOME"], settings["FREECAD_USER_DATA"]
            settings["CFFIXED_USER_HOME"] = str(root)
        else:
            args.extend(["-u", root / "user.cfg", "-s", root / "system.cfg"])
        args.append(script)
        log = root / "output.log"
        result = root / "result.json"
        result.unlink(missing_ok=True)
        proc = None
        started = time.monotonic()
        if self.app and not direct and not command:
            flags = [arg for k, v in settings.items() for arg in ("--env", f"{k}={v}")]
            subprocess.run(
                [
                    "open",
                    "-n",
                    "-a",
                    self.app,
                    *flags,
                    "--stdout",
                    log,
                    "--stderr",
                    root / "stderr",
                    *documents,
                    "--args",
                    *args,
                ],
                check=True,
                timeout=20,
            )
        else:
            with log.open("w") as stream:
                proc = subprocess.Popen(
                    [*command, direct or self.exe, *args],
                    cwd=root,
                    stdout=stream,
                    stderr=subprocess.STDOUT,
                    env={**os.environ, **settings},
                )
        try:
            if desktop:
                ready = root / "ready"
                assert wait_until(lambda: read(ready).isdigit() or result.exists()), root
                if ready.exists():
                    try:
                        desktop(int(read(ready)))
                    finally:
                        (root / "done").touch()
            if not wait_until(result.exists, 90 if case == "addons.catalog" else 25):
                logs = "\n".join(
                    read(path)[-1600:] for path in (log, root / "stderr", root / "fc.log")
                )
                pytest.fail(f"{case} timed out: {root}\n{logs}")
            data = json.loads(result.read_text())
            if "error" in data:
                pytest.fail(data["error"] + f"\nLogs: {root}")
            if proc:
                assert proc.wait(timeout=15) == 0, read(log)[-1200:]
            assert wait_until(lambda: not running(data["pid"]), 15), f"FreeCAD did not exit: {root}"
            return data["value"]
        except BaseException:
            stop_probe(script)
            if proc and proc.poll() is None:
                proc.terminate()
                proc.wait(timeout=10)
            raise
        finally:
            elapsed = time.monotonic() - started
            (root / "duration.txt").write_text(f"{elapsed:.3f}s {case} {params!r}\n")
