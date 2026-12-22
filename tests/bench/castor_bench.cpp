#include "app/terminal/shared_glyph_atlas.h"
#include "app/terminal/terminal_buffer.h"
#include "core/ring_buffer.h"
#include "serialization_bench.h"

#include <QEvent>
#include <QEventLoop>
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QObject>
#include <QString>
#include <QTimer>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numeric>
#include <string>
#include <vector>

namespace {

struct BenchVertex {
    float x, y;
    float u, v;
    float fgR, fgG, fgB, fgA;
    float bgR, bgG, bgB, bgA;
    float mode;
};

struct MemorySample {
    double rssMb = 0.0;
    double privateUsageMb = 0.0;
};

MemorySample sampleProcessMemory()
{
    MemorySample s;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(),
                             reinterpret_cast<PPROCESS_MEMORY_COUNTERS>(&pmc),
                             sizeof(pmc))) {
        s.rssMb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
        s.privateUsageMb = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
    }
#endif
    return s;
}

double sampleProcessCpuMs()
{
#ifdef _WIN32
    FILETIME createT{}, exitT{}, kernelT{}, userT{};
    if (GetProcessTimes(GetCurrentProcess(), &createT, &exitT, &kernelT, &userT)) {
        auto toU64 = [](const FILETIME &ft) -> uint64_t {
            return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
        };
        const uint64_t total100ns = toU64(kernelT) + toU64(userT);
        return static_cast<double>(total100ns) / 10000.0;
    }
#endif
    return 0.0;
}

double measureRingBufferMbPerSec()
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
    const double dtSec = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - t0).count();
    if (dtSec <= 0.0) return 0.0;
    return (static_cast<double>(totalBytes) / (1024.0 * 1024.0)) / dtSec;
}

struct AtlasBenchResult {
    double shared10TermsKb = 0.0;
    double unshared10TermsKb = 0.0;
    size_t sharedAtlasCount = 0;
    size_t sharedPages = 0;
    size_t sharedGlyphs = 0;
    size_t afterReleaseCount = 0;
    double afterReleaseKb = 0.0;
};

AtlasBenchResult measureSharedGlyphAtlas()
{
    AtlasBenchResult res;
    constexpr int kConsumerCount = 10;

    std::vector<std::shared_ptr<SharedGlyphAtlas>> consumers;
    consumers.reserve(kConsumerCount);
    for (int i = 0; i < kConsumerCount; ++i) {
        consumers.push_back(SharedGlyphAtlas::acquire(
            QStringLiteral("Consolas"), 14, 1.0, QFont::Normal, 8.0, 18.0, 14.0));
    }

    // Populate printable ASCII + box-drawing glyphs across consumers.
    for (int i = 0; i < kConsumerCount; ++i) {
        auto &atlas = *consumers[static_cast<size_t>(i)];
        for (char32_t cp = 0x21; cp <= 0x7E; ++cp) {
            atlas.getOrRasterize(QString(), cp, false, false, 1);
        }
    }

    res.sharedAtlasCount = SharedGlyphAtlas::activeAtlasCount();
    res.sharedPages = consumers[0]->pageCount();
    res.sharedGlyphs = consumers[0]->glyphCount();
    res.shared10TermsKb = static_cast<double>(SharedGlyphAtlas::totalAllocatedBytes()) / 1024.0;

    // Compare against 10 independent unshared 512x512 RGBA8888 atlas sheets.
    size_t unsharedBytes = 0;
    std::vector<QImage> unsharedSheets;
    unsharedSheets.reserve(kConsumerCount);
    for (int i = 0; i < kConsumerCount; ++i) {
        QImage sheet(SharedGlyphAtlas::kPageSize, SharedGlyphAtlas::kPageSize,
                     QImage::Format_RGBA8888_Premultiplied);
        sheet.fill(Qt::transparent);
        unsharedBytes += static_cast<size_t>(sheet.sizeInBytes());
        unsharedSheets.push_back(std::move(sheet));
    }
    res.unshared10TermsKb = static_cast<double>(unsharedBytes) / 1024.0;

    unsharedSheets.clear();
    consumers.clear();

    res.afterReleaseCount = SharedGlyphAtlas::activeAtlasCount();
    res.afterReleaseKb = static_cast<double>(SharedGlyphAtlas::totalAllocatedBytes()) / 1024.0;
    return res;
}

