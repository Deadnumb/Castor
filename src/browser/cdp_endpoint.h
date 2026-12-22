#pragma once

#include <asio.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace castor::browser {

/// DevTools endpoint information as published by GET /json/version.
struct CdpVersionInfo {
    /// Browser-level WebSocket debugger URL: ws://127.0.0.1:<port>/devtools/browser/<id>.
    std::string browserWsUrl;
    /// Product string of the engine, for diagnostics only.
    std::string product;
};

/// Tells whether a buffered HTTP response of the DevTools endpoint carries its whole body. The
/// engine keeps the connection open after the body, so a reader cannot wait for its end.
bool cdpResponseComplete(std::string_view response);

/// Parses the JSON body of GET /json/version. Returns std::nullopt unless the document names a
/// browser WebSocket URL on the IPv4 loopback interface at exactly |port|, which also rejects a
/// foreign service that took the port.
std::optional<CdpVersionInfo> parseCdpVersionResponse(std::string_view json, std::uint16_t port);

/// Binds an ephemeral port on the IPv4 loopback interface and releases it again. The engine
/// binds the same port right afterwards, so the port is known before the engine starts.
/// Returns 0 with a reason in |errorOut|.
std::uint16_t reserveLoopbackPort(std::string &errorOut);

/// Requests /json/version once. Returns std::nullopt while the endpoint does not answer with a
/// version document, which is normal until the engine finished starting.
asio::awaitable<std::optional<CdpVersionInfo>> probeCdpEndpoint(std::uint16_t port);

} // namespace castor::browser
