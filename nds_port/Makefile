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

BR_STD_SRCS  := $(wildcard $(BR)/core/std/*.c)
BR_FW_SRCS   := $(filter-out $(BR)/core/fw/foo.c $(BR)/core/fw/brbhook.c,$(wildcard $(BR)/core/fw/*.c))
BR_FMT_SRCS  := $(wildcard $(BR)/core/fmt/*.c)
BR_MATH_SRCS := $(wildcard $(BR)/core/math/*.c)
BR_PM_SRCS   := $(wildcard $(BR)/core/pixelmap/*.c)
BR_V1DB_SRCS := $(filter-out $(BR)/core/v1db/horizon.c $(BR)/core/v1db/ot_trav.c $(BR)/core/v1db/query.c,$(wildcard $(BR)/core/v1db/*.c))
BR_NULL_SRCS := $(wildcard $(BR)/core/nulldev/*.c)
BR_HOST_SRCS := $(filter-out $(BR)/core/host/ports.c,$(wildcard $(BR)/core/host/*.c))
BR_SOFT_SRCS := $(wildcard $(BR)/drivers/softrend/*.c)
BR_PENT_SRCS := $(addprefix $(BR)/drivers/pentprim/, \
	awtm.c awtmz.c device.c dither.c driver.c frcp.c l_pi.c l_piz.c \
	match.c object.c persp.c perspz.c plib.c p_pi.c p_piz.c pstate.c \
	rcp.c sbuffer.c work.c safediv.c sar16.c decal.c pfpsetup.c fpsetup.c \
	t_pia.c t_piza.c ti8_pip.c t15_pip.c ti8_pizp.c t15_pizp.c ti8_pi.c \
	ti8_piz.c fti8_pip.c fti8pizp.c zb8awtm.c zb8p2unl.c zb8p2lit.c \
	fti8_piz.c zb8.c zb8p2ulb.c zb8p2ltb.c)
BR_VFB_SRCS  := $(wildcard $(BR)/drivers/virtual_fb/*.c)
BR_X86_SRCS  := $(BR)/x86emu/x86emu.c

INIH_SRCS    := $(ROOT)/lib/inih/ini.c
S3_SRCS      := $(wildcard $(ROOT)/src/S3/*.c)
HARNESS_SRCS := \
	$(ROOT)/src/harness/harness.c \
	$(ROOT)/src/harness/harness_trace.c \
	$(ROOT)/src/harness/audio/null.c \
	$(ROOT)/src/harness/platforms/nds.c \
	$(ROOT)/src/harness/os/nds.c

DR_SRCS := \
	$(wildcard $(ROOT)/src/DETHRACE/common/*.c) \
	$(ROOT)/src/DETHRACE/pc-all/allsys.c \
	$(ROOT)/src/DETHRACE/main.c

PORT_SRCS := smackw32_null.c net_null.c host_null.c

SRCS := \
	$(BR_STD_SRCS) $(BR_FW_SRCS) $(BR_FMT_SRCS) $(BR_MATH_SRCS) \
	$(BR_PM_SRCS) $(BR_V1DB_SRCS) $(BR_NULL_SRCS) $(BR_HOST_SRCS) \
	$(BR_SOFT_SRCS) $(BR_PENT_SRCS) $(BR_VFB_SRCS) $(BR_X86_SRCS) \
	$(INIH_SRCS) $(S3_SRCS) $(HARNESS_SRCS) $(DR_SRCS) $(PORT_SRCS)

OBJS := $(patsubst $(ROOT)/%.c,$(OBJDIR)/%.o,$(filter $(ROOT)/%,$(SRCS))) \
        $(patsubst %.c,$(OBJDIR)/port/%.o,$(filter-out $(ROOT)/%,$(SRCS)))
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
	-I$(BR)/core/v1db/include \
	-I$(BR)/core/fmt/include \
	-I$(BR)/core/std/include \
	-I$(BR)/drivers/softrend/ddi \
	-I$(BR)/x86emu/include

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

DEFINES := \
	-D__NDS__ -D__BLOCKSDS__ -DARM9 \
	-DBASED_FIXED=0 -DBASED_FLOAT=1 -DPARANOID=1 -DPARTS=0xffff \
	-DBR_ENDIAN_LITTLE=1 -DBR_ENDIAN_BIG=0 \
	-DINSIDE_DETHRACE -DDETHRACE_FIX_BUGS -DDETHRACE_PLATFORM_NDS

ARCH   := -mthumb -mcpu=arm946e-s+nofp
CFLAGS := -Os -std=gnu11 -w -fpermissive \
          $(ARCH) $(DEFINES) $(INCLUDES) \
          -ffunction-sections -fdata-sections -specs=$(SPECS)

LDFLAGS := $(ARCH) -L$(LIBNDS)/lib -Wl,-Map,$(MAP) -Wl,--gc-sections \
           -Wl,--start-group -lnds9 -lm -lc -Wl,--end-group -specs=$(SPECS)

.PHONY: all docker size clean

all: $(ROM)

$(OBJDIR)/lib/BRender-v1.3.2/core/fw/%.o: CFLAGS += -D__BR_V1DB__=0

$(OBJDIR)/port/%.o: %.c
	@echo "  CC      $<"
	@mkdir -p $(@D)
	@$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

$(OBJDIR)/%.o: $(ROOT)/%.c
	@echo "  CC      $<"
	@mkdir -p $(@D)
	@$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

$(ELF): $(OBJS)
	@echo "  LD      $@"
	@$(CC) -o $@ $(OBJS) $(LDFLAGS)

$(ROM): $(ELF)
	@echo "  NDSTOOL $@"
	@$(NDSTOOL) -c $@ -7 $(ARM7ELF) -9 $(ELF) -b $(BLOCKSDS)/sys/icon.gif \
		"Dethrace-DS;Real Carmageddon Engine;Atlas Labs"

size: $(ELF)
	@$(SIZE) $(ELF)

docker:
	$(DOCKER) run --rm -v "$(abspath $(CURDIR)/..)":/work -w /work/nds_port $(DOCKER_IMAGE) sh -c "make -j8 && make size"

clean:
	rm -rf $(BUILD) $(ROM)

-include $(DEPS)
