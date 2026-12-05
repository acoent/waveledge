# -*- coding: utf-8 -*-
"""Waveledge, a compact Windows widget for the Spotify desktop client."""

import os
import sys
import time
import asyncio
import threading
import logging
from collections import deque
from dataclasses import dataclass, replace
from datetime import datetime
from typing import Optional

APP_NAME = "Waveledge"
APP_VERSION = "1.0.0"
APP_ID = "acoent.waveledge"
APP_ICON = os.path.join("assets", "waveledge.ico")


def resource_path(relative_path: str) -> str:
    """Resolve a path to a bundled resource (e.g. the application icon).

    Resolves assets relative to the source or to the PyInstaller bundle.
    """
    base_path = getattr(sys, "_MEIPASS", os.path.dirname(os.path.abspath(__file__)))
    return os.path.join(base_path, relative_path)

# ---------------------------------------------------------------------------
# Platform / dependency checks up front, so failures are readable instead
# of a raw traceback - and visible at all, since a --windowed PyInstaller
# build has no console window for print()/stderr to show up in.
# ---------------------------------------------------------------------------

def _fatal_startup_error(message: str):
    """Show a native message box (no Qt needed yet) and exit."""
    if sys.platform.startswith("win"):
        try:
            import ctypes
            ctypes.windll.user32.MessageBoxW(0, message, APP_NAME, 0x10)
        except Exception:
            print(message, file=sys.stderr)
    else:
        print(message, file=sys.stderr)
    sys.exit(1)


if not sys.platform.startswith("win"):
    _fatal_startup_error(
        "This app only runs on Windows: it relies on "
        "GlobalSystemMediaTransportControlsSessionManager and Windows Core "
        "Audio, neither of which exist on other operating systems."
    )

_missing = []
try:
    from PySide6.QtCore import Qt, QTimer, Signal, QObject, QPoint, QByteArray, QBuffer, QIODevice, QRectF, QPointF, QRect
    from PySide6.QtGui import (
        QPixmap, QPainter, QPainterPath, QColor, QCursor, QGuiApplication, QIcon, QPen, QImage, QImageReader,
    )
    from PySide6.QtWidgets import (
        QApplication, QWidget, QLabel, QPushButton, QHBoxLayout, QVBoxLayout,
        QSlider, QMenu, QSystemTrayIcon, QStyle, QStyleOptionSlider, QToolTip,
    )
except ImportError:
    _missing.append("PySide6")

try:
    from winrt.windows.media.control import (
        GlobalSystemMediaTransportControlsSessionManager as MediaManager,
        GlobalSystemMediaTransportControlsSessionPlaybackStatus as PlaybackStatus,
    )
    from winrt.windows.storage.streams import DataReader
except ImportError:
    _missing.append("winrt-Windows.Media.Control / winrt-Windows.Storage.Streams")

try:
    from pycaw.pycaw import AudioUtilities
    from pycaw.constants import AudioSessionState
except ImportError:
    AudioUtilities = None

if _missing:
    _fatal_startup_error(
        "Missing packages: " + ", ".join(_missing) + "\n"
        "Install dependencies with:\n"
        "    pip install -r requirements.txt"
    )


# ---------------------------------------------------------------------------
# Constants
# ---------------------------------------------------------------------------

ACCENT = "#F0F0F0"
BG = "#111113"
BG_LIGHT = "#252527"
FG = "#F0F0F0"
FG_DIM = "#999999"

# How much the locally-extrapolated playback position and the position
# freshly reported by Windows are allowed to disagree before we trust the
# fresh value. In practice Spotify pushes timeline updates to Windows
# quite rarely and irregularly, so a tight tolerance kept re-anchoring on
# completely normal reporting lag, which is what produced the
# back-and-forth jitter. The displayed position now runs almost entirely
# on its own smooth local clock and only snaps to Spotify's reported
# value when the two have drifted apart by a lot (a real seek, an ad,
# buffering) - actual play/pause/track-change events still resync
# immediately regardless of this tolerance, see _update_position_anchor.
POSITION_JITTER_TOLERANCE_MS = 10_000
MEDIA_TIMEOUT = 3.0
SESSION_FALLBACK_SECONDS = 1.0
METADATA_FALLBACK_SECONDS = 5.0
NAVIGATION_SEEK_GUARD_SECONDS = 1.3
TOGGLE_SETTLE_SECONDS = 0.55
NAVIGATION_SETTLE_SECONDS = 0.32
MAX_QUEUED_COMMANDS = 8
ART_REFRESH_SECONDS = 30.0
MAX_ART_BYTES = 4 * 1024 * 1024
LOGGER = logging.getLogger(__name__)


# ---------------------------------------------------------------------------
# Track state
# ---------------------------------------------------------------------------

@dataclass
class TrackState:
    has_session: bool = False
    title: str = ""
    artist: str = ""
    album_art: Optional[QImage] = None
    is_playing: bool = False
    shuffle: Optional[bool] = None      # None = Spotify doesn't report shuffle state
    position_ms: int = 0
    duration_ms: int = 0
    can_next: bool = False
    can_prev: bool = False
    can_play_pause: bool = False
    can_seek: bool = False
    start_ms: int = 0
    timeline_updated: Optional[datetime] = None
    source_id: str = ""
    session_epoch: int = 0
    track_epoch: int = 0


# ---------------------------------------------------------------------------
# Bridge to the Windows system media session (runs in its own thread with
# its own asyncio loop, since the winrt API is async)
# ---------------------------------------------------------------------------

def milliseconds(value) -> int:
    return int(value.total_seconds() * 1000) if value is not None else 0


def shuffle_state(playback) -> Optional[bool]:
    if not getattr(getattr(playback, "controls", None), "is_shuffle_enabled", False):
        return None
    value = getattr(playback, "is_shuffle_active", None)
    return value if isinstance(value, bool) else None


