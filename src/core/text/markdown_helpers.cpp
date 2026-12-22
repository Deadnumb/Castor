#include "markdown_helpers.h"
#include "platform/fs/platform_paths.h"

#include <QDir>
#include <QFileInfo>
#include <QStringList>
#include <QUrl>
#include <QVariantList>

namespace {

bool isUncOrProtocolRelative(const QString &src)
{
    return src.size() >= 2
        && (src[0] == QLatin1Char('/') || src[0] == QLatin1Char('\\'))
        && (src[1] == QLatin1Char('/') || src[1] == QLatin1Char('\\'));
}

bool isWindowsDrivePath(const QString &src)
{
    return src.size() >= 3
        && src[0].isLetter()
        && src[1] == QLatin1Char(':')
        && (src[2] == QLatin1Char('/') || src[2] == QLatin1Char('\\'));
}

bool isSafeLocalPathCandidate(const QString &candidate)
{
    if (candidate.isEmpty() || isUncOrProtocolRelative(candidate)) {
        return false;
    }
    return isWindowsDrivePath(candidate) || QUrl(candidate).scheme().isEmpty();
}

bool isGfmTableDelimiter(QStringView line)
{
    const QStringView t = line.trimmed();
    if (t.isEmpty()) return false;
    bool hasDash = false;
    for (QChar ch : t) {
        if (ch == QLatin1Char('-')) hasDash = true;
        else if (ch != QLatin1Char('|') && ch != QLatin1Char(':')
                 && ch != QLatin1Char(' ') && ch != QLatin1Char('\t')) return false;
    }
    return hasDash;
}

bool matchFenceMarker(QStringView line, QChar &outChar, int &outLen)
{
    int lead = 0, len = 0;
    while (lead < line.size() && lead < 3 && line[lead] == QLatin1Char(' ')) ++lead;
    if (lead >= line.size() || (line[lead] != QLatin1Char('`') && line[lead] != QLatin1Char('~'))) return false;
    const QChar c = line[lead];
    while (lead + len < line.size() && line[lead + len] == c) ++len;
    if (len < 3) return false;
    outChar = c;
    outLen = len;
    return true;
}

} // namespace

namespace MarkdownHelpers {

QString resolveImageSource(const QString &rawSrc, const QString &baseDir)
{
    const QString trimmed = rawSrc.trimmed();
    if (trimmed.isEmpty() || isUncOrProtocolRelative(trimmed)) return QString();

    const bool winDrive = isWindowsDrivePath(trimmed);
    const QUrl parsed(trimmed);
    const QString scheme = winDrive ? QString() : parsed.scheme().toLower();

    if (scheme == QLatin1String("http") || scheme == QLatin1String("https")) {
        return trimmed.startsWith(scheme + QLatin1String("://"), Qt::CaseInsensitive) ? trimmed : QString();
    }
    if (scheme == QLatin1String("qrc")) {
        return trimmed.startsWith(QLatin1String("qrc:/"), Qt::CaseInsensitive) ? trimmed : QString();
    }
    if (scheme == QLatin1String("data")) {
        return trimmed.startsWith(QLatin1String("data:image/"), Qt::CaseInsensitive) ? trimmed : QString();
    }

    const bool isFileUrl = (scheme == QLatin1String("file"))
        && trimmed.startsWith(QLatin1String("file://"), Qt::CaseInsensitive);
    if (!scheme.isEmpty() && !isFileUrl) return QString();

    if (baseDir.trimmed().isEmpty()) return QString();

    const QFileInfo baseInfo(baseDir);
    QString baseCanon = baseInfo.canonicalFilePath();
    if (baseCanon.isEmpty()) baseCanon = baseInfo.absoluteFilePath();
    baseCanon = QDir::cleanPath(baseCanon);
    if (baseCanon.isEmpty()) return QString();

    const QString basePrefix = baseCanon.endsWith(QLatin1Char('/'))
        ? baseCanon
        : (baseCanon + QLatin1Char('/'));
    const Qt::CaseSensitivity pathCs =
        castor::platform::isPathCaseSensitive() ? Qt::CaseSensitive : Qt::CaseInsensitive;

    const auto fileInfoFor = [&](const QString &path) -> QFileInfo {
        const QFileInfo direct(path);
        return direct.isAbsolute() ? direct : QFileInfo(QDir(baseDir).filePath(path));
    };

    QFileInfo fi;
    if (isFileUrl) {
        if (!parsed.isValid() || !parsed.isLocalFile()) return QString();
        const QString host = parsed.host();
        if (!host.isEmpty() && host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) != 0) {
            return QString();
        }
        const QString localPath = parsed.toLocalFile();
        if (localPath.isEmpty() || isUncOrProtocolRelative(localPath)) return QString();
        fi = fileInfoFor(localPath);
    } else {
        const QUrl localUrl(QDir::fromNativeSeparators(trimmed));
        const QString encoded =
            localUrl.toString(QUrl::RemoveQuery | QUrl::RemoveFragment | QUrl::FullyEncoded);
        const QString decoded =
            localUrl.toString(QUrl::RemoveQuery | QUrl::RemoveFragment | QUrl::FullyDecoded);
        if (isSafeLocalPathCandidate(encoded)) {
            fi = fileInfoFor(encoded);
        }
        if (!fi.exists() && decoded != encoded && isSafeLocalPathCandidate(decoded)) {
            const QFileInfo decodedFi = fileInfoFor(decoded);
            if (decodedFi.exists()) fi = decodedFi;
        }
    }

