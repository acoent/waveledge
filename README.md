<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="native/branding/wordmark-inverse.svg">
    <img src="native/branding/wordmark.svg" alt="Waveledge" width="234">
  </picture>
  <br>
  Music within reach.
</p>

**Waveledge** keeps Spotify controls and lyrics within reach on Windows. Change tracks from a compact always-on-top player, float the current verse over your work, or give the whole song the screen.

[Website](https://waveledge.frevex.com) · [Download for Windows x64](https://github.com/acoent/waveledge/releases/latest) · [Set up lyrics](#set-up-lyrics) · [What's new in 2.1](CHANGELOG.md)

## Three ways to listen

### Classic

![Compact player with album art, playback controls, progress and volume](docs/waveledge-2/classic.png)

Play, pause, skip, shuffle and seek. Adjust Spotify’s volume or mute it without changing the volume of your other apps. Drag the player to move it. Use the lyrics button to expand the current verse beneath the controls.

### Immersive

![Full lyrics with the current line and word highlighted above the playback dock](docs/waveledge-2/immersive.png)

Switch between **Focus** and **Full lyrics**. Scroll or drag the scrollbar to read ahead without interrupting playback. Select **Back to current** to follow along again, or click a timed line to jump to it. Press **F11** for fullscreen and **Esc** to leave it.

### Floating Lyrics

![A floating verse with the current word highlighted](docs/waveledge-2/floating.png)

Keep lyrics visible while the player is tucked away. Open **Settings → Floating** to move or resize the overlay, set its background opacity or let clicks pass through. Choose **Restore overlay** to bring it back to the primary display in editing mode.

Choose a dark, light, OLED or artwork-based theme, and a solid, gradient or slowly moving Ambient background. Adjust type, alignment, glow and motion in Settings. The examples above use synthetic track information and artwork.

## Install Waveledge 2.1

The same steps, with a direct download button, are at [waveledge.frevex.com](https://waveledge.frevex.com/#download).

You’ll need an **x64 Windows PC** and the [Spotify desktop app](https://www.spotify.com/download/windows/). Windows 11 is recommended. The underlying [Windows media interface](https://learn.microsoft.com/en-us/uwp/api/windows.media.control.globalsystemmediatransportcontrolssessionmanager) requires Windows 10 version 1809 or later. Compatibility with every Windows 10 build has not been verified.

1. Open [Releases](https://github.com/acoent/waveledge/releases) and find **Waveledge 2.1.0**. Download `Waveledge-2.1.0-windows-x64.zip` from **Assets**.
2. Compare the ZIP’s SHA-256 with the release notes. The Windows executable is unsigned.

   ```powershell
   Get-FileHash .\Waveledge-2.1.0-windows-x64.zip -Algorithm SHA256
   ```

3. Extract the ZIP to its own folder and run **Waveledge.exe**. No installer, Python, Qt or separate Visual C++ runtime installation is required. Because the app is unsigned, Windows SmartScreen may say *Windows protected your PC*. If you downloaded it from this repository’s releases, choose **More info**, then **Run anyway**.
4. Start playback in Spotify. If you’re upgrading, exit the previous version from its tray menu first. Settings from 2.0 carry over. You can keep the older folder separately.

By default, **×** hides the player. Click the notification-area icon to show it again. Right-click it to restore the player’s position and opacity or choose **Exit**. Launching Waveledge again asks the running copy to show its player.

## Set up lyrics

Open **Settings → Lyrics** and enable synchronized lyrics. Choose either source or use both.

- **Local files** — Choose a folder containing UTF-8 files such as `Artist - Title.lrc` or `Artist - Title.txt`. Waveledge checks that folder first. Use LRC for timed lyrics and plain text for reading.
- **Online lookup** — Optionally enable **Online lookup (LRCLIB)** and confirm the prompt. This is off by default. No Waveledge account or API key is needed.

Timing depends on the available lyrics. Word highlighting requires word timing. Use the timing offset to correct a track that runs early or late. Matches can be missing, ambiguous or inaccurate.

## Compatibility and privacy

Waveledge uses Windows media sessions and Core Audio. The Spotify web player is unsupported. Controls depend on what the desktop session exposes. Volume and mute require an unambiguous Spotify audio session on the default multimedia output. If disconnected, start a track in the desktop app and check for competing Spotify sessions.

Waveledge stores settings, including the selected lyrics folder and online preference, in `%LOCALAPPDATA%\Waveledge\settings.ini`. It keeps lyrics in memory and does not maintain a listening history or collect analytics.

With online lookup enabled, searches can send the title, artist, album and duration to **LRCLIB**. The service sees your IP address and client identifier. Its [privacy policy](https://lrclib.net/privacy) explains request logging and how search terms may appear in public suggestions. Leave online lookup off for local-only lyrics.

## Credits and license

Thanks to [LRCLIB](https://lrclib.net/docs) for optional lyrics lookup and to the [C++/WinRT](https://github.com/microsoft/cppwinrt) project. Waveledge is independent of Spotify and uses no Spotify Web API or Spotify credentials.

[MIT license](LICENSE) · [Native build and notices](docs/NATIVE.md) · [Version 1.x notices](THIRD-PARTY-NOTICES.md)

Music, lyrics, album artwork and third-party trademarks belong to their respective owners. Use content you have permission to display.
