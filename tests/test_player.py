import asyncio
import os
import unittest
import threading
from collections import deque
from datetime import timedelta
from types import SimpleNamespace as NS
from unittest.mock import AsyncMock, Mock, patch

from PySide6.QtGui import QFocusEvent, QImage

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtCore import QEvent, QPoint, QRect, Qt
from PySide6.QtTest import QTest
from PySide6.QtWidgets import QApplication

import waveledge as player


class MediaTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.bridge = player.MediaBridge.__new__(player.MediaBridge)
        player.QObject.__init__(self.bridge)
        self.bridge._manager = None
        self.bridge._manager_subscriptions = []
        self.bridge._session = None
        self.bridge._session_subscriptions = []
        self.bridge._epoch = 0
        self.bridge._state = player.TrackState()
        self.bridge._metadata_task = self.bridge._art_task = None
        self.bridge._metadata_due = self.bridge._art_refresh_at = 0.0
        self.bridge._art_key = None
        self.bridge._navigation_seek_guard = None
        self.bridge._commands = deque()
        self.bridge._queue_lock = threading.Lock()
        self.bridge._command_ready = asyncio.Event()
        self.bridge._state_changed = asyncio.Event()
        self.bridge._closing = threading.Event()
        self.bridge._discovery = asyncio.Event()
        self.bridge._post = lambda callback, *args: callback(*args)

    def session(self, **fields):
        session = NS(
            source_app_user_model_id="Spotify.exe",
            get_playback_info=lambda: NS(playback_status=player.PlaybackStatus.PLAYING,
                controls=NS(is_pause_enabled=True, is_playback_position_enabled=True)),
            get_timeline_properties=lambda: NS(start_time=timedelta(seconds=5),
                end_time=timedelta(seconds=20), position=timedelta(seconds=8)),
            try_get_media_properties_async=AsyncMock(return_value=None),
        )
        vars(session).update(fields)
        return session

    def test_shuffle_distinguishes_false_from_unreported(self):
        for enabled, value, expected in (
            (True, True, True), (True, False, False),
            (True, None, None), (False, True, None), (True, "false", None),
        ):
            with self.subTest(enabled=enabled, value=value):
                playback = NS(controls=NS(is_shuffle_enabled=enabled), is_shuffle_active=value)
                self.assertIs(player.shuffle_state(playback), expected)

    async def test_missing_metadata_keeps_playback_controls(self):
        session = self.session(try_get_media_properties_async=AsyncMock(side_effect=OSError))
        self.bridge._bind_session(session, "Spotify.exe")
        await self.bridge._refresh_metadata(session)
        self.bridge._refresh_playback(session)
        state = self.bridge._state
        self.assertEqual(state.title, "Unknown track")
        self.assertIsNone(state.album_art)
        self.assertTrue(state.can_play_pause and state.can_seek)
        self.assertEqual((state.start_ms, state.duration_ms, state.position_ms), (5000, 15000, 3000))

    async def test_slow_metadata_does_not_delay_playback_event_or_command(self):
        release = asyncio.Event()
        started = asyncio.Event()
        async def metadata():
            started.set()
            await release.wait()
            return NS(title="Track")
        session = self.session(try_get_media_properties_async=metadata)
        self.bridge._bind_session(session, "Spotify.exe")
        self.bridge._request_metadata(session)
        await started.wait()
        try:
            self.bridge._on_playback_event(session)
            self.assertTrue(self.bridge._state.is_playing)
            self.assertEqual(self.bridge._state.title, "Unknown track")
            command = AsyncMock(return_value=True)
            await self.bridge._run_command(command, (), "shuffle", 1, session)
            command.assert_awaited_once_with(session)
            self.assertFalse(self.bridge._metadata_task.done())
        finally:
            release.set()
            await self.bridge._metadata_task
        self.assertEqual(self.bridge._state.title, "Track")

    async def test_slow_old_art_cannot_overwrite_new_track(self):
        entered = asyncio.Event()
        release = asyncio.Event()
        image = QImage(2, 2, QImage.Format_ARGB32)
        async def slow_read(thumb):
            entered.set()
            await release.wait()
            return b"image"
        info = NS(title="Older", thumbnail=object())
        session = self.session(try_get_media_properties_async=AsyncMock(return_value=info))
        self.bridge._bind_session(session, "Spotify.exe")
        with patch.object(self.bridge, "_read_thumbnail", side_effect=slow_read) as read, \
             patch.object(player, "decode_art", return_value=image):
            await self.bridge._refresh_metadata(session)
            await entered.wait()
            old_task = self.bridge._art_task
            self.bridge._on_playback_event(session)
            self.assertEqual(self.bridge._state.title, "Older")
            self.assertTrue(self.bridge._state.is_playing)
            await self.bridge._refresh_metadata(session)
            read.assert_awaited_once()
            info.title = "Newer"
            info.thumbnail = None
            await self.bridge._refresh_metadata(session)
            release.set()
            with self.assertRaises(asyncio.CancelledError):
                await old_task
        self.assertEqual(self.bridge._state.title, "Newer")
        self.assertIsNone(self.bridge._state.album_art)

    async def test_thumbnail_rejects_partial_read_and_closes_resources(self):
        stream = NS(size=20, close=Mock())
        thumb = NS(open_read_async=AsyncMock(return_value=stream))
        reader = NS(load_async=AsyncMock(return_value=10), detach_stream=Mock(), close=Mock())
        with patch.object(player, "DataReader", return_value=reader):
            self.assertIsNone(await self.bridge._read_thumbnail(thumb))
        reader.close.assert_called_once()
        stream.close.assert_called_once()

    async def test_discovery_rebinds_and_unsubscribes_on_session_replacement(self):
        old, new = self.session(), self.session()
        old.add_playback_info_changed = Mock(return_value=42)
        old.remove_playback_info_changed = Mock()
        manager = NS(get_sessions=Mock(return_value=[old]))
        with patch.object(player, "MediaManager", NS(request_async=AsyncMock(return_value=manager))):
            self.assertIs((await self.bridge._get_spotify_session())[0], old)
        self.bridge._bind_session(old, "Spotify.exe")
        epoch = self.bridge._state.session_epoch
        self.bridge._bind_session(new, "Spotify.exe")
        old.remove_playback_info_changed.assert_called_once_with(42)
        self.assertGreater(self.bridge._state.session_epoch, epoch)
        self.bridge._on_playback_event(old)
        self.assertFalse(self.bridge._state.is_playing)
        self.bridge._on_playback_event(new)
        self.assertTrue(self.bridge._state.is_playing)

    async def test_missing_sessions_fallback_reconnects_after_manager_failure(self):
        spotify = self.session()
        manager = NS(get_sessions=Mock(side_effect=[[], [spotify], OSError]))
        replacement = NS(get_sessions=Mock(return_value=[spotify]))
        get_manager = AsyncMock(side_effect=[manager, replacement])
        states = []
        self.bridge.state_updated.connect(lambda state: states.append(state.has_session))
        self.bridge.no_spotify.connect(lambda: states.append(False))
        with patch.object(player, "MediaManager", NS(request_async=get_manager)), \
             patch.object(player, "SESSION_FALLBACK_SECONDS", .001):
            following = asyncio.create_task(self.bridge._follow_sessions())
            try:
                for _ in range(50):
                    if replacement.get_sessions.called:
                        break
                    await asyncio.sleep(.005)
                self.assertTrue(replacement.get_sessions.called)
            finally:
                following.cancel()
                with self.assertRaises(asyncio.CancelledError):
                    await following
        self.assertIn(False, states)
        self.assertTrue(states[-1])
        self.assertEqual(get_manager.await_count, 2)

    async def test_command_completion_refreshes_and_reports_rejected_seek(self):
        session = self.session()
        self.bridge._bind_session(session, "Spotify.exe")
        command = AsyncMock(return_value=False)
        received = []
        self.bridge.seek_finished.connect(lambda *args: received.append(args))
        await self.bridge._run_command(command, (5000, 0), "seek", 1, session)
        self.assertTrue(self.bridge._state.is_playing)
        self.assertEqual(received, [(1, 5000, False)])

    async def test_transitional_playback_does_not_report_a_false_pause(self):
        status = NS(value=player.PlaybackStatus.PLAYING)
        session = self.session(get_playback_info=lambda: NS(playback_status=status.value, controls=NS()))
        self.bridge._bind_session(session, "Spotify.exe")
        self.bridge._on_playback_event(session)
        status.value = player.PlaybackStatus.CHANGING
        self.bridge._on_playback_event(session)
        self.assertTrue(self.bridge._state.is_playing)
        status.value = player.PlaybackStatus.PAUSED
        self.bridge._on_playback_event(session)
        self.assertFalse(self.bridge._state.is_playing)

    async def test_seek_queue_keeps_latest_value_and_rejects_old_track_after_navigation(self):
        session = self.session(try_skip_next_async=AsyncMock(return_value=True),
                               try_change_playback_position_async=AsyncMock(return_value=True))
        self.bridge._bind_session(session, "Spotify.exe")
        epoch = self.bridge._epoch
        self.assertTrue(self.bridge.seek(1000, 0, 1, epoch, 0))
        self.assertTrue(self.bridge.next_track(2, epoch))
        self.assertTrue(self.bridge.seek(5000, 0, 3, epoch, 0))
        self.assertEqual([command[1] for command in self.bridge._commands], [2, 3])
        finished = asyncio.Event()
        result = []
        self.bridge.seek_finished.connect(lambda *args: (result.append(args), finished.set()))
        worker = asyncio.create_task(self.bridge._consume_commands())
        try:
            await asyncio.wait_for(finished.wait(), 1)
        finally:
            worker.cancel()
            await asyncio.gather(worker, return_exceptions=True)
        session.try_skip_next_async.assert_awaited_once()
        session.try_change_playback_position_async.assert_not_awaited()
        self.assertEqual(result, [(3, 5000, False)])

    async def test_queue_is_bounded_and_preserves_mixed_discrete_order_after_delay(self):
        release = asyncio.Event()
        started = asyncio.Event()
        completed = asyncio.Event()
        received = []
        async def next_track():
            started.set()
            await release.wait()
            return True
        session = self.session(try_skip_next_async=next_track,
                               try_skip_previous_async=AsyncMock(return_value=True))
        self.bridge._bind_session(session, "Spotify.exe")
        epoch = self.bridge._epoch
        def result(kind, ticket, success):
            received.append((kind, ticket, success))
            if len(received) == 4:
                completed.set()
        self.bridge.command_finished.connect(result)
        with patch.object(player, "MAX_QUEUED_COMMANDS", 3):
            self.assertTrue(self.bridge.next_track(1, epoch))
            worker = asyncio.create_task(self.bridge._consume_commands())
            try:
                await asyncio.wait_for(started.wait(), 1)
                self.assertTrue(self.bridge.next_track(2, epoch))
                self.assertTrue(self.bridge.previous_track(3, epoch))
                self.assertTrue(self.bridge.previous_track(4, epoch))
                self.assertFalse(self.bridge.next_track(5, epoch))
                release.set()
                await asyncio.wait_for(completed.wait(), 2)
            finally:
                worker.cancel()
                await asyncio.gather(worker, return_exceptions=True)
        self.assertEqual(received, [("next", 1, True), ("next", 2, True), ("previous", 3, True), ("previous", 4, True)])

    async def test_commands_queued_for_previous_session_fail_without_dispatch(self):
        session = self.session(try_skip_next_async=AsyncMock(return_value=True))
        self.bridge._bind_session(session, "Spotify.exe")
        self.assertTrue(self.bridge.next_track(1, self.bridge._epoch))
        new = self.session(try_skip_next_async=AsyncMock(return_value=True))
        self.bridge._bind_session(new, "Spotify.exe")
        done = asyncio.Event()
        received = []
        self.bridge.command_finished.connect(lambda *args: (received.append(args), done.set()))
        worker = asyncio.create_task(self.bridge._consume_commands())
        try:
            await asyncio.wait_for(done.wait(), 1)
        finally:
            worker.cancel()
            await asyncio.gather(worker, return_exceptions=True)
        self.assertEqual(received, [("next", 1, False)])
        session.try_skip_next_async.assert_not_awaited()
        new.try_skip_next_async.assert_not_awaited()

    async def test_accepted_navigation_requests_metadata_immediately(self):
        session = self.session()
        self.bridge._bind_session(session, "Spotify.exe")
        for kind in ("previous", "next"):
            with self.subTest(kind=kind), patch.object(self.bridge, "_on_metadata_event") as refresh:
                command = AsyncMock(return_value=True)
                await self.bridge._run_command(command, (), kind, 1, session)
                command.assert_awaited_once_with(session)
                refresh.assert_called_once_with(session)

    async def test_rapid_toggle_only_waits_for_each_transition_without_retrying(self):
        reported = NS(status=player.PlaybackStatus.PLAYING)
        session = self.session(get_playback_info=lambda: NS(playback_status=reported.status,
            controls=NS(is_play_enabled=False, is_pause_enabled=False, is_play_pause_toggle_enabled=True)))
        def settle():
            reported.status = (player.PlaybackStatus.PAUSED if reported.status == player.PlaybackStatus.PLAYING
                               else player.PlaybackStatus.PLAYING)
            self.bridge._on_playback_event(session)
        async def toggle():
            asyncio.get_running_loop().call_later(.01, settle)
            return True
        session.try_toggle_play_pause_async = AsyncMock(side_effect=toggle)
        self.bridge._bind_session(session, "Spotify.exe")
        self.bridge._on_playback_event(session)
        self.assertTrue(await self.bridge._toggle_playing(session))
        self.assertFalse(self.bridge._state.is_playing)
        self.assertTrue(await self.bridge._toggle_playing(session))
        self.assertTrue(self.bridge._state.is_playing)
        self.assertEqual(session.try_toggle_play_pause_async.await_count, 2)
        with patch.object(player, "TOGGLE_SETTLE_SECONDS", .005):
            session.try_toggle_play_pause_async.side_effect = None
            session.try_toggle_play_pause_async.return_value = True
            self.assertFalse(await self.bridge._toggle_playing(session))
        self.assertEqual(session.try_toggle_play_pause_async.await_count, 3)

    async def test_shuffle_retries_same_absolute_value_if_accepted_but_not_applied(self):
        reported = NS(shuffle=False)
        session = self.session(get_playback_info=lambda: NS(is_shuffle_active=reported.shuffle,
            controls=NS(is_shuffle_enabled=True)))
        targets = []
        async def set_shuffle(target):
            targets.append(target)
            if len(targets) != 1:
                reported.shuffle = target
            return True
        session.try_change_shuffle_active_async = AsyncMock(side_effect=set_shuffle)
        self.bridge._bind_session(session, "Spotify.exe")
        with patch.object(player, "TOGGLE_SETTLE_SECONDS", .005):
            self.assertTrue(await self.bridge._toggle_shuffling(session))
            self.assertTrue(await self.bridge._toggle_shuffling(session))
        self.assertEqual(targets, [True, True, False])
        self.assertFalse(self.bridge._state.shuffle)