void buildRowQuads(const TermRenderSnapshot &snap,
                   int row,
                   SharedGlyphAtlas &atlas,
                   std::vector<BenchVertex> &outVerts)
{
    outVerts.clear();
    if (row < 0 || row >= static_cast<int>(snap.visibleLines.size())) return;
    const auto &cells = snap.visibleLines[static_cast<size_t>(row)].cells;
    const int cols = std::min(snap.cols, static_cast<int>(cells.size()));
    const float y = static_cast<float>(row * 18);

    for (int c = 0; c < cols; ++c) {
        const TermCell &cell = cells[static_cast<size_t>(c)];
        if (cell.width == 0 || cell.codepoint == U' ' || cell.codepoint == 0) continue;
        const SharedGlyphEntry ge = atlas.getOrRasterize(
            cell.grapheme,
            cell.codepoint,
            (cell.attrs & TermCell::AttrBold) != 0,
            (cell.attrs & TermCell::AttrItalic) != 0,
            cell.width == 2 ? 2 : 1);
        if (ge.empty) continue;
        const float x = static_cast<float>(c * 8) + ge.offsetX;
        const float gy = y + ge.offsetY;
        outVerts.push_back({x, gy, ge.u0, ge.v0, 0.9f, 0.9f, 0.95f, 1.0f, 0.08f, 0.08f, 0.1f, 1.0f, ge.mode});
        outVerts.push_back({x + ge.drawW, gy, ge.u1, ge.v0, 0.9f, 0.9f, 0.95f, 1.0f, 0.08f, 0.08f, 0.1f, 1.0f, ge.mode});
        outVerts.push_back({x + ge.drawW, gy + ge.drawH, ge.u1, ge.v1, 0.9f, 0.9f, 0.95f, 1.0f, 0.08f, 0.08f, 0.1f, 1.0f, ge.mode});
        outVerts.push_back({x, gy + ge.drawH, ge.u0, ge.v1, 0.9f, 0.9f, 0.95f, 1.0f, 0.08f, 0.08f, 0.1f, 1.0f, ge.mode});
    }
}

struct DirtySyncResult {
    double dirtyRowUs = 0.0;
    double dirtyRowFps = 0.0;
    double fullScreenUs = 0.0;
    double fullScreenFps = 0.0;
    size_t avgDirtyRowsPerTick = 0;
};

DirtySyncResult measureDirtyRowSync()
{
    constexpr int kCols = 120;
    constexpr int kRows = 40;
    TerminalBuffer buf(kCols, kRows);
    auto atlas = SharedGlyphAtlas::acquire(
        QStringLiteral("Consolas"), 14, 1.0, QFont::Normal, 8.0, 18.0, 14.0);

    // Fill 40 rows with dense colored output to warm the buffer and glyph cache.
    std::string initSeq;
    initSeq.reserve(kCols * kRows + 2048);
    for (int r = 1; r <= kRows; ++r) {
        initSeq += "\x1b[" + std::to_string(r) + ";1H\x1b[36m";
        for (int c = 0; c < kCols - 2; ++c) {
            initSeq.push_back(static_cast<char>('A' + ((r + c) % 26)));
        }
        initSeq += "\x1b[0m";
    }
    buf.feed(initSeq.data(), initSeq.size());

    TermRenderSnapshot snap;
    buf.consumeRenderSnapshot(snap);

    std::vector<std::vector<BenchVertex>> rowVerts(kRows);
    for (int r = 0; r < kRows; ++r) {
        rowVerts[static_cast<size_t>(r)].reserve(kCols * 4);
        buildRowQuads(snap, r, *atlas, rowVerts[static_cast<size_t>(r)]);
    }

    constexpr int kDirtyIters = 1000;
    size_t dirtyRowTotal = 0;
    const auto dt0 = std::chrono::steady_clock::now();
    for (int i = 0; i < kDirtyIters; ++i) {
        char line[160];
        const int n = std::snprintf(
            line, sizeof(line),
            "\x1b[20;1H\x1b[32mstatus=ok frame=%06d throughput=120Hz delta=single_row_update\x1b[0m", i);
        buf.feed(line, static_cast<size_t>(n));
        buf.consumeRenderSnapshot(snap);
        for (int r = 0; r < kRows; ++r) {
            if (snap.allDirty || (static_cast<size_t>(r) < snap.dirtyRows.size() && snap.dirtyRows[static_cast<size_t>(r)] != 0)) {
                ++dirtyRowTotal;
                buildRowQuads(snap, r, *atlas, rowVerts[static_cast<size_t>(r)]);
            }
        }
    }
    const double dirtyUsTotal = std::chrono::duration<double, std::micro>(
        std::chrono::steady_clock::now() - dt0).count();

    constexpr int kFullIters = 100;
    const auto ft0 = std::chrono::steady_clock::now();
    for (int i = 0; i < kFullIters; ++i) {
        for (int r = 0; r < kRows; ++r) {
            buildRowQuads(snap, r, *atlas, rowVerts[static_cast<size_t>(r)]);
        }
    }
    const double fullUsTotal = std::chrono::duration<double, std::micro>(
        std::chrono::steady_clock::now() - ft0).count();

    DirtySyncResult res;
    res.dirtyRowUs = dirtyUsTotal / kDirtyIters;
    res.dirtyRowFps = res.dirtyRowUs > 0.0 ? 1000000.0 / res.dirtyRowUs : 0.0;
    res.fullScreenUs = fullUsTotal / kFullIters;
    res.fullScreenFps = res.fullScreenUs > 0.0 ? 1000000.0 / res.fullScreenUs : 0.0;
    res.avgDirtyRowsPerTick = dirtyRowTotal / kDirtyIters;
    return res;
}

