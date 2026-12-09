/*
 * shell_core.h - R2.8 shell pure parts (no pico-sdk dependency;
 * host-testable under plain gcc, C99, header-only).
 *
 * Everything here is a pure function over caller-built tables:
 * the firmware shell (EMUC68000-PGA2350B.c) builds sh_file_t
 * rows from the PSRAM slot table (A:) and the FLASH catalog
 * (B:), and this header resolves names, verifies launch
 * candidates, formats DIR/DUMP output and edits command lines.
 * No globals, no I/O: output goes through caller emit callbacks.
 *
 * Design: redesign-r28-shell-design-2026-12-08.md sections 1-3
 * and 6 (COMPILE/RUN/BUILD pipeline return judgement and the
 * default compile destination name; the slot staging, AUTO
 * launch and slot7 verification themselves live in the shell).
 * COM verification is delegated to com_verify.h; file type codes
 * are the FC_TYPE_* values from flash_catalog.h (kept in the row
 * for the caller's use; launch classification below keys on the
 * file name extension plus magic bytes, per the design).
 */
#ifndef SHELL_CORE_H
#define SHELL_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "com_verify.h"
#include "flash_catalog.h"

#define SH_NAME_MAX 16
#define SH_DRIVE_A 0
#define SH_DRIVE_B 1

enum {
    SH_OK = 0,
    SH_ERR_INVALID = -1,
    SH_ERR_NOT_FOUND = -2,
    SH_ERR_ACCESS = -3,
    SH_ERR_FULL = -4,
    SH_ERR_DUP = -5,
    SH_ERR_SELF = -6,
    SH_ERR_BADCMD = -7,
    SH_ERR_BAS = -8,
    SH_ERR_VERIFY = -9
};

enum {
    SH_LAUNCH_NONE = 0,
    SH_LAUNCH_COM = 1,
    SH_LAUNCH_UNT = 2,
    SH_LAUNCH_BAS = 3
};

/* One file-table row.  A: rows are PSRAM slots 0-7; B: rows are
 * FLASH catalog entries with slot = 8 + catalog index.  name is
 * the effective (registered) name, "" when unnamed.  hidden marks
 * a B: entry deleted via ATTRIB -R + DEL (invisible to name
 * resolution and DIR, still readable by slot number).  attrib_r
 * is 1 for a read-only B: file (default), 0 after ATTRIB -R;
 * A: rows carry 0. */
typedef struct {
    uint8_t drive;      /* SH_DRIVE_A / SH_DRIVE_B */
    uint8_t slot;       /* global slot: A 0-7, B 8+idx */
    char name[SH_NAME_MAX + 1]; /* effective name, "" if unnamed */
    uint32_t len;
    uint16_t sum;
    uint8_t type;       /* FC_TYPE_* */
    const uint8_t *data;
    uint8_t hidden;     /* B overlay hidden */
    uint8_t attrib_r;   /* B: 1=read-only(default), 0=ATTRIB -R; A: 0 */
} sh_file_t;

/* A parsed filespec.  drive/slot are -1 when unspecified. */
typedef struct {
    int drive;          /* -1 unspecified, else SH_DRIVE_* */
    int slot;           /* -1 none, else global slot */
    char name[SH_NAME_MAX + 1];
    bool drive_only;    /* "A:" / "B:" alone */
    bool empty;         /* empty string spec */
} sh_spec_t;

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

static inline char sh__upper(char c)
{
    if (c >= 'a' && c <= 'z')
        return (char)(c - 'a' + 'A');
    return c;
}

static inline bool sh__is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static inline void sh__copy_name(char out[SH_NAME_MAX + 1],
                                 const char *in)
{
    int i;
    for (i = 0; i < SH_NAME_MAX && in[i] != '\0'; i++)
        out[i] = in[i];
    out[i] = '\0';
}

static inline int sh__find_slot(const sh_file_t *f, int n, int slot)
{
    int i;
    for (i = 0; i < n; i++)
        if ((int)f[i].slot == slot)
            return i;
    return -1;
}

/* Real-name lookup within one drive; hidden rows do not exist
 * for name resolution. */
static inline int sh__find_name(const sh_file_t *f, int n, int drive,
                                const char *name)
{
    int i;
    for (i = 0; i < n; i++) {
        if ((int)f[i].drive != drive || f[i].hidden)
            continue;
        if (f[i].name[0] != '\0' && strcmp(f[i].name, name) == 0)
            return i;
    }
    return -1;
}

/* "SLOT" + decimal digits -> slot number (leading zeros allowed). */
static inline bool sh__pseudo_slot(const char *name, int *val_out)
{
    int v = 0;
    int i;
    if (name[0] != 'S' || name[1] != 'L' || name[2] != 'O' ||
        name[3] != 'T' || name[4] == '\0')
        return false;
    for (i = 4; name[i] != '\0'; i++) {
        if (!sh__is_digit(name[i]))
            return false;
        v = v * 10 + (name[i] - '0');
        if (v > 255)
            return false;
    }
    *val_out = v;
    return true;
}

static inline bool sh__has_magic(const sh_file_t *f, const char *magic)
{
    return f->data != NULL && f->len >= 4u &&
           memcmp(f->data, magic, 4) == 0;
}

/* ------------------------------------------------------------------ */
/* names and filespecs                                                 */
/* ------------------------------------------------------------------ */

/* Normalize a file name: 1-16 chars of [A-Za-z0-9._-], uppercased.
 * Wildcards, bad characters, empty and overlong names fail.
 * On failure out (when non-NULL) is set to "". */
static inline bool sh_normalize_name(const char *in,
                                     char out[SH_NAME_MAX + 1])
{
    char tmp[SH_NAME_MAX + 1];
    size_t n, i;
    if (out != NULL)
        out[0] = '\0';
    if (in == NULL || out == NULL)
        return false;
    n = strlen(in);
    if (n < 1 || n > (size_t)SH_NAME_MAX)
        return false;
    for (i = 0; i < n; i++) {
        char c = sh__upper(in[i]);
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-'))
            return false;
        tmp[i] = c;
    }
    tmp[n] = '\0';
    memcpy(out, tmp, n + 1);
    return true;
}

static inline bool sh_has_wildcard(const char *in)
{
    if (in == NULL)
        return false;
    return strchr(in, '*') != NULL || strchr(in, '?') != NULL;
}

/* ------------------------------------------------------------------ */
/* wildcards (Step 7)                                                  */
/* ------------------------------------------------------------------ */

/*
 * DOS-style wildcard matching over the shell's 1-16 char names.
 * A name or pattern is split at its FIRST '.' into a stem field
 * and an extension field (the extension is "" when there is no
 * dot).  Fields match with DOS FCB semantics:
 *   '*'  matches the rest of the field (any text, including
 *        none; pattern text after '*' in the field is ignored,
 *        as in DOS where '*' fills the field with '?')
 *   '?'  matches one character, or the end of the field (the
 *        trailing space padding of the DOS form)
 *   else the character must match exactly; a literal against
 *        an exhausted field fails
 * A pattern field that ends while name characters remain does
 * not match.  A pattern with no '.' matches any extension
 * (the DOS default, so "FOO" and "FOO*" match "FOO.BAS"); a
 * pattern ending in '.' matches only extensionless names.
 * Both inputs must already be normalized (sh_normalize_name /
 * sh_normalize_pattern).
 */

/* Normalize a wildcard pattern: 1-16 chars of [A-Za-z0-9._-*?],
 * uppercased.  On failure out (when non-NULL) is set to "". */
static inline bool sh_normalize_pattern(const char *in,
                                        char out[SH_NAME_MAX + 1])
{
    char tmp[SH_NAME_MAX + 1];
    size_t n, i;
    if (out != NULL)
        out[0] = '\0';
    if (in == NULL || out == NULL)
        return false;
    n = strlen(in);
    if (n < 1 || n > (size_t)SH_NAME_MAX)
        return false;
    for (i = 0; i < n; i++) {
        char c = sh__upper(in[i]);
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-' || c == '*' ||
              c == '?'))
            return false;
        tmp[i] = c;
    }
    tmp[n] = '\0';
    memcpy(out, tmp, n + 1);
    return true;
}

static inline void sh__split_name(const char *s, size_t *stem_len,
                                  const char **ext, size_t *ext_len,
                                  bool *has_dot)
{
    const char *dot = strchr(s, '.');
    if (dot == NULL) {
        *stem_len = strlen(s);
        *ext = s + *stem_len;
        *ext_len = 0;
        *has_dot = false;
    } else {
        *stem_len = (size_t)(dot - s);
        *ext = dot + 1;
        *ext_len = strlen(dot + 1);
        *has_dot = true;
    }
}

