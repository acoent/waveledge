# Building Waveledge 2.0

The Windows x64 distribution contains Waveledge.exe, [LICENSE](../LICENSE) and [NOTICES-2.0.txt](NOTICES-2.0.txt). The Python and Qt notices apply to the separate 1.x distribution.

## From source

Use a Windows x64 host with Visual Studio 2026, the Desktop development with C++ workload and Windows SDK including C++/WinRT. The release toolchain uses MSVC 14.51 and Windows SDK 10.0.28000.0. Build from a fresh checkout with the checked-in native ICOs. No Python or Node packages are needed.

```powershell
.\native\build.cmd
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
.\native\verify.ps1 -FixturesOnly
```

The build compiles the local theme and lyrics libraries, runs offline tests and benchmarks, and links `native\out\WaveledgeNative.exe`. The distribution names this same file `Waveledge.exe`. The fixture switch selects hidden synthetic playback. The separate network smoke tool is compiled but never run by these commands. The release uses C++20, optimization, the static release CRT and disabled C++/WinRT source locations. Build timestamps and toolchain versions can change hashes.

## Platform and third parties

- Windows 11 x64 is recommended. [Windows media sessions](https://learn.microsoft.com/en-us/uwp/api/windows.media.control.globalsystemmediatransportcontrolssessionmanager) require at least Windows 10 build 17763. Windows 11 corner styling is optional. This API floor is not a certification of older systems. See [Spotify device support](https://support.spotify.com/us/article/supported-devices-for-spotify/).
- Windows supplies WinRT, Core Audio, WinHTTP, Direct2D, DirectWrite and WIC. The Windows SDK C++/WinRT headers use the [MIT license](https://github.com/microsoft/cppwinrt/blob/master/LICENSE). See [Microsoft runtime linkage](https://learn.microsoft.com/en-us/cpp/c-runtime-library/crt-library-features) and [Visual Studio redistribution terms](https://learn.microsoft.com/en-us/visualstudio/releases/2026/redistribution).
- Waveledge connects to the local desktop session through Windows. It does not use a Spotify SDK or Web API. [Spotify terms](https://www.spotify.com/legal/end-user-agreement/) apply to Spotify and its content.
- Optional lyrics requests use the [LRCLIB API](https://lrclib.net/docs) with a Waveledge client identifier. Review [service terms](https://lrclib.net/terms) and [privacy](https://lrclib.net/privacy). API availability does not license third-party lyrics for redistribution. The public examples use synthetic text and artwork.
