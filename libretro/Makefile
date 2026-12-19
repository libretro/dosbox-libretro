# DOSBox-X libretro core: make -C libretro [platform=...]

CORE_DIR := ..
TARGET_NAME := dosbox

ifeq ($(platform),)
platform = unix
ifneq ($(findstring MINGW,$(shell uname -s)),)
platform = win
else ifneq ($(findstring Darwin,$(shell uname -s)),)
platform = osx
endif
endif

LIBS :=
fpic := -fPIC

ifeq ($(platform), unix)
TARGET := $(TARGET_NAME)_libretro.so
SHARED := -shared -Wl,--version-script=link.T -Wl,--no-undefined
LIBS += -lpthread -lm -ldl
else ifeq ($(platform), osx)
TARGET := $(TARGET_NAME)_libretro.dylib
SHARED := -dynamiclib
# DOSBox-X's macOS code: CoreMIDI/CoreAudio MIDI, keyboard layout, displays
LIBS += -framework CoreFoundation -framework CoreServices -framework CoreGraphics \
        -framework AudioToolbox -framework AudioUnit -framework CoreMIDI -framework Carbon
PLATFORM_DEFINES := -DHAVE_POSIX_MEMALIGN=1
ifeq ($(CROSS_COMPILE),1)
# the buildbot's osx-arm64 job: target and SDK from the environment
TARGET_RULE := -target $(LIBRETRO_APPLE_PLATFORM) -isysroot $(LIBRETRO_APPLE_ISYSROOT)
CFLAGS += $(TARGET_RULE)
CXXFLAGS += $(TARGET_RULE)
LDFLAGS += $(TARGET_RULE)
endif
else ifeq ($(platform), libnx)
# Nintendo Switch (libnx): a static core linked into RetroArch
include $(DEVKITPRO)/libnx/switch_rules
TARGET := $(TARGET_NAME)_libretro_$(platform).a
STATIC_LINKING := 1
fpic := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE -ffunction-sections
PLATFORM_DEFINES := -D__SWITCH__ -DHAVE_LIBNX -I$(CORE_DIR)/libretro/switch/include -I$(LIBNX)/include
SWITCH_CFLAGS := -include unistd.h -Wno-error=incompatible-pointer-types -Wno-error=implicit-function-declaration
else ifeq ($(platform), libounce)
# Nintendo Switch 2 (libounce): a shared object, made into an NRO by elf2nro
include $(DEVKITPRO)/libounce/switch2_cpu.mk
CC := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-gcc
CXX := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-g++
AR := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-ar
TARGET := $(TARGET_NAME)_libretro_$(platform).elf
fpic := $(SWITCH2_CPU) -mtp=soft -fPIC -ftls-model=initial-exec
PLATFORM_DEFINES := -D__SWITCH__ -D__SWITCH2__ -I$(CORE_DIR)/libretro/switch/include -I$(DEVKITPRO)/libounce/include -I$(DEVKITPRO)/portlibs/switch2/include
SWITCH_CFLAGS := -include unistd.h -Wno-error=incompatible-pointer-types -Wno-error=implicit-function-declaration
# switch2vars.sh with OUNCE_SHARED=1 (the buildbot) has the specs in
# LDFLAGS already; given twice, the linker script is an error
SWITCH2_SPECS := $(if $(findstring switch_shared.specs,$(LDFLAGS)),,-specs=$(DEVKITPRO)/libounce/switch_shared.specs)
SHARED := -shared $(SWITCH2_SPECS) -Wl,-soname,$(TARGET_NAME)_libretro_$(platform).nro -Wl,-Bsymbolic -Wl,--version-script=link.T -Wl,-z,nodelete
else ifneq ($(filter ios9 ios-arm64 tvos-arm64,$(platform)),)
# iOS and tvOS (arm64), iOS 9 (armv7): macOS's build with the device SDK
ifeq ($(platform), tvos-arm64)
TARGET := $(TARGET_NAME)_libretro_tvos.dylib
IOSSDK ?= $(shell xcodebuild -version -sdk appletvos Path)
MINVER := -mappletvos-version-min=11.0
else
TARGET := $(TARGET_NAME)_libretro_ios.dylib
IOSSDK ?= $(shell xcodebuild -version -sdk iphoneos Path)
MINVER := -miphoneos-version-min=11.0
endif
IOSARCH := arm64
ifeq ($(platform), ios9)
IOSARCH := armv7
MINVER := -miphoneos-version-min=9.0
endif
CC := cc -arch $(IOSARCH) -isysroot $(IOSSDK) $(MINVER)
CXX := c++ -arch $(IOSARCH) -isysroot $(IOSSDK) $(MINVER)
SHARED := -dynamiclib
LIBS += -framework CoreFoundation -framework AudioToolbox
PLATFORM_DEFINES := -DHAVE_POSIX_MEMALIGN=1 -DIOS
else ifeq ($(platform), vita)
# PlayStation Vita: a static core linked into RetroArch
TARGET := $(TARGET_NAME)_libretro_$(platform).a
CC := arm-vita-eabi-gcc
CXX := arm-vita-eabi-g++
AR := arm-vita-eabi-ar
STATIC_LINKING := 1
fpic := -mthumb -mcpu=cortex-a9 -mfloat-abi=hard -mword-relocations -fno-optimize-sibling-calls
# PATH_MAX: not in its limits.h; ESFMu's ARM assembly does not fit Thumb
PLATFORM_DEFINES := -DVITA -DPATH_MAX=1024 -D_ESFMU_DISABLE_ASM_OPTIMIZATIONS -I$(CORE_DIR)/libretro/switch/include
SWITCH_CFLAGS := -include unistd.h -Wno-error=incompatible-pointer-types -Wno-error=implicit-function-declaration
else ifeq ($(platform), ctr)
# Nintendo 3DS: a static core linked into RetroArch
TARGET := $(TARGET_NAME)_libretro_$(platform).a
CC := $(DEVKITARM)/bin/arm-none-eabi-gcc
CXX := $(DEVKITARM)/bin/arm-none-eabi-g++
AR := $(DEVKITARM)/bin/arm-none-eabi-ar
STATIC_LINKING := 1
fpic := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mword-relocations
# uint32_t as unsigned int, as on the other targets (newlib makes it long)
PLATFORM_DEFINES := -U__INT32_TYPE__ -U__UINT32_TYPE__ -D__INT32_TYPE__=int -D__UINT32_TYPE__="unsigned int" -DARM11 -D_3DS -I$(CORE_DIR)/libretro/switch/include -I$(DEVKITPRO)/libctru/include
SWITCH_CFLAGS := -include unistd.h -Wno-error=incompatible-pointer-types -Wno-error=implicit-function-declaration
else ifeq ($(platform), wiiu)
# Nintendo Wii U: a static core linked into RetroArch (big-endian PowerPC)
TARGET := $(TARGET_NAME)_libretro_$(platform).a
CC := $(DEVKITPPC)/bin/powerpc-eabi-gcc
CXX := $(DEVKITPPC)/bin/powerpc-eabi-g++
AR := $(DEVKITPPC)/bin/powerpc-eabi-ar
STATIC_LINKING := 1
fpic := -mcpu=750 -meabi -mhard-float
PLATFORM_DEFINES := -U__INT32_TYPE__ -U__UINT32_TYPE__ -D__INT32_TYPE__=int -D__UINT32_TYPE__="unsigned int" -DGEKKO -DWIIU -DHW_RVL -DMSB_FIRST -DWORDS_BIGENDIAN=1 -D__POWERPC__ -D__ppc__ -I$(CORE_DIR)/libretro/switch/include \
	$(if $(wildcard $(DEVKITPRO)/wut/include/sys/socket.h),-I$(DEVKITPRO)/wut/include)
