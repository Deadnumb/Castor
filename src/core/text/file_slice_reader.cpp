#include "core/text/file_slice_reader.h"

#include "platform/fs/mmap_file.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <system_error>

namespace castor::search {

namespace {

// Streaming read granularity: large enough to amortize syscalls on logs, small enough that one
// call stays far inside a frame budget.
constexpr std::uint64_t kWindowBytes = 256ull * 1024ull;
// A checkpoint is placed at least this often by line count or by bytes, so locating a line reads
// one such span plus the line itself.
constexpr std::uint64_t kCheckpointLines = 64;
constexpr std::uint64_t kCheckpointBytes = 64ull * 1024ull;
constexpr std::uint64_t kNoLineLimit = ~std::uint64_t{0};

// Reads [offset, offset + bytes) and leaves exactly the bytes read in buffer. Zero reports an
// unreadable file. The stream lives only as long as the caller's scope, so no handle is ever held
// between calls and external editors stay free to overwrite or rename-replace the file.
std::uint64_t readWindow(std::ifstream &stream, const std::filesystem::path &path, std::uint64_t offset,
                         std::uint64_t bytes, std::string &buffer)
{
    if (bytes == 0) {
        buffer.clear();
        return 0;
    }
    buffer.resize(static_cast<std::size_t>(bytes));
    if (!stream.is_open()) {
        stream.open(path, std::ios::binary);
    }
    if (!stream.is_open()) {
        buffer.clear();
        return 0;
    }
    stream.clear();
    stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    stream.read(buffer.data(), static_cast<std::streamsize>(bytes));
    const std::streamsize got = stream.gcount();
    if (stream.bad() || got <= 0) {
        buffer.clear();
        return 0;
    }
    buffer.resize(static_cast<std::size_t>(got));
    return static_cast<std::uint64_t>(got);
}

// Byte offset of a line inside the resident content. Line views address the content directly,
// which makes the common path a pointer difference; the scan covers views built elsewhere and
// stays correct for mixed line breaks.
std::uint64_t contentOffset(std::string_view content, std::size_t lineIndex, std::string_view line)
{
    const auto *begin = content.data();
    const auto *cursor = line.data();
    if (begin && cursor >= begin && cursor <= begin + content.size()) {
        return static_cast<std::uint64_t>(cursor - begin);
    }
    std::size_t offset = 0;
    for (std::size_t k = 0; k < lineIndex && offset < content.size(); ++k) {
        const void *hit = std::memchr(begin + offset, '\n', content.size() - offset);
        if (!hit) {
            break;
        }
        offset = static_cast<std::size_t>(static_cast<const char *>(hit) - begin) + 1;
    }
    return offset;
}

} // namespace

std::string pathToUtf8(const std::filesystem::path &path)
{
    try {
        const std::u8string utf8 = path.u8string();
        return std::string(utf8.begin(), utf8.end());
    } catch (const std::filesystem::filesystem_error &) {
        // Unpaired UTF-16 surrogates in a name cannot be encoded; the native narrow form is the
        // best printable substitute and keeps the caller running.
        return path.string();
    }
}

std::filesystem::path pathFromUtf8(std::string_view utf8)
{
    const std::u8string native(utf8.begin(), utf8.end());
    return std::filesystem::path(native);
}

BoundedRead readBounded(const std::filesystem::path &path, std::uint64_t maxBytes, std::string &buffer)
{
    // Reading one byte past the limit tells a large file from one that ends exactly at it. The
    // buffer keeps its full size between calls: shrinking and regrowing it would zero-fill the
    // whole limit for every file, which costs more than reading the files themselves.
    const std::size_t capacity = static_cast<std::size_t>(maxBytes + 1);
    if (buffer.size() < capacity) {
        buffer.resize(capacity);
    }
    std::ifstream stream(path, std::ios::binary);
    if (!stream.is_open()) {
        return {};
    }
    stream.read(buffer.data(), static_cast<std::streamsize>(capacity));
    const std::streamsize got = stream.gcount();
    if (stream.bad() || got < 0) {
        return {};
    }
    if (static_cast<std::uint64_t>(got) > maxBytes) {
        return {ReadOutcome::Oversized, {}};
    }
    return {ReadOutcome::Ok, std::string_view(buffer).substr(0, static_cast<std::size_t>(got))};
}

bool containsNul(std::string_view bytes, std::uint32_t sniffBytes)
{
    const std::size_t probe = std::min<std::size_t>(bytes.size(), sniffBytes);
    return std::memchr(bytes.data(), '\0', probe) != nullptr;
}

char asciiLower(unsigned char byte) noexcept
{
    return byte >= 'A' && byte <= 'Z' ? static_cast<char>(byte + 32) : static_cast<char>(byte);
}

std::string loweredAscii(std::string_view text)
{
    std::string out(text);
    for (char &c : out) {
        c = asciiLower(static_cast<unsigned char>(c));
    }
    return out;
}

std::uint32_t Utf16ColumnCounter::upTo(std::string_view line, std::size_t end) noexcept
{
    // A request behind the previous end starts over; callers normally move forward only.
    if (end < m_countedTo) {
        m_countedTo = 0;
        m_units = 0;
    }
    for (; m_countedTo < end; ++m_countedTo) {
        // Continuation bytes add nothing; the lead byte of a 4-byte sequence adds a second unit.
        const unsigned char byte = static_cast<unsigned char>(line[m_countedTo]);
        if ((byte & 0xC0) != 0x80) {
            m_units += byte >= 0xF0 ? 2 : 1;
        }
    }
    return m_units;
}

FileFingerprint fingerprintOf(const std::filesystem::path &path) noexcept
{
    FileFingerprint fingerprint;
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) {
        return fingerprint;
    }
    const std::filesystem::file_time_type mtime = std::filesystem::last_write_time(path, ec);
    if (ec) {
        return fingerprint;
    }
    fingerprint.sizeBytes = static_cast<std::uint64_t>(size);
    fingerprint.mtimeTicks = static_cast<std::int64_t>(mtime.time_since_epoch().count());
    fingerprint.valid = true;
    return fingerprint;
}

