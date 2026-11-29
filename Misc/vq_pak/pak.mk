PAK_MANIFEST := $(PAK_DIR)/vq_pak_contents.txt
PAK_ASSETS := $(addprefix $(PAK_DIR)/,$(shell cat $(PAK_MANIFEST)))

$(BINTOC_EXE): $(PAK_DIR)/../../Shaders/bintoc.c $(QUAKE_DIR)/third_party/miniz.c $(QUAKE_DIR)/third_party/miniz.h
	$(HOST_CC) -std=gnu11 -o $@ $<

$(PAK_DIR)/mkpak: $(PAK_DIR)/mkpak.c
	$(HOST_CC) -std=gnu11 -o $@ $<

$(QUAKE_DIR)/vkquake.pak: $(PAK_DIR)/mkpak $(PAK_MANIFEST) $(PAK_ASSETS)
	$(PAK_DIR)/mkpak $@ $(PAK_DIR) $(PAK_MANIFEST)

$(QUAKE_DIR)/embedded_pak.c: $(QUAKE_DIR)/vkquake.pak $(BINTOC_EXE)
	$(BINTOC_EXE) -c $< vkquake.pak $@
