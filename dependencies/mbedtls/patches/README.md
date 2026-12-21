# Mbed TLS 3.6.8 Patches

No local patch overlay is currently required for the pinned `mbedtls-3.6.8`
release (`82e69999f91126589a28b70dd75b69fbcabe2711`).

Earlier 3.6.7 builds carried `0001-tls13-transform-cleanup.patch` — the
upstream non-PSA TLS 1.3 transform-cleanup fix
([afa648aa44c698f6f01b1dd653edc3dfbe140355](https://github.com/Mbed-TLS/mbedtls/commit/afa648aa44c698f6f01b1dd653edc3dfbe140355),
CVE-2026-93843) applied as a verified one-file output overlay on
`library/ssl_tls13_keys.c`. Mbed TLS 3.6.8 incorporates that fix natively
alongside the TLS 1.2/1.3 client key-schedule fix (CVE-2026-115490), so
`0001-tls13-transform-cleanup.patch` has been removed and `dependencies/lock.json`
now records `"patches": []`.

`tools/build-mbedtls.py` compiles `library/ssl_tls13_keys.c` directly from the
clean pinned checkout when `"patches"` is empty, while retaining verified
one-file overlay support if a future backport is ever needed. Use a new work
root when upgrading versions or changing provenance: existing prefix receipts
with different provenance are rejected rather than overwritten.

`native/tools/https/run_tls13_transform_test.sh PREFIX SOURCE NEW_OUT` links the
ordinary host32 archives with allocation-failure injection. It checks nested
allocations before fixture cleanup, including failures at all four allocations
in the real client AES-GCM transform path. It uses only synthetic key material
and no network or production test hooks. This is host correctness evidence,
not a physical-Vita, exploit, or frame-rate claim.