json::JsonValue fileFingerprintToJson(const FileFingerprint &fingerprint)
{
    return json::JsonValue::object({
        {"sizeBytes", fingerprint.sizeBytes},
        {"mtimeTicks", fingerprint.mtimeTicks},
        {"valid", fingerprint.valid},
    });
}

json::JsonValue fileInspectToJson(const FileInspectResult &result)
{
    return json::JsonValue::object({
        {"path", pathToUtf8(result.path)},
        {"sizeBytes", result.sizeBytes},
        {"lineCount", result.lineCount},
        {"longestLineBytes", result.longestLineBytes},
        {"lineCountExact", result.lineCountExact},
        {"isBinary", result.isBinary},
        {"isOversized", result.isOversized},
        {"hasLongLines", result.hasLongLines},
        {"usesCrLf", result.usesCrLf},
        {"endsWithNewline", result.endsWithNewline},
        {"indexed", result.indexed},
        {"error", result.error},
        {"fingerprint", fileFingerprintToJson(result.fingerprint)},
    });
}

json::JsonValue fileSliceToJson(const FileSlice &slice)
{
    json::JsonValue lines = json::JsonValue::array();
    std::uint64_t lineNumber = slice.startLine;
    for (const FileSliceLine &line : slice.lines) {
        lines.append(json::JsonValue::object({
            {"lineNumber", lineNumber},
            {"byteOffset", line.byteOffset},
            {"text", line.text},
            {"truncated", line.truncated},
        }));
        ++lineNumber;
    }
    return json::JsonValue::object({
        {"startLine", slice.startLine},
        {"lines", std::move(lines)},
        {"bytesRead", slice.bytesRead},
        {"reachedEnd", slice.reachedEnd},
        {"complete", slice.complete},
    });
}

FileSliceReader::FileSliceReader() = default;

FileSliceReader::~FileSliceReader() = default;

FileInspectResult inspectFile(const std::filesystem::path &path, const FileSliceOptions &options)
{
    FileSliceReader reader;
    reader.open(path, options);
    return reader.inspect();
}

