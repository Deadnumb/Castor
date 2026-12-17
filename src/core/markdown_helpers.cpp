#include "markdown_helpers.h"

#include <QDir>
#include <QFileInfo>
#include <QStringList>
#include <QUrl>
#include <QVariantList>

namespace {

bool hasAllowedRemoteOrInlineScheme(const QString &src)
{
    return src.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
        || src.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
        || src.startsWith(QLatin1String("qrc:/"), Qt::CaseInsensitive)
        || src.startsWith(QLatin1String("data:image/"), Qt::CaseInsensitive);
}

bool isUncOrProtocolRelative(const QString &src)
{
    return src.size() >= 2
        && (src[0] == QLatin1Char('/') || src[0] == QLatin1Char('\\'))
        && (src[1] == QLatin1Char('/') || src[1] == QLatin1Char('\\'));
}

bool hasUnsupportedScheme(const QString &src)
{
    const qsizetype colonIdx = src.indexOf(QLatin1Char(':'));
    if (colonIdx <= 0) return false;
    // Allow Windows drive-letter paths (e.g. C:/... or C:\...) to proceed to baseDir containment checks.
    if (colonIdx == 1 && src[0].isLetter()
        && src.size() >= 3 && (src[2] == QLatin1Char('/') || src[2] == QLatin1Char('\\'))) {
        return false;
    }
    if (!src[0].isLetter()) return false;
    for (qsizetype i = 1; i < colonIdx; ++i) {
        const QChar ch = src[i];
        const bool validSchemeChar = ch.isLetterOrNumber()
            || ch == QLatin1Char('+') || ch == QLatin1Char('-') || ch == QLatin1Char('.');
        if (!validSchemeChar) return false;
    }
    return true;
}

QString stripQueryAndFragment(const QString &src)
{
    qsizetype cut = src.size();
    const qsizetype qIdx = src.indexOf(QLatin1Char('?'));
    if (qIdx >= 0 && qIdx < cut) cut = qIdx;
    const qsizetype hIdx = src.indexOf(QLatin1Char('#'));
    if (hIdx >= 0 && hIdx < cut) cut = hIdx;
    return src.left(cut);
}

} // namespace

namespace MarkdownHelpers {

QString resolveImageSource(const QString &rawSrc, const QString &baseDir)
{
    const QString trimmed = rawSrc.trimmed();
    if (trimmed.isEmpty()) return QString();
    if (hasAllowedRemoteOrInlineScheme(trimmed)) return trimmed;
    if (isUncOrProtocolRelative(trimmed)) return QString();

    const bool isFileUrl = trimmed.startsWith(QLatin1String("file://"), Qt::CaseInsensitive);
    if (!isFileUrl && hasUnsupportedScheme(trimmed)) return QString();

    if (baseDir.trimmed().isEmpty()) return QString();

    const QFileInfo baseInfo(baseDir);
    QString baseCanon = baseInfo.canonicalFilePath();
    if (baseCanon.isEmpty()) baseCanon = baseInfo.absoluteFilePath();
    baseCanon = QDir::cleanPath(baseCanon);
    if (baseCanon.isEmpty()) return QString();

    const QString basePrefix = baseCanon.endsWith(QLatin1Char('/'))
        ? baseCanon
        : (baseCanon + QLatin1Char('/'));
#ifdef Q_OS_WIN
    const Qt::CaseSensitivity pathCs = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity pathCs = Qt::CaseSensitive;
#endif

    const auto fileInfoFor = [&](const QString &path) -> QFileInfo {
        const QFileInfo direct(path);
        return direct.isAbsolute() ? direct : QFileInfo(QDir(baseDir).filePath(path));
    };

    QFileInfo fi;
    if (isFileUrl) {
        const QUrl fileUrl(trimmed);
        if (!fileUrl.isValid() || !fileUrl.isLocalFile()) return QString();
        const QString host = fileUrl.host();
        if (!host.isEmpty() && host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) != 0) {
            return QString();
        }
        const QString localPath = fileUrl.toLocalFile();
        if (localPath.isEmpty() || isUncOrProtocolRelative(localPath)) return QString();
        fi = fileInfoFor(localPath);
    } else {
        const QString stripped = stripQueryAndFragment(trimmed);
        if (stripped.isEmpty() || isUncOrProtocolRelative(stripped) || hasUnsupportedScheme(stripped)) {
            return QString();
        }
        fi = fileInfoFor(stripped);
        if (!fi.exists() && stripped.contains(QLatin1Char('%'))) {
            const QString decoded = QUrl::fromPercentEncoding(stripped.toUtf8());
            if (!decoded.isEmpty() && !isUncOrProtocolRelative(decoded) && !hasUnsupportedScheme(decoded)) {
                const QFileInfo decodedFi = fileInfoFor(decoded);
                if (decodedFi.exists()) fi = decodedFi;
            }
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
        {QStringLiteral("diffLines"), diffLines},
        {QStringLiteral("addedCount"), addedCount},
        {QStringLiteral("removedCount"), removedCount},
    };
    if (fullFile) {
        block.insert(QStringLiteral("fullFile"), true);
    }
    return block;
}

} // namespace MarkdownHelpers
