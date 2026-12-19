/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host test: the writer against a simulated 2 Gbit SPI NAND (2048 blocks x 64 pages x 2048+128 bytes, protect/ECC
 * features, factory bad blocks, injected failures), as each chip of chips.h; a two-plane chip has a cache per plane, picked
 * by the block for PAGE READ and PROGRAM EXECUTE and by column bit 12 for READ FROM CACHE and PROGRAM LOAD. Any erase or
 * program outside mtd2 aborts the test. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chips.h"
#include "nand.h"
#include "plan.h"
#include "proto.h"
#include "sha256.h"

#define BLOCKS 2048u
#define PAGES (BLOCKS * PAGES_PER_BLOCK)
#define RAW (NAND_PAGE + 128u)

volatile u32 *sim_status;
const u8 *sim_plan;
const u8 *sim_image;
void writer_step(void);

static u8 *pages[PAGES];
static u8 cache[2][RAW];
static u32 a0, b0, c0, nand_id, nand_id0, ncycles;
static u32 cache_addr, chip_cache_addr, two_plane;
static int id0_fails;
static int bad_block[BLOCKS];
static u8 page_ecc[PAGES];
static int program_fail_block = -1, program_fail_count;
static unsigned erases, programs, erases_when_locked;
static int failures;

static void check(int ok, int line, const char *fmt, ...)
{
    va_list ap;
    if (ok)
        return;
    printf("FAIL %s:%d: ", __FILE__, line);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    failures++;
}

#define CHECK(c, ...) check((c), __LINE__, __VA_ARGS__)

static u8 *page_mem(u32 page)
{
    if (!pages[page]) {
        pages[page] = malloc(RAW);
        memset(pages[page], 0xff, RAW);
    }
    return pages[page];
}

u32 cycles(void) { return ncycles += 1000; }
void nand_init(void) { cache_addr = 2; }
void nand_set_cache_addr_bytes(u32 n) { cache_addr = n; }
int nand_reset(void) { c0 = 0; return 0; }
int nand_read_id(int with_addr, u32 *id)
{
    if (!with_addr && id0_fails)
        return -1;
    *id = with_addr ? nand_id : nand_id0;
    return 0;
}

int nand_get_feature(u32 addr, u32 *val)
{
    *val = addr == FEAT_PROTECT ? a0 : addr == FEAT_CONFIG ? b0 : c0;
    return 0;
}

int nand_set_feature(u32 addr, u32 val)
{
    if (addr == FEAT_PROTECT)
        a0 = val & 0xff;
    else if (addr == FEAT_CONFIG)
        b0 = val & 0xff;
    return 0;
}

static u32 block_plane(u32 page) { return two_plane ? (page / PAGES_PER_BLOCK) & 1u : 0; }

static u32 col_plane(u32 *col)
{
    u32 plane = two_plane ? (*col >> 12) & 1u : 0;
    if (two_plane)
        *col &= 0xfffu;
    return plane;
}

int nand_page_read(u32 page, u32 *status)
{
    if (page >= PAGES)
        abort();
    memcpy(cache[block_plane(page)], page_mem(page), RAW);
    if (!(b0 & CFG_ECC_EN) && page_ecc[page])
        cache[block_plane(page)][0] ^= 1;
    c0 = (b0 & CFG_ECC_EN) ? (u32)page_ecc[page] << 4 : 0;
    *status = c0;
    return 0;
}

int nand_read_cache(u32 col, u32 *dst, u32 len)
{
    u32 plane = col_plane(&col);
    if (cache_addr != chip_cache_addr)
        col++;
    if (col + len > RAW)
        abort();
    memcpy(dst, cache[plane] + col, len);
    return 0;
}

static void guard_mtd2(u32 block, const char *op)
{
    if (block < MTD2_FIRST || block >= MTD2_FIRST + MTD2_BLOCKS) {
        printf("FATAL: %s of block %u outside mtd2\n", op, block);
        exit(2);
    }
    if (bad_block[block]) {
        printf("FATAL: %s of factory-bad block %u\n", op, block);
        exit(2);
    }
}

