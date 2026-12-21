// All paths come from the guarded path decoder, never from a query string.
// Recheck the complete digest and FAT identity before deleting an exported file.
typedef struct {
    char path[PATH_LEN], hash[65];
    uint32_t cluster, size;
    uint16_t date, time;
    char checksum[65];
} Removal;
static void removal_path(const char *path, char p[32]) {
    char hash[65];
    digest(path, strlen(path), hash);
    snprintf(p, 32, "1:/%.8s.DEL", hash);
}
static bool removal_load(const char *p, Removal *r) {
    char hash[65], expected[32];
    size_t n;
    if (!staged || !read_small(p, r, sizeof(*r), &n) || n != sizeof(*r) || r->path[PATH_LEN - 1] ||
        !*r->path || r->checksum[64] || r->hash[64])
        return false;
    digest(r, offsetof(Removal, checksum), hash);
    removal_path(r->path, expected);
    return !strcmp(hash, r->checksum) && !strcasecmp(expected, p);
}
static bool deleting(const char *path) {
    if (!staged)
        return false;
    char p[32];
    removal_path(path, p);
    return f_stat(p, NULL) == FR_OK;
}
static int identify(const char *path, Removal *r) {
    char resolved[PATH_LEN];
    FILINFO info;
    FIL f = {0};
    int code = resolve(path, resolved);
    if (code != 200)
        return code;
    if (f_stat(resolved, &info) != FR_OK || (info.fattrib & (AM_DIR | AM_RDO | AM_SYS | AM_HID)))
        return 403;
    if (f_open(&f, resolved, FA_READ) != FR_OK)
        return 409;
    memset(r, 0, sizeof(*r));
    strcpy(r->path, path);
    r->size = f_size(&f);
    r->cluster = f.obj.sclust;
    r->date = info.fdate;
    r->time = info.ftime;
    Hash h;
    bool ok = check_chain(&f) && begin(&h);
    if (ok) {
        uint32_t left = r->size;
        while (left && ok) {
            UINT k = left > CHUNK ? CHUNK : left;
            ok = get(&f, data_buf, k) && unchanged() && add(&h, data_buf, k);
            left -= k;
        }
        ok = end_hash(&h, r->hash) && ok;
    }
    if (f_close(&f) != FR_OK || !ok || !unchanged())
        return 409;
    digest(r, offsetof(Removal, checksum), r->checksum);
    return 200;
}
int remove_file(const char *path, bool pending, unsigned expected) {
    if (!staged)
        return 503;
    if (pending) {
        Job j;
        if (!id_ok(path) || !read_job(path, &j, false))
            return 404;
        char idx[24], dat[24], trash[24];
        private_path(idx, path, "JOB");
        private_path(dat, path, "DAT");
        private_path(trash, path, "CAN");
        if (f_rename(idx, trash) != FR_OK)
            return 409;
        if (f_unlink(dat) != FR_OK || f_unlink(trash) != FR_OK)
            return 507;
        return 200;
    }
    if (!view() || expected != version_id() || !observed())
        return 409;
    Removal r;
    int code = identify(path, &r);
    if (code != 200)
        return code;
    char p[32], tmp[32];
    removal_path(path, p);
    if (f_stat(p, NULL) != FR_NO_FILE)
        return 409;
    snprintf(tmp, sizeof(tmp), "1:/%08lX.RMQ", (unsigned long)random_id());
    if (!write_new(tmp, &r, sizeof(r)))
        return 507;
    if (!unchanged()) {
        f_unlink(tmp);
        return 409;
    }
    if (f_rename(tmp, p) != FR_OK || !removal_load(p, &r))
        return 507;
    return 202;
}
int cancel_delete(const char *path) {
    char p[32];
    Removal r;
    removal_path(path, p);
    if (!removal_load(p, &r) || strcmp(r.path, path))
        return 404;
    return f_unlink(p) == FR_OK ? 200 : 507;
}
void apply_deletes(void) {
    if (capacity() || !staged || !clean_public)
        return;
    FF_DIR d;
    FILINFO i;
    if (f_opendir(&d, "1:/") != FR_OK)
        return;
    while (f_readdir(&d, &i) == FR_OK && i.fname[0]) {
        if (strlen(i.fname) != 12 || strcasecmp(i.fname + 8, ".DEL"))
            continue;
        char p[32], claim[32], resolved[PATH_LEN];
        snprintf(p, sizeof(p), "1:/%.12s", i.fname);
        Removal wanted, actual;
        if (!removal_load(p, &wanted))
            continue;
        // Consume first. Never retry a stale deletion against a recreated filename.
        snprintf(claim, sizeof(claim), "1:/%08lX.RMD", (unsigned long)random_id());
        if (f_rename(p, claim) != FR_OK)
            continue;
        if (identify(wanted.path, &actual) == 200 && !strcmp(wanted.checksum, actual.checksum) &&
            resolve(wanted.path, resolved) == 200 && f_unlink(resolved) == FR_OK) {
            f_unlink(claim);
        }
        // A conflict leaves a private .RMD audit record, never an active request.
    }
    f_closedir(&d);
}
