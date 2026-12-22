#pragma once

#include <cstddef>
#include <cstdint>

namespace castor::bench {

struct CodecMetrics {
    double medianRecordsPerSec = 0.0;
    double minRecordsPerSec = 0.0;
    double maxRecordsPerSec = 0.0;
    double medianMbPerSec = 0.0;
    double medianBatchUs = 0.0;
    std::size_t wireBytesPerBatch = 0;
    std::size_t allocsPerBatch = 0;
    std::size_t allocBytesPerBatch = 0;
    double allocsPerRecord = 0.0;
    std::size_t errorCount = 0;
    std::uint64_t checksum = 0;
};

struct SerializationBenchReport {
    int sampleCount = 0;
    int batchesPerSample = 0;
    int recordsPerBatch = 0;
    bool checksumMatched = false;
    CodecMetrics jsonValueDom;
    CodecMetrics glazeReflected;
    CodecMetrics protobufHeap;
    CodecMetrics protobufArena;
};

SerializationBenchReport runSerializationBench();

} // namespace castor::bench
