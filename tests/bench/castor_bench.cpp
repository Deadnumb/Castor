#include "core/ring_buffer.h"

#include <chrono>
#include <cstdio>
#include <vector>

int main()
{
    castor::core::SpscByteRingBuffer rb(262144);
    std::vector<std::uint8_t> chunk(4096, 0x41);
    std::vector<std::uint8_t> out(4096, 0);

    const auto t0 = std::chrono::steady_clock::now();
    std::size_t totalBytes = 0;
    for (int i = 0; i < 4096; ++i) {
        totalBytes += rb.write(chunk.data(), chunk.size());
        rb.read(out.data(), out.size());
    }
    const auto dtMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    std::fprintf(stdout, "ring_buffer_throughput_mb_s=%.1f\n",
                 (static_cast<double>(totalBytes) / (1024.0 * 1024.0)) / (dtMs / 1000.0));
    return 0;
}
