#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace castor::platform {

// Returns the current OS process identifier.
std::uint32_t currentPid() noexcept;

// Returns true when stdout (isStderr == false) or stderr (isStderr == true) is a TTY.
bool isStreamTty(bool isStderr) noexcept;

// Returns the current OS user name, or "user" if unavailable.
std::string currentUserName();

// Fills buf[0..len) with cryptographically strong random bytes from the OS CSPRNG.
bool fillSecureRandom(std::uint8_t *buf, std::size_t len) noexcept;

// Registers a process-wide graceful termination handler for Ctrl+C / SIGINT / SIGTERM.
void installTerminationHandler(void (*handler)()) noexcept;

// Formats the platform-native local IPC endpoint path for a sanitized instance name.
std::string localIpcEndpointPath(std::string_view cleanInstance);

} // namespace castor::platform
