/*
 * NPLL - Hollywood/Latte crypto engine entry points
 *
 * Copyright (C) 2026 Techflash
 *
 * The engines' drivers are loadable, but some of what uses them (the WFS
 * probe) isn't: this is the part which stays, and goes to the driver if it's
 * there.
 */

#include <errno.h>
#include <npll/hollywood/aes.h>
#include <npll/hollywood/sha1.h>

int (*H_AESOp)(enum aesMode mode, const void *in, void *out, u32 *iv, u32 *key, size_t size);
int (*H_SHA1Op)(const void *in, u32 *out, size_t size);

int H_AESEncrypt(const void *in, void *out, u32 *iv, u32 *key, size_t size) {
	return H_AESOp ? H_AESOp(AES_MODE_ENCRYPT, in, out, iv, key, size) : -ENODEV;
}

int H_AESDecrypt(const void *in, void *out, u32 *iv, u32 *key, size_t size) {
	return H_AESOp ? H_AESOp(AES_MODE_DECRYPT, in, out, iv, key, size) : -ENODEV;
}

int H_AESCopy(const void *in, void *out, size_t size) {
	return H_AESOp ? H_AESOp(AES_MODE_COPY, in, out, NULL, NULL, size) : -ENODEV;
}

int H_SHA1Process(const void *in, u32 *out, size_t size) {
	return H_SHA1Op ? H_SHA1Op(in, out, size) : -ENODEV;
}