static inline bool sh__field_match(const char *pat, size_t plen,
                                   const char *name, size_t nlen)
{
    size_t pi = 0, ni = 0;
    while (pi < plen) {
        char pc = pat[pi++];
        if (pc == '*')
            return true;  /* rest of field: anything (DOS FCB) */
        if (pc == '?') {
            if (ni < nlen)
                ni++;  /* else: matches the trailing padding */
            continue;
        }
        if (ni >= nlen || name[ni] != pc)
            return false;
        ni++;
    }
    return ni == nlen;
}

static inline bool sh_wildcard_match(const char *pattern,
                                     const char *name)
{
    size_t ps, pe, ns, ne;
    const char *pext, *next;
    bool pdot, ndot;
    if (pattern == NULL || name == NULL)
        return false;
    sh__split_name(pattern, &ps, &pext, &pe, &pdot);
    sh__split_name(name, &ns, &next, &ne, &ndot);
    (void)ndot;
    if (!sh__field_match(pattern, ps, name, ns))
        return false;
    if (!pdot)
        return true;  /* no dot: any extension (DOS default) */
    return sh__field_match(pext, pe, next, ne);
}

/* A parsed pattern filespec: optional drive prefix + pattern.
 * Slot forms ("6:*.BAS") are not pattern specs. */
typedef struct {
    int drive;          /* -1 unspecified, else SH_DRIVE_* */
    char pattern[SH_NAME_MAX + 1];
} sh_pat_t;

static inline int sh_parse_pattern_spec(const char *s, sh_pat_t *out)
{
    const char *p;
    if (out == NULL)
        return SH_ERR_INVALID;
    out->drive = -1;
    out->pattern[0] = '\0';
    if (s == NULL)
        return SH_ERR_INVALID;
    p = s;
    if (p[0] != '\0' && p[1] == ':') {
        char d = sh__upper(p[0]);
        if (d == 'A')
            out->drive = SH_DRIVE_A;
        else if (d == 'B')
            out->drive = SH_DRIVE_B;
        else
            return SH_ERR_INVALID;
        p += 2;
    }
    if (!sh_normalize_pattern(p, out->pattern))
        return SH_ERR_INVALID;
    return SH_OK;
}

/* Convert a drive-local (or global, drive < 0) slot number to a
 * global slot, range-checked against the drive sizes. */
static inline bool sh__slot_convert(int drive, int v, int a_count,
                                    int b_count, int *gslot_out)
{
    if (drive == SH_DRIVE_A) {
        if (v < 0 || v >= a_count)
            return false;
        *gslot_out = v;
        return true;
    }
    if (drive == SH_DRIVE_B) {
        if (v < 0 || v >= b_count)
            return false;
        *gslot_out = 8 + v;
        return true;
    }
    if (v < 0 || v >= a_count + b_count)
        return false;
    *gslot_out = v;
    return true;
}

/*
 * Parse a filespec:
 *   ""                    -> empty
 *   "A:" / "B:"           -> drive_only (lowercase accepted)
 *   [drive:]digits        -> slot (drive-local digits become a
 *                            global slot; bare digits are global)
 *   [drive:]digits:name   -> slot + name
 *   [drive:]name          -> name
 * Digits are 1-2 chars; 3+ digit numbers, out-of-range slots and
 * bad names are SH_ERR_INVALID.  "$0" is not a filespec here (the
 * shell handles it before parsing).  a_count/b_count are the
 * drive sizes used for range checks (A slots, B catalog entries).
 */
static inline int sh_parse_filespec(const char *s, int a_count,
                                    int b_count, sh_spec_t *out)
{
    const char *p;
    const char *colon;
    int drive = -1;

    if (out == NULL)
        return SH_ERR_INVALID;
    out->drive = -1;
    out->slot = -1;
    out->name[0] = '\0';
    out->drive_only = false;
    out->empty = false;
    if (s == NULL)
        return SH_ERR_INVALID;
    if (a_count < 0)
        a_count = 0;
    if (b_count < 0)
        b_count = 0;
    if (s[0] == '\0') {
        out->empty = true;
        return SH_OK;
    }

    p = s;
    if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) &&
        p[1] == ':') {
        char d = sh__upper(p[0]);
        if (d == 'A')
            drive = SH_DRIVE_A;
        else if (d == 'B')
            drive = SH_DRIVE_B;
        else
            return SH_ERR_INVALID;
        p += 2;
        if (p[0] == '\0') {
            out->drive = drive;
            out->drive_only = true;
            return SH_OK;
        }
    }
    out->drive = drive;

    colon = strchr(p, ':');
    if (colon != NULL) {
        /* digits:name */
        size_t dn = (size_t)(colon - p);
        size_t i;
        int v = 0;
        int gslot;
        if (dn < 1 || dn > 2)
            return SH_ERR_INVALID;
        for (i = 0; i < dn; i++) {
            if (!sh__is_digit(p[i]))
                return SH_ERR_INVALID;
            v = v * 10 + (p[i] - '0');
        }
        if (!sh__slot_convert(drive, v, a_count, b_count, &gslot))
            return SH_ERR_INVALID;
        if (!sh_normalize_name(colon + 1, out->name))
            return SH_ERR_INVALID;
        out->slot = gslot;
        return SH_OK;
    }

    {
        size_t n = strlen(p);
        size_t i;
        bool all_digits = n >= 1;
        int v = 0;
        for (i = 0; i < n; i++) {
            if (!sh__is_digit(p[i])) {
                all_digits = false;
                break;
            }
            v = v * 10 + (p[i] - '0');
        }
        if (all_digits) {
            int gslot;
            if (n > 2)
                return SH_ERR_INVALID;
            if (!sh__slot_convert(drive, v, a_count, b_count, &gslot))
                return SH_ERR_INVALID;
            out->slot = gslot;
            return SH_OK;
        }
    }

    if (!sh_normalize_name(p, out->name))
        return SH_ERR_INVALID;
    return SH_OK;
}

/* ------------------------------------------------------------------ */
/* file-table queries                                                  */
/* ------------------------------------------------------------------ */

static inline bool sh_is_empty_slot(const sh_file_t *f)
{
    return f != NULL && f->name[0] == '\0' && f->len == 0u;
}

/* Is name already registered on drive (real names only)?  Hidden
 * B: rows count as nonexistent, so their names may be reused.
 * exclude_idx skips one row (-1 for none). */
static inline bool sh_name_taken(const sh_file_t *f, int n, int drive,
                                 const char *name, int exclude_idx)
{
    int i;
    if (f == NULL || n <= 0 || name == NULL || name[0] == '\0')
        return false;
    for (i = 0; i < n; i++) {
        if (i == exclude_idx || (int)f[i].drive != drive || f[i].hidden)
            continue;
        if (f[i].name[0] != '\0' && strcmp(f[i].name, name) == 0)
            return true;
    }
    return false;
}

/* Index of the first empty slot on drive, or -1. */
static inline int sh_find_empty(const sh_file_t *f, int n, int drive)
{
    int i;
    if (f == NULL || n <= 0)
        return -1;
    for (i = 0; i < n; i++)
        if ((int)f[i].drive == drive && sh_is_empty_slot(&f[i]))
            return i;
    return -1;
}

/* Display name: the real name, else SLOTn for an unnamed A: slot
 * holding data, else "". */
static inline void sh_display_name(const sh_file_t *f,
                                   char out[SH_NAME_MAX + 1])
{
    if (out == NULL)
        return;
    out[0] = '\0';
    if (f == NULL)
        return;
    if (f->name[0] != '\0') {
        sh__copy_name(out, f->name);
        return;
    }
    if ((int)f->drive == SH_DRIVE_A && f->len > 0u) {
        char rev[4];
        int v = (int)f->slot;
        int r = 0;
        int pos = 0;
        out[pos++] = 'S';
        out[pos++] = 'L';
        out[pos++] = 'O';
        out[pos++] = 'T';
        if (v == 0)
            rev[r++] = '0';
        while (v > 0) {
            rev[r++] = (char)('0' + v % 10);
            v /= 10;
        }
        while (r > 0)
            out[pos++] = rev[--r];
        out[pos] = '\0';
    }
}

