// Fixed extents of a host-created file. Never open it for FAT writes.
// Members are immutable while MSC is installed. Invalidation is one-way per boot.
typedef struct {
    uint32_t start, count, offset;
} Extent;
static struct {
    Extent ext[64];
    uint32_t used, dir, slot, fat, fsize, nfat, width, data, cluster;
    uint8_t original[32], bpb[64];
    bool mapped;
} container;
static uint32_t fat_entry(const uint8_t *b, uint32_t w) { return w == 4 ? le32(b) & 0x0fffffff : le16(b); }
static bool map_container(void) {
    FATFS *v = &fs[0];
    FIL f = {0};
    if (f_open(&f, "0:/NHSTAGE.BIN", FA_READ) != FR_OK)
        return false;
    uint32_t c = f.obj.sclust, w = v->fs_type == FS_FAT32 ? 4 : 2;
    bool ok = f_size(&f) == STAGE_SECTORS * 512u && f.dir_sect < v->volbase + part[0].count && f.dir_ptr &&
              v->win && f.dir_ptr >= v->win && f.dir_ptr <= v->win + 480;
    if (ok) {
        container.dir = f.dir_sect;
        container.slot = f.dir_ptr - v->win;
        memcpy(container.original, f.dir_ptr, 32);
        ok = !memcmp(container.original, "NHSTAGE BIN", 11);
    }
    if (f_close(&f) != FR_OK || !ok)
        return false;
    container.fat = v->fatbase;
    container.fsize = v->fsize;
    container.nfat = v->n_fats;
    container.width = w;
    container.cluster = v->csize;
    container.data = v->database;
    uint32_t last = UINT32_MAX;
    uint8_t buf[512] __attribute__((aligned(4))), mirror[512] __attribute__((aligned(4)));
    for (uint32_t off = 0; off < STAGE_SECTORS; off += v->csize) {
        if (c < 2 || c >= v->n_fatent)
            return false;
        uint32_t s = v->database + (c - 2) * v->csize;
        if (!bounds(s, v->csize, part[0].count))
            return false;
        Extent *e = container.used ? &container.ext[container.used - 1] : NULL;
        if (!e || s != e->start + e->count) {
            if (container.used >= 64)
                return false;
            e = &container.ext[container.used++];
            *e = (Extent){s, 0, off};
        }
        e->count += v->csize;
        uint32_t sector = v->fatbase + c * w / 512;
        if (sector != last) {
            if (media_read(0, buf, sector, 1) != RES_OK)
                return false;
            if (v->n_fats == 2 && media_read(0, mirror, sector + v->fsize, 1) != RES_OK)
                return false;
            last = sector;
        }
        uint32_t next = fat_entry(buf + c * w % 512, w);
        if (v->n_fats == 2 && next != fat_entry(mirror + c * w % 512, w))
            return false;
        c = next;
    }
    if (c < (w == 4 ? 0xffffff8u : 0xfff8u))
        return false;
    // Windows can update volume flags on mount. Permit that when the geometry is unchanged.
    if (media_read(0, buf, 0, 1) != RES_OK)
        return false;
    memcpy(container.bpb, buf, sizeof(container.bpb));
    container.mapped = true;
    part[1] = (Region){0, STAGE_SECTORS};
    return true;
}
static bool map_page(uint32_t logical, uint32_t *phys, UINT *step) {
    for (unsigned i = 0; i < container.used; i++) {
        const Extent *e = &container.ext[i];
        uint32_t rel = logical - e->offset;
        if (rel >= e->count)
            continue;
        *phys = part[0].first + e->start + rel;
        if (*step > e->count - rel)
            *step = e->count - rel;
        return true;
    }
    return false;
}
// Called inside USB's bus lock, before any affected sector is changed.
// USB wins even on reassignment of the staging file. Block subsequent private I/O.
static bool map_intact(uint32_t lba, const uint8_t *src, uint32_t n) {
    if (!container.mapped || !staged)
        return true;
    if (!lba &&
        (memcmp(src + 11, container.bpb + 11, 17) ||
         memcmp(src + 32, container.bpb + 32, container.width == 4 ? 32 : 4) || le16(src + 510) != 0xaa55))
        return false;
    if (container.dir - lba < n) {
        const uint8_t *p = src + (container.dir - lba) * 512 + container.slot;
        const uint8_t *o = container.original;
        if (memcmp(p, o, 11) || (p[11] & 0x18) || memcmp(p + 20, o + 20, 2) || memcmp(p + 26, o + 26, 6))
            return false;
    }
    for (unsigned i = 0; i < container.used; i++) {
        const Extent *e = &container.ext[i];
        if (lba < e->start + e->count && e->start < lba + n)
            return false;
        uint32_t first = (e->start - container.data) / container.cluster + 2;
        uint32_t end = first + e->count / container.cluster;
        uint32_t width = container.width;
        for (unsigned j = 0; j < container.nfat; j++) {
            uint32_t base = container.fat + j * container.fsize;
            uint32_t a = base + first * width / 512, b = base + (end - 1) * width / 512;
            if (lba > b || lba + n <= a)
                continue;
            uint32_t lo = lba > a ? (lba - base) * (512 / width) : first;
            uint32_t hi = lba + n <= b ? (lba + n - base) * (512 / width) : end;
            for (uint32_t c = lo; c < hi; c++) {
                const uint8_t *entry = src + (base + c * width / 512 - lba) * 512 + (c * width % 512);
                uint32_t next = fat_entry(entry, width);
                if (c + 1 < end) {
                    if (next != c + 1)
                        return false;
                } else if (i + 1 < container.used) {
                    if (next != (container.ext[i + 1].start - container.data) / container.cluster + 2)
                        return false;
                } else if (next < (width == 4 ? 0xffffff8u : 0xfff8u))
                    return false;
            }
        }
    }
    return true;
}
