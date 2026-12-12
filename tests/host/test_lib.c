/*
 * Host unit tests for kernel/lib (string and formatting routines).
 * The functions under test are the kernel's own, renamed with a k_ prefix.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

size_t k_strlen(const char *s);
int k_strcmp(const char *a, const char *b);
int k_strncmp(const char *a, const char *b, size_t n);
int k_strcasecmp(const char *a, const char *b);
char *k_strstr(const char *h, const char *n);
char *k_strrchr(const char *s, int c);
size_t k_strlcpy(char *d, const char *s, size_t n);
size_t k_strlcat(char *d, const char *s, size_t n);
void *k_memmove(void *d, const void *s, size_t n);
void *k_memset(void *d, int c, size_t n);
int k_memcmp(const void *a, const void *b, size_t n);
bool k_parse_u64(const char *s, uint64_t *out);
bool k_parse_i64(const char *s, int64_t *out);
bool k_parse_ipv4(const char *s, uint32_t *out);
int k_snprintf(char *buf, size_t size, const char *fmt, ...);
void k_format_size(char *buf, size_t size, uint64_t bytes);
void k_memset32(uint32_t *d, uint32_t v, size_t n);

/* kernel symbols referenced by the library */
void *k_kmalloc(size_t n) { return malloc(n); }

static int passed, failed;
#define CHECK(cond, ...) do { \
    if (cond) { passed++; } else { failed++; printf("  [FAIL] %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } \
} while (0)

static void check_fmt(const char *expect, const char *got)
{
    CHECK(strcmp(expect, got) == 0, "expected \"%s\", got \"%s\"", expect, got);
}

static void test_strings(void)
{
    char buf[16];
    CHECK(k_strlen("") == 0 && k_strlen("vados") == 5, "strlen");
    CHECK(k_strcmp("abc", "abd") < 0 && k_strcmp("b", "a") > 0 && k_strcmp("x", "x") == 0, "strcmp ordering");
    CHECK(k_strncmp("imperial", "impact", 3) == 0 && k_strncmp("imperial", "impact", 4) != 0, "strncmp");
    CHECK(k_strcasecmp("VaDoS", "vados") == 0, "strcasecmp");
    CHECK(k_strstr("galactic empire", "emp") != NULL && k_strstr("abc", "abd") == NULL, "strstr");
    CHECK(k_strstr("abc", "") != NULL, "strstr empty needle");
    const char *p = "/disk/logs/a.txt";
    CHECK(k_strrchr(p, '/') == p + 10, "strrchr");
    CHECK(k_strlcpy(buf, "0123456789ABCDEFGHIJ", sizeof(buf)) == 20 && strcmp(buf, "0123456789ABCDE") == 0, "strlcpy truncates and returns source length");
    k_strlcpy(buf, "dark", sizeof(buf));
    CHECK(k_strlcat(buf, " side of the force", sizeof(buf)) == 22 && strlen(buf) == 15, "strlcat truncation");
    char ov[] = "abcdefgh";
    k_memmove(ov + 2, ov, 5);
    CHECK(memcmp(ov, "ababcdeh", 8) == 0, "memmove forward overlap: %s", ov);
    char ov2[] = "abcdefgh";
    k_memmove(ov2, ov2 + 3, 5);
    CHECK(memcmp(ov2, "defghfgh", 8) == 0, "memmove backward overlap: %s", ov2);
    unsigned char m[37];
    k_memset(m, 0xA5, sizeof(m));
    bool all = true;
    for (size_t i = 0; i < sizeof(m); i++)
        all &= m[i] == 0xA5;
    CHECK(all, "memset odd length");
    uint32_t px[13];
    k_memset32(px, 0x00E32636, 13);
    CHECK(px[0] == 0x00E32636 && px[12] == 0x00E32636, "memset32");
    CHECK(k_memcmp("abc", "abd", 3) < 0 && k_memcmp("abc", "abc", 3) == 0, "memcmp");
}

static void test_parse(void)
{
    uint64_t u;
    int64_t i;
    uint32_t ip;
    CHECK(k_parse_u64("18446744073709551615", &u) && u == UINT64_MAX, "parse_u64 max");
    CHECK(!k_parse_u64("18446744073709551616", &u), "parse_u64 overflow rejected");
    CHECK(!k_parse_u64("12a", &u) && !k_parse_u64("", &u), "parse_u64 malformed rejected");
    CHECK(k_parse_i64("-42", &i) && i == -42, "parse_i64 negative");
    CHECK(k_parse_i64("9223372036854775807", &i) && i == INT64_MAX, "parse_i64 max");
    CHECK(!k_parse_i64("9223372036854775808", &i), "parse_i64 overflow rejected");
    CHECK(k_parse_ipv4("10.0.2.15", &ip) && ip == 0x0A00020F, "parse_ipv4");
    CHECK(!k_parse_ipv4("10.0.2", &ip) && !k_parse_ipv4("10.0.2.256", &ip) && !k_parse_ipv4("1.2.3.4.5", &ip), "parse_ipv4 malformed rejected");
}

static void test_format(void)
{
    char b[128];
    k_snprintf(b, sizeof(b), "%d|%i|%u|%x|%X|%o", -17, 42, 3000000000u, 0xbeef, 0xBEEF, 8);
    check_fmt("-17|42|3000000000|beef|BEEF|10", b);
    k_snprintf(b, sizeof(b), "%ld|%lu|%lx|%zu|%llu", -9000000000L, 18000000000UL, 0xdeadbeefcafeUL, (size_t)77, 1ULL << 40);
    check_fmt("-9000000000|18000000000|deadbeefcafe|77|1099511627776", b);
    k_snprintf(b, sizeof(b), "[%5d][%-5d][%05d][%s][%-8s][%8s][%c][%%]", 42, 42, 42, "ok", "left", "right", 'V');
    check_fmt("[   42][42   ][00042][ok][left    ][   right][V][%]", b);
    k_snprintf(b, sizeof(b), "%p", (void *)0x1234);
    CHECK(strstr(b, "1234") != NULL, "%%p contains the address: %s", b);
    k_snprintf(b, sizeof(b), "%s", (char *)NULL);
    CHECK(strlen(b) > 0, "%%s with NULL does not crash: %s", b);
    k_snprintf(b, sizeof(b), "%02x:%02x", 0xa, 0xff);
    check_fmt("0a:ff", b);
    int n = k_snprintf(b, 8, "%s", "IMPERIAL COMMAND");
    CHECK(n == 16 && strcmp(b, "IMPERIA") == 0, "truncation: returns full length (%d) and terminates (%s)", n, b);
    n = k_snprintf(NULL, 0, "%d", 12345);
    CHECK(n == 5, "size 0 returns required length (%d)", n);
    k_snprintf(b, sizeof(b), "%-6s|%3d%%", "CPU", 7);
    check_fmt("CPU   |  7%", b);
    k_format_size(b, sizeof(b), 512);
    CHECK(strstr(b, "512") != NULL, "format_size bytes: %s", b);
    k_format_size(b, sizeof(b), 64ULL << 20);
    CHECK(strstr(b, "64") && strstr(b, "MiB"), "format_size MiB: %s", b);
    k_format_size(b, sizeof(b), 3ULL << 30);
    CHECK(strstr(b, "3") && strstr(b, "GiB"), "format_size GiB: %s", b);
}

int main(void)
{
    test_strings();
    test_parse();
    test_format();
    printf("HOST UNIT TESTS: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
