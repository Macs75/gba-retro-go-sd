/* hle_thps2.cc -- Tony Hawk's Pro Skater 2's sound mixing loops and the
 * hottest loops of its 3D skater, run natively.
 *
 * The contract is gba_hle.h's: the interpreter's exact memory accesses,
 * cycle charges and stopping points, so the machine state is the same as
 * the interpreter's. The interpreter calls it when a jump lands in
 * 0x030018D8-0x03004300; it runs these IWRAM loops of the game's there
 * (tools/gba_hle_thps2_gen.py -> hle_thps2.inc): the mixer's output stage
 * and the four that mix a channel in (stored or added, forward or
 * backward); the skater's back-face test; a triangle's two halves (their
 * line loops and the lower half's setup). Entered at their starts and branch targets; any other landing
 * in the range is declined at once (the routines' entries and returns, and
 * the other code there). The back-face test's branch is rewritten by the
 * game at each call (bgt or blt): read at each entry.
 *
 * A checkpoint at each of those and every 16th instruction runs what
 * follows only when the cycles left exceed the most it can cost (the
 * fetches, taken branches, each access at the slowest region's wait
 * states): no stop (cycles <= 0 after an instruction) can fall in it.
 * Otherwise it returns there and the interpreter goes on; so does a loop's
 * exit. The routines' words are hashed once a frame.
 * On the device this unit is an overlay copied to ITCM only for this game
 * (gba_hle_select).
 */
extern "C" {
#include "../gpsp/common.h"   /* gpSP's: another common.h is earlier in the path */
}
#include "gba_hle.h"

extern "C" unsigned int gba_idle_sidefx;

/* the byte load (fast_read_memory(8) of cpu.cc): BIOS, unmapped through
 * read_memory8; the caller charges the cycles */
static __attribute__((noinline)) u32 th_rd8(u32 a)
{
  u8 *map;
  if ((a >> 24) == 0 || (a & 0xF0000000) || !(map = memory_map_read[a >> 15]))
    return (u8)read_memory8(a);
  return readaddress8(map, a & 0x7FFF);
}

static __attribute__((noinline)) u32 th_rd8s(u32 a)
{
  return (u32)(s32)(s8)th_rd8(a);
}

/* the word load (fast_read_memory(32)): BIOS, unaligned, unmapped through
 * read_memory32; the caller charges */
static __attribute__((noinline)) u32 th_rd32(u32 a)
{
  u8 *map;
  if ((a >> 24) == 0 || (a & 0xF0000003) || !(map = memory_map_read[a >> 15]))
    return read_memory32(a);
  return readaddress32(map, a & 0x7FFF);
}

/* the halfword loads (fast_read_memory(16)): BIOS, unaligned, unmapped
 * through read_memory16(_signed); the caller charges */
static __attribute__((noinline)) u32 th_rd16(u32 a)
{
  u8 *map;
  if ((a >> 24) == 0 || (a & 0xF0000001) || !(map = memory_map_read[a >> 15]))
    return (u16)read_memory16(a);
  return readaddress16(map, a & 0x7FFF);
}

static __attribute__((noinline)) u32 th_rd16s(u32 a)
{
  u8 *map;
  if ((a >> 24) == 0 || (a & 0xF0000001) || !(map = memory_map_read[a >> 15]))
    return (u32)(s32)(s16)read_memory16_signed(a);
  return (u32)(s32)(s16)readaddress16(map, a & 0x7FFF);
}

/* The loads with their charge, out of line: the value in the low word, the
 * cycles left in the high (r0:r1), so a call site is a call and two moves
 * (the inline charge took most of the routines' ITCM). */
#define WC_LOADC(name, rd, idx)                                                \
  static __attribute__((noinline)) u64 name(u32 a, s32 cyc)                   \
  {                                                                           \
    if (a < 0x10000000)                                                       \
      cyc -= ws_cyc_nseq[a >> 24][idx];                                       \
    return (u32)rd(a) | ((u64)(u32)cyc << 32);                                \
  }
WC_LOADC(th_ldb, th_rd8, 0)
WC_LOADC(th_ldsb, th_rd8s, 0)
WC_LOADC(th_ldh, th_rd16, 0)
WC_LOADC(th_ldsh, th_rd16s, 0)
WC_LOADC(th_ldw, th_rd32, 1)
#undef WC_LOADC

