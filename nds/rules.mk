# Build rules for the Nintendo DS(i) port, included by the main Makefile

NDS_ROM     := $(BUILD_DIR)/$(TARGET).nds
NDS_ARM9    := $(BUILD_DIR)/arm9.elf
NDS_ARM7    := $(BUILD_DIR)/arm7.elf
NDS_ROMDATA := $(BUILD_DIR)/romdata.elf
NDS_NITROFS := $(BUILD_DIR)/nitrofs

nds: $(NDS_ROM)

#==============================================================================#
# ROM data: everything the N64 game loads through DMA                          #
#==============================================================================#

COURSE_NAMES := $(notdir $(COURSE_DIRS))

NDS_SEGMENT_ELFS := $(foreach dir,$(COURSE_DIRS),$(BUILD_DIR)/$(dir)/course_data.elf) \
  $(BUILD_DIR)/assets/code/startup_logo/startup_logo.elf   \
  $(BUILD_DIR)/assets/code/ceremony_data/ceremony_data.elf \
  $(BUILD_DIR)/assets/code/common_data/common_data.elf

KARTS := luigi mario yoshi peach wario toad donkeykong bowser

NDS_ROMDATA_OBJS := \
  $(BUILD_DIR)/assets/code/common_data/common_data.mio0.o     \
  $(BUILD_DIR)/assets/code/ceremony_data/ceremony_data.mio0.o \
  $(BUILD_DIR)/assets/code/startup_logo/startup_logo.mio0.o   \
  $(foreach kart,$(KARTS),$(BUILD_DIR)/data/karts/$(kart)_kart.o) \
  $(BUILD_DIR)/courses/staff_ghost_data.o     \
  $(BUILD_DIR)/data/other_textures.o          \
  $(BUILD_DIR)/data/course_player_selection.o \
  $(BUILD_DIR)/data/texture_data_2.o          \
  $(BUILD_DIR)/data/texture_tkmk00.o          \
  $(BUILD_DIR)/data/sound_data/audiobanks.o   \
  $(BUILD_DIR)/data/sound_data/audiotables.o  \
  $(BUILD_DIR)/data/sound_data/sequences.o    \
  $(BUILD_DIR)/data/sound_data/instrument_sets.o \
  $(foreach dir,$(COURSE_DIRS),$(BUILD_DIR)/$(dir)/course_data.mio0.o $(BUILD_DIR)/$(dir)/course_offsets.o $(BUILD_DIR)/$(dir)/course_geography.mio0.o)

# ARM gas doesn't take '#' as a comment in the middle of a line
$(BUILD_DIR)/data/%.o: data/%.s $(MIO0_FILES) $(RAW_TEXTURE_FILES)
	$(call print,Assembling:,$<,$@)
	$(V)sed 's/#.*//' $< | $(AS) $(ASFLAGS) -o $@ -

$(BUILD_DIR)/data/course_player_selection.o: $(COURSE_PREVIEW_PNG:%.png=%.mio0)

# Samples are converted to the ADPCM format of the DS sound hardware
NDS_AUDIO_BINS := $(BUILD_DIR)/data/sound_data/audiobanks.bin $(BUILD_DIR)/data/sound_data/audiotables.bin
$(NDS_AUDIO_BINS) &: $(BIN_DIR)/audiobanks.us.bin $(BIN_DIR)/audiotables.bin $(TOOLS_DIR)/nds_audio
	$(call print,Converting audio:,$<,$@)
	$(V)$(TOOLS_DIR)/nds_audio $(BIN_DIR)/audiobanks.us.bin $(BIN_DIR)/audiotables.bin $(NDS_AUDIO_BINS)

$(BUILD_DIR)/data/sound_data/%.o: data/sound_data/%.s $(NDS_AUDIO_BINS)
	$(call print,Assembling:,$<,$@)
	$(V)sed -e 's/#.*//' -e 's|"bin/\(audio[a-z]*\)[^"]*"|"$(BUILD_DIR)/data/sound_data/\1.bin"|' $< | $(AS) $(ASFLAGS) -o $@ -

