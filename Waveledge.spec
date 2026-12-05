# -*- mode: python ; coding: utf-8 -*-
from pathlib import Path

from PyInstaller.utils.hooks import collect_submodules

root = Path(SPECPATH)
analysis = Analysis(
    [str(root / 'waveledge.py')],
    datas=[(str(root / 'assets' / 'waveledge.ico'), 'assets')],
    module_collection_mode={'PySide6': 'py', 'shiboken6': 'py'},
    hiddenimports=collect_submodules('winrt'),
    excludes=['comtypes.test', 'comtypes.server', 'numpy', 'PySide6.QtNetwork'],
)

# Qt's hooks also collect plugins for unrelated Qt modules. Keep the native
# Windows backend, its style, and the raster decoders used for artwork/icon.
qt_plugins = {
    'qwindows.dll', 'qmodernwindowsstyle.dll', 'qico.dll',
    'qjpeg.dll', 'qgif.dll', 'qwebp.dll',
}
qt_libraries = {'qt6core.dll', 'qt6gui.dll', 'qt6widgets.dll'}


def uses_binary(entry):
    name = Path(entry[0])
    base = name.name.lower()
    if name.parts[:2] == ('PySide6', 'plugins'):
        return base in qt_plugins
    if base.startswith('qt6') and name.suffix.lower() == '.dll':
        return base in qt_libraries
    if base == 'opengl32sw.dll':
        return False  # The player uses Qt's raster Widgets backend.
    # Use Windows' UCRT and the separately installed Microsoft VC++ runtime.
    if base.startswith(('api-ms-win-', 'ext-ms-win-', 'msvcp140', 'vcruntime140', 'concrt140')) or base == 'ucrtbase.dll':
        return False
    return True


analysis.binaries = [entry for entry in analysis.binaries if uses_binary(entry)]
analysis.datas = [entry for entry in analysis.datas if Path(entry[0]).parts[:2] != ('PySide6', 'translations')]
pyz = PYZ(analysis.pure)
exe = EXE(
    pyz,
    analysis.scripts,
    [],
    exclude_binaries=True,
    name='Waveledge',
    console=False,
    upx=False,
    icon=str(root / 'assets' / 'waveledge.ico'),
    version=str(root / 'version_info.txt'),
)
COLLECT(exe, analysis.binaries, analysis.datas, upx=False, name='Waveledge')