int nand_program(u32 page, u32 col, const u32 *src, u32 *status)
{
    u32 i, load = col_plane(&col);
    u8 *p, *c;
    if (col != 0)
        abort();
    memset(cache[load], 0xff, RAW);
    memcpy(cache[load], src, NAND_PAGE);
    c = cache[block_plane(page)];
    guard_mtd2(page / PAGES_PER_BLOCK, "program");
    programs++;
    c0 = 0;
    if ((a0 & A0_PROTECT) || ((int)(page / PAGES_PER_BLOCK) == program_fail_block && program_fail_count > 0)) {
        if ((int)(page / PAGES_PER_BLOCK) == program_fail_block)
            program_fail_count--;
        c0 = ST_PFAIL;
        *status = c0;
        return 0;
    }
    p = page_mem(page);
    for (i = 0; i < NAND_PAGE; i++)
        p[i] &= c[i];
    *status = c0;
    return 0;
}

int nand_erase(u32 block, u32 *status)
{
    u32 k;
    guard_mtd2(block, "erase");
    erases++;
    c0 = 0;
    if (a0 & A0_PROTECT) {
        erases_when_locked++;
        c0 = ST_EFAIL;
    } else {
        for (k = 0; k < PAGES_PER_BLOCK; k++)
            memset(page_mem(block * PAGES_PER_BLOCK + k), 0xff, RAW);
    }
    *status = c0;
    return 0;
}

/* power-up A0 per the datasheets: Dosilicon and Zetta set bits 1-5, Foresee and Micron-style BP3-BP0 + TB */
static void power_on_as(u32 id, int with_addr)
{
    u32 i, mid = id >> 8;
    a0 = mid == 0xe5 || mid == 0xba ? 0x3e : mid == 0xcd || mid == 0x2c ? 0x7c : 0x38;
    b0 = 0x10;
    c0 = 0;
    nand_id = with_addr ? id : 0xffff;
    nand_id0 = with_addr ? 0xffff : id;
    id0_fails = 0;
    chip_cache_addr = 2;
    two_plane = 0;
    memset(cache, 0xff, sizeof cache);
    for (i = 0; i < sizeof(CHIPS) / sizeof(CHIPS[0]); i++)
        if (CHIPS[i].id == id) {
            chip_cache_addr = CHIPS[i].cache_addr;
            two_plane = CHIPS[i].two_plane;
        }
}

static void power_on(void) { power_on_as(0x0b12, 1); }

static void mark_bad(u32 block)
{
    bad_block[block] = 1;
    page_mem(block * PAGES_PER_BLOCK)[NAND_PAGE] = 0x00;
}

static void write_raw(u32 block, const u8 *data, u32 len)
{
    u32 off;
    for (off = 0; off < len; off += NAND_PAGE) {
        u32 n = len - off < NAND_PAGE ? len - off : NAND_PAGE;
        memcpy(page_mem(block * PAGES_PER_BLOCK + off / NAND_PAGE), data + off, n);
    }
}

static void sha(const void *d, u32 len, u8 out[32])
{
    struct sha256 c;
    sha256_init(&c);
    sha256_update(&c, d, len);
    sha256_final(&c, out);
}

/* base partitions: block lists with one bad block in the recovery rootfs */
static struct base_part base[3];

static void make_base(void)
{
    static const u32 start[3] = {16, 1104, 1168}, len[3] = {300000, 260000, 1003520};
    u32 w, i;
    mark_bad(1168 + 3);
    for (w = 0; w < 3; w++) {
        u32 n = len[w];
        u8 *d = malloc(n + 8);
        for (i = 0; i < n; i++)
            d[i] = (u8)(i * 13 + w);
        if (w < 2) {
            d[0] = 0x27; d[1] = 0x05; d[2] = 0x19; d[3] = 0x56;
            d[12] = (u8)((n - 64) >> 24); d[13] = (u8)((n - 64) >> 16); d[14] = (u8)((n - 64) >> 8); d[15] = (u8)(n - 64);
        } else {
            memset(d, 0, 48);
            d[0] = 'h'; d[1] = 's'; d[2] = 'q'; d[3] = 's';
            d[40] = (u8)n; d[41] = (u8)(n >> 8); d[42] = (u8)(n >> 16); d[43] = (u8)(n >> 24);
        }
        if (w == 2) {
            write_raw(1168, d, 3 * BLOCK_SIZE);
            write_raw(1168 + 4, d + 3 * BLOCK_SIZE, n - 3 * BLOCK_SIZE);
        } else {
            write_raw(start[w], d, n);
        }
        base[w].len = n;
        sha(d, n, base[w].sha);
        free(d);
    }
}

