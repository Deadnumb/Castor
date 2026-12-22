#include "serialization_bench.h"

#include "castor/v1/git.pb.h"
#include "castor/v1/session.pb.h"
#include "core/contracts/arena_pool.h"
#include "core/git/libgit2_service.h"
#include "core/json/json_value.h"
#include "core/json/runtime_docs.h"
#include "core/json/storage_docs.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <new>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <malloc.h>
#endif

namespace {

thread_local bool tl_countAllocs = false;
thread_local std::size_t tl_allocCount = 0;
thread_local std::size_t tl_allocBytes = 0;

void *rawDefaultAlloc(std::size_t size) noexcept
{
    const std::size_t safeSize = size > 0 ? size : 1;
    if (tl_countAllocs) {
        ++tl_allocCount;
        tl_allocBytes += safeSize;
    }
    return std::malloc(safeSize);
}

void rawDefaultFree(void *ptr) noexcept
{
    std::free(ptr);
}

void *rawAlignedAlloc(std::size_t size, std::size_t alignment) noexcept
{
    const std::size_t safeSize = size > 0 ? size : 1;
    const std::size_t safeAlign = alignment >= sizeof(void *) ? alignment : sizeof(void *);
    if (tl_countAllocs) {
        ++tl_allocCount;
        tl_allocBytes += safeSize;
    }
#ifdef _WIN32
    return _aligned_malloc(safeSize, safeAlign);
#else
    void *ptr = nullptr;
    if (posix_memalign(&ptr, safeAlign, safeSize) != 0) {
        return nullptr;
    }
    return ptr;
#endif
}

void rawAlignedFree(void *ptr) noexcept
{
    if (!ptr) {
        return;
    }
#ifdef _WIN32
    _aligned_free(ptr);
#else
    std::free(ptr);
#endif
}

struct AllocProbeScope {
    AllocProbeScope() noexcept
    {
        tl_allocCount = 0;
        tl_allocBytes = 0;
        tl_countAllocs = true;
    }
    ~AllocProbeScope() noexcept { tl_countAllocs = false; }
};

} // namespace

void *operator new(std::size_t size)
{
    if (void *p = rawDefaultAlloc(size)) {
        return p;
    }
    throw std::bad_alloc();
}

void *operator new[](std::size_t size)
{
    return ::operator new(size);
}

void *operator new(std::size_t size, const std::nothrow_t &) noexcept
{
    return rawDefaultAlloc(size);
}

void *operator new[](std::size_t size, const std::nothrow_t &tag) noexcept
{
    return ::operator new(size, tag);
}

void *operator new(std::size_t size, std::align_val_t al)
{
    if (void *p = rawAlignedAlloc(size, static_cast<std::size_t>(al))) {
        return p;
    }
    throw std::bad_alloc();
}

void *operator new[](std::size_t size, std::align_val_t al)
{
    return ::operator new(size, al);
}

void *operator new(std::size_t size, std::align_val_t al, const std::nothrow_t &) noexcept
{
    return rawAlignedAlloc(size, static_cast<std::size_t>(al));
}

void *operator new[](std::size_t size, std::align_val_t al, const std::nothrow_t &tag) noexcept
{
    return ::operator new(size, al, tag);
}

void operator delete(void *ptr) noexcept { rawDefaultFree(ptr); }
void operator delete[](void *ptr) noexcept { rawDefaultFree(ptr); }
void operator delete(void *ptr, std::size_t) noexcept { rawDefaultFree(ptr); }
void operator delete[](void *ptr, std::size_t) noexcept { rawDefaultFree(ptr); }
void operator delete(void *ptr, const std::nothrow_t &) noexcept { rawDefaultFree(ptr); }
void operator delete[](void *ptr, const std::nothrow_t &) noexcept { rawDefaultFree(ptr); }
void operator delete(void *ptr, std::align_val_t) noexcept { rawAlignedFree(ptr); }
void operator delete[](void *ptr, std::align_val_t) noexcept { rawAlignedFree(ptr); }
void operator delete(void *ptr, std::size_t, std::align_val_t) noexcept { rawAlignedFree(ptr); }
void operator delete[](void *ptr, std::size_t, std::align_val_t) noexcept { rawAlignedFree(ptr); }
void operator delete(void *ptr, std::align_val_t, const std::nothrow_t &) noexcept { rawAlignedFree(ptr); }
void operator delete[](void *ptr, std::align_val_t, const std::nothrow_t &) noexcept { rawAlignedFree(ptr); }

