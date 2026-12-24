# SPDX-License-Identifier: LGPL-2.1-or-later

import json
import runpy
import zipfile
from pathlib import Path

from driver import App, Gui, until

NAME = "AcceptanceWorkbench"


def catalog(root):
    import NetworkManager
    from AddonCatalog import AddonCatalog
    from addonmanager_workers_startup import CreateAddonListWorker
    from PySide6.QtGui import QImage

    NetworkManager.InitializeNetworkManager()
    from concurrent.futures import ThreadPoolExecutor

    with ThreadPoolExecutor(max_workers=1) as executor:
        download = executor.submit(CreateAddonListWorker.get_remote_cache, "addon_catalog")
        until(download.done, timeout=60)
        entries = AddonCatalog(json.loads(download.result()))
    ids = entries.get_available_addon_ids()
    assert ids, "Empty addon catalog"
    for key in ids:
        addon = entries.get_addon_from_id(key)
        if addon.icon_data and addon.description and not QImage.fromData(addon.icon_data).isNull():
            return
    raise AssertionError("No addon has both a description and a readable icon")


def dependency(root):
    from addonmanager_dependency_installer import DependencyInstaller
    from addonmanager_utilities import get_pip_target_directory

    # A local wheel exercises pip without trusting code from a package index.
    wheel = root / "acceptance_dep-1.0-py3-none-any.whl"
    info = "acceptance_dep-1.0.dist-info"
    with zipfile.ZipFile(wheel, "w") as archive:
        archive.writestr("acceptance_dep.py", "value = 42\n")
        archive.writestr(
            f"{info}/METADATA", "Metadata-Version: 2.1\nName: acceptance-dep\nVersion: 1.0\n"
        )
        archive.writestr(
            f"{info}/WHEEL", "Wheel-Version: 1.0\nRoot-Is-Purelib: true\nTag: py3-none-any\n"
        )
        archive.writestr(f"{info}/RECORD", "".join(f"{name},,\n" for name in archive.namelist()))
    target = Path(get_pip_target_directory())
    assert target.resolve().is_relative_to(root)
    installer = DependencyInstaller([], [str(wheel)], [])
    installer.run()
    assert installer.required_succeeded
    assert (target / "acceptance_dep.py").is_file()


def macro(root):
    from Addon import Addon
    from addonmanager_macro import Macro
    from addonmanager_installer import MacroInstaller

    addon = Addon("Acceptance")
    addon.macro = Macro("Acceptance")
    addon.macro.code = 'import FreeCAD\nFreeCAD.newDocument("InstalledMacro")\n'
    folder = Path(App.getUserMacroDir(True))
    assert folder.resolve().is_relative_to(root)
    assert MacroInstaller(addon).run()
    runpy.run_path(str(folder / addon.macro.filename))
    return App.ActiveDocument.Name


def install(root, action="FreeCAD.newDocument('Model_one')"):
    from Addon import Addon
    from addonmanager_installer import AddonInstaller, InstallationMethod

    source = root / "source"
    source.mkdir(exist_ok=True)
    (source / "InitGui.py").write_text(f"""import FreeCAD, FreeCADGui
class AcceptanceWorkbench(Workbench):
    MenuText = 'Acceptance'
    def Initialize(self):
        class CreateModel:
            def GetResources(self):
                return {{'MenuText': 'Create model'}}
            def Activated(self):
                {action}
        FreeCADGui.addCommand('Acceptance_Create', CreateModel())
        self.appendToolbar('Acceptance', ['Acceptance_Create'])
FreeCADGui.addWorkbench(AcceptanceWorkbench())
""")
    addon = Addon(NAME, str(source))
    installer = AddonInstaller(addon)
    assert Path(installer.installation_path).resolve().is_relative_to(root)
    assert installer.run(InstallationMethod.COPY)
    assert (Path(installer.installation_path) / NAME / "InitGui.py").is_file()


def custom(root, url, branch):
    from Addon import Addon
    from addonmanager_installer import AddonInstaller, InstallationMethod

    addon = Addon(NAME, url, branch=branch)
    addon.prefer_git = True
    installer = AddonInstaller(addon)
    assert Path(installer.installation_path).resolve().is_relative_to(root)
    assert installer.run(InstallationMethod.GIT)
    checkout = Path(installer.installation_path) / NAME
    assert (checkout / ".git").is_dir()
    if Path(url).is_absolute():
        assert (checkout / "InitGui.py").read_text() == "# AcceptanceWorkbench\n"


def use_workbench():
    Gui.activateWorkbench(NAME)
    assert Gui.activeWorkbench().name() == NAME
    Gui.runCommand("Acceptance_Create")
    return App.ActiveDocument.Name


def use_and_update(root):
    model = use_workbench()
    dependency(root)
    install(root, "import acceptance_dep; FreeCAD.newDocument(f'Model_{acceptance_dep.value}')")
    return model


def use_and_uninstall(root):
    from Addon import Addon
    from addonmanager_uninstaller import AddonUninstaller

    model = use_workbench()
    assert AddonUninstaller(Addon(NAME)).run()
    return model


def check_removed(root):
    assert NAME not in Gui.listWorkbenches()
    assert "Acceptance_Create" not in Gui.listCommands()
    assert not (Path(App.getUserAppDataDir()) / "Mod" / NAME).exists()