class VolumeTests(unittest.TestCase):
    def test_disappearing_and_expired_audio_sessions_are_skipped(self):
        vanished = NS(Process=NS(name=Mock(side_effect=OSError)))
        spotify = NS(name=lambda: "Spotify.exe")
        expired = NS(Process=spotify, State=player.AudioSessionState.Expired)
        inactive = NS(Process=spotify, State=player.AudioSessionState.Inactive)
        active = NS(Process=spotify, State=player.AudioSessionState.Active)
        controller = player.VolumeController()
        with patch.object(player.AudioUtilities, "GetAllSessions", side_effect=[
            [vanished, expired, inactive, active], [inactive], [vanished, expired],
        ]):
            self.assertIs(controller._get_session(), active)
            self.assertIs(controller._get_session(), inactive)
            self.assertIsNone(controller.get_volume())


class FakeBridge(player.QObject):
    state_updated = player.Signal(object)
    no_spotify = player.Signal()
    seek_finished = player.Signal(int, int, bool)
    command_finished = player.Signal(str, int, bool)

    def __init__(self):
        super().__init__()
        self.previous_track = Mock(return_value=True)
        self.next_track = Mock(return_value=True)
        self.play_pause = Mock(return_value=True)
        self.seek = Mock(return_value=True)
        self.toggle_shuffle = Mock(return_value=True)
        self.close = Mock()


class WidgetTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = QApplication.instance() or QApplication([])

    def setUp(self):
        with patch.object(player, "MediaBridge", FakeBridge):
            self.widget = player.MiniPlayer()
        self.addCleanup(self.widget.deleteLater)
        self.addCleanup(self.widget._cleanup)
        self.widget.show()

    def test_shuffle_states_and_disconnect_reset(self):
        for value, label, glyph in ((False, "Shuffle Off", "shuffle"), (True, "Shuffle On", "shuffle-on")):
            self.widget._on_state(player.TrackState(has_session=True, shuffle=value))
            button = self.widget.shuffle_btn
            self.assertTrue(button.isEnabled())
            self.assertEqual((button.toolTip(), button.glyph), (label, glyph))
            button.click()
            self.widget.bridge.toggle_shuffle.assert_called_with(self.widget._command_ticket, 0)
            self.widget._on_command_finished("shuffle", self.widget._command_ticket, False)
        self.widget._on_no_spotify()
        self.assertFalse(self.widget.shuffle_btn.isEnabled())
        self.assertEqual(self.widget.shuffle_btn.toolTip(), "Shuffle unavailable")
        self.assertFalse(self.widget.seek_slider.isEnabled())

    def test_seek_groove_click_submits_once_and_rejection_restores_position(self):
        self.widget._on_state(player.TrackState(has_session=True, duration_ms=10000, position_ms=1000, can_seek=True))
        slider = self.widget.seek_slider
        QTest.mouseClick(slider, Qt.LeftButton, pos=QPoint(slider.width() * 3 // 4, slider.height() // 2))
        self.widget.bridge.seek.assert_called_once()
        target, _, seek_id, _, _ = self.widget.bridge.seek.call_args.args
        self.assertGreater(target, 6000)
        self.widget._on_seek_finished(seek_id, target, False)
        self.assertEqual(slider.value(), 100)

    def test_controls_follow_capabilities(self):
        self.widget._on_state(player.TrackState(has_session=True, can_play_pause=True, can_next=True))
        self.widget.play_btn.click()
        self.widget.next_btn.click()
        self.widget.prev_btn.click()
        self.widget.bridge.play_pause.assert_called_once()
        self.widget.bridge.next_track.assert_called_once()
        self.widget.bridge.previous_track.assert_not_called()

    def test_pending_glyph_stays_confirmed_and_stale_reply_is_ignored(self):
        state = player.TrackState(has_session=True, can_play_pause=True, is_playing=True)
        self.widget._on_state(state)
        button = self.widget.play_btn
        button.click()
        first = self.widget._command_ticket
        self.assertTrue(button.command_pending)
        self.assertEqual(button.glyph, "pause")
        button.click()
        second = self.widget._command_ticket
        self.widget.bridge.play_pause.assert_called_with(second, 0)
        self.widget._on_command_finished("play", first, False)
        self.assertTrue(button.command_pending)
        self.widget._on_command_finished("play", second, True)
        self.assertFalse(button.command_pending)
        self.assertEqual(button.glyph, "pause")

    def test_pending_navigation_clears_on_completion_or_disconnect(self):
        self.widget._on_state(player.TrackState(has_session=True, title="One", can_next=True))
        self.widget.next_btn.click()
        ticket = self.widget._command_ticket
        self.assertTrue(self.widget.next_btn.command_pending)
        self.widget._on_command_finished("next", ticket, True)
        self.assertFalse(self.widget.next_btn.command_pending)
        self.widget.next_btn.click()
        self.widget._on_no_spotify()
        self.assertFalse(self.widget.next_btn.command_pending)

    def test_mouse_focus_hides_ring_and_keyboard_focus_restores_it(self):
        self.widget._on_state(player.TrackState(has_session=True, can_play_pause=True))
        button = self.widget.play_btn
        QApplication.sendEvent(button, QFocusEvent(QEvent.FocusIn, Qt.TabFocusReason))
        self.assertTrue(button._keyboard_focus)
        QTest.mouseClick(button, Qt.LeftButton)
        self.assertFalse(button._keyboard_focus)
        QTest.keyClick(button, Qt.Key_Space)
        self.assertTrue(button._keyboard_focus)

    def test_close_to_tray_and_hidden_updates_render_only_on_restore(self):
        with patch.object(self.widget, "_has_tray", return_value=True):
            self.widget.close_btn.click()
            self.assertFalse(self.widget.isVisible())
            self.assertEqual(self.widget._tray_visibility_action.text(), "Show Player")
            self.assertFalse(self.widget._tick_timer.isActive())
            self.assertFalse(self.widget._vol_timer.isActive())
            with patch.object(self.widget, "_render_current", wraps=self.widget._render_current) as render:
                self.widget._on_state(player.TrackState(has_session=True, title="New track", is_playing=True,
                                                       can_play_pause=True, duration_ms=180000))
                render.assert_not_called()
                self.widget.tray_icon.activated.emit(player.QSystemTrayIcon.ActivationReason.Trigger)
                render.assert_called_once_with(force=True)
            self.assertTrue(self.widget.isVisible())
            self.assertEqual(self.widget.title_label.text(), "New track")
            self.assertEqual(self.widget.play_btn.glyph, "pause")
            self.assertEqual(self.widget._tray_visibility_action.text(), "Hide Player")

    def test_unavailable_tray_never_leaves_app_hidden(self):
        with patch.object(self.widget, "_has_tray", return_value=False), \
             patch.object(self.widget, "_quit_app") as quit_app:
            self.widget.hide()
            self.widget._check_hidden_tray()
            self.assertTrue(self.widget.isVisible())
            self.widget.close_btn.click()
            quit_app.assert_called_once()

    def test_queue_rejection_leaves_the_previous_pending_indicator_intact(self):
        self.widget._on_state(player.TrackState(has_session=True, can_play_pause=True))
        self.widget.play_btn.click()
        ticket = self.widget._command_ticket
        self.widget.bridge.play_pause.return_value = False
        with patch.object(self.widget, "_show_busy") as show_busy:
            self.widget.play_btn.click()
            show_busy.assert_called_once_with(self.widget.play_btn)
        self.assertTrue(self.widget.play_btn.command_pending)
        self.widget._on_command_finished("play", ticket, True)
        self.assertFalse(self.widget.play_btn.command_pending)

    def test_inactive_audio_disables_popup_controls(self):
        with patch.object(self.widget.volume_ctrl, "get_volume", return_value=None):
            self.widget._toggle_volume_popup()
        self.assertFalse(self.widget.volume_popup.slider.isEnabled())
        self.assertFalse(self.widget.volume_popup.mute_btn.isEnabled())
        self.widget.hide()
        self.assertFalse(self.widget._vol_timer.isActive())

    def test_recover_position_on_negative_origin_and_small_desktop(self):
        self.assertEqual(player.clamped_position(QRect(-100, -50, 330, 108), QRect(-1600, 0, 1600, 900)),
                         QPoint(-330, 0))
        self.assertEqual(player.clamped_position(QRect(4000, 4000, 330, 108), QRect(0, 0, 200, 100)),
                         QPoint(0, 0))


if __name__ == "__main__":
    unittest.main()
