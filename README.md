![waveledge](assets/wordmark.svg)

**Music within reach.**

Waveledge is an independent, lightweight, always-on-top Windows media controller for the Spotify desktop client. It uses native Windows media and per-application audio controls. Waveledge is not a streaming service and is not affiliated with Spotify.

![Waveledge showing example playback with shuffle on](docs/screenshots/waveledge-player.png)

## Download

Open the [1.0.0 release](https://github.com/acoent/waveledge/releases/tag/v1.0.0). If the Windows ZIP is available, download `Waveledge-1.0.0-windows-x64.zip` and compare its hash with the adjacent SHA-256 file.

```powershell
Get-FileHash .\Waveledge-1.0.0-windows-x64.zip -Algorithm SHA256
```

Extract the entire archive and run `Waveledge.exe` from the extracted folder. Keep `_internal` and the license files with it. The portable folder includes Python. Windows may prompt for an unfamiliar unsigned executable, and managed policy may block it. [Microsoft SmartScreen guidance](https://learn.microsoft.com/windows/apps/package-and-deploy/smartscreen-reputation)

## Requirements

- Windows x64, the Spotify desktop client, and the [Microsoft Visual C++ x64 Redistributable](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist). The ZIP uses the installed Microsoft runtime.
- Windows 10 version 1809 or later and Windows 11 are dependency targets. Waveledge was verified on one Windows 11 x64 desktop.
- CPython 3.13 x64 for running from source or building.

## Use Waveledge

- Drag the background to move the player. It stays above ordinary application windows.
- View the current track, artwork, and progress. Use play/pause, previous, next, shuffle, and seek when the Windows media session exposes them.
- Open the speaker popup for Spotify-only volume and mute. A white shuffle icon with a dot means On, a gray icon means Off, and a dimmed disabled icon means unavailable.
- Click **X** to hide Waveledge to the notification area. Click the tray icon to show or hide it, or choose **Exit** from the tray menu to quit. Without a system tray, **X** exits.

## Build and test

From the source folder in PowerShell, use the pinned Windows dependencies.

```powershell
py -3.13 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements-build.txt
.\.venv\Scripts\python.exe waveledge.py
.\.venv\Scripts\python.exe -m unittest discover -s tests -v
.\build.bat
```

The build uses `Waveledge.spec` and writes the portable app to `dist\waveledge\Waveledge`. The checked-in pins and build scripts define repeatable inputs. Byte-for-byte identical outputs across machines have yet to be established. The canonical logo is `assets/waveledge.svg`. Run `tools/generate_icons.py` with the same environment to regenerate the ICO and PNG.

## Architecture and privacy

PySide6 runs the widget on Qt’s main thread. An asyncio worker subscribes to Windows media-session events and uses a one-second fallback for missed events. A bounded queue preserves playback and navigation actions and coalesces pending seeks. Metadata and artwork load separately. Windows Core Audio controls Spotify’s audio session on the default output.

Waveledge uses local Windows interfaces. It has no Waveledge account, separate Spotify authentication, telemetry, or listening-history storage. It reads track data into memory to display it. Repository screenshots use synthetic metadata and Waveledge artwork.

## Known limitations

- Start playback in the Spotify desktop client if Waveledge is waiting for a media session. The browser player is outside the supported setup.
- Spotify and Windows can delay, omit, or reject controls and metadata. Some playback situations disable shuffle, seeking, or navigation. Propagation can take longer during rapid input.
- Volume and mute are available when Spotify has a usable audio session on the default output device.
- A second Windows installation, Windows 10, different output endpoints, and sleep/resume were outside the final verification run.

## License

Original Waveledge code and assets are MIT licensed. The release uses Qt and PySide6 under LGPL terms alongside other components. See [third-party notices](THIRD-PARTY-NOTICES.md), [redistribution and replacement instructions](docs/REDISTRIBUTION.md), and the [changelog](CHANGELOG.md).