static u32 status_buf[WR_CLEAR_LEN / 4];
static struct plan plan;

static void seal(void) { sha(&plan, PLAN_SIZE - 32, plan.self_sha); }

/* kernel_flip != 0: a kernel of the same length that the NAND does not hold */
static void add_pair(u32 kernel_flip, const u8 *image, u32 nblocks)
{
    struct pair *q = &plan.pair[plan.npairs++];
    q->kernel = base[0];
    q->kernel.sha[31] ^= (u8)kernel_flip;
    q->nblocks = nblocks;
    if (image)
        sha(image, nblocks * BLOCK_SIZE, q->image_sha);
    seal();
}

static void make_plan(u32 command, const u8 *image, u32 nblocks, u32 flags)
{
    memset(&plan, 0, sizeof plan);
    plan.magic = PLAN_MAGIC;
    plan.version = PROTO_VERSION;
    plan.size = PLAN_SIZE;
    plan.command = command;
    plan.flags = flags;
    plan.blocks_per_step = 3;
    plan.mib_per_step = 1;
    plan.recovery[0] = base[1];
    plan.recovery[1] = base[2];
    if (command == CMD_WRITE)
        add_pair(0, image, nblocks);
    seal();
    sim_plan = (const u8 *)&plan;
}

static void make_pairs(void)
{
    make_plan(CMD_WRITE, NULL, 1, 0);
    plan.npairs = 0;
    memset(plan.pair, 0, sizeof plan.pair);
}


static u32 run(void)
{
    u32 steps = 0, a0_before = a0, b0_before = b0;
    memset(status_buf, 0, sizeof status_buf);
    sim_status = status_buf;
    while (steps++ < 100000) {
        writer_step();
        CHECK(a0 == a0_before && b0 == b0_before, "NAND registers changed after step %u (a0=%02x b0=%02x)", steps, a0, b0);
        if (status_buf[S_STATE] == ST_DONE || status_buf[S_STATE] == ST_FAILED)
            break;
    }
    return status_buf[S_STATE];
}

static u8 *image(u32 nblocks, u32 seed)
{
    u8 *d = malloc(nblocks * BLOCK_SIZE);
    u32 i, x = seed;
    for (i = 0; i < nblocks * BLOCK_SIZE; i++) {
        x = x * 1103515245u + 12345u;
        d[i] = (u8)(x >> 16);
    }
    return d;
}

static void check_nand(const u8 *img, u32 nblocks)
{
    u32 lb = 0, pb = MTD2_FIRST, k;
    for (; lb < nblocks; pb++) {
        if (bad_block[pb])
            continue;
        for (k = 0; k < PAGES_PER_BLOCK; k++)
            if (memcmp(page_mem(pb * PAGES_PER_BLOCK + k), img + lb * BLOCK_SIZE + k * NAND_PAGE, NAND_PAGE)) {
                CHECK(0, "logical block %u (physical %u) page %u differs", lb, pb, k);
                return;
            }
        lb++;
    }
}

