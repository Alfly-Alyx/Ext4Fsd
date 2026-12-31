/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             lukspriv.h
 * PURPOSE:          What luksconv.c uses of luks.c, not for the other files.
 */

#ifndef _LUKS_PRIVATE_
#define _LUKS_PRIVATE_

#include "luks.h"

void lk_wipe(void *data, size_t size);
unsigned int lk_be16(const unsigned char *p);
unsigned int lk_be32(const unsigned char *p);
unsigned long long lk_be64(const unsigned char *p);
unsigned int lk_hash_size(int hash);
int lk_hash_id(const char *name);

/* data of consecutive sectors, as lk_decrypt */
int lk_encrypt(const unsigned char *key, size_t key_size, unsigned long long tweak,
               unsigned int sector_size, unsigned char *data, size_t size);

/* the text has to be checked by js_skip first */
const char *js_space(const char *p);
const char *js_skip(const char *p, int depth);
const char *js_next(const char *object, const char *value, const char **name);
const char *js_get(const char *object, const char *name);
int js_string(const char *value, char *out, size_t size);
int js_is(const char *value, const char *text);
int js_number(const char *value, unsigned long long *number);
int js_number32(const char *value, unsigned int *number);
int js_bytes(const char *value, unsigned char *out, size_t max, unsigned int *size);
int js_has(const char *array, const char *name, size_t size);

/* converting: accept a volume that is being encrypted, and describe it as it will be */
int lk_parse_json(const char *json, struct lk_volume *v, int converting);

#endif /* _LUKS_PRIVATE_ */
