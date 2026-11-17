/*
 * Host tests for the VDP1 command encoding shared by the Saturn backends.
 */

#include <saturn_test/test.h>
#include <saturn_vdp1/hw.h>

#include <string.h>

static uint16_t g_vram[SATURN_VDP1_HW_VRAM_BYTES / 2u];

static void setup(void) { memset(g_vram, 0, sizeof g_vram); }
SATURN_TEST_FIXTURE(setup, NULL);

SATURN_TEST(hw_cmd_struct_is_32_bytes) {
    SATURN_ASSERT_EQ(sizeof(saturn_vdp1_hw_cmd_t), 32u);
}

SATURN_TEST(hw_glyph_size_word_per_cell) {
    saturn_vdp1_hw_cmd_t c;
    saturn_vdp1_hw_encode_glyph(&c, 100, 50, 8, 8, 0, 0);
    SATURN_ASSERT_EQ(c.size, 0x0108);
    SATURN_ASSERT_EQ(c.xa, 100); SATURN_ASSERT_EQ(c.ya, 50);
    saturn_vdp1_hw_encode_glyph(&c, 0, 0, 8, 16, 0, 0);  SATURN_ASSERT_EQ(c.size, 0x0110);
    saturn_vdp1_hw_encode_glyph(&c, 0, 0, 16, 16, 0, 0); SATURN_ASSERT_EQ(c.size, 0x0210);
    saturn_vdp1_hw_encode_glyph(&c, 0, 0, 16, 24, 0, 0); SATURN_ASSERT_EQ(c.size, 0x0218);
    saturn_vdp1_hw_encode_glyph(&c, 0, 0, 32, 32, 0, 0); SATURN_ASSERT_EQ(c.size, 0x0420);
}

SATURN_TEST(hw_glyph_addresses_and_mode) {
    saturn_vdp1_hw_cmd_t c;
    saturn_vdp1_hw_encode_glyph(&c, -4, 7, 8, 8, 0x10200u + 33u * 32u, 0x10020u);
    SATURN_ASSERT_EQ(c.ctrl, 0x0000);
    SATURN_ASSERT_EQ(c.srca, (0x10200u + 33u * 32u) / 8u);
    SATURN_ASSERT_EQ(c.colr, 0x10020u / 8u);
    SATURN_ASSERT_EQ(c.pmod, 0x0088);   /* ECD off, SPD clear, LUT mode */
    SATURN_ASSERT_EQ(c.xa, -4);
}

SATURN_TEST(hw_rect_vertices_inclusive) {
    saturn_vdp1_hw_cmd_t c;
    saturn_vdp1_hw_encode_rect(&c, 10, 20, 5, 3, 0x8123);
    SATURN_ASSERT_EQ(c.ctrl, 0x0004);
    SATURN_ASSERT_EQ(c.pmod, 0x00C0);
    SATURN_ASSERT_EQ(c.colr, 0x8123);
    SATURN_ASSERT_EQ(c.xa, 10); SATURN_ASSERT_EQ(c.ya, 20);
    SATURN_ASSERT_EQ(c.xc, 14); SATURN_ASSERT_EQ(c.yc, 22);
}

SATURN_TEST(hw_lut_index0_clear_rest_colour) {
    uint16_t lut[16];
    saturn_vdp1_hw_lut(lut, 0x83E0);
    SATURN_ASSERT_EQ(lut[0], 0);
    SATURN_ASSERT_EQ(lut[1], 0x83E0);
    SATURN_ASSERT_EQ(lut[15], 0x83E0);
}

