#pragma once

#include <QCache>
#include <QImage>
#include <QMutex>
#include <QQuickImageProvider>

// Cached SVG and procedural vector icon provider (`image://castor-icon/<name>?c=<#RRGGBB>&s=<strokeWidth>`)
// rendering official vendor SVGs via QtSvg and crisp monochrome UI glyphs without QtQuick.Shapes.
class CastorIconProvider : public QQuickImageProvider {
public:
    CastorIconProvider();
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;

private:
    QMutex m_cacheMutex;
    QCache<QString, QImage> m_cache;
};
