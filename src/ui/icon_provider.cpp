#include "icon_provider.h"

#include <QColor>
#include <QPainter>
#include <QPainterPath>
#include <QUrlQuery>
#include <cmath>

CastorIconProvider::CastorIconProvider()
    : QQuickImageProvider(QQuickImageProvider::Image)
{
}

QImage CastorIconProvider::requestImage(const QString &id, QSize *size, const QSize &requestedSize)
{
    // Format: "<name>?c=<#RRGGBB>&s=<strokeWidth>"
    QString name = id;
    QColor color(0x37, 0x41, 0x51);
    qreal strokeW = 1.65;

    const qsizetype qPos = id.indexOf(QLatin1Char('?'));
    if (qPos >= 0) {
        name = id.left(qPos);
        QUrlQuery query(id.mid(qPos + 1));
        const QString cStr = query.queryItemValue(QStringLiteral("c"), QUrl::FullyDecoded);
        if (!cStr.isEmpty()) {
            QColor parsed(cStr);
            if (parsed.isValid()) color = parsed;
        }
        bool ok = false;
        const qreal sw = query.queryItemValue(QStringLiteral("s")).toDouble(&ok);
        if (ok && sw > 0.2 && sw < 5.0) strokeW = sw;
    }

    const int w = (requestedSize.width() > 0) ? requestedSize.width() : 32;
    const int h = (requestedSize.height() > 0) ? requestedSize.height() : 32;
    if (size) {
        *size = QSize(w, h);
    }

    QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);

    // All icon paths are defined in a normalized 16x16 logical viewBox.
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.scale(static_cast<qreal>(w) / 16.0, static_cast<qreal>(h) / 16.0);

    QPen pen(color, strokeW, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    auto drawDot = [&](qreal cx, qreal cy, qreal r) {
        p.save();
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(QPointF(cx, cy), r, r);
        p.restore();
    };

    if (name == QLatin1String("castor")) {
        QPainterPath path;
        path.moveTo(5, 3.8);
        path.lineTo(11, 3.8);
        path.lineTo(13.8, 7.5);
        path.lineTo(12.2, 12.8);
        path.lineTo(3.8, 12.8);
        path.lineTo(2.2, 7.5);
        path.closeSubpath();
        p.drawPath(path);
        drawDot(6.1, 8.3, 0.9);
        drawDot(9.9, 8.3, 0.9);
        p.drawLine(QPointF(6.6, 10.8), QPointF(9.4, 10.8));
    } else if (name == QLatin1String("home")) {
        QPainterPath roof;
        roof.moveTo(2.4, 7.6);
        roof.lineTo(8.0, 2.8);
        roof.lineTo(13.6, 7.6);
        p.drawPath(roof);
        QPainterPath body;
        body.moveTo(4.2, 6.4);
        body.lineTo(4.2, 13.2);
        body.lineTo(11.8, 13.2);
        body.lineTo(11.8, 6.4);
        p.drawPath(body);
        QPainterPath door;
        door.moveTo(6.6, 13.2);
        door.lineTo(6.6, 9.6);
        door.lineTo(9.4, 9.6);
        door.lineTo(9.4, 13.2);
        p.drawPath(door);
    } else if (name == QLatin1String("agents")) {
        p.drawEllipse(QPointF(5.8, 5.4), 2.1, 2.1);
        p.drawEllipse(QPointF(11.2, 6.0), 1.6, 1.6);
        QPainterPath p1;
        p1.moveTo(2.2, 13.2);
        p1.cubicTo(2.2, 10.5, 3.8, 9.4, 5.8, 9.4);
        p1.cubicTo(7.8, 9.4, 9.4, 10.5, 9.4, 13.2);
        p.drawPath(p1);
        QPainterPath p2;
        p2.moveTo(9.8, 13.2);
        p2.cubicTo(9.8, 11.2, 10.7, 10.1, 12.0, 10.1);
        p2.cubicTo(13.1, 10.1, 13.8, 11.0, 13.8, 13.2);
        p.drawPath(p2);
    } else if (name == QLatin1String("workflows")) {
        p.drawEllipse(QPointF(3.5, 4.3), 1.6, 1.6);
        p.drawEllipse(QPointF(12.5, 4.3), 1.6, 1.6);
        p.drawEllipse(QPointF(8.0, 11.8), 1.6, 1.6);
        p.drawLine(QPointF(5.1, 4.3), QPointF(10.9, 4.3));
        p.drawLine(QPointF(4.4, 5.7), QPointF(7.1, 10.4));
        p.drawLine(QPointF(11.6, 5.7), QPointF(8.9, 10.4));
    } else if (name == QLatin1String("projects")) {
        QPainterPath folder;
        folder.moveTo(2.3, 4.2);
        folder.lineTo(6.3, 4.2);
        folder.lineTo(7.7, 5.8);
        folder.lineTo(13.7, 5.8);
        folder.lineTo(13.7, 12.6);
        folder.lineTo(2.3, 12.6);
        folder.closeSubpath();
        p.drawPath(folder);
    } else if (name == QLatin1String("settings")) {
        // Distinct 6-lobe hex cog clearly distinguishable from the 8-ray sun icon
        p.drawEllipse(QPointF(8.0, 8.0), 2.1, 2.1);
        QPainterPath cog;
        constexpr int kTeeth = 6;
        constexpr double kOuter = 5.9;
        constexpr double kInner = 4.3;
        constexpr double kPi = 3.14159265358979323846;
        for (int i = 0; i < kTeeth * 2; ++i) {
            const double angle = (i * kPi / kTeeth) - (kPi / 2.0);
            const double r = (i % 2 == 0) ? kOuter : kInner;
            const QPointF pt(8.0 + std::cos(angle) * r, 8.0 + std::sin(angle) * r);
            if (i == 0) cog.moveTo(pt);
            else cog.lineTo(pt);
        }
        cog.closeSubpath();
        p.drawPath(cog);
    } else if (name == QLatin1String("back")) {
        p.drawLine(QPointF(12.6, 8.0), QPointF(3.4, 8.0));
        QPainterPath arr;
        arr.moveTo(7.0, 4.2);
        arr.lineTo(3.2, 8.0);
        arr.lineTo(7.0, 11.8);
        p.drawPath(arr);
    } else if (name == QLatin1String("branch")) {
        p.drawEllipse(QPointF(4.6, 3.6), 1.4, 1.4);
        p.drawEllipse(QPointF(4.6, 12.4), 1.4, 1.4);
        p.drawEllipse(QPointF(11.4, 5.6), 1.4, 1.4);
        p.drawLine(QPointF(4.6, 5.0), QPointF(4.6, 11.0));
        QPainterPath curve;
        curve.moveTo(11.4, 7.0);
        curve.cubicTo(11.4, 9.4, 4.6, 8.6, 4.6, 11.0);
        p.drawPath(curve);
    } else if (name == QLatin1String("plus")) {
        p.drawLine(QPointF(8.0, 3.2), QPointF(8.0, 12.8));
        p.drawLine(QPointF(3.2, 8.0), QPointF(12.8, 8.0));
    } else if (name == QLatin1String("code")) {
        QPainterPath l;
        l.moveTo(5.2, 4.6);
        l.lineTo(2.2, 8.0);
        l.lineTo(5.2, 11.4);
        p.drawPath(l);
        QPainterPath r;
        r.moveTo(10.8, 4.6);
        r.lineTo(13.8, 8.0);
        r.lineTo(10.8, 11.4);
        p.drawPath(r);
        p.drawLine(QPointF(9.1, 3.5), QPointF(6.9, 12.5));
    } else if (name == QLatin1String("doc")) {
        QPainterPath page;
        page.moveTo(3.5, 2.3);
        page.lineTo(9.8, 2.3);
        page.lineTo(12.5, 5.0);
        page.lineTo(12.5, 13.7);
        page.lineTo(3.5, 13.7);
        page.closeSubpath();
        p.drawPath(page);
        QPainterPath fold;
        fold.moveTo(9.5, 2.3);
        fold.lineTo(9.5, 5.3);
        fold.lineTo(12.5, 5.3);
        p.drawPath(fold);
        p.drawLine(QPointF(5.5, 8.2), QPointF(10.5, 8.2));
        p.drawLine(QPointF(5.5, 10.8), QPointF(9.2, 10.8));
    } else if (name == QLatin1String("close")) {
        p.drawLine(QPointF(4.0, 4.0), QPointF(12.0, 12.0));
        p.drawLine(QPointF(12.0, 4.0), QPointF(4.0, 12.0));
    } else if (name == QLatin1String("spark")) {
        QPainterPath star;
        star.moveTo(8.0, 2.2);
        star.lineTo(9.5, 6.5);
        star.lineTo(13.8, 8.0);
        star.lineTo(9.5, 9.5);
        star.lineTo(8.0, 13.8);
        star.lineTo(6.5, 9.5);
        star.lineTo(2.2, 8.0);
        star.lineTo(6.5, 6.5);
        star.closeSubpath();
        p.drawPath(star);
    } else if (name == QLatin1String("user")) {
        p.drawEllipse(QPointF(8.0, 5.2), 2.3, 2.3);
        QPainterPath body;
        body.moveTo(3.2, 13.2);
        body.cubicTo(3.2, 10.4, 5.2, 9.2, 8.0, 9.2);
        body.cubicTo(10.8, 9.2, 12.8, 10.4, 12.8, 13.2);
        p.drawPath(body);
    } else if (name == QLatin1String("terminal")) {
        QPainterPath ch;
        ch.moveTo(3.0, 4.4);
        ch.lineTo(6.8, 8.0);
        ch.lineTo(3.0, 11.6);
        p.drawPath(ch);
        p.drawLine(QPointF(8.2, 11.6), QPointF(13.0, 11.6));
    } else if (name == QLatin1String("splitV")) {
        p.drawRoundedRect(QRectF(2.3, 3.0, 11.4, 10.0), 1.4, 1.4);
        p.drawLine(QPointF(8.0, 3.0), QPointF(8.0, 13.0));
    } else if (name == QLatin1String("splitH")) {
        p.drawRoundedRect(QRectF(2.3, 3.0, 11.4, 10.0), 1.4, 1.4);
        p.drawLine(QPointF(2.3, 8.0), QPointF(13.7, 8.0));
    } else if (name == QLatin1String("attach")) {
        QPainterPath clip;
        clip.moveTo(11.8, 6.5);
        clip.lineTo(6.6, 11.7);
        clip.cubicTo(5.5, 12.8, 3.8, 12.8, 2.8, 11.7);
        clip.cubicTo(1.8, 10.7, 1.8, 9.0, 2.8, 7.9);
        clip.lineTo(8.6, 2.2);
        clip.cubicTo(9.4, 1.4, 10.7, 1.4, 11.5, 2.2);
        clip.cubicTo(12.3, 3.0, 12.3, 4.3, 11.5, 5.1);
        clip.lineTo(6.0, 10.6);
        clip.cubicTo(5.6, 11.0, 4.9, 11.0, 4.5, 10.6);
        clip.cubicTo(4.1, 10.2, 4.1, 9.5, 4.5, 9.1);
        clip.lineTo(9.4, 4.2);
        p.drawPath(clip);
    } else if (name == QLatin1String("tools")) {
        p.drawLine(QPointF(4.6, 3.3), QPointF(4.6, 12.7));
        p.drawLine(QPointF(11.4, 3.3), QPointF(11.4, 12.7));
        p.drawLine(QPointF(2.8, 6.2), QPointF(6.4, 6.2));
        p.drawLine(QPointF(9.6, 10.0), QPointF(13.2, 10.0));
    } else if (name == QLatin1String("send")) {
        QPainterPath ch;
        ch.moveTo(6.0, 3.6);
        ch.lineTo(10.8, 8.0);
        ch.lineTo(6.0, 12.4);
        p.drawPath(ch);
    } else if (name == QLatin1String("chevronRight")) {
        QPainterPath ch;
        ch.moveTo(6.0, 4.0);
        ch.lineTo(10.0, 8.0);
        ch.lineTo(6.0, 12.0);
        p.drawPath(ch);
    } else if (name == QLatin1String("chevronDown")) {
        QPainterPath ch;
        ch.moveTo(4.0, 6.0);
        ch.lineTo(8.0, 10.0);
        ch.lineTo(12.0, 6.0);
        p.drawPath(ch);
    } else if (name == QLatin1String("minimize")) {
        p.drawLine(QPointF(3.0, 8.0), QPointF(13.0, 8.0));
    } else if (name == QLatin1String("maximize")) {
        p.drawRect(QRectF(3.2, 3.2, 9.6, 9.6));
    } else if (name == QLatin1String("restore")) {
        p.drawRect(QRectF(3.0, 5.2, 7.8, 7.8));
        QPainterPath back;
        back.moveTo(5.2, 5.2);
        back.lineTo(5.2, 3.0);
        back.lineTo(13.0, 3.0);
        back.lineTo(13.0, 10.8);
        back.lineTo(10.8, 10.8);
        p.drawPath(back);
    } else if (name == QLatin1String("sun")) {
        p.drawEllipse(QPointF(8.0, 8.0), 2.5, 2.5);
        for (int i = 0; i < 8; ++i) {
            const double rad = i * 3.14159265 / 4.0;
            p.drawLine(QPointF(8.0 + std::cos(rad) * 4.4, 8.0 + std::sin(rad) * 4.4),
                       QPointF(8.0 + std::cos(rad) * 5.8, 8.0 + std::sin(rad) * 5.8));
        }
    } else if (name == QLatin1String("moon")) {
        QPainterPath m;
        m.moveTo(12.6, 9.8);
        m.arcTo(QRectF(3.2, 3.2, 9.6, 9.6), -22, -238);
        m.cubicTo(6.4, 5.4, 8.6, 9.8, 12.6, 9.8);
        p.drawPath(m);
    } else if (name == QLatin1String("trash")) {
        p.drawLine(QPointF(3.2, 4.5), QPointF(12.8, 4.5));
        QPainterPath cap;
        cap.moveTo(6.0, 4.5);
        cap.lineTo(6.0, 3.0);
        cap.lineTo(10.0, 3.0);
        cap.lineTo(10.0, 4.5);
        p.drawPath(cap);
        QPainterPath bin;
        bin.moveTo(4.5, 4.5);
        bin.lineTo(5.2, 13.0);
        bin.lineTo(10.8, 13.0);
        bin.lineTo(11.5, 4.5);
        p.drawPath(bin);
    } else if (name == QLatin1String("panelLeftClose")) {
        p.drawRoundedRect(QRectF(2.2, 2.6, 11.6, 10.8), 1.6, 1.6);
        p.drawLine(QPointF(6.2, 2.6), QPointF(6.2, 13.4));
        QPainterPath arr;
        arr.moveTo(10.8, 6.0);
        arr.lineTo(8.8, 8.0);
        arr.lineTo(10.8, 10.0);
        p.drawPath(arr);
    } else if (name == QLatin1String("panelLeftOpen")) {
        p.drawRoundedRect(QRectF(2.2, 2.6, 11.6, 10.8), 1.6, 1.6);
        p.drawLine(QPointF(6.2, 2.6), QPointF(6.2, 13.4));
        QPainterPath arr;
        arr.moveTo(8.8, 6.0);
        arr.lineTo(10.8, 8.0);
        arr.lineTo(8.8, 10.0);
        p.drawPath(arr);
    } else if (name == QLatin1String("layoutGrid")) {
        p.drawRoundedRect(QRectF(2.4, 2.4, 4.6, 4.6), 1.0, 1.0);
        p.drawRoundedRect(QRectF(9.0, 2.4, 4.6, 4.6), 1.0, 1.0);
        p.drawRoundedRect(QRectF(2.4, 9.0, 4.6, 4.6), 1.0, 1.0);
        p.drawRoundedRect(QRectF(9.0, 9.0, 4.6, 4.6), 1.0, 1.0);
    } else if (name == QLatin1String("messageSquare")) {
        QPainterPath box;
        box.moveTo(2.6, 3.2);
        box.lineTo(13.4, 3.2);
        box.lineTo(13.4, 10.8);
        box.lineTo(6.2, 10.8);
        box.lineTo(3.4, 13.4);
        box.lineTo(3.4, 10.8);
        box.lineTo(2.6, 10.8);
        box.closeSubpath();
        p.drawPath(box);
    } else if (name == QLatin1String("arrowUp")) {
        p.drawLine(QPointF(8.0, 12.6), QPointF(8.0, 3.4));
        QPainterPath arr;
        arr.moveTo(4.4, 6.8);
        arr.lineTo(8.0, 3.2);
        arr.lineTo(11.6, 6.8);
        p.drawPath(arr);
    } else if (name == QLatin1String("stop")) {
        p.setBrush(color);
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(QRectF(4.2, 4.2, 7.6, 7.6), 1.4, 1.4);
    } else if (name == QLatin1String("zap")) {
        QPainterPath bolt;
        bolt.moveTo(9.0, 2.2);
        bolt.lineTo(3.8, 8.8);
        bolt.lineTo(8.0, 8.8);
        bolt.lineTo(7.0, 13.8);
        bolt.lineTo(12.2, 7.2);
        bolt.lineTo(8.0, 7.2);
        bolt.closeSubpath();
        p.drawPath(bolt);
    } else if (name == QLatin1String("database")) {
        p.drawEllipse(QRectF(3.2, 2.6, 9.6, 3.2));
        p.drawLine(QPointF(3.2, 4.2), QPointF(3.2, 11.8));
        p.drawLine(QPointF(12.8, 4.2), QPointF(12.8, 11.8));
        p.drawArc(QRectF(3.2, 6.4, 9.6, 3.2), 180 * 16, 180 * 16);
        p.drawArc(QRectF(3.2, 10.2, 9.6, 3.2), 180 * 16, 180 * 16);
    } else if (name == QLatin1String("panelRightClose")) {
        p.drawRoundedRect(QRectF(2.2, 2.6, 11.6, 10.8), 1.6, 1.6);
        p.drawLine(QPointF(9.8, 2.6), QPointF(9.8, 13.4));
        QPainterPath arr;
        arr.moveTo(5.4, 6.0);
        arr.lineTo(7.4, 8.0);
        arr.lineTo(5.4, 10.0);
        p.drawPath(arr);
    } else if (name == QLatin1String("panelRightOpen")) {
        p.drawRoundedRect(QRectF(2.2, 2.6, 11.6, 10.8), 1.6, 1.6);
        p.drawLine(QPointF(9.8, 2.6), QPointF(9.8, 13.4));
        QPainterPath arr;
        arr.moveTo(7.4, 6.0);
        arr.lineTo(5.4, 8.0);
        arr.lineTo(7.4, 10.0);
        p.drawPath(arr);
    } else if (name == QLatin1String("folderOpen")) {
        QPainterPath back;
        back.moveTo(2.2, 4.2);
        back.lineTo(6.0, 4.2);
        back.lineTo(7.3, 5.6);
        back.lineTo(13.0, 5.6);
        back.lineTo(13.0, 7.6);
        p.drawPath(back);
        QPainterPath front;
        front.moveTo(2.2, 12.6);
        front.lineTo(3.4, 7.6);
        front.lineTo(14.0, 7.6);
        front.lineTo(12.6, 12.6);
        front.closeSubpath();
        p.drawPath(front);
    } else if (name == QLatin1String("copy")) {
        p.drawRoundedRect(QRectF(5.5, 5.5, 7.5, 7.5), 1.3, 1.3);
        QPainterPath back;
        back.moveTo(4.0, 10.5);
        back.lineTo(3.5, 10.5);
        back.cubicTo(2.8, 10.5, 2.5, 10.1, 2.5, 9.5);
        back.lineTo(2.5, 3.5);
        back.cubicTo(2.5, 2.9, 2.9, 2.5, 3.5, 2.5);
        back.lineTo(9.5, 2.5);
        back.cubicTo(10.1, 2.5, 10.5, 2.9, 10.5, 3.5);
        back.lineTo(10.5, 4.0);
        p.drawPath(back);
    } else if (name == QLatin1String("check")) {
        QPainterPath ck;
        ck.moveTo(3.2, 8.4);
        ck.lineTo(6.4, 11.6);
        ck.lineTo(12.8, 4.6);
        p.drawPath(ck);
    } else if (name == QLatin1String("layers")) {
        QPainterPath top;
        top.moveTo(8.0, 2.6);
        top.lineTo(13.6, 5.6);
        top.lineTo(8.0, 8.6);
        top.lineTo(2.4, 5.6);
        top.closeSubpath();
        p.drawPath(top);
        QPainterPath mid;
        mid.moveTo(2.4, 8.6);
        mid.lineTo(8.0, 11.6);
        mid.lineTo(13.6, 8.6);
        p.drawPath(mid);
        QPainterPath bot;
        bot.moveTo(2.4, 11.4);
        bot.lineTo(8.0, 14.0);
        bot.lineTo(13.6, 11.4);
        p.drawPath(bot);
    } else if (name == QLatin1String("cpu")) {
        p.drawRoundedRect(QRectF(4.6, 4.6, 6.8, 6.8), 1.2, 1.2);
        p.drawRect(QRectF(6.6, 6.6, 2.8, 2.8));
        p.drawLine(QPointF(6.2, 2.4), QPointF(6.2, 4.6));
        p.drawLine(QPointF(9.8, 2.4), QPointF(9.8, 4.6));
        p.drawLine(QPointF(6.2, 11.4), QPointF(6.2, 13.6));
        p.drawLine(QPointF(9.8, 11.4), QPointF(9.8, 13.6));
        p.drawLine(QPointF(2.4, 6.2), QPointF(4.6, 6.2));
        p.drawLine(QPointF(2.4, 9.8), QPointF(4.6, 9.8));
        p.drawLine(QPointF(11.4, 6.2), QPointF(13.6, 6.2));
        p.drawLine(QPointF(11.4, 9.8), QPointF(13.6, 9.8));
    } else if (name == QLatin1String("globe")) {
        p.drawEllipse(QRectF(2.6, 2.6, 10.8, 10.8));
        p.drawEllipse(QRectF(5.6, 2.6, 4.8, 10.8));
        p.drawLine(QPointF(2.6, 8.0), QPointF(13.4, 8.0));
    } else if (name == QLatin1String("box")) {
        QPainterPath hex;
        hex.moveTo(8.0, 2.2);
        hex.lineTo(13.4, 5.2);
        hex.lineTo(13.4, 10.8);
        hex.lineTo(8.0, 13.8);
        hex.lineTo(2.6, 10.8);
        hex.lineTo(2.6, 5.2);
        hex.closeSubpath();
        p.drawPath(hex);
        p.drawLine(QPointF(2.6, 5.2), QPointF(8.0, 8.2));
        p.drawLine(QPointF(13.4, 5.2), QPointF(8.0, 8.2));
        p.drawLine(QPointF(8.0, 8.2), QPointF(8.0, 13.8));
    } else if (name == QLatin1String("refresh")) {
        p.drawArc(QRectF(3.0, 3.0, 10.0, 10.0), 30 * 16, 280 * 16);
        QPainterPath arr;
        arr.moveTo(11.0, 2.8);
        arr.lineTo(12.8, 5.4);
        arr.lineTo(9.8, 5.8);
        p.drawPath(arr);
    } else if (name == QLatin1String("openai")) {
        // Geometric 6-petal interlocking rosette around a central hexagon.
        p.save();
        p.translate(8.0, 8.0);
        QPen knotPen = pen;
        knotPen.setWidthF(qMin(strokeW, 1.30));
        p.setPen(knotPen);
        constexpr qreal kSqrt3 = 1.7320508075688772;
        constexpr qreal a = 1.25;
        constexpr qreal R = 1.72;
        constexpr qreal L = (a + 3.0 * R) / kSqrt3;
        constexpr qreal startY = a / kSqrt3;
        const QRectF arcRect(-a, -L - R, 2.0 * R, 2.0 * R);
        for (int i = 0; i < 6; ++i) {
            p.save();
            p.rotate(i * 60.0);
            QPainterPath petal;
            petal.moveTo(-a, startY);
            petal.lineTo(-a, -L);
            petal.arcTo(arcRect, 180.0, -240.0);
            p.drawPath(petal);
            p.restore();
        }
        p.restore();
    } else if (name == QLatin1String("claude")) {
        // 8-point radial starburst with alternating primary and diagonal ray lengths.
        p.save();
        QPen rayPen = pen;
        rayPen.setWidthF(qMin(strokeW, 1.50));
        p.setPen(rayPen);
        constexpr double kPi = 3.14159265358979323846;
        for (int i = 0; i < 8; ++i) {
            const double rad = i * (kPi / 4.0);
            const qreal outerR = (i % 2 == 0) ? 5.8 : 4.9;
            p.drawLine(QPointF(8.0, 8.0),
                       QPointF(8.0 + std::cos(rad) * outerR, 8.0 + std::sin(rad) * outerR));
        }
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(QPointF(8.0, 8.0), 1.85, 1.85);
        p.restore();
    } else if (name == QLatin1String("gemini")) {
        // Crisp 4-point filled concave star.
        p.save();
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        QPainterPath star;
        star.moveTo(8.0, 1.8);
        star.cubicTo(8.0, 5.6, 10.4, 8.0, 14.2, 8.0);
        star.cubicTo(10.4, 8.0, 8.0, 10.4, 8.0, 14.2);
        star.cubicTo(8.0, 10.4, 5.6, 8.0, 1.8, 8.0);
        star.cubicTo(5.6, 8.0, 8.0, 5.6, 8.0, 1.8);
        star.closeSubpath();
        p.drawPath(star);
        p.restore();
    } else if (name == QLatin1String("search")) {
        p.drawEllipse(QPointF(7.0, 7.0), 4.3, 4.3);
        p.drawLine(QPointF(10.2, 10.2), QPointF(13.6, 13.6));
    } else if (name == QLatin1String("folderPlus")) {
        QPainterPath folder;
        folder.moveTo(2.2, 4.0);
        folder.lineTo(6.1, 4.0);
        folder.lineTo(7.5, 5.5);
        folder.lineTo(13.8, 5.5);
        folder.lineTo(13.8, 12.8);
        folder.lineTo(2.2, 12.8);
        folder.closeSubpath();
        p.drawPath(folder);
        p.save();
        QPen plusPen = pen;
        plusPen.setWidthF(qMin(strokeW, 1.45));
        p.setPen(plusPen);
        p.drawLine(QPointF(8.0, 7.3), QPointF(8.0, 11.1));
        p.drawLine(QPointF(6.1, 9.2), QPointF(9.9, 9.2));
        p.restore();
    } else if (name == QLatin1String("loader")) {
        // Open 270-degree ring centered at (8, 8) for smooth rotational spinning.
        p.drawArc(QRectF(2.8, 2.8, 10.4, 10.4), 90 * 16, -270 * 16);
    } else if (name == QLatin1String("fileDiff")) {
        QPainterPath page;
        page.moveTo(3.2, 2.2);
        page.lineTo(9.6, 2.2);
        page.lineTo(12.8, 5.4);
        page.lineTo(12.8, 13.8);
        page.lineTo(3.2, 13.8);
        page.closeSubpath();
        p.drawPath(page);
        QPainterPath fold;
        fold.moveTo(9.6, 2.2);
        fold.lineTo(9.6, 5.4);
        fold.lineTo(12.8, 5.4);
        p.drawPath(fold);
        p.save();
        QPen diffPen = pen;
        diffPen.setWidthF(qMin(strokeW, 1.35));
        p.setPen(diffPen);
        p.drawLine(QPointF(8.0, 6.2), QPointF(8.0, 9.4));
        p.drawLine(QPointF(6.4, 7.8), QPointF(9.6, 7.8));
        p.drawLine(QPointF(6.4, 11.4), QPointF(9.6, 11.4));
        p.restore();
    } else if (name == QLatin1String("panelLeft")) {
        p.drawRoundedRect(QRectF(2.2, 2.6, 11.6, 10.8), 1.6, 1.6);
        p.drawLine(QPointF(6.0, 2.6), QPointF(6.0, 13.4));
    } else if (name == QLatin1String("panelRight")) {
        p.drawRoundedRect(QRectF(2.2, 2.6, 11.6, 10.8), 1.6, 1.6);
        p.drawLine(QPointF(10.0, 2.6), QPointF(10.0, 13.4));
    }

    p.end();
    return img;
}
