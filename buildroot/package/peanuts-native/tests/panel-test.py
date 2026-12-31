#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest


class PanelTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.directory.cleanup)
        root = Path(cls.directory.name)
        native = Path(__file__).resolve().parents[1].joinpath("banana-host.c").read_text()
        function = re.search(r"^static int panel_rotation\(.*?^}", native, re.MULTILINE | re.DOTALL)
        if function is None:
            raise AssertionError("The native panel query is missing.")
        source = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
typedef unsigned VkSurfaceTransformFlagBitsKHR;
#define VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR 1
#define VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR 2
#define VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR 4
#define VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR 8
#define DRM_MODE_OBJECT_CONNECTOR 0
typedef struct { uint32_t count_props; uint32_t* props; uint64_t* prop_values; } drmModeObjectProperties;
typedef struct { char name[32]; } drmModePropertyRes;
static uint32_t ids[] = {77};
static uint64_t values[1];
static drmModeObjectProperties properties = {1, ids, values};
static drmModePropertyRes property;
static int objects_freed, properties_freed, failure;
static VkSurfaceTransformFlagBitsKHR panel_transform;
static drmModeObjectProperties* drmModeObjectGetProperties(int fd, uint32_t connector, uint32_t type) {
    (void)fd; (void)connector; (void)type;
    errno = EIO;
    return failure == 1 ? NULL : &properties;
}
static drmModePropertyRes* drmModeGetProperty(int fd, uint32_t id) {
    (void)fd; (void)id;
    errno = EIO;
    return failure == 2 ? NULL : &property;
}
static void drmModeFreeObjectProperties(drmModeObjectProperties* p) { (void)p; ++objects_freed; }
static void drmModeFreeProperty(drmModePropertyRes* p) { (void)p; ++properties_freed; }
'''
        source += function.group() + r'''
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    strcpy(property.name, "panel orientation");
    if (!strcmp(argv[1], "valid")) {
        const unsigned expected[] = {1, 4, 8, 2};
        for (unsigned i = 0; i < 4; ++i) {
            values[0] = i; objects_freed = properties_freed = 0;
            if (panel_rotation(3, 36) || panel_transform != expected[i] ||
                objects_freed != 1 || properties_freed != 1) return 1;
        }
    } else if (!strcmp(argv[1], "invalid")) {
        values[0] = 3;
        if (panel_rotation(3, 36)) return 1;
        values[0] = 4; objects_freed = properties_freed = 0;
        if (!panel_rotation(3, 36) || panel_transform || objects_freed != 1 || properties_freed != 1) return 1;
        values[0] = 3; strcpy(property.name, "another property");
        if (!panel_rotation(3, 36) || panel_transform) return 1;
    } else if (!strcmp(argv[1], "errors")) {
        failure = 1;
        if (!panel_rotation(3, 36) || objects_freed || properties_freed) return 1;
        failure = 2;
        if (!panel_rotation(3, 36) || objects_freed != 1 || properties_freed) return 1;
    } else return 2;
    return 0;
}
'''
        path = root / "panel.c"
        path.write_text(source)
        cls.binary = root / "panel"
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                        str(path), "-o", str(cls.binary)], check=True)

    def test_mount_orientation_selects_the_image_turn_and_releases_handles(self):
        subprocess.run([str(self.binary), "valid"], check=True, capture_output=True)

    def test_missing_or_invalid_orientation_does_not_reuse_an_old_turn(self):
        subprocess.run([str(self.binary), "invalid"], check=True, capture_output=True)

    def test_property_query_errors_release_acquired_handles(self):
        subprocess.run([str(self.binary), "errors"], check=True, capture_output=True)


if __name__ == "__main__":
    unittest.main()
