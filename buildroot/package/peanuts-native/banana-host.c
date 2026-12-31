// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "ipc.h"
#include "peanuts.h"
#include "android/input_android.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan.h>
#include <xf86drmMode.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>

static pn_ui* ui;
static pthread_t thread;
static int started;
static atomic_int ending;
static VkSurfaceTransformFlagBitsKHR panel_transform;
static SDL_AudioStream* menu_sound;
extern int banana_menu_audio_lock(void);
extern void banana_menu_audio_unlock(void);
extern int nxhost_fps(float* out, int n);

/* Called with the AAudio lock held, including before physical-device recovery resets SDL. */
void banana_menu_audio_reset(void)
{
	if (menu_sound) SDL_DestroyAudioStream(menu_sound);
	menu_sound = NULL;
}

static void menu_audio(void)
{
	uint32_t read = pn_load(&ui->sound_read), write = pn_load(&ui->sound_write);
	if (write - read > PN_SOUND_QUEUE)
	{ fprintf(stderr, "[RED] [banana] invalid menu-sound queue\n"); pn_store(&ui->sound_error, 1); return; }
	while (read != write)
	{
		uint32_t id = ui->sound_queue[read % PN_SOUND_QUEUE];
		if (id >= PN_SOUND_COUNT || !pn_load(&ui->sound_ready[id]) || !ui->sound_frames[id] ||
			ui->sound_frames[id] > PN_SOUND_FRAMES)
		{ fprintf(stderr, "[RED] [banana] invalid menu-sound clip\n"); pn_store(&ui->sound_error, 1); }
		else
		{
			int ok = banana_menu_audio_lock();
			if (ok && !SDL_WasInit(SDL_INIT_AUDIO)) ok = SDL_InitSubSystem(SDL_INIT_AUDIO);
			if (ok && !menu_sound)
			{
				SDL_AudioSpec spec = { SDL_AUDIO_S16, 2, 48000 };
				menu_sound = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
				ok = menu_sound != NULL;
			}
			if (ok) ok = SDL_ClearAudioStream(menu_sound) &&
				SDL_PutAudioStreamData(menu_sound, ui->sound_pcm[id], ui->sound_frames[id] * 4) &&
				SDL_ResumeAudioStreamDevice(menu_sound);
			if (!ok)
			{
				fprintf(stderr, "[RED] [banana] menu sound: %s\n", SDL_GetError());
				pn_store(&ui->sound_error, 1);
				if (menu_sound) SDL_DestroyAudioStream(menu_sound);
				menu_sound = NULL;
			}
			banana_menu_audio_unlock();
		}
		pn_store(&ui->sound_read, ++read);
	}
}

VkSurfaceTransformFlagBitsKHR banana_vk_rotation(void) { return panel_transform; }

static int panel_rotation(int fd, uint32_t connector)
{
	panel_transform = 0;
	drmModeObjectProperties* properties = drmModeObjectGetProperties(fd, connector, DRM_MODE_OBJECT_CONNECTOR);
	if (!properties) { perror("[RED] [banana] reading top-panel properties"); return -1; }
	for (uint32_t i = 0; i < properties->count_props; ++i)
	{
		drmModePropertyRes* property = drmModeGetProperty(fd, properties->props[i]);
		if (!property) { drmModeFreeObjectProperties(properties); perror("[RED] [banana] reading panel property"); return -1; }
		if (!strcmp(property->name, "panel orientation"))
		{
			switch (properties->prop_values[i])
			{
			case 0: panel_transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR; break;
			case 1: panel_transform = VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR; break;
			case 2: panel_transform = VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR; break;
			case 3: panel_transform = VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR; break;
			}
		}
		drmModeFreeProperty(property);
	}
	drmModeFreeObjectProperties(properties);
	if (!panel_transform) { fprintf(stderr, "[RED] [banana] top-panel orientation is missing or invalid\n"); return -1; }
	fprintf(stderr, "[banana] top-panel image transform %#x from DRM orientation\n", panel_transform);
	return 0;
}

/* The runtime only logs a save it could not write, and the player would go on believing it was kept. */
void front_save_failed(int err)
{
	fprintf(stderr, "[RED] [banana] the game's save was not written: %s\n", strerror(err));
	if (ui) __atomic_add_fetch(&ui->save_failures, 1, __ATOMIC_RELEASE);
}