bool FileSliceReader::open(const std::filesystem::path &path, const FileSliceOptions &options,
                           std::string *errorOut)
{
    m_path = path;
    m_options = options;
    // A slice below this size could spend its whole budget on one line and never advance.
    m_options.maxSliceBytes = std::max(m_options.maxSliceBytes, 512u);
    return load(errorOut);
}

void FileSliceReader::close()
{
    m_file.reset();
    m_contentBase = nullptr;
    m_checkpoints.clear();
    m_hasResume = false;
    m_resumeHead.clear();
    m_inspect = FileInspectResult{};
    m_path.clear();
    m_open = false;
}

void FileSliceReader::resetStreamIndex()
{
    m_checkpoints.clear();
    m_checkpoints.push_back({});
    m_locatedLines = m_inspect.sizeBytes > 0 ? 1 : 0;
    m_hasResume = false;
    m_resumeHead.clear();
}

void FileSliceReader::pushLine(std::vector<FileSliceLine> &out, std::uint64_t offset,
                               std::string_view bytes, bool truncated) const
{
    FileSliceLine &line = out.emplace_back();
    line.byteOffset = offset;
    line.text.assign(bytes.substr(0, std::min<std::size_t>(bytes.size(), m_options.maxLineBytes)));
    line.truncated = truncated;
}

void FileSliceReader::noteLine(std::uint64_t lengthBytes, bool endsWithCr)
{
    m_inspect.longestLineBytes =
        std::max(m_inspect.longestLineBytes, lengthBytes - (endsWithCr ? 1 : 0));
    // Kept current while a streamed file is read, since its longest line is only known then.
    m_inspect.hasLongLines = m_inspect.longestLineBytes > m_options.longLineBytes;
    if (endsWithCr) {
        m_inspect.usesCrLf = true;
    }
}

bool FileSliceReader::load(std::string *errorOut)
{
    m_file.reset();
    m_contentBase = nullptr;
    m_open = false;
    m_inspect = FileInspectResult{};
    m_inspect.path = m_path;

    // An editor can rewrite the file while it is read. The loaded version is accepted only when
    // the fingerprint still matches afterwards; one more attempt covers a file that settles.
    for (int attempt = 0; attempt < 2; ++attempt) {
        const FileFingerprint before = fingerprintOf(m_path);
        if (!before.valid) {
            m_inspect.error = "Cannot stat file: " + pathToUtf8(m_path);
            if (errorOut) *errorOut = m_inspect.error;
            return false;
        }
        m_inspect.fingerprint = before;
        m_inspect.sizeBytes = before.sizeBytes;
        m_inspect.isOversized = before.sizeBytes > m_options.maxIndexedBytes;
        const bool loaded = m_inspect.isOversized ? loadStreamed(errorOut) : loadIndexed(errorOut);
        if (!loaded) {
            return false;
        }
        if (fingerprintOf(m_path) == before || attempt == 1) {
            m_inspect.hasLongLines = m_inspect.longestLineBytes > m_options.longLineBytes;
            m_open = true;
            return true;
        }
        m_file.reset();
        m_contentBase = nullptr;
        m_inspect = FileInspectResult{};
        m_inspect.path = m_path;
    }
    return false;
}

bool FileSliceReader::loadIndexed(std::string *errorOut)
{
    auto file = castor::fs::createMmapFile();
    std::string readerError;
    if (file && file->open(m_path, false, &readerError)) {
        m_file = std::move(file);
        m_contentBase = m_file->contentView().data();
        m_inspect.indexed = true;
        m_inspect.isBinary = m_file->isBinary();
        m_inspect.usesCrLf = m_file->hasCrLf();
        m_inspect.endsWithNewline = m_file->endsWithNewline();
        m_inspect.lineCountExact = true;
        const std::size_t count = m_file->lineCount();
        m_inspect.lineCount = count;
        for (std::size_t i = 0; i < count; ++i) {
            m_inspect.longestLineBytes = std::max(m_inspect.longestLineBytes,
                                                  static_cast<std::uint64_t>(m_file->lineView(i).size()));
        }
        return true;
    }
    // The platform reader refused the file (exclusive lock, special file): bounded windows still work.
    return loadStreamed(errorOut);
}

