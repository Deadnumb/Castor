#pragma once

#include <QQuickImageProvider>

class CastorIconProvider : public QQuickImageProvider {
public:
    CastorIconProvider();
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;
};
