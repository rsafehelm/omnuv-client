#pragma once

#include <QNetworkRequest>
#include <QSslConfiguration>
#include <QSslSocket>

namespace omnuv {
// SSL_CONF commands apply only to Core. Native TLS backends and older libssl
// cannot parse these lists. Do not retry a rejected handshake with defaults.
inline void configureCoreTls(QNetworkRequest& request)
{
    if (request.url().scheme() != QStringLiteral("https") ||
        QSslSocket::activeBackend() != QStringLiteral("openssl") ||
        !QSslSocket::sslLibraryVersionString().startsWith(QStringLiteral("OpenSSL ")) ||
        QSslSocket::sslLibraryVersionNumber() < 0x30500000L) {
        return;
    }

    auto tls = request.sslConfiguration();
    // Send both standalone key shares. Deployed classical peers can still
    // request their own share until the Core listener enforces PQC.
    tls.setBackendConfigurationOption("Groups", QByteArrayLiteral(
        "*MLKEM1024:*MLKEM768:X25519:P-256:P-384:P-521:X448:"
        "ffdhe2048:ffdhe3072:ffdhe4096:ffdhe6144:ffdhe8192"));
    tls.setBackendConfigurationOption("SignatureAlgorithms", QByteArrayLiteral(
        "mldsa65:mldsa87:mldsa44:ecdsa_secp256r1_sha256:ecdsa_secp384r1_sha384:"
        "ecdsa_secp521r1_sha512:ed25519:ed448:rsa_pss_pss_sha256:rsa_pss_pss_sha384:"
        "rsa_pss_pss_sha512:rsa_pss_rsae_sha256:rsa_pss_rsae_sha384:rsa_pss_rsae_sha512:"
        "rsa_pkcs1_sha256:rsa_pkcs1_sha384:rsa_pkcs1_sha512"));
    tls.setBackendConfigurationOption("Ciphersuites", QByteArrayLiteral(
        "TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256"));
    tls.setBackendConfigurationOption("CipherString", QByteArrayLiteral(
        "ECDHE+AESGCM:ECDHE+CHACHA20:DHE+AESGCM:DHE+CHACHA20:!AES128:!DSS"));
    request.setSslConfiguration(tls);
}
}
