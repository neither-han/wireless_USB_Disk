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
    for (int i = 0; i < (second ? 2 : 1); i++) {
        uint8_t *p = b + 446 + 16 * i;
        p[4] = 12;
        uint32_t s = i ? second : 2048, n = VOL;
        memcpy(p + 8, &s, 4);
        memcpy(p + 12, &n, 4);
    }
    assert(hw_rw(0, b, 1, true));
}
void init_disk(void) {
    assert(buffers_init());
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
    mbr(0);
    formatting = true;
    MKFS_PARM options = {.fmt = FM_FAT32 | FM_SFD, .n_fat = 2, .au_size = 16384};
    assert(!f_mkfs("0:", &options, data_buf, CHUNK));
    formatting = false;
    assert(disk_start(CARD));
    give_to_usb();
    assert(capacity()==VOL);
    assert(!usb_blocks(VOL, 0, data_buf, 1, true) && !usb_blocks(VOL - 1, 511, data_buf, 2, true));
    assert(!usb_blocks(1, 512, data_buf, 1, true) && media_write(0, data_buf, 1, 1) == RES_WRPRT);
    assert(media_read(0, data_buf, VOL, 1) == RES_PARERR);
    assert(usb_blocks(0, 0, data_buf, 512, false) && le32(data_buf + 28) == 0);
    data_buf[65] ^= 1;
    assert(usb_blocks(0, 0, data_buf, 512, true));
    assert(view());
    observed();
    advance();
}
void interrupt_usb(void) {
    uint8_t b[512];
    assert(usb_blocks(1, 0, b, 512, false) && usb_blocks(1, 0, b, 512, true));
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

static int input(void *ctx, uint8_t *buf, int n) {
    int *count=ctx;
    if(*count<=0)return -1;
    n=n>*count?*count:n;
    for(int i=0;i<n;i++)buf[i]=(uint8_t)((*count)--);
    return n;
}
static int output(void *ctx,uint8_t *buf,int n) {
    int *count=ctx;
    for(int i=0;i<n;i++)assert(buf[i]==(uint8_t)((*count)--));
    return n;
}
int main(void){
    init_disk();
    puts("PASS MBR validation, FAT32, range and ownership");
    for(int i=0;i<4;i++){
        char txt[256]; Network cfg;
        int n=snprintf(txt,sizeof(txt),"version=1\n[sta]\nssid=Lab\npassword=example123\nmode=dhcp\n[web]\nallow_upload=%d\nallow_delete=%d\n",i&1,i>>1);
        assert(parse(txt,n,&cfg)&&cfg.upload==(i&1)&&cfg.delete_files==(i>>1));
    }
    char legacy[]="version=1\n[sta]\nssid=Lab\npassword=example123\nmode=dhcp\n";
    Network cfg;
    assert(parse(legacy,strlen(legacy),&cfg)&&!cfg.upload&&!cfg.delete_files);
    char path[PATH_LEN];
    assert(!decode("WiFi%2ETxt",path,false)&&!decode("NHUP00AF.TMP",path,false)&&!decode("../bad",path,false));
    puts("PASS legacy read-only, four permissions and reserved names");
    simulate_host("0:/WIFI.TXT","protected");
    simulate_host("0:/fixture.csv","usb");
    unsigned version=usb_version();
    tick+=2999;
    assert(!take_volume());
    tick++;
    assert(take_volume()&&!capacity());
    assert(!usb_blocks(2,0,data_buf,512,true));
    assert(remove_file("WIFI.TXT",version)==403);
    Entry ent={0}; char hash[65]; int len=100;
    assert(upload("fixture.csv",100,input,&len,&ent,hash)==409);
    assert(upload("abort.csv",4097,input,&len,&ent,hash)==408);
    assert(f_stat("0:/abort.csv",NULL)==FR_NO_FILE);
    len=1048593;
    assert(upload("capture.bin",len,input,&len,&ent,hash)==201&&!len);
    give_to_usb();
    assert(!web_owned()&&upload("bad.bin",12,input,&len,&ent,hash)==403);
    assert(view());observed(); advance();
    len=1048593;assert(download("capture.bin",output,&len)==200&&!len);
    puts("PASS 2999/3000ms, abort, overwrite, 1MiB+17 verified download");
    version=usb_version();
    simulate_host("0:/fixture.csv","new");
    tick+=3001;
    assert(take_volume());
    assert(remove_file("fixture.csv",version)==409);
    assert(remove_file("capture.bin",usb_version())==200);
    assert(f_stat("0:/capture.bin",NULL)==FR_NO_FILE);
    give_to_usb();
    fclose(image);
    puts("PASS stale delete rejected and direct deletion");
}