# Data that is linked at the address of an N64 segment
NDS_DATA_OBJS := $(foreach dir,$(COURSE_DIRS),$(foreach f,course_data course_displaylists.inc course_vertices.inc course_offsets course_textures.linkonly,$(BUILD_DIR)/$(dir)/$(f).o)) \
  $(BUILD_DIR)/assets/code/startup_logo/startup_logo.o   \
  $(BUILD_DIR)/assets/code/ceremony_data/ceremony_data.o \
  $(BUILD_DIR)/assets/code/common_data/common_data.o     \
  $(BUILD_DIR)/courses/staff_ghost_data.o $(BUILD_DIR)/src/buffers/trig_tables.o
$(NDS_DATA_OBJS): NDS_EXTRA := $(NDS_DATA_FLAGS)
$(BUILD_DIR)/romdata.ld: nds/romdata.ld
	$(call print,Preprocessing linker script:,$<,$@)
	$(V)$(CPP) $(CPPFLAGS) -x c -DBUILD_DIR=$(BUILD_DIR) -o $@ $<

$(NDS_ROMDATA): $(BUILD_DIR)/romdata.ld $(NDS_ROMDATA_OBJS) $(NDS_SEGMENT_ELFS)
	$(call print,Linking ROM data:,$<,$@)
	$(V)$(LD) -T $< --no-check-sections --no-warn-rwx-segments -e 0 -Map $(BUILD_DIR)/romdata.map $(foreach elf,$(NDS_SEGMENT_ELFS),-R $(elf)) -o $@

$(NDS_NITROFS)/romdata.bin: $(NDS_ROMDATA)
	$(V)mkdir -p $(@D)
	$(V)$(OBJCOPY) -O binary $< $@

#==============================================================================#
# ARM9: the game                                                               #
#==============================================================================#

# These replace hardware access and are reimplemented in src/nds
NDS_EXCLUDE := src/crash_screen.c src/buffers/trig_tables_bss.c

NDS_OS_FILES := $(addprefix src/os/,guOrthoF.c guRotateF.c guScaleF.c guPerspectiveF.c guLookAtF.c \
                guTranslateF.c guMtxF2L.c guMtxCatF.c guNormalize.c guMtxCatL.c)

