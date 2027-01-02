/* Echo Mini emulator. Cortex-M3 comes from Unicorn Engine, not a custom interpreter.
 * Loads HIFIEC70.IMG the way the IDB loader does, then models the bring-up devices. */
#define _GNU_SOURCE
#include <unicorn/unicorn.h>
#include <unicorn/arm.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define SRAM_BASE 0x03000000u
#define SRAM_SIZE 0x000A0000u
#define HR_BASE   0x01000000u
#define HR_SIZE   0x00060000u
#define FW1       0x2000u

static uc_engine *uc;
static FILE *logf;
static uint8_t *sram, *hram;
static uint32_t regs[0x10000]; /* sparse via hash would be nicer; use a few maps */
static uint32_t cru[64], grf[64];
static uint32_t unmodeled_n;
static uint32_t syst_csr, syst_rvr, syst_cvr;
static uint32_t adc_data[4] = {820, 1023, 300, 300};
static uint32_t adc_ch, adc_busy;
static uint32_t wdt_cr, wdt_torr, wdt_kick_us, wdt_on;
static uint64_t insn, sim_us, cycle_frac;
static uint32_t cpu_hz = 24000000;
static uint32_t panel_byte_ns = 80; /* one VOP data/cmd write; tuned later */
static uint32_t sram_wait;          /* extra cycles on SRAM/code fetch; 0 until known */
static uint16_t fb[170][320];
static int panel_cmd, panel_args[8], panel_n, panel_hi = -1;
static int panel_x0, panel_x1, panel_y0, panel_y1, panel_x, panel_y;
static uint32_t vop_con;
static FILE *disk;
static uint32_t mmc_regs[256], mmc_rint, mmc_fifo[4096], mmc_fn, mmc_fi;
static uint32_t mmc_cmds, mmc_writes;
static int key_adc = 1023;
static uint32_t gpio2_dr, gpio2_ddr;
static int hang_logged;

struct key_ev { uint32_t ms; int adc; char name[8]; };
static struct key_ev keys[256];
static int nkeys, key_i;
struct shot { uint32_t ms; char path[256]; int done; };
static struct shot shots[32];
static int nshots;

static void log_line(const char *s)
{
    if (logf) { fputs(s, logf); fputc('\n', logf); fflush(logf); }
    fputs(s, stdout); fputc('\n', stdout);
}

static uint32_t now_ms(void) { return (uint32_t)(sim_us / 1000); }

static uint64_t cycles;
static void add_cycles(uint32_t n)
{
    uint32_t hz = cpu_hz ? cpu_hz : 24000000u;
    cycles += n;
    cycle_frac += (uint64_t)n * 1000000ull;
    sim_us += cycle_frac / hz;
    cycle_frac %= hz;
}

static void tick_cycle(void)
{
    insn++;
    add_cycles(1 + sram_wait);
}

static void add_ns(uint32_t ns)
{
    sim_us += (ns + 999) / 1000;
}

static uint32_t *reg_slot(uint32_t a)
{
    return &regs[(a >> 2) & 0xffff];
}

static void panel_data(uint8_t v)
{
    add_ns(panel_byte_ns);
    if (panel_cmd == 0x2c) {
        if (panel_hi < 0) { panel_hi = v; return; }
        uint16_t px = (uint16_t)((panel_hi << 8) | v);
        panel_hi = -1;
        int y = panel_y - 35;
        if (y >= 0 && y < 170 && panel_x >= 0 && panel_x < 320)
            fb[y][panel_x] = px;
        panel_x++;
        if (panel_x > panel_x1) { panel_x = panel_x0; panel_y++; }
        return;
    }
    if (panel_n < 8) panel_args[panel_n++] = v;
    if (panel_cmd == 0x2a && panel_n == 4) {
        panel_x0 = panel_args[0] << 8 | panel_args[1];
        panel_x1 = panel_args[2] << 8 | panel_args[3];
        panel_x = panel_x0;
    }
    if (panel_cmd == 0x2b && panel_n == 4) {
        panel_y0 = panel_args[0] << 8 | panel_args[1];
        panel_y1 = panel_args[2] << 8 | panel_args[3];
        panel_y = panel_y0;
    }
}