bool FileSliceReader::loadStreamed(std::string *errorOut)
{
    resetStreamIndex();
    std::ifstream stream;
    std::string sniff;
    const std::uint64_t sniffBytes = std::min<std::uint64_t>(m_options.binarySniffBytes, m_inspect.sizeBytes);
    if (readWindow(stream, m_path, 0, sniffBytes, sniff) == 0 && sniffBytes > 0) {
        m_inspect.error = "Cannot read file: " + pathToUtf8(m_path);
        if (errorOut) *errorOut = m_inspect.error;
        return false;
    }
    m_inspect.isBinary = std::memchr(sniff.data(), '\0', sniff.size()) != nullptr;
    if (m_inspect.isBinary || m_inspect.sizeBytes == 0) {
        return true;
    }
    // The head window seeds the line index and reports long lines without touching the rest.
    const WalkResult head = walkLines(0, 0, kNoLineLimit, kNoLineLimit, kWindowBytes, nullptr);
    if (head.readFailed) {
        if (errorOut) *errorOut = m_inspect.error;
        return false;
    }
    return true;
}

FileSliceReader::WalkResult FileSliceReader::walkLines(std::uint64_t pos, std::uint64_t line0,
                                                       std::uint64_t firstEmit0, std::uint64_t endLine0,
                                                       std::uint64_t budget,
                                                       std::vector<FileSliceLine> *out)
{
    WalkResult result;
    const std::uint64_t size = m_inspect.sizeBytes;
    const std::uint64_t maxLine = m_options.maxLineBytes;
    std::ifstream stream;
    std::string buffer;
    std::string head;
    std::uint64_t windowStart = 0;
    std::uint64_t windowSize = 0;
    std::uint64_t cursor = 0;

    // True while [cursor, windowSize) of buffer is the unread byte stream starting at offset.
    auto windowCovers = [&](std::uint64_t offset) {
        return windowSize > 0 && windowStart <= offset && offset <= windowStart + windowSize;
    };
    auto readWindowAt = [&](std::uint64_t offset) {
        const std::uint64_t want = std::min({kWindowBytes, size - offset, budget});
        if (want == 0) {
            result.complete = false;
            return false;
        }
        const std::uint64_t got = readWindow(stream, m_path, offset, want, buffer);
        if (got == 0) {
            m_inspect.error = "Read failed at byte offset " + std::to_string(offset) + ": " + pathToUtf8(m_path);
            result.readFailed = true;
            result.complete = false;
            return false;
        }
        windowStart = offset;
        windowSize = got;
        cursor = 0;
        budget -= got;
        result.bytesRead += got;
        return true;
    };
    // A walk that stops early leaves a checkpoint on the line it stopped at, so the next call
    // continues from there instead of re-reading the span behind the previous checkpoint. The
    // index stays sorted, because the indexing frontier may already be far ahead of that line.
    auto anchorHere = [&](std::uint64_t line, std::uint64_t offset) {
        const auto at = std::upper_bound(
            m_checkpoints.begin(), m_checkpoints.end(), line,
            [](std::uint64_t value, const Checkpoint &checkpoint) { return value < checkpoint.line0; });
        if (at == m_checkpoints.begin() || (at - 1)->line0 != line) {
            m_checkpoints.insert(at, Checkpoint{line, offset});
        }
    };

    // Loop invariant: pos is the first byte of line line0 and pos < size.
    while (line0 < endLine0 && pos < size) {
        // The frontier line is the first one whose end is not located yet; m_locatedLines counts
        // the line starts known so far, which includes the start of this very line.
        const bool frontier = (line0 + 1 == m_locatedLines);
        const bool emit = (out != nullptr && line0 >= firstEmit0);
        const std::uint64_t lineStart = pos;
        const bool resumed = (m_hasResume && m_resumeStart == pos && m_resumeScannedTo > pos);
        std::uint64_t headEnd = lineStart;
        head.clear();

        if (resumed) {
            // Continue the line whose scan ran out of budget. Its head comes back from the saved
            // copy, so every call reads bytes it has not seen: behind the span that is known to
            // hold no line break once the head is complete, otherwise where the head stopped.
            head = m_resumeHead;
            headEnd = m_resumeHeadEnd;
            const std::uint64_t scanFrom = headEnd - lineStart >= maxLine ? m_resumeScannedTo : headEnd;
            if (!windowCovers(scanFrom) && !readWindowAt(scanFrom)) {
                break; // readWindowAt reported the failure.
            }
            cursor = scanFrom - windowStart;
        } else if (windowCovers(pos)) {
            cursor = pos - windowStart;
        } else if (!readWindowAt(pos)) {
            result.complete = false;
            break;
        }

        std::uint64_t lineEnd = size;
        bool terminated = false;
        for (;;) {
            // Carry the first maxLine bytes of the line; anything past them is skipped.
            if (headEnd == windowStart + cursor && headEnd < lineStart + maxLine) {
                const std::uint64_t take = std::min(windowStart + windowSize, lineStart + maxLine) - headEnd;
                head.append(buffer.data() + cursor, static_cast<std::size_t>(take));
                headEnd += take;
            }
            const char *rest = buffer.data() + cursor;
            const void *hit = std::memchr(rest, '\n', static_cast<std::size_t>(windowSize - cursor));
            if (hit) {
                lineEnd = windowStart + cursor + static_cast<std::uint64_t>(static_cast<const char *>(hit) - rest);
                terminated = true;
                break;
            }

            const std::uint64_t windowEnd = windowStart + windowSize;
            if (windowEnd >= size) {
                break; // Unterminated last line: lineEnd stays at the end of the file.
            }
            if (budget == 0 || !readWindowAt(windowEnd)) {
                // The line continues past the budget. Its head may still be short, so the line is
                // left for the next call instead of being returned cut short. Head and scan
                // position are saved for that call; a resume further ahead is kept instead,
                // because an earlier line restarts cheaply from its own anchor.
                result.complete = false;
                anchorHere(line0, lineStart);
                const bool sameLine = (m_hasResume && m_resumeStart == lineStart);
                if (!m_hasResume || sameLine) {
                    m_resumeScannedTo = sameLine ? std::max(m_resumeScannedTo, windowEnd) : windowEnd;
                    m_resumeHead = std::move(head);
                    m_resumeHeadEnd = headEnd;
                    m_hasResume = true;
                    m_resumeStart = lineStart;
                }
                return result;
            }
        }

        const std::uint64_t lineLength = lineEnd - lineStart;
        // The head was carried from whole windows, so a short line still holds the start of the
        // next one behind its line break.
        if (head.size() > lineLength) {
            head.resize(static_cast<std::size_t>(lineLength));
        }
        char beforeBreak = '\0';
        if (lineEnd > windowStart) {
            beforeBreak = buffer[static_cast<std::size_t>(lineEnd - 1 - windowStart)];
        } else if (lineLength - 1 < head.size()) {
            beforeBreak = head[static_cast<std::size_t>(lineLength - 1)];
        }
        const bool endsWithCr = (beforeBreak == '\r');
        noteLine(lineLength, endsWithCr);
        if (emit) {
            if (endsWithCr && head.size() == lineLength) {
                head.pop_back();
            }
            pushLine(*out, lineStart, head, lineLength - (endsWithCr ? 1 : 0) > maxLine);
        }
        m_hasResume = false;
        m_resumeHead.clear();

        const bool hasNext = lineEnd + 1 < size;
        if (frontier && hasNext) {
            // Only the walk at the indexing frontier extends the checkpoint index, which keeps
            // checkpoints strictly increasing in both line and offset.
            ++m_locatedLines;
            m_inspect.lineCount = m_locatedLines;
            if (lineLength >= kCheckpointBytes && m_checkpoints.back().line0 < line0) {
                // A long line gets its own anchor so later reads start at it directly.
                m_checkpoints.push_back({line0, lineStart});
            }
            if (line0 + 1 - m_checkpoints.back().line0 >= kCheckpointLines ||
                lineEnd + 1 - m_checkpoints.back().offset >= kCheckpointBytes) {
                m_checkpoints.push_back({line0 + 1, lineEnd + 1});
            }
        }
        pos = lineEnd + 1;
        ++line0;
        if (!hasNext) {
            m_inspect.endsWithNewline = terminated;
            m_inspect.lineCountExact = true;
            result.reachedEof = true;
            break;
        }
    }
    if (pos < size) {
        // The next slice then starts exactly where this one stopped, with nothing to catch up.
        anchorHere(line0, pos);
    }
    return result;
}

