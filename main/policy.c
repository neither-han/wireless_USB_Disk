#include "nh.h"
#include <stdlib.h>
#include <strings.h>
#include <ctype.h>
bool utf8(const char *s) {
    const uint8_t *p = (const uint8_t *)s;
    while (*p) {
        unsigned v = *p++;
        if (v < 128) {
            if (v < 32 || v == 127)
                return false;
            continue;
        }
        if (v < 194 || v > 244)
            return false;
        int n = v < 224 ? 1 : v < 240 ? 2 : 3;
        unsigned floor = n == 1 ? 128 : n == 2 ? 2048 : 65536;
        v &= (1u << (6 - n)) - 1;
        for (int i = 0; i < n; i++) {
            if ((*p & 192) != 128)
                return false;
            v = (v << 6) | (*p++ & 63);
        }
        if (v < floor || v > 0x10ffff || (v >= 0xd800 && v <= 0xdfff))
            return false;
    }
    return true;
}
void defaults_for_device(Network *c, const char id[13]) {
    *c = (Network){.ip = "192.168.4.1", .mask = "255.255.255.0", .mode = "dhcp"};
    snprintf(c->ap, sizeof(c->ap), "NH-%.12s", id);
    memcpy(c->key, id, 12);
}
bool reserved_name(const char *s) {
    if (!strncasecmp(s, "NHCFG", 5) || !strncasecmp(s, "NH~", 3) || !strcasecmp(s, "NHSTAGE.ID"))
        return true;
    if (!strcasecmp(s, "System Volume Information") || !strcasecmp(s, "$RECYCLE.BIN"))
        return true;
    return !strncasecmp(s, "WIFI.TXT", 8) || !strncasecmp(s, "WIFI.BAK", 8) ||
           !strncasecmp(s, "WIFI.NEW", 8) || !strncasecmp(s, "WIFI.TMP", 8) || !strncasecmp(s, "WIFI~", 5);
}
bool safe_name(const char *s) {
    size_t n = strlen(s);
    if (!n || n > 255 || *s == ' ' || s[n - 1] == ' ' || s[n - 1] == '.' || strpbrk(s, "/\\:*?\"<>|") ||
        !utf8(s))
        return false;
    if (reserved_name(s))
        return false;
    for (; *s; s++)
        if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2]))
            return false;
    return true;
}
static int digit(unsigned char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    c = tolower(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
bool decode(const char *uri, char out[PATH_LEN], bool root) {
    char *seg = out, *p = out;
    if (!*uri) {
        *out = 0;
        return root;
    }
    while (*uri) {
        if (p - out >= PATH_LEN - 5)
            return false;
        int c = (uint8_t)*uri++;
        if (c == '/') {
            *p = 0;
            if (!safe_name(seg))
                return false;
            *p++ = '/';
            seg = p;
            continue;
        }
        if (c == '%') {
            int h = digit(*uri);
            if (h < 0)
                return false;
            int l = digit(uri[1]);
            if (l < 0)
                return false;
            uri += 2;
            c = h * 16 + l;
            if (!c || c == '/')
                return false;
        }
        *p++ = c;
    }
    *p = 0;
    return safe_name(seg);
}
static bool ipv4(const char *s, uint32_t *out) {
    uint32_t ip = 0;
    for (int i = 0; i < 4; i++) {
        if (!isdigit((unsigned char)*s) || (*s == '0' && isdigit((unsigned char)s[1])))
            return false;
        unsigned n = 0;
        while (isdigit((unsigned char)*s)) {
            n = 10 * n + (*s++ - '0');
            if (n > 255)
                return false;
        }
        ip = (ip << 8) | n;
        if (i != 3 && *s++ != '.')
            return false;
    }
    *out = ip;
    return !*s;
}
static bool host(uint32_t ip, uint32_t m) {
    uint32_t inv = ~m;
    return m && !(inv & (inv + 1)) && inv >= 3 && (ip & inv) && (ip & inv) != inv && (ip >> 24) > 0 &&
           (ip >> 24) < 224 && (ip >> 24) != 127;
}
bool overlaps(uint32_t ip, uint32_t mask, const Network *c) {
    uint32_t a, m;
    return !ipv4(c->ip, &a) || !ipv4(c->mask, &m) || !host(ip, mask) || !((a ^ ip) & mask & m);
}
static bool password(const char *s) {
    if (strlen(s) < 8 || strlen(s) > 63)
        return false;
    for (; *s; s++)
        if ((unsigned char)*s < 32 || (unsigned char)*s > 126)
            return false;
    return true;
}
bool terminated(const Network *c) {
#define HAS_END(k) memchr(c->k, 0, sizeof(c->k))
    return HAS_END(ap) && HAS_END(key) && HAS_END(ip) && HAS_END(mask) && HAS_END(sta) && HAS_END(pass) &&
           HAS_END(mode) && HAS_END(addr) && HAS_END(netmask) && HAS_END(gw);
#undef HAS_END
}
bool validate(const Network *c) {
    uint32_t a, m, g;
    if (!*c->ap || !utf8(c->ap) || !utf8(c->sta) || (*c->key && !password(c->key)) || !ipv4(c->ip, &a) ||
        !ipv4(c->mask, &m) || !host(a, m) || ~m < 15 || (*c->sta ? !password(c->pass) : !!*c->pass))
        return false;
    if (!strcmp(c->mode, "dhcp"))
        return !*c->addr && !*c->netmask && !*c->gw;
    return *c->sta && !strcmp(c->mode, "static") && ipv4(c->addr, &a) && ipv4(c->netmask, &m) &&
           ipv4(c->gw, &g) && host(g, m) && g != a && !((g ^ a) & m) && !overlaps(a, m, c);
}
bool parse(char *text, size_t n, Network *out) {
    if (!n || n > 1024 || memchr(text, 0, n))
        return false;
    text[n] = 0;
    char *p = text;
    if (n >= 3 && !memcmp(p, "\xef\xbb\xbf", 3))
        p += 3;
    Network c = {0};
    const char *keys[] = {"ssid",     "password", "ip", "netmask", "ssid",
                          "password", "mode",     "ip", "netmask", "gateway"};
    char *values[] = {c.ap, c.key, c.ip, c.mask, c.sta, c.pass, c.mode, c.addr, c.netmask, c.gw};
    const int cap[] = {33, 64, 16, 16, 33, 64, 7, 16, 16, 16};
    int section = -1, flags = 0;
    while (*p) {
        char *line = p, *end = strchr(p, '\n');
        if (end) {
            p = end + 1;
            if (end > line && end[-1] == '\r')
                --end;
            *end = 0;
        } else
            p += strlen(p);
        if (!*line || *line == '#')
            continue;
        if (!utf8(line))
            return false;
        if (section == -1 && !strcmp(line, "version=1")) {
            section = 0;
            continue;
        }
        if (!section && !strcmp(line, "[ap]")) {
            section = 1;
            continue;
        }
        if (section == 1 && !strcmp(line, "[sta]")) {
            section = 2;
            continue;
        }
        char *eq = strchr(line, '=');
        if (!eq || section < 1)
            return false;
        *eq++ = 0;
        int i = section == 1 ? 0 : 4, stop = section == 1 ? 4 : 10;
        while (i < stop && strcmp(keys[i], line))
            i++;
        if (i == stop || (flags & (1 << i)) || strlen(eq) >= cap[i])
            return false;
        flags |= 1 << i;
        strcpy(values[i], eq);
    }
    if ((flags & 125) != 125 || !validate(&c))
        return false;
    *out = c;
    return true;
}