/* several stock kernels: the writer takes the image paired with the kernel it finds, and only that image */
static void pair_tests(const u8 *img, const u8 *img2, u32 n)
{
    u32 st, m = n - 3, k;
    u8 d[32];

    make_pairs();
    add_pair(1, img, n);
    add_pair(2, img, n);
    add_pair(0, img2, m);
    sim_image = img2;
    erases = 0;
    st = run();
    CHECK(st == ST_DONE && status_buf[S_PAIR] == 2 && status_buf[S_WRITTEN] == m && status_buf[S_TOTAL] == m * BLOCK_SIZE,
          "third kernel matches: state %u error %u pair %u written %u", st, status_buf[S_ERROR], status_buf[S_PAIR], status_buf[S_WRITTEN]);
    sha(img2, m * BLOCK_SIZE, d);
    CHECK(memcmp((u8 *)&status_buf[S_FINAL_SHA], d, 32) == 0, "final sha of the paired image");
    check_nand(img2, m);

    sim_image = img;
    erases = programs = 0;
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_IMAGE_SHA && erases == 0 && programs == 0,
          "image of another kernel's pair: state %u error %u erases %u", st, status_buf[S_ERROR], erases);

    make_pairs();
    add_pair(1, img, n);
    add_pair(2, img, n);
    sim_image = img;
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_BASE_MISMATCH && status_buf[S_DETAIL] == 0 && erases == 0 && programs == 0,
          "no pair for this kernel: state %u error %u detail %u", st, status_buf[S_ERROR], status_buf[S_DETAIL]);
    CHECK(memcmp((u8 *)&status_buf[S_BASE + 2], base[0].sha, 32) == 0, "the kernel's hash is reported after a mismatch");

    make_pairs();
    add_pair(0, img, n);
    plan.pair[0].kernel.len += BLOCK_SIZE;
    seal();
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_BASE_MISMATCH && status_buf[S_DETAIL] == 0 && erases == 0 && status_buf[S_HASHED] == 0,
          "kernel of another length, refused before hashing: state %u error %u hashed %u", st, status_buf[S_ERROR], status_buf[S_HASHED]);

    make_pairs();
    add_pair(1, img, n);
    add_pair(0, img, n);
    plan.pair[0].kernel.len += BLOCK_SIZE;
    seal();
    st = run();
    CHECK(st == ST_DONE && status_buf[S_PAIR] == 1, "length of one pair, hash of another: state %u error %u pair %u", st, status_buf[S_ERROR],
          status_buf[S_PAIR]);
    check_nand(img, n);

    make_pairs();
    seal();
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_PLAN && status_buf[S_DETAIL] == 3, "no pairs: error %u detail %u", status_buf[S_ERROR], status_buf[S_DETAIL]);
    for (k = 0; k < MAX_PAIRS; k++)
        add_pair(k + 1, img, n);
    plan.npairs++;
    seal();
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_PLAN && status_buf[S_DETAIL] == 3, "too many pairs: error %u detail %u", status_buf[S_ERROR],
          status_buf[S_DETAIL]);
    plan.npairs--;
    plan.pair[1].nblocks = 0;
    seal();
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_PLAN && status_buf[S_DETAIL] == 4, "empty image in an unmatched pair: error %u detail %u",
          status_buf[S_ERROR], status_buf[S_DETAIL]);
}

static u32 field_mask(const struct chip *c) { return (1u << c->ecc_bits) - 1u; }

/* every chip: accepted (directly or by the ID read without address byte), read at its cache address width and plane, and
 * written; a base page's ECC status never decides the gate, its hash does; a written page the stock kernel would fail to
 * read is rewritten */