class MediaBridge(QObject):
    state_updated = Signal(object)
    no_spotify = Signal()
    seek_finished = Signal(int, int, bool)

    command_finished = Signal(str, int, bool)

    def __init__(self):
        super().__init__()
        self._loop = None
        self._closing = threading.Event()
        self._manager = None
        self._manager_subscriptions = []
        self._session = None
        self._session_subscriptions = []
        self._epoch = 0
        self._state = TrackState()
        self._metadata_task = self._art_task = None
        self._metadata_due = self._art_refresh_at = 0.0
        self._art_key = None
        self._navigation_seek_guard = None
        self._commands = deque()
        self._queue_lock = threading.Lock()
        self._command_ready = None
        self._state_changed = None
        self._thread = threading.Thread(target=self._run_loop, name="Spotify media", daemon=True)
        self._thread.start()

    def _run_loop(self):
        loop = asyncio.new_event_loop()
        asyncio.set_event_loop(loop)
        self._loop = loop
        try:
            if not self._closing.is_set():
                self._command_ready = asyncio.Event()
                self._state_changed = asyncio.Event()
                self._discovery = asyncio.Event()
                loop.create_task(self._consume_commands())
                loop.create_task(self._follow_sessions())
                loop.run_forever()
        finally:
            self._unsubscribe(self._session_subscriptions)
            self._unsubscribe(self._manager_subscriptions)
            self._manager = self._session = None
            with self._queue_lock:
                self._commands.clear()
            pending = asyncio.all_tasks(loop)
            for task in pending:
                task.cancel()
            loop.run_until_complete(asyncio.gather(*pending, return_exceptions=True))
            loop.run_until_complete(loop.shutdown_asyncgens())
            loop.run_until_complete(loop.shutdown_default_executor(timeout=1.0))
            loop.close()
            self._loop = None

    def _post(self, callback, *args):
        loop = self._loop
        if loop is not None and not self._closing.is_set():
            try:
                loop.call_soon_threadsafe(callback, *args)
            except RuntimeError:
                pass  # The worker closed before the callback was queued.

    def close(self):
        self._closing.set()
        loop = self._loop
        if loop is not None:
            try:
                loop.call_soon_threadsafe(loop.stop)
            except RuntimeError:
                pass
        self._thread.join(timeout=2.0)

    def _subscribe(self, subscriptions, source, event, callback):
        def receive(_sender, _args):
            self._post(callback, source)

        try:
            token = getattr(source, f"add_{event}")(receive)
            subscriptions.append((getattr(source, f"remove_{event}"), token))
        except (AttributeError, OSError):
            LOGGER.debug("WinRT event unavailable: %s", event, exc_info=True)

    @staticmethod
    def _unsubscribe(subscriptions):
        for remove, token in subscriptions:
            try:
                remove(token)
            except OSError:
                LOGGER.debug("WinRT session disconnected during unsubscribe", exc_info=True)
        subscriptions.clear()

    def _sessions_changed(self, manager):
        if manager is self._manager:
            self._discovery.set()

    async def _get_spotify_session(self):
        if self._manager is None:
            self._manager = await asyncio.wait_for(MediaManager.request_async(), MEDIA_TIMEOUT)
            self._subscribe(self._manager_subscriptions, self._manager, "sessions_changed", self._sessions_changed)
        for session in self._manager.get_sessions():
            try:
                source = session.source_app_user_model_id or ""
            except OSError:
                continue
            if "spotify" in source.casefold():
                return session, source
        return None, ""

    async def _follow_sessions(self):
        while True:
            self._discovery.clear()
            try:
                session, source = await self._get_spotify_session()
                if session != self._session:
                    self._bind_session(session, source)
                self._refresh_playback(self._session)
                if self._session is not None and time.monotonic() >= self._metadata_due:
                    self._request_metadata(self._session)
            except Exception:
                LOGGER.debug("Media session unavailable", exc_info=True)
                self._unsubscribe(self._manager_subscriptions)
                self._manager = None
                self._bind_session(None, "")
            try:
                await asyncio.wait_for(self._discovery.wait(), SESSION_FALLBACK_SECONDS)
            except TimeoutError:
                pass

    def _bind_session(self, session, source):
        self._unsubscribe(self._session_subscriptions)
        for job in (self._metadata_task, self._art_task):
            if job is not None:
                job.cancel()
        self._metadata_task = self._art_task = None
        self._metadata_due = self._art_refresh_at = 0.0
        self._art_key = None
        self._navigation_seek_guard = None
        self._session = session
        self._epoch += 1
        if self._state_changed is not None:
            self._state_changed.set()
        had_session = self._state.has_session
        self._state = TrackState(has_session=session is not None, source_id=source,
                                 title="Unknown track" if session is not None else "", session_epoch=self._epoch)
        if had_session and session is None:
            self.no_spotify.emit()
        if session is not None:
            # Publish the new epoch even if the provider exposes no capabilities yet.
            self.state_updated.emit(self._state)
            for event, callback in (("playback_info_changed", self._on_playback_event),
                                    ("timeline_properties_changed", self._on_playback_event),
                                    ("media_properties_changed", self._on_metadata_event)):
                self._subscribe(self._session_subscriptions, session, event, callback)

    def _on_playback_event(self, session):
        try:
            self._refresh_playback(session)
        except OSError:
            self._discovery.set()

    def _on_metadata_event(self, session):
        if session is self._session:
            if self._metadata_task is not None:
                self._metadata_task.cancel()
            self._request_metadata(session)

    def _publish(self, **fields):
        updated = replace(self._state, **fields)
        if updated != self._state:
            self._state = updated
            if self._state_changed is not None:
                self._state_changed.set()
            self.state_updated.emit(updated)

    def _request_metadata(self, session):
        self._metadata_due = time.monotonic() + METADATA_FALLBACK_SECONDS
        self._metadata_task = asyncio.create_task(self._refresh_metadata(session))

    async def _refresh_metadata(self, session):
        try:
            info = await asyncio.wait_for(session.try_get_media_properties_async(), MEDIA_TIMEOUT)
            if session is not self._session or info is None:
                return
            title = getattr(info, "title", None) or "Unknown track"
            artist = getattr(info, "artist", None) or ""
            thumb = getattr(info, "thumbnail", None)
            key = (title, artist, getattr(info, "album_title", None),
                   getattr(info, "track_number", None), thumb is not None)
            changed = key != self._art_key
            fields = {"title": title, "artist": artist}
            if changed:
                fields["album_art"] = None
                if self._art_key is None or key[:-1] != self._art_key[:-1]:
                    fields["track_epoch"] = self._state.track_epoch + 1
            self._publish(**fields)
            if changed or (self._art_task is None and time.monotonic() >= self._art_refresh_at):
                if self._art_task is not None:
                    self._art_task.cancel()
                self._art_key = key
                self._art_refresh_at = time.monotonic() + ART_REFRESH_SECONDS
                self._art_task = asyncio.create_task(self._refresh_art(session, key, thumb)) if thumb else None
        except (OSError, TimeoutError):
            LOGGER.debug("Media properties unavailable", exc_info=True)

    async def _refresh_art(self, session, key, thumbnail):
        try:
            raw = await self._read_thumbnail(thumbnail)
            art = await asyncio.to_thread(decode_art, raw) if raw else None
            if session is self._session and key == self._art_key:
                self._publish(album_art=art)
        finally:
            if self._art_task is asyncio.current_task():
                self._art_task = None

    async def _read_thumbnail(self, thumb_ref) -> Optional[bytes]:
        if thumb_ref is None:
            return None
        try:
            stream = await asyncio.wait_for(thumb_ref.open_read_async(), MEDIA_TIMEOUT)
            try:
                size = stream.size
                if not 0 < size <= MAX_ART_BYTES:
                    return None
                reader = DataReader(stream)
                try:
                    loaded = await asyncio.wait_for(reader.load_async(size), MEDIA_TIMEOUT)
                    if loaded != size:
                        return None
                    buffer = bytearray(loaded)
                    reader.read_bytes(buffer)
                    return bytes(buffer)
                finally:
                    reader.detach_stream()
                    reader.close()
            finally:
                stream.close()
        except Exception:
            LOGGER.debug("Album artwork unavailable", exc_info=True)
            return None

    def _refresh_playback(self, session):
        if session is None or session is not self._session:
            return
        playback = session.get_playback_info()
        controls = getattr(playback, "controls", None)
        status = getattr(playback, "playback_status", None)
        is_playing = self._state.is_playing if status == PlaybackStatus.CHANGING else status == PlaybackStatus.PLAYING
        try:
            timeline = session.get_timeline_properties()
            start = milliseconds(getattr(timeline, "start_time", None))
            duration = max(0, milliseconds(getattr(timeline, "end_time", None)) - start)
            position = max(0, milliseconds(getattr(timeline, "position", None)) - start)
            self._publish(position_ms=min(position, duration) if duration else position,
                          duration_ms=duration, start_ms=start,
                          timeline_updated=getattr(timeline, "last_updated_time", None),
                          **self._playback_fields(playback, controls, is_playing, duration))
        except OSError:
            self._publish(**self._playback_fields(playback, controls, is_playing, 0))

    @staticmethod
    def _playback_fields(playback, controls, is_playing, duration):
        return dict(
            is_playing=is_playing, shuffle=shuffle_state(playback),
            can_next=bool(getattr(controls, "is_next_enabled", False)),
            can_prev=bool(getattr(controls, "is_previous_enabled", False)),
            can_play_pause=bool(getattr(controls, "is_play_pause_toggle_enabled", False)
                                or getattr(controls, "is_pause_enabled" if is_playing else "is_play_enabled", False)),
            can_seek=duration > 0 and bool(getattr(controls, "is_playback_position_enabled", False)),
        )

    def _schedule(self, kind, ticket, epoch, method, *args, track=None):
        with self._queue_lock:
            if self._closing.is_set() or self._command_ready is None:
                return False
            if kind == "seek":
                for pending in self._commands:
                    if pending[0] == "seek":
                        self._commands.remove(pending)
                        break
            if len(self._commands) >= MAX_QUEUED_COMMANDS:
                return False
            self._commands.append((kind, ticket, epoch, method, args, track))
            wake_worker = len(self._commands) == 1
        if wake_worker:
            self._post(self._command_ready.set)
        return True

    async def _consume_commands(self):
        while True:
            await self._command_ready.wait()
            self._command_ready.clear()
            while not self._closing.is_set():
                with self._queue_lock:
                    if not self._commands:
                        break
                    kind, ticket, epoch, method, args, track = self._commands.popleft()
                session = self._session if epoch == self._epoch else None
                await self._run_command(method, args, kind, ticket, session, track)

    async def _run_command(self, method, args, kind, ticket, session, track=None):
        success = False
        if kind in ("next", "previous") and session is not None and session is self._session:
            guard = self._navigation_seek_guard
            if guard is not None:
                track_before_skip, expires = guard
                deadline = expires - NAVIGATION_SEEK_GUARD_SECONDS + NAVIGATION_SETTLE_SECONDS
                await self._await_state(session, lambda: self._state.track_epoch != track_before_skip, deadline)
        current_track = self._state.track_epoch
        guard = self._navigation_seek_guard
        seek_matches = track is None or (
            track == current_track and (guard is None or guard[0] != track or time.monotonic() >= guard[1])
        )
        if session is not None and session is self._session and seek_matches:
            try:
                success = bool(await asyncio.wait_for(method(session, *args), MEDIA_TIMEOUT))
            except Exception:
                LOGGER.debug("Media command unavailable", exc_info=True)
            self._on_playback_event(session)
            if success and kind in ("next", "previous") and session is self._session:
                self._navigation_seek_guard = (current_track, time.monotonic() + NAVIGATION_SEEK_GUARD_SECONDS)
                self._on_metadata_event(session)
        if kind == "seek":
            self.seek_finished.emit(ticket, args[0], success)
        else:
            self.command_finished.emit(kind, ticket, success)

    async def _await_state(self, session, confirmed, deadline):
        while session is self._session:
            if confirmed():
                return True
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                break
            self._state_changed.clear()
            try:
                await asyncio.wait_for(self._state_changed.wait(), remaining)
            except TimeoutError:
                break
        return False

    async def _confirm_toggle(self, session, action, confirmed, *, absolute):
        # Spotify may acknowledge a request before applying it. Keep subsequent
        # input queued until this transition settles. Only absolute writes are
        # safe to repeat when the provider accepts but doesn't apply a request.
        attempts = 2 if absolute else 1
        for _ in range(attempts):
            if session is not self._session or not await action():
                return False
            self._on_playback_event(session)
            if await self._await_state(session, confirmed, time.monotonic() + TOGGLE_SETTLE_SECONDS):
                return True
            self._on_playback_event(session)
            if session is self._session and confirmed():
                return True
        return False

    async def _toggle_playing(self, session):
        playback = session.get_playback_info()
        controls = playback.controls
        playing = (self._state.is_playing if playback.playback_status == PlaybackStatus.CHANGING
                   else playback.playback_status == PlaybackStatus.PLAYING)
        target = not playing
        confirmed = lambda: self._state.is_playing == target
        if target and controls.is_play_enabled:
            return await self._confirm_toggle(session, session.try_play_async, confirmed, absolute=True)
        if not target and controls.is_pause_enabled:
            return await self._confirm_toggle(session, session.try_pause_async, confirmed, absolute=True)
        if controls.is_play_pause_toggle_enabled:
            return await self._confirm_toggle(session, session.try_toggle_play_pause_async, confirmed, absolute=False)
        return False

    async def _toggle_shuffling(self, session):
        reported = shuffle_state(session.get_playback_info())
        if reported is None:
            return False
        target = not reported
        return await self._confirm_toggle(session, lambda: session.try_change_shuffle_active_async(target),
                                          lambda: self._state.shuffle == target, absolute=True)

    def play_pause(self, ticket, epoch):
        return self._schedule("play", ticket, epoch, self._toggle_playing)

    def next_track(self, ticket, epoch):
        return self._schedule("next", ticket, epoch, lambda session: session.try_skip_next_async())

    def previous_track(self, ticket, epoch):
        return self._schedule("previous", ticket, epoch, lambda session: session.try_skip_previous_async())

    def toggle_shuffle(self, ticket, epoch):
        return self._schedule("shuffle", ticket, epoch, self._toggle_shuffling)

    def seek(self, position_ms: int, start_ms: int, seek_id: int, epoch: int, track: int):
        return self._schedule(
            "seek", seek_id, epoch,
            lambda session, position, start: session.try_change_playback_position_async((start + position) * 10_000),
            position_ms, start_ms, track=track,
        )


