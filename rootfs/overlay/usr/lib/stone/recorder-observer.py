#!/usr/bin/python3
"""Register android.media.IMediaRecorderObserver, as Ubuntu Touch's media-hub does.

Camera video recording through QtMultimedia's aal backend (droidian-camera)
runs Android's MediaRecorder in the container's camera_service, through
Halium's libmedia_compat_layer. Its MediaRecorderClient looks this service up
whenever a recorder is created, and retries 10 times, about 5.5 s each, before
it goes on without it. Without an observer every recording froze the app for
about a minute before it started (docs/roadmap-05-hardware.md item 15).

The observer itself comes from libhybris' libmedia
(android_media_recorder_observer_new() registers it in the container's
service manager). Here it only logs when a recording starts and stops.
"""
import ctypes
import signal
import sys

lib = ctypes.CDLL("libmedia.so.1")
lib.android_media_recorder_observer_new.restype = ctypes.c_void_p
lib.android_media_recorder_observer_new.argtypes = []
CALLBACK = ctypes.CFUNCTYPE(None, ctypes.c_bool, ctypes.c_void_p)
lib.android_media_recorder_observer_set_cb.restype = None
lib.android_media_recorder_observer_set_cb.argtypes = [ctypes.c_void_p, CALLBACK, ctypes.c_void_p]


@CALLBACK
def on_recording(started, context):
    print("recording", "started" if started else "stopped", flush=True)


def main():
    observer = lib.android_media_recorder_observer_new()
    if not observer:
        sys.exit("android_media_recorder_observer_new() failed")
    lib.android_media_recorder_observer_set_cb(observer, on_recording, None)
    print("android.media.IMediaRecorderObserver registered", flush=True)
    while True:
        signal.pause()


if __name__ == "__main__":
    main()
