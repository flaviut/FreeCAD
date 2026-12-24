# SPDX-License-Identifier: LGPL-2.1-or-later

from pathlib import Path
import plistlib
import subprocess
from zipfile import ZipFile

import pytest

from mac import (
    Install,
    capture,
    contains_image,
    foreground,
    required,
    reveal_dock,
    switcher,
    wait_until,
)


@pytest.fixture(scope="module", params=["stock", "application", "exename"])
def product(request, fc):
    if request.param == "stock":
        return fc, "FreeCAD"
    build = Install.bundle(required(f"FREECAD_{request.param.upper()}_APP"))
    import xml.etree.ElementTree as ET

    branding = ET.parse(build.home / "bin/branding.xml")
    if request.param == "exename":
        assert not branding.findtext("Application")
    name = branding.findtext("Application" if request.param == "application" else "ExeName")
    assert name and name != "FreeCAD"
    return build, name


@pytest.fixture(scope="module")
def identity(product, tmp_path_factory):
    build, name = product
    return build.run(tmp_path_factory.mktemp("menu"), "identity.snapshot")


@pytest.mark.headless
def test_finder_name(product):
    from Foundation import NSFileManager

    build, name = product
    displayed = NSFileManager.defaultManager().displayNameAtPath_(str(build.app))
    assert displayed in (name, f"{name}.app")


def test_menu_bar_name(product, identity):
    # Check the application name beside the Apple menu.
    assert identity["menu"] == product[1]


def test_about_menu(product, identity):
    # Check the application name in the About command.
    assert f"About {product[1]}" in identity["items"]


def test_hide_menu(product, identity):
    # Check the application name in the Hide command.
    assert f"Hide {product[1]}" in identity["items"]


def test_quit_menu(product, identity):
    # Check the application name in the Quit command.
    assert f"Quit {product[1]}" in identity["items"]


def test_about_dialog(product, tmp_path):
    # Open About and check the product name and version.
    build, name = product
    about = build.run(tmp_path, "identity.about")
    assert name in about["name"] and about["expected"] in about["version"]


@pytest.fixture(scope="module")
def icon(product, tmp_path_factory):
    import cv2

    build, _ = product
    plist = plistlib.loads((build.app / "Contents/Info.plist").read_bytes())
    source = build.home / plist["CFBundleIconFile"]
    png = tmp_path_factory.mktemp("icon") / "icon.png"
    subprocess.run(["sips", "-s", "format", "png", source, "--out", png], check=True, timeout=10)
    return cv2.imread(str(png), cv2.IMREAD_UNCHANGED)


def test_dock_icon(product, icon, tmp_path):
    build, _ = product

    def inspect(pid):
        import Quartz as q

        foreground(pid)
        original = q.CGEventGetLocation(q.CGEventCreate(None))
        try:
            screen = capture(tmp_path, reveal_dock(build.app))
        finally:
            q.CGWarpMouseCursorPosition(original)
        size = min(screen.shape[:2])
        assert contains_image(screen, icon, range(size, size // 2, -1))

    build.run(tmp_path, "core.desktop", None, desktop=inspect)


def test_app_switcher(product, icon, tmp_path):
    build, name = product
    build.run(
        tmp_path, "core.desktop", None, desktop=lambda pid: switcher(tmp_path, pid, name, icon)
    )


def test_activity_monitor(product, identity):
    # Check the process name macOS displays for the running application.
    assert identity["name"] == product[1]


def test_launch_services(product, identity):
    # Check which app macOS associates with the running process.
    build, _ = product
    plist = plistlib.loads((build.app / "Contents/Info.plist").read_bytes())
    assert identity["id"] == plist["CFBundleIdentifier"]
    assert Path(identity["exe"]).samefile(build.exe)


def test_3dconnexion_init(identity):
    # Check that the installed 3Dconnexion driver recognizes FreeCAD.
    if not Path("/Library/Frameworks/3DconnexionNavlib.framework").exists():
        pytest.skip("3Dconnexion driver not installed")
    assert identity["nav"]


@pytest.mark.manual
def test_spacemouse_navigation(fc, check):
    # Pan, zoom and rotate a model using a physical SpaceMouse.
    check(f"Open a model in {fc.app}. Can the SpaceMouse pan, zoom and rotate it?")


@pytest.fixture
def model_image(example_file):
    import cv2
    import numpy as np

    with ZipFile(example_file) as doc:
        data = doc.read("thumbnails/Thumbnail.png")
    return cv2.imdecode(np.frombuffer(data, np.uint8), cv2.IMREAD_UNCHANGED)


def test_quick_look_thumbnail(example_file, model_image, tmp_path):
    import cv2

    size = model_image.shape[0]
    subprocess.run(
        ["qlmanage", "-x", "-t", "-s", str(size), "-o", tmp_path, example_file],
        check=True,
        timeout=20,
    )
    thumbnail = cv2.imread(str(example_file) + ".png", cv2.IMREAD_UNCHANGED)
    assert thumbnail is not None and thumbnail.shape == model_image.shape
    assert cv2.absdiff(thumbnail, model_image).mean() < 2


def test_quick_look_preview(example_file, model_image, tmp_path):
    import AppKit as kit
    import Quartz as q
    from Foundation import NSDate, NSRunLoop, NSURL

    # Modern preview extensions render into a remote view, not a qlmanage output file.
    kit.NSApplication.sharedApplication()
    frame = kit.NSMakeRect(0, 0, 384, 384)
    window = kit.NSWindow.alloc().initWithContentRect_styleMask_backing_defer_(
        frame, kit.NSWindowStyleMaskBorderless, kit.NSBackingStoreBuffered, False
    )
    window.setReleasedWhenClosed_(False)
    preview = q.QLPreviewView.alloc().initWithFrame_style_(frame, q.QLPreviewViewStyleNormal)
    window.setContentView_(preview)
    window.center()
    window.orderFrontRegardless()

    def visible():
        NSRunLoop.currentRunLoop().runUntilDate_(NSDate.dateWithTimeIntervalSinceNow_(0.3))
        bounds = window.frame()
        y = kit.NSScreen.screens()[0].frame().size.height - kit.NSMaxY(bounds)
        screen = capture(tmp_path, (bounds.origin.x, y, bounds.size.width, bounds.size.height))
        size = min(screen.shape[:2])
        return contains_image(screen, model_image, range(size, size // 4, -4))

    try:
        preview.setPreviewItem_(NSURL.fileURLWithPath_(str(example_file)))
        assert wait_until(visible, 12), "Quick Look did not render the embedded model"
    finally:
        preview.close()
        window.close()