/*
 * Does row i match pattern for name-resolution purposes?
 * Hidden and empty rows never match.  A named row matches on
 * its real name.  An unnamed A: row holding data matches on
 * its SLOTn pseudo-name, unless a real file of that name
 * exists on the drive (real names win, as in sh_resolve_read;
 * the shadowed row stays reachable by numeric slot spec).
 */
static inline bool sh_row_matches_pattern(const sh_file_t *f, int n,
                                          int i, const char *pattern)
{
    char disp[SH_NAME_MAX + 1];
    if (f == NULL || i < 0 || i >= n || pattern == NULL)
        return false;
    if (f[i].hidden || sh_is_empty_slot(&f[i]))
        return false;
    if (f[i].name[0] != '\0')
        return sh_wildcard_match(pattern, f[i].name);
    sh_display_name(&f[i], disp);
    if (disp[0] == '\0')
        return false;
    if (sh__find_name(f, n, (int)f[i].drive, disp) >= 0)
        return false;  /* pseudo-name shadowed by a real name */
    return sh_wildcard_match(pattern, disp);
}

/*
 * Collect the rows on drive matching pattern, in table order.
 * Up to max_out row indices are stored in idx_out (when
 * non-NULL); the return value is the total number of matches,
 * which may exceed max_out.  An invalid drive matches nothing.
 */
static inline int sh_collect_matches(const sh_file_t *f, int n,
                                     int drive, const char *pattern,
                                     int *idx_out, int max_out)
{
    int i, cnt = 0;
    if (f == NULL || n <= 0 || pattern == NULL)
        return 0;
    if (drive != SH_DRIVE_A && drive != SH_DRIVE_B)
        return 0;
    for (i = 0; i < n; i++) {
        if ((int)f[i].drive != drive)
            continue;
        if (!sh_row_matches_pattern(f, n, i, pattern))
            continue;
        if (idx_out != NULL && cnt < max_out)
            idx_out[cnt] = i;
        cnt++;
    }
    return cnt;
}

/* Map one field for REN: walk the new pattern field; '?' copies
 * the old character at the same position (nothing at padding),
 * '*' copies the rest of the old field, a literal replaces.
 * Positions advance in lockstep (DOS FCB rename semantics);
 * old characters past the new field's end are dropped.  The
 * output length never exceeds max(olen, nlen). */
static inline size_t sh__map_field(const char *oldf, size_t olen,
                                   const char *newf, size_t nlen,
                                   char *out)
{
    size_t oi = 0, oo = 0, ni;
    for (ni = 0; ni < nlen; ni++) {
        char c = newf[ni];
        if (c == '*') {
            while (oi < olen)
                out[oo++] = oldf[oi++];
            break;
        }
        if (c == '?') {
            if (oi < olen)
                out[oo++] = oldf[oi];
        } else {
            out[oo++] = c;
        }
        oi++;
    }
    return oo;
}

/*
 * Derive a REN destination name from old_name (a display name,
 * already normalized) and a new-name pattern (normalized by
 * sh_normalize_pattern), with DOS FCB stem mapping: the stem
 * field is mapped by sh__map_field; the extension is mapped
 * the same way when the pattern has a '.', and kept verbatim
 * when it has none.  Returns false, with out set to "", when
 * the mapped stem is empty or the result is not a valid name
 * (e.g. longer than SH_NAME_MAX).
 */
static inline bool sh_ren_map_name(const char *old_name,
                                   const char *new_pattern,
                                   char out[SH_NAME_MAX + 1])
{
    size_t os, oe, ns, ne, sl, el, tl;
    const char *oext, *next;
    bool odot, ndot;
    char stem[SH_NAME_MAX + 1];
    char ext[SH_NAME_MAX + 1];
    char tmp[2 * SH_NAME_MAX + 2];

    if (out == NULL)
        return false;
    out[0] = '\0';
    if (old_name == NULL || new_pattern == NULL)
        return false;
    sh__split_name(old_name, &os, &oext, &oe, &odot);
    sh__split_name(new_pattern, &ns, &next, &ne, &ndot);
    (void)odot;
    sl = sh__map_field(old_name, os, new_pattern, ns, stem);
    if (sl == 0)
        return false;
    if (ndot) {
        el = sh__map_field(oext, oe, next, ne, ext);
    } else {
        el = oe;
        memcpy(ext, oext, oe);
    }
    memcpy(tmp, stem, sl);
    tl = sl;
    if (el > 0) {
        tmp[tl++] = '.';
        memcpy(tmp + tl, ext, el);
        tl += el;
    }
    tmp[tl] = '\0';
    return sh_normalize_name(tmp, out);
}

/* ------------------------------------------------------------------ */
/* resolution                                                          */
/* ------------------------------------------------------------------ */

/*
 * Resolve a read target.  Slot specs address the slot directly
 * (hidden B: rows are reachable this way); a name alongside the
 * slot must match the real name or the SLOTn pseudo-name.  Name
 * specs search the spec drive (or cur_drive): real names first
 * (hidden excluded), then the SLOTn pseudo-name for unnamed A:
 * slots holding data.  Empty slots never resolve.
 * Returns SH_OK, SH_ERR_NOT_FOUND or SH_ERR_INVALID.
 */
static inline int sh_resolve_read(const sh_file_t *f, int n,
                                  const sh_spec_t *sp, int cur_drive,
                                  int *idx_out)
{
    if (sp == NULL || idx_out == NULL)
        return SH_ERR_INVALID;
    *idx_out = -1;
    if (sp->drive_only || sp->empty)
        return SH_ERR_INVALID;
    if (f == NULL || n <= 0)
        return SH_ERR_NOT_FOUND;

    if (sp->slot >= 0) {
        int i = sh__find_slot(f, n, sp->slot);
        if (i < 0)
            return SH_ERR_NOT_FOUND;
        if (sp->drive >= 0 && (int)f[i].drive != sp->drive)
            return SH_ERR_NOT_FOUND;
        if (sh_is_empty_slot(&f[i]))
            return SH_ERR_NOT_FOUND;
        if (sp->name[0] != '\0') {
            int v;
            if (strcmp(f[i].name, sp->name) == 0) {
                *idx_out = i;
                return SH_OK;
            }
            if ((int)f[i].drive == SH_DRIVE_A && f[i].name[0] == '\0' &&
                f[i].len > 0u && sh__pseudo_slot(sp->name, &v) &&
                v == (int)f[i].slot) {
                *idx_out = i;
                return SH_OK;
            }
            return SH_ERR_NOT_FOUND;
        }
        *idx_out = i;
        return SH_OK;
    }

    if (sp->name[0] != '\0') {
        int drive = sp->drive >= 0 ? sp->drive : cur_drive;
        int i, v, j;
        if (drive != SH_DRIVE_A && drive != SH_DRIVE_B)
            return SH_ERR_INVALID;
        i = sh__find_name(f, n, drive, sp->name);
        if (i >= 0) {
            *idx_out = i;
            return SH_OK;
        }
        if (drive == SH_DRIVE_A && sh__pseudo_slot(sp->name, &v)) {
            j = sh__find_slot(f, n, v);
            if (j >= 0 && (int)f[j].drive == SH_DRIVE_A &&
                f[j].name[0] == '\0' && f[j].len > 0u) {
                *idx_out = j;
                return SH_OK;
            }
        }
        return SH_ERR_NOT_FOUND;
    }

    return SH_ERR_INVALID;
}

/*
 * Resolve a write target on A:.  B: destinations (drive B, or a
 * global slot >= 8, or a bare name while cur_drive is B) are
 * SH_ERR_ACCESS.  A slot spec writes that slot; with a name the
 * name is registered (SH_ERR_DUP when another A: row holds it),
 * without one the slot keeps its current name.  A name spec
 * overwrites the same-named file, else takes the first empty
 * slot (SH_ERR_FULL when none).  drive_only A: is INVALID: the
 * shell fills in the destination name and calls again.
 * On SH_OK *idx_out is the row and name_out the name to register
 * ("" keeps an unnamed slot unnamed).
 */
