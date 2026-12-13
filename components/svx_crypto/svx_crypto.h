#ifndef SVX_CRYPTO_H
#define SVX_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

#include "svx_wire.h"

#ifdef __cplusplus
extern "C" {
#endif

svx_wire_status_t svx_auth_hmac_sha1(
    const uint8_t *password,
    size_t password_size,
    const uint8_t challenge[SVX_AUTH_CHALLENGE_SIZE],
    uint8_t digest[SVX_AUTH_DIGEST_SIZE]);

#ifdef __cplusplus
}
#endif

#endif