static void panel_command(uint8_t c)
{
    add_ns(panel_byte_ns);
    panel_cmd = c; panel_n = 0; panel_hi = -1;
    if (c == 0x2c) { panel_x = panel_x0; panel_y = panel_y0; }
}

static void png_write(const char *path)
{
    int w = 320, h = 170, y, x;
    size_t raw_n = (size_t)h * (1 + w * 3);
    uint8_t *raw = calloc(1, raw_n);
    uint8_t *p = raw;
    for (y = 0; y < h; y++) {
        *p++ = 0;
        for (x = 0; x < w; x++) {
            uint16_t c = fb[y][x];
            *p++ = (uint8_t)(((c >> 11) & 31) * 255 / 31);
            *p++ = (uint8_t)(((c >> 5) & 63) * 255 / 63);
            *p++ = (uint8_t)((c & 31) * 255 / 31);
        }
    }
    uLongf clen = compressBound(raw_n);
    uint8_t *cz = malloc(clen);
    compress(cz, &clen, raw, raw_n);
    FILE *f = fopen(path, "wb");
    if (!f) { free(raw); free(cz); return; }
    static const uint8_t sig[8] = {137,80,78,71,13,10,26,10};
    fwrite(sig, 1, 8, f);
    uint8_t ihdr[13] = {0,0,1,64, 0,0,0,170, 8,2,0,0,0};
    /* width 320 = 0x140 */
    ihdr[2] = 0x01; ihdr[3] = 0x40;
#define CHUNK(tag, buf, n) do { \
        uint8_t nb[4] = {(uint8_t)((n)>>24),(uint8_t)((n)>>16),(uint8_t)((n)>>8),(uint8_t)(n)}; \
        fwrite(nb,1,4,f); fwrite(tag,1,4,f); fwrite(buf,1,n,f); \
        uint32_t crc = crc32(0, (uint8_t *)(tag), 4); crc = crc32(crc, (uint8_t *)(buf), n); \
        uint8_t cb[4] = {(uint8_t)(crc>>24),(uint8_t)(crc>>16),(uint8_t)(crc>>8),(uint8_t)crc}; \
        fwrite(cb,1,4,f); \
    } while (0)
    CHUNK("IHDR", ihdr, 13);
    CHUNK("IDAT", cz, (uint32_t)clen);
    CHUNK("IEND", "", 0);
    fclose(f);
    free(raw); free(cz);
}

static int fb_lit(void)
{
    int y, x, n = 0;
    for (y = 0; y < 170; y++)
        for (x = 0; x < 320; x++)
            if (fb[y][x]) n++;
    return n;
}

static void disk_read_sector(uint32_t lba, uint8_t *out)
{
    memset(out, 0, 512);
    if (!disk) return;
    if (fseek(disk, (long)lba * 512, SEEK_SET) == 0)
        fread(out, 1, 512, disk);
}

static void mmc_fill_read(uint32_t lba, uint32_t n)
{
    uint8_t sec[512];
    uint32_t i, w;
    mmc_fn = mmc_fi = 0;
    if (n > 32) n = 32;
    for (i = 0; i < n; i++) {
        disk_read_sector(lba + i, sec);
        add_ns(100000 + 20000); /* 100 us command + 20 us/sector, ETUDE device fit */
        for (w = 0; w < 128; w++)
            mmc_fifo[mmc_fn++] = (uint32_t)sec[w*4] | (uint32_t)sec[w*4+1] << 8 |
                                 (uint32_t)sec[w*4+2] << 16 | (uint32_t)sec[w*4+3] << 24;
    }
    mmc_rint |= 4 | 8 | 0x4000;
}

static uint32_t mmc_read(uint32_t off)
{
    if (off == 0x00) return mmc_regs[0] & ~7u;
    if (off == 0x2c) return mmc_regs[0x2c/4] & 0x7fffffffu;
    if (off == 0x44) return mmc_rint;
    if (off == 0x48) {
        uint32_t left = mmc_fn - mmc_fi;
        return (left << 17) | (left ? 0 : 4);
    }
    if (off == 0x200) {
        uint32_t v = mmc_fi < mmc_fn ? mmc_fifo[mmc_fi++] : 0;
        if (mmc_fi >= mmc_fn) mmc_rint |= 8 | 0x4000;
        return v;
    }
    if (off < 0x400) return mmc_regs[off/4];
    return 0;
}

