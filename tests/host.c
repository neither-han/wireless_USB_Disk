#include "nh.h"
#include <assert.h>
#include <time.h>
#include <io.h>
#include <winioctl.h>
#define VOL 6553600u
#define CARD (2048 + 2 * VOL)
PARTITION VolToPart[2] = {{0, 0}, {1, 0}};
static FILE *image;
static bool formatting, host;
static uint32_t tick, sequence;
void *ff_memalloc(UINT n) { return malloc(n); }
void ff_memfree(void *p) { free(p); }
void bus_lock(bool usb) {}
void bus_unlock(void) {}
uint32_t now_ms(void) { return tick; }
void advance(void) { tick += 2500; }
uint32_t random_id(void) { return ++sequence; }
void register_drives(void) {}
static unsigned fake_card = 1;
void card_identity(char hex[65]) { digest(&fake_card, sizeof(fake_card), hex); }
void single_boot(unsigned id, int cold) {
    fake_card = id;
    assert(disk_start(CARD));
    staged = false;
    boot_config(cold);
    give_to_usb();
    advance();
    assert(view());
    observed();
    advance();
}
int no_card_defaults(void) {
    Network c;
    defaults_for_device(&c, "112233AABBCC");
    return validate(&c) && !strcmp(c.ap, "NH-112233AABBCC") && !strcmp(c.key, "112233AABBCC") && !*c.sta;
}
bool hw_rw(uint32_t s, void *p, uint32_t n, bool w) {
    assert(image && s < CARD && n <= CARD - s);
    if (_fseeki64(image, (int64_t)s * 512, SEEK_SET))
        return false;
    return (w ? fwrite(p, 512, n, image) : fread(p, 512, n, image)) == n;
}
DSTATUS disk_status(BYTE d) { return formatting || (host && !d) ? 0 : media_status(d); }
DSTATUS disk_initialize(BYTE d) { return disk_status(d); }
DRESULT disk_read(BYTE d, BYTE *b, LBA_t s, UINT n) {
    if (host && !d)
        return usb_blocks(s, 0, b, n * 512, false) ? RES_OK : RES_ERROR;
    if (formatting)
        return hw_rw(2048 + VOL * d + s, b, n, false) ? RES_OK : RES_ERROR;
    return media_read(d, b, s, n);
}
DRESULT disk_write(BYTE d, const BYTE *b, LBA_t s, UINT n) {
    if (host && !d)
        return usb_blocks(s, 0, (void *)b, n * 512, true) ? RES_OK : RES_ERROR;
    if (formatting)
        return hw_rw(2048 + VOL * d + s, (void *)b, n, true) ? RES_OK : RES_ERROR;
    return media_write(d, b, s, n);
}
DRESULT disk_ioctl(BYTE d, BYTE c, void *p) {
    if (formatting) {
        if (c == GET_SECTOR_COUNT)
            *(DWORD *)p = VOL;
        else if (c == GET_BLOCK_SIZE)
            *(DWORD *)p = 1;
        else if (c == GET_SECTOR_SIZE)
            *(WORD *)p = 512;
        else if (c != CTRL_SYNC)
            return RES_PARERR;
        return RES_OK;
    }
    return media_ioctl(d, c, p);
}
static void mbr(uint32_t second) {
    uint8_t b[512] = {0};
    b[510] = 85;
    b[511] = 170;
    for (int i = 0; i < 2; i++) {
        uint8_t *p = b + 446 + 16 * i;
        p[4] = 12;
        uint32_t s = i ? second : 2048, n = VOL;
        memcpy(p + 8, &s, 4);
        memcpy(p + 12, &n, 4);
    }
    assert(hw_rw(0, b, 1, true));
}
void reboot_disk(uint64_t budget) {
    assert(disk_start(CARD));
    boot_config(true);
    merge_jobs(budget);
    give_to_usb();
    advance();
    assert(view());
    observed();
    advance();
}
void init_disk(void) {
    assert(!image);
    image = tmpfile();
    assert(image);
    DWORD returned;
    assert(DeviceIoControl((HANDLE)_get_osfhandle(_fileno(image)), FSCTL_SET_SPARSE, NULL, 0, NULL, 0,
                           &returned, NULL));
    assert(!_chsize_s(_fileno(image), (int64_t)CARD * 512));
    assert(!disk_start(CARD));
    mbr(2049);
    assert(!disk_start(CARD));
    mbr(2048 + VOL);
    formatting = true;
    MKFS_PARM options = {.fmt = FM_FAT32 | FM_SFD, .n_fat = 2, .au_size = 16384};
    for (int d = 0; d < 2; d++)
        assert(!f_mkfs(d ? "1:" : "0:", &options, data_buf, CHUNK));
    formatting = false;
    assert(disk_start(CARD) && !staged && media_write(1, data_buf, 0, 1) == RES_WRPRT);
    formatting = true;
    assert(write_new("1:/NHSTAGE.ID", MARKER, strlen(MARKER)));
    formatting = false;
    reboot_disk(0);
    assert(staged && capacity() == VOL);
    assert(!usb_blocks(VOL, 0, data_buf, 1, true) && !usb_blocks(VOL - 1, 511, data_buf, 2, true));
    assert(!usb_blocks(1, 512, data_buf, 1, true) && media_write(0, data_buf, 1, 1) == RES_WRPRT);
    assert(media_read(0, data_buf, VOL, 1) == RES_PARERR);
    assert(usb_blocks(0, 0, data_buf, 512, false) && le32(data_buf + 28) == 0);
}
void interrupt_usb(void) {
    uint8_t b[4];
    assert(usb_blocks(0, 3, b, 4, false) && usb_blocks(0, 3, b, 4, true));
}
static uint32_t live_sector;
int simulate_host(const char *name, const char *text) {
    FATFS pc = {0};
    FIL f = {0};
    UINT n;
    host = true;
    assert(f_mount(&pc, "0:", 1) == FR_OK);
    assert(f_open(&f, name, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK);
    assert(f_write(&f, text, strlen(text), &n) == FR_OK && n == strlen(text) && f_sync(&f) == FR_OK);
    live_sector = pc.database + (f.obj.sclust - 2) * pc.csize;
    assert(f_close(&f) == FR_OK && f_mount(NULL, "0:", 0) == FR_OK);
    host = false;
    return 1;
}
void replace_live(void) {
    uint8_t b[4096];
    memset(b, 'B', sizeof(b));
    for (int k = 0; k < 32; k += 8)
        assert(usb_blocks(live_sector + k, 0, b, sizeof(b), true));
}
void corrupt_chain(void) {
    FATFS pc = {0};
    host = true;
    assert(f_mount(&pc, "0:", 1) == FR_OK);
    uint32_t c = (live_sector - pc.database) / pc.csize + 2;
    assert(usb_blocks(pc.fatbase + c / 128, c % 128 * 4, &c, 4, true));
    assert(f_mount(NULL, "0:", 0) == FR_OK);
    host = false;
}
// Host-only cluster map lets a second writer replay an equal-length capture while
// the firmware still holds its read handle. No access to a physical drive.
static uint32_t capture[16384];
void capture_mat(Stream input, unsigned size, int overwrite) {
    FATFS pc = {0};
    FIL f = {0};
    UINT written;
    uint8_t buf[16384];
    if (!overwrite) {
        host = true;
        assert(!f_mount(&pc, "0:", 1) && pc.csize == 32);
        assert(!f_mkdir("0:/Scope"));
        assert(!f_open(&f, "0:/Scope/Live.mat", FA_CREATE_NEW | FA_WRITE));
    }
    for (unsigned k = 0; size; k++) {
        unsigned n = size > sizeof(buf) ? sizeof(buf) : size;
        assert(k < 16384 && input(NULL, buf, n) == n);
        if (overwrite) {
            assert(usb_blocks(capture[k], 0, buf, n, true));
        } else {
            assert(!f_write(&f, buf, n, &written) && written == n);
            capture[k] = pc.database + (f.clust - 2) * pc.csize;
        }
        size -= n;
    }
    if (!overwrite) {
        assert(!f_close(&f) && !f_mount(NULL, "0:", 0));
        host = false;
    }
}
void set_full(int full) {
    FATFS *v;
    DWORD unused;
    static DWORD saved;
    assert(!f_getfree("1:", &unused, &v));
    if (full) {
        saved = v->free_clst;
        v->free_clst = 0;
    } else
        v->free_clst = saved;
}
int simulate_move(const char *a, const char *b) {
    FATFS pc = {0};
    host = true;
    assert(!f_mount(&pc, "0:", 1));
    int status = f_rename(a, b);
    assert(!f_mount(NULL, "0:", 0));
    host = false;
    return status;
}
int queue_text(char *s) {
    Network c;
    return parse(s, strlen(s), &c) ? queue_config(&c) : 400;
}
int validate_text(char *s) {
    Network c;
    return parse(s, strlen(s), &c);
}
int matches_active(char *s) {
    Network c;
    return parse(s, strlen(s), &c) && !memcmp(&active, &c, sizeof(c));
}
const char *selected(void) { return active.ap; }
const char *pending_state(void) { return config_status; }
