#include "core/json/json_value.h"
#include "core/protocol/protocol_v2.h"
#include "core/ring_buffer.h"

#include <asio.hpp>
#include <git2.h>
#include <tree_sitter/api.h>

#include <cstdio>
#include <cstdlib>
#include <string>

int runContractsArenaTests();
int runCodexDriverTests();
int runClaudeDriverTests();
int runOrchestrationTests();
int runViewerTreeSitterTests();
int runGlazeStorageTests();
int runGitGraphTests();
int runTranscriptSelectionTests();
void runSessionDbTests();
void runAcpAndScannerTests();

#define CASTOR_CHECK(cond)                                                     \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                          \
        }                                                                      \
    } while (0)

int runRuntimeCoreTests();

int main()
{
    // Verify lock-free SPSC byte ring buffer wrap-around integrity.
    castor::core::SpscByteRingBuffer rb(1024);
    const std::string payload(700, 'A');
    CASTOR_CHECK(rb.write(reinterpret_cast<const std::uint8_t *>(payload.data()), payload.size()) == payload.size());
    std::string out(700, '\0');
    CASTOR_CHECK(rb.read(reinterpret_cast<std::uint8_t *>(out.data()), out.size()) == out.size());
    CASTOR_CHECK(out == payload);
    const std::string payload2(600, 'B');
    CASTOR_CHECK(rb.write(reinterpret_cast<const std::uint8_t *>(payload2.data()), payload2.size()) == payload2.size());
    std::string out2(600, '\0');
    CASTOR_CHECK(rb.read(reinterpret_cast<std::uint8_t *>(out2.data()), out2.size()) == out2.size());
    CASTOR_CHECK(out2 == payload2);

    // Verify Protocol v2 incremental binary framing with a JSON payload.
    const castor::json::JsonValue hello =
        castor::json::JsonValue::object({{"version", 2}, {"client", "castor_tests"}});
    const auto wire = castor::protocol::encodeJsonFrame(
        castor::protocol::FrameType::Hello, hello.dump(), 0);
    castor::protocol::FrameStreamDecoder dec;
    dec.feed(wire.data(), 7);
    CASTOR_CHECK(!dec.popFrame().has_value());
    dec.feed(wire.data() + 7, wire.size() - 7);
    const auto frame = dec.popFrame();
    CASTOR_CHECK(frame.has_value());
    CASTOR_CHECK(frame->type == castor::protocol::FrameType::Hello);
    const auto parsed = castor::json::parseJson(frame->payloadAsString());
    CASTOR_CHECK(parsed.ok);
    CASTOR_CHECK(parsed.value["version"] == 2);

    // Verify standalone Asio + C++20 coroutine linkage.
    asio::io_context io;
    int coValue = 0;
    asio::co_spawn(
        io,
        [&]() -> asio::awaitable<void> {
            coValue = 42;
            co_return;
        },
        asio::detached);
    io.run();
    CASTOR_CHECK(coValue == 42);

    // Verify libgit2 and tree-sitter C API linkage in castor_core.
    CASTOR_CHECK(git_libgit2_init() >= 1);
    CASTOR_CHECK(git_libgit2_shutdown() >= 0);
    TSParser *parser = ts_parser_new();
    CASTOR_CHECK(parser != nullptr);
    ts_parser_delete(parser);

    CASTOR_CHECK(runContractsArenaTests() == 0);
    CASTOR_CHECK(runCodexDriverTests() == 0);
    CASTOR_CHECK(runClaudeDriverTests() == 0);
    CASTOR_CHECK(runRuntimeCoreTests() == 0);
    CASTOR_CHECK(runOrchestrationTests() == 0);
    CASTOR_CHECK(runViewerTreeSitterTests() == 0);
    CASTOR_CHECK(runGlazeStorageTests() == 0);
    CASTOR_CHECK(runGitGraphTests() == 0);
    CASTOR_CHECK(runTranscriptSelectionTests() == 0);
    runSessionDbTests();
    runAcpAndScannerTests();

    std::fprintf(stdout, "PASS castor_tests full suite (baseline + contracts_arena + codex_driver + claude_driver + runtime_core + orchestration + viewer_treesitter + glaze_storage + git_graph + transcript_selection + session_db + acp_scanner)\n");
    return 0;
}