static void chip_tests(const u8 *img, const u8 *img2, u32 n)
{
    static const struct { u32 id, value; int uncor; } decode[] = {
        {0x0b12, 2, 0}, {0x0b12, 8, 0}, {0x0b12, 15, 1}, {0xc952, 1, 0}, {0xc952, 2, 1}, {0xc952, 3, 1},
        {0xc892, 3, 1}, {0x9ca1, 2, 0}, {0x9ca1, 3, 1}, {0xc8b2, 3, 0}, {0xc8b2, 7, 1}, {0xe5f2, 4, 1},
        {0xe5f2, 5, 0}, {0x2c24, 2, 1}, {0x2c24, 3, 0},
    };
    const u32 base_page = 1104 * PAGES_PER_BLOCK + 5, mtd2_page = (MTD2_FIRST + 2) * PAGES_PER_BLOCK + 1;
    u32 i, v, w, st;

    for (i = 0; i < sizeof(CHIPS) / sizeof(CHIPS[0]); i++) {
        const struct chip *c = &CHIPS[i];
        power_on_as(c->id, !(i & 1));
        make_plan(CMD_PROBE, NULL, 0, 0);
        st = run();
        CHECK(st == ST_DONE && status_buf[S_NAND_ID] == c->id, "chip %04x: probe state %u error %u", c->id, st, status_buf[S_ERROR]);
        for (w = 0; w < 3; w++)
            CHECK(memcmp((u8 *)&status_buf[S_BASE + w * 10 + 2], base[w].sha, 32) == 0, "chip %04x: base %u hashes differently", c->id, w);
        for (v = 1; v <= field_mask(c); v++) {
            int uncor = (c->ecc_bad >> v) & 1;
            page_ecc[base_page] = (u8)v;
            st = run();
            CHECK(st == ST_DONE && status_buf[S_ECC_UNCOR] == (u32)uncor && status_buf[S_ECC_FIXED] == (u32)!uncor,
                  "chip %04x ECC %u: state %u uncor %u fixed %u", c->id, v, st, status_buf[S_ECC_UNCOR], status_buf[S_ECC_FIXED]);
        }
        page_ecc[base_page] = 0;
        sim_image = i & 1 ? img2 : img;
        make_plan(CMD_WRITE, sim_image, n, 0);
        st = run();
        CHECK(st == ST_DONE && status_buf[S_WRITTEN] == n, "chip %04x: write state %u error %u detail %u", c->id, st, status_buf[S_ERROR],
              status_buf[S_DETAIL]);
        check_nand(sim_image, n);
        make_plan(CMD_WRITE, sim_image, n, FLAG_SKIP_SAME);
        st = run();
        CHECK(st == ST_DONE && status_buf[S_SKIPPED] == n, "chip %04x: same image again: state %u skipped %u", c->id, st, status_buf[S_SKIPPED]);
    }

    for (i = 0; i < sizeof(decode) / sizeof(decode[0]); i++) {
        power_on_as(decode[i].id, 1);
        page_ecc[base_page] = (u8)decode[i].value;
        make_plan(CMD_PROBE, NULL, 0, 0);
        st = run();
        CHECK(st == ST_DONE && status_buf[S_ECC_UNCOR] == (u32)decode[i].uncor && (!decode[i].uncor || status_buf[S_ECC_UNCOR_PG] == base_page),
              "chip %04x ECC %u: uncorrectable %u, expected %d", decode[i].id, decode[i].value, status_buf[S_ECC_UNCOR], decode[i].uncor);
    }

    power_on_as(0xc952, 1);
    page_ecc[base_page] = 3;
    sim_image = img;
    make_plan(CMD_WRITE, img, n, FLAG_SKIP_SAME);
    st = run();
    CHECK(st == ST_DONE && status_buf[S_ECC_UNCOR] == 1, "HYF2GQ4U: base page uncorrectable but hashing right: state %u error %u", st, status_buf[S_ERROR]);
    check_nand(img, n);

    page_mem(base_page)[100] ^= 0x40;
    erases = programs = 0;
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_BASE_ECC && status_buf[S_DETAIL] == base_page && erases == 0,
          "HYF2GQ4U: corrupt uncorrectable base page: error %u detail %u", status_buf[S_ERROR], status_buf[S_DETAIL]);
    page_ecc[base_page] = 0;
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_BASE_MISMATCH && status_buf[S_DETAIL] == 1,
          "corrupt base page with a clean status: error %u detail %u", status_buf[S_ERROR], status_buf[S_DETAIL]);
    page_mem(base_page)[100] ^= 0x40;

    page_ecc[mtd2_page] = 3;
    make_plan(CMD_WRITE, img, n, 0);
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_BLOCK && status_buf[S_DETAIL] == MTD2_FIRST + 2,
          "HYF2GQ4U: written page reads ECC 3, which the stock kernel fails: error %u detail %u", status_buf[S_ERROR], status_buf[S_DETAIL]);
    page_ecc[mtd2_page] = 1;
    st = run();
    CHECK(st == ST_DONE, "HYF2GQ4U: written page reads ECC 1 (corrected): state %u error %u", st, status_buf[S_ERROR]);
    check_nand(img, n);
    page_ecc[mtd2_page] = 0;

    power_on();
}

