#ifndef KILONS_SHA1_H
#define KILONS_SHA1_H
#include "bearssl_hash.h"
typedef br_sha1_context SHA1_CTX;
#define SHA1Init br_sha1_init
#define SHA1Update br_sha1_update
static inline void SHA1Final(unsigned char *out,SHA1_CTX *ctx) { br_sha1_out(ctx,out); }
#endif
