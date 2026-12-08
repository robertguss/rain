#include <arpa/inet.h>
#include <limits.h>
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if OPENSSL_VERSION_MAJOR < 3
#error OpenSSL 3 is required
#endif

enum {
    TLS_CONFIG_MAX = 1048576,
    TLS_WIRE_MAX = 32768,
    TLS_PLAIN_MAX = 16384,
    TLS_HOST_MAX = 253,
    TLS_CTX_MAX = 256,
    TLS_CONN_MAX = 8192,
    TLS_WANT_INPUT = -1,
    TLS_WANT_OUTPUT = -2,
    TLS_FAILURE = -3,
    TLS_HANDSHAKE = 0,
    TLS_READ = 1,
    TLS_WRITE = 2,
    TLS_SHUTDOWN = 3
};

#define TLS_HANDLE_CTX_BIT (1ULL << 61)
#define TLS_HANDLE_CONN_BIT (1ULL << 62)

typedef struct {
    SSL *ssl;
    BIO *wire;
    uint8_t received[TLS_PLAIN_MAX];
    size_t next;
    size_t received_count;
} TlsNative;

typedef struct {
    SSL_CTX *ctx;
    uint32_t gen;
} TlsCtxSlot;

typedef struct {
    TlsNative *conn;
    uint32_t gen;
} TlsConnSlot;

static pthread_mutex_t g_tls_mu = PTHREAD_MUTEX_INITIALIZER;
static TlsCtxSlot g_tls_ctxs[TLS_CTX_MAX];
static TlsConnSlot g_tls_conns[TLS_CONN_MAX];

_Static_assert(TLS_CONFIG_MAX <= INT_MAX, "BIO length must fit int");
_Static_assert(TLS_CTX_MAX <= 65536 && TLS_CONN_MAX <= 65536, "slot fits 16 bits");

static uint32_t next_gen(uint32_t cur) {
    uint32_t nxt = cur + 1u;
    return nxt == 0u ? 1u : nxt;
}

static int64_t encode_handle(uint64_t tag, uint32_t idx, uint32_t gen) {
    return (int64_t)(tag | ((uint64_t)gen << 16) | (uint64_t)idx);
}

static bool decode_handle(int64_t raw, uint64_t tag, uint32_t limit,
                          uint32_t *idx, uint32_t *gen) {
    if (raw <= 0) { return false; }
    uint64_t bits = (uint64_t)raw;
    if ((bits & (TLS_HANDLE_CTX_BIT | TLS_HANDLE_CONN_BIT)) != tag) { return false; }
    if ((bits & ~(TLS_HANDLE_CTX_BIT | TLS_HANDLE_CONN_BIT | 0x0000FFFFFFFFFFFFULL)) != 0ULL) {
        return false;
    }
    uint32_t slot = (uint32_t)(bits & 0xFFFFu);
    uint32_t generation = (uint32_t)((bits >> 16) & 0xFFFFFFFFu);
    if (slot >= limit || generation == 0u) { return false; }
    *idx = slot;
    *gen = generation;
    return true;
}

static int64_t register_ctx(SSL_CTX *ctx) {
    if (!ctx) { return 0; }
    int64_t handle = 0;
    (void)pthread_mutex_lock(&g_tls_mu);
    for (uint32_t i = 0u; i < TLS_CTX_MAX; i++) {
        if (g_tls_ctxs[i].ctx == NULL) {
            g_tls_ctxs[i].gen = next_gen(g_tls_ctxs[i].gen);
            g_tls_ctxs[i].ctx = ctx;
            handle = encode_handle(TLS_HANDLE_CTX_BIT, i, g_tls_ctxs[i].gen);
            break;
        }
    }
    (void)pthread_mutex_unlock(&g_tls_mu);
    if (handle == 0) { SSL_CTX_free(ctx); }
    return handle;
}

static SSL_CTX *acquire_ctx(int64_t handle) {
    uint32_t idx = 0u, gen = 0u;
    if (!decode_handle(handle, TLS_HANDLE_CTX_BIT, TLS_CTX_MAX, &idx, &gen)) { return NULL; }
    SSL_CTX *ctx = NULL;
    (void)pthread_mutex_lock(&g_tls_mu);
    if (g_tls_ctxs[idx].ctx != NULL && g_tls_ctxs[idx].gen == gen &&
        SSL_CTX_up_ref(g_tls_ctxs[idx].ctx) == 1) {
        ctx = g_tls_ctxs[idx].ctx;
    }
    (void)pthread_mutex_unlock(&g_tls_mu);
    return ctx;
}

