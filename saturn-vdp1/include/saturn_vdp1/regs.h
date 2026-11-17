/*
 * libs/saturn-vdp1/regs.h — Saturn backend for programs without SGL. It
 * owns the whole VDP1 command table (saturn_vdp1_hw_owned_layout). The
 * program sets VDP1 up beforehand: frame buffer erase/change and
 * PTMR = 2 (draw at every frame change), and VDP2 SPCTL with sprite colour
 * mode "palette or RGB by MSB" so the RGB quads and glyphs show.
 */

#ifndef SATURN_VDP1_REGS_H
#define SATURN_VDP1_REGS_H

#ifdef __cplusplus
extern "C" {
#endif

void saturn_vdp1_register_regs_pal(void);

#ifdef __cplusplus
}
#endif
#endif /* SATURN_VDP1_REGS_H */
