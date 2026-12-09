// support/ssl_root_certs.h —— 把系统根证书装进 OpenSSL 信任库（Windows 走系统证书库）
// 背景：本机 OpenSSL 不带 ca-bundle.crt，要开证书校验只能自己喂信任链。
#pragma once

#ifdef AGENT_HAVE_SSL

#include <openssl/ssl.h>

namespace agent::http {

/// 把系统根证书导入 ctx 的信任链（Windows 取 ROOT 库；其它平台返回 false）。
/// 参数：ctx = 已创建的 SSL_CTX；成功时其信任库被替换（所有权转移给 ctx）。
bool loadSystemRootCerts(SSL_CTX* ctx);

} // namespace agent::http

#endif // AGENT_HAVE_SSL
