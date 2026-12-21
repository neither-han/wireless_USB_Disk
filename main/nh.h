#pragma once
#include "diskio.h"
#include "ff.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define PATH_LEN 384
#if defined(ESP_PLATFORM)
#include "sdkconfig.h"
#define CHUNK (CONFIG_NH_CHUNK_KB * 1024)
#else
#define CHUNK 16384
#endif
#include <stdatomic.h>
#define UP_LIMIT UINT32_MAX
#define CONFIG_PATH "0:/WIFI.TXT"
typedef struct {
    uint32_t first, count;
} Region;
typedef struct {
    bool upload, delete_files;
    char sta[33], pass[64], mode[7], addr[16], netmask[16], gw[16];
} Network;
typedef struct {
    char name[256], state[16], id[9];
    uint32_t size;
} Entry;
typedef int (*Stream)(void *, uint8_t *, int);
typedef bool (*Visit)(void *, const Entry *);
extern bool available;
extern uint8_t *data_buf;
bool buffers_init(void);
bool take_volume(void);
bool web_owned(void);
bool usb_quiet(void);
void note_usb(void);
bool read_network(Network *out);
uint32_t le32(const uint8_t *b);
bool decode(const char *uri, char out[PATH_LEN], bool root);
bool safe_name(const char *s);
bool reserved_name(const char *s);

bool parse(char *text, size_t length, Network *out);
bool validate(const Network *cfg);

bool utf8(const char *s);
void digest(const void *data, size_t n, char hex[65]);
bool read_small(const char *p, void *buf, size_t cap, size_t *n);
int remove_file(const char *path, unsigned expected);
unsigned usb_version(void);
bool disk_start(uint32_t sectors);
void give_to_usb(void);
bool view(void);
bool unchanged(void);
unsigned version_id(void);
bool observed(void);
uint32_t capacity(void);
bool usb_blocks(uint32_t lba, uint32_t off, void *buf, uint32_t n, bool write);
bool check_chain(FIL *f);
uint64_t space_left(void);
unsigned orphan_count(void);
int list_files(const char *path, Visit fn, void *ctx);
int upload(const char *name, uint32_t n, Stream read, void *ctx, Entry *out, char hash[65]);
int download(const char *path, Stream send, void *ctx);
bool hw_rw(uint32_t lba, void *buf, uint32_t sectors, bool write);
uint32_t now_ms(void);
uint32_t random_id(void);
void bus_lock(bool usb);
void bus_unlock(void);
void register_drives(void);
DSTATUS media_status(BYTE d);
DRESULT media_read(BYTE d, BYTE *b, uint32_t s, UINT n);
DRESULT media_write(BYTE d, const BYTE *b, uint32_t s, UINT n);
DRESULT media_ioctl(BYTE d, BYTE cmd, void *b);
