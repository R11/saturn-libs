# libs/saturn-base — shared types, the 8x8 font, and the font registry.
#
# Consumers compile the .c files they need straight into their build
# (font_8x8.c, font.c, fonts/font_<name>.c). This Makefile only drives the
# host tests.
#
#   make test          -- build + run host tests
#   make test-tap      -- same with TAP 14 output
#   make check-fonts   -- regenerate the converted fonts and diff them (Pillow)

CC       ?= cc
AR       ?= ar
CFLAGS   := -std=c99 -Wall -Wextra -Werror -Wpedantic -g -O0
INCS     := -Iinclude -I../test/include
BUILD    := build

LIB_SRCS  := font_8x8.c font.c $(wildcard fonts/*.c)
LIB_OBJS  := $(patsubst %.c,$(BUILD)/%.o,$(subst /,_,$(LIB_SRCS)))
LIB       := $(BUILD)/libsaturn_base.a

TEST_SRCS := $(wildcard tests/*.c)
TEST_OBJS := $(TEST_SRCS:tests/%.c=$(BUILD)/tests_%.o)
TEST_BIN  := $(BUILD)/run_tests

SATURN_TEST_DIR := ../test
SATURN_TEST_LIB := $(SATURN_TEST_DIR)/build/libsaturn_test.a

.PHONY: all test test-tap check-fonts clean
all: $(LIB)

$(LIB): $(LIB_OBJS)
	$(AR) rcs $@ $^

$(BUILD)/font_8x8.o: font_8x8.c | $(BUILD)
	$(CC) $(CFLAGS) $(INCS) -c -o $@ $<
$(BUILD)/font.o: font.c | $(BUILD)
	$(CC) $(CFLAGS) $(INCS) -c -o $@ $<
$(BUILD)/fonts_%.o: fonts/%.c | $(BUILD)
	$(CC) $(CFLAGS) $(INCS) -c -o $@ $<
$(BUILD)/tests_%.o: tests/%.c | $(BUILD)
	$(CC) $(CFLAGS) $(INCS) -c -o $@ $<

$(SATURN_TEST_LIB):
	$(MAKE) -C $(SATURN_TEST_DIR) all

$(BUILD)/test_main.o: $(SATURN_TEST_DIR)/src/test_main.c | $(BUILD)
	$(CC) $(CFLAGS) $(INCS) -c -o $@ $<

$(TEST_BIN): $(TEST_OBJS) $(BUILD)/test_main.o $(LIB) $(SATURN_TEST_LIB) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $(TEST_OBJS) $(BUILD)/test_main.o $(LIB) $(SATURN_TEST_LIB)

$(BUILD):
	mkdir -p $(BUILD)

test: $(TEST_BIN)
	$(TEST_BIN)

test-tap: $(TEST_BIN)
	$(TEST_BIN) --tap

check-fonts: | $(BUILD)
	rm -rf $(BUILD)/regen
	scripts/regen_fonts.sh $(BUILD)/regen >/dev/null
	for f in $(BUILD)/regen/*.c; do diff -u fonts/$$(basename $$f) $$f || exit 1; done
	@echo "check-fonts: $$(ls $(BUILD)/regen/*.c | wc -l | tr -d ' ') regenerated fonts match fonts/"

clean:
	rm -rf $(BUILD)
