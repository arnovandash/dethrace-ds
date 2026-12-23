# Dethrace-DS (Full real dethrace + BRender-v1.3.2 on BlocksDS)
#
#   make docker   compile inside skylyrac/blocksds:slim-latest
#   make size     print arm-none-eabi-size of build/dethrace-full.elf
#   make clean

BLOCKSDS            ?= /opt/wonderful/thirdparty/blocksds/core
WONDERFUL_TOOLCHAIN ?= /opt/wonderful
ARM_NONE_EABI_PATH  ?= $(WONDERFUL_TOOLCHAIN)/toolchain/gcc-arm-none-eabi/bin/
DOCKER              ?= docker
DOCKER_IMAGE        ?= skylyrac/blocksds:slim-latest

NAME    := dethrace-full
ROM     := $(NAME).nds
BUILD   := build
ELF     := $(BUILD)/$(NAME).elf
MAP     := $(BUILD)/$(NAME).map
OBJDIR  := $(BUILD)/obj

CC      := $(ARM_NONE_EABI_PATH)arm-none-eabi-gcc
SIZE    := $(ARM_NONE_EABI_PATH)arm-none-eabi-size
NDSTOOL := $(BLOCKSDS)/tools/ndstool/ndstool
SPECS   := $(BLOCKSDS)/sys/crts/ds_arm9.specs
ARM7ELF := $(BLOCKSDS)/sys/arm7/main_core/arm7_maxmod.elf
LIBNDS  := $(BLOCKSDS)/libs/libnds

ROOT    := ..
BR      := $(ROOT)/lib/BRender-v1.3.2
F3D     ?= /frietje3d