SATURN_TEST(hw_write_frame_lays_out_slots_and_luts) {
    saturn_vdp1_prim_t p[2];
    saturn_vdp1_color_t colors[2] = { 0x8001, 0x8002 };
    saturn_vdp1_frame_t f;
    const saturn_vdp1_hw_layout_t* l = &saturn_vdp1_hw_owned_layout;
    memset(p, 0, sizeof p);
    p[0].kind = SATURN_VDP1_PRIM_QUAD;  p[0].w = 4; p[0].h = 4; p[0].color = 0x801F;
    p[1].kind = SATURN_VDP1_PRIM_GLYPH; p[1].w = 8; p[1].h = 8; p[1].lut = 1; p[1].tex = 64;
    f.prims = p; f.n_prims = 2; f.colors = colors; f.n_colors = 2;

    SATURN_ASSERT_EQ(saturn_vdp1_hw_write_frame(g_vram, l, &f), 2);
    SATURN_ASSERT_EQ(g_vram[(l->first_slot + 0) * 16], 0x0004);
    SATURN_ASSERT_EQ(g_vram[(l->first_slot + 1) * 16], 0x0000);
    SATURN_ASSERT_EQ(g_vram[(l->first_slot + 1) * 16 + 3], (l->lut_addr + 32u) / 8u);
    SATURN_ASSERT_EQ(g_vram[(l->first_slot + 1) * 16 + 4], (l->tex_addr + 64u) / 8u);
    SATURN_ASSERT_EQ(g_vram[(l->first_slot + 2) * 16], 0x8000);
    SATURN_ASSERT_EQ(g_vram[(l->lut_addr + 32u) / 2u + 1u], 0x8002);
}

SATURN_TEST(hw_write_frame_truncates_at_slot_cap) {
    saturn_vdp1_prim_t p[5];
    saturn_vdp1_frame_t f;
    saturn_vdp1_hw_layout_t l = saturn_vdp1_hw_owned_layout;
    memset(p, 0, sizeof p);
    p[0].w = p[1].w = p[2].w = p[3].w = p[4].w = 1;
    p[0].h = p[1].h = p[2].h = p[3].h = p[4].h = 1;
    f.prims = p; f.n_prims = 5; f.colors = NULL; f.n_colors = 0;
    l.slot_cap = 4;
    SATURN_ASSERT_EQ(saturn_vdp1_hw_write_frame(g_vram, &l, &f), 3);
    SATURN_ASSERT_EQ(g_vram[(l.first_slot + 3) * 16], 0x8000);
}

SATURN_TEST(hw_upload_big_endian_words_and_bounds) {
    const saturn_vdp1_hw_layout_t* l = &saturn_vdp1_hw_owned_layout;
    uint8_t data[4] = { 0x12, 0x34, 0x56, 0x78 };
    SATURN_ASSERT_OK(saturn_vdp1_hw_upload(g_vram, l, 8, data, 4));
    SATURN_ASSERT_EQ(g_vram[(l->tex_addr + 8u) / 2u], 0x1234);
    SATURN_ASSERT_EQ(g_vram[(l->tex_addr + 10u) / 2u], 0x5678);
    SATURN_ASSERT_EQ(saturn_vdp1_hw_upload(g_vram, l, 1, data, 2), SATURN_ERR_INVALID);
    SATURN_ASSERT_EQ(saturn_vdp1_hw_upload(g_vram, l, 0, data, 3), SATURN_ERR_INVALID);
    SATURN_ASSERT_EQ(saturn_vdp1_hw_upload(g_vram, l, l->tex_size - 2u, data, 4), SATURN_ERR_NO_SPACE);
    SATURN_ASSERT_OK(saturn_vdp1_hw_upload(g_vram, l, l->tex_size - 4u, data, 4));
}

SATURN_TEST(hw_owned_layout_regions_do_not_overlap) {
    const saturn_vdp1_hw_layout_t* l = &saturn_vdp1_hw_owned_layout;
    SATURN_ASSERT_LE((l->first_slot + l->slot_cap) * 32u, l->lut_addr);
    SATURN_ASSERT_LE(l->lut_addr + SATURN_VDP1_MAX_COLORS * 32u, l->tex_addr);
    SATURN_ASSERT_EQ(l->tex_addr + l->tex_size, SATURN_VDP1_HW_VRAM_BYTES);
}
