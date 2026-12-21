#include "nh.h"
#include <stdlib.h>
#include <strings.h>
#include <ctype.h>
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
uint8_t data_buf[CHUNK] __attribute__((aligned(4)));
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
bool write_new(const char *p, const void *buf, size_t n) {
    FIL f = {0};
    UINT done;
    if (f_open(&f, p, FA_CREATE_NEW | FA_WRITE) != FR_OK)
        return false;
    bool ok = f_write(&f, buf, n, &done) == FR_OK && done == n && f_sync(&f) == FR_OK;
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
typedef struct {
    char name[256], hash[65];
    uint32_t size;
    char sum[65];
} Job;
static bool id_ok(const char *id) {
    if (strlen(id) != 8)
        return false;
    for (int i = 0; i < 8; i++)
        if (!isxdigit((unsigned char)id[i]))
            return false;
    return true;
}
static void private_path(char p[24], const char *id, const char *ext) {
    snprintf(p, 24, "1:/%.8s.%s", id, ext);
}
static bool read_job(const char *id, Job *j, bool done) {
    char p[24], sum[65];
    size_t n;
    if (!staged || !id_ok(id))
        return false;
    private_path(p, id, done ? "OK" : "JOB");
    if (!read_small(p, j, sizeof(*j), &n) || n != sizeof(*j) || j->name[255] || j->hash[64] || j->sum[64] ||
        !safe_name(j->name) || j->size > UP_LIMIT)
        return false;
    digest(j, offsetof(Job, sum), sum);
    return !strcmp(j->sum, sum);
}
static bool entry(const char *id, const Job *j, bool done, Entry *e) {
    strcpy(e->name, j->name);
    strcpy(e->id, id);
    e->size = j->size;
    if (done) {
        strcpy(e->state, "synced");
        return true;
    }
    char p[PATH_LEN];
    snprintf(p, sizeof(p), "0:/%s", j->name);
    FRESULT r = f_stat(p, NULL);
    strcpy(e->state, r == FR_OK ? "conflict" : r == FR_NO_FILE ? "queued" : "busy");
    return true;
}
bool job_status(const char *id, Entry *e) {
    Job j;
    if (read_job(id, &j, false))
        return entry(id, &j, false, e);
    return read_job(id, &j, true) && entry(id, &j, true, e);
}
static bool filename_id(const char *name, char id[9]) {
    if (strlen(name) != 12 || strcasecmp(name + 8, ".JOB"))
        return false;
    memcpy(id, name, 8);
    id[8] = 0;
    return id_ok(id);
}
static int jobs(Visit fn, void *ctx, const char *match) {
    if (!staged)
        return 200;
    FF_DIR dir;
    FILINFO i;
    char id[9];
    Job j;
    if (f_opendir(&dir, "1:/") != FR_OK)
        return 503;
    int status = 200;
    for (;;) {
        if (f_readdir(&dir, &i) != FR_OK) {
            status = 503;
            break;
        }
        if (!*i.fname)
            break;
        if (!filename_id(i.fname, id))
            continue;
        if (!read_job(id, &j, false)) {
            status = 503;
            break;
        }
        if (match && !strcasecmp(match, j.name)) {
            status = 409;
            break;
        }
        if (fn) {
            Entry e = {0};
            entry(id, &j, false, &e);
            if (!fn(ctx, &e))
                break;
        }
    }
    f_closedir(&dir);
    return status;
}
#include "delete.inc"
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
        if (staged && ready && !(i.fattrib & AM_DIR)) {
            char full[PATH_LEN];
            int n = snprintf(full, sizeof(full), "%s%s%s", path, *path ? "/" : "", i.fname);
            if (n > 0 && n < sizeof(full) && deleting(full))
                strcpy(e.state, "deleting");
        }
        if (!fn(ctx, &e))
            break;
    }
    f_closedir(&dir);
    if (status == 200 && !*path)
        status = jobs(fn, ctx, NULL);
    return unchanged() ? status : 409;
}
int upload(const char *name, uint32_t n, Stream read, void *ctx, Entry *e, char hash[65]) {
    if (!safe_name(name))
        return 403;
    if (!n || n > UP_LIMIT)
        return 413;
    if (!staged)
        return 503;
    // Busy USB may invalidate the preflight. Never hold it up to resolve a name.
    // The exclusive boot importer always checks for collisions again.
    if (view()) {
        char dst[PATH_LEN];
        snprintf(dst, sizeof(dst), "0:/%s", name);
        FRESULT existing = f_stat(dst, NULL);
        if (unchanged() && existing != FR_NO_FILE)
            return existing == FR_OK ? 409 : 503;
    }
    int status = jobs(NULL, NULL, name);
    if (status != 200)
        return status;
    if (space_left() < (uint64_t)n + 196608)
        return 507;
    char path[24], tmp[24], index[24], id[9];
    snprintf(id, sizeof(id), "%08lX", (unsigned long)random_id());
    private_path(path, id, "DAT");
    private_path(tmp, id, "TMP");
    private_path(index, id, "JOB");
    if (f_stat(index, NULL) != FR_NO_FILE || f_stat(tmp, NULL) != FR_NO_FILE || job_status(id, e))
        return 409;
    FIL f = {0};
    if (f_open(&f, path, FA_WRITE | FA_CREATE_NEW) != FR_OK)
        return 507;
    Hash h;
    bool started = begin(&h);
    if (!started)
        status = 500;
    for (uint32_t left = n; status == 200 && left;) {
        int k = left > CHUNK ? CHUNK : left;
        int got = 0;
        while (got < k) {
            int nread = read(ctx, data_buf + got, k - got);
            if (nread <= 0 || nread > k - got)
                break;
            got += nread;
        }
        if (got != k) {
            status = 408;
            break;
        }
        if (!add(&h, data_buf, got) || !put(&f, data_buf, got)) {
            status = 507;
            break;
        }
        left -= got;
    }
    if (started && !end_hash(&h, hash))
        status = 500;
    if (status == 200 && f_sync(&f) != FR_OK)
        status = 507;
    if (f_close(&f) != FR_OK)
        status = 507;
    if (status != 200) {
        f_unlink(path);
        return status;
    }
    if (!verify(path, n, hash) || !staged)
        return 500;
    Job j = {.size = n};
    strcpy(j.name, name);
    strcpy(j.hash, hash);
    digest(&j, offsetof(Job, sum), j.sum);
    if (!write_new(tmp, &j, sizeof(j)) || f_rename(tmp, index) != FR_OK || !read_job(id, &j, false))
        return 507;
    if (view())
        entry(id, &j, false, e);
    else {
        strcpy(e->name, name);
        strcpy(e->id, id);
        strcpy(e->state, "queued");
        e->size = n;
    }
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
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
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
    alternate = heap_caps_malloc(CHUNK, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    reads = xQueueCreate(1, sizeof(Prefetch));
    completed = xQueueCreate(1, sizeof(bool));
    if (alternate && reads && completed && xTaskCreate(reader, "sd-read", 4608, NULL, 5, NULL) == pdPASS)
        return true;
    free(alternate);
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
int download(const char *path, bool queued, Stream send, void *ctx) {
    char file[PATH_LEN];
    FIL f = {0};
    Job j;
    if (queued) {
        if (!read_job(path, &j, false))
            return 404;
        private_path(file, path, "DAT");
    } else {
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
    if (queued && f_open(&f, file, FA_READ) != FR_OK)
        return 503;
    int status = check_chain(&f) ? 200 : 409;
#if defined(ESP_PLATFORM) && CONFIG_NH_PIPELINE
    if (!queued && status == 200 && f_size(&f) > CHUNK && pipeline_ready()) {
        status = stream_public(&f, send, ctx);
        if (f_close(&f) != FR_OK || !unchanged())
            return 409;
        return status;
    }
#endif
    Hash h;
    bool hashing = queued && begin(&h);
    if (queued && (!hashing || f_size(&f) != j.size))
        status = 500;
    while (status == 200 && !f_eof(&f)) {
        UINT k = f_size(&f) - f_tell(&f);
        if (k > CHUNK)
            k = CHUNK;
        if (!get(&f, data_buf, k) || (!queued && !unchanged())) {
            status = 409;
            break;
        }
        if (hashing && !add(&h, data_buf, k)) {
            status = 500;
            break;
        }
        if (send(ctx, data_buf, k) != k) {
            status = 408;
            break;
        }
    }
    if (hashing) {
        char sum[65];
        if (!end_hash(&h, sum) || strcmp(sum, j.hash))
            status = 500;
    }
    if (f_close(&f) != FR_OK || (!queued && !unchanged()))
        return 409;
    return status;
}
// Only called before handing the volume to MSC. A .JOB is the durable intent.
// An existing target is never replaced. Matching content recovers a post-rename reset.
static bool merge_one(const char *id, const Job *j) {
    char dst[PATH_LEN], src[24], tmp[48], idx[24], done[24];
    snprintf(dst, sizeof(dst), "0:/%s", j->name);
    snprintf(tmp, sizeof(tmp), "0:/NHCFG/%.8s.TMP", id);
    private_path(src, id, "DAT");
    private_path(idx, id, "JOB");
    private_path(done, id, "OK");
    FRESULT r = f_stat(dst, NULL);
    if (r == FR_NO_FILE) {
        r = f_mkdir("0:/NHCFG");
        if (r != FR_OK && r != FR_EXIST)
            return false;
        // Never overwrite an interrupted or unrecognised temporary object.
        // A later boot retries with a new name, leaving the earlier fragment for inspection.
        for (unsigned attempt = 1;
             attempt <= 99 && f_stat(tmp, NULL) == FR_OK && !verify(tmp, j->size, j->hash); attempt++)
            snprintf(tmp, sizeof(tmp), "0:/NHCFG/%.8s.T%02u", id, attempt);
        if (f_stat(tmp, NULL) == FR_NO_FILE) {
            FIL a = {0}, b = {0};
            if (f_open(&a, src, FA_READ) != FR_OK)
                return false;
            if (f_open(&b, tmp, FA_CREATE_NEW | FA_WRITE) != FR_OK) {
                f_close(&a);
                return false;
            }
            bool ok = f_size(&a) == j->size;
            for (uint32_t left = j->size; ok && left;) {
                UINT n = left > CHUNK ? CHUNK : left;
                ok = get(&a, data_buf, n) && put(&b, data_buf, n);
                left -= n;
            }
            if (f_sync(&b) != FR_OK)
                ok = false;
            if (f_close(&a) != FR_OK)
                ok = false;
            if (f_close(&b) != FR_OK || !ok)
                return false;
        }
        if (!verify(tmp, j->size, j->hash))
            return false;
        char pub[24];
        private_path(pub, id, "PUB");
        if (f_stat(pub, NULL) == FR_NO_FILE && !write_new(pub, j->sum, 64))
            return false;
        if (f_rename(tmp, dst) != FR_OK)
            return false;
    } else if (r != FR_OK)
        return false;
    char pub[24], proof_hash[64];
    size_t length;
    private_path(pub, id, "PUB");
    if (!read_small(pub, proof_hash, 64, &length) || length != 64 || memcmp(proof_hash, j->sum, 64))
        return false;
    if (!verify(dst, j->size, j->hash) || f_rename(idx, done) != FR_OK)
        return false;
    Job proof;
    if (!read_job(id, &proof, true))
        return false;
    if (f_unlink(src) != FR_OK)
        return false;
    return f_unlink(pub) == FR_OK;
}
void merge_jobs(uint64_t budget) {
    if (!staged || capacity() || !clean_public)
        return;
    FF_DIR dir;
    FILINFO i;
    Job j;
    char id[9];
    if (f_opendir(&dir, "1:/") != FR_OK)
        return;
    while (f_readdir(&dir, &i) == FR_OK && i.fname[0]) {
        // Reclaim completed receipts one boot after publication. A .DAT left by a
        // reset is retained unless the destination still has identical SHA-256.
        if (strlen(i.fname) == 11 && !strcasecmp(i.fname + 8, ".OK")) {
            memcpy(id, i.fname, 8);
            id[8] = 0;
            if (read_job(id, &j, true)) {
                char dat[24], done[24], dst[PATH_LEN];
                private_path(dat, id, "DAT");
                private_path(done, id, "OK");
                snprintf(dst, sizeof(dst), "0:/%s", j.name);
                FRESULT prior = f_stat(dat, NULL);
                if (prior == FR_NO_FILE ||
                    (prior == FR_OK && verify(dst, j.size, j.hash) && f_unlink(dat) == FR_OK))
                    f_unlink(done);
            }
            continue;
        }
        if (!filename_id(i.fname, id) || !read_job(id, &j, false) || j.size > budget)
            continue;
        if (merge_one(id, &j))
            budget -= j.size;
    }
    f_closedir(&dir);
}