NDS_GAME_FILES := $(filter-out $(EUC_JP_FILES) $(NDS_EXCLUDE) %.inc.c,$(wildcard src/*.c src/data/*.c src/buffers/*.c src/audio/*.c)) \
  courses/courseTable.c assets/code/data_800E45C0/data_800E45C0.c assets/code/data_800E8700/data_800E8700.c \
  $(wildcard src/nds/*.c)

NDS_RACING_FILES := $(wildcard src/racing/*.c)
NDS_ENDING_FILES := $(filter-out $(EUC_JP_FILES),$(wildcard src/ending/*.c))

NDS_ARM9_OBJS := \
  $(NDS_GAME_FILES:%.c=$(BUILD_DIR)/%.o) $(NDS_OS_FILES:%.c=$(BUILD_DIR)/%.o) \
  $(NDS_RACING_FILES:%.c=$(BUILD_DIR)/%.seg.o) $(NDS_ENDING_FILES:%.c=$(BUILD_DIR)/%.seg.o) \
  $(EUC_JP_FILES:%.c=$(BUILD_DIR)/%.jp.o)

$(EUC_JP_FILES:%.c=$(BUILD_DIR)/%.jp.o): CC := $(CROSS)gcc

$(BUILD_DIR)/src/data/data_segment2.o $(BUILD_DIR)/src/data/textures.o: NDS_EXTRA := $(NDS_DATA_FLAGS)

DEP_FILES := $(patsubst %.o,%.d,$(NDS_ARM9_OBJS:.seg.o=.o) $(NDS_DATA_OBJS))

# The N64 game reloads its overlays to reset their variables, so keep those in sections of their own
$(BUILD_DIR)/src/racing/%.seg.o: $(BUILD_DIR)/src/racing/%.o
	$(V)$(OBJCOPY) --rename-section .data=racing_data --set-section-flags .bss=alloc,load,contents,data --rename-section .bss=racing_bss,alloc,load,contents,data $< $@

$(BUILD_DIR)/src/ending/%.seg.o: $(BUILD_DIR)/src/ending/%.o
	$(V)$(OBJCOPY) --rename-section .data=ending_data --set-section-flags .bss=alloc,load,contents,data --rename-section .bss=ending_bss,alloc,load,contents,data $< $@

# src/nds is written against libnds rather than libultra
$(BUILD_DIR)/src/nds/%.o: NDS_WARNINGS := -Wall
$(BUILD_DIR)/src/nds/%.o: NDS_INCLUDES += -isystem $(BLOCKSDS)/libs/libnds/include

# The game uses floats everywhere, so put the routines for those in the fastest memory. Some are
# replaced by src/nds/nds_float.c
NDS_SOFTFLOAT_DIR := $(BUILD_DIR)/softfloat
NDS_SOFTFLOAT := $(NDS_SOFTFLOAT_DIR)/softfloat.o
NDS_SOFTFLOAT_MEMBERS := _arm_addsubsf3.o _arm_muldivsf3.o _arm_cmpsf2.o _arm_fixsfsi.o _divsi3.o

$(NDS_SOFTFLOAT): nds/rules.mk
	$(call print,Extracting float routines:,libgcc,$@)
	$(V)mkdir -p $(NDS_SOFTFLOAT_DIR)
	$(V)cd $(NDS_SOFTFLOAT_DIR) && $(CROSS)ar x $$($(CC) $(NDS_ARCH) -print-libgcc-file-name) $(NDS_SOFTFLOAT_MEMBERS)
	$(V)$(LD) -r -o $(NDS_SOFTFLOAT_DIR)/combined.o $(addprefix $(NDS_SOFTFLOAT_DIR)/,$(NDS_SOFTFLOAT_MEMBERS))
	$(V)$(OBJCOPY) --weaken --rename-section .text=.itcm $(NDS_SOFTFLOAT_DIR)/combined.o $@

$(NDS_ARM9): $(NDS_SOFTFLOAT) $(NDS_ARM9_OBJS) $(NDS_ROMDATA) $(NDS_SEGMENT_ELFS)
	$(call print,Linking ARM9 binary:,$(BUILD_DIR),$@)
	$(V)$(CC) $(NDS_ARCH) -specs=$(BLOCKSDS)/sys/crts/dsi_arm9.specs -o $@ $(NDS_ARM9_OBJS) $(NDS_SOFTFLOAT) \
	  -Wl,-Map,$(BUILD_DIR)/arm9.map -Wl,--no-check-sections -Wl,-T,nds/symbols.ld \
	  $(foreach elf,$(NDS_ROMDATA) $(NDS_SEGMENT_ELFS),-Wl,-R,$(elf)) \
	  -L$(BLOCKSDS)/libs/libnds/lib -Wl,--start-group -lnds9 -lc -lm -Wl,--end-group

#==============================================================================#
# ARM7: input and sound                                                        #
#==============================================================================#

NDS_ARM7_OBJS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(wildcard src/nds/arm7/*.c))

$(BUILD_DIR)/src/nds/arm7/%.o: src/nds/arm7/%.c
	$(call print,Compiling:,$<,$@)
	$(V)mkdir -p $(@D)
	$(V)$(CC) -c -mcpu=arm7tdmi -mthumb -Os -std=gnu11 -Wall -ffunction-sections -DARM7 -Isrc/nds \
	  -isystem $(BLOCKSDS)/libs/libnds/include -specs=$(BLOCKSDS)/sys/crts/ds_arm7.specs -MMD -MP -o $@ $<

DEP_FILES += $(NDS_ARM7_OBJS:.o=.d)

$(NDS_ARM7): $(NDS_ARM7_OBJS)
	$(call print,Linking ARM7 binary:,$(BUILD_DIR),$@)
	$(V)$(CC) -mcpu=arm7tdmi -mthumb -specs=$(BLOCKSDS)/sys/crts/ds_arm7.specs -o $@ $^ \
	  -L$(BLOCKSDS)/libs/libnds/lib -Wl,--start-group -lnds7 -lc -Wl,--end-group

#==============================================================================#
# ROM                                                                          #
#==============================================================================#

$(NDS_ROM): $(NDS_ARM9) $(NDS_ARM7) $(NDS_NITROFS)/romdata.bin
	$(call print,Building ROM:,$<,$@)
	$(V)$(NDSTOOL) -c $@ -9 $(NDS_ARM9) -7 $(NDS_ARM7) -d $(NDS_NITROFS) \
	  -b $(BLOCKSDS)/sys/icon.gif "Mario Kart 64;Nintendo DS port"

.PHONY: nds
DUMMY != mkdir -p $(BUILD_DIR)/src/nds/arm7

# The list of functions in ITCM is applied when compiling
$(O_FILES) $(filter $(BUILD_DIR)/src/nds/%,$(NDS_ARM9_OBJS)): nds/itcm.txt