    if (!fi.exists()) return QString();

    const QString targetCanon = QDir::cleanPath(fi.canonicalFilePath());
    if (targetCanon.isEmpty()) return QString();

    const bool contained = targetCanon.compare(baseCanon, pathCs) == 0
        || targetCanon.startsWith(basePrefix, pathCs);
    if (!contained) return QString();

    return QUrl::fromLocalFile(targetCanon).toString();
}

bool extractQuoteCallout(QString &html, QString &outType, QString &outTitle)
{
    struct CalloutSpec {
        const char *token;
        const char *type;
        const char *title;
    };
    static constexpr CalloutSpec kSpecs[] = {
        {"[!NOTE]", "note", "Note"},
        {"[!TIP]", "tip", "Tip"},
        {"[!IMPORTANT]", "important", "Important"},
        {"[!WARNING]", "warning", "Warning"},
        {"[!CAUTION]", "caution", "Caution"},
    };

    const qsizetype pOpen = html.indexOf(QLatin1String("<p "));
    if (pOpen < 0) return false;
    const qsizetype pTagEnd = html.indexOf(QLatin1Char('>'), pOpen);
    if (pTagEnd < 0) return false;

    const qsizetype contentStart = pTagEnd + 1;
    qsizetype tokenStart = contentStart;
    while (tokenStart < html.size() && html[tokenStart].isSpace()) ++tokenStart;

    for (const CalloutSpec &spec : kSpecs) {
        const QLatin1String tok(spec.token);
        if (html.mid(tokenStart, tok.size()).compare(tok, Qt::CaseInsensitive) != 0) {
            continue;
        }
        const qsizetype afterTok = tokenStart + tok.size();
        const bool validBoundary = afterTok == html.size()
            || html[afterTok].isSpace()
            || html.mid(afterTok).startsWith(QLatin1String("</p>"))
            || html.mid(afterTok).startsWith(QLatin1String("<br/>"))
            || html.mid(afterTok).startsWith(QLatin1String("<br>"));
        if (!validBoundary) continue;

        qsizetype removeEnd = afterTok;
        while (removeEnd < html.size() && html[removeEnd].isSpace()) ++removeEnd;
        if (html.mid(removeEnd).startsWith(QLatin1String("<br/>"))) {
            removeEnd += 5;
            while (removeEnd < html.size() && html[removeEnd].isSpace()) ++removeEnd;
        } else if (html.mid(removeEnd).startsWith(QLatin1String("<br>"))) {
            removeEnd += 4;
            while (removeEnd < html.size() && html[removeEnd].isSpace()) ++removeEnd;
        }

        html.remove(contentStart, removeEnd - contentStart);

        // Drop the first <p> entirely if it held only the alert marker, and reset the next paragraph's top margin.
        if (html.mid(contentStart).startsWith(QLatin1String("</p>"))) {
            const qsizetype pCloseEnd = contentStart + 4;
            html.remove(pOpen, pCloseEnd - pOpen);
            const qsizetype nextMargin = html.indexOf(QLatin1String("margin:"), pOpen);
            const qsizetype nextTagEnd = html.indexOf(QLatin1Char('>'), pOpen);
            if (nextMargin >= pOpen && nextTagEnd > nextMargin) {
                const qsizetype spaceAfterTop = html.indexOf(QLatin1Char(' '), nextMargin);
                if (spaceAfterTop > nextMargin && spaceAfterTop < nextTagEnd) {
                    html.replace(nextMargin, spaceAfterTop - nextMargin, QStringLiteral("margin:0"));
                }
            }
        }

        const qsizetype divClose = html.indexOf(QLatin1Char('>'));
        if (divClose >= 0 && html.mid(divClose + 1) == QLatin1String("</div>")) {
            html.clear();
        }

        outType = QString::fromLatin1(spec.type);
        outTitle = QString::fromLatin1(spec.title);
        return true;
    }
    return false;
}