static void delay(int ms)
{
	struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000 };
	while (nanosleep(&t, &t) < 0 && errno == EINTR && !atomic_load(&ending)) {}
}

static void* companion_thread(void* unused)
{
	(void)unused;
	uint32_t touch = 0;
	uint32_t menu_request = 0;
	int visible = 0, refused = 0;
	while (!atomic_load(&ending))
	{
		uint32_t request = pn_load(&ui->menu_request);
		if (request != menu_request)
		{
			nxhost_lifecycle(pn_load(&ui->menu_open) ? 4 : 5);
			menu_request = request;
			pn_store(&ui->menu_response, request);
		}
		menu_audio();
		float fps = 0;
		nxhost_fps(&fps, 1);
		pn_store(&ui->fps10, (uint32_t)(fps * 10 + 0.5f));
		int state = nxhost_peanuts_rt_state();
		pn_store(&ui->state, refused ? 3 : (uint32_t)state);
		if (state == 1 && !refused && !pn_load(&ui->menu_open) && pn_load(&ui->companion_enabled))
		{
			if (!visible)
			{
				nxhost_peanuts_panel((int)ui->width, (int)ui->height);
				nxhost_peanuts_present(1); visible = 1;
			}
			uint32_t next = pn_load(&ui->touch_sequence);
			if (next != touch)
			{
				nxhost_peanuts_touch(0, (float)ui->touch_x, (float)ui->touch_y, ui->touch_down);
				touch = next;
			}
			int w = 0, h = 0;
			nxhost_peanuts_frame_size(&w, &h);
			if (w > PN_FRAME_WIDTH || h > PN_FRAME_HEIGHT || w < 0 || h < 0)
			{
				fprintf(stderr, "[RED] [banana] companion frame is outside the UI bounds: %dx%d\n", w, h);
				/* Only the companion stops: this thread also answers the menu's pause, so it must live on. */
				refused = 1; continue;
			}
			if (w > 0 && h > 0)
			{
				uint32_t sequence = pn_load(&ui->frame_sequence);
				pn_store(&ui->frame_sequence, sequence + 1);
				if (nxhost_peanuts_frame(ui->pixels, w, h))
				{
					ui->frame_width = (uint32_t)w; ui->frame_height = (uint32_t)h;
					pn_store(&ui->frame_sequence, sequence + 2);
				}
				else pn_store(&ui->frame_sequence, sequence);
			}
		}
		else if (visible) { nxhost_peanuts_present(0); visible = 0; }
		delay(pn_load(&ui->menu_open) ? 8 : state == 1 ? 33 : 50);
	}
	if (visible) nxhost_peanuts_present(0);
	banana_menu_audio_lock(); banana_menu_audio_reset(); banana_menu_audio_unlock();
	return NULL;
}

void banana_ui_start(void)
{
	const char* e = getenv("PEANUTS_UI_FD");
	if (!e) return;
	char* end;
	long fd = strtol(e, &end, 10);
	struct stat st;
	if (*end || fd < 3 || fstat((int)fd, &st) || st.st_size != (off_t)sizeof(pn_ui))
	{ fprintf(stderr, "[RED] [banana] invalid UI shared descriptor\n"); exit(3); }
	ui = mmap(NULL, sizeof(pn_ui), PROT_READ | PROT_WRITE, MAP_SHARED, (int)fd, 0);
	if (ui == MAP_FAILED) { ui = NULL; perror("[RED] [banana] mapping UI"); exit(3); }
	if (ui->version != PN_UI_VERSION || ui->width != 960 || ui->height != 720)
	{ fprintf(stderr, "[RED] [banana] unsupported UI protocol or panel size\n"); exit(3); }
	int err = pthread_create(&thread, NULL, companion_thread, NULL);
	if (err) { fprintf(stderr, "[RED] [banana] companion thread: %s\n", strerror(err)); exit(3); }
	started = 1;
}

int banana_ui_capturing(void) { return ui && pn_load(&ui->capture); }