struct LatencyResult {
    double p50Us = 0.0;
    double p99Us = 0.0;
};

LatencyResult measureKeystrokeLatency()
{
    TerminalBuffer buf(120, 40);
    TermRenderSnapshot snap;
    buf.consumeRenderSnapshot(snap);

    constexpr int kSamples = 2000;
    std::vector<double> samples;
    samples.reserve(kSamples);

    for (int i = 0; i < kSamples; ++i) {
        const char ch = static_cast<char>('a' + (i % 26));
        char seq[16];
        const int n = std::snprintf(seq, sizeof(seq), "\x1b[1;%dH%c", (i % 100) + 1, ch);
        const auto t0 = std::chrono::steady_clock::now();
        buf.feed(seq, static_cast<size_t>(n));
        buf.consumeRenderSnapshot(snap);
        const double us = std::chrono::duration<double, std::micro>(
            std::chrono::steady_clock::now() - t0).count();
        samples.push_back(us);
    }

    std::sort(samples.begin(), samples.end());
    LatencyResult res;
    res.p50Us = samples[kSamples / 2];
    res.p99Us = samples[static_cast<size_t>(std::min(kSamples - 1, (kSamples * 99) / 100))];
    return res;
}

class WakeupCounter final : public QObject {
public:
    bool eventFilter(QObject *, QEvent *ev) override
    {
        if (ev && ev->type() == QEvent::Timer) {
            ++timerEvents;
        }
        return false;
    }
    int timerEvents = 0;
};

struct IdleResult {
    int wakeups2s = 0;
    double cpuMs2s = 0.0;
};

IdleResult measureIdleWakeups(QCoreApplication &app)
{
    WakeupCounter counter;
    app.installEventFilter(&counter);

    QEventLoop loop;
    QTimer doneTimer;
    doneTimer.setSingleShot(true);
    doneTimer.setInterval(2000);
    QObject::connect(&doneTimer, &QTimer::timeout, &loop, &QEventLoop::quit);

    const double cpuBefore = sampleProcessCpuMs();
    doneTimer.start();
    loop.exec();
    const double cpuAfter = sampleProcessCpuMs();

    app.removeEventFilter(&counter);

    // Subtract the single 2s completion timer that terminated this measurement loop.
    IdleResult res;
    res.wakeups2s = std::max(0, counter.timerEvents - 1);
    res.cpuMs2s = std::max(0.0, cpuAfter - cpuBefore);
    return res;
}

} // namespace

