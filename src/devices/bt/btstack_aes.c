#include "btstack_config.h"
#ifdef HAVE_AES128
#include "btstack_crypto.h"
#include "mbedtls/aes.h"

// BTstack's hook for a custom AES128, see HAVE_AES128 in btstack_config.h
void btstack_aes128_calc(const uint8_t *key, const uint8_t *plaintext, uint8_t *ciphertext)
{
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    mbedtls_aes_setkey_enc(&ctx, key, 128);
    mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, plaintext, ciphertext);
    mbedtls_aes_free(&ctx);
}
#endif