static int64_t register_conn(TlsNative *conn) {
    if (!conn) { return 0; }
    int64_t handle = 0;
    (void)pthread_mutex_lock(&g_tls_mu);
    for (uint32_t i = 0u; i < TLS_CONN_MAX; i++) {
        if (g_tls_conns[i].conn == NULL) {
            g_tls_conns[i].gen = next_gen(g_tls_conns[i].gen);
            g_tls_conns[i].conn = conn;
            handle = encode_handle(TLS_HANDLE_CONN_BIT, i, g_tls_conns[i].gen);
            break;
        }
    }
    (void)pthread_mutex_unlock(&g_tls_mu);
    return handle;
}

static TlsNative *lookup_conn(int64_t handle) {
    uint32_t idx = 0u, gen = 0u;
    if (!decode_handle(handle, TLS_HANDLE_CONN_BIT, TLS_CONN_MAX, &idx, &gen)) { return NULL; }
    TlsNative *conn = NULL;
    (void)pthread_mutex_lock(&g_tls_mu);
    if (g_tls_conns[idx].conn != NULL && g_tls_conns[idx].gen == gen) {
        conn = g_tls_conns[idx].conn;
    }
    (void)pthread_mutex_unlock(&g_tls_mu);
    return conn;
}

static BIO *pem_buffer(const uint8_t *data, uint32_t size) {
    if (size == 0 || size > TLS_CONFIG_MAX) { return NULL; }
    return BIO_new_mem_buf(data, (int)size);
}

static SSL_CTX *new_context(bool server) {
    SSL_CTX *ctx = SSL_CTX_new(server ? TLS_server_method() : TLS_client_method());
    if (!ctx) { return NULL; }
    if (SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION) != 1 ||
        SSL_CTX_set_max_proto_version(ctx, TLS1_3_VERSION) != 1 ||
        SSL_CTX_set_num_tickets(ctx, 0) != 1) {
        SSL_CTX_free(ctx);
        return NULL;
    }
    SSL_CTX_set_session_cache_mode(ctx, SSL_SESS_CACHE_OFF);
    SSL_CTX_set_mode(ctx, SSL_MODE_AUTO_RETRY | SSL_MODE_RELEASE_BUFFERS);
    return ctx;
}

static int no_password(char *out, int size, int reading, void *userdata) {
    (void)out;
    (void)size;
    (void)reading;
    (void)userdata;
    return 0;
}

static bool load_chain(SSL_CTX *ctx, const uint8_t *data, uint32_t size, bool server) {
    BIO *pem = pem_buffer(data, size);
    if (!pem) { return false; }
    STACK_OF(X509_INFO) *entries = PEM_X509_INFO_read_bio(pem, NULL, no_password, NULL);
    BIO_free(pem);
    int count = sk_X509_INFO_num(entries);
    bool ok = count > 0;
    for (int i = 0; i < count && ok; i++) {
        const X509_INFO *entry = sk_X509_INFO_value(entries, i);
        if (!entry->x509 || entry->x_pkey || entry->crl) {
            ok = false;
        } else if (!server) {
            ok = X509_STORE_add_cert(SSL_CTX_get_cert_store(ctx), entry->x509) == 1;
        } else if (i == 0) {
            ok = SSL_CTX_use_certificate(ctx, entry->x509) == 1;
        } else {
            ok = SSL_CTX_add1_chain_cert(ctx, entry->x509) == 1;
        }
    }
    sk_X509_INFO_pop_free(entries, X509_INFO_free);
    return ok;
}

static bool load_key(SSL_CTX *ctx, const uint8_t *data, uint32_t size) {
    BIO *pem = pem_buffer(data, size);
    if (!pem) { return false; }
    EVP_PKEY *key = PEM_read_bio_PrivateKey(pem, NULL, no_password, NULL);
    BIO_free(pem);
    bool ok = key && SSL_CTX_use_PrivateKey(ctx, key) == 1 && SSL_CTX_check_private_key(ctx) == 1;
    EVP_PKEY_free(key);
    return ok;
}