int main(int argc, char *argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);

    const MemorySample idleMem = sampleProcessMemory();
    const double ringMbS = measureRingBufferMbPerSec();
    const AtlasBenchResult atlasRes = measureSharedGlyphAtlas();
    const DirtySyncResult dirtyRes = measureDirtyRowSync();
    const LatencyResult latRes = measureKeystrokeLatency();
    const castor::bench::SerializationBenchReport serRes = castor::bench::runSerializationBench();
    const IdleResult idleRes = measureIdleWakeups(app);

    const std::size_t serErrors = serRes.jsonValueDom.errorCount
        + serRes.glazeReflected.errorCount
        + serRes.protobufHeap.errorCount
        + serRes.protobufArena.errorCount;
    if (!serRes.checksumMatched || serErrors != 0) {
        std::fprintf(stderr,
                     "FAIL castor_bench: serialization verification failed (checksumMatched=%d, errors=%zu)\n",
                     serRes.checksumMatched ? 1 : 0,
                     serErrors);
        return 1;
    }

    const double glazeVsJsonValueSpeedup = serRes.jsonValueDom.medianRecordsPerSec > 0.0
        ? serRes.glazeReflected.medianRecordsPerSec / serRes.jsonValueDom.medianRecordsPerSec
        : 0.0;
    const double protoArenaVsJsonValueSpeedup = serRes.jsonValueDom.medianRecordsPerSec > 0.0
        ? serRes.protobufArena.medianRecordsPerSec / serRes.jsonValueDom.medianRecordsPerSec
        : 0.0;

    std::fprintf(stdout,
        "\n=== Castor Native Benchmark ===\n"
        "Metric                          Value\n"
        "------------------------------  -------------------------\n"
        "idle_rss_mb                     %.2f MB (private %.2f MB)\n"
        "ring_buffer_throughput_mb_s     %.1f MB/s\n"
        "shared_atlas_10_terms_kb        %.1f KB (%zu atlas, %zu page, %zu glyphs)\n"
        "unshared_atlas_10_terms_kb      %.1f KB (10 x 512x512 RGBA8888)\n"
        "shared_atlas_after_release      %zu atlas, %.1f KB\n"
        "dirty_row_sync_us               %.2f us (%.0f sim FPS, avg %zu dirty row)\n"
        "full_screen_sync_us             %.2f us (%.0f sim FPS, 120x40)\n"
        "keystroke_to_buffer_us_p50      %.2f us\n"
        "keystroke_to_buffer_us_p99      %.2f us\n"
        "idle_wakeups_2s                 %d (cpu %.2f ms)\n"
        "\n=== Serialization & Arena Benchmark (%d runs x %d batches x %d records) ===\n"
        "Codec               Median krec/s [min..max]        Wire MB/s   Allocs/batch (per rec)   Alloc KB/batch\n"
        "------------------  ------------------------------  ----------  -----------------------  --------------\n"
        "jsonvalue_dom       %7.1f [%7.1f..%7.1f]          %7.1f     %6zu (%6.2f)          %8.2f\n"
        "glaze_reflected     %7.1f [%7.1f..%7.1f] (%4.2fx)  %7.1f     %6zu (%6.2f)          %8.2f\n"
        "protobuf_lite_heap  %7.1f [%7.1f..%7.1f]          %7.1f     %6zu (%6.2f)          %8.2f\n"
        "protobuf_lite_arena %7.1f [%7.1f..%7.1f] (%4.2fx)  %7.1f     %6zu (%6.2f)          %8.2f\n\n",
        idleMem.rssMb, idleMem.privateUsageMb,
        ringMbS,
        atlasRes.shared10TermsKb, atlasRes.sharedAtlasCount, atlasRes.sharedPages, atlasRes.sharedGlyphs,
        atlasRes.unshared10TermsKb,
        atlasRes.afterReleaseCount, atlasRes.afterReleaseKb,
        dirtyRes.dirtyRowUs, dirtyRes.dirtyRowFps, dirtyRes.avgDirtyRowsPerTick,
        dirtyRes.fullScreenUs, dirtyRes.fullScreenFps,
        latRes.p50Us,
        latRes.p99Us,
        idleRes.wakeups2s, idleRes.cpuMs2s,
        serRes.sampleCount, serRes.batchesPerSample, serRes.recordsPerBatch,
        serRes.jsonValueDom.medianRecordsPerSec / 1000.0,
        serRes.jsonValueDom.minRecordsPerSec / 1000.0,
        serRes.jsonValueDom.maxRecordsPerSec / 1000.0,
        serRes.jsonValueDom.medianMbPerSec,
        serRes.jsonValueDom.allocsPerBatch,
        serRes.jsonValueDom.allocsPerRecord,
        static_cast<double>(serRes.jsonValueDom.allocBytesPerBatch) / 1024.0,
        serRes.glazeReflected.medianRecordsPerSec / 1000.0,
        serRes.glazeReflected.minRecordsPerSec / 1000.0,
        serRes.glazeReflected.maxRecordsPerSec / 1000.0,
        glazeVsJsonValueSpeedup,
        serRes.glazeReflected.medianMbPerSec,
        serRes.glazeReflected.allocsPerBatch,
        serRes.glazeReflected.allocsPerRecord,
        static_cast<double>(serRes.glazeReflected.allocBytesPerBatch) / 1024.0,
        serRes.protobufHeap.medianRecordsPerSec / 1000.0,
        serRes.protobufHeap.minRecordsPerSec / 1000.0,
        serRes.protobufHeap.maxRecordsPerSec / 1000.0,
        serRes.protobufHeap.medianMbPerSec,
        serRes.protobufHeap.allocsPerBatch,
        serRes.protobufHeap.allocsPerRecord,
        static_cast<double>(serRes.protobufHeap.allocBytesPerBatch) / 1024.0,
        serRes.protobufArena.medianRecordsPerSec / 1000.0,
        serRes.protobufArena.minRecordsPerSec / 1000.0,
        serRes.protobufArena.maxRecordsPerSec / 1000.0,
        protoArenaVsJsonValueSpeedup,
        serRes.protobufArena.medianMbPerSec,
        serRes.protobufArena.allocsPerBatch,
        serRes.protobufArena.allocsPerRecord,
        static_cast<double>(serRes.protobufArena.allocBytesPerBatch) / 1024.0);

    std::fprintf(stdout,
        "{\n"
        "  \"idle_rss_mb\": %.2f,\n"
        "  \"idle_private_mb\": %.2f,\n"
        "  \"ring_buffer_throughput_mb_s\": %.1f,\n"
        "  \"shared_atlas_10_terms_kb\": %.1f,\n"
        "  \"unshared_atlas_10_terms_kb\": %.1f,\n"
        "  \"shared_atlas_after_release_count\": %zu,\n"
        "  \"dirty_row_sync_us\": %.2f,\n"
        "  \"dirty_row_simulated_fps\": %.0f,\n"
        "  \"full_screen_sync_us\": %.2f,\n"
        "  \"full_screen_simulated_fps\": %.0f,\n"
        "  \"keystroke_to_buffer_us_p50\": %.2f,\n"
        "  \"keystroke_to_buffer_us_p99\": %.2f,\n"
        "  \"idle_wakeups_2s\": %d,\n"
        "  \"idle_cpu_ms_2s\": %.2f,\n"
        "  \"serialization_bench\": {\n"
        "    \"samples\": %d,\n"
        "    \"batches_per_sample\": %d,\n"
        "    \"records_per_batch\": %d,\n"
        "    \"checksum_matched\": true,\n"
        "    \"error_count\": %zu,\n"
        "    \"glaze_vs_jsonvalue_speedup\": %.2f,\n"
        "    \"protobuf_arena_vs_jsonvalue_speedup\": %.2f,\n"
        "    \"jsonvalue_dom\": {\"median_krec_s\": %.1f, \"median_mb_s\": %.1f, \"allocs_per_batch\": %zu, \"alloc_bytes_per_batch\": %zu},\n"
        "    \"glaze_reflected\": {\"median_krec_s\": %.1f, \"median_mb_s\": %.1f, \"allocs_per_batch\": %zu, \"alloc_bytes_per_batch\": %zu},\n"
        "    \"protobuf_lite_heap\": {\"median_krec_s\": %.1f, \"median_mb_s\": %.1f, \"allocs_per_batch\": %zu, \"alloc_bytes_per_batch\": %zu},\n"
        "    \"protobuf_lite_arena\": {\"median_krec_s\": %.1f, \"median_mb_s\": %.1f, \"allocs_per_batch\": %zu, \"alloc_bytes_per_batch\": %zu}\n"
        "  }\n"
        "}\n",
        idleMem.rssMb,
        idleMem.privateUsageMb,
        ringMbS,
        atlasRes.shared10TermsKb,
        atlasRes.unshared10TermsKb,
        atlasRes.afterReleaseCount,
        dirtyRes.dirtyRowUs,
        dirtyRes.dirtyRowFps,
        dirtyRes.fullScreenUs,
        dirtyRes.fullScreenFps,
        latRes.p50Us,
        latRes.p99Us,
        idleRes.wakeups2s,
        idleRes.cpuMs2s,
        serRes.sampleCount,
        serRes.batchesPerSample,
        serRes.recordsPerBatch,
        serErrors,
        glazeVsJsonValueSpeedup,
        protoArenaVsJsonValueSpeedup,
        serRes.jsonValueDom.medianRecordsPerSec / 1000.0,
        serRes.jsonValueDom.medianMbPerSec,
        serRes.jsonValueDom.allocsPerBatch,
        serRes.jsonValueDom.allocBytesPerBatch,
        serRes.glazeReflected.medianRecordsPerSec / 1000.0,
        serRes.glazeReflected.medianMbPerSec,
        serRes.glazeReflected.allocsPerBatch,
        serRes.glazeReflected.allocBytesPerBatch,
        serRes.protobufHeap.medianRecordsPerSec / 1000.0,
        serRes.protobufHeap.medianMbPerSec,
        serRes.protobufHeap.allocsPerBatch,
        serRes.protobufHeap.allocBytesPerBatch,
        serRes.protobufArena.medianRecordsPerSec / 1000.0,
        serRes.protobufArena.medianMbPerSec,
        serRes.protobufArena.allocsPerBatch,
        serRes.protobufArena.allocBytesPerBatch);

    return 0;
}