static inline int sh_resolve_write(const sh_file_t *f, int n,
                                   const sh_spec_t *sp, int cur_drive,
                                   int *idx_out,
                                   char name_out[SH_NAME_MAX + 1])
{
    if (sp == NULL || idx_out == NULL || name_out == NULL)
        return SH_ERR_INVALID;
    *idx_out = -1;
    name_out[0] = '\0';
    if (sp->empty)
        return SH_ERR_INVALID;
    if (sp->drive == SH_DRIVE_B || sp->slot >= 8)
        return SH_ERR_ACCESS;
    if (sp->drive_only)
        return SH_ERR_INVALID;

    if (sp->slot >= 0) {
        int i;
        if (f == NULL || n <= 0)
            return SH_ERR_NOT_FOUND;
        i = sh__find_slot(f, n, sp->slot);
        if (i < 0)
            return SH_ERR_NOT_FOUND;
        if ((int)f[i].drive == SH_DRIVE_B)
            return SH_ERR_ACCESS;
        if (sp->name[0] != '\0') {
            if (sh_name_taken(f, n, SH_DRIVE_A, sp->name, i))
                return SH_ERR_DUP;
            sh__copy_name(name_out, sp->name);
        } else {
            sh__copy_name(name_out, f[i].name);
        }
        *idx_out = i;
        return SH_OK;
    }

    if (sp->name[0] != '\0') {
        int drive = sp->drive >= 0 ? sp->drive : cur_drive;
        int i, e;
        if (drive == SH_DRIVE_B)
            return SH_ERR_ACCESS;
        if (drive != SH_DRIVE_A)
            return SH_ERR_INVALID;
        if (f == NULL || n <= 0)
            return SH_ERR_FULL;
        i = sh__find_name(f, n, SH_DRIVE_A, sp->name);
        if (i >= 0) {
            *idx_out = i;
            sh__copy_name(name_out, sp->name);
            return SH_OK;
        }
        e = sh_find_empty(f, n, SH_DRIVE_A);
        if (e < 0)
            return SH_ERR_FULL;
        *idx_out = e;
        sh__copy_name(name_out, sp->name);
        return SH_OK;
    }

    return SH_ERR_INVALID;
}

/* ------------------------------------------------------------------ */
/* launch verification                                                 */
/* ------------------------------------------------------------------ */

#define SH_UNT_ARENA 98304u

/*
 * RVM_LOAD-compatible UNIT check: at least 36 bytes, BSD-sum
 * trailer over all but the last 2 bytes, MBC1 magic, declared
 * length (BE32 at +8) == len - 2, payload within the 98304-byte
 * unit arena.  Returns 0, else a reason code:
 * 1 short, 2 trailer, 3 magic, 4 declared length, 5 arena.
 */
static inline int sh_unt_verify(const uint8_t *d, uint32_t len)
{
    uint16_t trailer;
    if (d == NULL || len < 36u)
        return 1;
    trailer = (uint16_t)(((uint16_t)d[len - 2] << 8) |
                         (uint16_t)d[len - 1]);
    if (com_bsd_sum(d, len - 2u) != trailer)
        return 2;
    if (memcmp(d, "MBC1", 4) != 0)
        return 3;
    if (com_be32(d + 8) != len - 2u)
        return 4;
    if (len - 2u > SH_UNT_ARENA)
        return 5;
    return 0;
}

/*
 * Classify a file for launching by its name extension (text
 * after the last '.' of the real name) and, where the design
 * calls for it, its magic bytes.  On SH_OK *kind_out is
 * SH_LAUNCH_COM/UNT/BAS; for COM/UNT the off/plen outputs give
 * the payload to load (BAS carries 0/0: the caller prints the
 * compile guidance).  SH_ERR_VERIFY means the candidate looks
 * like a launchable file but failed verification (*vcode_out
 * is the com_verify code, negative, or the sh_unt_verify
 * reason, positive; 0 when no verifier ran).  SH_ERR_BADCMD
 * means not launchable at all (kind NONE).
 *
 * verify_on=false is the VERIFY OFF escape hatch: COM files
 * with an M68K header load their payload, other COM files of
 * 8+ bytes load raw at offset 0; UNT files load unchecked.
 * Extensionless files are sniffed (MBC1 -> UNT, M68K -> COM,
 * else raw COM when 8+ bytes).  A NULL data pointer with
 * len > 0 cannot be judged and yields SH_ERR_VERIFY.
 */
static inline int sh_classify_launch(const sh_file_t *f, bool verify_on,
                                     int *kind_out, uint32_t *off_out,
                                     uint32_t *plen_out, int *vcode_out)
{
    int kind = SH_LAUNCH_NONE;
    uint32_t off = 0;
    uint32_t plen = 0;
    int vcode = 0;
    int rc = SH_ERR_BADCMD;
    const char *dot;
    const char *ext;

    if (f == NULL)
        goto done;
    if (f->data == NULL && f->len > 0u) {
        rc = SH_ERR_VERIFY;
        goto done;
    }

    dot = strrchr(f->name, '.');
    ext = dot != NULL ? dot + 1 : NULL;

    if (ext != NULL && strcmp(ext, "COM") == 0) {
        if (verify_on) {
            uint32_t p = 0;
            int v = com_verify(f->data, f->len, &p);
            if (v == 0) {
                kind = SH_LAUNCH_COM;
                off = COM_HEADER_LEN;
                plen = p;
                rc = SH_OK;
            } else {
                vcode = v;
                rc = SH_ERR_VERIFY;
            }
        } else if (sh__has_magic(f, "M68K")) {
            if (f->len < COM_HEADER_LEN) {
                rc = SH_ERR_VERIFY;
            } else {
                kind = SH_LAUNCH_COM;
                off = COM_HEADER_LEN;
                plen = f->len - COM_HEADER_LEN;
                rc = SH_OK;
            }
        } else if (f->len >= 8u) {
            kind = SH_LAUNCH_COM;
            off = 0;
            plen = f->len;
            rc = SH_OK;
        } else {
            rc = SH_ERR_VERIFY;
        }
    } else if (ext != NULL &&
               (strcmp(ext, "UNT") == 0 || strcmp(ext, "UNIT") == 0)) {
        if (verify_on) {
            int v = sh_unt_verify(f->data, f->len);
            if (v == 0) {
                kind = SH_LAUNCH_UNT;
                off = 0;
                plen = f->len;
                rc = SH_OK;
            } else {
                vcode = v;
                rc = SH_ERR_VERIFY;
            }
        } else if (f->len > 0u) {
            kind = SH_LAUNCH_UNT;
            off = 0;
            plen = f->len;
            rc = SH_OK;
        } else {
            rc = SH_ERR_VERIFY;
        }
    } else if (ext != NULL && strcmp(ext, "BAS") == 0) {
        kind = SH_LAUNCH_BAS;
        rc = SH_OK;
    } else if (ext == NULL) {
        if (verify_on) {
            int uv = sh_unt_verify(f->data, f->len);
            if (uv == 0) {
                kind = SH_LAUNCH_UNT;
                off = 0;
                plen = f->len;
                rc = SH_OK;
            } else if (sh__has_magic(f, "MBC1")) {
                vcode = uv;
                rc = SH_ERR_VERIFY;
            } else {
                uint32_t p = 0;
                int cv = com_verify(f->data, f->len, &p);
                if (cv == 0) {
                    kind = SH_LAUNCH_COM;
                    off = COM_HEADER_LEN;
                    plen = p;
                    rc = SH_OK;
                } else if (sh__has_magic(f, "M68K")) {
                    vcode = cv;
                    rc = SH_ERR_VERIFY;
                } else {
                    rc = SH_ERR_BADCMD;
                }
            }
        } else if (sh__has_magic(f, "MBC1")) {
            kind = SH_LAUNCH_UNT;
            off = 0;
            plen = f->len;
            rc = SH_OK;
        } else if (sh__has_magic(f, "M68K")) {
            if (f->len < COM_HEADER_LEN) {
                rc = SH_ERR_VERIFY;
            } else {
                kind = SH_LAUNCH_COM;
                off = COM_HEADER_LEN;
                plen = f->len - COM_HEADER_LEN;
                rc = SH_OK;
            }
        } else if (f->len >= 8u) {
            kind = SH_LAUNCH_COM;
            off = 0;
            plen = f->len;
            rc = SH_OK;
        } else {
            rc = SH_ERR_BADCMD;
        }
    } else {
        rc = SH_ERR_BADCMD;
    }

done:
    if (kind_out != NULL)
        *kind_out = kind;
    if (off_out != NULL)
        *off_out = off;
    if (plen_out != NULL)
        *plen_out = plen;
    if (vcode_out != NULL)
        *vcode_out = vcode;
    return rc;
}

/* Build name+suffix into cand; false when it exceeds SH_NAME_MAX. */
static inline bool sh__candidate(const char *name, const char *suffix,
                                 char cand[SH_NAME_MAX + 1])
{
    size_t nl = strlen(name);
    size_t sl = strlen(suffix);
    if (nl + sl > (size_t)SH_NAME_MAX)
        return false;
    memcpy(cand, name, nl);
    memcpy(cand + nl, suffix, sl + 1);
    return true;
}

