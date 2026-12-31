ROOT := $(abspath ../../..)
OUT ?= $(ROOT)/output/peanuts-native
SDK ?= $(ROOT)/output/rgdds/host
CXX ?= g++
CC ?= gcc
HOST_INCLUDE ?= /usr/include
HOST_LIBS ?= -lfreetype -ldrm
SYSROOT := $(SDK)/aarch64-buildroot-linux-gnu/sysroot
COMMON := $(ROOT)/ui/src/kms.cpp $(ROOT)/ui/src/input.cpp $(ROOT)/ui/src/colors.cpp \
	$(ROOT)/ui/src/soft.cpp $(ROOT)/ui/src/json.cpp $(ROOT)/ui/rnds/RndsRaster.cpp
FLAGS := -std=c++17 -O2 -Wall -Wextra -Wno-unused-function -I$(ROOT)/ui/src
MENU_SOURCE ?= $(if $(PN_MENU_SOURCE),$(PN_MENU_SOURCE),$(ROOT)/output/rgdds/build/bananads-b735f96b3acf8bfaba12004c7a7d53a3e95d5355/bananads/src)
MENU := $(OUT)/ds-menu
FLAGS := -I$(MENU) $(FLAGS)
MENU_OBJS := $(MENU)/menu.o $(MENU)/lang.o $(MENU)/ra.o
# banana-ui as a library (ui-lib.mk): its keyboard, with the kms, input and drawing code Peanuts shares with it
UI_HOST_LIB := $(OUT)/ui-host/libbanana-ui.a
UI_DEVICE_LIB := $(OUT)/ui-device/libbanana-ui.a
ui_lib = $(MAKE) -C $(ROOT)/ui -f Makefile -f $(CURDIR)/ui-lib.mk PN_DIR=$(CURDIR)
HOST_UI_INCLUDE := -I$(HOST_INCLUDE) -I$(HOST_INCLUDE)/freetype2 -I$(HOST_INCLUDE)/libdrm
HOST_UI_LIBS := $(HOST_LIBS) -l:libz.so.1 -lpthread

.PHONY: host device test menu-source ui-host
ui-host:
	$(ui_lib) OBJ_DIR=$(OUT)/ui-host RC_DIR=$(OUT)/ui-host/rc PN_UI_LIB=$(UI_HOST_LIB) ALSA=0 PKG_CONFIG=true \
		CC=$(CC) CXX=$(CXX) CXXFLAGS="-O2 $(HOST_UI_INCLUDE)" $(UI_HOST_LIB)
menu-source:
	sh prepare-menu.sh "$(MENU_SOURCE)" "$(MENU)"
	$(CC) -O2 -fexceptions -Wno-unused-function -I$(MENU) -c $(MENU)/menu.c -o $(MENU)/menu.o
	$(CC) -O2 -I$(MENU) -c $(MENU)/lang.c -o $(MENU)/lang.o
	$(CC) -O2 -Wall -Wextra -I$(MENU) -c menu-ra.c -o $(MENU)/ra.o
host: $(OUT)/peanuts-ui-host

$(OUT)/peanuts-ui-host: menu-source ui-host peanuts-ui.cpp model.h ipc.h keyboard.h menu-plane.h
	mkdir -p $(OUT)
	$(CXX) $(FLAGS) $(HOST_UI_INCLUDE) -o $@ peanuts-ui.cpp $(MENU_OBJS) $(UI_HOST_LIB) $(HOST_UI_LIBS)

