#pragma once

#include <QCache>
#include <QImage>
#include <QMutex>
#include <QQuickImageProvider>

// Cached SVG icon provider (`image://castor-icon/<name>?c=<#RRGGBB>&s=<strokeWidth>`)
// rendering bundled vendor and Lucide UI SVGs via QtSvg.
class CastorIconProvider : public QQuickImageProvider {
  public:
    CastorIconProvider();
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;

  private:
    QMutex m_cacheMutex;
    QCache<QString, QImage> m_cache;
};