SWITCH_CFLAGS := -include unistd.h -Wno-error=incompatible-pointer-types -Wno-error=implicit-function-declaration
else ifeq ($(platform), webos)
# LG webOS: Linux on ARM, the toolchain from the environment
TARGET := $(TARGET_NAME)_libretro.so
SHARED := -shared -Wl,--version-script=link.T -Wl,--no-undefined
LIBS += -lpthread -lm -lrt -ldl
else ifneq ($(findstring win,$(platform)),)
TARGET := $(TARGET_NAME)_libretro.dll
SHARED := -shared -static-libgcc -static-libstdc++ -Wl,--version-script=link.T
fpic :=
LIBS += -lwinmm -lws2_32 -lole32 -lgdi32 -lcomdlg32 -lshlwapi -limm32
# DOSBox-X spells some Windows headers as MSVC does; MinGW's are lowercase
PLATFORM_DEFINES := -I$(CORE_DIR)/libretro/win/include
endif

include Makefile.common

DEFINES := -D__LIBRETRO__ -DHAVE_CONFIG_H -DRESDIR=\"\" $(PLATFORM_DEFINES)
# libpng from vs/ is built without its NEON filter sources
DEFINES += -DPNG_ARM_NEON_OPT=0
# The core's commit, shown with the version in the frontend
GIT_VERSION := $(shell git rev-parse --short=7 HEAD 2>/dev/null)
ifneq ($(GIT_VERSION),)
DEFINES += -DGIT_VERSION=\"$(GIT_VERSION)\"
endif
ifeq ($(findstring win,$(platform)),)
# zlib's gz* functions need unistd.h (clang refuses implicit declarations)
DEFINES += -DZ_HAVE_UNISTD_H
endif
ifeq ($(DEBUG),1)
OPT := -O0 -g
else
OPT := -O2 -DNDEBUG
endif