# ---------------------------------------------------------------------------
# Per-application volume/mute for Spotify.exe via Windows Core Audio
# ---------------------------------------------------------------------------

class VolumeController:
    def __init__(self):
        # comtypes initializes COM on the importing (Qt main) thread.
        self._ready = AudioUtilities is not None

    def _get_session(self):
        if not self._ready:
            return None
        try:
            fallback = None
            for s in AudioUtilities.GetAllSessions():
                try:
                    proc = s.Process
                    if not proc or proc.name().casefold() != "spotify.exe":
                        continue
                    if s.State == AudioSessionState.Active:
                        return s
                    if s.State == AudioSessionState.Inactive and fallback is None:
                        fallback = s
                except Exception:
                    continue  # A process can exit while Core Audio enumerates it.
            return fallback
        except Exception:
            return None
        return None

    def get_volume(self):
        """-> (volume 0..1, muted: bool) or None if Spotify isn't producing audio right now."""
        session = self._get_session()
        if not session:
            return None
        try:
            iface = session.SimpleAudioVolume
            return iface.GetMasterVolume(), bool(iface.GetMute())
        except Exception:
            return None

    def set_volume(self, level: float):
        session = self._get_session()
        if session:
            try:
                session.SimpleAudioVolume.SetMasterVolume(max(0.0, min(1.0, level)), None)
                return True
            except Exception:
                pass
        return False

    def set_mute(self, mute: bool):
        session = self._get_session()
        if session:
            try:
                session.SimpleAudioVolume.SetMute(1 if mute else 0, None)
                return True
            except Exception:
                pass
        return False


