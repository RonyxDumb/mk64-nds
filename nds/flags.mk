# Compiler configuration for the Nintendo DS(i) port, included by the main Makefile

NDS_INCLUDES := -Inds/include -Isrc/nds $(foreach i,$(INCLUDE_DIRS),-I$(i))
NDS_DEFINES  := $(C_DEFINES) -DARM9 -D_LANGUAGE_C -DNO_SEGMENTED_MEMORY
NDS_ARCH     := -mcpu=arm946e-s+nofp
NDS_WARNINGS := -w -fpermissive

# The game relies on 32-bit constants, signed chars and type punning. It also reads some tables
# past their end, expecting the variables to be in the order of the source code.
NDS_CFLAGS := $(NDS_ARCH) -O2 -std=gnu11 -fsigned-char -fno-strict-aliasing -fwrapv -ffast-math \
              -fsingle-precision-constant -fno-common -ffunction-sections -fomit-frame-pointer \
              -fno-toplevel-reorder -fno-section-anchors -fno-aggressive-loop-optimizations $(NDS_WARNINGS)

CFLAGS   = $(NDS_CFLAGS) $(NDS_EXTRA) $(NDS_INCLUDES) $(NDS_DEFINES) -MMD -MP -MT $@ -MF $(basename $@).d
ASFLAGS  = -mcpu=arm946e-s -I nds/include -I $(BUILD_DIR) -I . $(foreach d,$(DEFINES),--defsym $(d))
CPPFLAGS = -P -undef -Wno-trigraphs $(C_DEFINES)
CPP      = $(CC) -E

# Dependencies come from the cross compiler
CC_CHECK        := true
CC_CHECK_CFLAGS :=

# Segments are laid out by their address, so nothing may be reordered or moved to another section
NDS_DATA_FLAGS := -fno-toplevel-reorder -fno-zero-initialized-in-bss -fno-section-anchors

# Thumb is smaller but slower, so everything is built as ARM
NDSTOOL := $(BLOCKSDS)/tools/ndstool/ndstool

# The functions of the game that gain the most for their size from being in the instruction TCM.
# It has 32 KB, where the most important parts of src/nds and the float routines are too.
NDS_ITCM_FUNCTIONS := $(shell cat nds/itcm.txt)
