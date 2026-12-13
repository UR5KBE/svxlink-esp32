#include "svx_crypto.h"

#include "mbedtls/md.h"

svx_wire_status_t svx_auth_hmac_sha1(
    const uint8_t *password,
    size_t password_size,
    const uint8_t challenge[SVX_AUTH_CHALLENGE_SIZE],
    uint8_t digest[SVX_AUTH_DIGEST_SIZE])
{
    if (password == NULL || challenge == NULL || digest == NULL ||
        password_size == 0) {
        return SVX_WIRE_INVALID_ARGUMENT;
    }

    const mbedtls_md_info_t *sha1 =
        mbedtls_md_info_from_type(MBEDTLS_MD_SHA1);
    if (sha1 == NULL ||
        mbedtls_md_hmac(sha1, password, password_size, challenge,
                        SVX_AUTH_CHALLENGE_SIZE, digest) != 0) {
        return SVX_WIRE_INVALID_ARGUMENT;
    }

    return SVX_WIRE_OK;
}