# ---------------------------------------------------------------------------
# UI helpers
# ---------------------------------------------------------------------------

def decode_art(raw: bytes) -> Optional[QImage]:
    """Decode and downsample off the Qt and WinRT event loops."""
    buffer = QBuffer()
    buffer.setData(QByteArray(raw))
    buffer.open(QIODevice.ReadOnly)
    reader = QImageReader(buffer)
    size = reader.size()
    if not size.isValid() or max(size.width(), size.height()) > 4096:
        return None
    size.scale(280, 280, Qt.KeepAspectRatio)
    reader.setScaledSize(size)
    image = reader.read()
    return None if image.isNull() else image


def make_round_pixmap(image: Optional[QImage], size: int, radius: int, dpr: float) -> QPixmap:
    """Round already-decoded artwork and paint a placeholder if it is missing."""
    pixels = round(size * dpr)
    if image is None:
        src = QPixmap(pixels, pixels)
        src.fill(QColor(BG_LIGHT))
    else:
        src = QPixmap.fromImage(image).scaled(pixels, pixels, Qt.KeepAspectRatioByExpanding, Qt.SmoothTransformation)
    out = QPixmap(pixels, pixels)
    out.fill(Qt.transparent)
    painter = QPainter(out)
    painter.setRenderHint(QPainter.Antialiasing)
    path = QPainterPath()
    path.addRoundedRect(QRectF(0, 0, pixels, pixels), radius * dpr, radius * dpr)
    painter.setClipPath(path)
    x = (pixels - src.width()) // 2
    y = (pixels - src.height()) // 2
    painter.drawPixmap(x, y, src)
    painter.end()
    out.setDevicePixelRatio(dpr)
    return out


def flat_button(text: str, tooltip: str, size: int = 30) -> QPushButton:
    btn = FocusButton(text)
    btn.setToolTip(tooltip)
    btn.setAccessibleName(tooltip)
    style_button(btn, size)
    return btn


def style_button(btn, size):
    btn.setFixedSize(size, size)
    btn.setCursor(QCursor(Qt.PointingHandCursor))
    btn.setStyleSheet(f"""
        QPushButton {{
            background: transparent;
            color: {FG};
            border: none;
            font-size: 15px;
            border-radius: {size // 2}px;
        }}
        QPushButton:hover {{ background: rgba(255,255,255,0.12); }}
        QPushButton:pressed {{ background: rgba(255,255,255,0.22); }}
        QPushButton:disabled {{ color: #777777; background: transparent; }}
    """)


class FocusButton(QPushButton):
    """Keep mouse focus for Qt while drawing an indicator for keyboard focus."""

    def __init__(self, *args):
        super().__init__(*args)
        self._keyboard_focus = False

    def focusInEvent(self, event):
        if event.reason() != Qt.ActiveWindowFocusReason:
            self._keyboard_focus = event.reason() != Qt.MouseFocusReason
        super().focusInEvent(event)
        self.update()

    def focusOutEvent(self, event):
        super().focusOutEvent(event)
        self.update()

    def mousePressEvent(self, event):
        self._keyboard_focus = False
        super().mousePressEvent(event)
        self.update()

    def keyPressEvent(self, event):
        self._keyboard_focus = True
        super().keyPressEvent(event)
        self.update()

    def paintEvent(self, event):
        super().paintEvent(event)
        if self.hasFocus() and self._keyboard_focus:
            painter = QPainter(self)
            painter.setRenderHint(QPainter.Antialiasing)
            painter.setPen(QPen(QColor("#949494"), 1))
            bounds = QRectF(self.rect()).adjusted(1.5, 1.5, -1.5, -1.5)
            painter.drawRoundedRect(bounds, bounds.height() / 2, bounds.height() / 2)


class ControlButton(FocusButton):
    """Paint simple monochrome controls at the widget's current DPI."""

    def __init__(self, glyph, label, size):
        super().__init__()
        style_button(self, size)
        self.command_pending = False
        self.set_glyph(glyph, label)

    def set_command_pending(self, pending):
        if self.command_pending != pending:
            self.command_pending = pending
            self.update()

    def set_glyph(self, glyph, label):
        self.glyph = glyph
        self.setToolTip(label)
        self.setAccessibleName(label)
        self.update()

    def set_shuffle(self, active):
        if active is None:
            self.set_glyph("shuffle", "Shuffle unavailable")
            self.setEnabled(False)
        else:
            self.set_glyph("shuffle-on" if active else "shuffle", "Shuffle On" if active else "Shuffle Off")
            self.setEnabled(True)

    def paintEvent(self, event):
        super().paintEvent(event)
        painter = QPainter(self)
        painter.setRenderHint(QPainter.Antialiasing)
        painter.translate((self.width() - 16) / 2, (self.height() - 16) / 2)
        if self.command_pending:
            painter.setPen(Qt.NoPen)
            painter.setBrush(QColor(255, 255, 255, 24))
            painter.drawEllipse(QRectF(-3, -3, 22, 22))
        glyph = self.glyph
        if not self.isEnabled():
            color = QColor("#777777")
        else:
            color = QColor(FG_DIM if glyph == "shuffle" else FG)
        pen = QPen(color, 1.5, Qt.SolidLine, Qt.RoundCap, Qt.RoundJoin)

        if glyph.startswith("shuffle"):
            painter.setPen(pen)
            path = QPainterPath(QPointF(1, 4))
            path.cubicTo(7, 4, 8, 12, 13, 12)
            path.moveTo(1, 12)
            path.cubicTo(7, 12, 8, 4, 13, 4)
            for y in (4, 12):
                path.moveTo(11, y - 2.5)
                path.lineTo(14, y)
                path.lineTo(11, y + 2.5)
            painter.drawPath(path)
            if glyph == "shuffle-on":
                painter.setPen(Qt.NoPen)
                painter.setBrush(color)
                painter.drawEllipse(QPointF(8, 17), 1.5, 1.5)
            return

        if glyph in ("volume", "mute"):
            outline = QPainterPath(QPointF(1, 6))
            for x, y in ((4, 6), (8, 3), (8, 13), (4, 10), (1, 10)):
                outline.lineTo(x, y)
            outline.closeSubpath()
            painter.fillPath(outline, color)
            painter.setPen(pen)
            if glyph == "mute":
                painter.drawLine(QPointF(11, 6), QPointF(15, 10))
                painter.drawLine(QPointF(15, 6), QPointF(11, 10))
            else:
                painter.drawArc(QRectF(7, 4, 6, 8), -60 * 16, 120 * 16)
                painter.drawArc(QRectF(6, 1, 10, 14), -57 * 16, 114 * 16)
            return

        if glyph == "pause":
            painter.fillRect(QRectF(4, 3, 3, 10), color)
            painter.fillRect(QRectF(9, 3, 3, 10), color)
            return
        if glyph == "previous":
            painter.translate(16, 0)
            painter.scale(-1, 1)
        triangle = QPainterPath(QPointF(4, 2.5))
        triangle.lineTo(13, 8)
        triangle.lineTo(4, 13.5)
        triangle.closeSubpath()
        painter.fillPath(triangle, color)
        if glyph in ("next", "previous"):
            painter.fillRect(QRectF(13, 3, 1.5, 10), color)


