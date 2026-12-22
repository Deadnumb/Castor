#include "browser/cdp_endpoint.h"
#include "core/json/json_value.h"

#include <asio/cancel_after.hpp>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <string>

namespace castor::browser {

namespace {

constexpr std::size_t kMaxVersionResponseBytes = 64u * 1024u;
constexpr auto kProbeTimeout = std::chrono::seconds(1);

/// Extracts the body of a buffered successful HTTP response.
std::string_view responseBody(std::string_view response)
{
    const std::size_t headerEnd = response.find("\r\n\r\n");
    if (headerEnd == std::string_view::npos) {
        return {};
    }
    if (!response.starts_with("HTTP/1.1 200")) {
        return {};
    }
    return response.substr(headerEnd + 4);
}

std::string lowercase(std::string_view text)
{
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return out;
}

/// Reads the decimal port of "ws://127.0.0.1:<port>/..."; 0 for any other authority.
std::uint16_t loopbackWebSocketPort(std::string_view url, std::size_t authorityEnd)
{
    constexpr std::string_view kHost = "ws://127.0.0.1:";
    if (!url.starts_with(kHost)) {
        return 0;
    }
    const std::string_view portText = url.substr(kHost.size(), authorityEnd - kHost.size());
    if (portText.empty() || portText.size() > 5) {
        return 0;
    }
    unsigned long value = 0;
    for (const char ch : portText) {
        if (std::isdigit(static_cast<unsigned char>(ch)) == 0) {
            return 0;
        }
        value = value * 10 + static_cast<unsigned long>(ch - '0');
    }
    return value <= 65535 ? static_cast<std::uint16_t>(value) : 0;
}

} // namespace

bool cdpResponseComplete(std::string_view response)
{
    constexpr std::string_view kLength = "content-length:";
    const std::size_t headerEnd = response.find("\r\n\r\n");
    if (headerEnd == std::string_view::npos) {
        return false;
    }
    const std::string headers = lowercase(response.substr(0, headerEnd));
    const std::size_t at = headers.find(kLength);
    if (at == std::string::npos) {
        // Without a length the end of the connection is the only end of the message.
        return false;
    }
    const std::size_t bodyBytes =
        static_cast<std::size_t>(std::strtoul(headers.c_str() + at + kLength.size(), nullptr, 10));
    return response.size() - (headerEnd + 4) >= bodyBytes;
}

std::optional<CdpVersionInfo> parseCdpVersionResponse(std::string_view json, std::uint16_t port)
{
    const castor::json::JsonParseResult parsed = castor::json::parseJson(json);
    if (!parsed.ok || !parsed.value.isObject()) {
        return std::nullopt;
    }
    CdpVersionInfo info;
    info.browserWsUrl = parsed.value.getString("webSocketDebuggerUrl");
    info.product = parsed.value.getString("Browser");
    const std::size_t authorityEnd = info.browserWsUrl.find('/', 5);
    if (authorityEnd == std::string::npos ||
        !std::string_view(info.browserWsUrl).substr(authorityEnd).starts_with("/devtools/browser/")) {
        return std::nullopt;
    }
    if (loopbackWebSocketPort(info.browserWsUrl, authorityEnd) != port || port == 0) {
        return std::nullopt;
    }
    return info;
}

std::uint16_t reserveLoopbackPort(std::string &errorOut)
{
    errorOut.clear();
    try {
        asio::io_context io;
        asio::ip::tcp::acceptor acceptor(io, asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0));
        return acceptor.local_endpoint().port();
    } catch (const std::exception &exc) {
        errorOut = std::string("binding a loopback port failed: ") + exc.what();
        return 0;
    }
}

asio::awaitable<std::optional<CdpVersionInfo>> probeCdpEndpoint(std::uint16_t port)
{
    auto executor = co_await asio::this_coro::executor;
    asio::ip::tcp::socket socket(executor);
    std::error_code ec;
    const asio::ip::tcp::endpoint endpoint(asio::ip::make_address("127.0.0.1"), port);
    co_await socket.async_connect(
        endpoint,
        asio::cancel_after(kProbeTimeout, asio::redirect_error(asio::use_awaitable, ec)));
    if (ec) {
        co_return std::nullopt;
    }

    const std::string request = "GET /json/version HTTP/1.1\r\nHost: 127.0.0.1:" +
                                std::to_string(port) + "\r\nConnection: close\r\n\r\n";
    co_await asio::async_write(
        socket,
        asio::buffer(request),
        asio::cancel_after(kProbeTimeout, asio::redirect_error(asio::use_awaitable, ec)));
    if (ec) {
        co_return std::nullopt;
    }

    // The engine names the length of the body and keeps the connection open afterwards, so the
    // read ends with the body instead of waiting for the end of the stream.
    std::string response;
    char chunk[4096];
    while (response.size() < kMaxVersionResponseBytes && !cdpResponseComplete(response)) {
        const std::size_t bytes = co_await socket.async_read_some(
            asio::buffer(chunk),
            asio::cancel_after(kProbeTimeout, asio::redirect_error(asio::use_awaitable, ec)));
        if (ec) {
            // eof or a timeout: a response that is not complete by now does not arrive anymore.
            break;
        }
        response.append(chunk, bytes);
    }
    co_return parseCdpVersionResponse(responseBody(response), port);
}

} // namespace castor::browser
