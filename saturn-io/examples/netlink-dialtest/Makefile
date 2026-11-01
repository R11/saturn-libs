# Runs inside the lobby-saturn-build image (see build.sh). No SGL, no Jo Engine.
# Override the dial string with: make DIAL='\#10*0*0*22\#'

SATURN_SDK_ROOT ?= /opt/saturn-sdk
CC      = $(SATURN_SDK_ROOT)/bin/sh-elf-gcc
OBJCOPY = $(SATURN_SDK_ROOT)/bin/sh-elf-objcopy
OBJDUMP = $(SATURN_SDK_ROOT)/bin/sh-elf-objdump
MKISOFS = mkisofs

DIAL         ?= \#10*0*0*22\#
BAUD_DIVISOR ?= 1

LIB_ROOT  = ../..
BASE_ROOT = ../../../saturn-base
BUILDDIR  = build
NAME      = netlink-dialtest

CFLAGS = -m2 -O2 -fomit-frame-pointer -ffreestanding \
	-Wall -Wextra -Wno-unused-parameter -fno-common \
	-I$(LIB_ROOT)/include -I$(LIB_ROOT)/src -I$(BASE_ROOT)/include \
	-D__SATURN__ -DSATURN \
	-DDIAL_STRING='"$(DIAL)"' -DBAUD_DIVISOR=$(BAUD_DIVISOR)

LDFLAGS = -m2 -nostartfiles -T dialtest.ld -Wl,-Map,$(BUILDDIR)/$(NAME).map

OBJS = $(BUILDDIR)/crt0.o $(BUILDDIR)/main.o $(BUILDDIR)/net.o $(BUILDDIR)/font_8x8.o

.PHONY: all clean
all: $(BUILDDIR)/$(NAME).iso $(BUILDDIR)/$(NAME).lst

$(BUILDDIR):
	mkdir -p $(BUILDDIR)/cd

$(BUILDDIR)/crt0.o: crt0.S | $(BUILDDIR)
	$(CC) -m2 -c $< -o $@
$(BUILDDIR)/main.o: main.c FORCE | $(BUILDDIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILDDIR)/net.o: $(LIB_ROOT)/src/net.c | $(BUILDDIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILDDIR)/font_8x8.o: $(BASE_ROOT)/font_8x8.c | $(BUILDDIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILDDIR)/$(NAME).elf: $(OBJS) dialtest.ld
	$(CC) $(LDFLAGS) $(OBJS) -lc -lgcc -o $@

$(BUILDDIR)/$(NAME).lst: $(BUILDDIR)/$(NAME).elf
	$(OBJDUMP) -d $< > $@

# The BIOS loads the first file in the root directory to the IP.BIN 1st-read address.
$(BUILDDIR)/$(NAME).iso: $(BUILDDIR)/$(NAME).elf IP.BIN
	$(OBJCOPY) -O binary $< $(BUILDDIR)/cd/0.BIN
	$(MKISOFS) -quiet -sysid "SEGA SATURN" -volid "NETLINK_DIALTEST" \
		-generic-boot IP.BIN -full-iso9660-filenames \
		-o $@ $(BUILDDIR)/cd

FORCE:

clean:
	rm -rf $(BUILDDIR)