/*
 * Bare-name launch search.  token is the raw command token; an
 * "A:"/"B:" prefix restricts the search to that drive, else the
 * drives are tried in path[0], path[1] order.  A token with a
 * '.' names the file directly.  Without one, each drive is
 * probed for NAME.COM, then NAME.UNT, then NAME itself; the
 * first existing candidate is classified and its verdict stands
 * (a verification failure does not fall through to the next
 * candidate).  When no candidate exists anywhere, NAME.BAS is
 * probed so the shell can print the compile guidance.
 * Hidden rows never match.  *idx_out is the selected row
 * whenever one was found (including verification failures),
 * else -1.  Wildcard tokens are SH_ERR_INVALID (the Step 7
 * wildcard layer intercepts them before this call); tokens that
 * fail name normalization are SH_ERR_BADCMD.
 */
static inline int sh_bare_search(const sh_file_t *f, int n,
                                 const char *token, const int path[2],
                                 bool verify_on, int *idx_out,
                                 int *kind_out, uint32_t *off_out,
                                 uint32_t *plen_out, int *vcode_out)
{
    const char *np;
    int fixed = -1;
    int drives[2];
    int nd = 0;
    int d;
    char name[SH_NAME_MAX + 1];
    char cand[SH_NAME_MAX + 1];

    if (idx_out != NULL)
        *idx_out = -1;
    if (kind_out != NULL)
        *kind_out = SH_LAUNCH_NONE;
    if (off_out != NULL)
        *off_out = 0;
    if (plen_out != NULL)
        *plen_out = 0;
    if (vcode_out != NULL)
        *vcode_out = 0;
    if (token == NULL)
        return SH_ERR_BADCMD;

    np = token;
    if (np[0] != '\0' && np[1] == ':') {
        char c = sh__upper(np[0]);
        if (c == 'A' || c == 'B') {
            fixed = c == 'A' ? SH_DRIVE_A : SH_DRIVE_B;
            np += 2;
        }
    }
    if (sh_has_wildcard(np))
        return SH_ERR_INVALID;
    if (!sh_normalize_name(np, name))
        return SH_ERR_BADCMD;

    if (fixed >= 0) {
        drives[nd++] = fixed;
    } else {
        int k;
        if (path == NULL)
            return SH_ERR_BADCMD;
        for (k = 0; k < 2; k++)
            if (path[k] == SH_DRIVE_A || path[k] == SH_DRIVE_B)
                drives[nd++] = path[k];
        if (nd == 0)
            return SH_ERR_BADCMD;
    }
    if (f == NULL || n <= 0)
        return SH_ERR_BADCMD;

    if (strchr(name, '.') != NULL) {
        for (d = 0; d < nd; d++) {
            int i = sh__find_name(f, n, drives[d], name);
            if (i >= 0) {
                if (idx_out != NULL)
                    *idx_out = i;
                return sh_classify_launch(&f[i], verify_on, kind_out,
                                          off_out, plen_out, vcode_out);
            }
        }
        return SH_ERR_BADCMD;
    }

    for (d = 0; d < nd; d++) {
        static const char *const suffixes[3] = { ".COM", ".UNT", "" };
        int s;
        for (s = 0; s < 3; s++) {
            int i;
            if (!sh__candidate(name, suffixes[s], cand))
                continue;
            i = sh__find_name(f, n, drives[d], cand);
            if (i >= 0) {
                if (idx_out != NULL)
                    *idx_out = i;
                return sh_classify_launch(&f[i], verify_on, kind_out,
                                          off_out, plen_out, vcode_out);
            }
        }
    }

    if (sh__candidate(name, ".BAS", cand)) {
        for (d = 0; d < nd; d++) {
            int i = sh__find_name(f, n, drives[d], cand);
            if (i >= 0) {
                if (idx_out != NULL)
                    *idx_out = i;
                if (kind_out != NULL)
                    *kind_out = SH_LAUNCH_BAS;
                return SH_OK;
            }
        }
    }
    return SH_ERR_BADCMD;
}

/* ------------------------------------------------------------------ */
/* COMPILE / RUN / BUILD pipeline                                      */
/* ------------------------------------------------------------------ */

/*
 * Pipeline states for the shell's AUTO executions (design
 * section 6).  The shell owns the state variable: SH_PIPE_IDLE
 * while no pipeline AUTO run is outstanding, SH_PIPE_COMPILE
 * while BCOMP.UNT runs against the source staged in slot6,
 * SH_PIPE_RUN while a UNIT runs under RUN (or the RUN half of
 * BUILD).  COM sessions (manual E/M/R/V, bare .COM launches)
 * never enter a pipeline state; their STAT is ignored.
 */
typedef enum {
    SH_PIPE_IDLE = 0,
    SH_PIPE_COMPILE = 1,
    SH_PIPE_RUN = 2
} sh_pipe_state_t;

/*
 * What the shell does when an AUTO run returns:
 *   SH_PIPE_ACT_NONE       nothing (no pipeline run outstanding)
 *   SH_PIPE_ACT_DONE_OK    pipeline finished successfully
 *   SH_PIPE_ACT_DONE_FAIL  compile failed: print COMPILE FAILED,
 *                          destination slot left untouched
 *   SH_PIPE_ACT_LAUNCH_RUN compile succeeded under BUILD: do the
 *                          DONE_OK handling (copy slot7 to the
 *                          destination, print size/sum), then
 *                          stage the UNIT and AUTO-run it with
 *                          the state set to SH_PIPE_RUN
 */
typedef enum {
    SH_PIPE_ACT_NONE = 0,
    SH_PIPE_ACT_DONE_OK = 1,
    SH_PIPE_ACT_DONE_FAIL = 2,
    SH_PIPE_ACT_LAUNCH_RUN = 3
} sh_pipe_action_t;

/*
 * Judge an AUTO return.  stat is the RVMSTAT value left by the
 * run (0 normal END, 1 load failure, 2 abnormal stop; the shell
 * presets 2 before launch).  verify_ok is the caller's slot7
 * verdict after a compile run: sh_unt_verify(slot7) == 0 (MBC1
 * + declared length + BSD trailer).  Compile verification runs
 * always, independent of the VERIFY ON/OFF setting.  build is
 * true when the COMPILE was issued as BUILD.
 *
 * COMPILE succeeds only on (stat == 0 && verify_ok):
 *   - verify_ok alone is not enough.  When BCOMP fails to load
 *     (stat 1) or stops abnormally before writing its output
 *     (stat 2), slot7 still holds the staged BCOMP.UNT copy,
 *     which is itself a valid UNIT and passes sh_unt_verify;
 *     a verify-only judgement would report a false success and
 *     copy the compiler over the destination.
 *   - stat 0 alone is not enough either: a truncated or
 *     corrupted output UNIT fails the trailer check.
 *   - No sum comparison is made: recompiling BCOMP.BAS yields
 *     a UNIT whose sum equals the previous one, and that is a
 *     success.  This function therefore takes no sum at all.
 * On success the caller copies slot7 to the destination and
 * prints its size and sum; on failure it prints COMPILE FAILED
 * and does not touch the destination.  BUILD chains into RUN
 * only on success (SH_PIPE_ACT_LAUNCH_RUN); on failure RUN is
 * not launched.
 *
 * RUN always ends DONE_OK: the program's stat is display-only
 * (an abnormal stop was already reported on screen by the
 * RVM), never a shell failure.  verify_ok and build are
 * ignored for RUN.  IDLE returns NONE whatever the inputs, so
 * a stray return outside a pipeline run does nothing.
 */
static inline sh_pipe_action_t sh_pipe_on_return(sh_pipe_state_t st,
                                                  int stat,
                                                  bool verify_ok,
                                                  bool build)
{
    switch (st) {
    case SH_PIPE_COMPILE:
        if (stat == 0 && verify_ok)
            return build ? SH_PIPE_ACT_LAUNCH_RUN
                         : SH_PIPE_ACT_DONE_OK;
        return SH_PIPE_ACT_DONE_FAIL;
    case SH_PIPE_RUN:
        return SH_PIPE_ACT_DONE_OK;
    case SH_PIPE_IDLE:
    default:
        return SH_PIPE_ACT_NONE;
    }
}

/*
 * Whether to print the STAT line after an AUTO return: only
 * under /V (VERBOSE).  This gates the STAT line alone; the
 * COMPILE outcome display (destination size/sum on success,
 * COMPILE FAILED on failure) is driven by the
 * sh_pipe_on_return action and is always shown.
 */
