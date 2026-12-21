#include "nh.h"
#include <ctype.h>
#include <stdlib.h>
#include <strings.h>
#ifdef ESP_PLATFORM
#include "psa/crypto.h"
typedef psa_hash_operation_t Hash;
static bool begin(Hash *h) {
    *h = (Hash)PSA_HASH_OPERATION_INIT;
    return psa_hash_setup(h, PSA_ALG_SHA_256) == PSA_SUCCESS;
}
static bool add(Hash *h, const void *p, size_t n) { return psa_hash_update(h, p, n) == PSA_SUCCESS; }
static bool finish(Hash *h, uint8_t *out) {
    size_t n;
    return psa_hash_finish(h, out, 32, &n) == PSA_SUCCESS && n == 32;
}
#else
#include <openssl/sha.h>
typedef SHA256_CTX Hash;
static bool begin(Hash *h) { return SHA256_Init(h); }
static bool add(Hash *h, const void *p, size_t n) { return SHA256_Update(h, p, n); }
static bool finish(Hash *h, uint8_t *out) { return SHA256_Final(out, h); }
#endif
uint8_t *data_buf;
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#define BLOCK (CONFIG_NH_UPLOAD_KB * 1024)
#define DEPTH CONFIG_NH_UPLOAD_COUNT
typedef struct {
    FIL *file;
    uint8_t *block;
    UINT len;
} Pending;
static QueueHandle_t writes, replies;
static void writer(void *unused);
#else
#define BLOCK CHUNK
#define DEPTH 1
#define CONFIG_NH_READBACK 1
#endif

