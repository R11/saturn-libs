/*
 * Host tests for saturn-base font conversion, registry and shipped fonts.
 */

#include <saturn_test/test.h>
#include <saturn_base/font.h>
#include <saturn_base/fonts.h>
#include <saturn_base/font_8x8.h>

#include <string.h>

static const uint8_t k_dummy[1];

static saturn_font_desc_t make_desc(uint16_t w, uint16_t h, uint16_t adv, uint16_t count)
{
    saturn_font_desc_t d;
    d.name = "test";
    d.data_1bpp = k_dummy;
    d.cell_width = w;
    d.cell_height = h;
    d.advance_x = adv;
    d.first_char = 32;
    d.char_count = count;
    d.bytes_per_row_1bpp = (uint16_t)(w / 8);
    return d;
}

/* ---- conversion ---- */

SATURN_TEST(font_convert_row_matches_font_8x8_helper) {
    int v;
    for (v = 0; v < 256; ++v) {
        uint8_t a[4], b[4];
        saturn_font_convert_row((uint8_t)v, a, 7);
        saturn_font_row_to_4bpp((uint8_t)v, 7, b);
        SATURN_ASSERT(memcmp(a, b, 4) == 0);
    }
}

SATURN_TEST(font_convert_row_wide_16px) {
    uint8_t src[2] = { 0xFF, 0x00 };
    uint8_t dst[8];
    memset(dst, 0xEE, sizeof dst);
    saturn_font_convert_row_wide(src, dst, 2, 1);
    SATURN_ASSERT_EQ(dst[0], 0x11); SATURN_ASSERT_EQ(dst[3], 0x11);
    SATURN_ASSERT_EQ(dst[4], 0x00); SATURN_ASSERT_EQ(dst[7], 0x00);
}

SATURN_TEST(font_convert_row_wide_32px) {
    uint8_t src[4] = { 0xAA, 0x55, 0xFF, 0x00 };
    uint8_t dst[16];
    saturn_font_convert_row_wide(src, dst, 4, 2);
    SATURN_ASSERT_EQ(dst[0], 0x20);
    SATURN_ASSERT_EQ(dst[4], 0x02);
    SATURN_ASSERT_EQ(dst[8], 0x22);
    SATURN_ASSERT_EQ(dst[12], 0x00);
}

SATURN_TEST(font_glyph_to_4bpp_16x16_pixel_exact) {
    /* Every pixel of every 'A' in a 16-wide font lands at its own nibble. */
    const saturn_font_desc_t* f = &saturn_font_kromasky_16x16;
    uint8_t out[16 * 16 / 2];
    int g = saturn_font_index(f, 'A'), x, y;
    SATURN_ASSERT_OK(saturn_font_glyph_to_4bpp(f, g, out, 3));
    for (y = 0; y < 16; ++y) {
        for (x = 0; x < 16; ++x) {
            const uint8_t* row = &f->data_1bpp[(g * 16 + y) * 2];
            int bit  = (row[x / 8] >> (7 - x % 8)) & 1;
            int px   = y * 16 + x;
            int nib  = (px & 1) ? (out[px / 2] & 0x0F) : (out[px / 2] >> 4);
            SATURN_ASSERT_EQ(nib, bit ? 3 : 0);
        }
    }
}

SATURN_TEST(font_glyph_to_4bpp_rejects_out_of_range) {
    uint8_t out[32];
    SATURN_ASSERT_EQ(saturn_font_glyph_to_4bpp(&saturn_font_builtin_8x8, 95, out, 1), -1);
    SATURN_ASSERT_EQ(saturn_font_glyph_to_4bpp(&saturn_font_builtin_8x8, -1, out, 1), -1);
}

/* ---- lookup / measure ---- */

SATURN_TEST(font_index_covers_printable_ascii_only) {
    const saturn_font_desc_t* f = &saturn_font_default;
    SATURN_ASSERT_EQ(saturn_font_index(f, ' '), 0);
    SATURN_ASSERT_EQ(saturn_font_index(f, 'A'), 33);
    SATURN_ASSERT_EQ(saturn_font_index(f, '~'), 94);
    SATURN_ASSERT_EQ(saturn_font_index(f, 31), -1);
    SATURN_ASSERT_EQ(saturn_font_index(f, 127), -1);
}

SATURN_TEST(font_text_width_uses_advance) {
    SATURN_ASSERT_EQ(saturn_font_text_width(&saturn_font_spleen_5x8, "Hello"), 25u);
    SATURN_ASSERT_EQ(saturn_font_text_width(&saturn_font_buch_8x12, "ab"), 18u);
    SATURN_ASSERT_EQ(saturn_font_text_width(&saturn_font_default, ""), 0u);
}