class SeekSlider(QSlider):
    def mousePressEvent(self, event):
        if event.button() == Qt.LeftButton:
            option = QStyleOptionSlider()
            self.initStyleOption(option)
            handle = self.style().subControlRect(QStyle.CC_Slider, option, QStyle.SC_SliderHandle, self)
            if not handle.contains(event.position().toPoint()):
                half = handle.width() // 2
                self.setSliderDown(True)
                self.setSliderPosition(QStyle.sliderValueFromPosition(
                    self.minimum(), self.maximum(), int(event.position().x()) - half,
                    max(1, self.width() - handle.width()), option.upsideDown,
                ))
                self.setSliderDown(False)
                event.accept()
                return
        super().mousePressEvent(event)


def fmt_ms(ms: int) -> str:
    s = max(0, ms // 1000)
    return f"{s // 60}:{s % 60:02d}"


# ---------------------------------------------------------------------------
# Floating vertical volume slider
# ---------------------------------------------------------------------------

class VolumePopup(QWidget):
    def __init__(self, volume_ctrl: VolumeController, parent=None):
        super().__init__(parent, Qt.FramelessWindowHint | Qt.Tool | Qt.WindowStaysOnTopHint)
        self.setAttribute(Qt.WA_TranslucentBackground)
        self.setAttribute(Qt.WA_ShowWithoutActivating)
        self.volume_ctrl = volume_ctrl

        self.setFixedSize(56, 160)
        layout = QVBoxLayout(self)
        layout.setContentsMargins(8, 10, 8, 10)

        self.slider = QSlider(Qt.Vertical)
        self.slider.setRange(0, 100)
        self.slider.setValue(70)
        self.slider.valueChanged.connect(self._on_slider_changed)
        self.slider.setStyleSheet(f"""
            QSlider::groove:vertical {{ width: 4px; background: #444; border-radius: 2px; }}
            QSlider::handle:vertical {{
                background: {ACCENT}; height: 12px; margin: 0 -5px; border-radius: 6px;
            }}
            QSlider::sub-page:vertical {{ background: #444; border-radius: 2px; }}
            QSlider::add-page:vertical {{ background: {ACCENT}; border-radius: 2px; }}
        """)
        layout.addWidget(self.slider, alignment=Qt.AlignHCenter)

        self.mute_btn = ControlButton("volume", "Mute Spotify", 26)
        self.slider.setAccessibleName("Spotify volume")
        self.mute_btn.clicked.connect(self._toggle_mute)
        layout.addWidget(self.mute_btn, alignment=Qt.AlignHCenter)

        self._muted = False

    def paintEvent(self, event):
        painter = QPainter(self)
        painter.setRenderHint(QPainter.Antialiasing)
        path = QPainterPath()
        path.addRoundedRect(QRectF(self.rect()), 12, 12)
        painter.fillPath(path, QColor(BG_LIGHT))

    def refresh_from_system(self):
        info = self.volume_ctrl.get_volume()
        self.slider.setEnabled(info is not None)
        self.mute_btn.setEnabled(info is not None)
        self.slider.setToolTip("Spotify volume" if info is not None else "Spotify audio session unavailable")
        if info is None:
            self._show_mute(False, "Spotify audio session unavailable")
            return
        vol, muted = info
        if not self.slider.isSliderDown():
            self.slider.blockSignals(True)
            self.slider.setValue(int(round(vol * 100)))
            self.slider.blockSignals(False)
        self._show_mute(muted)

    def _show_mute(self, muted, label=None):
        self._muted = muted
        self.mute_btn.set_glyph("mute" if muted else "volume", label or ("Unmute Spotify" if muted else "Mute Spotify"))

    def _on_slider_changed(self, value):
        if not self.volume_ctrl.set_volume(value / 100.0):
            self.refresh_from_system()
        elif value > 0 and self._muted and self.volume_ctrl.set_mute(False):
            self._show_mute(False)

    def _toggle_mute(self):
        if self.volume_ctrl.set_mute(not self._muted):
            self._show_mute(not self._muted)
        else:
            self.refresh_from_system()


# ---------------------------------------------------------------------------
# Main window - the compact player
# ---------------------------------------------------------------------------

class MiniPlayer(QWidget):
    WIDTH, HEIGHT = 330, 108

    def __init__(self):
        flags = Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.Tool
        super().__init__(None, flags)
        self.setWindowTitle(APP_NAME)
        self.setAttribute(Qt.WA_TranslucentBackground)
        self.setFixedSize(self.WIDTH, self.HEIGHT)

        self.volume_ctrl = VolumeController()
        self.volume_popup = VolumePopup(self.volume_ctrl, self)

        self._current = TrackState()
        self._rendered = TrackState()
        self._exiting = False
        self._command_ticket = 0
        self._pending_commands = {}
        self._pending_tickets = {}
        self._seeking = False
        self._seek_id = 0
        self._seek_pending = False
        self._seek_hold_until = 0.0
        self._drag_pos: Optional[QPoint] = None
        self._screen_signal_connected = False

        # Position tracking: instead of two competing counters (a local
        # "tick" that advances the displayed position, and a hard "snap"
        # to whatever Windows reports every second), we keep a single
        # anchor (position + duration + playing flag + the wall-clock
        # time we learned it) and extrapolate the displayed position from
        # elapsed real time. See POSITION_JITTER_TOLERANCE_MS above for
        # why fresh reports don't always override the anchor outright.
        self._anchor_position_ms = 0
        self._anchor_duration_ms = 0
        self._anchor_playing = False
        self._anchor_time = time.monotonic()

        self.bridge = MediaBridge()
        self.bridge.state_updated.connect(self._on_state)
        self.bridge.no_spotify.connect(self._on_no_spotify)
        self.bridge.seek_finished.connect(self._on_seek_finished)
        self.bridge.command_finished.connect(self._on_command_finished)
        self._build_ui()
        self._build_tray_icon()
        self._tray_watch = QTimer(self)
        self._tray_watch.setInterval(2000)
        self._tray_watch.timeout.connect(self._check_hidden_tray)
        app = QApplication.instance()
        app.aboutToQuit.connect(self._cleanup)
        app.screenAdded.connect(self._watch_screen)
        app.screenRemoved.connect(self._queue_recovery)
        for screen in app.screens():
            self._watch_screen(screen)

        # Smooth position updates between real polls (every ~1s).
        self._tick_timer = QTimer(self)
        self._tick_timer.timeout.connect(self._tick)
        self._tick_timer.setInterval(250)

        # Periodically re-sync the volume slider in case the level was
        # changed elsewhere (e.g. the Windows volume mixer).
        self._vol_timer = QTimer(self)
        self._vol_timer.timeout.connect(self.volume_popup.refresh_from_system)
        self._vol_timer.setInterval(2000)

        self._render_empty_state()

    # -- building the UI ----------------------------------------------------

    def _build_ui(self):
        root = QVBoxLayout(self)
        root.setContentsMargins(10, 10, 10, 10)
        root.setSpacing(0)

        top = QHBoxLayout()
        top.setSpacing(10)

        self.art_label = QLabel()
        self.art_label.setFixedSize(70, 70)
        self.art_label.setAttribute(Qt.WA_TransparentForMouseEvents)
        top.addWidget(self.art_label)

        text_col = QVBoxLayout()
        text_col.setSpacing(2)

        header_row = QHBoxLayout()
        self.title_label = QLabel("Spotify not found")
        self.title_label.setAttribute(Qt.WA_TransparentForMouseEvents)
        self.title_label.setStyleSheet(f"color:{FG}; font-weight:600; font-size:13px;")
        self.title_label.setTextFormat(Qt.PlainText)
        self.title_label.setFixedWidth(190)
        header_row.addWidget(self.title_label)
        header_row.addStretch()

        self.close_btn = flat_button("\u2715", "Hide to tray", 22)
        self.close_btn.setStyleSheet(self.close_btn.styleSheet().replace("font-size: 15px", "font-size: 11px"))
        self.close_btn.clicked.connect(self.close)
        header_row.addWidget(self.close_btn)
        text_col.addLayout(header_row)

        self.artist_label = QLabel("Start Spotify on this PC")
        self.artist_label.setAttribute(Qt.WA_TransparentForMouseEvents)
        self.artist_label.setStyleSheet(f"color:{FG_DIM}; font-size:11px;")
        self.artist_label.setTextFormat(Qt.PlainText)
        self.artist_label.setFixedWidth(190)
        text_col.addWidget(self.artist_label)

        # progress row
        prog_row = QHBoxLayout()
        prog_row.setSpacing(6)
        self.pos_label = QLabel("0:00")
        self.pos_label.setStyleSheet(f"color:{FG_DIM}; font-size:10px;")
        self.pos_label.setFixedWidth(28)

        self.seek_slider = SeekSlider(Qt.Horizontal)
        self.seek_slider.setAccessibleName("Playback position")
        self.seek_slider.setRange(0, 1000)
        self.seek_slider.setFixedHeight(14)
        self.seek_slider.sliderPressed.connect(self._on_seek_pressed)
        self.seek_slider.sliderReleased.connect(self._on_seek_released)
        self.seek_slider.actionTriggered.connect(self._on_seek_action)
        self.seek_slider.setStyleSheet(f"""
            QSlider::groove:horizontal {{ height: 3px; background: #444; border-radius: 1px; }}
            QSlider::handle:horizontal {{
                background: {ACCENT}; width: 10px; margin: -4px 0; border-radius: 5px;
            }}
            QSlider::sub-page:horizontal {{ background: {ACCENT}; border-radius: 1px; }}
            QSlider::add-page:horizontal {{ background: #444; border-radius: 1px; }}
            QSlider::handle:horizontal:disabled, QSlider::sub-page:horizontal:disabled {{ background: #555; }}
        """)

        self.dur_label = QLabel("0:00")
        self.dur_label.setStyleSheet(f"color:{FG_DIM}; font-size:10px;")
        self.dur_label.setFixedWidth(28)

        prog_row.addWidget(self.pos_label)
        prog_row.addWidget(self.seek_slider)
        prog_row.addWidget(self.dur_label)
        text_col.addLayout(prog_row)

        # control buttons
        ctrl_row = QHBoxLayout()
        ctrl_row.setSpacing(4)

        self.shuffle_btn = ControlButton("shuffle", "Shuffle unavailable", 24)
        self.shuffle_btn.clicked.connect(self._on_shuffle_clicked)

        self.prev_btn = ControlButton("previous", "Previous track", 26)
        self.prev_btn.clicked.connect(lambda: self._send_command("previous", self.prev_btn, self.bridge.previous_track))

        self.play_btn = ControlButton("play", "Play", 30)
        self.play_btn.clicked.connect(self._on_play_clicked)

        self.next_btn = ControlButton("next", "Next track", 26)
        self.next_btn.clicked.connect(lambda: self._send_command("next", self.next_btn, self.bridge.next_track))

        self.volume_btn = ControlButton("volume", "Spotify volume", 24)
        self.volume_btn.clicked.connect(self._toggle_volume_popup)

        for w in (self.shuffle_btn, self.prev_btn, self.play_btn, self.next_btn, self.volume_btn):
            ctrl_row.addWidget(w)
        text_col.addLayout(ctrl_row)

        top.addLayout(text_col)
        root.addLayout(top)

    def _build_tray_icon(self):
        # The window itself uses Qt.Tool (no taskbar entry), so the tray
        # icon is the one reliable way to bring the widget back if it
        # ever ends up hidden or off-screen (e.g. after unplugging a
        # monitor it was sitting on), plus a clean way to quit.
        icon = QIcon(resource_path(APP_ICON))
        self.tray_icon = QSystemTrayIcon(icon, self)
        self.tray_icon.setToolTip(APP_NAME)

        menu = QMenu(self)
        self._tray_visibility_action = menu.addAction("Show Player")
        self._tray_visibility_action.triggered.connect(self._toggle_visibility)
        menu.addSeparator()
        menu.addAction("Exit", self._quit_app)
        menu.aboutToShow.connect(self._update_tray_actions)
        self.tray_icon.setContextMenu(menu)
        self.tray_icon.activated.connect(self._on_tray_activated)
        # Qt can register the icon later if Explorer's notification area appears.
        self.tray_icon.show()
        self._update_tray_actions()

    def _has_tray(self):
        return self.tray_icon.isVisible() and QSystemTrayIcon.isSystemTrayAvailable()

    def _update_tray_actions(self):
        self._tray_visibility_action.setText("Hide Player" if self.isVisible() else "Show Player")
        tooltip = "Hide to tray" if self._has_tray() else "Exit player"
        self.close_btn.setToolTip(tooltip)
        self.close_btn.setAccessibleName(tooltip)

    def _toggle_visibility(self):
        if self.isVisible():
            if self._has_tray():
                self.hide()
        else:
            self._recover_position()
            self.show()
            self.raise_()
            self.activateWindow()

    def _check_hidden_tray(self):
        if not self.isVisible() and not self._has_tray():
            self._toggle_visibility()

    def _on_tray_activated(self, reason):
        if reason == QSystemTrayIcon.ActivationReason.Trigger:
            self._toggle_visibility()

    def paintEvent(self, event):
        painter = QPainter(self)
        painter.setRenderHint(QPainter.Antialiasing)

        # The shadow is painted by hand (several semi-transparent rounded
        # rectangles with decreasing opacity) instead of using
        # QGraphicsDropShadowEffect: on Windows the latter has a known bug
        # where UpdateLayeredWindowIndirect fails after the window is
        # dragged to a monitor with a different DPI scale factor, because
        # the shadow's offscreen buffer and the window's own buffer get
        # out of sync in size. Painting everything in one pass avoids that
        # entirely.
        shadow_layers = 8
        base_rect = self.rect().adjusted(4, 4, -4, -4)
        for i in range(shadow_layers, 0, -1):
            grow = i * 2
            alpha = int(9 * (shadow_layers - i + 1) / shadow_layers)
            shadow_rect = QRectF(base_rect).adjusted(-grow, -grow + 2, grow, grow + 2)
            path = QPainterPath()
            path.addRoundedRect(shadow_rect, 16 + grow // 2, 16 + grow // 2)
            painter.fillPath(path, QColor(0, 0, 0, alpha))

        path = QPainterPath()
        path.addRoundedRect(QRectF(base_rect), 16, 16)
        painter.fillPath(path, QColor(BG))

    # -- dragging the window with the mouse ---------------------------------

    def mousePressEvent(self, event):
        if event.button() == Qt.LeftButton:
            self._drag_pos = event.globalPosition().toPoint() - self.frameGeometry().topLeft()
            event.accept()
        super().mousePressEvent(event)

    def mouseMoveEvent(self, event):
        if event.buttons() & Qt.LeftButton and self._drag_pos is not None:
            self._hide_volume_popup()
            self.move(event.globalPosition().toPoint() - self._drag_pos)
            event.accept()
        super().mouseMoveEvent(event)

    def mouseReleaseEvent(self, event):
        self._drag_pos = None
        self._recover_position()
        super().mouseReleaseEvent(event)

    def contextMenuEvent(self, event):
        menu = QMenu(self)
        if self._has_tray():
            menu.addAction("Hide Player", self.hide)
        menu.addAction("Exit", self._quit_app)
        menu.exec(event.globalPos())

    def closeEvent(self, event):
        if self._has_tray() and not self._exiting:
            event.ignore()
            self.hide()
        else:
            event.accept()
            self._quit_app()

    def _quit_app(self):
        self._exiting = True
        QApplication.instance().quit()

    def hideEvent(self, event):
        self._hide_volume_popup()
        self._tick_timer.stop()
        self._update_tray_actions()
        if not self._exiting:
            self._tray_watch.start()
        super().hideEvent(event)

    def _cleanup(self):
        self._exiting = True
        self._tray_watch.stop()
        self._tick_timer.stop()
        self._hide_volume_popup()
        self.tray_icon.hide()
        self.bridge.close()

    # -- multi-monitor / DPI-change repaint workaround -----------------------

    def showEvent(self, event):
        super().showEvent(event)
        self._tray_watch.stop()
        self._update_tray_actions()
        self._render_current(force=True)
        self._sync_tick()
        # Only connect once the window actually has a native handle
        # (created after the first show()).
        if not self._screen_signal_connected:
            handle = self.windowHandle()
            if handle is not None:
                handle.screenChanged.connect(self._on_screen_changed)
                self._screen_signal_connected = True

    def _watch_screen(self, screen):
        screen.availableGeometryChanged.connect(self._queue_recovery)

    def _queue_recovery(self, *_):
        if self.isVisible():
            QTimer.singleShot(0, self, self._recover_position)

    def _recover_position(self):
        screens = QApplication.screens()
        if not screens:
            return
        frame = self.frameGeometry()
        screen = max(screens, key=lambda item: overlap_area(frame, item.availableGeometry()))
        if not overlap_area(frame, screen.availableGeometry()):
            screen = QApplication.primaryScreen() or screen
        self.move(clamped_position(frame, screen.availableGeometry()))
        if self.volume_popup.isVisible():
            self._position_volume_popup()

    def _on_screen_changed(self, _screen):
        QTimer.singleShot(0, self, self._force_redraw)

    def _force_redraw(self):
        if not self.isVisible():
            return
        self._render_art()
        self.update()
        if self.volume_popup.isVisible():
            self._position_volume_popup()
            self.volume_popup.update()

    def _render_art(self):
        self.art_label.setPixmap(make_round_pixmap(self._current.album_art, 70, 12, self.devicePixelRatioF()))

    # -- state updates from MediaBridge --------------------------------------

    def _on_no_spotify(self):
        if self._current.has_session:
            self._on_state(TrackState())

    def _render_empty_state(self):
        self._rendered = TrackState()
        self.seek_slider.setEnabled(False)
        self.shuffle_btn.set_shuffle(None)
        self._render_art()
        self.title_label.setText("Spotify not found")
        self.artist_label.setText("Start Spotify on this PC")
        self.pos_label.setText("0:00")
        self.dur_label.setText("0:00")
        self.seek_slider.setValue(0)
        self.play_btn.set_glyph("play", "Play")
        for b in (self.prev_btn, self.play_btn, self.next_btn):
            b.setEnabled(False)
        for b in (self.prev_btn, self.play_btn, self.next_btn, self.shuffle_btn):
            b.set_command_pending(False)
        self._sync_tick()

    def _on_state(self, state: TrackState):
        prev = self._current
        self._current = state
        session_changed = state.has_session != prev.has_session or state.session_epoch != prev.session_epoch
        if session_changed:
            self._clear_commands()
        track_changed = (session_changed or state.track_epoch != prev.track_epoch
                         or state.title != prev.title or state.artist != prev.artist)
        if track_changed or not state.can_seek:
            self._invalidate_seek()
            self._seeking = False
        fresh_timeline = state.timeline_updated is not None and state.timeline_updated != prev.timeline_updated
        self._update_position_anchor(state, track_changed, fresh_timeline)
        if self.isVisible():
            self._render_current()
            self._sync_tick()

    def _render_current(self, force=False):
        state, prev = self._current, self._rendered
        if not state.has_session:
            if force or prev.has_session:
                self._render_empty_state()
            return
        self.prev_btn.setEnabled(state.can_prev)
        self.next_btn.setEnabled(state.can_next)
        self.play_btn.setEnabled(state.can_play_pause)
        self.seek_slider.setEnabled(state.can_seek)
        if force or state.title != prev.title or state.artist != prev.artist:
            self.title_label.setText(self._elide(state.title, self.title_label))
            self.artist_label.setText(self._elide(state.artist, self.artist_label))
        if force or state.album_art != prev.album_art:
            self._render_art()
        if force or not prev.has_session or prev.is_playing != state.is_playing:
            glyph, label = ("pause", "Pause") if state.is_playing else ("play", "Play")
            self.play_btn.set_glyph(glyph, label)
        if force or not prev.has_session or state.shuffle != prev.shuffle:
            self.shuffle_btn.set_shuffle(state.shuffle)
        for kind, button in (("play", self.play_btn), ("shuffle", self.shuffle_btn),
                             ("next", self.next_btn), ("previous", self.prev_btn)):
            button.set_command_pending(kind in self._pending_commands)
        if not self._seeking and not self._seek_pending:
            self._update_progress_ui(self._extrapolate_position_ms(time.monotonic()), self._anchor_duration_ms)
        self._rendered = state

    def _elide(self, text: str, label: QLabel) -> str:
        metrics = label.fontMetrics()
        return metrics.elidedText(text, Qt.ElideRight, label.width())

    # -- progress / seeking ---------------------------------------------------

    def _extrapolate_position_ms(self, now: float) -> int:
        if not self._anchor_playing or not self._anchor_duration_ms:
            return self._anchor_position_ms
        elapsed_ms = (now - self._anchor_time) * 1000.0
        return int(min(self._anchor_duration_ms, self._anchor_position_ms + elapsed_ms))

    def _update_position_anchor(self, state: TrackState, track_changed: bool, fresh_timeline: bool):
        if self._seeking or self._seek_pending:
            return

        now = time.monotonic()
        extrapolated = self._extrapolate_position_ms(now)
        playback_toggled = state.is_playing != self._anchor_playing
        duration_changed = state.duration_ms != self._anchor_duration_ms
        if fresh_timeline:
            self._seek_hold_until = 0.0
        use_reported_position = track_changed or playback_toggled or duration_changed
        if now >= self._seek_hold_until:
            use_reported_position |= fresh_timeline and (
                not state.is_playing or abs(state.position_ms - extrapolated) > POSITION_JITTER_TOLERANCE_MS
            )
        self._anchor_position_ms = state.position_ms if use_reported_position else extrapolated
        self._anchor_duration_ms = state.duration_ms
        self._anchor_playing = state.is_playing
        self._anchor_time = now

    def _sync_tick(self):
        should_tick = self.isVisible() and self._current.is_playing and self._current.duration_ms > 0
        if should_tick and not self._tick_timer.isActive():
            self._tick_timer.start()
        elif not should_tick:
            self._tick_timer.stop()

    def _update_progress_ui(self, pos_ms: int, dur_ms: int):
        self.pos_label.setText(fmt_ms(pos_ms))
        self.dur_label.setText(fmt_ms(dur_ms) if dur_ms else "–:––")
        self.seek_slider.blockSignals(True)
        self.seek_slider.setValue(int(min(1000, pos_ms / dur_ms * 1000)) if dur_ms else 0)
        self.seek_slider.blockSignals(False)

    def _tick(self):
        if self._seeking or self._seek_pending:
            return
        now = time.monotonic()
        pos = self._extrapolate_position_ms(now)
        self._update_progress_ui(pos, self._anchor_duration_ms)

    def _on_seek_pressed(self):
        self._seeking = True

    def _on_seek_released(self):
        self._seeking = False
        self._request_seek(self.seek_slider.sliderPosition())

    def _on_seek_action(self, _action):
        if not self.seek_slider.isSliderDown():
            self._request_seek(self.seek_slider.sliderPosition())

    def _invalidate_seek(self):
        self._seek_id += 1
        self._seek_pending = False
        self._seek_hold_until = 0.0

    def _request_seek(self, slider_position):
        if not self._current.can_seek:
            return
        self._seek_id += 1
        self._seek_pending = True
        target = self._current.duration_ms * slider_position // 1000
        self.pos_label.setText(fmt_ms(target))
        if not self.bridge.seek(target, self._current.start_ms, self._seek_id,
                                self._current.session_epoch, self._current.track_epoch):
            self._on_seek_finished(self._seek_id, target, False)
            self._show_busy(self.seek_slider)

    def _on_seek_finished(self, seek_id, target, success):
        if seek_id != self._seek_id:
            return
        self._seek_pending = False
        now = time.monotonic()
        self._anchor_position_ms = target if success else self._current.position_ms
        self._anchor_duration_ms = self._current.duration_ms
        self._anchor_playing = self._current.is_playing
        self._anchor_time = now
        self._seek_hold_until = now + 2.0 if success else 0.0
        if self.isVisible() and not self._seeking:
            self._update_progress_ui(self._anchor_position_ms, self._anchor_duration_ms)

    # -- shuffle / volume -----------------------------------------------------

    def _send_command(self, kind, button, dispatch):
        self._command_ticket += 1
        ticket = self._command_ticket
        if dispatch(ticket, self._current.session_epoch):
            self._pending_commands[kind] = (ticket, button)
            self._pending_tickets[ticket] = button
            button.set_command_pending(True)
        else:
            self._show_busy(button)

    @staticmethod
    def _show_busy(control):
        QToolTip.showText(control.mapToGlobal(control.rect().bottomLeft()),
                          "Too many commands queued. Try again shortly.", control, msecShowTime=1600)

    def _clear_commands(self):
        if self.isVisible():
            for _, button in self._pending_commands.values():
                button.set_command_pending(False)
        self._pending_commands.clear()
        self._pending_tickets.clear()

    def _on_command_finished(self, kind, ticket, success):
        button = self._pending_tickets.pop(ticket, None)
        pending = self._pending_commands.get(kind)
        if pending is not None and pending[0] == ticket:
            del self._pending_commands[kind]
            if self.isVisible() and button is not None:
                button.set_command_pending(False)
        if button is not None and self.isVisible() and not success:
            QToolTip.showText(button.mapToGlobal(button.rect().bottomLeft()),
                              "Spotify did not confirm the command.", button, msecShowTime=1600)

    def _on_play_clicked(self):
        self._send_command("play", self.play_btn, self.bridge.play_pause)

    def _on_shuffle_clicked(self):
        if self._current.shuffle is not None:
            self._send_command("shuffle", self.shuffle_btn, self.bridge.toggle_shuffle)

    def _hide_volume_popup(self):
        self._vol_timer.stop()
        self.volume_popup.hide()

    def _toggle_volume_popup(self):
        if self.volume_popup.isVisible():
            self._hide_volume_popup()
            return
        self.volume_popup.refresh_from_system()
        self._position_volume_popup()
        self.volume_popup.show()
        self._vol_timer.start()

    def _position_volume_popup(self):
        button = self.volume_btn
        top = button.mapToGlobal(QPoint(0, 0))
        bounds = self.screen().availableGeometry()
        size = self.volume_popup.size()
        x = top.x() + (button.width() - size.width()) // 2
        y = top.y() - size.height() - 8
        if y < bounds.top():
            y = top.y() + button.height() + 8
        self.volume_popup.move(clamped_position(QRect(QPoint(x, y), size), bounds))


def overlap_area(frame, bounds):
    overlap = frame.intersected(bounds)
    return overlap.width() * overlap.height()


def clamped_position(frame, bounds):
    x = max(bounds.left(), min(frame.x(), bounds.right() - frame.width() + 1))
    y = max(bounds.top(), min(frame.y(), bounds.bottom() - frame.height() + 1))
    return QPoint(x, y)


def main():
    from ctypes import windll

    windll.shell32.SetCurrentProcessExplicitAppUserModelID(APP_ID)
    # Must be set BEFORE QApplication is constructed: smooths out a known
    # Windows rendering glitch for translucent frameless windows when
    # they're moved between monitors with different DPI scale factors
    # (100% / 125% / 150% etc.).
    QGuiApplication.setHighDpiScaleFactorRoundingPolicy(
        Qt.HighDpiScaleFactorRoundingPolicy.PassThrough
    )
    app = QApplication(sys.argv)
    app.setApplicationName(APP_NAME)
    app.setApplicationVersion(APP_VERSION)
    app.setQuitOnLastWindowClosed(True)
    app.setWindowIcon(QIcon(resource_path(APP_ICON)))

    try:
        player = MiniPlayer()
    except Exception as exc:
        _fatal_startup_error(f"{APP_NAME} failed to start:\n{exc}")
        return

    player.show()
    sys.exit(app.exec())


if __name__ == "__main__":
    main()
