#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


class AudioTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        root = Path(cls.directory.name)
        patches = Path(__file__).resolve().parents[1]
        imported = (patches / "0001-upstream-linux-host.patch").read_text()
        for name in ("linux/shim/shim_aaudio.c", "linux/shim/include/aaudio/AAudio.h"):
            section = imported.split(f"diff --git a/{name} b/{name}\n", 1)[1].split("\ndiff --git ", 1)[0]
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("".join(line[1:] + "\n" for line in section.splitlines()
                                    if line.startswith("+") and not line.startswith("+++")))
        with (patches / "0007-native-audio-device.patch").open() as source:
            subprocess.run(["patch", "--batch", "--silent", "-p1", "-d", str(root)], stdin=source, check=True)
        with (patches / "0008-native-menu-audio.patch").open() as source:
            subprocess.run(["patch", "--batch", "--silent", "-p1", "-d", str(root)], stdin=source, check=True)
        (root / "SDL3").mkdir()
        (root / "SDL3/SDL.h").write_text(r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define SDLCALL
#define SDL_INIT_AUDIO 1
#define SDL_AUDIO_S16 1
#define SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK 0xffffffffu
#define SDL_EVENT_AUDIO_DEVICE_REMOVED 1
#define SDL_LOG_CATEGORY_AUDIO 1
#define SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES "frames"
#define SDL_HINT_AUDIO_DEVICE_STREAM_NAME "name"
#define SDL_memset memset
#define SDL_free free
typedef unsigned SDL_AudioDeviceID;
typedef struct { int format, channels, freq; } SDL_AudioSpec;
typedef struct { int unused; } SDL_AudioStream;
typedef struct { unsigned type; struct { unsigned which; bool recording; } adevice; } SDL_Event;
typedef bool (*SDL_EventFilter)(void *, SDL_Event *);
static SDL_EventFilter watches[8];
static void *contexts[8];
static unsigned physical = 7;
static int initialized, resets;
static bool SDL_SetHint(const char *a, const char *b) { (void)a; (void)b; return true; }
static int SDL_WasInit(int flags) { (void)flags; return initialized; }
static bool SDL_InitSubSystem(int flags) { (void)flags; initialized = 1; return true; }
static void SDL_QuitSubSystem(int flags) { (void)flags; initialized = 0; ++resets; physical += 8; }
static const char *SDL_GetError(void) { return "mock audio error"; }
static void SDL_LogError(int category, const char *fmt, ...) { (void)category; (void)fmt; }
static SDL_AudioStream *SDL_OpenAudioDeviceStream(unsigned device, const SDL_AudioSpec *spec,
        void (*cb)(void *, SDL_AudioStream *, int, int), void *ctx) {
    (void)device; (void)spec; (void)cb; (void)ctx; return calloc(1, sizeof(SDL_AudioStream));
}
static void SDL_DestroyAudioStream(SDL_AudioStream *s) { free(s); }
static unsigned SDL_GetAudioStreamDevice(SDL_AudioStream *s) { (void)s; return 101; }
static bool SDL_GetAudioDeviceFormat(unsigned device, SDL_AudioSpec *spec, int *frames) {
    (void)device; *spec = (SDL_AudioSpec){1, 2, 48000}; *frames = 1920; return true;
}
static unsigned *SDL_GetAudioPlaybackDevices(int *count) {
    unsigned *ids = malloc(2 * sizeof *ids); ids[0] = physical; ids[1] = 0; *count = 1; return ids;
}
static bool SDL_AddEventWatch(SDL_EventFilter filter, void *ctx) {
    for (int i = 0; i < 8; ++i) if (!watches[i]) { watches[i] = filter; contexts[i] = ctx; return true; }
    return false;
}
static void SDL_RemoveEventWatch(SDL_EventFilter filter, void *ctx) {
    for (int i = 0; i < 8; ++i) if (watches[i] == filter && contexts[i] == ctx) watches[i] = NULL;
}
static bool SDL_PutAudioStreamData(SDL_AudioStream *s, void *data, int bytes) {
    (void)s; (void)data; (void)bytes; return true;
}
static bool SDL_ResumeAudioStreamDevice(SDL_AudioStream *s) { (void)s; return true; }
static bool SDL_PauseAudioStreamDevice(SDL_AudioStream *s) { (void)s; return true; }
static void SDL_ClearAudioStream(SDL_AudioStream *s) { (void)s; }
''')
        source = root / "test.c"
        source.write_text(r'''
#include <assert.h>
#include "linux/shim/shim_aaudio.c"
static int menu_resets;
void banana_menu_audio_reset(void) { assert(resets == 0); ++menu_resets; }
static int errors, callbacks;
static void error(AAudioStream *s, void *ctx, aaudio_result_t result) {
    (void)s; (void)ctx; assert(result == AAUDIO_ERROR_DISCONNECTED); ++errors;
}
static aaudio_data_callback_result_t data(AAudioStream *s, void *ctx, void *buf, int32_t n) {
    (void)s; (void)ctx; (void)buf; (void)n; ++callbacks; return AAUDIO_CALLBACK_RESULT_CONTINUE;
}
static void removed(unsigned id, bool recording) {
    SDL_Event event = {SDL_EVENT_AUDIO_DEVICE_REMOVED, {id, recording}};
    for (int i = 0; i < 8; ++i) if (watches[i]) watches[i](contexts[i], &event);
}
int main(int argc, char **argv) {
    assert(argc == 2);
    AAudioStreamBuilder *b = NULL;
    AAudioStream *s = NULL, *other = NULL, *next = NULL;
    assert(AAudio_createStreamBuilder(&b) == AAUDIO_OK);
    AAudioStreamBuilder_setDataCallback(b, data, NULL);
    AAudioStreamBuilder_setErrorCallback(b, error, NULL);
    assert(AAudioStreamBuilder_openStream(b, &s) == AAUDIO_OK);
    assert(AAudioStream_requestStart(s) == AAUDIO_OK);
    if (!strcmp(argv[1], "burst")) {
        assert(AAudioStream_getFramesPerBurst(s) == 1920);
        feed(s, s->s, 7680, 7680);
        assert(callbacks == 1);
    } else if (!strcmp(argv[1], "disconnect")) {
        removed(physical, true); removed(999, false);
        assert(errors == 0 && AAudioStream_getState(s) == AAUDIO_STREAM_STATE_STARTED);
        removed(physical, false); removed(s->device, false);
        assert(!banana_menu_audio_lock()); banana_menu_audio_unlock();
        assert(errors == 1 && AAudioStream_getState(s) == AAUDIO_STREAM_STATE_DISCONNECTED);
        feed(s, s->s, 7680, 7680); assert(callbacks == 0);
        assert(AAudioStream_requestStart(s) == AAUDIO_ERROR_DISCONNECTED);
        assert(AAudioStream_requestStop(s) == AAUDIO_ERROR_DISCONNECTED);
    } else if (!strcmp(argv[1], "reopen")) {
        assert(AAudioStreamBuilder_openStream(b, &other) == AAUDIO_OK);
        unsigned old = physical;
        removed(old, false); assert(errors == 2);
        AAudioStream_close(s); s = NULL;
        assert(AAudioStreamBuilder_openStream(b, &next) == AAUDIO_ERROR_DISCONNECTED && !next);
        assert(resets == 0);
        AAudioStream_close(other);
        assert(AAudioStreamBuilder_openStream(b, &s) == AAUDIO_OK && resets == 1 && menu_resets == 1);
        assert(banana_menu_audio_lock()); banana_menu_audio_unlock();
        removed(old, false);
        assert(AAudioStream_getState(s) == AAUDIO_STREAM_STATE_OPEN && errors == 2);
        assert(AAudioStream_requestStart(s) == AAUDIO_OK);
    } else { return 2; }
    AAudioStream_close(s); AAudioStreamBuilder_delete(b);
    for (int i = 0; i < 8; ++i) assert(!watches[i]);
    return 0;
}
''')
        cls.binary = root / "audio-test"
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-pthread", "-I", str(root), "-I", str(root / "linux/shim/include"),
                        str(source), "-o", str(cls.binary)], check=True)

    def test_reports_the_actual_device_period(self):
        subprocess.run([str(self.binary), "burst"], check=True)

    def test_physical_failure_stops_zombie_callbacks_and_reports_one_error(self):
        subprocess.run([str(self.binary), "disconnect"], check=True)

    def test_reinitializes_only_after_all_failed_streams_close(self):
        subprocess.run([str(self.binary), "reopen"], check=True)


if __name__ == "__main__":
    unittest.main()