SATURN_TEST(font_space_is_blank_and_letters_are_not) {
    const saturn_font_desc_t* f = &saturn_font_default;
    SATURN_ASSERT(saturn_font_glyph_blank(f, saturn_font_index(f, ' ')));
    SATURN_ASSERT(!saturn_font_glyph_blank(f, saturn_font_index(f, 'a')));
}

SATURN_TEST(font_default_has_real_lowercase) {
    /* Distinct from uppercase, unlike font_8x8's v1 lowercase. */
    const saturn_font_desc_t* f = &saturn_font_default;
    char c;
    for (c = 'a'; c <= 'z'; ++c) {
        const uint8_t* lo = &f->data_1bpp[saturn_font_index(f, c) * 8];
        const uint8_t* up = &f->data_1bpp[saturn_font_index(f, c - 32) * 8];
        SATURN_ASSERT(memcmp(lo, up, 8) != 0);
    }
}

SATURN_TEST(font_lobby_8x8_has_real_lowercase) {
    char c;
    for (c = 'a'; c <= 'z'; ++c) {
        const uint8_t* lo = saturn_font_glyph(c);
        SATURN_ASSERT(memcmp(lo, saturn_font_glyph(c - 32), 8) != 0);
        SATURN_ASSERT(!saturn_font_glyph_blank(&saturn_font_lobby_8x8,
                                               saturn_font_index(&saturn_font_lobby_8x8, c)));
    }
}

SATURN_TEST(font_lobby_8x8_non_lowercase_unchanged) {
    /* FNV-1a over every glyph byte except a-z, taken before lowercase landed. */
    uint32_t h = 2166136261u;
    int ch, i;
    for (ch = 0x20; ch <= 0x7E; ++ch) {
        const uint8_t* g;
        if (ch >= 'a' && ch <= 'z') continue;
        g = saturn_font_glyph(ch);
        for (i = 0; i < 8; ++i) h = (h ^ g[i]) * 16777619u;
    }
    SATURN_ASSERT_EQ(h, 0xE2B867B4u);
}

SATURN_TEST(font_lobby_8x8_wraps_font_8x8) {
    SATURN_ASSERT(saturn_font_lobby_8x8.data_1bpp == saturn_font_8x8);
    SATURN_ASSERT_EQ(saturn_font_validate(&saturn_font_lobby_8x8), 0);
}

/* ---- shipped fonts ---- */

SATURN_TEST(font_every_shipped_font_registers) {
    const saturn_font_desc_t* all[] = {
        &saturn_font_builtin_8x8, &saturn_font_spleen_5x8, &saturn_font_spleen_8x16,
        &saturn_font_alagard_16x16, &saturn_font_buch_4x6, &saturn_font_buch_8x12,
        &saturn_font_buch_16x24, &saturn_font_geebeeyay_8x8, &saturn_font_bubblemad_8x8,
        &saturn_font_kromasky_16x16
    };
    saturn_font_registry_t reg;
    unsigned i;
    saturn_font_registry_init(&reg);
    for (i = 0; i < sizeof all / sizeof all[0]; ++i) {
        SATURN_ASSERT_EQ(saturn_font_register(&reg, all[i]), (int)i);
        SATURN_ASSERT_EQ(all[i]->first_char, 32);
        SATURN_ASSERT_EQ(all[i]->char_count, 95);
        SATURN_ASSERT(!saturn_font_glyph_blank(all[i], saturn_font_index(all[i], 'A')));
    }
}

/* ---- registry ---- */

SATURN_TEST(font_registry_init_empty) {
    saturn_font_registry_t reg;
    saturn_font_registry_init(&reg);
    SATURN_ASSERT_EQ(reg.count, 0);
    SATURN_ASSERT_EQ(reg.active, -1);
    SATURN_ASSERT_EQ(reg.vram_cursor, 0u);
    SATURN_ASSERT(saturn_font_get_active_entry(&reg) == NULL);
}