WARN := -w
CFLAGS += $(fpic) $(OPT) $(DEFINES) $(INCFLAGS) $(WARN) $(SWITCH_CFLAGS)
CXXFLAGS += $(fpic) $(OPT) $(DEFINES) $(INCFLAGS) $(WARN) -std=gnu++14

ifneq ($(filter libnx libounce vita ctr wiiu,$(platform)),)
SOURCES_CXX += $(CORE_DIR)/libretro/switch/switch_stubs.cpp
endif
ifeq ($(findstring win,$(platform)),)
SOURCES_CXX += $(CORE_DIR)/libretro/stubs.cpp
endif
ifneq ($(findstring win,$(platform)),)
SOURCES_CXX += $(CORE_DIR)/libretro/win/win_stubs.cpp \
	$(CORE_DIR)/src/dos/cdrom_ioctl_win32.cpp \
	$(CORE_DIR)/src/dos/cdrom_aspi_win32.cpp
endif
OBJECTS := $(SOURCES_CXX:.cpp=.o) $(SOURCES_C:.c=.o)

all: $(TARGET)

$(TARGET): $(OBJECTS)
ifeq ($(STATIC_LINKING), 1)
	$(AR) rcs $@ $(OBJECTS)
else
	$(CXX) $(fpic) $(SHARED) -o $@ $(OBJECTS) $(LDFLAGS) $(LIBS)
endif

ifeq ($(platform), libounce)
all: $(TARGET_NAME)_libretro_$(platform).nro
$(TARGET_NAME)_libretro_$(platform).nro: $(TARGET)
	$(DEVKITPRO)/tools/bin/elf2nro $< $@
endif

# The osx-x64 buildbot's Apple clang 12 crashes now and then on a large
# file (src/dosbox.cpp, segmentation fault): on Apple platforms a file
# that fails is compiled again at -O1, then -O0
ifneq ($(filter osx ios9 ios-arm64 tvos-arm64,$(platform)),)
%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c -o $@ $< || $(CXX) $(CXXFLAGS) -O1 -c -o $@ $< || $(CXX) $(CXXFLAGS) -O0 -c -o $@ $<
else
%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c -o $@ $<
endif

ifeq ($(platform), ios9)
# libco's Thumb-2 switch uses ELF's .type, unknown to Mach-O: its ARM one
$(CORE_DIR)/libretro/libretro-common/libco/libco.o: CFLAGS += -marm
endif

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJECTS) $(TARGET)

.PHONY: all clean
