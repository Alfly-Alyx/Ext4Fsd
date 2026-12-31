/* cli.c : luksconv.c on Linux. state DISK | encrypt DISK PASS [parts] | decrypt DISK PASS OUT.   LOG=file: writes and flushes in the format of blklogwrites */
#define _FILE_OFFSET_BITS 64
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include "prim.h"
#include "luksconv.h"
typedef unsigned long long u64;
static int fd, stop = -1; static FILE *lg; static u64 count;
static void entry(u64 sec, u64 n, u64 fl, const void *d) { unsigned char h[512] = { 0 }; if (!lg) return; memcpy(h, &sec, 8); memcpy(h + 8, &n, 8); memcpy(h + 16, &fl, 8); fwrite(h, 1, 512, lg); if (n) fwrite(d, 1, n * 512, lg); count++; }
static int rd(void *c, u64 o, void *d, size_t n) { return pread(fd, d, n, o) != (ssize_t)n; }
static int wr(void *c, u64 o, const void *d, size_t n) { entry(o / 512 + 2048, n / 512, 0, d); return pwrite(fd, d, n, o) != (ssize_t)n; }
static int fl(void *c) { entry(0, 0, 1, 0); return fdatasync(fd); }
static int ra(void *c, void *d, size_t n) { static FILE *f; if (!f) f = fopen("/dev/urandom", "rb"); return fread(d, 1, n, f) != n; }
static int pr(void *c, u64 a, u64 b) { return stop >= 0 && stop-- == 0; }
int main(int c, char **v)
{
    struct lk_kdf k = { 4, 65536, 4 }; int st = 0, rc; fd = open(v[2], O_RDWR); struct lk_disk d = { rd, wr, fl, ra, pr, 0, lseek(fd, 0, 2), 512 };
    if (v[1][0] == 's') { rc = lk_convert_state(&d, LK_SHIFT, &st); printf("%d\n", rc ? rc : st); return 0; }
    if (v[1][0] == 'd') { struct lk_volume V; unsigned char key[64], *b = malloc(1 << 20); u64 o; FILE *f = fopen(v[4], "wb"); if (lk_open_header(rd, 0, &V) || lk_open(rd, 0, &V, v[3], strlen(v[3]), key)) return 1;
        for (o = 0; V.offset + o < d.size; o += 1 << 20) { size_t n = d.size - V.offset - o < 1 << 20 ? d.size - V.offset - o : 1 << 20; if (rd(0, V.offset + o, b, n)) return 1; lk_decrypt(key, V.key_size, V.tweak + o / 512, V.sector_size, b, n); fwrite(b, 1, n, f); } return fclose(f); }
    if (c > 4) stop = atoi(v[4]);
    if (getenv("LOG")) { char z[512] = { 0 }; lg = fopen(getenv("LOG"), "wb"); fwrite(z, 1, 512, lg); }
    rc = lk_convert(&d, LK_SHIFT, &k, v[3], strlen(v[3])); if (rc) fprintf(stderr, "convert: %d\n", rc);
    if (lg) { u64 m = 0x6a736677736872ull, w = 1; unsigned s = 512; rewind(lg); fwrite(&m, 8, 1, lg); fwrite(&w, 8, 1, lg); fwrite(&count, 8, 1, lg); fwrite(&s, 4, 1, lg); fclose(lg); }
    return -rc;
}