namespace castor::bench {

namespace {

constexpr int kCommitsPerBatch = 32;
constexpr int kEventsPerBatch = 32;
constexpr int kRecordsPerBatch = kCommitsPerBatch + kEventsPerBatch;
constexpr int kBatchesPerSample = 250;
constexpr int kSamples = 7;

inline std::uint64_t mixStr(std::uint64_t h, std::string_view sv) noexcept
{
    h ^= static_cast<std::uint64_t>(sv.size()) * 0x9E3779B97F4A7C15ULL;
    if (!sv.empty()) {
        h = (h ^ static_cast<unsigned char>(sv.front())) * 0x100000001B3ULL;
        h = (h ^ static_cast<unsigned char>(sv.back())) * 0x100000001B3ULL;
        h = (h ^ static_cast<unsigned char>(sv[sv.size() / 2])) * 0x100000001B3ULL;
    }
    return h;
}

inline std::uint64_t mixInt(std::uint64_t h, std::int64_t v) noexcept
{
    return (h ^ static_cast<std::uint64_t>(v)) * 0x100000001B3ULL;
}

struct CanonicalEvent {
    std::string sessionId;
    std::int64_t seq = 0;
    std::string ts;
    std::string kind;
    std::string text;
    std::int64_t timestampMs = 0;
};

struct Dataset {
    std::vector<castor::core::GitCommitInfo> coreCommits;
    std::vector<castor::json::GitCommitInfoDoc> glazeCommits;
    std::vector<CanonicalEvent> rawEvents;
    std::vector<castor::json::SessionEventDoc> glazeEvents;
};

Dataset buildDataset()
{
    Dataset ds;
    ds.coreCommits.reserve(kCommitsPerBatch);
    ds.glazeCommits.reserve(kCommitsPerBatch);
    ds.rawEvents.reserve(kEventsPerBatch);
    ds.glazeEvents.reserve(kEventsPerBatch);

    for (int i = 0; i < kCommitsPerBatch; ++i) {
        const std::string hexSuffix = std::to_string(100000 + i);
        castor::core::GitCommitInfo c;
        c.oid = "a1b2c3d4e5f60718293a4b5c6d7e8f9012" + hexSuffix;
        c.shortOid = c.oid.substr(0, 8);
        c.author = "Castor Runtime Maintainer #" + std::to_string(i);
        c.email = "maintainer." + std::to_string(i) + "@castor-bench.local";
        c.timestamp = 1766210000LL + i * 60LL;
        c.summary = "refactor(runtime): streamline zero-copy frame dispatch and arena reuse #" + std::to_string(i);
        c.parents.push_back("00112233445566778899aabbccddeeff00" + hexSuffix);
        if ((i % 3) == 0) {
            c.parents.push_back("ffeeddccbbaa9988776655443322110099" + hexSuffix);
        }

        castor::json::GitCommitInfoDoc gd;
        gd.oid = c.oid;
        gd.shortOid = c.shortOid;
        gd.author = c.author;
        gd.email = c.email;
        gd.timestamp = c.timestamp;
        gd.summary = c.summary;
        gd.parents = c.parents;

        ds.coreCommits.push_back(std::move(c));
        ds.glazeCommits.push_back(std::move(gd));
    }

    for (int i = 0; i < kEventsPerBatch; ++i) {
        CanonicalEvent ev;
        ev.sessionId = "sess_benchmark_control_plane_" + std::to_string(i % 4);
        ev.seq = i + 1;
        ev.ts = "2026-12-20T06:00:00.125Z";
        ev.kind = (i % 2 == 0) ? "turn.assistant.completed" : "tool.completed";
        ev.text = "Completed compile-time reflected struct round-trip verification step " + std::to_string(i)
                  + " without intermediate dynamic DOM allocation.";
        ev.timestampMs = 1766210400000LL + i * 25LL;

        castor::json::SessionEventDoc doc;
        doc.version = 1;
        doc.sessionId = ev.sessionId;
        doc.seq = ev.seq;
        doc.ts = ev.ts;
        doc.kind = ev.kind;
        doc.text = ev.text;
        doc.durationMs = ev.timestampMs;

        ds.rawEvents.push_back(std::move(ev));
        ds.glazeEvents.push_back(std::move(doc));
    }
    return ds;
}

bool runJsonValueBatch(const Dataset &ds,
                       std::string &commitsWire,
                       std::string &eventsWire,
                       std::uint64_t &checksumOut)
{
    using castor::json::JsonValue;

    JsonValue commitsJson = JsonValue::array();
    for (const auto &c : ds.coreCommits) {
        JsonValue parents = JsonValue::array();
        for (const auto &p : c.parents) {
            parents.append(p);
        }
        commitsJson.append(JsonValue::object({
            {"oid", c.oid},
            {"shortOid", c.shortOid},
            {"author", c.author},
            {"email", c.email},
            {"timestamp", c.timestamp},
            {"summary", c.summary},
            {"parents", std::move(parents)},
        }));
    }
    commitsWire = castor::json::dumpJson(commitsJson);

    JsonValue eventsJson = JsonValue::array();
    for (const auto &e : ds.rawEvents) {
        eventsJson.append(JsonValue::object({
            {"version", 1},
            {"sessionId", e.sessionId},
            {"seq", e.seq},
            {"ts", e.ts},
            {"kind", e.kind},
            {"text", e.text},
            {"durationMs", e.timestampMs},
        }));
    }
    eventsWire = castor::json::dumpJson(eventsJson);

    const castor::json::JsonParseResult parsedCommits = castor::json::parseJson(commitsWire);
    const castor::json::JsonParseResult parsedEvents = castor::json::parseJson(eventsWire);
    if (!parsedCommits.ok || !parsedCommits.value.isArray() || parsedCommits.value.size() != kCommitsPerBatch
        || !parsedEvents.ok || !parsedEvents.value.isArray() || parsedEvents.value.size() != kEventsPerBatch) {
        return false;
    }

    std::uint64_t h = 0xCBF29CE484222325ULL;
    for (const auto &item : parsedCommits.value.asArray()) {
        h = mixStr(h, item["oid"].stringView());
        h = mixStr(h, item["shortOid"].stringView());
        h = mixStr(h, item["author"].stringView());
        h = mixStr(h, item["email"].stringView());
        h = mixInt(h, item["timestamp"].asInt64());
        h = mixStr(h, item["summary"].stringView());
        for (const auto &p : item["parents"].asArray()) {
            h = mixStr(h, p.stringView());
        }
    }
    for (const auto &ev : parsedEvents.value.asArray()) {
        h = mixStr(h, ev["sessionId"].stringView());
        h = mixInt(h, ev["seq"].asInt64());
        h = mixStr(h, ev["kind"].stringView());
        h = mixStr(h, ev["text"].stringView());
        h = mixInt(h, ev["durationMs"].asInt64());
    }
    checksumOut = h;
    return true;
}

bool runGlazeBatch(const Dataset &ds,
                   std::string &commitsWire,
                   std::string &eventsWire,
                   std::vector<castor::json::GitCommitInfoDoc> &decodedCommits,
                   std::vector<castor::json::SessionEventDoc> &decodedEvents,
                   std::uint64_t &checksumOut)
{
    if (!castor::json::encodeGitCommitListTo(ds.glazeCommits, commitsWire)) {
        return false;
    }
    if (!castor::json::encodeSessionEventListTo(ds.glazeEvents, eventsWire)) {
        return false;
    }
    if (!castor::json::decodeGitCommitListInto(commitsWire, decodedCommits)
        || decodedCommits.size() != kCommitsPerBatch) {
        return false;
    }
    if (!castor::json::decodeSessionEventListInto(eventsWire, decodedEvents)
        || decodedEvents.size() != kEventsPerBatch) {
        return false;
    }

    std::uint64_t h = 0xCBF29CE484222325ULL;
    for (const auto &c : decodedCommits) {
        h = mixStr(h, c.oid);
        h = mixStr(h, c.shortOid);
        h = mixStr(h, c.author);
        h = mixStr(h, c.email);
        h = mixInt(h, c.timestamp);
        h = mixStr(h, c.summary);
        for (const auto &p : c.parents) {
            h = mixStr(h, p);
        }
    }
    for (const auto &ev : decodedEvents) {
        h = mixStr(h, ev.sessionId);
        h = mixInt(h, ev.seq);
        h = mixStr(h, ev.kind);
        h = mixStr(h, ev.text.value_or(std::string{}));
        h = mixInt(h, ev.durationMs.value_or(0));
    }
    checksumOut = h;
    return true;
}

void populateProtoMessages(const Dataset &ds,
                           castor::v1::GitLogResponse &gitOut,
                           castor::v1::SessionReadResponse &sessOut)
{
    for (const auto &c : ds.coreCommits) {
        auto * dst = gitOut.add_commits();
        dst->set_oid(c.oid);
        dst->set_short_oid(c.shortOid);
        dst->set_author(c.author);
        dst->set_email(c.email);
        dst->set_timestamp(c.timestamp);
        dst->set_summary(c.summary);
        for (const auto &p : c.parents) {
            dst->add_parents(p);
        }
    }
    for (const auto &e : ds.rawEvents) {
        auto *ev = sessOut.add_events();
        ev->set_session_id(e.sessionId);
        ev->set_seq(static_cast<std::uint64_t>(e.seq));
        ev->set_type(e.kind);
        ev->set_payload_json(e.text);
        ev->set_timestamp_ms(e.timestampMs);
    }
}

std::uint64_t checksumProtoMessages(const castor::v1::GitLogResponse &gitIn,
                                    const castor::v1::SessionReadResponse &sessIn)
{
    std::uint64_t h = 0xCBF29CE484222325ULL;
    for (int i = 0; i < gitIn.commits_size(); ++i) {
        const auto &c = gitIn.commits(i);
        h = mixStr(h, c.oid());
        h = mixStr(h, c.short_oid());
        h = mixStr(h, c.author());
        h = mixStr(h, c.email());
        h = mixInt(h, c.timestamp());
        h = mixStr(h, c.summary());
        for (int j = 0; j < c.parents_size(); ++j) {
            h = mixStr(h, c.parents(j));
        }
    }
    for (int i = 0; i < sessIn.events_size(); ++i) {
        const auto &ev = sessIn.events(i);
        h = mixStr(h, ev.session_id());
        h = mixInt(h, static_cast<std::int64_t>(ev.seq()));
        h = mixStr(h, ev.type());
        h = mixStr(h, ev.payload_json());
        h = mixInt(h, ev.timestamp_ms());
    }
    return h;
}

bool runProtobufHeapBatch(const Dataset &ds,
                          std::string &commitsWire,
                          std::string &eventsWire,
                          std::uint64_t &checksumOut)
{
    castor::v1::GitLogResponse gitReq;
    castor::v1::SessionReadResponse sessReq;
    populateProtoMessages(ds, gitReq, sessReq);
    if (!gitReq.SerializeToString(&commitsWire) || !sessReq.SerializeToString(&eventsWire)) {
        return false;
    }

    castor::v1::GitLogResponse gitDecoded;
    castor::v1::SessionReadResponse sessDecoded;
    if (!gitDecoded.ParseFromArray(commitsWire.data(), static_cast<int>(commitsWire.size()))
        || gitDecoded.commits_size() != kCommitsPerBatch) {
        return false;
    }
    if (!sessDecoded.ParseFromArray(eventsWire.data(), static_cast<int>(eventsWire.size()))
        || sessDecoded.events_size() != kEventsPerBatch) {
        return false;
    }
    checksumOut = checksumProtoMessages(gitDecoded, sessDecoded);
    return true;
}

bool runProtobufArenaBatch(const Dataset &ds,
                           castor::contracts::ArenaBuffer &arenaBuf,
                           std::string &commitsWire,
                           std::string &eventsWire,
                           std::uint64_t &checksumOut)
{
    castor::contracts::ScopedArena scope(arenaBuf);
    auto *gitReq = scope.create<castor::v1::GitLogResponse>();
    auto *sessReq = scope.create<castor::v1::SessionReadResponse>();
    populateProtoMessages(ds, *gitReq, *sessReq);
    if (!gitReq->SerializeToString(&commitsWire) || !sessReq->SerializeToString(&eventsWire)) {
        return false;
    }

    auto *gitDecoded = scope.create<castor::v1::GitLogResponse>();
    auto *sessDecoded = scope.create<castor::v1::SessionReadResponse>();
    if (!gitDecoded->ParseFromArray(commitsWire.data(), static_cast<int>(commitsWire.size()))
        || gitDecoded->commits_size() != kCommitsPerBatch) {
        return false;
    }
    if (!sessDecoded->ParseFromArray(eventsWire.data(), static_cast<int>(eventsWire.size()))
        || sessDecoded->events_size() != kEventsPerBatch) {
        return false;
    }
    checksumOut = checksumProtoMessages(*gitDecoded, *sessDecoded);
    return true;
}

void finalizeMetrics(CodecMetrics &m, std::vector<double> &batchUsSamples)
{
    if (batchUsSamples.empty()) {
        return;
    }
    std::sort(batchUsSamples.begin(), batchUsSamples.end());
    m.medianBatchUs = batchUsSamples[batchUsSamples.size() / 2];
    const double fastestUs = batchUsSamples.front();
    const double slowestUs = batchUsSamples.back();
    m.medianRecordsPerSec = m.medianBatchUs > 0.0 ? (kRecordsPerBatch * 1e6) / m.medianBatchUs : 0.0;
    m.maxRecordsPerSec = fastestUs > 0.0 ? (kRecordsPerBatch * 1e6) / fastestUs : 0.0;
    m.minRecordsPerSec = slowestUs > 0.0 ? (kRecordsPerBatch * 1e6) / slowestUs : 0.0;
    const double bytesPerSec = m.medianBatchUs > 0.0
        ? (static_cast<double>(m.wireBytesPerBatch) * 1e6) / m.medianBatchUs
        : 0.0;
    m.medianMbPerSec = bytesPerSec / (1024.0 * 1024.0);
    m.allocsPerRecord = static_cast<double>(m.allocsPerBatch) / static_cast<double>(kRecordsPerBatch);
}

} // namespace

SerializationBenchReport runSerializationBench()
{
    const Dataset ds = buildDataset();
    SerializationBenchReport rep;
    rep.sampleCount = kSamples;
    rep.batchesPerSample = kBatchesPerSample;
    rep.recordsPerBatch = kRecordsPerBatch;

    std::string jvCommitsWire, jvEventsWire;
    std::string glzCommitsWire, glzEventsWire;
    std::string pbHeapCommitsWire, pbHeapEventsWire;
    std::string pbArenaCommitsWire, pbArenaEventsWire;
    std::vector<castor::json::GitCommitInfoDoc> glzDecodedCommits;
    std::vector<castor::json::SessionEventDoc> glzDecodedEvents;
    castor::contracts::ArenaBuffer arenaBuf(128u * 1024u);

    // Warm reusable wire and arena capacities before measuring steady-state allocations and timings.
    std::uint64_t warmCheck = 0;
    for (int w = 0; w < 2; ++w) {
        runJsonValueBatch(ds, jvCommitsWire, jvEventsWire, warmCheck);
        runGlazeBatch(ds, glzCommitsWire, glzEventsWire, glzDecodedCommits, glzDecodedEvents, warmCheck);
        runProtobufHeapBatch(ds, pbHeapCommitsWire, pbHeapEventsWire, warmCheck);
        runProtobufArenaBatch(ds, arenaBuf, pbArenaCommitsWire, pbArenaEventsWire, warmCheck);
    }

    rep.jsonValueDom.wireBytesPerBatch = jvCommitsWire.size() + jvEventsWire.size();
    rep.glazeReflected.wireBytesPerBatch = glzCommitsWire.size() + glzEventsWire.size();
    rep.protobufHeap.wireBytesPerBatch = pbHeapCommitsWire.size() + pbHeapEventsWire.size();
    rep.protobufArena.wireBytesPerBatch = pbArenaCommitsWire.size() + pbArenaEventsWire.size();

    // Dedicated untimed single-batch allocation probes so counter instrumentation does not skew timings.
    {
        AllocProbeScope probe;
        if (!runJsonValueBatch(ds, jvCommitsWire, jvEventsWire, rep.jsonValueDom.checksum)) {
            ++rep.jsonValueDom.errorCount;
        }
        rep.jsonValueDom.allocsPerBatch = tl_allocCount;
        rep.jsonValueDom.allocBytesPerBatch = tl_allocBytes;
    }
    {
        AllocProbeScope probe;
        if (!runGlazeBatch(ds, glzCommitsWire, glzEventsWire, glzDecodedCommits, glzDecodedEvents,
                           rep.glazeReflected.checksum)) {
            ++rep.glazeReflected.errorCount;
        }
        rep.glazeReflected.allocsPerBatch = tl_allocCount;
        rep.glazeReflected.allocBytesPerBatch = tl_allocBytes;
    }
    {
        AllocProbeScope probe;
        if (!runProtobufHeapBatch(ds, pbHeapCommitsWire, pbHeapEventsWire, rep.protobufHeap.checksum)) {
            ++rep.protobufHeap.errorCount;
        }
        rep.protobufHeap.allocsPerBatch = tl_allocCount;
        rep.protobufHeap.allocBytesPerBatch = tl_allocBytes;
    }
    {
        AllocProbeScope probe;
        if (!runProtobufArenaBatch(ds, arenaBuf, pbArenaCommitsWire, pbArenaEventsWire,
                                   rep.protobufArena.checksum)) {
            ++rep.protobufArena.errorCount;
        }
        rep.protobufArena.allocsPerBatch = tl_allocCount;
        rep.protobufArena.allocBytesPerBatch = tl_allocBytes;
    }

    std::vector<double> jvSamples, glzSamples, pbHeapSamples, pbArenaSamples;
    jvSamples.reserve(kSamples);
    glzSamples.reserve(kSamples);
    pbHeapSamples.reserve(kSamples);
    pbArenaSamples.reserve(kSamples);

    // Interleave all four implementations across kSamples rounds so thermal/OS jitter affects all equally.
    for (int s = 0; s < kSamples; ++s) {
        {
            std::uint64_t acc = 0;
            const auto t0 = std::chrono::steady_clock::now();
            for (int b = 0; b < kBatchesPerSample; ++b) {
                std::uint64_t h = 0;
                if (!runJsonValueBatch(ds, jvCommitsWire, jvEventsWire, h)) {
                    ++rep.jsonValueDom.errorCount;
                }
                acc = acc * 1315423911ULL + h;
            }
            const double us = std::chrono::duration<double, std::micro>(
                std::chrono::steady_clock::now() - t0).count();
            if (acc == 0) ++rep.jsonValueDom.errorCount;
            jvSamples.push_back(us / kBatchesPerSample);
        }
        {
            std::uint64_t acc = 0;
            const auto t0 = std::chrono::steady_clock::now();
            for (int b = 0; b < kBatchesPerSample; ++b) {
                std::uint64_t h = 0;
                if (!runGlazeBatch(ds, glzCommitsWire, glzEventsWire,
                                   glzDecodedCommits, glzDecodedEvents, h)) {
                    ++rep.glazeReflected.errorCount;
                }
                acc = acc * 1315423911ULL + h;
            }
            const double us = std::chrono::duration<double, std::micro>(
                std::chrono::steady_clock::now() - t0).count();
            if (acc == 0) ++rep.glazeReflected.errorCount;
            glzSamples.push_back(us / kBatchesPerSample);
        }
        {
            std::uint64_t acc = 0;
            const auto t0 = std::chrono::steady_clock::now();
            for (int b = 0; b < kBatchesPerSample; ++b) {
                std::uint64_t h = 0;
                if (!runProtobufHeapBatch(ds, pbHeapCommitsWire, pbHeapEventsWire, h)) {
                    ++rep.protobufHeap.errorCount;
                }
                acc = acc * 1315423911ULL + h;
            }
            const double us = std::chrono::duration<double, std::micro>(
                std::chrono::steady_clock::now() - t0).count();
            if (acc == 0) ++rep.protobufHeap.errorCount;
            pbHeapSamples.push_back(us / kBatchesPerSample);
        }
        {
            std::uint64_t acc = 0;
            const auto t0 = std::chrono::steady_clock::now();
            for (int b = 0; b < kBatchesPerSample; ++b) {
                std::uint64_t h = 0;
                if (!runProtobufArenaBatch(ds, arenaBuf, pbArenaCommitsWire, pbArenaEventsWire, h)) {
                    ++rep.protobufArena.errorCount;
                }
                acc = acc * 1315423911ULL + h;
            }
            const double us = std::chrono::duration<double, std::micro>(
                std::chrono::steady_clock::now() - t0).count();
            if (acc == 0) ++rep.protobufArena.errorCount;
            pbArenaSamples.push_back(us / kBatchesPerSample);
        }
    }

    finalizeMetrics(rep.jsonValueDom, jvSamples);
    finalizeMetrics(rep.glazeReflected, glzSamples);
    finalizeMetrics(rep.protobufHeap, pbHeapSamples);
    finalizeMetrics(rep.protobufArena, pbArenaSamples);

    rep.checksumMatched = (rep.jsonValueDom.checksum != 0)
        && (rep.jsonValueDom.checksum == rep.glazeReflected.checksum)
        && (rep.jsonValueDom.checksum == rep.protobufHeap.checksum)
        && (rep.jsonValueDom.checksum == rep.protobufArena.checksum);
    return rep;
}

} // namespace castor::bench
