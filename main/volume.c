#include "nh.h"
#include <stdatomic.h>
static FATFS fs[2];
static Region part[2];
static bool handed;
static atomic_bool private_write;
atomic_bool staged;
bool available, clean_public;
static atomic_uint epoch, last_write;
static unsigned snapshot, seen;
static uint32_t since;
static uint8_t scratch[512] __attribute__((aligned(4)));
uint32_t le32(const uint8_t *b) { return b[0] | (b[1] << 8) | (b[2] << 16) | ((uint32_t)b[3] << 24); }
static uint16_t le16(const uint8_t *b) { return b[0] | (b[1] << 8); }
static bool bounds(uint32_t s, uint32_t n, uint32_t len) { return n && s < len && n <= len - s; }
static bool boot_sector(const uint8_t *b, Region *r) {
    uint32_t n = le16(b + 19);
    if (!n)
        n = le32(b + 32);
    if ((b[0] != 0xeb && b[0] != 0xe9) || le16(b + 510) != 0xaa55 || le16(b + 11) != 512 || !b[13] ||
        (b[13] & (b[13] - 1)) || !le16(b + 14) || !b[16] || b[16] > 2 || !n || n > r->count)
        return false;
    uint32_t fat = le16(b + 22);
    if (!fat)
        fat = le32(b + 36);
    uint64_t header = le16(b + 14) + (uint64_t)fat * b[16] + (le16(b + 17) + 15) / 16;
    if (!fat || header >= n)
        return false;
    uint32_t clusters = (n - header) / b[13];
    if (clusters < 4085 || clusters >= 0xffffff5 || ((clusters >= 65525) != (le16(b + 22) == 0)))
        return false;
    if ((uint64_t)fat * 512 < (uint64_t)(clusters + 2) * (clusters >= 65525 ? 4 : 2))
        return false;
    r->count = n;
    return true;
}
static bool layout(uint32_t n) {
    uint8_t b[512] __attribute__((aligned(4)));
    memset(part, 0, sizeof(part));
    if (!n || !hw_rw(0, b, 1, false) || le16(b + 510) != 0xaa55)
        return false;
    Region single = {0, n};
    if (boot_sector(b, &single)) {
        // A BPB overlapping a plausible MBR is ambiguous. Do not accidentally expose partition 2.
        for (unsigned i = 0; i < 4; i++) {
            const uint8_t *p = b + 446 + i * 16;
            if ((p[0] == 0 || p[0] == 128) && p[4] && le32(p + 8) && bounds(le32(p + 8), le32(p + 12), n))
                return false;
        }
        part[0] = single;
        return true;
    }
    for (int i = 0; i < 4; i++) {
        const uint8_t *p = b + 446 + 16 * i;
        uint32_t s = le32(p + 8), len = le32(p + 12);
        if (!p[4] && !s && !len)
            continue;
        if (i >= 2 || !s || !bounds(s, len, n) ||
            (p[4] != 4 && p[4] != 6 && p[4] != 11 && p[4] != 12 && p[4] != 14))
            return false;
        part[i] = (Region){s, len};
    }
    if (!part[0].count || (part[1].count && part[1].first < part[0].first + part[0].count))
        return false;
    for (int i = 0; i < 2; i++)
        if (part[i].count) {
            if (!hw_rw(part[i].first, b, 1, false) || !boot_sector(b, &part[i]))
                return false;
        }
    return true;
}
#include "stage_map.inc"
unsigned usb_version(void) { return atomic_load(&epoch); }
bool usb_quiet(void) {
    return !(usb_version() & 1) && (uint32_t)(now_ms() - atomic_load(&last_write)) >= 2000;
}
DSTATUS media_status(BYTE d) {
    if (d > 1 || !part[d].count)
        return STA_NOINIT;
    return (d ? !private_write : handed) ? STA_PROTECT : 0;
}
// FatFs never reaches the card except through this range and ownership check.
static DRESULT io(BYTE d, void *buf, uint32_t s, UINT n, bool wr) {
    if (d > 1 || !bounds(s, n, part[d].count))
        return RES_PARERR;
    if (wr && media_status(d))
        return RES_WRPRT;
    while (n) {
        UINT step = n > 8 ? 8 : n;
        bus_lock(false);
        uint32_t physical = part[d].first + s;
        bool ok = d ? ((!handed || staged) && (!wr || private_write) &&
                       (!container.mapped || map_page(s, &physical, &step)))
                    : unchanged();
        if (ok)
            ok = hw_rw(physical, buf, step, wr);
        bus_unlock();
        if (!ok)
            return RES_ERROR;
        buf = (uint8_t *)buf + step * 512;
        s += step;
        n -= step;
    }
    return RES_OK;
}
DRESULT media_read(BYTE d, BYTE *b, uint32_t s, UINT n) { return io(d, b, s, n, false); }
DRESULT media_write(BYTE d, const BYTE *b, uint32_t s, UINT n) { return io(d, (void *)b, s, n, true); }
DRESULT media_ioctl(BYTE d, BYTE cmd, void *b) {
    if (d > 1 || !part[d].count)
        return RES_PARERR;
    switch (cmd) {
    case CTRL_SYNC:
        return RES_OK; // synchronous SDMMC writes, no application write-back cache
    case GET_SECTOR_SIZE:
        *(WORD *)b = 512;
        break;
    case GET_SECTOR_COUNT:
        *(LBA_t *)b = part[d].count;
        break;
    case GET_BLOCK_SIZE:
        *(DWORD *)b = 1;
        break;
    default:
        return RES_PARERR; // including TRIM
    }
    return RES_OK;
}
unsigned version_id(void) { return snapshot; }
bool unchanged(void) { return snapshot == atomic_load(&epoch); }
bool view(void) {
    snapshot = atomic_load(&epoch);
    if (!available || (snapshot & 1))
        return false;
    return f_mount(&fs[0], "0:", 1) == FR_OK && !fs[0].volbase && unchanged();
}
bool observed(void) {
    uint32_t t = now_ms();
    if (seen != snapshot) {
        seen = snapshot;
        since = t;
        return false;
    }
    return unchanged() && t - since >= 1200 && t - atomic_load(&last_write) >= 1800;
}
static bool clean_volume(unsigned d) {
    uint8_t b[512] __attribute__((aligned(4)));
    FATFS *v = &fs[d];
    if (v->fs_type != FS_FAT16 && v->fs_type != FS_FAT32)
        return false;
    for (int i = 0; i < v->n_fats; i++) {
        if (media_read(d, b, v->fatbase + i * v->fsize, 1) != RES_OK)
            return false;
        if (v->fs_type == FS_FAT32 ? (le32(b + 4) & 0x0c000000) != 0x0c000000
                                   : (le16(b + 2) & 0xc000) != 0xc000)
            return false;
    }
    return true;
}
bool disk_start(uint32_t n) {
    clean_public = false;
    memset(&container, 0, sizeof(container));
    available = staged = handed = private_write = false;
    snapshot = epoch = 2;
    seen = 0;
    last_write = now_ms();
    if (!layout(n))
        return false;
    register_drives();
    available = true;
    if (!view()) {
        available = false;
        return false;
    }
    clean_public = clean_volume(0);
    // Never write a physical second partition. A validated ordinary file is the only stage.
    part[1].count = 0;
    if (map_container() && f_mount(&fs[1], "1:", 1) == FR_OK && !fs[1].volbase && clean_volume(1)) {
        char m[32] = {0};
        size_t len;
        if (read_small("1:/NHSTAGE.ID", m, sizeof(m) - 1, &len) && len == strlen(MARKER) &&
            !memcmp(m, MARKER, len))
            staged = private_write = true;
    }
    return true;
}
void give_to_usb(void) {
    f_mount(NULL, "0:", 0);
    handed = true;
}
uint32_t capacity(void) { return available && handed ? part[0].count : 0; }
bool usb_blocks(uint32_t lba, uint32_t off, void *buf, uint32_t n, bool write) {
    if (!buf || !n || off >= 512 || lba >= capacity() ||
        (uint64_t)n + off > (uint64_t)(capacity() - lba) * 512)
        return false;
    bus_lock(true);
    if (write)
        atomic_fetch_add(&epoch, 1);
    bool ok = true;
    if (write && container.mapped && staged && (off || n % 512 || !map_intact(lba, buf, n / 512))) {
        staged = false;
        private_write = false;
    }
    while (n && ok) {
        uint32_t sector = part[0].first + lba;
        uint32_t step = n >= 512 && !off ? (n / 512) * 512 : ((512 - off) < n ? 512 - off : n);
        // Export a partition as a single volume. Translate BPB_HiddSec only on the virtual boot sector.
        if (step < 512 || (!lba && part[0].first)) {
            if (step > 512)
                step = 512;
            ok = hw_rw(sector, scratch, 1, false);
            if (ok && write) {
                uint8_t hidden[4];
                memcpy(hidden, scratch + 28, 4);
                memcpy(scratch + off, buf, step);
                if (!lba && part[0].first)
                    memcpy(scratch + 28, hidden, 4);
                ok = hw_rw(sector, scratch, 1, true);
            } else if (ok) {
                if (!lba && part[0].first)
                    memset(scratch + 28, 0, 4);
                memcpy(buf, scratch + off, step);
            }
        } else
            ok = hw_rw(sector, buf, step / 512, write);
        buf = (uint8_t *)buf + step;
        n -= step;
        lba += (off + step) / 512;
        off = 0;
    }
    if (write) {
        last_write = now_ms();
        atomic_fetch_add(&epoch, 1);
    }
    bus_unlock();
    return ok;
}
uint64_t space_left(void) {
    FATFS *v;
    DWORD n;
    if (!staged || f_getfree("1:", &n, &v) != FR_OK)
        return 0;
    return (uint64_t)n * v->csize * 512;
}
// Exactly ceil(size/cluster) entries followed by EOC. A loop can never end in EOC.
bool check_chain(FIL *f) {
    FATFS *v = f->obj.fs;
    uint32_t c = f->obj.sclust, per = v->csize * 512;
    uint32_t left = ((uint64_t)f_size(f) + per - 1) / per;
    if (!left)
        return c == 0;
    if (left > v->n_fatent - 2)
        return false;
    uint8_t fat[512] __attribute__((aligned(4)));
    uint32_t width = v->fs_type == FS_FAT32 ? 4 : 2, prev = UINT32_MAX;
    while (left--) {
        if (c < 2 || c >= v->n_fatent)
            return false;
        uint32_t pos = c * width, s = v->fatbase + pos / 512;
        if (prev != s && media_read(v->pdrv, fat, s, 1) != RES_OK)
            return false;
        prev = s;
        c = width == 4 ? le32(fat + pos % 512) & 0xfffffff : le16(fat + pos % 512);
    }
    return c >= (width == 4 ? 0xffffff8 : 0xfff8);
}
