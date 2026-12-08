// The icons of the Device Manager's rail, one for each page, stroked with the painter's pen in a box of 18 × 18 units
#pragma once
#include <QPainter>
#include <functional>
#include <QPainterPath>
#include <cmath>

namespace devman::railicons {
inline void draw(QPainter &p, const QRectF &box, const std::function<void(QPainterPath &, QPainter &)> &shape)
{
    p.save();
    p.translate(box.topLeft());
    p.scale(box.width() / 18.0, box.height() / 18.0);
    QPen pen = p.pen();
    pen.setWidthF(pen.widthF() * 18.0 / box.width());
    p.setPen(pen);
    QPainterPath path;
    shape(path, p);
    p.drawPath(path);
    p.restore();
}
inline void arc(QPainterPath &path, QPointF c, double r, double from, double span)
{
    path.arcMoveTo(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r), from);
    path.arcTo(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r), from, span);
}
// A source and the waves it sends
inline void osc(QPainter &p, const QRectF &b)
{
    draw(p, b, [](QPainterPath &path, QPainter &) {
        path.addEllipse(QPointF(4.5, 9), 1.4, 1.4);
        for (double r : {4.5, 7.5, 10.5}) arc(path, QPointF(4.5, 9), r, -38, 76);
    });
}
// A lens over what it reads
inline void oscquery(QPainter &p, const QRectF &b)
{
    draw(p, b, [](QPainterPath &path, QPainter &) {
        path.addEllipse(QPointF(7.5, 7.5), 5, 5);
        path.moveTo(11.2, 11.2);
        path.lineTo(16, 16);
        path.moveTo(5.2, 6.4);
        path.lineTo(9.8, 6.4);
        path.moveTo(5.2, 8.8);
        path.lineTo(8.4, 8.8);
    });
}
// The five pins of a DIN connector
inline void midi(QPainter &p, const QRectF &b)
{
    draw(p, b, [](QPainterPath &path, QPainter &) {
        arc(path, QPointF(9, 9), 7, 235, 250); // the shell, open at the bottom (its notch)
        const QPointF pins[] = {{3.9, 8.4}, {5.3, 5.3}, {9, 4.2}, {12.7, 5.3}, {14.1, 8.4}};
        for (const QPointF &pin : pins) path.addEllipse(pin, 0.7, 0.7);
        path.moveTo(7.6, 12.5);
        path.lineTo(10.4, 12.5);
    });
}
// Three faders of a lighting desk
inline void dmx(QPainter &p, const QRectF &b)
{
    draw(p, b, [](QPainterPath &path, QPainter &) {
        const double xs[] = {4.5, 9, 13.5}, ys[] = {6.5, 11.5, 8.5};
        for (int i = 0; i < 3; ++i) {
            path.moveTo(xs[i], 2.5);
            path.lineTo(xs[i], 15.5);
            path.addRoundedRect(QRectF(xs[i] - 2.1, ys[i] - 1.3, 4.2, 2.6), 1, 1);
        }
    });
}
// A clock
inline void timecode(QPainter &p, const QRectF &b)
{
    draw(p, b, [](QPainterPath &path, QPainter &) {
        path.addEllipse(QPointF(9, 9), 6.8, 6.8);
        path.moveTo(9, 9);
        path.lineTo(9, 5);
        path.moveTo(9, 9);
        path.lineTo(12, 10.8);
    });
}
// A loudspeaker and its sound
inline void audio(QPainter &p, const QRectF &b)
{
    draw(p, b, [](QPainterPath &path, QPainter &) {
        path.moveTo(2.5, 7);
        path.lineTo(5.5, 7);
        path.lineTo(9.5, 3.5);
        path.lineTo(9.5, 14.5);
        path.lineTo(5.5, 11);
        path.lineTo(2.5, 11);
        path.closeSubpath();
        arc(path, QPointF(9.5, 9), 4.2, -45, 90);
        arc(path, QPointF(9.5, 9), 7, -45, 90);
    });
}
// Lines in time
inline void timeline(QPainter &p, const QRectF &b)
{
    draw(p, b, [](QPainterPath &path, QPainter &) {
        path.addRoundedRect(QRectF(2, 3, 7, 3), 1.2, 1.2);
        path.addRoundedRect(QRectF(6, 7.5, 10, 3), 1.2, 1.2);
        path.addRoundedRect(QRectF(3.5, 12, 6, 3), 1.2, 1.2);
    });
}
// The lines of a log
inline void log(QPainter &p, const QRectF &b)
{
    draw(p, b, [](QPainterPath &path, QPainter &) {
        const double ends[] = {15.5, 11.5, 14, 8.5};
        for (int i = 0; i < 4; ++i) {
            path.moveTo(2.5, 3.5 + i * 3.8);
            path.lineTo(ends[i], 3.5 + i * 3.8);
        }
    });
}
} // namespace devman::railicons
