HOST_OS =$(shell uname|sed -e s/_.*//|tr '[:upper:]' '[:lower:]')

CC = gcc
# HOST_CC is for bintoc which is run on the host OS, not
#         the target OS: cross-compile friendliness.
HOST_CC = gcc
LINKER = $(CC)
STRIP ?= strip
WINDRES ?= windres
GLSLANG = glslangValidator
DEBUG ?= 0
USE_SDL3 ?= 1

ifeq ($(USE_SDL3),1)
CFLAGS += -DUSE_SDL3
endif

CHECK_GCC = $(shell if echo | $(CC) $(1) -Werror -S -o /dev/null -xc - > /dev/null 2>&1; then echo "$(1)"; else echo "$(2)"; fi;)

CFLAGS += -I. -MMD -Wall -Wno-trigraphs -Werror -std=gnu11 -fno-common
ifneq ($(HOST_OS),darwin)
CFLAGS += -D_FILE_OFFSET_BITS=64
endif
CFLAGS += $(CPUFLAGS)
ifneq ($(DEBUG),0)
DFLAGS += -D_DEBUG
CFLAGS += -g
CFLAGS += -fno-omit-frame-pointer
DO_STRIP=
else
DFLAGS += -DNDEBUG
CFLAGS += -O3
CFLAGS += -g
CFLAGS += -fno-omit-frame-pointer
#CFLAGS += $(call CHECK_GCC,-flto=auto,)
CFLAGS += $(call CHECK_GCC,-fweb,)
CFLAGS += $(call CHECK_GCC,-frename-registers,)
#CFLAGS += $(call CHECK_GCC,-fno-asynchronous-unwind-tables,)
CFLAGS += $(call CHECK_GCC,-fno-ident,)
CMD_STRIP=$(STRIP) $(1)
define DO_STRIP
	$(call CMD_STRIP,$(1));
endef
endif

ifeq ($(DEBUG),0)
GLSLANG_FLAGS = -V
GLSLANG_OUT_FOLDER = Release
else
GLSLANG_FLAGS = -g -V
GLSLANG_OUT_FOLDER = Debug
endif

# ---------------------------
# libraries
# ---------------------------
ifneq ($(VORBISLIB),vorbis)
ifneq ($(VORBISLIB),tremor)
$(error Invalid VORBISLIB setting)
endif
endif
ifneq ($(MP3LIB),mpg123)
ifneq ($(MP3LIB),mad)
$(error Invalid MP3LIB setting)
endif
endif
ifeq ($(MP3LIB),mad)
mp3_obj = sound/mp3
lib_mp3dec = -lmad
endif
ifeq ($(MP3LIB),mpg123)
mp3_obj = sound/mpg123
lib_mp3dec = -lmpg123
endif
ifeq ($(VORBISLIB),vorbis)
CPP_VORBISDEC =
LIB_VORBISDEC = -lvorbisfile -lvorbis -logg
endif
ifeq ($(VORBISLIB),tremor)
CPP_VORBISDEC = -DVORBIS_USE_TREMOR
LIB_VORBISDEC = -lvorbisidec -logg
endif

CODECLIBS  :=
ifeq ($(USE_CODEC_WAVE),1)
CFLAGS += -DUSE_CODEC_WAVE
endif
ifeq ($(USE_CODEC_FLAC),1)
CFLAGS += -DUSE_CODEC_FLAC
CODECLIBS += -lFLAC
endif
ifeq ($(USE_CODEC_OPUS),1)
CFLAGS += -DUSE_CODEC_OPUS
endif
ifeq ($(USE_CODEC_VORBIS),1)
CFLAGS += -DUSE_CODEC_VORBIS $(CPP_VORBISDEC)
CODECLIBS += $(LIB_VORBISDEC)
endif
ifeq ($(USE_CODEC_MP3),1)
CFLAGS += -DUSE_CODEC_MP3
CODECLIBS += $(lib_mp3dec)
endif
ifeq ($(USE_CODEC_MIKMOD),1)
CFLAGS += -DUSE_CODEC_MIKMOD
CODECLIBS += -lmikmod
endif
ifeq ($(USE_CODEC_XMP),1)
CFLAGS += -DUSE_CODEC_XMP
CODECLIBS += -lxmp
endif
ifeq ($(USE_CODEC_MODPLUG),1)
CFLAGS += -DUSE_CODEC_MODPLUG
CODECLIBS += -lmodplug
endif
ifeq ($(USE_CODEC_UMX),1)
CFLAGS += -DUSE_CODEC_UMX
endif
CFLAGS += -Ithird_party/mimalloc

# ---------------------------
# objects
# ---------------------------

MUSIC_OBJS:= sound/bgmusic.o \
	sound/codec.o \
	sound/flac.o \
	sound/wave.o \
	sound/vorbis.o \
	sound/opus.o \
	$(mp3_obj).o \
	sound/mp3tag.o \
	sound/mikmod.o \
	sound/modplug.o \
	sound/xmp.o \
	sound/umx.o
COMOBJ_SND := sound/dma.o sound/mix.o sound/memory.o $(MUSIC_OBJS)
SYSOBJ_SND := sound/audio_sdl2.o sound/audio_sdl3.o
SYSOBJ_CDA := sound/cd_sdl.o
SYSOBJ_INPUT := input/sdl.o input/sdl2.o input/sdl3.o
ifeq ($(HOST_OS),darwin)
ifeq ($(USE_SDL3),1)
SYSOBJ_INPUT += input/mac.o
endif
endif
SYSOBJ_MAIN:= platform/main.o

SHADER_OBJS = \
	alias_frag.o \
	alias_oit_frag.o \
	alias_alphatest_frag.o \
	alias_alphatest_oit_frag.o \
	alias_mboit_moment_frag.o \
	alias_alphatest_mboit_moment_frag.o \
	alias_mboit_composite_frag.o \
	alias_alphatest_mboit_composite_frag.o \
	alias_mboit_composite_msaa_frag.o \
	alias_alphatest_mboit_composite_msaa_frag.o \
	md5_mboit_composite_frag.o \
	md5_alphatest_mboit_composite_frag.o \
	md5_mboit_composite_msaa_frag.o \
	md5_alphatest_mboit_composite_msaa_frag.o \
	alias_vert.o \
	md5_vert.o \
	md5_8_vert.o \
	basic_alphatest_frag.o \
	screen_effects_8bit_comp.o \
	screen_effects_10bit_comp.o \
	cs_tex_warp_comp.o \
	indirect_comp.o \
	indirect_clear_comp.o \
	basic_frag.o \
	fte_particles_frag.o \
	fte_particles_msaa_frag.o \
	basic_oit_frag.o \
	basic_mboit_moment_frag.o \
	basic_mboit_composite_frag.o \
	basic_mboit_composite_msaa_frag.o \
	basic_notex_frag.o \
	draw_pic_frag.o \
	draw_pic_alphatest_frag.o \
	draw_pic_xbr_frag.o \
	draw_pic_xbr_alphatest_frag.o \
	draw_pic_xbr_vert.o \
	basic_vert.o \
	sky_layer_frag.o \
	sky_layer_vert.o \
	sky_box_frag.o \
	sky_cube_frag.o \
	sky_cube_vert.o \
	postprocess_frag.o \
	scene_upscale_frag.o \
	ssao_composite_frag.o \
	ssao_composite_debug_frag.o \
	ssao_composite_msaa_debug_frag.o \
	ssao_prepare_comp.o \
	ssao_prepare_msaa_comp.o \
	ssao_evaluate_comp.o \
	ssao_evaluate_fp16_comp.o \
	ssao_mip_comp.o \
	ssao_mip_fp16_comp.o \
	ssao_mip_msaa_comp.o \
	ssao_mip_msaa_fp16_comp.o \
	ssao_filter_comp.o \
	ssao_filter_fp16_comp.o \
	ssao_composite_msaa_frag.o \
	postprocess_vert.o \
	wboit_resolve_frag.o \
	wboit_resolve_msaa_frag.o \
	mboit_resolve_frag.o \
	mboit_resolve_msaa_frag.o \
	world_frag.o \
	world_oit_frag.o \
	world_mboit_moment_frag.o \
	world_mboit_composite_frag.o \
	world_mboit_composite_msaa_frag.o \
	world_vert.o \
	merged_frag.o \
	merged_vert.o \
	showtris_frag.o \
	showtris_vert.o \
	md5_debug_vert.o \
	update_lightmap_8bit_comp.o \
	update_lightmap_8bit_rt_comp.o \
	update_lightmap_10bit_comp.o \
	update_lightmap_10bit_rt_comp.o \
	ray_debug_comp.o \
	mesh_interpolate_comp.o \
	skinning_comp.o \
	skinning_8_comp.o

OBJS := \
	client/chase.o \
	client/client.o \
	client/demo.o \
	client/input.o \
	client/parse.o \
	client/statusbar.o \
	client/temp_entities.o \
	client/view.o \
	content/addons.o \
	content/lists.o \
	content/image.o \
	content/wad.o \
	core/cfgfile.o \
	core/cmd.o \
	core/common.o \
	core/console.o \
	core/crc.o \
	core/cvar.o \
	core/hash_map.o \
	core/json.o \
	core/mathlib.o \
	core/mdfour.o \
	core/mem.o \
	core/strlcat.o \
	core/strlcpy.o \
	core/tasks.o \
	embedded_pak.o \
	host/commands.o \
	host/host.o \
	input/keys.o \
	menu/maps.o \
	menu/menu.o \
	menu/mods.o \
	model/bsp.o \
	model/md3.o \
	model/md5.o \
	model/mdl.o \
	model/model.o \
	model/skin.o \
	model/sprite.o \
	net/datagram.o \
	net/loopback.o \
	net/msg.o \
	net/net.o \
	platform/steam.o \
	quakec/builtins.o \
	quakec/edict.o \
	quakec/exec.o \
	quakec/extensions.o \
	renderer/alias.o \
	renderer/brush.o \
	renderer/draw.o \
	renderer/draw_sprite.o \
	renderer/draw_world.o \
	renderer/efrag.o \
	renderer/fog.o \
	renderer/heap.o \
	renderer/light.o \
	renderer/mesh.o \
	renderer/misc.o \
	renderer/palette.o \
	renderer/particles.o \
	renderer/particles_fte.o \
	renderer/passes.o \
	renderer/pipeline.o \
	renderer/render.o \
	renderer/loading.o \
	renderer/screen.o \
	renderer/screenshot.o \
	renderer/sky.o \
	renderer/ssao.o \
	renderer/staging.o \
	renderer/swapchain.o \
	renderer/targets.o \
	renderer/texmgr.o \
	renderer/video_sdl.o \
	renderer/warp.o \
	server/move.o \
	server/physics.o \
	server/pushers.o \
	server/contacts.o \
	server/pushgrid.o \
	server/server.o \
	server/user.o \
	server/world.o \
	$(SYSOBJ_INPUT) \
	$(COMOBJ_SND) \
	$(SYSOBJ_SND) \
	$(SYSOBJ_CDA) \
	$(SYSOBJ_NET) \
	$(SYSOBJ_SYS) \
	$(SYSOBJ_MAIN)

PAK_DIR := ../Misc/vq_pak
QUAKE_DIR := .
include $(PAK_DIR)/pak.mk

.SECONDARY:
../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/%_frag.spv: ../Shaders/%.frag
	$(GLSLANG) $(GLSLANG_FLAGS) $< -o $@ --depfile ../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/$*_frag.d
%_frag.o: ../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/%_frag.spv $(BINTOC_EXE)
	$(BINTOC_EXE) $< $*_frag_spv ../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/$*_frag.c
	$(CC) $(DFLAGS) -c $(CFLAGS) $(SDL_CFLAGS) -o $@ ../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/$*_frag.c

.SECONDARY:
../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/%_vert.spv: ../Shaders/%.vert
	$(GLSLANG) $(GLSLANG_FLAGS) $< -o $@ --depfile ../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/$*_vert.d
%_vert.o: ../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/%_vert.spv $(BINTOC_EXE)
	$(BINTOC_EXE) $< $*_vert_spv ../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/$*_vert.c
	$(CC) $(DFLAGS) -c $(CFLAGS) $(SDL_CFLAGS) -o $@ ../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/$*_vert.c

.SECONDARY:
%_sops_comp.o: ../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/%_sops_comp.spv $(BINTOC_EXE)
	$(BINTOC_EXE) $< $*_sops_comp_spv ../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/$*_sops_comp.c
	$(CC) $(DFLAGS) -c $(CFLAGS) $(SDL_CFLAGS) -o $@ ../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/$*_sops_comp.c

.SECONDARY:
../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/%_comp.spv: ../Shaders/%.comp
	$(GLSLANG) $(GLSLANG_FLAGS) $< -o $@ --depfile ../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/$*_comp.d

../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/ssao_mip_comp.spv \
../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/ssao_mip_msaa_comp.spv \
../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/ssao_evaluate_fp16_comp.spv \
../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/ssao_filter_fp16_comp.spv \
../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/ssao_mip_fp16_comp.spv \
../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/ssao_mip_msaa_fp16_comp.spv: GLSLANG_FLAGS += --target-env vulkan1.1

%_comp.o: ../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/%_comp.spv $(BINTOC_EXE)
	$(BINTOC_EXE) $< $*_comp_spv ../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/$*_comp.c
	$(CC) $(DFLAGS) -c $(CFLAGS) $(SDL_CFLAGS) -o $@ ../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/$*_comp.c

%.o: %.c
	$(CC) $(DFLAGS) -c $(CFLAGS) $(SDL_CFLAGS) -o $@ $<

ifeq ($(USE_SDL3),1)
%.o: %.m
	$(CC) $(DFLAGS) -c $(CFLAGS) $(SDL_CFLAGS) -fblocks -o $@ $<
endif

# core/mem.c includes mimalloc which has warnings that don't apply to MinGW/GCC
core/mem.o: core/mem.c
	$(CC) $(DFLAGS) -c $(CFLAGS) $(SDL_CFLAGS) -Wno-unused-function -Wno-attributes -o $@ $<

embedded_pak.o:  embedded_pak.c
	$(CC) $(DFLAGS) -c $(CFLAGS) -o $@ $<

sinclude $(OBJS:.o=.d)
# shader sources compiled multiple times with different preprocessor defines
define SHADER_VARIANT
../Shaders/Compiled/$$(GLSLANG_OUT_FOLDER)/$(1).spv: ../Shaders/$(2)
	$$(GLSLANG) $$(GLSLANG_FLAGS) $(3) $$< -o $$@ --depfile ../Shaders/Compiled/$$(GLSLANG_OUT_FOLDER)/$(1).d
endef

$(eval $(call SHADER_VARIANT,basic_oit_frag,basic.frag,-DWBOIT=1))
$(eval $(call SHADER_VARIANT,basic_mboit_moment_frag,basic.frag,-DMBOIT=1))
$(eval $(call SHADER_VARIANT,basic_mboit_composite_frag,basic.frag,-DMBOIT=1 -DMBOIT_COMPOSITE=1))
$(eval $(call SHADER_VARIANT,basic_mboit_composite_msaa_frag,basic.frag,-DMBOIT=1 -DMBOIT_COMPOSITE=1 -DMSAA=1))
$(eval $(call SHADER_VARIANT,world_oit_frag,world.frag,-DWBOIT=1))
$(eval $(call SHADER_VARIANT,world_mboit_moment_frag,world.frag,-DMBOIT=1))
$(eval $(call SHADER_VARIANT,world_mboit_composite_frag,world.frag,-DMBOIT=1 -DMBOIT_COMPOSITE=1))
$(eval $(call SHADER_VARIANT,world_mboit_composite_msaa_frag,world.frag,-DMBOIT=1 -DMBOIT_COMPOSITE=1 -DMSAA=1))
$(eval $(call SHADER_VARIANT,alias_alphatest_frag,alias.frag,-DALIAS_ALPHA_TEST=1))
$(eval $(call SHADER_VARIANT,alias_oit_frag,alias.frag,-DWBOIT=1))
$(eval $(call SHADER_VARIANT,alias_alphatest_oit_frag,alias.frag,-DALIAS_ALPHA_TEST=1 -DWBOIT=1))
$(eval $(call SHADER_VARIANT,alias_mboit_moment_frag,alias.frag,-DMBOIT=1))
$(eval $(call SHADER_VARIANT,alias_alphatest_mboit_moment_frag,alias.frag,-DALIAS_ALPHA_TEST=1 -DMBOIT=1))
$(eval $(call SHADER_VARIANT,alias_mboit_composite_frag,alias.frag,-DMBOIT=1 -DMBOIT_COMPOSITE=1))
$(eval $(call SHADER_VARIANT,alias_alphatest_mboit_composite_frag,alias.frag,-DALIAS_ALPHA_TEST=1 -DMBOIT=1 -DMBOIT_COMPOSITE=1))
$(eval $(call SHADER_VARIANT,alias_mboit_composite_msaa_frag,alias.frag,-DMBOIT=1 -DMBOIT_COMPOSITE=1 -DMSAA=1))
$(eval $(call SHADER_VARIANT,alias_alphatest_mboit_composite_msaa_frag,alias.frag,-DALIAS_ALPHA_TEST=1 -DMBOIT=1 -DMBOIT_COMPOSITE=1 -DMSAA=1))
$(eval $(call SHADER_VARIANT,md5_mboit_composite_frag,alias.frag,-DMBOIT=1 -DMBOIT_COMPOSITE=1 -DMBOIT_INPUT_SET=4))
$(eval $(call SHADER_VARIANT,md5_alphatest_mboit_composite_frag,alias.frag,-DALIAS_ALPHA_TEST=1 -DMBOIT=1 -DMBOIT_COMPOSITE=1 -DMBOIT_INPUT_SET=4))
$(eval $(call SHADER_VARIANT,md5_mboit_composite_msaa_frag,alias.frag,-DMBOIT=1 -DMBOIT_COMPOSITE=1 -DMSAA=1 -DMBOIT_INPUT_SET=4))
$(eval $(call SHADER_VARIANT,md5_alphatest_mboit_composite_msaa_frag,alias.frag,-DALIAS_ALPHA_TEST=1 -DMBOIT=1 -DMBOIT_COMPOSITE=1 -DMSAA=1 -DMBOIT_INPUT_SET=4))
$(eval $(call SHADER_VARIANT,md5_8_vert,md5.vert,-DEIGHT_WEIGHT_SKINNING))
$(eval $(call SHADER_VARIANT,wboit_resolve_msaa_frag,wboit_resolve.frag,-DMSAA=1))
$(eval $(call SHADER_VARIANT,mboit_resolve_msaa_frag,mboit_resolve.frag,-DMSAA=1))
$(eval $(call SHADER_VARIANT,screen_effects_8bit_comp,screen_effects.comp,))
$(eval $(call SHADER_VARIANT,screen_effects_10bit_comp,screen_effects.comp,-DUSE_10BIT=1))
$(eval $(call SHADER_VARIANT,skinning_8_comp,skinning.comp,-DEIGHT_WEIGHT_SKINNING))
$(eval $(call SHADER_VARIANT,update_lightmap_8bit_comp,update_lightmap.comp,))
$(eval $(call SHADER_VARIANT,update_lightmap_8bit_rt_comp,update_lightmap.comp,-DRAY_QUERIES=1))
$(eval $(call SHADER_VARIANT,update_lightmap_10bit_comp,update_lightmap.comp,-DUSE_10BIT=1))
$(eval $(call SHADER_VARIANT,update_lightmap_10bit_rt_comp,update_lightmap.comp,-DUSE_10BIT=1 -DRAY_QUERIES=1))

sinclude $(SHADER_OBJS:%.o=../Shaders/Compiled/$(GLSLANG_OUT_FOLDER)/%.d)

.PHONY:	clean debug release
.DEFAULT_GOAL := $(DEFAULT_TARGET)