// Transfers are serialized. Reuse the same pool for the upload ring and download prefetch.
bool buffers_init(void) {
    size_t need = CHUNK;
#if CONFIG_NH_PIPELINE
    need *= 2;
#endif
    if (need < BLOCK * DEPTH)
        need = BLOCK * DEPTH;
#ifdef ESP_PLATFORM
#if CONFIG_NH_USE_PSRAM
    data_buf = heap_caps_malloc(need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
#if !CONFIG_NH_USE_PSRAM || CONFIG_NH_FALLBACK
    if (!data_buf && heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >
                         need + CONFIG_NH_RAM_RESERVE * 1024)
        data_buf = heap_caps_malloc(need, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
#endif
    writes = xQueueCreate(DEPTH, sizeof(Pending));
    replies = xQueueCreate(DEPTH, sizeof(bool));
    return data_buf && writes && replies && xTaskCreate(writer, "sd-write", 4608, NULL, 6, NULL) == pdPASS;
#else
    data_buf = malloc(need);
    return data_buf != NULL;
#endif
}
static bool end_hash(Hash *h, char out[65]) {
    uint8_t b[32];
    if (!finish(h, b))
        return false;
    for (int i = 0; i < 32; i++)
        sprintf(out + i * 2, "%02x", b[i]);
    return true;
}
void digest(const void *buf, size_t n, char hex[65]) {
    Hash h;
    if (!begin(&h) || !add(&h, buf, n) || !end_hash(&h, hex))
        abort();
}
bool read_small(const char *p, void *buf, size_t cap, size_t *n) {
    FIL f = {0};
    UINT got = 0;
    if (f_open(&f, p, FA_READ) != FR_OK)
        return false;
    *n = f_size(&f);
    bool ok = *n <= cap && f_read(&f, buf, *n, &got) == FR_OK && got == *n;
    return f_close(&f) == FR_OK && ok;
}
static bool put(FIL *f, void *p, UINT n) {
    UINT done;
    return f_write(f, p, n, &done) == FR_OK && done == n;
}
static bool get(FIL *f, void *p, UINT n) {
    UINT done;
    return f_read(f, p, n, &done) == FR_OK && done == n;
}
#if CONFIG_NH_READBACK
static const bool readback_enabled = true;
#else
static const bool readback_enabled = false;
#endif
static bool verify(const char *path, uint32_t size, const char *expected) {
    FIL f = {0};
    Hash h;
    char sum[65];
    if (f_open(&f, path, FA_READ) != FR_OK)
        return false;
    bool ok = f_size(&f) == size && check_chain(&f) && begin(&h);
    if (ok) {
        while (ok && size) {
            UINT k = size > CHUNK ? CHUNK : size;
            ok = get(&f, data_buf, k) && add(&h, data_buf, k);
            size -= k;
        }
        ok = end_hash(&h, sum) && ok && !strcmp(sum, expected);
    }
    return f_close(&f) == FR_OK && ok;
}
// Resolve each component against both FatFs names. Do not permit a short alias to select a long name.
static int resolve(const char *path, char dst[PATH_LEN]) {
    strcpy(dst, "0:/");
    while (*path) {
        const char *slash = strchr(path, '/');
        size_t n = slash ? (size_t)(slash - path) : strlen(path);
        if (!n || strlen(dst) + n + 1 >= PATH_LEN)
            return 400;
        char *leaf = dst + strlen(dst);
        memcpy(leaf, path, n);
        leaf[n] = 0;
        if (!safe_name(leaf))
            return 403;
        FILINFO info;
        if (f_stat(dst, &info) != FR_OK)
            return unchanged() ? 404 : 409;
        if (!safe_name(info.fname) || reserved_name(info.altname) || strcmp(leaf, info.fname))
            return 403;
        if (!slash)
            break;
        strcat(dst, "/");
        path = slash + 1;
    }
    return 200;
}
// Orphans can also be user-created. Count them, never delete solely by name.
unsigned orphan_count(void) {
    FF_DIR dir;
    FILINFO i;
    unsigned count = 0;
    if (f_opendir(&dir, "0:/") == FR_OK) {
        while (f_readdir(&dir, &i) == FR_OK && *i.fname) {
            if (!(i.fattrib & AM_DIR) && strlen(i.fname) == 12 && !strncasecmp(i.fname, "NHUP", 4) &&
                !strcasecmp(i.fname + 8, ".TMP"))
                ++count;
        }
        f_closedir(&dir);
    }
    return count;
}
int list_files(const char *path, Visit fn, void *ctx) {
    if (!view())
        return 503;
    char dirpath[PATH_LEN];
    int status = resolve(path, dirpath);
    if (status != 200)
        return status;
    bool ready = observed();
    FF_DIR dir;
    FILINFO i;
    if (f_opendir(&dir, dirpath) != FR_OK)
        return 404;
    for (;;) {
        if (f_readdir(&dir, &i) != FR_OK) {
            status = 409;
            break;
        }
        if (!*i.fname)
            break;
        if (!safe_name(i.fname) || reserved_name(i.altname))
            continue;
        Entry e = {.size = i.fsize};
        strcpy(e.name, i.fname);
        strcpy(e.state, (i.fattrib & AM_DIR) ? "dir" : ready ? "ready" : "busy");
        if (!fn(ctx, &e))
            break;
    }
    f_closedir(&dir);
    return unchanged() ? status : 409;
}
#ifdef ESP_PLATFORM
static void writer(void *unused) {
    Pending req;
    for (;;) {
        xQueueReceive(writes, &req, portMAX_DELAY);
        bool ok = put(req.file, req.block, req.len);
        xQueueSend(replies, &ok, portMAX_DELAY);
    }
}
#endif

int remove_file(const char *path, unsigned expected) {
    if (!web_owned() || expected != usb_version())
        return 409;
    char dst[PATH_LEN];
    int status = resolve(path, dst);
    if (status != 200)
        return status;
    FILINFO info;
    if (f_stat(dst, &info) != FR_OK || (info.fattrib & (AM_DIR | AM_RDO | AM_SYS | AM_HID)))
        return 403;
    return f_unlink(dst) == FR_OK ? 200 : 507;
}

int upload(const char *name, uint32_t n, Stream read, void *ctx, Entry *e, char hash[65]) {
    if (!web_owned() || !safe_name(name))
        return 403;
    if (!n)
        return 413;
    char dst[PATH_LEN], tmp[24];
    snprintf(dst, sizeof(dst), "0:/%s", name);
    FRESULT existing = f_stat(dst, NULL);
    if (existing != FR_NO_FILE)
        return existing == FR_OK ? 409 : 503;
    if (space_left() < (uint64_t)n + 65536)
        return 507;
    snprintf(tmp, sizeof(tmp), "0:/NHUP%04X.TMP", (unsigned)(random_id() & 0xffff));
    FIL f = {0};
    if (f_open(&f, tmp, FA_WRITE | FA_CREATE_NEW) != FR_OK)
        return 507;
    Hash h;
    bool started = begin(&h);
    int status = started ? 200 : 500;
    unsigned idx = 0;
#ifdef ESP_PLATFORM
    unsigned pending = 0;
    bool ok;
#endif
    for (uint32_t left = n; status == 200 && left;) {
#ifdef ESP_PLATFORM
        if (pending == DEPTH) {
            xQueueReceive(replies, &ok, portMAX_DELAY);
            --pending;
            if (!ok) {
                status = 507;
                break;
            }
        }
#endif
        uint8_t *block = data_buf + (idx++ % DEPTH) * BLOCK;
        int count = left > BLOCK ? BLOCK : left;
        int got = 0;
        while (got < count) {
            int r = read(ctx, block + got, count - got);
            if (r <= 0 || r > count - got)
                break;
            got += r;
        }
        if (got != count) {
            status = 408;
            break;
        }
        if (!add(&h, block, count)) {
            status = 500;
            break;
        }
#ifdef ESP_PLATFORM
        Pending req = {&f, block, count};
        xQueueSend(writes, &req, portMAX_DELAY);
        ++pending;
#else
        if (!put(&f, block, count))
            status = 507;
#endif
        left -= count;
    }
#ifdef ESP_PLATFORM
    while (pending) {
        xQueueReceive(replies, &ok, portMAX_DELAY);
        --pending;
        if (!ok)
            status = 507;
    }
#endif
    if (started && !end_hash(&h, hash))
        status = 500;
    if (status == 200 && (f_size(&f) != n || f_sync(&f) != FR_OK))
        status = 507;
    if (f_close(&f) != FR_OK)
        status = 507;
    if (status == 200 && readback_enabled && !verify(tmp, n, hash))
        status = 500;
    if (status == 200 && f_rename(tmp, dst) != FR_OK)
        status = 507;
    if (status != 200) {
        f_unlink(tmp);
        return status;
    }
    strcpy(e->name, name);
    strcpy(e->state, "saved");
    e->size = n;
    return 201;
}
static bool format_ok(FIL *f, const char *name) {
    const char *ext = strrchr(name, '.');
    if (!ext)
        return f_size(f) > 0;
    uint32_t n = f_size(f);
    uint8_t b[8];
    if (!strcasecmp(ext, ".jpg") || !strcasecmp(ext, ".jpeg"))
        return n >= 4 && get(f, b, 2) && !memcmp(b, "\xff\xd8", 2) && !f_lseek(f, n - 2) && get(f, b, 2) &&
               !memcmp(b, "\xff\xd9", 2);
    if (!strcasecmp(ext, ".png"))
        return n >= 20 && get(f, b, 8) && !memcmp(b, "\x89PNG\r\n\x1a\n", 8) && !f_lseek(f, n - 12) &&
               get(f, b, 8) && !memcmp(b, "\0\0\0\0IEND", 8) && get(f, b, 4) &&
               !memcmp(b, "\xae\x42\x60\x82", 4);
    if (!strcasecmp(ext, ".bin")) {
        if (n < 8)
            return n > 0;
        if (!get(f, b, 8))
            return false;
        // SDS2504X Plus, observed single-channel 8-bit export header.
        if (le32(b) == 4 && le32(b + 4) == 4096) {
            return n > 4096 && !f_lseek(f, 492) && get(f, b, 4) && le32(b) == n - 4096;
        }
        return true;
    }
    if (!strcasecmp(ext, ".mat")) {
        if (n < 136 || f_lseek(f, 126) || !get(f, b, 2) || memcmp(b, "IM", 2))
            return false;
        uint64_t pos = 128;
        unsigned count = 0;
        while (pos < n && ++count <= 4096) {
            if (n - pos < 8 || f_lseek(f, pos) || !get(f, b, 8))
                return false;
            uint32_t type = le32(b), len = le32(b + 4);
            if (!len || (type != 14 && type != 15))
                return false;
            pos += 8 + (type == 15 ? (uint64_t)len : ((uint64_t)len + 7) & ~7ULL);
        }
        return pos == n;
    }
    return n > 0;
}
#if defined(ESP_PLATFORM) && CONFIG_NH_PIPELINE
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
typedef struct {
    FIL *file;
    uint8_t *buf;
    UINT count;
} Prefetch;
static QueueHandle_t reads, completed;
static uint8_t *alternate;
static void reader(void *unused) {
    Prefetch req;
    for (;;) {
        xQueueReceive(reads, &req, portMAX_DELAY);
        bool ok = get(req.file, req.buf, req.count);
        xQueueSend(completed, &ok, portMAX_DELAY);
    }
}
static bool pipeline_ready(void) {
    static bool attempted;
    if (attempted)
        return alternate != NULL;
    attempted = true;
    alternate = data_buf + CHUNK;
    reads = xQueueCreate(1, sizeof(Prefetch));
    completed = xQueueCreate(1, sizeof(bool));
    if (alternate && reads && completed && xTaskCreate(reader, "sd-read", 4608, NULL, 5, NULL) == pdPASS)
        return true;

    alternate = NULL;
    if (reads)
        vQueueDelete(reads);
    if (completed)
        vQueueDelete(completed);
    return false;
}
// Exactly one read can be outstanding. Always join it before closing the file,
// including on disconnect and USB version changes. The HTTP worker owns exclusive.
static int stream_public(FIL *file, Stream send, void *ctx) {
    uint32_t left = f_size(file);
    uint8_t *buf = data_buf;
    UINT n = left > CHUNK ? CHUNK : left;
    if (!n || !get(file, buf, n))
        return 409;
    left -= n;
    while (unchanged()) {
        UINT next = left > CHUNK ? CHUNK : left;
        Prefetch req = {file, buf == data_buf ? alternate : data_buf, next};
        if (next)
            xQueueSend(reads, &req, portMAX_DELAY);
        bool ok = true, sent = unchanged() && send(ctx, buf, n) == n;
        if (next)
            xQueueReceive(completed, &ok, portMAX_DELAY);
        if (!ok || !unchanged())
            return 409;
        if (!sent)
            return 408;
        if (!next)
            return 200;
        left -= next;
        buf = req.buf;
        n = next;
    }
    return 409;
}
#endif
int download(const char *path, Stream send, void *ctx) {
    char file[PATH_LEN];
    FIL f = {0};
    {
        if (!view() || !observed())
            return 409;
        int r = resolve(path, file);
        if (r != 200)
            return r;
        if (f_open(&f, file, FA_READ) != FR_OK)
            return 404;
        uint32_t size = f_size(&f), cluster = f.obj.sclust;
        unsigned version = version_id();
        bool ok = check_chain(&f) && format_ok(&f, path);
        if (f_close(&f) != FR_OK || !ok || !unchanged() || !view() || version_id() != version ||
            resolve(path, file) != 200)
            return 409;
        if (f_open(&f, file, FA_READ) != FR_OK)
            return 409;
        if (f_size(&f) != size || f.obj.sclust != cluster) {
            f_close(&f);
            return 409;
        }
    }
    int status = check_chain(&f) ? 200 : 409;
#if defined(ESP_PLATFORM) && CONFIG_NH_PIPELINE
    if (status == 200 && f_size(&f) > CHUNK && pipeline_ready()) {
        status = stream_public(&f, send, ctx);
        if (f_close(&f) != FR_OK || !unchanged())
            return 409;
        return status;
    }
#endif
    while (status == 200 && !f_eof(&f)) {
        UINT k = f_size(&f) - f_tell(&f);
        if (k > CHUNK)
            k = CHUNK;
        if (!get(&f, data_buf, k) || (!unchanged())) {
            status = 409;
            break;
        }
        if (send(ctx, data_buf, k) != k) {
            status = 408;
            break;
        }
    }
    if (f_close(&f) != FR_OK || (!unchanged()))
        return 409;
    return status;
}
