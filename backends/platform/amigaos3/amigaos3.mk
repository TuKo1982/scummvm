# AmigaOS 3.x (68040/68060/68080) distribution

.PHONY: amigaos3dist

AMIGAOS3_DIR := scummvm-$(VERSION)-amigaos3

amigaos3dist: $(EXECUTABLE)
	$(RM_REC) $(AMIGAOS3_DIR)
	$(MKDIR) $(AMIGAOS3_DIR)
	$(CP) $(EXECUTABLE) $(AMIGAOS3_DIR)/ScummVM
	$(STRIP) $(AMIGAOS3_DIR)/ScummVM
	$(MKDIR) $(AMIGAOS3_DIR)/data $(AMIGAOS3_DIR)/themes $(AMIGAOS3_DIR)/saves $(AMIGAOS3_DIR)/doc
	$(CP) $(DIST_FILES_ENGINEDATA) $(DIST_FILES_ENGINEDATA_BIG) $(AMIGAOS3_DIR)/data
	$(CP) $(DIST_FILES_THEMES) $(AMIGAOS3_DIR)/themes
	$(CP) $(DIST_FILES_DOCS) $(AMIGAOS3_DIR)/doc

# a.out gas exports the absolute symbols of the .S files (.set/.struct
# constants): keep only the C-visible ones (leading underscore) global
AMIGAOS3_LOCALIZE_ASM = $(subst g++,objcopy,$(CXX)) -w --keep-global-symbol='_*'
