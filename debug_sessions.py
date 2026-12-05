"""Print a local summary of the media sessions Windows exposes."""

import asyncio
import sys

try:
    from winrt.windows.media.control import GlobalSystemMediaTransportControlsSessionManager as MediaManager
except ImportError:
    sys.exit("Install the dependencies from requirements.txt before running this diagnostic.")


async def main():
    try:
        manager = await asyncio.wait_for(MediaManager.request_async(), timeout=3)
        sessions = manager.get_sessions()
    except (OSError, TimeoutError) as exc:
        sys.exit(f"Windows media session discovery failed ({type(exc).__name__}).")

    print(f"Windows media sessions: {len(sessions)}")
    spotify_count = 0
    for session in sessions:
        try:
            if "spotify" not in (session.source_app_user_model_id or "").casefold():
                continue
            spotify_count += 1
            playback = session.get_playback_info()
            print(f"Spotify session #{spotify_count}")
            print(f"  Playback: {playback.playback_status.name}")
            print(f"  Can seek: {playback.controls.is_playback_position_enabled}")
            print(f"  Shuffle enabled by provider: {playback.controls.is_shuffle_enabled}")
            print(f"  Shuffle value: {playback.is_shuffle_active}")
        except OSError:
            print("  A media session disappeared while it was being read.")
    if not spotify_count:
        print("Start playback in the Spotify desktop app and try again.")


if __name__ == "__main__":
    asyncio.run(main())