FileSlice FileSliceReader::readSlice(std::uint64_t startLine, std::uint32_t maxLines)
{
    FileSlice slice;
    if (!m_open || maxLines == 0) {
        slice.complete = m_open;
        return slice;
    }
    // One stat per call keeps every slice consistent with what is on disk right now.
    if (hasChangedOnDisk() && !load(nullptr)) {
        slice.complete = false;
        return slice;
    }
    if (startLine == 0) {
        startLine = 1;
    }
    slice.startLine = startLine;
    const std::uint64_t first = startLine - 1;
    const std::uint64_t last = first + maxLines;

    if (m_inspect.isBinary || m_inspect.sizeBytes == 0 ||
        (m_inspect.lineCountExact && first >= m_inspect.lineCount)) {
        slice.reachedEnd = true;
        return slice;
    }

    if (m_inspect.indexed) {
        const std::size_t count = static_cast<std::size_t>(m_file->lineCount());
        const std::string_view content = m_file->contentView();
        for (std::size_t i = static_cast<std::size_t>(first); i < count && slice.lines.size() < maxLines; ++i) {
            const std::string_view line = m_file->lineView(i);
            pushLine(slice.lines, contentOffset(content, i, line), line, line.size() > m_options.maxLineBytes);
        }
        slice.reachedEnd = first + slice.lines.size() >= count;
        return slice;
    }

    // Streamed file: resume from the closest checkpoint at or before the requested line.
    const auto anchor = std::upper_bound(
        m_checkpoints.begin(), m_checkpoints.end(), first,
        [](std::uint64_t value, const Checkpoint &checkpoint) { return value < checkpoint.line0; });
    const Checkpoint start = *(anchor - 1);
    const WalkResult walk =
        walkLines(start.offset, start.line0, first, last, m_options.maxSliceBytes, &slice.lines);
    slice.bytesRead = walk.bytesRead;
    slice.complete = !walk.readFailed;
    slice.reachedEnd = walk.reachedEof || (m_inspect.lineCountExact && last > m_inspect.lineCount);
    return slice;
}

ByteSlice FileSliceReader::readBytes(std::uint64_t offset, std::uint32_t maxBytes)
{
    ByteSlice slice;
    slice.offset = offset;
    if (!m_open || maxBytes == 0 || offset >= m_inspect.sizeBytes) {
        return slice;
    }
    if (hasChangedOnDisk() && !load(nullptr)) {
        return slice;
    }
    const std::uint64_t want = std::min<std::uint64_t>(maxBytes, m_inspect.sizeBytes - offset);
    if (m_inspect.indexed) {
        slice.bytes.assign(m_contentBase + offset, static_cast<std::size_t>(want));
        return slice;
    }
    std::ifstream stream;
    readWindow(stream, m_path, offset, want, slice.bytes);
    return slice;
}

FileFingerprint FileSliceReader::currentFingerprint() const noexcept
{
    return fingerprintOf(m_path);
}

bool FileSliceReader::hasChangedOnDisk() const noexcept
{
    return fingerprintOf(m_path) != m_inspect.fingerprint;
}

bool FileSliceReader::reload(std::string *errorOut)
{
    if (m_path.empty() || !hasChangedOnDisk()) {
        return false;
    }
    return load(errorOut);
}

} // namespace castor::search
