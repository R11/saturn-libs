/*
 * Host tests for VDP1 glyph-sprite text. Text goes through the real core,
 * the shared command-table writer and the host model's rasteriser; the
 * expected image comes from an independent stamp of the 1bpp font bits.
 */

#include <saturn_test/test.h>
#include <saturn_vdp1.h>
#include <saturn_vdp1/host.h>
#include <saturn_vdp1/text.h>
#include <saturn_base/fonts.h>

#include <string.h>

#define W 320
#define H 224

static saturn_vdp1_host_t g_host;
static uint16_t g_fb[W * H];
static uint16_t g_ref[W * H];

static void setup(void)
{
    saturn_vdp1_host_install(&g_host);
    saturn_vdp1_init(W, H);
    saturn_vdp1_text_reset();
    memset(g_ref, 0, sizeof g_ref);
}
static void teardown(void)
{
    saturn_vdp1_shutdown();
    saturn_vdp1_install_pal(NULL);
}
SATURN_TEST_FIXTURE(setup, teardown);

static void ref_text(const saturn_font_desc_t* f, int x0, int y0,
                     const char* s, uint16_t color)
{
    int i, row, col;
    for (i = 0; s[i]; ++i) {
        int g = (unsigned char)s[i] - f->first_char;
        if (g < 0 || g >= f->char_count) continue;
        for (row = 0; row < f->cell_height; ++row) {
            const uint8_t* bits = &f->data_1bpp[(g * f->cell_height + row) * f->bytes_per_row_1bpp];
            for (col = 0; col < f->cell_width; ++col) {
                int x = x0 + i * f->advance_x + col, y = y0 + row;
                if (!((bits[col / 8] >> (7 - col % 8)) & 1)) continue;
                if (x >= 0 && x < W && y >= 0 && y < H) g_ref[y * W + x] = color;
            }
        }
    }
}

static void ref_rect(int x0, int y0, int w, int h, uint16_t color)
{
    int x, y;
    for (y = y0; y < y0 + h; ++y)
        for (x = x0; x < x0 + w; ++x) g_ref[y * W + x] = color;
}

static int first_mismatch(void)
{
    int i;
    saturn_vdp1_host_render(&g_host, g_fb, W, H);
    for (i = 0; i < W * H; ++i)
        if (g_fb[i] != g_ref[i]) return i;
    return -1;
}

static int count_lit(void)
{
    int i, n = 0;
    for (i = 0; i < W * H; ++i) n += g_fb[i] != 0;
    return n;
}

SATURN_TEST(text_default_font_lands_on_exact_pixels) {
    uint16_t white = saturn_vdp1_rgb(255, 255, 255);
    SATURN_ASSERT_EQ(saturn_vdp1_font_add(&saturn_font_default), 0);
    SATURN_ASSERT_OK(saturn_vdp1_begin_frame());
    SATURN_ASSERT_OK(saturn_vdp1_draw_text(13, 7, "Hi, gjq!", white));
    SATURN_ASSERT_OK(saturn_vdp1_end_frame());
    ref_text(&saturn_font_default, 13, 7, "Hi, gjq!", white);
    SATURN_ASSERT_EQ(first_mismatch(), -1);
    SATURN_ASSERT_GT(count_lit(), 40);
    SATURN_ASSERT_EQ(g_host.unsupported, 0u);
}

SATURN_TEST(text_narrow_font_overlapping_cells_at_odd_position) {
    uint16_t c = saturn_vdp1_rgb(255, 200, 0);
    SATURN_ASSERT_EQ(saturn_vdp1_font_add(&saturn_font_spleen_5x8), 0);
    SATURN_ASSERT_OK(saturn_vdp1_begin_frame());
    SATURN_ASSERT_OK(saturn_vdp1_draw_text(101, 33, "Wide Mammoth", c));
    SATURN_ASSERT_OK(saturn_vdp1_end_frame());
    ref_text(&saturn_font_spleen_5x8, 101, 33, "Wide Mammoth", c);
    SATURN_ASSERT_EQ(first_mismatch(), -1);
}

SATURN_TEST(text_second_font_and_two_colours) {
    uint16_t red = saturn_vdp1_rgb(255, 0, 0), blue = saturn_vdp1_rgb(0, 0, 255);
    SATURN_ASSERT_EQ(saturn_vdp1_font_add(&saturn_font_default), 0);
    SATURN_ASSERT_EQ(saturn_vdp1_font_add(&saturn_font_buch_16x24), 1);
    SATURN_ASSERT_OK(saturn_vdp1_begin_frame());
    SATURN_ASSERT_OK(saturn_vdp1_draw_text(2, 2, "small", red));
    SATURN_ASSERT_OK(saturn_vdp1_font_select(1));
    SATURN_ASSERT_OK(saturn_vdp1_draw_text(40, 100, "BIG", blue));
    SATURN_ASSERT_OK(saturn_vdp1_end_frame());
    ref_text(&saturn_font_default, 2, 2, "small", red);
    ref_text(&saturn_font_buch_16x24, 40, 100, "BIG", blue);
    SATURN_ASSERT_EQ(first_mismatch(), -1);
}

SATURN_TEST(text_clips_at_screen_edges) {
    uint16_t c = saturn_vdp1_rgb(0, 255, 0);
    SATURN_ASSERT_EQ(saturn_vdp1_font_add(&saturn_font_kromasky_16x16), 0);
    SATURN_ASSERT_OK(saturn_vdp1_begin_frame());
    SATURN_ASSERT_OK(saturn_vdp1_draw_text(-5, -3, "AB", c));
    SATURN_ASSERT_OK(saturn_vdp1_draw_text(W - 20, H - 9, "CD", c));
    SATURN_ASSERT_OK(saturn_vdp1_end_frame());
    ref_text(&saturn_font_kromasky_16x16, -5, -3, "AB", c);
    ref_text(&saturn_font_kromasky_16x16, W - 20, H - 9, "CD", c);
    SATURN_ASSERT_EQ(first_mismatch(), -1);
}

