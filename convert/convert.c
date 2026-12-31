/* convert.c : test program of luksconv.c on Windows, never installed.
   convert state X: | convert encrypt X: PASSPHRASE [parts to do before it stops] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "luksdisk.h"
#include <bcrypt.h>

static PCWSTR HashName(int h) { return h == LK_SHA1 ? BCRYPT_SHA1_ALGORITHM : h == LK_SHA256 ? BCRYPT_SHA256_ALGORITHM : BCRYPT_SHA512_ALGORITHM; }
int lk_hash(int hash, const unsigned char *a, size_t an, const unsigned char *b, size_t bn, unsigned char *out)
{
    static BCRYPT_ALG_HANDLE algs[4]; BCRYPT_HASH_HANDLE h = NULL; NTSTATUS s = 0;
    if (!algs[hash]) s = BCryptOpenAlgorithmProvider(&algs[hash], HashName(hash), NULL, 0);
    if (s >= 0) s = BCryptCreateHash(algs[hash], &h, NULL, 0, NULL, 0, 0);
    if (s >= 0) s = BCryptHashData(h, (PUCHAR)a, (ULONG)an, 0);
    if (s >= 0 && bn) s = BCryptHashData(h, (PUCHAR)b, (ULONG)bn, 0);
    if (s >= 0) s = BCryptFinishHash(h, out, hash == LK_SHA1 ? 20 : hash == LK_SHA256 ? 32 : 64, 0);
    if (h) BCryptDestroyHash(h);
    return s < 0;
}
int lk_pbkdf2(int hash, const char *p, size_t pn, const unsigned char *salt, size_t sn, unsigned int it, unsigned char *out, size_t size)
{
    BCRYPT_ALG_HANDLE a; NTSTATUS s = BCryptOpenAlgorithmProvider(&a, HashName(hash), NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    if (s >= 0) { s = BCryptDeriveKeyPBKDF2(a, (PUCHAR)p, (ULONG)pn, (PUCHAR)salt, (ULONG)sn, it, out, (ULONG)size, 0); BCryptCloseAlgorithmProvider(a, 0); }
    return s < 0;
}
int lk_aes(const unsigned char *key, size_t kn, unsigned char *data, size_t size, int encrypt)
{
    BCRYPT_ALG_HANDLE a = NULL; BCRYPT_KEY_HANDLE k = NULL; ULONG n; NTSTATUS s;
    s = BCryptOpenAlgorithmProvider(&a, BCRYPT_AES_ALGORITHM, NULL, 0);
    if (s >= 0) s = BCryptSetProperty(a, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_ECB, sizeof(BCRYPT_CHAIN_MODE_ECB), 0);
    if (s >= 0) s = BCryptGenerateSymmetricKey(a, &k, NULL, 0, (PUCHAR)key, (ULONG)kn, 0);
    if (s >= 0) s = (encrypt ? BCryptEncrypt : BCryptDecrypt)(k, data, (ULONG)size, NULL, NULL, 0, data, (ULONG)size, &n, 0);
    if (k) BCryptDestroyKey(k);
    if (a) BCryptCloseAlgorithmProvider(a, 0);
    return s < 0;
}

static int stop = -1;
static int Progress(void *c, unsigned long long done, unsigned long long total)
{ (void)c; printf("%llu of %llu\n", done >> 20, total >> 20); fflush(stdout); return stop >= 0 && stop-- == 0; }

int wmain(int argc, wchar_t **argv)
{
    struct lk_volume_disk d; struct lk_kdf kdf = { 4, 262144, 4 }; WCHAR path[300]; char pass[300]; int rc, state = 0; DWORD e; ULONGLONG t = GetTickCount64();
    if (argc < 3) return 100;
    swprintf(path, 300, argv[2][0] == '\\' ? L"%ls" : L"\\\\.\\%ls", argv[2]);
    e = lk_open_disk(&d, path, argv[1][0] == 'e');
    if (e) { printf("open error %lu\n", e); return 101; }
    if (argv[1][0] == 's') { rc = lk_convert_state(&d.disk, LK_SHIFT, &state); printf("rc %d state %d\n", rc, state); lk_close_disk(&d); return rc ? -rc : state; }
    if (argc > 4) stop = _wtoi(argv[4]);
    WideCharToMultiByte(CP_UTF8, 0, argv[3], -1, pass, sizeof(pass), NULL, NULL);
    d.disk.progress = Progress;
    rc = lk_convert(&d.disk, LK_SHIFT, &kdf, pass, strlen(pass));
    printf("rc %d error %lu, %llu ms for %llu MB\n", rc, d.error, GetTickCount64() - t, d.disk.size >> 20);
    lk_close_disk(&d);
    return -rc;
}