int64_t rain_tls_native_server(const uint8_t *cert, uint32_t cert_n,
                               const uint8_t *key, uint32_t key_n) {
    ERR_clear_error();
    SSL_CTX *ctx = new_context(true);
    if (ctx && (!load_chain(ctx, cert, cert_n, true) || !load_key(ctx, key, key_n))) {
        SSL_CTX_free(ctx);
        ctx = NULL;
    }
    int64_t handle = register_ctx(ctx);
    ERR_clear_error();
    return handle;
}

int64_t rain_tls_native_client(const uint8_t *ca, uint32_t ca_n) {
    ERR_clear_error();
    SSL_CTX *ctx = new_context(false);
    if (ctx) {
        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
        if (!load_chain(ctx, ca, ca_n, false)) {
            SSL_CTX_free(ctx);
            ctx = NULL;
        }
    }
    int64_t handle = register_ctx(ctx);
    ERR_clear_error();
    return handle;
}

int rain_tls_native_close_ctx(int64_t handle) {
    uint32_t idx = 0u, gen = 0u;
    SSL_CTX *ctx = NULL;
    if (decode_handle(handle, TLS_HANDLE_CTX_BIT, TLS_CTX_MAX, &idx, &gen)) {
        (void)pthread_mutex_lock(&g_tls_mu);
        if (g_tls_ctxs[idx].ctx != NULL && g_tls_ctxs[idx].gen == gen) {
            ctx = g_tls_ctxs[idx].ctx;
            g_tls_ctxs[idx].ctx = NULL;
            g_tls_ctxs[idx].gen = next_gen(g_tls_ctxs[idx].gen);
        }
        (void)pthread_mutex_unlock(&g_tls_mu);
    }
    SSL_CTX_free(ctx);
    ERR_clear_error();
    return 0;
}

static bool set_peer(SSL *ssl, const uint8_t *host, uint32_t host_n) {
    if (host_n == 0 || host_n > TLS_HOST_MAX) { return false; }
    for (uint32_t i = 0u; i < host_n; i++) {
        if (host[i] <= 0x20u || host[i] >= 0x7Fu) { return false; }
    }
    char name[TLS_HOST_MAX + 1];
    memcpy(name, host, host_n);
    name[host_n] = '\0';
    uint8_t address[16];
    if (host_n >= 3u && name[0] == '[' && name[host_n - 1u] == ']') {
        name[host_n - 1u] = '\0';
        if (inet_pton(AF_INET6, name + 1, address) == 1) {
            return X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), name + 1) == 1;
        }
        return false;
    }
    if (inet_pton(AF_INET, name, address) == 1 || inet_pton(AF_INET6, name, address) == 1) {
        return X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), name) == 1;
    }
    SSL_set_hostflags(ssl, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS |
                          X509_CHECK_FLAG_NEVER_CHECK_SUBJECT);
    return SSL_set1_host(ssl, name) == 1 && SSL_set_tlsext_host_name(ssl, name) == 1;
}

static void free_connection(TlsNative *conn) {
    if (!conn) { return; }
    SSL_free(conn->ssl);
    BIO_free(conn->wire);
    free(conn);
}

int64_t rain_tls_native_attach(int64_t ctx_h, bool server, const uint8_t *host, uint32_t host_n) {
    ERR_clear_error();
    SSL_CTX *ctx = acquire_ctx(ctx_h);
    if (!ctx) { return 0; }
    TlsNative *conn = calloc(1, sizeof(*conn));
    if (!conn) {
        SSL_CTX_free(ctx);
        return 0;
    }
    conn->ssl = SSL_new(ctx);
    SSL_CTX_free(ctx);
    BIO *internal = NULL;
    if (!conn->ssl ||
        (!server && !set_peer(conn->ssl, host, host_n)) ||
        BIO_new_bio_pair(&internal, TLS_WIRE_MAX, &conn->wire, TLS_WIRE_MAX) != 1) {
        free_connection(conn);
        ERR_clear_error();
        return 0;
    }
    SSL_set_bio(conn->ssl, internal, internal);
    if (server) {
        SSL_set_accept_state(conn->ssl);
    } else {
        SSL_set_connect_state(conn->ssl);
    }
    int64_t handle = register_conn(conn);
    if (handle == 0) { free_connection(conn); }
    ERR_clear_error();
    return handle;
}

