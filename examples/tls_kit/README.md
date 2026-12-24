# OpenSSL 3 TLS kit

> **Standalone Package Available:** External applications should consume the graduated standalone package at [`github.com/robertguss/rain-crypto`](https://github.com/robertguss/rain-crypto) (`subdir = "tls"`, `import rain_tls.Tls`), which upgrades this example kit to ref-counted `ExternPtr` handles, ALPN negotiation, and `tls_peer_cert_sha256` certificate pinning.

The kit exposes TLS 1.3 over Rain TCP streams through a SHA-256-pinned OpenSSL 3 shim. Rain owns each socket and moves ciphertext between the socket and a bounded OpenSSL BIO pair. The shim never opens sockets or certificate files. Use `Net` with `Evented` to let TLS operations park in the worker reactor. The caller can set a TCP timeout before passing a stream to the kit.

## Rain API

Import `tls_kit.Tls` from an example in the parent directory, or add the kit as a local package dependency.

- `tls_server_ctx(read cert_pem, read key_pem)` uses the first certificate as the server leaf and the remaining certificates as its chain. Pass a private key that OpenSSL can read without prompting.
- `tls_client_ctx(read ca_pem)` trusts the certificates in the supplied PEM bundle. `tls_connect(read ctx, take stream, read server_name)` checks the certificate chain and the DNS or IP subject alternative name.
- `tls_accept(read ctx, take stream)` performs the server handshake. To defer the handshake to a worker, use `tls_attach(read ctx, take stream)`, move the resulting connection into the child, and call `tls_handshake(inout conn)` there.
- `tls_read_buf(inout conn, inout out, max)` appends up to one TLS record. It returns zero on authenticated TLS EOF. `tls_write_buf(inout conn, read data)` handles multiple records. Use `tls_close(take conn)` after a transport or protocol error.
- `tls_shutdown(inout conn)` sends a TLS close notification. `tls_close(take conn)` releases the TLS object and socket, including when a handshake or shutdown failed. `tls_close_ctx(take ctx)` releases the TLS context.
- Context creation and closure require `Ffi`. Connection operations require `Ffi` and `Net`. Use `Files` to read PEM material before creating contexts.

A failed attach, accept, or connect closes the transferred socket. Fallible operations return `Result(..., TlsError)` (`InvalidConfig`, `HandshakeFailed`, `ProtocolError`, `Io(Int)`, `Oom`). When `sim_is_active()` is true, the same API bypasses OpenSSL and routes raw plaintext through the deterministic network simulator; certificate validation and TLS encryption are exercised only by native runs.

## Run the example

Build and run the local HTTPS echo with an OpenSSL 3 development package and its `pkg-config` metadata installed. Supply a PEM chain and key, a PEM trust bundle, and the expected certificate name. The example uses `localhost` by default. The test harness creates and removes its own fixtures and checks the clean shutdown, certificate rejection, and VOPR paths.

```sh
RAIN_TLS_CERT=server.pem RAIN_TLS_KEY=server.key RAIN_TLS_CA=ca.pem \
  python3 -B tools/rain.py run --sanitize examples/v07c_signal_tls.rain
python3 -B tests/pr7_tls.py
```