static void mmc_write(uint32_t off, uint32_t val)
{
    if (off < 0x400) mmc_regs[off/4] = val;
    if (off == 0x44) mmc_rint &= ~val;
    if (off == 0x2c && (val & 0x80000000u)) {
        uint32_t idx = val & 0x3f, arg = mmc_regs[0x28/4];
        uint32_t n = mmc_regs[0x20/4] / 512;
        mmc_cmds++;
        mmc_rint |= 4;
        mmc_regs[0x2c/4] = val & ~0x80000000u;
        if (val & 0x200) {
            if (val & 0x400) {
                mmc_writes++;
                mmc_rint |= 8 | 0x4000;
                log_line("MMC write ignored (emulator disk is read-only)");
            } else if (idx == 8) {
                uint8_t raw[512];
                memset(raw, 0, 512);
                raw[212] = 0x00; raw[213] = 0x00; raw[214] = 0xE9; raw[215] = 0x00;
                mmc_fn = mmc_fi = 0;
                for (int w = 0; w < 128; w++)
                    mmc_fifo[mmc_fn++] = (uint32_t)raw[w*4] | (uint32_t)raw[w*4+1]<<8 |
                                         (uint32_t)raw[w*4+2]<<16 | (uint32_t)raw[w*4+3]<<24;
                mmc_rint |= 8 | 0x4000;
            } else {
                if (!n) n = 1;
                mmc_fill_read(arg, n);
            }
        }
    }
}

static int modeled(uint32_t a)
{
    if (a >= 0x40180000 && a < 0x40180100) return 1;
    if (a >= 0x50010000 && a < 0x50010100) return 1;
    if (a >= 0x40160000 && a < 0x40160100) return 1;
    if (a >= 0x40170000 && a < 0x40170100) return 1;
    if (a >= 0x50030000 && a < 0x50030100) return 1;
    if (a >= 0x400d0000 && a < 0x400d0020) return 1;
    if (a >= 0x40120000 && a < 0x40120020) return 1;
    if (a >= 0x400e0000 && a < 0x400e0040) return 1;
    if (a >= 0x60070000 && a < 0x60070040) return 1;
    if (a >= 0x60030000 && a < 0x60030400) return 1;
    if (a >= 0x60000000 && a < 0x60000400) return 1;
    if (a >= 0xE000E000 && a < 0xE000F000) return 1;
    if (a >= 0x400f0000 && a < 0x400f0100) return 1;
    return 0;
}

static uint64_t mmio_read(uc_engine *u, uint64_t offset, unsigned size, void *basep)
{
    uint32_t base = (uint32_t)(uintptr_t)basep;
    uint32_t a = base + (uint32_t)offset;
    (void)u; (void)size;
    if (a == 0x40180004) return cru[1] | 0x400; /* PLL lock */
    if (a >= 0x40180000 && a < 0x40180100) return cru[(a - 0x40180000) / 4];
    if (a == 0x400e0028) return ~(uint32_t)(sim_us * 24ull);
    if (a == 0x400e002c) return ~0u;
    if (a == 0x400d0000) return adc_data[adc_ch & 3];
    if (a == 0x400d0004) { uint32_t b = adc_busy; adc_busy = 0; return b; }
    if (a >= 0x60030000 && a < 0x60030400) return mmc_read(a - 0x60030000);
    if (a == 0x50030000) return gpio2_dr;
    if (a == 0x50030004) return gpio2_ddr;
    if (a == 0x50030050) return 0; /* inputs low except as modeled */
    if (a >= 0x50010000 && a < 0x50010100) return grf[(a - 0x50010000) / 4];
    if (a == 0xE000E010) return syst_csr;
    if (a == 0xE000E014) return syst_rvr;
    if (a == 0xE000E018) {
        uint32_t load = (syst_rvr & 0xffffff) + 1;
        uint32_t n = (uint32_t)(cycles % load);
        return (load - 1 - n) & 0xffffff;
    }
    if (a == 0x40120000) return wdt_cr;
    if (a == 0x40120004) return wdt_torr;
    if (a >= 0x60070000 && a < 0x60070040) {
        if (a == 0x60070000) return vop_con;
        return *reg_slot(a);
    }
    if (a >= 0x400f0000 && a < 0x400f0100) return *reg_slot(a);
    if (!modeled(a) && unmodeled_n < 64) {
        char b[80];
        unmodeled_n++;
        snprintf(b, sizeof b, "UNMODELED R %08x", a);
        log_line(b);
    }
    return *reg_slot(a);
}