int rain_tls_native_close(int64_t handle) {
    uint32_t idx = 0u, gen = 0u;
    TlsNative *conn = NULL;
    if (decode_handle(handle, TLS_HANDLE_CONN_BIT, TLS_CONN_MAX, &idx, &gen)) {
        (void)pthread_mutex_lock(&g_tls_mu);
        if (g_tls_conns[idx].conn != NULL && g_tls_conns[idx].gen == gen) {
            conn = g_tls_conns[idx].conn;
            g_tls_conns[idx].conn = NULL;
            g_tls_conns[idx].gen = next_gen(g_tls_conns[idx].gen);
        }
        (void)pthread_mutex_unlock(&g_tls_mu);
    }
    free_connection(conn);
    ERR_clear_error();
    return 0;
}

static int64_t status(SSL *ssl, int out) {
    int code = SSL_get_error(ssl, out);
    ERR_clear_error();
    if (code == SSL_ERROR_WANT_READ) { return TLS_WANT_INPUT; }
    if (code == SSL_ERROR_WANT_WRITE) { return TLS_WANT_OUTPUT; }
    if (code == SSL_ERROR_ZERO_RETURN) { return 0; }
    return TLS_FAILURE;
}

static int64_t receive(TlsNative *conn, int64_t maximum) {
    if (maximum <= 0 || maximum > TLS_PLAIN_MAX || conn->next != conn->received_count) {
        return TLS_FAILURE;
    }
    size_t n = 0;
    int out = SSL_read_ex(conn->ssl, conn->received, (size_t)maximum, &n);
    if (out != 1) { return status(conn->ssl, out); }
    conn->next = 0;
    conn->received_count = n;
    return (int64_t)n;
}

static int64_t transmit(SSL *ssl, const uint8_t *data, uint32_t size) {
    if (size == 0 || size > TLS_PLAIN_MAX) { return TLS_FAILURE; }
    size_t n = 0;
    int out = SSL_write_ex(ssl, data, size, &n);
    return out == 1 ? (int64_t)n : status(ssl, out);
}

int64_t rain_tls_native_step(int64_t handle, int64_t op,
                             const uint8_t *data, uint32_t size, int64_t maximum) {
    TlsNative *conn = lookup_conn(handle);
    if (!conn) { return TLS_FAILURE; }
    ERR_clear_error();
    SSL *ssl = conn->ssl;
    if (op == TLS_HANDSHAKE) {
        int out = SSL_do_handshake(ssl);
        return out == 1 ? 1 : status(ssl, out);
    }
    if (op == TLS_READ) { return receive(conn, maximum); }
    if (op == TLS_WRITE) { return transmit(ssl, data, size); }
    if (op == TLS_SHUTDOWN) {
        int out = SSL_shutdown(ssl);
        return out >= 0 ? 1 : status(ssl, out);
    }
    return TLS_FAILURE;
}

bool rain_tls_native_feed(int64_t handle, const uint8_t *data, uint32_t size) {
    TlsNative *conn = lookup_conn(handle);
    if (!conn || size == 0 || size > BIO_ctrl_get_write_guarantee(conn->wire)) { return false; }
    size_t sent = 0;
    bool ok = BIO_write_ex(conn->wire, data, size, &sent) == 1 && sent == size;
    if (!ok) { ERR_clear_error(); }
    return ok;
}

static size_t pop_plain(TlsNative *conn, uint8_t *data, size_t capacity) {
    size_t n = conn->received_count - conn->next;
    if (n > capacity) { n = capacity; }
    memcpy(data, conn->received + conn->next, n);
    conn->next += n;
    return n;
}

int64_t rain_tls_native_pop(int64_t handle, bool plaintext) {
    TlsNative *conn = lookup_conn(handle);
    if (!conn) { return TLS_FAILURE; }
    uint8_t data[7];
    size_t n = 0;
    if (plaintext) {
        n = pop_plain(conn, data, sizeof(data));
    } else if (BIO_ctrl_pending(conn->wire) > 0 &&
               BIO_read_ex(conn->wire, data, sizeof(data), &n) != 1) {
        ERR_clear_error();
        return TLS_FAILURE;
    }
    uint64_t packed = (uint64_t)n << 56u;
    for (size_t i = 0; i < n; i++) { packed |= (uint64_t)data[i] << (8u * i); }
    return (int64_t)packed;
}
