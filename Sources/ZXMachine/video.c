/* video.c - ULA beam renderer.
 *
 * Model (all times are frame T-states in the callback timeline):
 *
 *  - Paper line y (0..191) starts displaying at ZX_DISPLAY_T0 + 224*y; each
 *    8-pixel block (4 T) k = 0..31 is shown at ZX_DISPLAY_T0 + 224*y + 4*k.
 *  - The ULA fetches in 8-T groups g = 0..15: bitmap(2g), attr(2g),
 *    bitmap(2g+1), attr(2g+1) on four consecutive T-states starting at
 *    ZX_FETCH_FIRST + 224*y + 8*g, then 4 idle T. The fetched bytes are
 *    latched and shown by the blocks 2g (ZX_FETCH_LEAD T after the first
 *    fetch) and 2g+1.
 *  - So a CPU write to display memory at T=t is visible in a block only if
 *    the fetch of that byte happens at or after t ("current or next cell").
 *    Fetches are processed lazily: zx_video_fetch_to(t) executes every fetch
 *    that happened before t and must be called before every display write.
 *  - The border is the same pixel clock: it is rendered in 4-T blocks of 8
 *    pixels with the colour that was valid when the block began (OUT 0xFE
 *    takes effect ZX_BORDER_DELAY after its callback).
 *  - Rendering of blocks is also lazy (zx_video_border_event renders the
 *    blocks that must still show the old colour); latched bytes make the
 *    pixel data independent of when a block is actually drawn.
 *  - The floating bus returns whatever the ULA fetches at that T-state.
 */
#include "machine_internal.h"

#define GROUPS_PER_FRAME (192 * 16)

void zx_video_init(ZXMachine *m)
{
    memset(m->lat_bm, 0, sizeof m->lat_bm);
    memset(m->lat_at, 0, sizeof m->lat_at);
    m->fetch_group = 0;
    m->fetch_sub = 0;
    m->render_tick = 0;
}

static inline uint32_t group_time(uint32_t g)
{
    return ZX_FETCH_FIRST + (g >> 4) * ZX_TSTATES_PER_LINE + (g & 15) * 8;
}

static inline uint16_t bitmap_addr(unsigned y, unsigned col)
{
    return (uint16_t)(0x4000 | ((y & 0xC0) << 5) | ((y & 7) << 8) | ((y & 0x38) << 2) | col);
}

/* Executes every fetch whose time is < tstate. */
void zx_video_fetch_to(ZXMachine *m, uint32_t tstate)
{
    uint32_t g = m->fetch_group, j = m->fetch_sub;
    while (g < GROUPS_PER_FRAME) {
        uint32_t gt = group_time(g);
        if (gt + j >= tstate) break;
        unsigned y = g >> 4, col = ((g & 15) << 1) | (j >> 1);
        if (j & 1) m->lat_at[y * 32 + col] = m->ram[0x1800 + (y >> 3) * 32 + col];
        else       m->lat_bm[y * 32 + col] = m->ram[bitmap_addr(y, col) - 0x4000];
        if (++j == 4) { j = 0; g++; }
    }
    m->fetch_group = g;
    m->fetch_sub = j;
}

static void render_ticks(ZXMachine *m, uint32_t end)
{
    if (end > ZX_TICKS_PER_FRAME) end = ZX_TICKS_PER_FRAME;
    uint32_t n = m->render_tick;
    if (n >= end) return;
    /* the latches must be up to date for every block we are going to draw */
    if (end * 4 > 5 && m->fetch_group < GROUPS_PER_FRAME)
        zx_video_fetch_to(m, end * 4 - 5);   /* the last block drawn needs fetches before its T-2 */
    const uint8_t border = m->border;
    const int flash = m->flash_phase;
    if (n < ZX_FB_TICK0) n = ZX_FB_TICK0;
    while (n < end) {
        uint32_t rel = n - ZX_FB_TICK0;
        uint32_t row = rel / ZX_FB_TICKS_PER_ROW;
        uint32_t c = rel % ZX_FB_TICKS_PER_ROW;
        if (row >= ZX_SCREEN_H) break;
        if (c >= 44) { n += ZX_FB_TICKS_PER_ROW - c; continue; }
        uint8_t *px = m->fb + row * ZX_SCREEN_W + c * 8;
        if (row >= 48 && row < 240 && c >= 6 && c < 38) {
            unsigned y = row - 48, col = c - 6;
            uint8_t bm = m->lat_bm[y * 32 + col], at = m->lat_at[y * 32 + col];
            uint8_t ink = (at & 7) | ((at >> 3) & 8), paper = ((at >> 3) & 7) | ((at >> 3) & 8);
            if ((at & 0x80) && flash) { uint8_t t = ink; ink = paper; paper = t; }
            px[0] = (bm & 0x80) ? ink : paper; px[1] = (bm & 0x40) ? ink : paper;
            px[2] = (bm & 0x20) ? ink : paper; px[3] = (bm & 0x10) ? ink : paper;
            px[4] = (bm & 0x08) ? ink : paper; px[5] = (bm & 0x04) ? ink : paper;
            px[6] = (bm & 0x02) ? ink : paper; px[7] = (bm & 0x01) ? ink : paper;
        } else {
            memset(px, border, 8);
        }
        n++;
    }
    m->render_tick = end;
}

void zx_video_border_event(ZXMachine *m, uint32_t tstate)
{
    /* blocks starting before tstate + ZX_BORDER_DELAY keep the old colour */
    render_ticks(m, (tstate + ZX_BORDER_DELAY + 3) >> 2);
}

void zx_video_end_frame(ZXMachine *m)
{
    zx_video_fetch_to(m, ZX_TSTATES_PER_FRAME + 64);
    render_ticks(m, ZX_TICKS_PER_FRAME);
    m->fetch_group = 0;
    m->fetch_sub = 0;
    m->render_tick = 0;
    if (++m->flash_count >= 16) { m->flash_count = 0; m->flash_phase ^= 1; }
}

/* Position the beam at tstate (after loading a snapshot, reset...). The part
 * of the frame before it is considered drawn. */
void zx_video_seek(ZXMachine *m, uint32_t tstate)
{
    uint32_t g = 0;
    while (g < GROUPS_PER_FRAME && group_time(g) + 4 <= tstate) g++;
    m->fetch_group = g;
    m->fetch_sub = 0;
    if (g < GROUPS_PER_FRAME) {
        while (m->fetch_sub < 4 && group_time(g) + m->fetch_sub < tstate) m->fetch_sub++;
    }
    m->render_tick = (tstate + 3) >> 2;
}

uint8_t zx_video_floating_bus(const ZXMachine *m, uint32_t tstate)
{
    int32_t off = (int32_t)tstate - ZX_FETCH_FIRST;
    if (off < 0) return 0xFF;
    uint32_t y = (uint32_t)off / ZX_TSTATES_PER_LINE, x = (uint32_t)off % ZX_TSTATES_PER_LINE;
    if (y >= 192 || x >= 128) return 0xFF;
    unsigned j = x & 7;
    if (j >= 4) return 0xFF;
    unsigned col = ((x >> 3) << 1) | (j >> 1);
    if (j & 1) return m->ram[0x1800 + (y >> 3) * 32 + col];
    return m->ram[bitmap_addr(y, col) - 0x4000];
}
