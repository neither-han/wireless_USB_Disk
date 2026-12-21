#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include "ff.h"
#include "diskio.h"
#define PATH_LEN 384
#define CHUNK 8192
#define UP_LIMIT (256u * 1024 * 1024)
#define CONFIG_PATH "0:/NHCFG/WIFI.TXT"
#define BACKUP_PATH "0:/NHCFG/WIFI.BAK"
#define MARKER "NH-R02-STAGE-1"
typedef struct {
    uint32_t first, count;
} Region;
typedef struct {
    char ap[33], key[64], ip[16], mask[16], sta[33], pass[64], mode[7], addr[16], netmask[16], gw[16];
} Network;
typedef struct {
    char name[256], state[16], id[9];
    uint32_t size;
} Entry;
typedef int (*Stream)(void *, uint8_t *, int);
typedef bool (*Visit)(void *, const Entry *);
extern bool staged, available, clean_public;
extern uint8_t data_buf[CHUNK];
extern const char *config_status;
extern Network active;
extern const char *source;
uint32_t le32(const uint8_t *b);
bool decode(const char *uri, char out[PATH_LEN], bool root);
bool safe_name(const char *s);
bool reserved_name(const char *s);
void defaults_for_device(Network *c, const char id[13]);
void card_identity(char hex[65]);
bool can_configure(void);
bool config_at_root(void);
bool parse(char *text, size_t length, Network *out);
bool validate(const Network *cfg);
bool overlaps(uint32_t ip, uint32_t mask, const Network *c);
bool utf8(const char *s);
void digest(const void *data, size_t n, char hex[65]);
bool read_small(const char *p, void *buf, size_t cap, size_t *n);
bool write_new(const char *p, const void *buf, size_t n);
void boot_config(bool cold);
bool terminated(const Network *c);
int queue_config(const Network *c);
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
int list_files(const char *path, Visit fn, void *ctx);
int upload(const char *name, uint32_t n, Stream read, void *ctx, Entry *out, char hash[65]);
int download(const char *path, bool queued, Stream send, void *ctx);
void merge_jobs(uint64_t budget);
bool job_status(const char *id, Entry *e);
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