/* a block store into VRAM: write_memory32's word stores (the 96 KB folded
 * into the 128 KB window) through one pointer when the words do not cross
 * a fold; the side effects counted by the caller */
static __attribute__((noinline)) void th_vram_stm(u32 a, const u32 *v, u32 n)
{
  for (u32 k = 0; k < n; k++, a += 4) {
    u32 o = a & 0x1FFFF;
    if (o >= 0x18000)
      o -= 0x8000;
    address32(vram, o) = eswap32(v[k]);
  }
}

/* which layout each loop is in (-1: none), found in frame th_frame - 1;
 * at the end of .bss: a .data word would move the RAM code after it */
#ifndef HOST_BUILD
static u32 th_frame __attribute__((section(".gba_tail_bss")));
static s8 th_lay[8] __attribute__((section(".gba_tail_bss")));
#else
static u32 th_frame;
static s8 th_lay[8];
#endif

#include "hle_thps2.inc"

/* once a frame (the caller tests the frame), failures too: each loop's
 * words at each layout's place against that layout's hash. In the flash
 * with the cold code, so the RAM code keeps its place. */
#ifndef HOST_BUILD
__attribute__((noinline, section(".gba_cold_text")))
#else
__attribute__((noinline))
#endif
static void th_find_layouts(const u8 *code)
{
  for (u32 r = 0; r < TH_LOOPS; r++) {
    th_lay[r] = -1;
    for (u32 l = 0; l < TH_LAYOUTS; l++) {
      if (!th_fnv[r][l])
        continue;
      const s32 o = th_off[r][l];
      u32 h = 2166136261u;
      for (u32 a = th_lo[r]; a <= th_hi[r]; a += 4) {
        u32 x = readaddress32(code, (a + o) & 0x7FFF);
        if (a == TH_PATCHED)
          x &= 0x00FFFFFFu;     // the condition byte the game rewrites
        h = (h ^ x) * 16777619u;
      }
      if (h == th_fnv[r][l]) {
        th_lay[r] = (s8)l;
        break;
      }
    }
  }
  th_frame = frame_counter + 1;
}

/* GCC: built -Os (Makefile): it runs from ITCM. */
extern "C" uint64_t hle_thps2_run(uint32_t pc, int32_t cycles, uint32_t nzcv)
{
  s32 cyc = cycles;   /* gpSP's s32 (int; int32_t is long on the device) */
  switch (pc) {       /* the range holds other code: declined at once */
  TH_ENTRIES
    break;
  default:
    return (u32)cyc;
  }
  const u8 *code = memory_map_read[0x03000000u >> 15];
  if (!code)
    return (u32)cyc;
  if (th_frame != frame_counter + 1)
    th_find_layouts(code);
  /* the loop the entry is in, in the layout it is in now: the code runs
   * in the play layout's addresses (cpc), th_o from them to the real ones */
  s32 th_o = 0;
  u32 th_v = 0, cpc = 0, th_r = 0;
  for (; th_r < TH_LOOPS; th_r++) {
    const s32 l = th_lay[th_r];
    if (l < 0)
      continue;
    th_o = th_off[th_r][l];
    cpc = pc - (u32)th_o;
    if (cpc - th_lo[th_r] <= th_hi[th_r] - th_lo[th_r]) {
      th_v = (u32)l;
      break;
    }
  }
  if (th_r == TH_LOOPS)
    return (u32)cyc;
  /* the back-face test's patched branch: blt or bgt now, else declined */
  const u32 th_cond = code[(TH_PATCHED + (u32)th_o + 3) & 0x7FFF];
  if (th_r == TH_PATCHED_LOOP && th_cond != 0xCA && th_cond != 0xBA)
    return (u32)cyc;
  const bool th_cull_lt = th_cond == 0xBA;

  u32 r0 = reg[0], r1 = reg[1], r2 = reg[2], r3 = reg[3], r4 = reg[4];
  u32 r5 = reg[5], r6 = reg[6], r7 = reg[7], r8 = reg[8], r9 = reg[9];
  u32 r10 = reg[10], r11 = reg[11], r12 = reg[12], r13 = reg[13], r14 = reg[14];
  u32 n = (nzcv >> 3) & 1, z = (nzcv >> 2) & 1, c = (nzcv >> 1) & 1, v = nzcv & 1;
  const s32 F = ws_cyc_seq[3][1];      /* each instruction's fetch (IWRAM) */
  const s32 BT = ws_cyc_nseq[3][1];    /* a taken branch (to IWRAM) */
  const s32 cyc0 = cyc;                /* every instruction charges: ran <=> cyc < cyc0 */
  u32 npc;
  /* a checkpoint's bound: every byte/halfword access at the slowest
   * region's nonsequential 8/16-bit wait states, every word at the slowest
   * 32-bit ones (the tables change only with WAITCNT) */
  s32 th_b8 = 0, th_w32 = 0;
  for (u32 r = 0; r < 16; r++) {
    if (ws_cyc_nseq[r][0] > th_b8) th_b8 = ws_cyc_nseq[r][0];
    if (ws_cyc_nseq[r][1] > th_w32) th_w32 = ws_cyc_nseq[r][1];
    if (ws_cyc_seq[r][1] > th_w32) th_w32 = ws_cyc_seq[r][1];
  }

#define WC_LD(fn, a) ({ u64 _r = fn((a), cyc); cyc = (s32)(u32)(_r >> 32); (u32)_r; })
#define LDB(a)   WC_LD(th_ldb, a)
#define LDSB(a)  WC_LD(th_ldsb, a)
#define LDW(a)   WC_LD(th_ldw, a)
#define LDH(a)   WC_LD(th_ldh, a)
#define LDSH(a)  WC_LD(th_ldsh, a)
#define BLK_VRAM(a, bytes) (((a) >> 24) == 6 && (((a) + (bytes) - 4) >> 24) == 6)
/* write_memory32 per word: the write (folded), one side effect each, and
 * the general path's one more a transfer, counted at the call */
#define VRAM_STM(a, v, n) th_vram_stm((a), (v), (n))
#define STW(a, val) { cyc -= ws_cyc_nseq[(a) >> 24][1]; \
                      *(u32 *)(memory_map_read[(a) >> 15] + ((a) & 0x7FFF)) = (val); \
                      gba_idle_sidefx++; }
