/*
 * aux_regs.h - R2.8 auxiliary register window $80E10C-$80E10F
 * (pure part, no pico-sdk dependency; host-testable under
 * plain gcc, C99, header-only).
 *
 * The window fills the $80E100 tape block out to 16 bytes:
 *   $80E10C RVMCTL  (R, UDS) bit0=AUTO, bit1=VERBOSE, bits2-7=0;
 *                            W ignored (shell-owned)
 *   $80E10D RVMSTAT (R/W, LDS) R: current STAT;
 *                            W 0/1/2: set STAT and exit,
 *                            other values ignored
 *   $80E10E TAILLEN (R/W, UDS) R: tail length 0-126;
 *                            W: reset the TAILDAT cursor
 *                            (written value ignored)
 *   $80E10F TAILDAT (R, LDS) next tail byte, 0 past the end;
 *                            W ignored (reserved)
 *
 * STAT: 0 = normal END, 1 = load failure, 2 = abnormal stop
 * (runtime error / silent stop / CTRL-C lumped; the screen
 * display carries the detail).  The shell presets STAT=2 before
 * launch, so a program that never writes RVMSTAT exits as 2.
 *
 * Lifecycle: the shell (Core0) sets tail/AUTO/VERBOSE/STAT=2
 * before launch; bus_emu (Core1) only reads the variables and
 * advances the cursor.  Every accessor is O(1): variable reads
 * plus one cursor increment, safe inside a bus cycle.
 *
 * The shell_tail* / shell_auto / shell_verbose / shell_stat
 * variables live here (moved from EMUC68000-PGA2350B.c in
 * Step3) with their names unchanged.  Storage is static, as in
 * the original file-local definitions: the firmware is a single
 * translation unit, and the host tests include this header in
 * one TU each.  If a second firmware TU ever needs these, turn
 * them into extern declarations with one definition.
 *
 * Design: redesign-r28-shell-design-2026-12-08.md section 7.
 */
#ifndef AUX_REGS_H
#define AUX_REGS_H

#include <stdbool.h>
#include <stdint.h>

/* Command tail: text handed to the launched program, max 126
 * chars plus NUL.  shell_tail_len is the byte count (0-126,
 * maintained by the shell's set_tail_ex); shell_tail_rp is the
 * TAILDAT read cursor. */
static char shell_tail[127];
static int shell_tail_len = 0;
static int shell_tail_rp = 0;

/* AUTO run mode and VERBOSE detail flag (RVMCTL bits 0/1). */
static bool shell_auto = false;
static bool shell_verbose = false;

/* Exit status preset to 2 (abnormal) at launch. */
static int shell_stat = 2;

/* RVMCTL read: bit0=AUTO, bit1=VERBOSE, reserved bits 0. */
static inline uint8_t aux_rvmctl_read(void)
{
    uint8_t r = 0;
    if (shell_auto)
        r |= 0x01u;
    if (shell_verbose)
        r |= 0x02u;
    return r;
}

/* RVMSTAT read: current STAT (0/1/2). */
static inline uint8_t aux_rvmstat_read(void)
{
    return (uint8_t)shell_stat;
}

/* RVMSTAT write: 0/1/2 sets STAT and requests exit (returns
 * true); any other value is ignored (returns false). */
static inline bool aux_rvmstat_write(uint8_t v)
{
    if (v <= 2u) {
        shell_stat = (int)v;
        return true;
    }
    return false;
}

/* TAILLEN read: tail length 0-126 (the shell's setter keeps
 * shell_tail_len within that range). */
static inline uint8_t aux_taillen_read(void)
{
    return (uint8_t)shell_tail_len;
}

/* TAILDAT read: next tail byte, cursor auto-advances; 0 at and
 * past the end (the cursor stops at the end, it does not run
 * away). */
static inline uint8_t aux_taildat_read(void)
{
    if (shell_tail_rp < shell_tail_len)
        return (uint8_t)shell_tail[shell_tail_rp++];
    return 0;
}

/* TAILLEN write: reset the TAILDAT cursor to the start. */
static inline void aux_tail_reset(void)
{
    shell_tail_rp = 0;
}

#endif /* AUX_REGS_H */
