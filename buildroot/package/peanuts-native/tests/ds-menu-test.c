// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include <assert.h>
#include "menu.c"

static uint32_t panels[2][960 * 720];
static int sounds[64], nsounds, loaded, toggled, value;
static int test_canvas(void* ctx, int panel, uint32_t** px, int* pitch, int* w, int* h)
{
	(void)ctx; *px = panels[panel]; *w = 960; *h = 720; *pitch = 960 * 4; return 0;
}
static void test_load(void* ctx, int id, const int16_t* pcm, int frames, int rate, int channels)
{
	(void)ctx; assert(pcm && rate == 44100 && channels == 1);
	assert(frames == (id == SND_MOVE ? 1543 : 6174)); ++loaded;
}
static void test_play(void* ctx, int id) { (void)ctx; assert(nsounds < 64); sounds[nsounds++] = id; }
static void test_toggle(void* ctx) { (void)ctx; ++toggled; }
static int count(void* ctx) { (void)ctx; return 4; }
static int values(void* ctx, int i) { (void)ctx; (void)i; return 3; }
static int get(void* ctx, int i) { (void)ctx; (void)i; return value; }
static void set(void* ctx, int i, int v) { (void)ctx; assert(i == 0); value = v; }

int main(int argc, char** argv)
{
	assert(argc == 2);
	char path[1024];
	snprintf(path, sizeof path, "%s/fonts/PixelifySans-Medium.ttf", argv[1]); setenv("BANANADS_MENU_FONT", path, 1);
	snprintf(path, sizeof path, "%s/fonts/PixelifySans-Regular.ttf", argv[1]); setenv("BANANADS_MENU_FONT_REG", path, 1);
	snprintf(path, sizeof path, "%s/sounds", argv[1]); setenv("BANANADS_MENU_SOUNDS", path, 1);
	bmenu_host host = {0}; host.canvas = test_canvas; host.sound_load = test_load; host.sound_play = test_play;
	host.top_overlay = 1; host.companion_toggle = test_toggle; host.opt_count = count;
	host.opt_values = values; host.opt_get = get; host.opt_set = set;
	bmenu_init(&host);
	assert(setup() && loaded == 3);
	scr = SC_MAIN; sel_main = 0; bri = 50;
	H.companion_toggle = NULL; H.opt_count = NULL; draw_bottom();
	uint32_t* original = malloc(960 * 720 * 4); assert(original);
	memcpy(original, CV[1].px, 960 * 720 * 4);
	H.companion_toggle = test_toggle; H.opt_count = count; draw_bottom();
	int different = 0;
	for (int y = 0; y < 720; ++y) for (int x = 0; x < 960; ++x)
	{
		size_t index = (size_t)y * 960 + x;
		if (!in_rect(R_TILE[1], x, y) && !in_rect(R_TILE[2], x, y)) assert(original[index] == CV[1].px[index]);
		else if (original[index] != CV[1].px[index]) ++different;
	}
	assert(different > 1000); free(original);
	grab_background();
	assert(bgtop[0] == 0xaa000000 && CV[0].alpha && !CV[1].alpha);
	uint32_t pixel = 0xaa000000;
	canvas c = { &pixel, 1, 1, 1, 1 };
	blendpx(&c, 0, 0, 0xffffff, 0.5f);
	assert((pixel >> 24) > 170 && (pixel & 255) == 128 && (pixel & 255) <= (pixel >> 24));
	fill(&c, 0, 0, 1, 1, C_LIGHT, 1);
	assert(pixel == (0xff000000 | C_LIGHT));
	draw_top();
	int dim = 0, opaque = 0;
	for (size_t i = 0; i < 960 * 720; ++i)
	{
		uint32_t p = CV[0].px[i]; unsigned a = p >> 24;
		assert(((p >> 16) & 255) <= a && ((p >> 8) & 255) <= a && (p & 255) <= a);
		if (a == 170) ++dim;
		if (a == 255) ++opaque;
	}
	assert(dim > 1000 && opaque > 1000);
	snd_on = 1; scr = SC_MAIN; sel_main = 0; open_ = 1;
	bmenu_ev right = { BM_EV_KEY, BM_RIGHT, 1, 0, 0 };
	long long before = now_ms();
	handle(&right);
	assert(sel_main == 1 && sounds[nsounds - 1] == SND_MOVE && held_dir);
	assert(rep_next >= before + 380 && rep_next <= now_ms() + 380);
	right.down = 0; handle(&right); assert(!held_dir);
	activate();
	assert(scr == SC_OPTIONS && nrows == 4 && rows[0] == ROW_OPT && sounds[nsounds - 1] == SND_SELECT);
	adjust(1); assert(value == 1 && sounds[nsounds - 1] == SND_MOVE);
	back(); assert(scr == SC_MAIN && sounds[nsounds - 1] == SND_BACK);
	draw_bottom();
	bmenu_ev touch = { BM_EV_TOUCH, 0, 1, (R_TILE[2].x0 + R_TILE[2].x1) / 2, (R_TILE[2].y0 + R_TILE[2].y1) / 2 };
	handle(&touch);
	assert(toggled == 1 && !open_);
	scr = SC_SET; make_rows(); assert(nrows == 2 && rows[0] == ROW_VOL && rows[1] == ROW_BRI);
	int previous = nsounds; snd_on = 0; play(SND_MOVE); assert(nsounds == previous);
	char slot[32] = "bad"; slot_path(0, slot, sizeof slot); assert(!slot[0]);
	puts("Shared DS menu: renderer parity, sounds, navigation, touch, options and premultiplied overlay passed");
	return 0;
}
