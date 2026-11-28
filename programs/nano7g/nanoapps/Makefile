# NanoApps RAW_SURFACE app around one PocketJS MicroTS app.
#   make -C programs/nano7g/nanoapps NANOAPPS_SDK=<NanoApps checkout>/sdk \
#        POCKETNANO_LIB=<out>/target/thumbv7a-none-eabi/release/libpocketjs_nano7g.a \
#        APP_NAME=nano7g-hero POCKETNANO_TITLE='"PocketJS Hero"' BUILD=<dir>
APP_NAME ?= pocketnano
POCKETNANO_TITLE ?= "PocketJS"
HERE := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
SRCS := $(HERE)/pocketnano.c
RAW_SURFACE := 1
EXTRA_CFLAGS += -DPOCKETNANO_TITLE='$(POCKETNANO_TITLE)'
EXTRA_CFLAGS += -DPOCKETNANO_KEY='"$(APP_NAME)"'
ifndef NANOAPPS_SDK
$(error set NANOAPPS_SDK to the NanoApps sdk directory)
endif
ifndef POCKETNANO_LIB
$(error set POCKETNANO_LIB to libpocketjs_nano7g.a)
endif
include $(NANOAPPS_SDK)/hb_app.mk
LDLIBS := $(POCKETNANO_LIB) $(LDLIBS)
$(BUILD)/$(APP_NAME).reloc.elf: $(POCKETNANO_LIB)

# libgcc's hand-written soft-float routines (ARM's ieee754-sf.S / -df.S,
# Thumb-2, no FP instructions) linked as objects: their strong symbols
# take over from compiler_builtins' weak generic Rust ones, which the
# library would otherwise bring first. Same IEEE results, far fewer
# instructions per add, multiply and compare (the draw walk is mostly that).
# The comparisons come from fastcmp.c instead: integer compares of the bit
# patterns, without libgcc's three-way compare and flag round trip.
FASTFP_MEMBERS := _arm_addsubsf3.o _arm_muldivsf3.o _arm_fixsfsi.o _arm_fixunssfsi.o \
  _arm_addsubdf3.o _arm_muldivdf3.o _arm_fixdfsi.o _arm_fixunsdfsi.o _arm_truncdfsf2.o
FASTFP_LIBGCC := $(addprefix $(BUILD)/fastfp/,$(FASTFP_MEMBERS))
FASTFP_OBJS := $(FASTFP_LIBGCC) $(BUILD)/fastfp/fastcmp.o
$(FASTFP_LIBGCC) &:
	@mkdir -p $(BUILD)/fastfp
	cd $(BUILD)/fastfp && $(AR) x $(LIBGCC) $(FASTFP_MEMBERS)
$(BUILD)/fastfp/fastcmp.o: $(HERE)/fastcmp.c
	@mkdir -p $(BUILD)/fastfp
	$(CC) -mcpu=cortex-a5 -mthumb -mfloat-abi=soft -O2 -mword-relocations -ffreestanding -c $< -o $@
LDLIBS := $(FASTFP_OBJS) $(LDLIBS)
$(BUILD)/$(APP_NAME).reloc.elf: $(FASTFP_OBJS)