static void mmio_write(uc_engine *u, uint64_t offset, unsigned size, uint64_t value, void *basep)
{
    uint32_t base = (uint32_t)(uintptr_t)basep;
    uint32_t a = base + (uint32_t)offset;
    uint32_t val = (uint32_t)value;
    (void)u; (void)size;
    *reg_slot(a) = val;
    if (a >= 0x40180000 && a < 0x40180100) {
        uint32_t i = (a - 0x40180000) / 4;
        if (a == 0x40180000 || a == 0x40180004 || a == 0x40180010 ||
            a == 0x40180014 || a == 0x40180018) {
            uint32_t m = val >> 16;
            cru[i] = (cru[i] & ~m) | (val & m);
        } else cru[i] = val;
        {
            uint32_t div = (cru[0x14/4] & 7) + 1;
            cpu_hz = ((cru[0x10/4] & 1) ? 400000000u : 24000000u) / div;
        }
        return;
    }
    if (a >= 0x50010000 && a < 0x50010100) {
        grf[(a - 0x50010000) / 4] = val;
        if (a == 0x50010040) {
            char b[96];
            snprintf(b, sizeof b, "GPIO2 iomux 0x50010040 = %08x t=%u ms", val, now_ms());
            log_line(b);
        }
        return;
    }
    if (a == 0x50030000) {
        uint32_t old = gpio2_dr;
        gpio2_dr = val;
        if (((old ^ val) & (1u << 4)) || ((old ^ val) & (1u << 6))) {
            char b[96];
            snprintf(b, sizeof b, "GPIO2 DR backlight=%d hold=%d t=%u ms",
                     (val >> 4) & 1, (val >> 6) & 1, now_ms());
            log_line(b);
        }
        return;
    }
    if (a == 0x50030004) { gpio2_ddr = val; return; }
    if (a == 0x400d0008) {
        adc_ch = val & 7;
        if (val & 0x10) adc_busy = 1;
        if (adc_ch == 1) adc_data[1] = (uint32_t)key_adc;
        return;
    }
    if (a >= 0x60030000 && a < 0x60030400) { mmc_write(a - 0x60030000, val); return; }
    if (a == 0x60070000) { vop_con = val; return; }
    if (a == 0x60070028) { panel_command((uint8_t)val); return; }
    if (a == 0x6007002c) {
        if ((vop_con & 2) && !(vop_con & 0x800) && panel_cmd == 0x2c)
            panel_data((uint8_t)(val >> 8));
        panel_data((uint8_t)val);
        return;
    }
    if (a == 0xE000E010) { syst_csr = val; return; }
    if (a == 0xE000E014) { syst_rvr = val; return; }
    if (a == 0xE000E018) { syst_cvr = val; return; }
    if (a == 0x40120000) { wdt_cr = val; if (val & 1) wdt_on = 1; return; }
    if (a == 0x40120004) { wdt_torr = val; return; }
    if (a == 0x4012000c && val == 0x76) { wdt_kick_us = (uint32_t)sim_us; return; }
    if (a >= 0x400f0000 && a < 0x400f0100) return;
    if (!modeled(a) && unmodeled_n < 64) {
        char b[80];
        unmodeled_n++;
        snprintf(b, sizeof b, "UNMODELED W %08x = %08x", a, val);
        log_line(b);
    }
}

