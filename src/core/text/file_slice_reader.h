#pragma once

#include "core/json/json_value.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace castor::fs {
class MmapFile;
} // namespace castor::fs

namespace castor::search {

/** Change-detection identity of one file: size plus modification time, read with two stat calls. */
struct FileFingerprint {
    std::uint64_t sizeBytes = 0;
    /// Ticks of the file clock. Opaque outside this machine; only compare values read here.
    std::int64_t mtimeTicks = 0;
    bool valid = false;

    constexpr bool operator==(const FileFingerprint &) const = default;
};

/** Classification of a file made without reading more than a bounded head window. */
struct FileInspectResult {
    std::filesystem::path path;
    FileFingerprint fingerprint;
    std::uint64_t sizeBytes = 0;
    /// Lines located so far; grows while slices of a streamed file are read.
    std::uint64_t lineCount = 0;
    /// Longest line in bytes without its line break. A lower bound until lineCountExact.
    std::uint64_t longestLineBytes = 0;
    bool lineCountExact = false;
    bool isBinary = false;
    /// Larger than FileSliceOptions::maxIndexedBytes, so it is streamed and never held whole.
    bool isOversized = false;
    /// longestLineBytes exceeds FileSliceOptions::longLineBytes (minified data, huge records).
    bool hasLongLines = false;
    bool usesCrLf = false;
    bool endsWithNewline = false;
    /// The whole file is resident in memory, so slices need no disk access.
    bool indexed = false;
    /// Empty on success; otherwise the reason the file could not be inspected.
    std::string error;
};

struct FileSliceOptions {
    static constexpr std::uint64_t kDefaultMaxIndexedBytes = 10ull * 1024ull * 1024ull;
    static constexpr std::uint64_t kDefaultLongLineBytes = 8ull * 1024ull;

    /// Files above this size are streamed through bounded windows instead of being indexed whole.
    std::uint64_t maxIndexedBytes = kDefaultMaxIndexedBytes;
    /// Line length above which hasLongLines is reported.
    std::uint64_t longLineBytes = kDefaultLongLineBytes;
    /// Longest line text returned per line; longer lines are cut and flagged truncated.
    std::uint32_t maxLineBytes = 2048;
    /// Disk bytes one slice may read on a streamed file, with an effective floor of 512 bytes. A
    /// slice that hits the cap reports complete == false and keeps its progress, so the next call
    /// for the same line continues instead of starting over.
    std::uint32_t maxSliceBytes = 4ull * 1024ull * 1024ull;
    /// Leading bytes checked for NUL on streamed files.
    std::uint32_t binarySniffBytes = 8192;
};

struct FileSliceLine {
    /// Zero-based offset of the first byte of the line in the file.
    std::uint64_t byteOffset = 0;
    /// Line without its CR/LF break, cut at FileSliceOptions::maxLineBytes.
    std::string text;
    bool truncated = false;
};

struct FileSlice {
    /// One-based number of the first requested line.
    std::uint64_t startLine = 0;
    std::vector<FileSliceLine> lines;
    /// Bytes read from disk to serve the slice; zero for indexed files.
    std::uint64_t bytesRead = 0;
    /// The walk reached end-of-file, so no later line exists.
    bool reachedEnd = false;
    /// False when maxSliceBytes stopped the walk before every requested line was read.
    bool complete = true;
};

struct ByteSlice {
    std::uint64_t offset = 0;
    std::string bytes;
};

/// Result of readBounded.
enum class ReadOutcome { Ok, Oversized, Unreadable };

/// Bytes read by readBounded; the view stays valid until the buffer is handed to another call.
struct BoundedRead {
    ReadOutcome outcome = ReadOutcome::Unreadable;
    std::string_view bytes;
};

/// Reads at most maxBytes + 1 bytes of a file. Oversized reports a larger file without ever
/// holding more than the limit in memory, so callers never pay for what they will discard.
BoundedRead readBounded(const std::filesystem::path &path, std::uint64_t maxBytes, std::string &buffer);

/// True when the first sniffBytes of bytes contain NUL, the usual text-versus-binary discriminator.
bool containsNul(std::string_view bytes, std::uint32_t sniffBytes);

/// UTF-8 text of a path and its inverse: the exchange form of every path in this module.
std::string pathToUtf8(const std::filesystem::path &path);
std::filesystem::path pathFromUtf8(std::string_view utf8);

/// Folds an ASCII upper-case byte to lower case; every other byte is returned unchanged.
char asciiLower(unsigned char byte) noexcept;

/// Lower-cased copy of text. Non-ASCII bytes pass through, so UTF-8 sequences stay intact.
std::string loweredAscii(std::string_view text);

/**
 * Running count of UTF-16 code units from the start of a UTF-8 line. Successive calls continue
 * where the last one stopped, which keeps a series of column lookups linear over the whole line.
 */
class Utf16ColumnCounter {
public:
    /// Code units before byte offset end of line.
    std::uint32_t upTo(std::string_view line, std::size_t end) noexcept;

private:
    std::size_t m_countedTo = 0;
    std::uint32_t m_units = 0;
};

/// Reads the fingerprint without opening the file; valid is false when the path cannot be stat'ed.
FileFingerprint fingerprintOf(const std::filesystem::path &path) noexcept;

/// One-shot inspection equal to FileSliceReader::open followed by inspect().
FileInspectResult inspectFile(const std::filesystem::path &path, const FileSliceOptions &options = {});

json::JsonValue fileFingerprintToJson(const FileFingerprint &fingerprint);
json::JsonValue fileInspectToJson(const FileInspectResult &result);
json::JsonValue fileSliceToJson(const FileSlice &slice);

/**
 * Windowed reader that keeps memory and per-call work bounded for files of any size.
 *
 * Files up to maxIndexedBytes are loaded once through the platform reader (platform/fs/mmap_file.h)
 * which snapshots them and releases its OS handles, so external editors stay free to overwrite or
 * rename-replace the file. Larger files are streamed: nothing but the requested window is read and
 * no handle is kept between calls. Every call starts with one stat and reloads when the file
 * changed on disk. Instances are single-owner and not synchronized.
 */
class FileSliceReader {
public:
    // Defined out of line: the resident reader is only forward-declared here.
    FileSliceReader();
    ~FileSliceReader();

