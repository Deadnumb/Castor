#include "icon_provider.h"

#include <QByteArray>
#include <QColor>
#include <QFile>
#include <QMutexLocker>
#include <QPainter>
#include <QSvgRenderer>
#include <QUrlQuery>

namespace {

struct IconAsset {
    QString qrcPath;
    bool tintCurrentColor = true;
    bool scaleStroke = true;
    qreal marginRatio = 0.0;
    bool preserveAspect = false;
};

IconAsset resolveAsset(const QString &name) {
    if (name == QLatin1String("openai")) {
        return {QStringLiteral(":/icons/vendors/openai.svg"), true, false, 0.06, false};
    }
    if (name == QLatin1String("claude")) {
        return {QStringLiteral(":/icons/vendors/claude.svg"), false, false, 0.06, false};
    }
    if (name == QLatin1String("antigravity") || name == QLatin1String("gemini")) {
        return {QStringLiteral(":/icons/vendors/antigravity.svg"), false, false, 0.06, false};
    }
    if (name == QLatin1String("opencode")) {
        return {QStringLiteral(":/icons/vendors/opencode.svg"), false, false, 0.06, false};
    }
    if (name == QLatin1String("cursor")) {
        return {QStringLiteral(":/icons/vendors/cursor.svg"), false, false, 0.06, false};
    }
    if (name == QLatin1String("beaverMark") || name == QLatin1String("castorLockup")) {
        return {QStringLiteral(":/icons/ui/%1.svg").arg(name), true, false, 0.0, true};
    }
    if (name == QLatin1String("powershell") || name == QLatin1String("gitBrand")) {
        return {QStringLiteral(":/icons/ui/%1.svg").arg(name), false, false, 0.02, false};
    }
    return {QStringLiteral(":/icons/ui/%1.svg").arg(name), true, true, 0.0, false};
}

bool renderBundledSvg(const IconAsset &asset, const QColor &tintColor,
                      const QSize &targetSize, QImage &outImg) {
    QFile file(asset.qrcPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }

    QByteArray svgData = file.readAll();
    if (asset.tintCurrentColor) {
        svgData.replace("currentColor", tintColor.name(QColor::HexRgb).toUtf8());
    }
    if (asset.scaleStroke) {
        // Normalize Lucide default stroke width to 1.5px to pair cleanly with 1px hairlines.
        const QByteArray normalizedStroke("stroke-width=\"1.5\"");
        svgData.replace("stroke-width=\"2\"", normalizedStroke);
        svgData.replace("stroke-width='2'", normalizedStroke);
    }

    QSvgRenderer renderer(svgData);
    if (!renderer.isValid()) {
        return false;
    }

    int imgW = targetSize.width();
    int imgH = targetSize.height();
    if (asset.preserveAspect) {
        const QSizeF natural = renderer.defaultSize();
        if (natural.width() > 0.0 && natural.height() > 0.0) {
            const qreal aspect = natural.width() / natural.height();
            // Fit within the requested physical bounding box while preserving natural aspect.
            const qreal boxAspect = static_cast<qreal>(imgW) / qMax(1, imgH);
            if (aspect >= boxAspect) {
                imgH = qMax(1, qRound(imgW / aspect));
            } else {
                imgW = qMax(1, qRound(imgH * aspect));
            }
        }
    }

    // 4x supersampled SVG rasterization downsampled smoothly for crisp edges at any DPI.
    const int scale = (qMax(imgW, imgH) <= 256) ? 4 : 2;
    const int hiW = qMax(1, imgW * scale);
    const int hiH = qMax(1, imgH * scale);
    QImage hiImg(hiW, hiH, QImage::Format_ARGB32_Premultiplied);
    hiImg.fill(Qt::transparent);

    QPainter painter(&hiImg);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    if (asset.tintCurrentColor && tintColor.alpha() < 255) {
        painter.setOpacity(tintColor.alphaF());
    }
    const qreal marginX = hiImg.width() * asset.marginRatio;
    const qreal marginY = hiImg.height() * asset.marginRatio;
    renderer.render(&painter, QRectF(marginX, marginY, hiImg.width() - 2.0 * marginX,
                                     hiImg.height() - 2.0 * marginY));
    painter.end();

    outImg = (scale > 1)
        ? hiImg.scaled(imgW, imgH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
        : std::move(hiImg);
    return true;
}

} // namespace

CastorIconProvider::CastorIconProvider()
    : QQuickImageProvider(QQuickImageProvider::Image), m_cache(256) {}

QImage CastorIconProvider::requestImage(const QString &id, QSize *size,
                                        const QSize &requestedSize) {
    QString name = id;
    QColor color(0x37, 0x41, 0x51);
    qreal strokeW = 1.5;

    const qsizetype qPos = id.indexOf(QLatin1Char('?'));
    if (qPos >= 0) {
        name = id.left(qPos);
        QUrlQuery query(id.mid(qPos + 1));
        const QString cStr = query.queryItemValue(QStringLiteral("c"), QUrl::FullyDecoded);
        if (!cStr.isEmpty()) {
            const QColor parsed(cStr);
            if (parsed.isValid()) {
                color = parsed;
            }
        }
        bool ok = false;
        const qreal sw = query.queryItemValue(QStringLiteral("s")).toDouble(&ok);
        if (ok && sw > 0.2 && sw < 5.0) {
            strokeW = sw;
        }
    }

    const int w = (requestedSize.width() > 0) ? requestedSize.width() : 48;
    const int h = (requestedSize.height() > 0) ? requestedSize.height() : 48;

    if (name.isEmpty() || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')) ||
        name.contains(QLatin1String(".."))) {
        if (size) {
            *size = QSize(w, h);
        }
        QImage empty(w, h, QImage::Format_ARGB32_Premultiplied);
        empty.fill(Qt::transparent);
        return empty;
    }

    const QString cacheKey = QStringLiteral("%1|%2|%3|%4x%5")
                                 .arg(name, color.name(QColor::HexArgb))
                                 .arg(strokeW, 0, 'f', 2)
                                 .arg(w)
                                 .arg(h);
    {
        QMutexLocker lock(&m_cacheMutex);
        if (const QImage *cached = m_cache.object(cacheKey)) {
            if (size) {
                *size = cached->size();
            }
            return *cached;
        }
    }

    QImage img;
    if (renderBundledSvg(resolveAsset(name), color, QSize(w, h), img)) {
        if (size) {
            *size = img.size();
        }
        QMutexLocker lock(&m_cacheMutex);
        m_cache.insert(cacheKey, new QImage(img));
        return img;
    }

    if (size) {
        *size = QSize(w, h);
    }
    img = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    return img;
}
