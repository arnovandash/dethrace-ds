# Dethrace-DS (Carmageddon on Frietje3D + BlocksDS)
#
#   make bake    run carma_bake.py on host (generates build/assets & build/gen)
#   make         build dethrace-ds.nds (needs BlocksDS)
#   make docker  bake on host, then compile inside skylyrac/blocksds:slim-latest
#   make verify  run melonds-ipc smoke test
#   make clean

BLOCKSDS            ?= /opt/blocksds/core
WONDERFUL_TOOLCHAIN ?= /opt/wonderful
ARM_NONE_EABI_PATH  ?= $(WONDERFUL_TOOLCHAIN)/toolchain/gcc-arm-none-eabi/bin/
DOCKER              ?= docker
DOCKER_IMAGE        ?= skylyrac/blocksds:slim-latest
PYTHON              ?= python3

FRIETJE3D ?= ../../Frietje3D
CARMA_DATA ?= $(HOME)/Games/Carmageddon/data/dethrace/CARMA/DATA

NAME     := dethrace-ds
ROM      := $(NAME).nds
BUILD    := build
ELF      := $(BUILD)/$(NAME).elf
MAP      := $(BUILD)/$(NAME).map
ASSETDIR := $(BUILD)/assets
GENDIR   := $(BUILD)/gen
OBJDIR   := $(BUILD)/obj

CC      := $(ARM_NONE_EABI_PATH)arm-none-eabi-gcc
NDSTOOL := $(BLOCKSDS)/tools/ndstool/ndstool
SPECS   := $(BLOCKSDS)/sys/crts/ds_arm9.specs
ARM7ELF := $(BLOCKSDS)/sys/arm7/main_core/arm7_maxmod.elf
LIBNDS  := $(BLOCKSDS)/libs/libnds

BAKER      := tools/carma_bake.py
BAKE_STAMP := $(BUILD)/.baked

F3D_CORE_SRCS := $(wildcard $(FRIETJE3D)/src/core/*.c)
F3D_GX_SRCS   := $(wildcard $(FRIETJE3D)/src/backend/nds_gx/*.c)
APP_SRCS      := $(wildcard src/*.c)
ASSET_SRCS    := $(ASSETDIR)/carma_assets.c

F3D_CORE_OBJS := $(patsubst $(FRIETJE3D)/src/core/%.c,$(OBJDIR)/f3d_core/%.o,$(F3D_CORE_SRCS))
F3D_GX_OBJS   := $(patsubst $(FRIETJE3D)/src/backend/nds_gx/%.c,$(OBJDIR)/f3d_gx/%.o,$(F3D_GX_SRCS))
APP_OBJS      := $(patsubst src/%.c,$(OBJDIR)/app/%.o,$(APP_SRCS))
ASSET_OBJS    := $(patsubst $(ASSETDIR)/%.c,$(OBJDIR)/assets/%.o,$(ASSET_SRCS))

OBJS := $(F3D_CORE_OBJS) $(F3D_GX_OBJS) $(APP_OBJS) $(ASSET_OBJS)
DEPS := $(OBJS:.o=.d)

INCLUDES := -Isrc -I$(FRIETJE3D)/src/core -I$(FRIETJE3D)/src/backend -I$(GENDIR) -I$(ASSETDIR) -I$(LIBNDS)/include
DEFINES  := -DF3D_TARGET_NDS -D__NDS__ -D__BLOCKSDS__ -DARM9
ARCH     := -mthumb -mcpu=arm946e-s+nofp
CFLAGS   := -O2 -Wall -Wextra $(ARCH) $(DEFINES) $(INCLUDES) \
            -ffunction-sections -fdata-sections -specs=$(SPECS)
STD_CORE     := -std=c11
STD_PLATFORM := -std=gnu11
LDFLAGS  := $(ARCH) -L$(LIBNDS)/lib -Wl,-Map,$(MAP) -Wl,--gc-sections \
            -Wl,--start-group -lnds9 -lc -Wl,--end-group -specs=$(SPECS)

.PHONY: all bake docker verify clean check-toolchain

all: $(ROM)

check-toolchain:
	@missing=0; \
	for p in "$(CC)" "$(NDSTOOL)" "$(SPECS)" "$(ARM7ELF)" "$(LIBNDS)/lib/libnds9.a"; do \
		if [ ! -e "$$p" ]; then echo "missing: $$p"; missing=1; fi; \
	done; \
	if [ $$missing -ne 0 ]; then \
		echo "BlocksDS toolchain not found. Run 'make docker' to build in $(DOCKER_IMAGE)."; \
		exit 1; \
	fi

bake: $(BAKE_STAMP)

$(BAKE_STAMP): $(BAKER) $(FRIETJE3D)/tools/f3d_bake/f3d_bake.py
	@echo "  BAKE    $(BAKER)"
	@$(PYTHON) $(BAKER) --data "$(CARMA_DATA)" --frietje3d "$(FRIETJE3D)" --out $(ASSETDIR) --gen $(GENDIR)
	@touch $@

$(ASSETDIR)/carma_assets.c $(GENDIR)/f3d_sin_lut.inc: $(BAKE_STAMP)

$(OBJS): | check-toolchain $(ASSETDIR)/carma_assets.c $(GENDIR)/f3d_sin_lut.inc

$(OBJDIR)/f3d_core/%.o: $(FRIETJE3D)/src/core/%.c
	@echo "  CC      $<"
	@mkdir -p $(@D)
	@$(CC) $(STD_CORE) $(CFLAGS) -MMD -MP -c -o $@ $<

$(OBJDIR)/f3d_gx/%.o: $(FRIETJE3D)/src/backend/nds_gx/%.c
	@echo "  CC      $<"
	@mkdir -p $(@D)
	@$(CC) $(STD_PLATFORM) $(CFLAGS) -MMD -MP -c -o $@ $<

$(OBJDIR)/app/%.o: src/%.c
	@echo "  CC      $<"
	@mkdir -p $(@D)
	@$(CC) $(STD_PLATFORM) $(CFLAGS) -MMD -MP -c -o $@ $<

$(OBJDIR)/assets/%.o: $(ASSETDIR)/%.c
	@echo "  CC      $<"
	@mkdir -p $(@D)
	@$(CC) $(STD_CORE) $(CFLAGS) -c -o $@ $<

$(ELF): $(OBJS)
	@echo "  LD      $@"
	@$(CC) -o $@ $(OBJS) $(LDFLAGS)

$(ROM): $(ELF)
	@echo "  NDSTOOL $@"
	@$(NDSTOOL) -c $@ -7 $(ARM7ELF) -9 $(ELF) -b $(BLOCKSDS)/sys/icon.gif \
		"Dethrace-DS;Bleak City + Eagle;Atlas Labs"

docker: bake
	$(DOCKER) run --rm -v "$(abspath $(CURDIR)/../..)":/work -w /work/dethrace-ds/nds $(DOCKER_IMAGE) make

verify:
	$(PYTHON) tests/verify_ipc.py --elf $(ELF) --rom $(ROM)

clean:
	rm -rf $(BUILD) $(ROM)

-include $(DEPS)
