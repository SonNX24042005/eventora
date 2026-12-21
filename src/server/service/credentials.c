#include "credentials.h"

#include <limits.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <string.h>

static bool derive(const eventora_user_t *user, const char *password, unsigned char *hash) {
    return user->pbkdf2_iterations > 0 && user->pbkdf2_iterations <= INT_MAX &&
           PKCS5_PBKDF2_HMAC(password, (int)strlen(password), user->salt, sizeof(user->salt),
                            (int)user->pbkdf2_iterations, EVP_sha256(),
                            sizeof(user->password_hash), hash) == 1;
}

bool eventora_password_set(eventora_user_t *user, const char *password, unsigned iterations) {
    user->pbkdf2_iterations = iterations;
    return RAND_bytes(user->salt, sizeof(user->salt)) == 1 &&
           derive(user, password, user->password_hash);
}

bool eventora_password_verify(const eventora_user_t *user, const char *password, bool *match) {
    unsigned char hash[sizeof(user->password_hash)];
    bool ok = derive(user, password, hash);
    *match = ok && CRYPTO_memcmp(hash, user->password_hash, sizeof(hash)) == 0;
    OPENSSL_cleanse(hash, sizeof(hash));
    return ok;
}
