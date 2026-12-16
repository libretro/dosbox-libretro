LOCAL_PATH := $(call my-dir)

CORE_DIR := $(LOCAL_PATH)/../..
platform := android
include $(LOCAL_PATH)/../Makefile.common

include $(CLEAR_VARS)
LOCAL_MODULE    := retro
LOCAL_SRC_FILES := $(SOURCES_CXX) $(SOURCES_C) $(CORE_DIR)/libretro/stubs.cpp
LOCAL_CFLAGS    := -D__LIBRETRO__ -DHAVE_CONFIG_H -DRESDIR=\"\" -DPNG_ARM_NEON_OPT=0 -DZ_HAVE_UNISTD_H $(INCFLAGS) -w
# 64-bit file offsets on 32-bit Android need API 24 (opusfile asks for them)
ifneq ($(filter armeabi-v7a x86,$(TARGET_ARCH_ABI)),)
LOCAL_CFLAGS    += -D_FILE_OFFSET_BITS=32
endif
GIT_VERSION := $(shell git -C $(LOCAL_PATH) rev-parse --short=7 HEAD 2>/dev/null)
ifneq ($(GIT_VERSION),)
LOCAL_CFLAGS    += -DGIT_VERSION=\"$(GIT_VERSION)\"
endif
LOCAL_CPPFLAGS  := -std=gnu++14
LOCAL_CPP_FEATURES := exceptions rtti
LOCAL_LDFLAGS   := -Wl,-version-script=$(LOCAL_PATH)/../link.T
LOCAL_LDLIBS    := -llog
LOCAL_ARM_MODE  := arm
include $(BUILD_SHARED_LIBRARY)