SATURN_TEST(text_keeps_draw_order_with_quads) {
    uint16_t bg = saturn_vdp1_rgb(0, 0, 128), fg = saturn_vdp1_rgb(255, 255, 255);
    uint16_t lid = saturn_vdp1_rgb(128, 0, 0);
    SATURN_ASSERT_EQ(saturn_vdp1_font_add(&saturn_font_default), 0);
    SATURN_ASSERT_OK(saturn_vdp1_begin_frame());
    SATURN_ASSERT_OK(saturn_vdp1_submit_quad(10, 10, 60, 12, bg));
    SATURN_ASSERT_OK(saturn_vdp1_draw_text(12, 12, "OK", fg));
    SATURN_ASSERT_OK(saturn_vdp1_submit_quad(20, 10, 4, 12, lid));
    SATURN_ASSERT_OK(saturn_vdp1_end_frame());
    ref_rect(10, 10, 60, 12, bg);
    ref_text(&saturn_font_default, 12, 12, "OK", fg);
    ref_rect(20, 10, 4, 12, lid);
    SATURN_ASSERT_EQ(first_mismatch(), -1);
}

SATURN_TEST(text_blank_and_unknown_characters_cost_nothing) {
    SATURN_ASSERT_EQ(saturn_vdp1_font_add(&saturn_font_default), 0);
    SATURN_ASSERT_OK(saturn_vdp1_begin_frame());
    SATURN_ASSERT_OK(saturn_vdp1_draw_text(0, 0, "A \x01 B\x7f", 0x8001));
    SATURN_ASSERT_EQ(saturn_vdp1_prim_count(), 2);
    SATURN_ASSERT_EQ(saturn_vdp1_prims()[1].x, 32);
}

SATURN_TEST(text_width_follows_active_font) {
    SATURN_ASSERT_EQ(saturn_vdp1_text_width("abc"), 0);
    SATURN_ASSERT_EQ(saturn_vdp1_font_add(&saturn_font_default), 0);
    SATURN_ASSERT_EQ(saturn_vdp1_font_add(&saturn_font_buch_8x12), 1);
    SATURN_ASSERT_EQ(saturn_vdp1_text_width("abc"), 24);
    SATURN_ASSERT_OK(saturn_vdp1_font_select(1));
    SATURN_ASSERT_EQ(saturn_vdp1_text_width("abc"), 27);
    SATURN_ASSERT_EQ(saturn_vdp1_font_select(2), SATURN_ERR_INVALID);
}

SATURN_TEST(text_fonts_share_texture_area_without_overlap) {
    SATURN_ASSERT_EQ(saturn_vdp1_font_add(&saturn_font_default), 0);
    SATURN_ASSERT_EQ(saturn_vdp1_text_tex_end(), 95u * 32u);
    SATURN_ASSERT_EQ(saturn_vdp1_font_add(&saturn_font_alagard_16x16), 1);
    SATURN_ASSERT_EQ(saturn_vdp1_text_tex_end(), 95u * 32u + 95u * 128u);
}

SATURN_TEST(text_before_any_font_is_not_ready) {
    SATURN_ASSERT_OK(saturn_vdp1_begin_frame());
    SATURN_ASSERT_EQ(saturn_vdp1_draw_text(0, 0, "x", 0x8001), SATURN_ERR_NOT_READY);
}

SATURN_TEST(text_font_add_needs_an_initialised_pal) {
    saturn_vdp1_shutdown();
    SATURN_ASSERT_EQ(saturn_vdp1_font_add(&saturn_font_default), SATURN_ERR_NOT_READY);
    SATURN_ASSERT(saturn_vdp1_font_active() == NULL);
}

SATURN_TEST(text_colour_table_overflow_is_no_space) {
    int i;
    SATURN_ASSERT_EQ(saturn_vdp1_font_add(&saturn_font_default), 0);
    SATURN_ASSERT_OK(saturn_vdp1_begin_frame());
    for (i = 0; i < (int)SATURN_VDP1_MAX_COLORS; ++i)
        SATURN_ASSERT_OK(saturn_vdp1_draw_text(0, 0, "x", (uint16_t)(0x8000 | i)));
    SATURN_ASSERT_OK(saturn_vdp1_draw_text(0, 8, "x", 0x8000));
    SATURN_ASSERT_EQ(saturn_vdp1_draw_text(0, 0, "x", 0x8100), SATURN_ERR_NO_SPACE);
}

SATURN_TEST(text_prim_overflow_is_no_space) {
    int i;
    saturn_result_t r = SATURN_OK;
    SATURN_ASSERT_EQ(saturn_vdp1_font_add(&saturn_font_default), 0);
    SATURN_ASSERT_OK(saturn_vdp1_begin_frame());
    for (i = 0; i < 200 && r == SATURN_OK; ++i)
        r = saturn_vdp1_draw_text(0, 0, "ABCDEFGHIJ", 0x8001);
    SATURN_ASSERT_EQ(r, SATURN_ERR_NO_SPACE);
    SATURN_ASSERT_EQ(saturn_vdp1_prim_count(), SATURN_VDP1_MAX_PRIMS);
    SATURN_ASSERT_OK(saturn_vdp1_end_frame());
    SATURN_ASSERT_EQ(g_host.last_written, SATURN_VDP1_MAX_PRIMS);
}