static void hook_code(uc_engine *u, uint64_t addr, uint32_t size, void *user)
{
    (void)u; (void)addr; (void)size; (void)user;
    tick_cycle();
}

static int load_img(const char *path, uint32_t *sp, uint32_t *pc, uint32_t *vt)
{
    FILE *f = fopen(path, "rb");
    uint8_t *d, hdr[0x200], tab[0x200];
    long n;
    uint32_t fw_end, code_off, base;
    int i;
    if (!f) return -1;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    d = malloc((size_t)n);
    if (fread(d, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(d); return -1; }
    fclose(f);
    memcpy(hdr, d, 0x200);
    fw_end = *(uint32_t *)(d + 0x1f4);
    if (memcmp(d + 0x1f8, "RKnanoFW", 8) || fw_end + 0x200 > (uint32_t)n ||
        memcmp(d, d + fw_end, 0x200)) {
        free(d); return -1;
    }
    code_off = *(uint32_t *)(d + 0x6c);
    memcpy(tab, d + code_off, 0x200);
    base = *(uint32_t *)tab;
    for (i = 0; i < 3; i++) {
        uint32_t *e = (uint32_t *)(tab + 8 + 32 * i);
        uint32_t cl = e[0], ce = e[1], cs = e[2], dl = e[3], de = e[4], ds = e[5], be = e[6], bs = e[7];
        if (cs) uc_mem_write(uc, ce, d + code_off + cl - base, cs);
        if (ds) uc_mem_write(uc, de, d + code_off + dl - base, ds);
        if (bs) {
            uint8_t *z = calloc(1, bs);
            uc_mem_write(uc, be, z, bs);
            free(z);
        }
    }
    *vt = *(uint32_t *)(tab + 8 + 16);
    {
        uint32_t v[2];
        uc_mem_read(uc, *vt, v, 8);
        *sp = v[0]; *pc = v[1];
    }
    free(d);
    return 0;
}

static void apply_keys(void)
{
    while (key_i < nkeys && keys[key_i].ms <= now_ms()) {
        key_adc = keys[key_i].adc;
        adc_data[1] = (uint32_t)key_adc;
        char b[64];
        snprintf(b, sizeof b, "KEY %s adc=%d t=%u ms", keys[key_i].name, key_adc, now_ms());
        log_line(b);
        key_i++;
    }
}

static void apply_shots(void)
{
    int i;
    for (i = 0; i < nshots; i++)
        if (!shots[i].done && shots[i].ms <= now_ms()) {
            png_write(shots[i].path);
            shots[i].done = 1;
        }
}

static int key_adc_of(const char *n)
{
    if (!strcmp(n, "VOL-")) return 1;
    if (!strcmp(n, "VOL+")) return 126;
    if (!strcmp(n, "PLAY")) return 270;
    if (!strcmp(n, "MENU")) return 384;
    if (!strcmp(n, "BACK")) return 515;
    return 1023;
}

static void load_keys(const char *spec)
{
    /* file of "MS KEY" or comma list MS:KEY */
    FILE *f = fopen(spec, "r");
    char line[128];
    if (f) {
        while (fgets(line, sizeof line, f) && nkeys < 256) {
            unsigned ms; char name[8];
            if (line[0] == '#' || line[0] == '\n') continue;
            if (sscanf(line, "%u %7s", &ms, name) == 2) {
                keys[nkeys].ms = ms; keys[nkeys].adc = key_adc_of(name);
                strncpy(keys[nkeys].name, name, 7); nkeys++;
            }
        }
        fclose(f);
        return;
    }
    char *tmp = strdup(spec), *tok, *save = NULL;
    for (tok = strtok_r(tmp, ",", &save); tok && nkeys < 256; tok = strtok_r(NULL, ",", &save)) {
        unsigned ms; char name[8];
        if (sscanf(tok, "%u:%7s", &ms, name) == 2) {
            keys[nkeys].ms = ms; keys[nkeys].adc = key_adc_of(name);
            strncpy(keys[nkeys].name, name, 7); nkeys++;
        }
    }
    free(tmp);
}

/* Unicorn M-class does not retire EXC_RETURN reliably here. Run the firmware
 * SysTick handler as a call to a sentinel, then restore the interrupted context,
 * the same shape the earlier newfw Unicorn harness used. */
static int in_systick;
static void systick_maybe(uint32_t vt)
{
    static uint32_t next_ms;
    uint32_t primask = 0, ipsr = 0, vec, lr, pc;
    uint32_t saved[16], xpsr;
    int r;
    if (in_systick) return;
    if (!(syst_csr & 1) || !(syst_csr & 2)) return;
    if (now_ms() < next_ms) return;
    next_ms = now_ms() + 1;
    uc_reg_read(uc, UC_ARM_REG_PRIMASK, &primask);
    uc_reg_read(uc, UC_ARM_REG_IPSR, &ipsr);
    if ((primask & 1) || (ipsr & 0x1ff)) return;
    uc_mem_read(uc, vt + 15 * 4, &vec, 4);
    for (r = 0; r < 13; r++)
        uc_reg_read(uc, UC_ARM_REG_R0 + r, &saved[r]);
    uc_reg_read(uc, UC_ARM_REG_SP, &saved[13]);
    uc_reg_read(uc, UC_ARM_REG_LR, &saved[14]);
    uc_reg_read(uc, UC_ARM_REG_PC, &saved[15]);
    uc_reg_read(uc, UC_ARM_REG_XPSR, &xpsr);
    lr = 0x0309f041; /* sentinel | thumb */
    pc = vec | 1;
    uc_reg_write(uc, UC_ARM_REG_LR, &lr);
    in_systick = 1;
    uc_emu_start(uc, pc, 0x0309f040, 0, 200000);
    in_systick = 0;
    for (r = 0; r < 13; r++)
        uc_reg_write(uc, UC_ARM_REG_R0 + r, &saved[r]);
    uc_reg_write(uc, UC_ARM_REG_SP, &saved[13]);
    uc_reg_write(uc, UC_ARM_REG_LR, &saved[14]);
    uc_reg_write(uc, UC_ARM_REG_PC, &saved[15]);
    uc_reg_write(uc, UC_ARM_REG_XPSR, &xpsr);
}

int main(int argc, char **argv)
{
    const char *img = NULL, *png = NULL, *disk_path = NULL, *log_path = NULL, *keyspec = NULL;
    uint32_t stop_ms = 20000, wall_s = 120;
    uint32_t sp, pc, vt;
    int i;
    uc_hook hk;
    uc_err err;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--ms") && i + 1 < argc) stop_ms = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--png") && i + 1 < argc) png = argv[++i];
        else if (!strcmp(argv[i], "--disk") && i + 1 < argc) disk_path = argv[++i];
        else if (!strcmp(argv[i], "--log") && i + 1 < argc) log_path = argv[++i];
        else if (!strcmp(argv[i], "--keys") && i + 1 < argc) keyspec = argv[++i];
        else if (!strcmp(argv[i], "--wall") && i + 1 < argc) wall_s = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--panel-ns") && i + 1 < argc) panel_byte_ns = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sram-wait") && i + 1 < argc) sram_wait = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--shots") && i + 1 < argc) {
            char *tmp = strdup(argv[++i]), *tok, *save = NULL;
            for (tok = strtok_r(tmp, ",", &save); tok && nshots < 32; tok = strtok_r(NULL, ",", &save)) {
                unsigned ms; char path[256];
                if (sscanf(tok, "%u:%255s", &ms, path) == 2) {
                    shots[nshots].ms = ms; strncpy(shots[nshots].path, path, 255); nshots++;
                }
            }
            free(tmp);
        } else if (argv[i][0] != '-') img = argv[i];
    }
    if (!img) {
        fprintf(stderr, "usage: echo-mini-emu IMAGE [--ms N] [--png OUT] [--disk DISK] [--keys FILE|MS:KEY,...] [--shots MS:PNG,...] [--log FILE]\n");
        return 2;
    }
    if (log_path) logf = fopen(log_path, "w");
    if (disk_path) disk = fopen(disk_path, "rb");
    if (keyspec) load_keys(keyspec);

    if (uc_open(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS, &uc) != UC_ERR_OK) {
        fprintf(stderr, "uc_open failed\n");
        return 1;
    }
    sram = calloc(1, SRAM_SIZE);
    hram = calloc(1, HR_SIZE);
    uc_mem_map_ptr(uc, SRAM_BASE, SRAM_SIZE, UC_PROT_ALL, sram);
    uc_mem_map_ptr(uc, HR_BASE, HR_SIZE, UC_PROT_ALL, hram);
    {
        uint16_t halt = 0xe7fe; /* b . */
        uc_mem_write(uc, 0x0309f040, &halt, 2);
    }
    uc_mmio_map(uc, 0x40000000, 0x200000, mmio_read, (void *)(uintptr_t)0x40000000, mmio_write, (void *)(uintptr_t)0x40000000);
    uc_mmio_map(uc, 0x50000000, 0x40000, mmio_read, (void *)(uintptr_t)0x50000000, mmio_write, (void *)(uintptr_t)0x50000000);
    uc_mmio_map(uc, 0x60000000, 0xC0000, mmio_read, (void *)(uintptr_t)0x60000000, mmio_write, (void *)(uintptr_t)0x60000000);
    uc_mmio_map(uc, 0xE000E000, 0x1000, mmio_read, (void *)(uintptr_t)0xE000E000, mmio_write, (void *)(uintptr_t)0xE000E000);
    uc_hook_add(uc, &hk, UC_HOOK_CODE, (void *)hook_code, NULL, 1, 0);

    if (load_img(img, &sp, &pc, &vt)) {
        fprintf(stderr, "bad image %s\n", img);
        return 1;
    }
    {
        char b[96];
        snprintf(b, sizeof b, "vectors sp=%08x pc=%08x vt=%08x", sp, pc, vt);
        log_line(b);
    }
    uc_reg_write(uc, UC_ARM_REG_SP, &sp);
    {
        uint32_t apsr_pc = pc;
        uc_reg_write(uc, UC_ARM_REG_PC, &apsr_pc);
    }
    log_line("boot: image loaded");

    uint32_t last_pc = 0, same = 0;
    while (now_ms() < stop_ms) {
        apply_keys();
        apply_shots();
        if (wdt_on && wdt_kick_us && sim_us - wdt_kick_us > 2700000ull) {
            log_line("HANG watchdog expired");
            hang_logged = 1;
            break;
        }
        systick_maybe(vt);
        uc_reg_read(uc, UC_ARM_REG_PC, &pc);
        err = uc_emu_start(uc, pc | 1, 0, 0, 20000);
        if (err != UC_ERR_OK) {
            char b[96];
            uc_reg_read(uc, UC_ARM_REG_PC, &pc);
            snprintf(b, sizeof b, "HANG unicorn %s pc=%08x t=%u ms", uc_strerror(err), pc, now_ms());
            log_line(b);
            hang_logged = 1;
            break;
        }
        uc_reg_read(uc, UC_ARM_REG_PC, &pc);
        if (pc == last_pc) same++; else { same = 0; last_pc = pc; }
        if (same > 200000) {
            char b[80];
            snprintf(b, sizeof b, "HANG pc stuck %08x t=%u ms", pc, now_ms());
            log_line(b);
            hang_logged = 1;
            break;
        }
        (void)wall_s;
    }
    apply_shots();
    if (png) png_write(png);
    {
        char b[160];
        uc_reg_read(uc, UC_ARM_REG_PC, &pc);
        snprintf(b, sizeof b, "stop t=%u ms pc=%08x hz=%u lit=%d hold=%d backlight=%d mmc_cmds=%u writes=%u hang=%d insn=%llu",
                 now_ms(), pc, cpu_hz, fb_lit(), (gpio2_dr >> 6) & 1, (gpio2_dr >> 4) & 1, mmc_cmds, mmc_writes, hang_logged,
                 (unsigned long long)insn);
        log_line(b);
    }
    if (logf) fclose(logf);
    if (disk) fclose(disk);
    uc_close(uc);
    return 0;
}
