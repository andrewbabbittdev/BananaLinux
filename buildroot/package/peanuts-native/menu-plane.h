// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "kms.h"
#include <drm_fourcc.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <stdexcept>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

class MenuPlane
{
	int fd = -1, front = 0, width = 0, height = 0, rotation = 0;
	uint32_t plane = 0, crtc = 0;
	bool visible = false;
	struct Buffer { uint32_t handle = 0, fb = 0, pitch = 0; uint64_t size = 0; uint8_t* map = nullptr; } buffers[2];

	static uint32_t property(int device, uint32_t object, const char* name, uint64_t* value = nullptr, const char* enumeration = nullptr)
	{
		uint32_t id = 0;
		auto props = drmModeObjectGetProperties(device, object, DRM_MODE_OBJECT_PLANE);
		if (!props) throw std::runtime_error("Reading menu-plane properties.");
		for (uint32_t i = 0; i < props->count_props; ++i)
		{
			auto p = drmModeGetProperty(device, props->props[i]);
			if (!p) { drmModeFreeObjectProperties(props); throw std::runtime_error("Reading menu-plane property."); }
			if (!strcmp(p->name, name))
			{
				id = p->prop_id;
				if (value) *value = props->prop_values[i];
				if (enumeration)
				{
					id = 0;
					for (int j = 0; j < p->count_enums; ++j)
						if (!strcmp(p->enums[j].name, enumeration)) { id = p->prop_id; if (value) *value = p->enums[j].value; break; }
				}
			}
			drmModeFreeProperty(p);
			if (id) break;
		}
		drmModeFreeObjectProperties(props);
		return id;
	}

	void make(Buffer& b)
	{
		drm_mode_create_dumb create{}; create.width = width; create.height = height; create.bpp = 32;
		if (drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &create)) throw std::runtime_error("Allocating menu overlay.");
		b.handle = create.handle; b.pitch = create.pitch; b.size = create.size;
		uint32_t handles[4] = { b.handle }, pitches[4] = { b.pitch }, offsets[4] = {};
		if (drmModeAddFB2(fd, width, height, DRM_FORMAT_ARGB8888, handles, pitches, offsets, &b.fb, 0))
			throw std::runtime_error("Creating ARGB menu framebuffer.");
		drm_mode_map_dumb map{}; map.handle = b.handle;
		if (drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &map)) throw std::runtime_error("Mapping menu overlay.");
		void* memory = mmap(nullptr, b.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, map.offset);
		if (memory == MAP_FAILED) throw std::runtime_error("Mapping menu overlay memory.");
		b.map = static_cast<uint8_t*>(memory);
	}