static inline bool sh_pipe_show_stat(bool verbose)
{
    return verbose;
}

/*
 * Derive the default COMPILE destination name from the source
 * display name (a sh_display_name result, already normalized):
 * the stem is the text before the last '.', or the whole name
 * when there is no '.', truncated to SH_NAME_MAX - 4 (12)
 * characters, with ".UNT" appended, so the result is at most
 * SH_NAME_MAX (16) characters.  "FOO.BAS" -> "FOO.UNT",
 * "FOO" -> "FOO.UNT", "A.B.C" -> "A.B.UNT".  The stem is
 * copied verbatim; no case folding is done here.
 *
 * Returns false, with out set to "", when src_display is NULL
 * or empty or the stem is empty (".BAS", ".").  out must have
 * room for SH_NAME_MAX + 1 bytes; a NULL out returns false.
 * The caller resolves the derived name with sh_resolve_write
 * (an existing same-named file is overwritten, an unknown
 * name takes the first empty slot).
 */
static inline bool sh_compile_dst_name(const char *src_display,
                                       char *out)
{
    const char *dot;
    size_t stem_len;
    size_t keep;

    if (out == NULL)
        return false;
    out[0] = '\0';
    if (src_display == NULL || src_display[0] == '\0')
        return false;
    dot = strrchr(src_display, '.');
    stem_len = dot != NULL ? (size_t)(dot - src_display)
                           : strlen(src_display);
    if (stem_len == 0)
        return false;
    keep = stem_len > (size_t)(SH_NAME_MAX - 4)
               ? (size_t)(SH_NAME_MAX - 4)
               : stem_len;
    /* A stem ending in '.' (from truncation or the source name)
     * would give "..UNT"; drop trailing dots. */
    while (keep > 0 && src_display[keep - 1] == '.')
        keep--;
    if (keep == 0)
        return false;
    memcpy(out, src_display, keep);
    memcpy(out + keep, ".UNT", 5);
    return true;
}

/* ------------------------------------------------------------------ */
/* DIR formatting                                                      */
/* ------------------------------------------------------------------ */

/*
 * Emit a DIR listing, one line per emit call (no newline in the
 * line).  Returns the number of files displayed.
 *
 * slot_face=true is the bench face: every row in scope in the
 * legacy "%2d %-17s%7lu %s" form (slot, name or "-", length,
 * RW/R-, plus " %04X" sum when len > 0), empty and hidden rows
 * included.  Otherwise each drive gets a DOS section:
 *   " Volume in drive A is PSRAM" / "... B is FLASH"
 *   " Directory of A:\" (or B:\)
 *   "" (blank line)
 *   file lines "%-17s%7lu %04X %2d" (bare slot number) over
 *   display names, skipping
 *   empty slots and hidden rows
 *   "        %d file(s)" (+ "      %d slot(s) free" on A:,
 *   + " (modified)" on B: when b_modified)
 * wide=true replaces file lines with display names in 18-char
 * fields, 4 per line (trailing spaces trimmed).  name_filter
 * (already normalized) restricts the listing: with
 * pattern_mode=false to rows whose real name equals it, with
 * pattern_mode=true to rows matching it as a wildcard pattern
 * (sh_row_matches_pattern: display names, SLOTn pseudo-names
 * included under the real-name-wins rule).  Sections without a
 * match are omitted, and zero matches emit nothing at all;
 * the footer file count is the match count while the A: free
 * slot count stays the whole-drive figure.  On the slot face
 * only pattern_mode filters (against display names, hidden
 * and empty rows included as displayed); an exact name_filter
 * is ignored there.  drive_filter 0/1 selects one drive; any
 * other value lists A: then B:.
 */
static inline bool sh__dir_filter_ok(const sh_file_t *f, int n, int i,
                                     const char *filter,
                                     bool pattern_mode)
{
    if (filter == NULL)
        return true;
    if (pattern_mode)
        return sh_row_matches_pattern(f, n, i, filter);
    return strcmp(f[i].name, filter) == 0;
}

static inline int sh_format_dir(const sh_file_t *f, int n,
                                int drive_filter,
                                const char *name_filter,
                                bool pattern_mode, bool wide,
                                bool slot_face, bool b_modified,
                                void (*emit)(const char *line, void *ctx),
                                void *ctx)
{
    char line[128];
    int i, d;

    if (emit == NULL)
        return 0;
    if (f == NULL || n < 0)
        n = 0;

    if (slot_face) {
        int cnt = 0;
        for (i = 0; i < n; i++) {
            const char *rw;
            int w;
            if (drive_filter == SH_DRIVE_A || drive_filter == SH_DRIVE_B) {
                if ((int)f[i].drive != drive_filter)
                    continue;
            }
            if (pattern_mode && name_filter != NULL) {
                char disp[SH_NAME_MAX + 1];
                sh_display_name(&f[i], disp);
                if (!sh_wildcard_match(name_filter, disp))
                    continue;
            }
            rw = f[i].attrib_r ? "R-" : "RW";
            w = snprintf(line, sizeof(line), "%2d %-17s%7lu %s",
                         (int)f[i].slot,
                         f[i].name[0] != '\0' ? f[i].name : "-",
                         (unsigned long)f[i].len, rw);
            if (f[i].len > 0u && w > 0 && (size_t)w < sizeof(line))
                snprintf(line + w, sizeof(line) - (size_t)w, " %04X",
                         (unsigned)f[i].sum);
            emit(line, ctx);
            cnt++;
        }
        return cnt;
    }

    {
        int want[2];
        int cnt[2] = { 0, 0 };
        int free_a = 0;
        int total = 0;

        want[SH_DRIVE_A] = drive_filter != SH_DRIVE_B;
        want[SH_DRIVE_B] = drive_filter != SH_DRIVE_A;

        for (i = 0; i < n; i++) {
            if ((int)f[i].drive == SH_DRIVE_A && sh_is_empty_slot(&f[i]))
                free_a++;
        }
        for (d = 0; d < 2; d++) {
            if (!want[d])
                continue;
            for (i = 0; i < n; i++) {
                if ((int)f[i].drive != d || f[i].hidden ||
                    sh_is_empty_slot(&f[i]))
                    continue;
                if (!sh__dir_filter_ok(f, n, i, name_filter,
                                       pattern_mode))
                    continue;
                cnt[d]++;
            }
        }
        if (name_filter != NULL && cnt[0] + cnt[1] == 0)
            return 0;

        for (d = 0; d < 2; d++) {
            int shown = 0;
            if (!want[d])
                continue;
            if (name_filter != NULL && cnt[d] == 0)
                continue;
            snprintf(line, sizeof(line), " Volume in drive %c is %s",
                     d == SH_DRIVE_A ? 'A' : 'B',
                     d == SH_DRIVE_A ? "PSRAM" : "FLASH");
            emit(line, ctx);
            snprintf(line, sizeof(line), " Directory of %c:\\",
                     d == SH_DRIVE_A ? 'A' : 'B');
            emit(line, ctx);
            emit("", ctx);

            if (wide) {
                int pos = 0;
                int per = 0;
                line[0] = '\0';
                for (i = 0; i < n; i++) {
                    char disp[SH_NAME_MAX + 1];
                    int w;
                    if ((int)f[i].drive != d || f[i].hidden ||
                        sh_is_empty_slot(&f[i]))
                        continue;
                    if (!sh__dir_filter_ok(f, n, i, name_filter,
                                           pattern_mode))
                        continue;
                    sh_display_name(&f[i], disp);
                    w = snprintf(line + pos, sizeof(line) - (size_t)pos,
                                 "%-18s", disp);
                    if (w > 0)
                        pos += w;
                    if (pos >= (int)sizeof(line) - 1)
                        pos = (int)sizeof(line) - 1;
                    per++;
                    shown++;
                    if (per == 4) {
                        while (pos > 0 && line[pos - 1] == ' ')
                            pos--;
                        line[pos] = '\0';
                        emit(line, ctx);
                        pos = 0;
                        per = 0;
                        line[0] = '\0';
                    }
                }
                if (per > 0) {
                    while (pos > 0 && line[pos - 1] == ' ')
                        pos--;
                    line[pos] = '\0';
                    emit(line, ctx);
                }
            } else {
                for (i = 0; i < n; i++) {
                    char disp[SH_NAME_MAX + 1];
                    if ((int)f[i].drive != d || f[i].hidden ||
                        sh_is_empty_slot(&f[i]))
                        continue;
                    if (!sh__dir_filter_ok(f, n, i, name_filter,
                                           pattern_mode))
                        continue;
                    sh_display_name(&f[i], disp);
                    snprintf(line, sizeof(line), "%-17s%7lu %04X %2d",
                             disp, (unsigned long)f[i].len,
                             (unsigned)f[i].sum, (int)f[i].slot);
                    emit(line, ctx);
                    shown++;
                }
            }

            if (d == SH_DRIVE_A) {
                snprintf(line, sizeof(line),
                         "        %d file(s)      %d slot(s) free",
                         shown, free_a);
            } else {
                snprintf(line, sizeof(line), "        %d file(s)%s",
                         shown, b_modified ? " (modified)" : "");
            }
            emit(line, ctx);
            total += shown;
        }
        return total;
    }
}

