/* Per-vehicle keys and certificates for Relay (relayd -c DIR).
 *
 * Every car holds its own ECDSA P-256 private key and a certificate: its public key, signed
 * by the fleet's certificate authority. A message carries the sender's signature and its
 * certificate, so any car can check it knowing only the authority's public key. No secret
 * is shared between cars: taking one car apart yields one car's key, and that car's
 * certificate can be revoked.
 *
 * This follows the approach of IEEE 1609.2 (ECDSA P-256 signatures, certificates issued by
 * an authority, revocation). It is NOT an implementation of that standard: the certificate
 * format here is our own 105 bytes, there are no pseudonym certificates (a car's
 * certificate number links its messages, even though its Relay id rotates), and the
 * revocation list is a file each car loads at start, not something distributed on the air.
 *
 * Files in DIR (made by fleet/make-certs.py):
 *   ca.pub     the authority's public key, 33 bytes (compressed point)
 *   car.key    this car's private key, PEM
 *   car.cert   this car's certificate, 105 bytes (struct relay_cert)
 *   revoked    optional: certificate numbers no longer trusted, one per line
 */
#ifndef RELAY_CERT_H
#define RELAY_CERT_H
#include <stddef.h>
#include <stdint.h>

#include "relay.h"

struct __attribute__((packed)) relay_cert {
    uint32_t serial;                  /* certificate number, unique per vehicle */
    uint32_t not_after;               /* last valid second (Unix time) */
    uint8_t  pub[RELAY_PUB_LEN];      /* the vehicle's public key, compressed point */
    uint8_t  sig[RELAY_SIG_LEN];      /* the authority's signature over the fields above, r || s */
};
_Static_assert(sizeof(struct relay_cert) == RELAY_CERT_LEN, "relay_cert must be RELAY_CERT_LEN bytes");

enum { RELAY_CERT_OK = 0, RELAY_CERT_BAD, RELAY_CERT_EXPIRED, RELAY_CERT_REVOKED };

#define RELAY_CERT_CACHE   32
#define RELAY_REVOKED_MAX  64

/* This car's identity, the authority's key, the revocation list, and the certificates
 * already checked (only the thread that calls relay_cert_check may use the cache). */
struct relay_identity {
    void *priv;                       /* this car's private key (EVP_PKEY) */
    void *ca;                         /* the authority's public key (EVP_PKEY) */
    struct relay_cert cert;           /* this car's certificate */
    uint32_t revoked[RELAY_REVOKED_MAX];
    unsigned nrevoked;
    struct { struct relay_cert cert; void *key; uint32_t used; } cache[RELAY_CERT_CACHE];
    uint32_t clock;
};

/* Load DIR. Returns 0, or -1 with a reason in err. */
int relay_identity_load(struct relay_identity *id, const char *dir, char *err, size_t errlen);

/* Sign n bytes with this car's key. Safe from several threads. Returns 0 or -1. */
int relay_sign(const struct relay_identity *id, const void *data, size_t n, uint8_t sig[RELAY_SIG_LEN]);

/* Is this certificate the authority's, in date and not revoked? RELAY_CERT_*. On
 * RELAY_CERT_OK, *key is the vehicle's public key for relay_verify (owned by the cache). */
int relay_cert_check(struct relay_identity *id, const struct relay_cert *c, void **key);

/* Does sig match these n bytes under this public key? 1 = yes. */
int relay_verify(void *key, const void *data, size_t n, const uint8_t sig[RELAY_SIG_LEN]);

#endif