static void hexs(const u8 *d, char *out)
{
    int i;
    for (i = 0; i < 32; i++)
        sprintf(out + i * 2, "%02x", d[i]);
}

static void sha_known_answers(void)
{
    static const struct { u32 len; const char *hex; } kat[] = {
        {1001, "d6a025126ebbefae2d4f6ff32402e71350e32a9bd2f184c5627d251d02051aaa"},
        {248, "8131b2ef8a3becaa01a157c1ff6e864f1a299214b12220264a3dfe22557a72c7"},
    };
    static u32 buf[1024 / 4];
    u8 *b = (u8 *)buf, d[32];
    char h[65];
    u32 i, k;
    sha((const u8 *)"abc\0", 3, d);
    hexs(d, h);
    CHECK(!strcmp(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "sha256(abc) = %s", h);
    for (k = 0; k < 2; k++) {
        for (i = 0; i < kat[k].len; i++)
            b[i] = (u8)(i * 7);
        sha(b, kat[k].len, d);
        hexs(d, h);
        CHECK(!strcmp(h, kat[k].hex), "sha256 of %u bytes = %s", kat[k].len, h);
    }
}

int main(void)
{
    u32 n = 40, st;
    u8 *img = image(n, 1), *img2 = image(n, 2), d[32];

    sha_known_answers();
    power_on();
    make_base();
    mark_bad(MTD2_FIRST + 5);
    mark_bad(MTD2_FIRST + 17);
    mark_bad(MTD2_FIRST + 900);
    page_mem((MTD2_FIRST + 11) * PAGES_PER_BLOCK)[NAND_PAGE + 1] = 0x00;
    page_mem((MTD2_FIRST + 12) * PAGES_PER_BLOCK + 1)[NAND_PAGE] = 0x00;

    make_plan(CMD_PROBE, NULL, 0, 0);
    st = run();
    CHECK(st == ST_DONE, "probe state %u error %u detail %u", st, status_buf[S_ERROR], status_buf[S_DETAIL]);
    CHECK(erases == 0 && programs == 0, "probe wrote");
    CHECK(status_buf[S_NBAD] == 3 && status_buf[S_BAD] == MTD2_FIRST + 5, "probe bad list %u (stock reads OOB byte 0 of page 0 only)", status_buf[S_NBAD]);
    CHECK(status_buf[S_BASE + 2 * 10 + 1] == 1, "probe base bad count");
    CHECK((status_buf[S_OOB_P0 + 5] & 0xff) == 0 && status_buf[S_OOB_P0 + 6] == 0xffffffffu, "OOB dump");
    CHECK(status_buf[S_NAND_ID] == 0x0b12, "nand id");

    sim_image = img;
    make_plan(CMD_WRITE, img, n, FLAG_SKIP_SAME);
    st = run();
    CHECK(st == ST_DONE, "write state %u error %u detail %u", st, status_buf[S_ERROR], status_buf[S_DETAIL]);
    CHECK(status_buf[S_WRITTEN] == n && status_buf[S_SKIPPED] == 0, "written %u skipped %u", status_buf[S_WRITTEN], status_buf[S_SKIPPED]);
    sha(img, n * BLOCK_SIZE, d);
    CHECK(memcmp((u8 *)&status_buf[S_FINAL_SHA], d, 32) == 0, "final sha");
    CHECK(erases_when_locked == 0, "erase while locked");
    check_nand(img, n);

    erases = programs = 0;
    st = run();
    CHECK(st == ST_DONE && status_buf[S_SKIPPED] == n && erases == 0 && programs == 0, "rewrite of the same image: skipped %u erases %u", status_buf[S_SKIPPED], erases);

    sim_image = img2;
    make_plan(CMD_WRITE, img2, n, FLAG_SKIP_SAME);
    program_fail_block = MTD2_FIRST + 7;
    program_fail_count = 1;
    page_ecc[(MTD2_FIRST + 9) * PAGES_PER_BLOCK + 3] = 2;
    st = run();
    CHECK(st == ST_DONE && status_buf[S_RETRIED] == 1, "retry: state %u retried %u error %u", st, status_buf[S_RETRIED], status_buf[S_ERROR]);
    CHECK(status_buf[S_ECC_FIXED] > 0, "XT26G02C ECC 2 bits corrected counted as corrected");
    check_nand(img2, n);
    page_ecc[(MTD2_FIRST + 9) * PAGES_PER_BLOCK + 3] = 0;

    sim_image = img;
    make_plan(CMD_WRITE, img, n, 0);
    program_fail_count = 100;
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_BLOCK && status_buf[S_DETAIL] == MTD2_FIRST + 7 && status_buf[S_ERASED] == 1,
          "persistent failure: state %u error %u detail %u", st, status_buf[S_ERROR], status_buf[S_DETAIL]);
    program_fail_count = 0;

    erases = programs = 0;
    make_plan(CMD_WRITE, img, n, 0);
    plan.recovery[0].sha[0] ^= 1;
    seal();
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_BASE_MISMATCH && status_buf[S_DETAIL] == 1 && erases == 0 && programs == 0,
          "wrong base: state %u error %u", st, status_buf[S_ERROR]);

    make_plan(CMD_WRITE, img2, n, 0);
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_IMAGE_SHA && erases == 0, "image/plan mismatch: error %u", status_buf[S_ERROR]);

    make_plan(CMD_WRITE, img, n, 0);
    plan.version = 99;
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_PLAN, "bad plan: error %u", status_buf[S_ERROR]);

    make_plan(CMD_WRITE, img, n, 0);
    a0 = 0;
    b0 = 0;
    page_ecc[(MTD2_FIRST + 3) * PAGES_PER_BLOCK + 2] = 15;
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_BLOCK && status_buf[S_DETAIL] == MTD2_FIRST + 3,
          "found unlocked with ECC off: a written page that reads uncorrectable still fails: error %u detail %u", status_buf[S_ERROR], status_buf[S_DETAIL]);
    page_ecc[(MTD2_FIRST + 3) * PAGES_PER_BLOCK + 2] = 0;
    page_ecc[1104 * PAGES_PER_BLOCK + 5] = 1;
    st = run();
    CHECK(st == ST_DONE, "found unlocked with ECC off, a base page with corrected bits: state %u error %u", st, status_buf[S_ERROR]);
    check_nand(img, n);
    page_ecc[1104 * PAGES_PER_BLOCK + 5] = 0;
    power_on();
    erases = 0;

    nand_id = 0xef21;
    nand_id0 = 0x21ff;
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_NAND_ID && status_buf[S_DETAIL] == 0x21ffef21 && erases == 0,
          "unknown chip: error %u detail %x", status_buf[S_ERROR], status_buf[S_DETAIL]);
    id0_fails = 1;
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_NAND_ID && status_buf[S_DETAIL] == 0xffffef21,
          "unknown chip, no-address ID read failing: error %u detail %x", status_buf[S_ERROR], status_buf[S_DETAIL]);
    power_on();

    chip_tests(img, img2, n);
    pair_tests(img, img2, n);

    make_plan(CMD_WRITE, NULL, 1023, 0);
    st = run();
    CHECK(st == ST_FAILED && status_buf[S_ERROR] == E_PLAN, "oversized plan: error %u", status_buf[S_ERROR]);

    {
        u8 *big = image(WR_MAX_BLOCKS, 3);
        sim_image = big;
        make_plan(CMD_WRITE, big, WR_MAX_BLOCKS, FLAG_SKIP_SAME);
        st = run();
        CHECK(st == ST_DONE, "96 MiB image: state %u error %u", st, status_buf[S_ERROR]);
        check_nand(big, WR_MAX_BLOCKS);
        free(big);
    }

    free(img);
    free(img2);
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("writer sim: all checks passed\n");
    return 0;
}
