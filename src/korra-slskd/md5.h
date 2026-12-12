#ifndef KORRA_MD5_H
#define KORRA_MD5_H

#include <stddef.h>
#include <stdint.h>

void korra_md5_hex(const void *data, size_t len, char out_hex[33]);

#endif
