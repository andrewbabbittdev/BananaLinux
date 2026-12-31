################################################################################
#
# peanuts-native: what upstream's Android app carries (the host, the preparation tools, Python and the profiles) in
# the image; a game's build kit is downloaded when it is first prepared (kits.tsv, prepare.py). Buildroot downloads
# and checks everything here and patches Peanuts (the *.patch files); build-host.sh, build-runtime.sh and
# build-translator.sh build it, offline, with Clang, Python and CMake of the build's own.
#
################################################################################

PEANUTS_NATIVE_VERSION = cd676cc6d68df43675f784ad2942ad8f6ce42a57
PEANUTS_NATIVE_SITE = $(call github,igawa6,peanuts-native,$(PEANUTS_NATIVE_VERSION))
PEANUTS_NATIVE_LICENSE = GPL-3.0-or-later
PEANUTS_NATIVE_LICENSE_FILES = LICENSE NOTICE

# (the name after a GitHub archive's ref is the file name it is saved under)
PEANUTS_NATIVE_SPIRV_TOOLS = b707790a898e44038547df54580022fc1cf89c3d
PEANUTS_NATIVE_SPIRV_HEADERS = 29981f65241605e08b0ede4cfeb999fe3b723c6a
PEANUTS_NATIVE_EXTRA_DOWNLOADS = \
	https://www.libsdl.org/release/SDL3-3.4.10.tar.gz \
	https://github.com/KhronosGroup/Vulkan-Headers/archive/v1.4.359/vulkan-headers-1.4.359.tar.gz \
	https://github.com/KhronosGroup/Vulkan-Loader/archive/v1.4.359/vulkan-loader-1.4.359.tar.gz \
	https://github.com/KhronosGroup/SPIRV-Tools/archive/$(PEANUTS_NATIVE_SPIRV_TOOLS)/spirv-tools-$(PEANUTS_NATIVE_SPIRV_TOOLS).tar.gz \
	https://github.com/KhronosGroup/SPIRV-Headers/archive/$(PEANUTS_NATIVE_SPIRV_HEADERS)/spirv-headers-$(PEANUTS_NATIVE_SPIRV_HEADERS).tar.gz \
	https://ffmpeg.org/releases/ffmpeg-8.1.4.tar.xz \
	https://www.python.org/ftp/python/3.14.7/Python-3.14.7.tar.xz \
	https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.zst \
	https://files.pythonhosted.org/packages/45/d9/dbeadb9fcd461e608ce79b1cb647fed6baa812fa6e1c68b0ba5ef81291af/capstone-5.0.9-py3-none-manylinux_2_17_aarch64.manylinux2014_aarch64.whl \
	https://files.pythonhosted.org/packages/67/79/a4e91872ab60f5e89bfad3e996ea7dc74a30f27253faf95865771225ccba/lz4-4.4.5-cp314-cp314-manylinux2014_aarch64.manylinux_2_17_aarch64.manylinux_2_28_aarch64.whl \
	https://builds.dotnet.microsoft.com/dotnet/Sdk/10.0.404/dotnet-sdk-10.0.404-linux-x64.tar.gz

# The shader translator's NuGet packages, so that .NET restores them from the download folder and not the network.
# A new Peanuts version may want others: the build then names the missing one.
PEANUTS_NATIVE_NUGET = \
	gommon@2.8.1.2 humanizer.core@3.0.10 humanizer@3.0.10 microsoft.aspnetcore.app.runtime.linux-arm64@10.0.15 \
	microsoft.dotnet.ilcompiler@10.0.15 microsoft.io.recyclablememorystream@3.0.1 \
	microsoft.net.illink.tasks@10.0.15 microsoft.netcore.app.runtime.nativeaot.linux-arm64@10.0.15 \
	msgpack.cli@1.0.1 runtime.linux-arm64.microsoft.dotnet.ilcompiler@10.0.15 \
	runtime.linux-x64.microsoft.dotnet.ilcompiler@10.0.15 system.codedom@4.4.0 \
	$(addsuffix @3.0.10,$(addprefix humanizer.core.,\
	af ar az bg bn ca cs da de el es fa fi fil fr he hr hu hy id is it ja ko ku lb lt lv ms mt nb nl pl pt-br pt \
	ro ru sk sl sr-latn sr sv th tr uk uz-cyrl-uz uz-latn-uz vi zh-cn zh-hans zh-hant))
peanuts-native-nupkg = https://api.nuget.org/v3-flatcontainer/$(1)/$(2)/$(1).$(2).nupkg
PEANUTS_NATIVE_EXTRA_DOWNLOADS += $(foreach p,$(PEANUTS_NATIVE_NUGET),\
	$(call peanuts-native-nupkg,$(word 1,$(subst @, ,$(p))),$(word 2,$(subst @, ,$(p)))))

PEANUTS_NATIVE_DEPENDENCIES = banana-ui bananads freetype libdrm alsa-lib zlib mesa3d-freedreno \
	host-clang host-lld host-ninja host-pkgconf host-python3 host-zstd $(BR2_CMAKE_HOST_DEPENDENCY)

PEANUTS_NATIVE_OUT = $(@D)/banana-out
PEANUTS_NATIVE_ENV = PATH=$(BR_PATH) \
	BANANA_SDK="$(HOST_DIR)" \
	PN_SOURCE="$(@D)" \
	PN_OUT="$(PEANUTS_NATIVE_OUT)" \
	PN_DOWNLOADS="$(PEANUTS_NATIVE_DL_DIR)" \
	PN_CLANG="$(PEANUTS_NATIVE_OUT)/clang" \
	PN_CMAKE="$(BR2_CMAKE)" \
	PN_JOBS=$(PARALLEL_JOBS) \
	PN_MENU_SOURCE="$(BANANADS_DIR)/bananads/src"

# Clang as it comes: Buildroot's wrapper adds target flags of its own, and toolchain.cmake names them all
define PEANUTS_NATIVE_CONFIGURE_CMDS
	mkdir -p $(PEANUTS_NATIVE_OUT)/clang
	ln -sf $(HOST_DIR)/bin/clang.br_real $(PEANUTS_NATIVE_OUT)/clang/clang
	ln -sf $(HOST_DIR)/bin/clang.br_real $(PEANUTS_NATIVE_OUT)/clang/clang++
endef

define PEANUTS_NATIVE_BUILD_CMDS
	$(PEANUTS_NATIVE_ENV) bash $(PEANUTS_NATIVE_PKGDIR)/build-host.sh
	$(PEANUTS_NATIVE_ENV) bash $(PEANUTS_NATIVE_PKGDIR)/build-runtime.sh
endef

define PEANUTS_NATIVE_INSTALL_TARGET_CMDS
	mkdir -p $(TARGET_DIR)/usr/share/peanuts-native
	cp -a $(PEANUTS_NATIVE_OUT)/app/. $(TARGET_DIR)/usr/share/peanuts-native/
	$(INSTALL) -m 0644 $(PEANUTS_NATIVE_PKGDIR)/NOTICE \
		$(TARGET_DIR)/usr/share/peanuts-native/licenses/banana-port.txt
	$(INSTALL) -D -m 0755 $(PEANUTS_NATIVE_PKGDIR)/run-peanuts \
		$(TARGET_DIR)/usr/libexec/banana/run-peanuts
endef

$(eval $(generic-package))