int banana_text_input(void* context, const char* title, const char* sub, const char* guide,
	const char* initial, int maximum, int minimum, char* out, int capacity)
{
	(void)context; (void)sub;
	if (!ui || !out || capacity < 1)
	{ fprintf(stderr, "[RED] [banana] no native keyboard UI\n"); return 0; }
	if (strlen(title) >= sizeof ui->keyboard_title || strlen(guide) >= sizeof ui->keyboard_guide ||
		strlen(initial) >= sizeof ui->keyboard_initial || minimum < 0 || maximum < 0)
	{ fprintf(stderr, "[RED] [banana] keyboard request exceeds the UI bounds\n"); return 0; }
	strcpy(ui->keyboard_title, title); strcpy(ui->keyboard_guide, guide); strcpy(ui->keyboard_initial, initial);
	ui->keyboard_min = (uint32_t)minimum;
	ui->keyboard_max = maximum ? (uint32_t)maximum : PN_TEXT_BYTES - 1;
	uint32_t request = pn_load(&ui->keyboard_request) + 1;
	pn_store(&ui->capture, 1); pn_store(&ui->keyboard_request, request);
	while (!atomic_load(&ending) && pn_load(&ui->keyboard_response) != request) delay(20);
	if (atomic_load(&ending) || !ui->keyboard_accepted) return 0;
	size_t n = strnlen(ui->keyboard_text, sizeof ui->keyboard_text);
	if (n >= sizeof ui->keyboard_text || n >= (size_t)capacity)
	{ fprintf(stderr, "[RED] [banana] keyboard response exceeds the host buffer\n"); return 0; }
	memcpy(out, ui->keyboard_text, n + 1);
	return 1;
}

int banana_vk_acquire(SDL_Window* window, VkInstance instance)
{
	(void)window;
	const char* lease = getenv("BANANA_DRM_LEASE_FD");
	char* end = NULL;
	errno = 0;
	long value = lease ? strtol(lease, &end, 10) : -1;
	if (!lease || end == lease || *end || errno || value < 3 || value > INT_MAX)
	{ fprintf(stderr, "[RED] [banana] invalid top-screen lease descriptor\n"); return -1; }
	int fd = (int)value;
	PFN_vkGetInstanceProcAddr get = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
	if (!get) { fprintf(stderr, "[RED] [banana] SDL has no Vulkan entry point\n"); return -1; }
	PFN_vkEnumeratePhysicalDevices devices = (PFN_vkEnumeratePhysicalDevices)get(instance, "vkEnumeratePhysicalDevices");
	PFN_vkGetDrmDisplayEXT get_display = (PFN_vkGetDrmDisplayEXT)get(instance, "vkGetDrmDisplayEXT");
	PFN_vkAcquireDrmDisplayEXT acquire = (PFN_vkAcquireDrmDisplayEXT)get(instance, "vkAcquireDrmDisplayEXT");
	if (!devices || !get_display || !acquire) { fprintf(stderr, "[RED] [banana] Vulkan has no DRM acquisition functions\n"); return -1; }
	drmModeRes* resources = drmModeGetResources(fd);
	if (!resources || resources->count_connectors != 1)
	{ fprintf(stderr, "[RED] [banana] the game needs a lease of exactly the top connector\n"); drmModeFreeResources(resources); return -1; }
	uint32_t connector = resources->connectors[0]; drmModeFreeResources(resources);
	if (panel_rotation(fd, connector)) return -1;
	uint32_t count = 0;
	VkResult r = devices(instance, &count, NULL);
	if (r != VK_SUCCESS || count != 1) { fprintf(stderr, "[RED] [banana] Vulkan GPU enumeration: %d, count=%u\n", r, count); return -1; }
	VkPhysicalDevice gpu;
	r = devices(instance, &count, &gpu);
	VkDisplayKHR display = VK_NULL_HANDLE;
	if (r == VK_SUCCESS) r = get_display(gpu, fd, connector, &display);
	if (r == VK_SUCCESS) r = acquire(gpu, fd, display);
	if (r != VK_SUCCESS) { fprintf(stderr, "[RED] [banana] acquiring the top display: %d\n", r); return -1; }
	fprintf(stderr, "[banana] Vulkan acquired the top connector %u through the app's lease\n", connector);
	return 0;
}

__attribute__((destructor)) static void banana_ui_stop(void)
{
	atomic_store(&ending, 1);
	if (started) pthread_join(thread, NULL);
	if (ui) munmap(ui, sizeof(pn_ui));
}
