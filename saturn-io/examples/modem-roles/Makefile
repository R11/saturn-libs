# Runs inside the lobby-saturn-build image (see build.sh). No SGL, no Jo Engine.
# Boot files (crt0, linker script, IP.BIN, mkcue) are shared with ../netlink-dialtest.

SATURN_SDK_ROOT ?= /opt/saturn-sdk
CC      = $(SATURN_SDK_ROOT)/bin/sh-elf-gcc
OBJCOPY = $(SATURN_SDK_ROOT)/bin/sh-elf-objcopy
OBJDUMP = $(SATURN_SDK_ROOT)/bin/sh-elf-objdump
MKISOFS = mkisofs

DIAL ?= \#10*0*0*22\#
WAIT ?= \#023\#

LIB_ROOT  = ../..
BASE_ROOT = ../../../saturn-base
BOOT      = ../netlink-dialtest
BUILDDIR  = build
NAME      = modem-roles

CFLAGS = -m2 -O2 -fomit-frame-pointer -ffreestanding \
	-Wall -Wextra -Wno-unused-parameter -fno-common \
	-I$(LIB_ROOT)/include -I$(BASE_ROOT)/include \
	-D__SATURN__ -DSATURN \
	-DDIAL_NUMBER='"$(DIAL)"' -DWAIT_NUMBER='"$(WAIT)"'

LDFLAGS = -m2 -nostartfiles -T $(BOOT)/dialtest.ld -Wl,-Map,$(BUILDDIR)/$(NAME).map

LIBSRC = net
OBJS = $(BUILDDIR)/crt0.o $(BUILDDIR)/main.o $(BUILDDIR)/font_8x8.o \
       $(addprefix $(BUILDDIR)/,$(addsuffix .o,$(LIBSRC)))

.PHONY: all clean
all: $(BUILDDIR)/$(NAME).iso $(BUILDDIR)/$(NAME).lst

$(BUILDDIR):
	mkdir -p $(BUILDDIR)/cd

$(BUILDDIR)/crt0.o: $(BOOT)/crt0.S | $(BUILDDIR)
	$(CC) -m2 -c $< -o $@
$(BUILDDIR)/main.o: main.c FORCE | $(BUILDDIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILDDIR)/%.o: $(LIB_ROOT)/src/%.c | $(BUILDDIR)
	$(CC) $(CFLAGS) -I$(LIB_ROOT)/src -c $< -o $@
$(BUILDDIR)/font_8x8.o: $(BASE_ROOT)/font_8x8.c | $(BUILDDIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILDDIR)/$(NAME).elf: $(OBJS) $(BOOT)/dialtest.ld
	$(CC) $(LDFLAGS) $(OBJS) -lc -lgcc -o $@

$(BUILDDIR)/$(NAME).lst: $(BUILDDIR)/$(NAME).elf
	$(OBJDUMP) -d $< > $@

$(BUILDDIR)/$(NAME).iso: $(BUILDDIR)/$(NAME).elf $(BOOT)/IP.BIN
	$(OBJCOPY) -O binary $< $(BUILDDIR)/cd/0.BIN
	$(MKISOFS) -quiet -sysid "SEGA SATURN" -volid "MODEM_ROLES" \
		-generic-boot $(BOOT)/IP.BIN -full-iso9660-filenames \
		-o $@ $(BUILDDIR)/cd

FORCE:

clean:
	rm -rf $(BUILDDIR)
