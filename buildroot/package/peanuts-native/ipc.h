#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdint.h>

/* Companion pages are drawn at their package's canvas size, not the panel's: 1240x1080 or 1440x1080. */
enum { PN_UI_VERSION = 6, PN_FRAME_WIDTH = 1920, PN_FRAME_HEIGHT = 1080, PN_TEXT_BYTES = 4096,
	PN_SOUND_COUNT = 3, PN_SOUND_FRAMES = 8192, PN_SOUND_QUEUE = 32 };

/* One app-owned, unlinked shared mapping. Sequence counters publish complete frames and requests. */
typedef struct pn_ui {
	uint32_t version;
	uint32_t width, height;
	uint32_t state;
	uint32_t capture;
	uint32_t fps10; /* the game's frames a second, times ten */
	uint32_t menu_request, menu_response, menu_open, companion_enabled;
	uint32_t save_failures; /* saves the game could not write to the card */
	uint32_t sound_write, sound_read, sound_error;
	uint32_t sound_queue[PN_SOUND_QUEUE];
	uint32_t sound_ready[PN_SOUND_COUNT], sound_frames[PN_SOUND_COUNT];
	int16_t sound_pcm[PN_SOUND_COUNT][PN_SOUND_FRAMES * 2];
	uint32_t frame_sequence;
	uint32_t frame_width, frame_height;
	uint32_t touch_sequence;
	int32_t touch_x, touch_y, touch_down;
	uint32_t keyboard_request, keyboard_response, keyboard_accepted;
	uint32_t keyboard_max, keyboard_min;
	char keyboard_title[512], keyboard_guide[512], keyboard_initial[PN_TEXT_BYTES], keyboard_text[PN_TEXT_BYTES];
	uint8_t pixels[PN_FRAME_WIDTH * PN_FRAME_HEIGHT * 4];
} pn_ui;

static inline uint32_t pn_load(const uint32_t* p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static inline void pn_store(uint32_t* p, uint32_t v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