BR_STD_SRCS  := $(wildcard $(BR)/core/std/*.c)
BR_FW_SRCS   := $(filter-out $(BR)/core/fw/foo.c $(BR)/core/fw/brbhook.c,$(wildcard $(BR)/core/fw/*.c))
BR_FMT_SRCS  := $(wildcard $(BR)/core/fmt/*.c)
BR_MATH_SRCS := $(wildcard $(BR)/core/math/*.c)
BR_PM_SRCS   := $(wildcard $(BR)/core/pixelmap/*.c)
BR_V1DB_SRCS := $(filter-out $(BR)/core/v1db/horizon.c $(BR)/core/v1db/ot_trav.c $(BR)/core/v1db/query.c $(BR)/core/v1db/prepmesh.c,$(wildcard $(BR)/core/v1db/*.c))
BR_NULL_SRCS := $(wildcard $(BR)/core/nulldev/*.c)
BR_HOST_SRCS := $(filter-out $(BR)/core/host/ports.c,$(wildcard $(BR)/core/host/*.c))
BR_VFB_SRCS  := $(wildcard $(BR)/drivers/virtual_fb/*.c)

INIH_SRCS    := $(ROOT)/lib/inih/ini.c
S3_SRCS      := $(wildcard $(ROOT)/src/S3/*.c)
HARNESS_SRCS := \
	$(ROOT)/src/harness/harness.c \
	$(ROOT)/src/harness/harness_trace.c \
	$(ROOT)/src/harness/platforms/nds.c \
	$(ROOT)/src/harness/os/nds.c

DR_SRCS := \
	$(wildcard $(ROOT)/src/DETHRACE/common/*.c) \
	$(ROOT)/src/DETHRACE/pc-all/allsys.c \
	$(ROOT)/src/DETHRACE/main.c

PORT_SRCS := smackw32_null.c net_null.c host_null.c nds_race_state.c nds_menu_buffers.c nds_menu_view.c nds_audio.c prepmesh.c f3d_brender.c

F3D_SRCS := \
	$(F3D)/src/core/fx32.c \
	$(F3D)/src/core/f3d_space.c \
	$(F3D)/src/core/f3d_frustum.c \
	$(F3D)/src/core/f3d_vram_alloc.c \
	$(F3D)/src/core/camera.c \
	$(F3D)/src/core/arena.c \
	$(F3D)/src/backend/nds_gx/nds_gx.c

SRCS := \
	$(BR_STD_SRCS) $(BR_FW_SRCS) $(BR_FMT_SRCS) $(BR_MATH_SRCS) \
	$(BR_PM_SRCS) $(BR_V1DB_SRCS) $(BR_NULL_SRCS) $(BR_HOST_SRCS) \
	$(BR_VFB_SRCS) \
	$(INIH_SRCS) $(S3_SRCS) $(HARNESS_SRCS) $(DR_SRCS) $(PORT_SRCS)

OBJS := $(patsubst $(ROOT)/%.c,$(OBJDIR)/%.o,$(filter $(ROOT)/%,$(SRCS))) \
        $(patsubst %.c,$(OBJDIR)/port/%.o,$(filter-out $(ROOT)/%,$(SRCS))) \
        $(patsubst $(F3D)/%.c,$(OBJDIR)/f3d/%.o,$(F3D_SRCS))
DEPS := $(OBJS:.o=.d)

BR_INCLUDES := \
	-I$(BR)/core/inc \
	-I$(BR)/core/fw/include \
	-I$(BR)/core/fw/ddi \
	-I$(BR)/core/host/include \
	-I$(BR)/core/host/ddi \
	-I$(BR)/core/math \
	-I$(BR)/core/math/include \
	-I$(BR)/core/pixelmap/include \
	-I$(BR)/core/pixelmap/ddi \
	-I$(BR)/core/v1db \
	-I$(BR)/core/v1db/include \
	-I$(BR)/core/fmt/include \
	-I$(BR)/core/std/include

INCLUDES := \
	-I. \
	-I$(ROOT)/src/harness \
	-I$(ROOT)/src/harness/include \
	-I$(ROOT)/src/DETHRACE \
	-I$(ROOT)/src/DETHRACE/common \
	-I$(ROOT)/src/DETHRACE/pd \
	-I$(ROOT)/src/S3/include \
	-I$(ROOT)/src/smackw32/include \
	-I$(ROOT)/lib/inih \
	$(BR_INCLUDES) \
	-I$(LIBNDS)/include

F3D_INCLUDES := \
	-I$(F3D)/src/core \
	-I$(F3D)/src/backend \
	-I$(F3D)/src/backend/nds_gx \
	-I$(F3D)/build/gen

DEFINES := \
	-D__NDS__ -D__BLOCKSDS__ -DARM9 -DF3D_TARGET_NDS \
	-DBASED_FIXED=0 -DBASED_FLOAT=1 -DPARANOID=1 -DPARTS=0xffff \
	-DBR_ENDIAN_LITTLE=1 -DBR_ENDIAN_BIG=0 \
	-DINSIDE_DETHRACE -DDETHRACE_FIX_BUGS -DDETHRACE_PLATFORM_NDS

ARCH   := -mthumb -mcpu=arm946e-s+nofp
CFLAGS := -Os -std=gnu11 -w -fpermissive $(EXTRA) \
          $(ARCH) $(DEFINES) $(INCLUDES) \
          -ffunction-sections -fdata-sections -specs=$(SPECS)

comma := ,
LDFLAGS := $(ARCH) -L$(LIBNDS)/lib -Wl,-Map,$(MAP) -Wl,--gc-sections \
           -Wl,--wrap=BrZbBegin \
           -Wl,--wrap=BrZbSceneRenderBegin \
           -Wl,--wrap=BrZbSceneRenderContinue \
           -Wl,--wrap=BrZbSceneRenderAdd \
           -Wl,--wrap=BrZbSceneRenderEnd \
           -Wl,--wrap=BrZbSceneRender \
           -Wl,--wrap=BrZbModelRender \
           -Wl,--wrap=DoInterfaceScreen \
           -Wl,--wrap=BrFileRead \
           $(if $(EXTRA),-Wl$(comma)--wrap=BrResAllocate) \
           -Wl,--start-group -lnds9 -lm -lc -Wl,--end-group -specs=$(SPECS)

.PHONY: all docker size clean

all: $(ROM)

$(OBJDIR)/lib/BRender-v1.3.2/core/fw/%.o: CFLAGS += -D__BR_V1DB__=0

$(OBJDIR)/f3d/%.o: CFLAGS := $(F3D_INCLUDES) $(CFLAGS)
$(OBJDIR)/src/harness/platforms/nds.o: CFLAGS := $(F3D_INCLUDES) $(CFLAGS)
# Hot code as ARM instead of Thumb: drawing, BRender's matrices, the screen copy.
$(OBJDIR)/port/f3d_brender.o: CFLAGS += -marm -O2
$(OBJDIR)/lib/BRender-v1.3.2/core/math/%.o: CFLAGS += -marm -O2
$(OBJDIR)/src/harness/platforms/nds.o: CFLAGS += -marm -O2
$(OBJDIR)/port/f3d_brender.o: CFLAGS += -I$(F3D)/src/core -I$(F3D)/src/backend -I$(F3D)/src/backend/nds_gx

$(OBJDIR)/f3d/%.o: $(F3D)/%.c
	@echo "  CC      $<"
	@mkdir -p $(@D)
	@$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

$(OBJDIR)/port/%.o: %.c
	@echo "  CC      $<"
	@mkdir -p $(@D)
	@$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

$(OBJDIR)/%.o: $(ROOT)/%.c
	@echo "  CC      $<"
	@mkdir -p $(@D)
	@$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

# The compiler's own float routines (the game's physics is all floats), moved to fast memory.
FLOAT_OBJ := $(OBJDIR)/float_itcm.o
$(FLOAT_OBJ): Makefile
	@mkdir -p $(OBJDIR)/float && cd $(OBJDIR)/float && $(CC:%gcc=%ar) x $$($(CC) $(ARCH) -print-libgcc-file-name) _arm_addsubsf3.o _arm_muldivsf3.o _arm_cmpsf2.o _arm_fixsfsi.o
	@cd $(OBJDIR)/float && for o in _arm_*.o; do $(CC:%gcc=%objcopy) --rename-section .text=.itcm.text $$o; done
	@$(CC:%gcc=%ld) -r -o $@ $(OBJDIR)/float/_arm_*.o
OBJS += $(FLOAT_OBJ)

$(ELF): $(OBJS) $(FLOAT_OBJ)
	@echo "  LD      $@"
	@$(CC) -o $@ $(OBJS) $(LDFLAGS)

$(ROM): $(ELF)
	@echo "  NDSTOOL $@"
	@$(NDSTOOL) -c $@ -7 $(ARM7ELF) -9 $(ELF) -b $(BLOCKSDS)/sys/icon.gif \
		"Dethrace-DS;Real Carmageddon Engine;Atlas Labs"

size: $(ELF)
	@$(SIZE) $(ELF)

docker:
	$(DOCKER) run --rm -v "$(abspath $(CURDIR)/..)":/work -v "$(abspath $(CURDIR)/../../Frietje3D)":/frietje3d -w /work/nds_port $(DOCKER_IMAGE) sh -c "make -j8 EXTRA='$(EXTRA)' && make size"

clean:
	rm -rf $(BUILD) $(ROM)

-include $(DEPS)
