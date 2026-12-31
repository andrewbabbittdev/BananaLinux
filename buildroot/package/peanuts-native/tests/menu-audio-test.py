#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


class MenuAudioTests(unittest.TestCase):
    def test_exact_pcm_logical_streams_queue_wrap_and_device_failure(self):
        package = Path(__file__).resolve().parents[1]
        bridge = (package / "banana-host.c").read_text()
        audio = "static SDL_AudioStream* menu_sound" + bridge.split(
            "static SDL_AudioStream* menu_sound", 1)[1].split(
                "VkSurfaceTransformFlagBitsKHR banana_vk_rotation", 1)[0]
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "test.c"
            source.write_text(r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ipc.h"
#define SDL_INIT_AUDIO 1
#define SDL_AUDIO_S16 1
#define SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK 0xffffffffu
typedef struct { int format, channels, freq; } SDL_AudioSpec;
typedef struct { SDL_AudioSpec spec; int paused, bytes; int16_t pcm[16]; } SDL_AudioStream;
static pn_ui storage, *ui = &storage;
static int locked, healthy = 1, opens, destroys, resumes;
int banana_menu_audio_lock(void) { assert(!locked); locked = 1; return healthy; }
void banana_menu_audio_unlock(void) { assert(locked); locked = 0; }
static int SDL_WasInit(int flags) { (void)flags; return 1; }
static bool SDL_InitSubSystem(int flags) { (void)flags; return true; }
static const char* SDL_GetError(void) { return "mock failed physical device"; }
static SDL_AudioStream* SDL_OpenAudioDeviceStream(unsigned device, const SDL_AudioSpec* spec, void* cb, void* ctx)
{
    assert(locked && device == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK && !cb && !ctx);
    SDL_AudioStream* s = calloc(1, sizeof *s); assert(s);
    s->spec = *spec; s->paused = 1; ++opens; return s;
}
static void SDL_DestroyAudioStream(SDL_AudioStream* s) { assert(locked); free(s); ++destroys; }
static bool SDL_ClearAudioStream(SDL_AudioStream* s) { assert(locked); s->bytes = 0; return true; }
static bool SDL_PutAudioStreamData(SDL_AudioStream* s, const void* pcm, int bytes)
{
    assert(locked && bytes <= (int)sizeof s->pcm); memcpy(s->pcm, pcm, bytes); s->bytes = bytes; return true;
}
static bool SDL_ResumeAudioStreamDevice(SDL_AudioStream* s) { assert(locked); s->paused = 0; ++resumes; return true; }
''' + audio + r'''
static void send(unsigned id)
{
    unsigned write = pn_load(&ui->sound_write);
    ui->sound_queue[write % PN_SOUND_QUEUE] = id; pn_store(&ui->sound_write, write + 1);
    menu_audio(); assert(!locked && ui->sound_read == ui->sound_write);
}
int main(void)
{
    for (int i = 0; i < PN_SOUND_COUNT; ++i)
    {
        ui->sound_frames[i] = 2;
        ui->sound_pcm[i][0] = -123; ui->sound_pcm[i][1] = -123;
        ui->sound_pcm[i][2] = 321; ui->sound_pcm[i][3] = 321; pn_store(&ui->sound_ready[i], 1);
        send(i);
        assert(menu_sound->spec.freq == 48000 && menu_sound->spec.channels == 2);
        assert(menu_sound->bytes == 8 && !menu_sound->paused);
        assert(menu_sound->pcm[0] == -123 && menu_sound->pcm[2] == 321);
    }
    assert(opens == 1 && resumes == 3 && !ui->sound_error);
    send(0); assert(opens == 1 && resumes == 4 && menu_sound->bytes == 8);
    ui->sound_read = ui->sound_write = UINT32_MAX; send(1); assert(ui->sound_write == 0);
    banana_menu_audio_lock(); banana_menu_audio_reset(); banana_menu_audio_unlock();
    assert(destroys == 1 && !menu_sound);
    healthy = 0; send(0); assert(ui->sound_error && opens == 1);
    healthy = 1; send(0); assert(opens == 2 && menu_sound && !menu_sound->paused);
    send(PN_SOUND_COUNT); assert(ui->sound_error && opens == 2);
    banana_menu_audio_lock(); banana_menu_audio_reset(); banana_menu_audio_unlock();
    assert(opens == destroys);
    return 0;
}
''')
            binary = root / "menu-audio-test"
            subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-I", str(package), str(source), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