public:
	MenuPlane() = default;
	MenuPlane(const MenuPlane&) = delete;
	MenuPlane& operator=(const MenuPlane&) = delete;
	~MenuPlane()
	{
		if (visible && drmModeSetPlane(fd, plane, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0))
			perror("Peanuts: hiding menu overlay at exit");
		for (auto& b : buffers)
		{
			if (b.map) munmap(b.map, b.size);
			if (b.fb) drmModeRmFB(fd, b.fb);
			if (b.handle) { drm_mode_destroy_dumb d{}; d.handle = b.handle; drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &d); }
		}
	}

	int lease(banana::Display& display)
	{
		int old = display.lease(0);
		if (old < 0) throw std::runtime_error("Leasing the game's top screen.");
		drmSetClientCap(old, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
		auto resources = drmModeGetResources(old);
		auto planes = drmModeGetPlaneResources(old);
		uint32_t objects[3] = {}, primary = 0;
		uint64_t primaryDepth = 0;
		if (resources && resources->count_connectors == 1 && resources->count_crtcs == 1)
		{ objects[0] = resources->connectors[0]; objects[1] = resources->crtcs[0]; }
		if (planes) for (uint32_t i = 0; i < planes->count_planes; ++i)
		{
			uint64_t type = 0;
			if (property(old, planes->planes[i], "type", &type) && type == DRM_PLANE_TYPE_PRIMARY)
			{ primary = planes->planes[i]; property(old, primary, "zpos", &primaryDepth); }
		}
		drmModeFreePlaneResources(planes); drmModeFreeResources(resources);
		close(old);
		if (!objects[0] || !objects[1] || !primary) throw std::runtime_error("Finding the top-screen primary plane.");
		objects[2] = primary;
		uint32_t lessee = 0;
		int game = drmModeCreateLease(display.pollFd(), objects, 3, 0, &lessee);
		if (game < 0) throw std::runtime_error("Creating the primary-only game lease.");
		if (fd >= 0) return game;
		fd = display.pollFd(); crtc = objects[1];
		auto transform = display.touchTransform(0);
		width = transform.nativeWidth; height = transform.nativeHeight; rotation = transform.rotation;
		resources = drmModeGetResources(fd); planes = drmModeGetPlaneResources(fd);
		int index = -1;
		if (resources) for (int i = 0; i < resources->count_crtcs; ++i) if (resources->crtcs[i] == crtc) index = i;
		if (planes && index >= 0) for (uint32_t i = 0; i < planes->count_planes && !plane; ++i)
		{
			auto p = drmModeGetPlane(fd, planes->planes[i]);
			if (!p) continue;
			uint64_t type = 0;
			bool argb = false;
			for (uint32_t j = 0; j < p->count_formats; ++j) if (p->formats[j] == DRM_FORMAT_ARGB8888) argb = true;
			if (!p->crtc_id && (p->possible_crtcs & (1u << index)) && argb &&
				property(fd, p->plane_id, "type", &type) && type == DRM_PLANE_TYPE_OVERLAY) plane = p->plane_id;
			drmModeFreePlane(p);
		}
		drmModeFreePlaneResources(planes); drmModeFreeResources(resources);
		if (!plane) { close(game); throw std::runtime_error("No free ARGB top-screen overlay plane."); }
		uint64_t blend = 0;
		uint32_t id = property(fd, plane, "pixel blend mode", &blend, "Pre-multiplied");
		if (!id || drmModeObjectSetProperty(fd, plane, DRM_MODE_OBJECT_PLANE, id, blend))
		{ close(game); throw std::runtime_error("Setting premultiplied menu blending."); }
		id = property(fd, plane, "zpos");
		if (!id || drmModeObjectSetProperty(fd, plane, DRM_MODE_OBJECT_PLANE, id, primaryDepth + 1))
		{ close(game); throw std::runtime_error("Placing the menu above the game's primary plane."); }
		make(buffers[0]); make(buffers[1]);
		return game;
	}

	void hide()
	{
		if (visible && drmModeSetPlane(fd, plane, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0))
			throw std::runtime_error("Hiding the top-screen menu overlay.");
		visible = false;
	}

	void show(const uint32_t* pixels, int w, int h)
	{
		Buffer& b = buffers[front ^ 1];
		int uprightW = rotation == 90 || rotation == 270 ? height : width;
		int uprightH = rotation == 90 || rotation == 270 ? width : height;
		if (w > uprightW || h != uprightH) throw std::runtime_error("Invalid top-menu canvas size.");
		int offset = (uprightW - w) / 2;
		for (int y = 0; y < height; ++y)
		{
			auto row = reinterpret_cast<uint32_t*>(b.map + static_cast<size_t>(y) * b.pitch);
			for (int x = 0; x < width; ++x)
			{
				int u = x, v = y;
				if (rotation == 90) { u = y; v = width - 1 - x; }
				else if (rotation == 270) { u = height - 1 - y; v = x; }
				else if (rotation == 180) { u = width - 1 - x; v = height - 1 - y; }
				row[x] = u >= offset && u < offset + w ? pixels[static_cast<size_t>(v) * w + u - offset] : 0xaa000000;
			}
		}
		if (drmModeSetPlane(fd, plane, crtc, b.fb, 0, 0, 0, width, height, 0, 0, width << 16, height << 16))
			throw std::runtime_error("Presenting the top-screen menu overlay: " + std::string(strerror(errno)));
		front ^= 1; visible = true;
	}
};