/* work RAM: the stores cpu_store8/16 and the block transfers do there */
#define ST_OK(a) ((((a) >> 24) - 2) <= 1)
#define BLK_OK(a, bytes) ((((a) >> 24) - 2) <= 1 && ((a) & 0x7FFF) <= 0x8000u - (bytes))
/* a block load from one mapped page of any region, the ROM included: the
 * interpreter's fast path (cpu.cc blk_fast_ptr), the same cycles */
#define BLK_LD_OK(a, bytes) ((a) < 0x10000000u && ((a) & 0x7FFF) <= 0x8000u - (bytes) && \
                             memory_map_read[(a) >> 15])
#define STB(a, val) { cyc -= ws_cyc_nseq[(a) >> 24][0]; \
                      *(u8 *)(memory_map_read[(a) >> 15] + ((a) & 0x7FFF)) = (u8)(val); \
                      gba_idle_sidefx++; }
#define STH(a, val) { cyc -= ws_cyc_nseq[(a) >> 24][0]; \
                      *(u16 *)(memory_map_read[(a) >> 15] + ((a) & 0x7FFF)) = (u16)(val); \
                      gba_idle_sidefx++; }
#define EXIT_DONE(nx)  { npc = (nx) + (u32)th_o; goto done; }
#define EXIT(nx)       { npc = (nx) + (u32)th_o; goto done; }
#define WC_CODE
#include "hle_thps2.inc"
#undef WC_CODE
#undef WC_LD
#undef LDB
#undef LDSB
#undef LDW
#undef LDH
#undef LDSH
#undef BLK_VRAM
#undef VRAM_STM
#undef STW
#undef ST_OK
#undef BLK_OK
#undef BLK_LD_OK
#undef STB
#undef STH
#undef EXIT_DONE
#undef EXIT

done:
  if (cyc == cyc0)                     /* stopped before its first instruction */
    return (u32)cyc;
  reg[0] = r0; reg[1] = r1; reg[2] = r2; reg[3] = r3; reg[4] = r4;
  reg[5] = r5; reg[6] = r6; reg[7] = r7; reg[8] = r8; reg[9] = r9;
  reg[10] = r10; reg[11] = r11; reg[12] = r12; reg[13] = r13; reg[14] = r14;
  reg[REG_PC] = npc;
  return (u32)cyc | ((u64)(1 | (n << 4) | (z << 3) | (c << 2) | (v << 1)) << 32);
}
