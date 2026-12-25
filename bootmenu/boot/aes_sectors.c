/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* Ember16 boot image cipher (Mac, CommonCrypto): the format stock's decrypt_autoexec.sh reads through the old
 * cryptoloop losetup (docs/BOOT_SPEC.md 2.1): every 512-byte sector AES-256-CBC, IV = the sector index (32-bit
 * little-endian) + 12 zero bytes; the key = the key file's first line up to a NUL, at most 31 bytes, zero-padded to
 * 32 (the old losetup's password read + xstrncpy). The key file is only read, never copied or printed.
 *   aes_sectors enc|dec KEYFILE < in > out      (input: whole sectors) */
#include <CommonCrypto/CommonCryptor.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
int main(int argc, char **argv)
{
    unsigned char key[32] = { 0 }, line[256], in[512], out[512], iv[16];
    size_t n, k;
    uint32_t sector = 0;
    FILE *kf;
    int enc;
    if (argc != 3 || (strcmp(argv[1], "enc") && strcmp(argv[1], "dec"))) { fprintf(stderr, "usage: aes_sectors enc|dec KEYFILE\n"); return 2; }
    enc = !strcmp(argv[1], "enc");
    if (!(kf = fopen(argv[2], "rb"))) { fprintf(stderr, "aes_sectors: no key file\n"); return 1; }
    n = fread(line, 1, sizeof line, kf);
    fclose(kf);
    for (k = 0; k < n && k < 31 && line[k] != '\n' && line[k] != '\r' && line[k] != 0; k++) key[k] = line[k];
    memset(line, 0, sizeof line);
    if (k == 0) { fprintf(stderr, "aes_sectors: empty key\n"); return 1; }
    while ((n = fread(in, 1, 512, stdin)) > 0) {
        size_t moved = 0;
        if (n != 512) { fprintf(stderr, "aes_sectors: input is not whole sectors\n"); return 1; }
        memset(iv, 0, sizeof iv);
        iv[0] = (unsigned char)sector; iv[1] = (unsigned char)(sector >> 8); iv[2] = (unsigned char)(sector >> 16); iv[3] = (unsigned char)(sector >> 24);
        if (CCCrypt(enc ? kCCEncrypt : kCCDecrypt, kCCAlgorithmAES, 0, key, 32, iv, in, 512, out, 512, &moved) != kCCSuccess || moved != 512) {
            fprintf(stderr, "aes_sectors: cipher error\n"); return 1;
        }
        fwrite(out, 1, 512, stdout);
        sector++;
    }
    memset(key, 0, sizeof key);
    return 0;
}
