# SPDX-License-Identifier: LGPL-2.1-or-later

from pathlib import Path

import pytest

from mac import PROBES, running


@pytest.fixture(scope="module", params=["preferences", "addon", "safe"])
def restarted(request, restart):
    return restart(request.param)


def test_preferences_restart(restart):
    # Change the workbench selector type and accept the restart prompt.
    assert restart("preferences")["after"]["selector"] == 1


def test_addon_restart(restart):
    # Restart using Addon Manager after installing a workbench.
    assert restart("addon")["after"]["addon"]


def test_safe_mode_restart(restart):
    # Enter safe mode from the Help menu and verify it takes effect.
    assert restart("safe")["after"]["safe"] == "1"


def test_migration_restart(fc, tmp_path):
    library = tmp_path / "Library"
    # The navigation driver's directory monitor can hang on exit in an empty home.
    for name in ("navlib", "Cfg", "Applications", "3DxNLServer"):
        (library / "Preferences/3Dconnexion" / name).mkdir(parents=True)
    config = library / "Preferences/FreeCAD"
    config.mkdir(parents=True)
    (config / "user.cfg").write_text("""<FCParameters><FCParamGroup Name="Root">
<FCParamGroup Name="BaseApp"><FCParamGroup Name="Preferences"><FCParamGroup Name="Acceptance">
<FCText Name="marker">legacy</FCText>
</FCParamGroup></FCParamGroup></FCParamGroup></FCParamGroup></FCParameters>""")

    # The migration dialog runs before command-line scripts, but after InitGui.py.
    addon = library / "Application Support/FreeCAD/Mod/MigrationProbe"
    addon.mkdir(parents=True)
    (addon / "InitGui.py").write_text(
        f"import sys\nsys.path.insert(0, {str(PROBES)!r})\n"
        f"import restart\nrestart.migrate({str(tmp_path.resolve())!r})\n"
    )

    result = fc.run(tmp_path, "restart.migrated")
    assert len(result["pids"]) == 2
    first, second = result["pids"]
    assert first != second and not running(first)
    assert result["pid"] == second
    assert result["menu"] == "FreeCAD" and result["dock"]
    assert result["id"] == "org.freecad.FreeCAD" and result["instances"] == 1
    if Path("/Library/Frameworks/3DconnexionNavlib.framework").exists():
        assert result["nav"]
    assert result["graph"] > 0


def test_process_replaced(restarted):
    # Check that the old process exits and a new one takes over.
    assert restarted["before"]["pid"] != restarted["after"]["pid"]
    assert not running(restarted["before"]["pid"])


def test_bundle_identity(restarted):
    # Check that macOS still identifies the restarted process as FreeCAD.
    assert restarted["after"]["id"] == restarted["before"]["id"] == "org.freecad.FreeCAD"


def test_dock_icon(restarted):
    # Compare the running application's macOS icon before and after restarting.
    assert restarted["after"]["dock"] and restarted["after"]["dock"] == restarted["before"]["dock"]


def test_menu_name(restarted):
    # Check that restarting preserves the menu bar name.
    assert restarted["after"]["menu"] == restarted["before"]["menu"] == "FreeCAD"


def test_3dconnexion(restarted):
    # Check that the navigation driver reconnects after restart.
    if not Path("/Library/Frameworks/3DconnexionNavlib.framework").exists():
        pytest.skip("3Dconnexion driver not installed")
    assert restarted["before"]["nav"] and restarted["after"]["nav"]


def test_profile_and_preferences(restarted):
    # A normal restart keeps the profile; safe mode isolates it in a temporary directory.
    if restarted["after"]["safe"] == "1":
        assert restarted["after"]["profile"] != restarted["before"]["profile"]
        return
    assert restarted["after"]["profile"] == restarted["before"]["profile"]
    assert restarted["after"]["saved"] == "restart"


def test_dependency_graph(restarted):
    # Render a dependency graph in the restarted app.
    assert restarted["after"]["graph"] > 0


def test_single_dock_entry(restarted):
    # Check that LaunchServices lists only one instance of this executable.
    assert restarted["after"]["instances"] == 1


def test_cancel_unsaved(fc, tmp_path):
    # Cancel closing an unsaved model during restart and keep editing it.
    assert fc.run(tmp_path, "restart.cancel") == pytest.approx(2300)