    FileSliceReader(const FileSliceReader &) = delete;
    FileSliceReader &operator=(const FileSliceReader &) = delete;

    /// Inspects the file and prepares reading; false leaves the reason in errorOut and inspect().error.
    bool open(const std::filesystem::path &path, const FileSliceOptions &options = {}, std::string *errorOut = nullptr);
    void close();

    bool isOpen() const noexcept { return m_open; }
    const FileInspectResult &inspect() const noexcept { return m_inspect; }
    const FileSliceOptions &options() const noexcept { return m_options; }

    /// One-based lines [startLine, startLine + maxLines). Line 0 is treated as line 1.
    FileSlice readSlice(std::uint64_t startLine, std::uint32_t maxLines);

    /// Raw byte window, for navigation that is not line based.
    ByteSlice readBytes(std::uint64_t offset, std::uint32_t maxBytes);

    /// Re-stats the file on disk; valid is false while no path was ever opened.
    FileFingerprint currentFingerprint() const noexcept;

    /// True when the file on disk differs from the loaded version, including when it vanished.
    bool hasChangedOnDisk() const noexcept;

    const std::filesystem::path &path() const noexcept { return m_path; }

    /// Reloads when hasChangedOnDisk(); returns true only when the file was actually reloaded.
    bool reload(std::string *errorOut = nullptr);

private:
    struct Checkpoint {
        std::uint64_t line0 = 0;
        std::uint64_t offset = 0;
    };
    struct WalkResult {
        std::uint64_t bytesRead = 0;
        bool reachedEof = false;
        bool complete = true;
        bool readFailed = false;
    };

    bool load(std::string *errorOut);
    bool loadIndexed(std::string *errorOut);
    bool loadStreamed(std::string *errorOut);
    void resetStreamIndex();
    void pushLine(std::vector<FileSliceLine> &out, std::uint64_t offset, std::string_view bytes, bool truncated) const;
    void noteLine(std::uint64_t lengthBytes, bool endsWithCr);
    WalkResult walkLines(std::uint64_t pos, std::uint64_t line0, std::uint64_t firstEmit0, std::uint64_t endLine0,
                         std::uint64_t budget, std::vector<FileSliceLine> *out);

    std::filesystem::path m_path;
    FileSliceOptions m_options;
    FileInspectResult m_inspect;
    std::unique_ptr<fs::MmapFile> m_file;
    const char *m_contentBase = nullptr;
    std::vector<Checkpoint> m_checkpoints;
    std::uint64_t m_locatedLines = 0;
    // Saved state of the line a walk stopped inside: its start, the bytes of its head gathered
    // so far, and how far the search for its line break reached.
    std::uint64_t m_resumeStart = 0;
    std::uint64_t m_resumeScannedTo = 0;
    std::uint64_t m_resumeHeadEnd = 0;
    std::string m_resumeHead;
    bool m_hasResume = false;
    bool m_open = false;
};

} // namespace castor::search