/* ------------------------------------------------------------------ */
/* uuencode / uudecode                                                 */
/* ------------------------------------------------------------------ */

/*
 * Emit a uuencode stream: "begin 644 <name>", data lines of at
 * most 45 bytes, "`", "end".  Zero-valued 6-bit groups are
 * written as '`' (the decoder below accepts both forms).  An
 * empty/NULL name becomes "file"; NULL data encodes as empty.
 */
static inline void sh_uu_encode(const uint8_t *data, uint32_t len,
                                const char *name,
                                void (*emit)(const char *line, void *ctx),
                                void *ctx)
{
    char line[176];
    uint32_t off;

    if (emit == NULL)
        return;
    snprintf(line, sizeof(line), "begin 644 %s",
             name != NULL && name[0] != '\0' ? name : "file");
    emit(line, ctx);
    if (data != NULL) {
        for (off = 0; off < len; off += 45u) {
            uint32_t chunk = len - off;
            uint32_t j;
            int pos;
            char uline[64];
            if (chunk > 45u)
                chunk = 45u;
            uline[0] = (char)(' ' + (int)chunk);
            pos = 1;
            for (j = 0; j < chunk; j += 3u) {
                uint8_t b0 = data[off + j];
                uint8_t b1 = j + 1u < chunk ? data[off + j + 1u] : 0u;
                uint8_t b2 = j + 2u < chunk ? data[off + j + 2u] : 0u;
                uint8_t v[4];
                int k;
                v[0] = (uint8_t)(b0 >> 2);
                v[1] = (uint8_t)(((b0 << 4) | (b1 >> 4)) & 63u);
                v[2] = (uint8_t)(((b1 << 2) | (b2 >> 6)) & 63u);
                v[3] = (uint8_t)(b2 & 63u);
                for (k = 0; k < 4; k++)
                    uline[pos++] = v[k] != 0u ? (char)(' ' + v[k]) : '`';
            }
            uline[pos] = '\0';
            emit(uline, ctx);
        }
    }
    emit("`", ctx);
    emit("end", ctx);
}

/*
 * Streaming uudecode, ported from the firmware portable block
 * (uud_t in EMUC68000-PGA2350B.c): feed one character at a
 * time, decoded bytes go to sink.  "begin"/"end" lines are
 * skipped; done is set by a zero-length ("`") line or, when
 * expected != 0, once that many bytes have been emitted and a
 * new line starts.  Callers set u.expected after init when the
 * byte count is known (0 = unknown).
 */
typedef void (*sh_uud_sink_t)(uint8_t b, void *ctx);

typedef struct {
    int state;          /* 0=line start, 1=groups, 2=eol wait, 3=skip */
    int line_left;      /* bytes left to emit on this line */
    uint8_t grp[4];
    int ng;             /* chars in current group */
    uint32_t emitted;   /* total bytes emitted */
    uint32_t expected;  /* 0 = unknown */
    bool done;
} sh_uud_t;

static inline void sh_uud_init(sh_uud_t *u)
{
    memset(u, 0, sizeof(*u));
}

static inline void sh_uud_feed(sh_uud_t *u, char ch,
                               sh_uud_sink_t sink, void *ctx)
{
    uint8_t c = (uint8_t)ch;
    if (u->done)
        return;
    switch (u->state) {
    case 0:  /* line start */
        if (c == '\r' || c == '\n')
            return;  /* blank line */
        if (u->expected != 0u && u->emitted >= u->expected) {
            u->done = true;
            return;
        }
        if (c == '`') {  /* zero-length line = end of data */
            u->done = true;
            u->state = 3;
            return;
        }
        if (c < ' ' || c > '_') {  /* "begin "/"end" style lines */
            u->state = 3;
            return;
        }
        u->line_left = (int)c - ' ';
        if (u->line_left == 0) {
            u->done = true;
            return;
        }
        u->ng = 0;
        u->state = 1;
        return;
    case 1:  /* groups: 4 chars -> 3 bytes */
        if (c == '\n' || c == '\r') {  /* short line: resync */
            u->state = 0;
            return;
        }
        u->grp[u->ng++] = (uint8_t)((c - ' ') & 63);
        if (u->ng == 4) {
            uint8_t b0 = (uint8_t)((u->grp[0] << 2) | (u->grp[1] >> 4));
            uint8_t b1 = (uint8_t)((u->grp[1] << 4) | (u->grp[2] >> 2));
            uint8_t b2 = (uint8_t)((u->grp[2] << 6) | u->grp[3]);
            int emitn = u->line_left >= 3 ? 3 : u->line_left;
            if (emitn > 0) {
                sink(b0, ctx);
                u->emitted++;
            }
            if (emitn > 1) {
                sink(b1, ctx);
                u->emitted++;
            }
            if (emitn > 2) {
                sink(b2, ctx);
                u->emitted++;
            }
            u->line_left -= emitn;
            u->ng = 0;
            if (u->line_left == 0)
                u->state = 2;
        }
        return;
    case 2:  /* wait for end of line */
        if (c == '\n' || c == '\r')
            u->state = 0;
        return;
    default:  /* 3: skip line */
        if (c == '\n' || c == '\r')
            u->state = 0;
        return;
    }
}

/* ------------------------------------------------------------------ */
/* DUMP line                                                           */
/* ------------------------------------------------------------------ */

/*
 * Format one 16-byte DUMP line for data[off..len):
 * "%04X  " + hex ("%02X " per byte, 3 spaces per missing byte,
 * one extra space after the 8th) + " |" + ASCII (printable as
 * is, '.' otherwise, space for missing bytes) + "|".
 * The result is NUL-terminated within cap (truncated if needed).
 */
static inline void sh_format_dump_line(const uint8_t *data, uint32_t len,
                                       uint32_t off, char *buf,
                                       size_t cap)
{
    char tmp[128];
    int pos = 0;
    uint32_t n = 0;
    int i;
    size_t tl;

    if (buf == NULL || cap == 0)
        return;
    if (data != NULL && off < len) {
        n = len - off;
        if (n > 16u)
            n = 16u;
    }
    pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "%04X  ",
                    (unsigned)off);
    for (i = 0; i < 16; i++) {
        if ((uint32_t)i < n)
            pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos,
                            "%02X ", (unsigned)data[off + (uint32_t)i]);
        else
            pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, "   ");
        if (i == 7)
            pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, " ");
    }
    pos += snprintf(tmp + pos, sizeof(tmp) - (size_t)pos, " |");
    for (i = 0; i < 16; i++) {
        char c = ' ';
        if ((uint32_t)i < n) {
            uint8_t b = data[off + (uint32_t)i];
            c = b >= 0x20u && b <= 0x7Eu ? (char)b : '.';
        }
        tmp[pos++] = c;
    }
    tmp[pos++] = '|';
    tmp[pos] = '\0';

    tl = strlen(tmp);
    if (tl >= cap)
        tl = cap - 1;
    memcpy(buf, tmp, tl);
    buf[tl] = '\0';
}

/* ------------------------------------------------------------------ */
/* command-line editor                                                 */
/* ------------------------------------------------------------------ */

#define SH_LE_CAP 80
#define SH_LE_HIST 8

enum {
    SH_LE_NONE = 0,
    SH_LE_REDRAW = 1,
    SH_LE_ACCEPT = 2,
    SH_LE_CANCEL = 3
};

/*
 * Line-editor state.  buf[0..len) is the line being edited,
 * cur the cursor index (0..len).  hist[0..hist_n) holds
 * accepted lines, oldest first; hist_idx is -1 while editing
 * the current line, else the history entry on display.  draft
 * preserves the in-progress line while browsing history.
 * esc/csi_num track escape-sequence parsing (esc: 0 normal,
 * 1 ESC seen, 2 CSI, 3 SS3; csi_num: accumulated CSI number,
 * -1 none).  csi_num == -2 with esc == 0 is an internal
 * marker: the previous feed accepted a line, which stays in
 * buf for the caller to read; the next feed starts a fresh
 * line before processing its character.
 */