device:
	sh prepare-menu.sh "$(MENU_SOURCE)" "$(MENU)"
	$(SDK)/bin/aarch64-none-linux-gnu-gcc -O2 -fexceptions -I$(MENU) -c $(MENU)/menu.c -o $(MENU)/menu-device.o
	$(SDK)/bin/aarch64-none-linux-gnu-gcc -O2 -I$(MENU) -c $(MENU)/lang.c -o $(MENU)/lang-device.o
	$(SDK)/bin/aarch64-none-linux-gnu-gcc -O2 -I$(MENU) -c menu-ra.c -o $(MENU)/ra-device.o
	mkdir -p $(OUT)/app/bin $(OUT)/app/lib $(OUT)/app/fonts $(OUT)/app/sounds $(OUT)/app/licenses
	$(ui_lib) OBJ_DIR=$(OUT)/ui-device RC_DIR=$(OUT)/ui-device/rc PN_UI_LIB=$(UI_DEVICE_LIB) \
		CC=$(SDK)/bin/aarch64-none-linux-gnu-gcc CXX=$(SDK)/bin/aarch64-none-linux-gnu-g++ \
		AR=$(SDK)/bin/aarch64-none-linux-gnu-ar PKG_CONFIG=$(SDK)/bin/pkg-config \
		CXXFLAGS="-O2 -ffunction-sections -fdata-sections" $(UI_DEVICE_LIB)
	$(SDK)/bin/aarch64-none-linux-gnu-g++ $(FLAGS) -I$(SYSROOT)/usr/include/freetype2 -I$(SYSROOT)/usr/include/libdrm \
		-Wl,--gc-sections -o $(OUT)/app/bin/peanuts-ui peanuts-ui.cpp $(MENU)/menu-device.o $(MENU)/lang-device.o \
		$(MENU)/ra-device.o $(UI_DEVICE_LIB) -lfreetype -ldrm -lz -lasound -lpthread
	$(SDK)/bin/aarch64-none-linux-gnu-gcc -O2 -shared -fPIC -o $(OUT)/app/lib/banana-leaseshim.so $(ROOT)/ui/src/leaseshim.c -ldl
	cp $(ROOT)/ui/assets/rnds/fonts/PixelifySans-Regular.ttf $(OUT)/app/fonts/
	cp $(ROOT)/ui/assets/rnds/fonts/PixelifySans-Medium.ttf $(OUT)/app/fonts/
	cp $(ROOT)/ui/assets/rnds/sounds/scroll.wav $(ROOT)/ui/assets/rnds/sounds/select.wav $(ROOT)/ui/assets/rnds/sounds/back.wav $(OUT)/app/sounds/
	cp "$(MENU_SOURCE)/../LICENSE" $(OUT)/app/licenses/bananads.txt
	cp "$(MENU_SOURCE)/../../LICENSE" $(OUT)/app/licenses/superdrastic.txt
	cp prepare.py launch.py $(OUT)/app/

test: menu-source ui-host
	mkdir -p $(OUT)
	$(CXX) $(FLAGS) $(HOST_UI_INCLUDE) -o $(OUT)/keyboard-test tests/keyboard-test.cpp $(UI_HOST_LIB) $(HOST_UI_LIBS)
	$(OUT)/keyboard-test $(ROOT)
	$(CXX) $(FLAGS) -I$(HOST_INCLUDE) -I$(HOST_INCLUDE)/freetype2 -o $(OUT)/model-test tests/model-test.cpp $(ROOT)/ui/rnds/RndsRaster.cpp $(HOST_LIBS) -lpthread
	$(OUT)/model-test
	$(CXX) $(FLAGS) $(HOST_UI_INCLUDE) -o $(OUT)/menu-test tests/menu-test.cpp $(MENU_OBJS) $(UI_HOST_LIB) $(HOST_UI_LIBS)
	$(OUT)/menu-test $(ROOT)/ui/assets/rnds/fonts/PixelifySans-Regular.ttf
	$(CC) -O2 -I$(MENU) -o $(OUT)/ds-menu-test tests/ds-menu-test.c $(MENU)/lang.o $(MENU)/ra.o -lm -lpthread
	$(OUT)/ds-menu-test $(ROOT)/ui/assets/rnds
	python3 -I tests/prepare-test.py
	python3 -I tests/launch-test.py
	python3 -I tests/stage-test.py
	python3 -I tests/panel-test.py
	python3 -I tests/audio-test.py
	python3 -I tests/menu-audio-test.py