QVariantMap buildDiffBlock(const QString &rawCode, const QString &language, bool fullFile)
{
    const QString normalized = QString(rawCode).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    const QStringList lines = normalized.split(QLatin1Char('\n'));
    QVariantList diffLines;
    diffLines.reserve(lines.size());
    int addedCount = 0;
    int removedCount = 0;

    for (const QString &line : lines) {
        QString lineType = QStringLiteral("ctx");
        if (line.startsWith(QLatin1String("@@"))) {
            lineType = QStringLiteral("hunk");
        } else if (line.startsWith(QLatin1Char('+')) && !line.startsWith(QLatin1String("+++"))) {
            lineType = QStringLiteral("add");
            ++addedCount;
        } else if (line.startsWith(QLatin1Char('-')) && !line.startsWith(QLatin1String("---"))) {
            lineType = QStringLiteral("del");
            ++removedCount;
        }
        diffLines.append(QVariantMap{
            {QStringLiteral("type"), lineType},
            {QStringLiteral("text"), line},
        });
    }

    QVariantMap block{
        {QStringLiteral("kind"), QStringLiteral("diff")},
        {QStringLiteral("language"), language.isEmpty() ? QStringLiteral("diff") : language},
        {QStringLiteral("rawCode"), normalized},
        {QStringLiteral("plainText"), normalized},
        {QStringLiteral("diffLines"), diffLines},
        {QStringLiteral("addedCount"), addedCount},
        {QStringLiteral("removedCount"), removedCount},
    };
    if (fullFile) {
        block.insert(QStringLiteral("fullFile"), true);
    }
    return block;
}

QString preprocessMarkdownForTables(const QString &markdown)
{
    if (!markdown.contains(QLatin1Char('|'))) return markdown;
    const QString norm = markdown.contains(QLatin1Char('\r'))
        ? QString(markdown).replace(QStringLiteral("\r\n"), QStringLiteral("\n")) : markdown;
    const QStringList lines = norm.split(QLatin1Char('\n'));
    const qsizetype n = lines.size();
    QStringList out;
    out.reserve(n + 4);
    bool inFence = false;
    QChar fenceChar;
    int fenceLen = 0;
    for (qsizetype i = 0; i < n; ++i) {
        const QString &cur = lines[i];
        QChar ch;
        int len = 0;
        if (matchFenceMarker(cur, ch, len)) {
            if (!inFence) { inFence = true; fenceChar = ch; fenceLen = len; }
            else if (ch == fenceChar && len >= fenceLen) inFence = false;
        } else if (!inFence && i > 0 && i + 1 < n && cur.contains(QLatin1Char('|'))
                   && isGfmTableDelimiter(lines[i + 1])
                   && (lines[i + 1].contains(QLatin1Char('|')) || cur.trimmed().startsWith(QLatin1Char('|')))) {
            const QStringView prev = lines[i - 1].trimmed();
            if (!prev.isEmpty() && !prev.startsWith(QLatin1Char('|')) && !isGfmTableDelimiter(prev)) {
                out.append(QString());
            }
        }
        out.append(cur);
    }
    return (out.size() == n) ? markdown : out.join(QLatin1Char('\n'));
}

QString formatCalloutPlainText(const QString &plainText, const QString &calloutTitle)
{
    static const char *const kTokens[] = {
        "[!NOTE]", "[!TIP]", "[!IMPORTANT]", "[!WARNING]", "[!CAUTION]",
    };
    QStringList lines = plainText.split(QLatin1Char('\n'));
    QStringList body;
    body.reserve(lines.size());
    bool strippedMarker = false;
    for (const QString &rawLine : lines) {
        QString line = rawLine;
        if (line.startsWith(QLatin1String("> "))) line = line.mid(2);
        else if (line == QLatin1String(">")) line.clear();
        if (!strippedMarker) {
            const QString trimmed = line.trimmed();
            for (const char *tok : kTokens) {
                const QLatin1String t(tok);
                if (trimmed.startsWith(t, Qt::CaseInsensitive)) {
                    const QString rest = trimmed.mid(t.size()).trimmed();
                    strippedMarker = true;
                    if (!rest.isEmpty()) body.append(rest);
                    line.clear();
                    break;
                }
            }
            if (strippedMarker && line.isEmpty()) continue;
        }
        body.append(line);
    }
    while (!body.isEmpty() && body.first().trimmed().isEmpty()) body.removeFirst();
    while (!body.isEmpty() && body.last().trimmed().isEmpty()) body.removeLast();
    if (body.isEmpty()) return calloutTitle;
    return calloutTitle + QLatin1Char('\n') + body.join(QLatin1Char('\n'));
}

} // namespace MarkdownHelpers
