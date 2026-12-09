/* Per-vehicle keys and certificates: see include/relay_cert.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <openssl/core_names.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include "relay_cert.h"

/* A public key from its 33-byte compressed point. */
static EVP_PKEY *public_key(const uint8_t pub[RELAY_PUB_LEN]) {
    OSSL_PARAM p[] = {
        OSSL_PARAM_construct_utf8_string(OSSL_PKEY_PARAM_GROUP_NAME, (char *)"prime256v1", 0),
        OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY, (void *)pub, RELAY_PUB_LEN),
        OSSL_PARAM_construct_end(),
    };
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
    EVP_PKEY *k = NULL;
    if (c && EVP_PKEY_fromdata_init(c) > 0 && EVP_PKEY_fromdata(c, &k, EVP_PKEY_PUBLIC_KEY, p) <= 0) k = NULL;
    EVP_PKEY_CTX_free(c);
    return k;
}

static int read_file(const char *dir, const char *name, void *buf, size_t want) {
    char path[256];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(buf, 1, want, f);
    fclose(f);
    return n == want ? 0 : -1;
}

int relay_identity_load(struct relay_identity *id, const char *dir, char *err, size_t errlen) {
    memset(id, 0, sizeof *id);
    uint8_t ca[RELAY_PUB_LEN];
    char path[256];
    if (read_file(dir, "ca.pub", ca, sizeof ca) != 0 || !(id->ca = public_key(ca))) {
        snprintf(err, errlen, "%s/ca.pub missing or not a P-256 public key", dir); return -1;
    }
    if (read_file(dir, "car.cert", &id->cert, sizeof id->cert) != 0) {
        snprintf(err, errlen, "%s/car.cert missing or not %d bytes", dir, RELAY_CERT_LEN); return -1;
    }
    snprintf(path, sizeof path, "%s/car.key", dir);
    FILE *f = fopen(path, "r");
    if (f) { id->priv = PEM_read_PrivateKey(f, NULL, NULL, NULL); fclose(f); }
    if (!id->priv) { snprintf(err, errlen, "%s missing or not a private key", path); return -1; }
    snprintf(path, sizeof path, "%s/revoked", dir);
    if ((f = fopen(path, "r"))) {
        unsigned long s;
        while (id->nrevoked < RELAY_REVOKED_MAX && fscanf(f, "%lu", &s) == 1) id->revoked[id->nrevoked++] = (uint32_t)s;
        fclose(f);
    }
    /* the key must be the one in the certificate: sign something and check it */
    uint8_t sig[RELAY_SIG_LEN];
    void *key = public_key(id->cert.pub);
    int ok = key && relay_sign(id, "relay", 5, sig) == 0 && relay_verify(key, "relay", 5, sig);
    EVP_PKEY_free(key);
    if (!ok) { snprintf(err, errlen, "%s/car.key does not belong to car.cert", dir); return -1; }
    return 0;
}

int relay_sign(const struct relay_identity *id, const void *data, size_t n, uint8_t sig[RELAY_SIG_LEN]) {
    uint8_t der[80];
    size_t len = sizeof der;
    int ok = 0;
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    if (c && EVP_DigestSignInit(c, NULL, EVP_sha256(), NULL, id->priv) > 0 && EVP_DigestSign(c, der, &len, data, n) > 0) {
        const uint8_t *p = der;                          /* DER (r, s) -> fixed 32 + 32 bytes */
        ECDSA_SIG *s = d2i_ECDSA_SIG(NULL, &p, (long)len);
        ok = s && BN_bn2binpad(ECDSA_SIG_get0_r(s), sig, 32) == 32 && BN_bn2binpad(ECDSA_SIG_get0_s(s), sig + 32, 32) == 32;
        ECDSA_SIG_free(s);
    }
    EVP_MD_CTX_free(c);
    return ok ? 0 : -1;
}

int relay_verify(void *key, const void *data, size_t n, const uint8_t sig[RELAY_SIG_LEN]) {
    uint8_t der[80], *p = der;
    int ok = 0, len = 0;
    ECDSA_SIG *s = ECDSA_SIG_new();
    BIGNUM *r = BN_bin2bn(sig, 32, NULL), *v = BN_bin2bn(sig + 32, 32, NULL);
    if (s && r && v && ECDSA_SIG_set0(s, r, v)) { r = v = NULL; len = i2d_ECDSA_SIG(s, &p); }
    BN_free(r); BN_free(v); ECDSA_SIG_free(s);
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    if (len > 0 && c && EVP_DigestVerifyInit(c, NULL, EVP_sha256(), NULL, key) > 0)
        ok = EVP_DigestVerify(c, der, (size_t)len, data, n) == 1;
    EVP_MD_CTX_free(c);
    return ok;
}

int relay_cert_check(struct relay_identity *id, const struct relay_cert *c, void **key) {
    for (unsigned i = 0; i < id->nrevoked; i++)
        if (id->revoked[i] == c->serial) return RELAY_CERT_REVOKED;
    time_t now = time(NULL);                             /* a clock that was never set can't judge dates */
    if (now > 1700000000 && (uint32_t)now > c->not_after) return RELAY_CERT_EXPIRED;
    unsigned oldest = 0;
    for (unsigned i = 0; i < RELAY_CERT_CACHE; i++) {    /* checked before: one comparison, no maths */
        if (id->cache[i].key && memcmp(&id->cache[i].cert, c, sizeof *c) == 0) {
            id->cache[i].used = ++id->clock;
            *key = id->cache[i].key;
            return RELAY_CERT_OK;
        }
        if (id->cache[i].used < id->cache[oldest].used) oldest = i;
    }
    if (!relay_verify(id->ca, c, offsetof(struct relay_cert, sig), c->sig)) return RELAY_CERT_BAD;
    EVP_PKEY *k = public_key(c->pub);
    if (!k) return RELAY_CERT_BAD;
    EVP_PKEY_free(id->cache[oldest].key);
    id->cache[oldest].cert = *c; id->cache[oldest].key = k; id->cache[oldest].used = ++id->clock;
    *key = k;
    return RELAY_CERT_OK;
}
