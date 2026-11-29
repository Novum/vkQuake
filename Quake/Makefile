# GNU Makefile for vkQuake unix x86_64 targets.
# You need the SDL3 (or SDL2, see USE_SDL3) library fully installed.
# "make DEBUG=1" to build a debug client.
# "make USE_SDL3=0" to build against SDL2 instead of SDL3.
# "make SDL_CONFIG=/path/to/sdl2-config" for unusual SDL2 installations.
# "make DO_USERDIRS=1" to enable user directories support
# "make VULKAN_SDK=/path/to/sdk" if it is not already in path

# Enable/Disable user directories support
DO_USERDIRS = 0

### Enable/Disable codecs for streaming music support
USE_CODEC_WAVE = 1
USE_CODEC_FLAC = 0
USE_CODEC_MP3 = 1
USE_CODEC_VORBIS = 1
USE_CODEC_OPUS = 0
# either xmp or mikmod (or modplug)
USE_CODEC_MIKMOD = 0
USE_CODEC_XMP = 0
USE_CODEC_MODPLUG = 0
USE_CODEC_UMX = 0

# which library to use for mp3 decoding: mad or mpg123
MP3LIB = mpg123
# which library to use for ogg decoding: vorbis or tremor
VORBISLIB = vorbis

# ---------------------------
# build variables
# ---------------------------
CPUFLAGS =
LDFLAGS ?=
DFLAGS ?=
CFLAGS ?=

ifeq ($(DO_USERDIRS),1)
CFLAGS += -DDO_USERDIRS=1
endif

# ---------------------------
# objects
# ---------------------------
SYSOBJ_NET := net/bsd.o net/udp.o
SYSOBJ_SYS := platform/linux.o platform/sys_sdl.o platform/sys_sdl_unix.o
DEFAULT_TARGET := vkquake
BINTOC_EXE = ../Shaders/bintoc

# ---------------------------
# common
# ---------------------------
include common.make

# ---------------------------
# libraries
# ---------------------------
ifeq ($(USE_SDL3),1)
SDL_CFLAGS := $(shell pkg-config --cflags sdl3)
SDL_LIBS := $(shell pkg-config --libs sdl3)
else
SDL_CONFIG ?= sdl2-config
SDL_CFLAGS := $(shell $(SDL_CONFIG) --cflags)
SDL_LIBS := $(shell $(SDL_CONFIG) --libs)
endif

ifneq ($(VULKAN_SDK),)
LDFLAGS += -L$(VULKAN_SDK)/lib
CFLAGS += -I$(VULKAN_SDK)/include
endif

ifeq ($(USE_CODEC_OPUS),1)
# opus and opusfile put their *.h under <includedir>/opus,
# but they include the headers without the opus directory
# prefix and rely on pkg-config. ewww...
CFLAGS += $(shell pkg-config --cflags opusfile)
CODECLIBS += $(shell pkg-config --libs opusfile)
endif

COMMON_LIBS:= -lm -lpthread $(shell pkg-config --libs libcurl)
CFLAGS += $(shell pkg-config --cflags libcurl)

ifneq ($(HOST_OS),darwin)
COMMON_LIBS+= -lvulkan
CFLAGS+= -DLINUX
CFLAGS+= -D_GNU_SOURCE
else
ifeq ($(shell test -d /opt/homebrew && echo true),true)
COMMON_LIBS+= -L/opt/homebrew/lib
CFLAGS+= -I/opt/homebrew/include
endif
COMMON_LIBS+= -lMoltenVK
ifeq ($(USE_SDL3),1)
COMMON_LIBS+= -framework Foundation -framework GameController
endif
endif

LIBS := $(COMMON_LIBS) $(CODECLIBS)

# ---------------------------
# targets / rules
# ---------------------------
all: $(BINTOC_EXE) .WAIT $(DEFAULT_TARGET)

vkquake: $(SHADER_OBJS) $(OBJS)
	$(LINKER) $(SHADER_OBJS) $(OBJS) $(LDFLAGS) $(LIBS) $(SDL_LIBS) -o $@

#Never strip, we want stack traces	
#	$(call DO_STRIP,$@)

release: vkquake
debug:
	$(error Use "make DEBUG=1")

clean:
	make -C ../Misc/vq_pak clean
	$(RM) $(OBJS) $(OBJS:.o=.d) *.o *.d $(DEFAULT_TARGET) \
	../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/*.c \
	../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/*.spv \
	../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/*.d

prefix ?= /usr
exec_prefix ?= $(prefix)
bindir ?= $(exec_prefix)/games
sbindir ?= $(exec_prefix)/sbin
INSTALL ?= install
INSTALL_PROGRAM ?= $(INSTALL)
INSTALL_DATA ?= ${INSTALL} -m 644
install: vkquake
	$(INSTALL_PROGRAM) $(CURDIR)/vkquake $(DESTDIR)$(bindir)/vkquake
