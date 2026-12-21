#include "nh.h"
#define PENDING "1:/NETWORK.REQ"
#ifdef ESP_PLATFORM
#include "nvs.h"
#endif
static bool root, store_ready;
static const char *primary, *backup, *next_file;
bool config_at_root(void) { return root; }
static bool present(const char *path) {
    FRESULT r = f_stat(path, NULL);
    return r != FR_NO_FILE && r != FR_NO_PATH;
}
static bool root_present(void) {
    return present("0:/WIFI.TXT") || present("0:/WIFI.NEW") ||
           (!present(CONFIG_PATH) && present("0:/WIFI.BAK"));
}
Network active;
const char *source = "recovery", *config_status = "none";
static char baseline[65];
static bool editable;
typedef struct {
    char base[65], body[512], sum[65];
} Request;
// With no private volume, keep only the settings intent in NVS, scoped to the SD CID and path.
static char journal[16];
#ifdef ESP_PLATFORM
static nvs_handle_t handle;
#else
static Request test_record;
static char test_key[16];
#endif
bool can_configure(void) {
    return available && editable && store_ready &&
           (!strcmp(config_status, "none") || !strcmp(config_status, "applied"));
}
static void open_store(void) {
    store_ready = staged;
    if (staged)
        return;
    char cid[65];
    card_identity(cid);
    snprintf(journal, sizeof(journal), "%c%.14s", root ? 'r' : 'd', cid);
#ifdef ESP_PLATFORM
    store_ready = nvs_open("nh_sync", NVS_READWRITE, &handle) == ESP_OK;
#else
    store_ready = true;
#endif
}
static bool pending(void) {
    if (staged)
        return present(PENDING);
    if (!store_ready)
        return false;
#ifdef ESP_PLATFORM
    size_t n = 0;
    return nvs_get_blob(handle, journal, NULL, &n) != ESP_ERR_NVS_NOT_FOUND;
#else
    return !strcmp(journal, test_key);
#endif
}
static bool read_request(Request *q) {
    size_t n = sizeof(*q);
    if (staged)
        return read_small(PENDING, q, sizeof(*q), &n) && n == sizeof(*q);
#ifdef ESP_PLATFORM
    return nvs_get_blob(handle, journal, q, &n) == ESP_OK && n == sizeof(*q);
#else
    if (!pending())
        return false;
    *q = test_record;
    return true;
#endif
}
static bool clear_request(void) {
    if (staged)
        return f_unlink(PENDING) == FR_OK;
#ifdef ESP_PLATFORM
    return nvs_erase_key(handle, journal) == ESP_OK && nvs_commit(handle) == ESP_OK;
#else
    *test_key = 0;
    return true;
#endif
}
static bool save_request(const Request *q) {
    Request check;
    if (staged) {
        size_t n;
        char tmp[24];
        snprintf(tmp, sizeof(tmp), "1:/%08lX.CFG", (unsigned long)random_id());
        if (!write_new(tmp, q, sizeof(*q)) || !read_small(tmp, &check, sizeof(check), &n) ||
            n != sizeof(check) || memcmp(q, &check, n) || f_rename(tmp, PENDING) != FR_OK)
            return false;
    } else {
#ifdef ESP_PLATFORM
        if (nvs_set_blob(handle, journal, q, sizeof(*q)) != ESP_OK || nvs_commit(handle) != ESP_OK)
            return false;
#else
        test_record = *q;
        strcpy(test_key, journal);
#endif
    }
    return read_request(&check) && !memcmp(q, &check, sizeof(check));
}
static bool load(const char *path, Network *c, char *hash) {
    char buf[1025];
    size_t n;
    if (!read_small(path, buf, 1024, &n))
        return false;
    if (hash)
        digest(buf, n, hash);
    return parse(buf, n, c);
}
static bool current(char hash[65]) {
    FILINFO i;
    FRESULT r = f_stat(primary, &i);
    if (r == FR_NO_FILE || r == FR_NO_PATH) {
        strcpy(hash, "absent");
        return true;
    }
    Network c;
    return r == FR_OK && load(primary, &c, hash);
}
static void apply(void) {
    Request q;
    size_t n;
    char sum[65], newhash[65], now[65];
    Network c;
    if (!pending())
        return;
    config_status = "invalid";
    if (!read_request(&q) || q.base[64] || q.body[511] || q.sum[64])
        return;
    digest(&q, offsetof(Request, sum), sum);
    if (strcmp(q.sum, sum))
        return;
    n = strlen(q.body);
    digest(q.body, n, newhash);
    char tmp[513];
    memcpy(tmp, q.body, n + 1);
    if (!parse(tmp, n, &c))
        return;
    config_status = "conflict";
    if (!current(now))
        return;
    if (strcmp(now, newhash)) {
        bool missing = !strcmp(now, "absent");
        if (strcmp(q.base, now)) {
            // Recover a loss of power between moving the original and publishing WIFI.NEW.
            if (!missing || !load(backup, &c, sum) || strcmp(sum, q.base) || !load(next_file, &c, sum) ||
                strcmp(sum, newhash))
                return;
        }
        config_status = "failed";
        FRESULT r = f_mkdir("0:/NHCFG");
        if (r != FR_OK && r != FR_EXIST)
            return;
        if (f_stat(next_file, NULL) == FR_NO_FILE && !write_new(next_file, q.body, n))
            return;
        if (!load(next_file, &c, sum) || strcmp(sum, newhash))
            return;
        if (!missing) {
            if (f_stat(backup, NULL) == FR_OK) {
                char archive[36];
                snprintf(archive, sizeof(archive), "0:/NHCFG/%08lx.BAK", (unsigned long)random_id());
                if (f_rename(backup, archive) != FR_OK)
                    return;
            }
            if (f_rename(primary, backup) != FR_OK)
                return;
        }
        if (f_rename(next_file, primary) != FR_OK || !current(now) || strcmp(now, newhash))
            return;
    }
    if (clear_request())
        config_status = "applied";
}
void boot_config(bool cold) {
    editable = false;
    config_status = "none";
    if (!available)
        return;
    root = root_present();
    primary = root ? "0:/WIFI.TXT" : CONFIG_PATH;
    backup = root ? "0:/WIFI.BAK" : BACKUP_PATH;
    next_file = root ? "0:/WIFI.NEW" : "0:/NHCFG/WIFI.NEW";
    open_store();
    if (cold && clean_public)
        apply();
    else if (pending())
        config_status = "pending";
    editable = current(baseline);
    Network c;
    if (load(primary, &c, NULL)) {
        active = c;
        source = root ? "SD-root" : "SD";
    } else if (load(backup, &c, NULL)) {
        active = c;
        source = "backup";
    } else if (root && load(CONFIG_PATH, &c, NULL)) {
        active = c;
        source = "SD";
    }
    if (!editable)
        config_status = "invalid";
}
int queue_config(const Network *c) {
    if (!validate(c))
        return 400;
    if (!available || !store_ready)
        return 503;
    char now[65];
    if (!can_configure() || !view() || root_present() != root || !current(now) || strcmp(now, baseline) ||
        !unchanged() || pending())
        return 409;
    if (!staged && !strncmp(source, "SD", 2) && !memcmp(c, &active, sizeof(active)))
        return 200;
    Request q = {0};
    strcpy(q.base, baseline);
    int n = snprintf(q.body, sizeof(q.body),
                     "version=1\r\n[ap]\r\nssid=%s\r\npassword=%s\r\nip=%s\r\nnetmask=%s\r\n[sta]\r\nssid=%"
                     "s\r\npassword=%s\r\nmode=%s\r\nip=%s\r\nnetmask=%s\r\ngateway=%s\r\n",
                     c->ap, c->key, c->ip, c->mask, c->sta, c->pass, c->mode, c->addr, c->netmask, c->gw);
    if (n < 1 || n >= sizeof(q.body))
        return 400;
    digest(&q, offsetof(Request, sum), q.sum);
    if (!save_request(&q))
        return 507;
    config_status = "pending";
    return 202;
}
