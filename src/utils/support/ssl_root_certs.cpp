// support/ssl_root_certs.cpp —— 系统根证书 → OpenSSL 信任链
// Windows：枚举 ROOT 系统证书库，逐张转成 X509 装进 X509_STORE。
#include "ssl_root_certs.h"

#ifdef AGENT_HAVE_SSL

#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#include <openssl/x509.h>
#include <openssl/x509_vfy.h>
#endif

namespace agent::http {

#ifdef _WIN32

bool loadSystemRootCerts(SSL_CTX* ctx) {
    if (!ctx) return false;
    HCERTSTORE store = CertOpenSystemStoreA(0, "ROOT");
    if (!store) return false;
    X509_STORE* xstore = X509_STORE_new();
    if (!xstore) { CertCloseStore(store, 0); return false; }
    int loaded = 0;
    PCCERT_CONTEXT pctx = nullptr;
    while ((pctx = CertEnumCertificatesInStore(store, pctx)) != nullptr) {
        const unsigned char* der = pctx->pbCertEncoded;
        X509* x = d2i_X509(nullptr, &der, (long)pctx->cbCertEncoded);
        if (x) {
            if (X509_STORE_add_cert(xstore, x) == 1) ++loaded;
            X509_free(x);
        }
    }
    CertCloseStore(store, 0);
    if (loaded == 0) { X509_STORE_free(xstore); return false; }
    SSL_CTX_set_cert_store(ctx, xstore);
    return true;
}

#else

bool loadSystemRootCerts(SSL_CTX* /*ctx*/) { return false; }

#endif // _WIN32

} // namespace agent::http

#endif // AGENT_HAVE_SSL