SATURN_TEST(font_registry_first_font_auto_activates) {
    saturn_font_registry_t reg;
    saturn_font_desc_t d16 = make_desc(8, 16, 8, 95);
    saturn_font_registry_init(&reg);
    SATURN_ASSERT_EQ(saturn_font_register(&reg, &saturn_font_default), 0);
    SATURN_ASSERT_EQ(saturn_font_register(&reg, &d16), 1);
    SATURN_ASSERT_EQ(reg.active, 0);
    saturn_font_set_active(&reg, 1);
    SATURN_ASSERT_EQ(saturn_font_get_active_entry(&reg)->desc.cell_height, 16);
    saturn_font_set_active(&reg, 2);   /* out of range: ignored */
    SATURN_ASSERT_EQ(reg.active, 1);
    saturn_font_set_active(&reg, -1);
    SATURN_ASSERT_EQ(reg.active, 1);
}

SATURN_TEST(font_registry_max_capacity) {
    saturn_font_registry_t reg;
    int i;
    saturn_font_registry_init(&reg);
    for (i = 0; i < SATURN_FONT_MAX_FONTS; ++i) {
        SATURN_ASSERT_EQ(saturn_font_register(&reg, &saturn_font_default), i);
    }
    SATURN_ASSERT_EQ(saturn_font_register(&reg, &saturn_font_default), -1);
    SATURN_ASSERT_EQ(reg.count, SATURN_FONT_MAX_FONTS);
}

SATURN_TEST(font_registry_rejects_bad_descriptors) {
    saturn_font_registry_t reg;
    saturn_font_desc_t d;
    saturn_font_registry_init(&reg);
    d = make_desc(0, 8, 8, 95);   SATURN_ASSERT_EQ(saturn_font_register(&reg, &d), -1);
    d = make_desc(8, 0, 8, 95);   SATURN_ASSERT_EQ(saturn_font_register(&reg, &d), -1);
    d = make_desc(12, 8, 8, 95);  SATURN_ASSERT_EQ(saturn_font_register(&reg, &d), -1);
    d = make_desc(8, 8, 8, 0);    SATURN_ASSERT_EQ(saturn_font_register(&reg, &d), -1);
    d = make_desc(40, 8, 8, 95);  SATURN_ASSERT_EQ(saturn_font_register(&reg, &d), -1);
    d = make_desc(8, 33, 8, 95);  SATURN_ASSERT_EQ(saturn_font_register(&reg, &d), -1);
    d = make_desc(8, 8, 8, 95);   d.data_1bpp = NULL;
    SATURN_ASSERT_EQ(saturn_font_register(&reg, &d), -1);
    d = make_desc(16, 8, 8, 95);  d.bytes_per_row_1bpp = 1;
    SATURN_ASSERT_EQ(saturn_font_register(&reg, &d), -1);
    SATURN_ASSERT_EQ(saturn_font_register(&reg, NULL), -1);
    SATURN_ASSERT_EQ(reg.count, 0);
}

SATURN_TEST(font_registry_sizes_and_offsets) {
    saturn_font_registry_t reg;
    saturn_font_desc_t d16 = make_desc(8, 16, 8, 95);
    saturn_font_desc_t d1616 = make_desc(16, 16, 16, 95);
    saturn_font_registry_init(&reg);
    saturn_font_register(&reg, &saturn_font_default);
    saturn_font_register(&reg, &d16);
    saturn_font_register(&reg, &d1616);
    SATURN_ASSERT_EQ(reg.fonts[0].vram_offset, 0u);
    SATURN_ASSERT_EQ(reg.fonts[0].char_4bpp_size, 32u);
    SATURN_ASSERT_EQ(reg.fonts[0].total_4bpp_size, 95u * 32u);
    SATURN_ASSERT_EQ(reg.fonts[1].vram_offset, 3040u);
    SATURN_ASSERT_EQ(reg.fonts[1].char_4bpp_size, 64u);
    SATURN_ASSERT_EQ(reg.fonts[2].vram_offset, 3040u + 95u * 64u);
    SATURN_ASSERT_EQ(reg.fonts[2].char_4bpp_size, 128u);
    SATURN_ASSERT_EQ(reg.vram_cursor, 3040u + 95u * 64u + 95u * 128u);
}

SATURN_TEST(font_registry_glyph_stride_is_8_byte_aligned) {
    /* 8x9 is 36 bytes of texels; VDP1 addresses textures in 8-byte units. */
    saturn_font_registry_t reg;
    saturn_font_desc_t d = make_desc(8, 9, 8, 3);
    saturn_font_registry_init(&reg);
    saturn_font_register(&reg, &d);
    saturn_font_register(&reg, &d);
    SATURN_ASSERT_EQ(reg.fonts[0].char_4bpp_size, 40u);
    SATURN_ASSERT_EQ(reg.fonts[1].vram_offset, 120u);
    SATURN_ASSERT_EQ(reg.fonts[1].vram_offset % 8u, 0u);
}
