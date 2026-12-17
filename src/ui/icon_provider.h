#pragma once

#include <QQuickImageProvider>

// Procedural QPainter image provider (`image://castor-icons/<name>?c=<#RRGGBB>&s=<strokeWidth>`)
// that rasterizes monochrome vector UI icons at requested pixel sizes without QtQuick.Shapes.
class CastorIconProvider : public QQuickImageProvider {
public:
    CastorIconProvider();
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;
};
