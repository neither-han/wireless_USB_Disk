#include "nh.h"
#define PENDING "1:/NETWORK.REQ"
#define NEXT "0:/NHCFG/WIFI.NEW"
Network active;
const char *source = "recovery", *config_status = "none";
static char baseline[65];
static bool editable;
typedef struct {
    char base[65], body[512], sum[65];
} Request;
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
    FRESULT r = f_stat(CONFIG_PATH, &i);
    if (r == FR_NO_FILE || r == FR_NO_PATH) {
        strcpy(hash, "absent");
        return true;
    }
    Network c;
    return r == FR_OK && load(CONFIG_PATH, &c, hash);
}
static void apply(void) {
    Request q;
    size_t n;
    char sum[65], newhash[65], now[65];
    Network c;
    if (f_stat(PENDING, NULL) == FR_NO_FILE)
        return;
    config_status = "invalid";
    if (!read_small(PENDING, &q, sizeof(q), &n) || n != sizeof(q) || q.base[64] || q.body[511] || q.sum[64])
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
            if (!missing || !load(BACKUP_PATH, &c, sum) || strcmp(sum, q.base) || !load(NEXT, &c, sum) ||
                strcmp(sum, newhash))
                return;
        }
        config_status = "failed";
        FRESULT r = f_mkdir("0:/NHCFG");
        if (r != FR_OK && r != FR_EXIST)
            return;
        if (f_stat(NEXT, NULL) == FR_NO_FILE && !write_new(NEXT, q.body, n))
            return;
        if (!load(NEXT, &c, sum) || strcmp(sum, newhash))
            return;
        if (!missing) {
            if (f_stat(BACKUP_PATH, NULL) == FR_OK) {
                char archive[36];
                snprintf(archive, sizeof(archive), "0:/NHCFG/%08lx.BAK", (unsigned long)random_id());
                if (f_rename(BACKUP_PATH, archive) != FR_OK)
                    return;
            }
            if (f_rename(CONFIG_PATH, BACKUP_PATH) != FR_OK)
                return;
        }
        if (f_rename(NEXT, CONFIG_PATH) != FR_OK || !current(now) || strcmp(now, newhash))
            return;
    }
    if (f_unlink(PENDING) == FR_OK)
        config_status = "applied";
}
void boot_config(bool cold) {
    editable = false;
    if (!available)
        return;
    if (staged && cold && clean_public)
        apply();
    else if (staged && f_stat(PENDING, NULL) == FR_OK)
        config_status = "pending";
    editable = current(baseline);
    Network c;
    if (load(CONFIG_PATH, &c, NULL)) {
        active = c;
        source = "SD";
    } else if (load(BACKUP_PATH, &c, NULL)) {
        active = c;
        source = "backup";
    }
    if (!editable)
        config_status = "invalid";
}
int queue_config(const Network *c) {
    if (!validate(c))
        return 400;
    if (!staged)
        return 503;
    char now[65];
    if (!editable || !view() || !current(now) || !unchanged() || strcmp(now, baseline) ||
        f_stat(PENDING, NULL) != FR_NO_FILE)
        return 409;
    Request q = {0};
    strcpy(q.base, baseline);
    int n = snprintf(q.body, sizeof(q.body),
                     "version=1\r\n[ap]\r\nssid=%s\r\npassword=%s\r\nip=%s\r\nnetmask=%s\r\n[sta]\r\nssid=%"
                     "s\r\npassword=%s\r\nmode=%s\r\nip=%s\r\nnetmask=%s\r\ngateway=%s\r\n",
                     c->ap, c->key, c->ip, c->mask, c->sta, c->pass, c->mode, c->addr, c->netmask, c->gw);
    if (n < 1 || n >= sizeof(q.body))
        return 400;
    digest(&q, offsetof(Request, sum), q.sum);
    Request check;
    size_t got;
    char tmp[24];
    snprintf(tmp, sizeof(tmp), "1:/%08lX.CFG", (unsigned long)random_id());
    if (!write_new(tmp, &q, sizeof(q)) || !read_small(tmp, &check, sizeof(check), &got) ||
        got != sizeof(check) || memcmp(&q, &check, got) || f_rename(tmp, PENDING) != FR_OK)
        return 507;
    config_status = "pending";
    return 202;
}
