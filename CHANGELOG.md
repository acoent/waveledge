# Release notes

## 2.1.0

A clearer Settings window, motion you can tell apart, and a new Ambient background.

- Settings is redesigned: plain descriptions, previews of each theme and lyric view, and a reason beside any option that is unavailable. The window fits your screen and scrolls when it needs to.
- Off, Subtle, Standard and Expressive motion now each behave differently. Choosing one plays it once in the player.
- The Ambient background is rebuilt: soft color from the album cover, drifting slowly. It has its own movement control, separate from interface motion, and comes to rest while playback is paused.
- Play, Previous and Next in the player respond to a click at once. The icon still changes only when Spotify confirms the new state.
- Lyric view names match in Settings and the tray menu.

Settings from 2.0 carry over. If you had motion turned off, the Ambient background stays still after upgrading. Exit 2.0 from its tray menu before starting 2.1.

## 2.0.0

Waveledge moves from Python and Qt to a native Windows x64 application. The ZIP contains one executable and its license notices.

- Read synchronized lyrics in Classic, Floating or Immersive views. Browse ahead, follow timed words or jump to a line.
- Choose local files or opt into LRCLIB lookup. Online access starts off.
- Personalize typography, artwork-based colors, backgrounds and motion.
- Keep the player and floating lyrics in separate positions. Restore either from the tray or Settings.
- Look for the new Undertow W in the player and notification area.

Exit version 1.x before launching 2.0. Extract to a fresh folder to keep the previous installation intact.

## 1.0.0

Waveledge is the first public release of the compact Windows player for the Spotify desktop client.

- See track details, artwork, and playback progress in an always-on-top widget.
- Control play/pause, track navigation, shuffle, and seeking through Windows media sessions. Adjust Spotify-only volume and mute through Windows Core Audio.
- Hide the widget with X and restore it from the tray. Choose Exit in the tray menu to end the application.
- Windows notifications keep playback state current. The player preserves the order of rapid discrete actions and keeps its artwork work separate from control feedback.
- The Waveledge soundwave, monochrome palette, and Windows icon are used throughout the release. The original source and assets are MIT licensed.

The Windows x64 distribution is a portable folder with replaceable Qt libraries. It requires the Microsoft Visual C++ x64 Redistributable and is unsigned. See the release notes and third-party notices for verification and redistribution details.