typedef struct {
    char buf[SH_LE_CAP];
    int len;
    int cur;
    char hist[SH_LE_HIST][SH_LE_CAP];
    int hist_n;
    int hist_idx;       /* -1 = editing current line */
    char draft[SH_LE_CAP];
    int esc;            /* 0 normal, 1 ESC, 2 CSI, 3 SS3 */
    int csi_num;        /* CSI number accumulator, -1 = none */
} sh_le_t;

static inline void sh_le_init(sh_le_t *le)
{
    memset(le, 0, sizeof(*le));
    le->hist_idx = -1;
    le->csi_num = -1;
}

static inline void sh__le_load(sh_le_t *le, const char *src)
{
    strcpy(le->buf, src);
    le->len = (int)strlen(le->buf);
    le->cur = le->len;
}

static inline void sh__le_edited(sh_le_t *le)
{
    /* Editing a recalled history line turns it into the draft;
     * the stored history entry is not modified. */
    if (le->hist_idx >= 0)
        le->hist_idx = -1;
}

static inline int sh__le_up(sh_le_t *le)
{
    if (le->hist_n == 0)
        return SH_LE_NONE;
    if (le->hist_idx < 0) {
        strcpy(le->draft, le->buf);
        le->hist_idx = le->hist_n - 1;
        sh__le_load(le, le->hist[le->hist_idx]);
        return SH_LE_REDRAW;
    }
    if (le->hist_idx > 0) {
        le->hist_idx--;
        sh__le_load(le, le->hist[le->hist_idx]);
        return SH_LE_REDRAW;
    }
    return SH_LE_NONE;
}

static inline int sh__le_down(sh_le_t *le)
{
    if (le->hist_idx < 0)
        return SH_LE_NONE;
    if (le->hist_idx < le->hist_n - 1) {
        le->hist_idx++;
        sh__le_load(le, le->hist[le->hist_idx]);
        return SH_LE_REDRAW;
    }
    le->hist_idx = -1;
    sh__le_load(le, le->draft);
    return SH_LE_REDRAW;
}

static inline int sh__le_left(sh_le_t *le)
{
    if (le->cur <= 0)
        return SH_LE_NONE;
    le->cur--;
    return SH_LE_REDRAW;
}

static inline int sh__le_right(sh_le_t *le)
{
    if (le->cur >= le->len)
        return SH_LE_NONE;
    le->cur++;
    return SH_LE_REDRAW;
}

static inline int sh__le_home(sh_le_t *le)
{
    if (le->cur == 0)
        return SH_LE_NONE;
    le->cur = 0;
    return SH_LE_REDRAW;
}

static inline int sh__le_end(sh_le_t *le)
{
    if (le->cur == le->len)
        return SH_LE_NONE;
    le->cur = le->len;
    return SH_LE_REDRAW;
}

static inline int sh__le_delete(sh_le_t *le)
{
    if (le->cur >= le->len)
        return SH_LE_NONE;
    memmove(le->buf + le->cur, le->buf + le->cur + 1,
            (size_t)(le->len - le->cur - 1));
    le->len--;
    le->buf[le->len] = '\0';
    sh__le_edited(le);
    return SH_LE_REDRAW;
}

static inline int sh__le_accept(sh_le_t *le)
{
    if (le->len > 0) {
        bool dup = le->hist_n > 0 &&
                   strcmp(le->buf, le->hist[le->hist_n - 1]) == 0;
        if (!dup) {
            if (le->hist_n == SH_LE_HIST) {
                memmove(&le->hist[0], &le->hist[1],
                        sizeof(le->hist) - sizeof(le->hist[0]));
                le->hist_n--;
            }
            strcpy(le->hist[le->hist_n], le->buf);
            le->hist_n++;
        }
    }
    le->hist_idx = -1;
    le->draft[0] = '\0';
    le->esc = 0;
    le->csi_num = -2;  /* accepted line stays in buf; see above */
    return SH_LE_ACCEPT;
}

static inline int sh__le_cancel(sh_le_t *le)
{
    le->buf[0] = '\0';
    le->len = 0;
    le->cur = 0;
    le->hist_idx = -1;
    le->draft[0] = '\0';
    le->esc = 0;
    le->csi_num = -1;
    return SH_LE_CANCEL;
}

/*
 * Feed one input byte.  Returns SH_LE_REDRAW when the displayed
 * line/cursor changed, SH_LE_ACCEPT on CR/LF (buf holds the
 * accepted line; non-empty lines join the history unless equal
 * to the newest entry), SH_LE_CANCEL on Ctrl-C (line cleared),
 * SH_LE_NONE otherwise.  Printable bytes insert at the cursor;
 * 0x08/0x7F backspace; CSI/SS3 arrows, Home/End and Delete
 * edit; unknown escape sequences are swallowed; 0x1C and other
 * control bytes are ignored.
 */
static inline int sh_le_feed(sh_le_t *le, int ch)
{
    if (le == NULL || ch < 0)
        return SH_LE_NONE;
    if (le->csi_num == -2 && le->esc == 0) {
        le->buf[0] = '\0';
        le->len = 0;
        le->cur = 0;
        le->csi_num = -1;
    }

    if (ch == 0x03)
        return sh__le_cancel(le);
    if (ch == 0x1C)
        return SH_LE_NONE;
    if (ch == '\r' || ch == '\n') {
        le->esc = 0;
        le->csi_num = -1;
        return sh__le_accept(le);
    }
    if (ch == 0x1B) {
        le->esc = 1;
        return SH_LE_NONE;
    }

    if (le->esc == 1) {
        if (ch == '[') {
            le->esc = 2;
            le->csi_num = -1;
        } else if (ch == 'O') {
            le->esc = 3;
        } else {
            le->esc = 0;  /* swallow ESC + char */
        }
        return SH_LE_NONE;
    }
    if (le->esc == 3) {
        le->esc = 0;
        switch (ch) {
        case 'A': return sh__le_up(le);
        case 'B': return sh__le_down(le);
        case 'C': return sh__le_right(le);
        case 'D': return sh__le_left(le);
        case 'H': return sh__le_home(le);
        case 'F': return sh__le_end(le);
        default: return SH_LE_NONE;
        }
    }
    if (le->esc == 2) {
        if (ch >= '0' && ch <= '9') {
            int d = ch - '0';
            if (le->csi_num < 0)
                le->csi_num = d;
            else if (le->csi_num < 1000)
                le->csi_num = le->csi_num * 10 + d;
            return SH_LE_NONE;
        }
        if (ch >= 0x40 && ch <= 0x7E) {
            int num = le->csi_num;
            le->esc = 0;
            le->csi_num = -1;
            switch (ch) {
            case 'A': return sh__le_up(le);
            case 'B': return sh__le_down(le);
            case 'C': return sh__le_right(le);
            case 'D': return sh__le_left(le);
            case 'H': return sh__le_home(le);
            case 'F': return sh__le_end(le);
            case '~':
                if (num == 1 || num == 7)
                    return sh__le_home(le);
                if (num == 4 || num == 8)
                    return sh__le_end(le);
                if (num == 3)
                    return sh__le_delete(le);
                return SH_LE_NONE;
            default:
                return SH_LE_NONE;
            }
        }
        return SH_LE_NONE;  /* parameter/intermediate byte */
    }

    if (ch == 0x08 || ch == 0x7F) {
        if (le->cur <= 0)
            return SH_LE_NONE;
        memmove(le->buf + le->cur - 1, le->buf + le->cur,
                (size_t)(le->len - le->cur));
        le->len--;
        le->cur--;
        le->buf[le->len] = '\0';
        sh__le_edited(le);
        return SH_LE_REDRAW;
    }
    if (ch >= 0x20 && ch <= 0x7E) {
        if (le->len >= SH_LE_CAP - 1)
            return SH_LE_NONE;
        memmove(le->buf + le->cur + 1, le->buf + le->cur,
                (size_t)(le->len - le->cur));
        le->buf[le->cur] = (char)ch;
        le->len++;
        le->cur++;
        le->buf[le->len] = '\0';
        sh__le_edited(le);
        return SH_LE_REDRAW;
    }
    return SH_LE_NONE;
}

#endif /* SHELL_CORE_H */
