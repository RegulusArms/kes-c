#include "viewer.h"

#include "drives.h"
#include "focus.h"
#include "fileops.h"
#include "imgedit.h"
#include "menus.h"
#include "metadata.h"
#include "paint.h"
#include "places.h"
#include "prefs.h"
#include "thumbs.h"
#include "undo.h"
#include "util.h"
#include "uwp.h"
#include "widgets.h"
#include "windows.h"

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDir>
#include <QDrag>
#include <QFileSystemWatcher>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImageReader>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScreen>
#include <QStackedLayout>
#include <QVBoxLayout>
#include <QWheelEvent>

using namespace util;

static const QSet<QString> ANIMATABLE = {".gif", ".webp", ".avif", ".jxl", ".mng", ".apng"};
static const QString FULL = "\x01full";   // pending: a full-size decode of the path before it

// A rounded dark box with text in it, placed in `area` by `where`
static void bubble(QPainter &p, const QRect &area, const QString &text, Qt::Alignment where, double grow = 1.05)
{
    QFont f = p.font();
    f.setPointSizeF(f.pointSizeF() * grow);
    p.setFont(f);
    QRect r = p.fontMetrics().boundingRect(text).adjusted(-12, -6, 12, 6);
    QRect inner = area.adjusted(12, 12, -12, -12);
    int x = where & Qt::AlignRight ? inner.right() - r.width() : where & Qt::AlignHCenter ? inner.center().x() - r.width() / 2 : inner.left();
    int y = where & Qt::AlignBottom ? inner.bottom() - r.height() : where & Qt::AlignVCenter ? inner.center().y() - r.height() / 2 : inner.top();
    r.moveTopLeft(QPoint(x, y));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 160));
    p.drawRoundedRect(QRectF(r), 8, 8);
    p.setPen(QColor("#eee"));
    p.drawText(r, Qt::AlignCenter, text);
}

// ================================================================ ViewerCanvas

ViewerCanvas::ViewerCanvas(QWidget *parent) : QWidget(parent)
{
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);
    setMinimumSize(80, 60);
    osd_timer.setSingleShot(true);
    osd_timer.setInterval(1200);
    connect(&osd_timer, &QTimer::timeout, this, [this]() { update(); });
}

void ViewerCanvas::set_image(const QPixmap &pm, QSize f)
{
    pix = pm;
    full = f.isEmpty() ? pm.size() : f;
    message.clear();
    clamp();
    update();
}

void ViewerCanvas::clear_image(const QString &msg)
{
    pix = QPixmap();
    full = QSize();
    message = msg;
    update();
}

void ViewerCanvas::reset_view()
{
    zoom.reset();
    offset = QPointF(0, 0);
    rotation = 0;
    flip_h = false;
    stop_crop();
    update();
}

QSizeF ViewerCanvas::img_size() const
{
    if (full.isEmpty())
        return {1, 1};
    return rotation % 180 ? QSizeF(full.height(), full.width()) : QSizeF(full);
}

double ViewerCanvas::fit_scale() const
{
    QSizeF s = img_size();
    double f = std::min(width() / s.width(), height() / s.height());
    return (upscale || f < 1) ? f : 1.0;
}

double ViewerCanvas::scale() const { return zoom ? *zoom : fit_scale(); }

QPointF ViewerCanvas::center() const { return QPointF(width() / 2.0, height() / 2.0) + offset; }

void ViewerCanvas::set_zoom(double z, std::optional<QPointF> anchor)
{
    double old = scale();
    z = std::max(0.02, std::min(z, 40.0));
    QPointF mid(width() / 2.0, height() / 2.0);
    QPointF a = anchor ? *anchor : mid;
    QPointF img_pt = (a - center()) / old;
    zoom = z;
    offset = a - mid - img_pt * z;
    clamp();
    show_osd(QString("%1%").arg(qRound(z * 100)));
    Q_EMIT view_changed();
}

void ViewerCanvas::fit()
{
    zoom.reset();
    offset = QPointF(0, 0);
    show_osd(tx("Fit"));
    Q_EMIT view_changed();
}

void ViewerCanvas::toggle_zoom_at(QPointF pos)
{
    if (zoom && std::fabs(*zoom - fit_scale()) > 1e-3)
        fit();
    else
        set_zoom(fit_scale() < 0.999 ? 1.0 : fit_scale() * 2, pos);
}

void ViewerCanvas::rotate(int deg)
{
    rotation = ((rotation + deg) % 360 + 360) % 360;
    zoom.reset();
    offset = QPointF(0, 0);
    stop_crop();
    update();
}

void ViewerCanvas::flip()
{
    flip_h = !flip_h;
    stop_crop();
    update();
}

void ViewerCanvas::show_osd(const QString &text)
{
    osd = text;
    osd_timer.start();
    update();
}

QString ViewerCanvas::osd_text() const { return osd_timer.isActive() ? osd : QString(); }

void ViewerCanvas::start_crop()
{
    cropping = true;
    crop = QRectF();
    update();
}

void ViewerCanvas::stop_crop()
{
    cropping = false;
    crop = QRectF();
    dragging = false;
    update();
}

QRect ViewerCanvas::crop_rect() const
{
    QRect bounds(QPoint(0, 0), img_size().toSize());
    return crop.normalized().toAlignedRect().intersected(bounds);
}

QPointF ViewerCanvas::to_image(QPointF w) const
{
    QSizeF t = img_size();
    return (w - center()) / scale() + QPointF(t.width() / 2, t.height() / 2);
}

void ViewerCanvas::clamp()
{
    QSizeF s = img_size();
    double sc = scale();
    double mx = std::max(0.0, (s.width() * sc - width()) / 2);
    double my = std::max(0.0, (s.height() * sc - height()) / 2);
    offset = QPointF(std::max(-mx, std::min(mx, offset.x())), std::max(-my, std::min(my, offset.y())));
}

void ViewerCanvas::draw_image(QPainter &p)
{
    double s = scale();
    if (!pix.isNull() && !full.isEmpty()) {
        double fw = full.width(), fh = full.height();
        p.setRenderHint(QPainter::SmoothPixmapTransform, s * fw / pix.width() < 2.5);
        QPointF c = center();
        QTransform t;
        t.translate(c.x(), c.y());
        t.rotate(rotation);
        t.scale(flip_h ? -s : s, s);
        p.setTransform(t);
        p.drawPixmap(QRectF(-fw / 2, -fh / 2, fw, fh), pix, QRectF(pix.rect()));
        p.resetTransform();
    } else if (!message.isEmpty()) {
        p.setPen(QColor("#aaa"));
        p.drawText(rect(), Qt::AlignCenter, message);
    }
}

void ViewerCanvas::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor("#111"));
    double s = scale();
    if (under) {
        int x = divider_x();
        p.setClipRect(QRect(0, 0, x, height()));
        draw_image(p);
        p.setClipRect(QRect(x, 0, width() - x, height()));
        under->draw_image(p);
        p.setClipping(false);
        p.setPen(QPen(QColor(255, 255, 255, 220), 2));
        p.drawLine(QPointF(x, 0), QPointF(x, height()));
        QRectF knob(x - 9, height() / 2.0 - 18, 18, 36);   // the handle
        p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(QColor(255, 255, 255, 220));
        p.setPen(QPen(QColor(0, 0, 0, 120), 1));
        p.drawRoundedRect(knob, 6, 6);
        p.setRenderHint(QPainter::Antialiasing, false);
    } else {
        draw_image(p);
    }
    if (cropping && !pix.isNull()) {
        QSizeF t = img_size();
        QPointF origin = center() - QPointF(t.width() * s / 2, t.height() * s / 2);
        QRectF img_r(origin, t * s);
        QRectF c = crop.normalized();
        QRectF sel = c.isEmpty() ? QRectF() : QRectF(origin + c.topLeft() * s, c.size() * s).intersected(img_r);
        QPainterPath shade;   // odd-even: the selection is a hole in it
        shade.addRect(img_r);
        if (!sel.isEmpty())
            shade.addRect(sel);
        p.fillPath(shade, QColor(0, 0, 0, 150));
        if (!sel.isEmpty()) {
            p.setPen(QPen(Qt::white, 1, Qt::DashLine));
            p.setBrush(Qt::NoBrush);
            p.drawRect(sel);
        }
        QRect r = crop_rect();
        bubble(p, rect(), sel.isEmpty() ? tx("Drag over the part to keep · Esc: cancel")
                                        : tx("%1 × %2 · Enter: crop · Esc: cancel").arg(r.width()).arg(r.height()),
               Qt::AlignBottom | Qt::AlignHCenter);
    }
    if (!overlay.isEmpty())
        bubble(p, rect(), overlay, Qt::AlignTop | Qt::AlignLeft);
    if (!tag.isEmpty())
        bubble(p, rect(), tag, Qt::AlignTop | Qt::AlignRight, 1.6);
    if (osd_timer.isActive())
        bubble(p, rect(), osd, Qt::AlignCenter, 1.5);
}

void ViewerCanvas::resizeEvent(QResizeEvent *ev)
{
    if (under) {
        under->resize(size());
        under->clamp();
    }
    clamp();
    QWidget::resizeEvent(ev);
}

void ViewerCanvas::wheelEvent(QWheelEvent *ev)
{
    int dy = ev->angleDelta().y();
    if (!(ev->modifiers() & Qt::ControlModifier) || !dy) {
        ev->ignore();   // the viewer: next / previous image
        return;
    }
    set_zoom(scale() * (dy > 0 ? 1.15 : 1 / 1.15), ev->position());
}

bool ViewerCanvas::fits() const
{
    if (pix.isNull())
        return false;
    QSizeF s = img_size() * scale();
    return s.width() <= width() + 0.5 && s.height() <= height() + 0.5;
}

void ViewerCanvas::mousePressEvent(QMouseEvent *ev)
{
    if (ev->button() != Qt::LeftButton) {
        ev->ignore();   // back / forward / middle: the viewer's
        return;
    }
    // the slider: a press on the divider, or anywhere while nothing can be panned, moves it (Alt+drag still takes
    // the image out)
    if (under && !cropping && !(ev->modifiers() & Qt::AltModifier) && (near_divider(ev->position()) || fits())) {
        dragging_split = true;
        split = std::clamp(ev->position().x() / std::max(1, width()), 0.0, 1.0);
        update();
        return;
    }
    dragging = true;
    drag_out_armed = !cropping && !pix.isNull() && (fits() || (ev->modifiers() & Qt::AltModifier));
    if (cropping) {
        QSizeF t = img_size();
        QPointF q = to_image(ev->position());
        crop_anchor = QPointF(std::clamp(q.x(), 0.0, t.width()), std::clamp(q.y(), 0.0, t.height()));
        crop = QRectF(crop_anchor, crop_anchor);
        update();
        return;
    }
    drag_start = ev->position();
    drag_offset = offset;
}

void ViewerCanvas::mouseMoveEvent(QMouseEvent *ev)
{
    Q_EMIT pointer_moved();
    if (dragging_split) {
        split = std::clamp(ev->position().x() / std::max(1, width()), 0.0, 1.0);
        update();
        return;
    }
    if (!dragging) {
        setCursor(cropping ? Qt::CrossCursor : under && (near_divider(ev->position()) || fits()) ? Qt::SplitHCursor : Qt::ArrowCursor);
        return;
    }
    if (cropping) {
        QSizeF t = img_size();
        QPointF q = to_image(ev->position());
        crop = QRectF(crop_anchor, QPointF(std::clamp(q.x(), 0.0, t.width()), std::clamp(q.y(), 0.0, t.height())));
        update();
        return;
    }
    if (drag_out_armed) {   // nothing to pan (or Alt held): the image goes out as a file
        if ((ev->position() - drag_start).manhattanLength() >= QApplication::startDragDistance()) {
            dragging = drag_out_armed = false;
            Q_EMIT drag_out();
        }
        return;
    }
    setCursor(Qt::ClosedHandCursor);
    if (!zoom)
        zoom = fit_scale();
    offset = drag_offset + (ev->position() - drag_start);
    clamp();
    update();
    Q_EMIT view_changed();
}

bool ViewerCanvas::near_divider(QPointF pos) const { return std::fabs(pos.x() - divider_x()) <= 12; }

void ViewerCanvas::mouseReleaseEvent(QMouseEvent *)
{
    dragging = drag_out_armed = dragging_split = false;
    setCursor(cropping ? Qt::CrossCursor : Qt::ArrowCursor);
}

void ViewerCanvas::mouseDoubleClickEvent(QMouseEvent *ev)
{
    if (ev->button() == Qt::LeftButton && !cropping)
        toggle_zoom_at(ev->position());
    else
        ev->ignore();
}

bool ViewerCanvas::event(QEvent *ev)
{
    if (ev->type() == QEvent::NativeGesture) {   // a touchpad's pinch
        auto *g = static_cast<QNativeGestureEvent *>(ev);
        if (g->gestureType() == Qt::ZoomNativeGesture) {
            set_zoom(scale() * (1 + g->value()), g->position());
            return true;
        }
        if (g->gestureType() == Qt::SmartZoomNativeGesture) {
            toggle_zoom_at(g->position());
            return true;
        }
    }
    return QWidget::event(ev);
}

// ================================================================ Filmstrip

static const int CELL = 84;

Filmstrip::Filmstrip(QWidget *parent) : QWidget(parent)
{
    setFixedHeight(88);
    setFocusPolicy(Qt::NoFocus);
    if (auto *tm = ThumbnailManager::instance())
        connect(tm, &ThumbnailManager::updated, this, [this](const QString &p) {
            if (asked.contains(p))
                update();
        });
}

void Filmstrip::set_items(const QStringList &p, int cur)
{
    paths = p;
    current = cur;
    update();
}

QRect Filmstrip::cell_rect(int i) const { return QRect(width() / 2 - CELL / 2 + (i - current) * CELL, 0, CELL, height()); }

int Filmstrip::index_at(QPoint pos) const
{
    int i = current + int(std::floor((pos.x() - (width() / 2 - CELL / 2)) / double(CELL)));
    return i >= 0 && i < paths.size() ? i : -1;
}

QPixmap Filmstrip::thumb(const QString &path)
{
    auto *tm = ThumbnailManager::instance();
    if (!tm)
        return QPixmap();
    auto it = stats.find(path);
    if (it == stats.end()) {
        struct stat st;
        bool ok = stat_(path, st) && (drives::slow_root(path).isEmpty() || drives::previews_allowed(path));
        it = stats.insert(path, ok ? qMakePair(qint64(st.st_mtime), qint64(st.st_size)) : qMakePair(qint64(-1), qint64(-1)));
    }
    if (it->first < 0)
        return QPixmap();
    asked.insert(path);
    return tm->get(path, it->first, false, 128, it->second, this);
}

void Filmstrip::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor("#181818"));
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    int half = width() / 2 / CELL + 2;
    for (int i = std::max(0, current - half); i < std::min<int>(paths.size(), current + half + 1); ++i) {
        QRect r = cell_rect(i).adjusted(6, 8, -6, -8);
        QPixmap pm = thumb(paths[i]);
        p.setOpacity(i == current ? 1.0 : 0.6);
        if (pm.isNull()) {
            p.fillRect(r, QColor("#2a2a2a"));
        } else {
            QSize s = pm.size().scaled(r.size(), Qt::KeepAspectRatio);
            p.drawPixmap(QRect(r.center() - QPoint(s.width() / 2, s.height() / 2), s), pm);
        }
        p.setOpacity(1);
        if (i == current) {
            p.setPen(QPen(QColor("#d9652f"), 2));
            p.setBrush(Qt::NoBrush);
            p.drawRect(r.adjusted(-3, -3, 3, 3));
        }
    }
}

void Filmstrip::mousePressEvent(QMouseEvent *ev)
{
    int i = index_at(ev->position().toPoint());
    if (ev->button() == Qt::LeftButton && i >= 0)
        Q_EMIT activated(i);
    else
        ev->ignore();
}

void Filmstrip::wheelEvent(QWheelEvent *ev)
{
    QPoint d = ev->angleDelta();
    wheel_acc += std::abs(d.x()) > std::abs(d.y()) ? -d.x() : d.y();
    if (std::abs(wheel_acc) >= 120) {
        int i = std::max(0, std::min<int>(current + (wheel_acc > 0 ? -1 : 1), paths.size() - 1));
        wheel_acc = 0;
        if (i != current)
            Q_EMIT activated(i);
    }
}

// ================================================================ Histogram

Histogram::Histogram(QWidget *parent) : QWidget(parent)
{
    setMinimumHeight(90);
    for (auto &b : bins)
        b = QVector<int>(256, 0);
}

void Histogram::set_image(const QPixmap &pm)
{
    for (auto &b : bins)
        b.fill(0);
    if (!pm.isNull()) {
        QImage img = pm.toImage().scaled(256, 256, Qt::KeepAspectRatio, Qt::FastTransformation).convertToFormat(QImage::Format_RGB32);
        for (int y = 0; y < img.height(); ++y) {
            auto *line = reinterpret_cast<const QRgb *>(img.constScanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                ++bins[0][qRed(line[x])];
                ++bins[1][qGreen(line[x])];
                ++bins[2][qBlue(line[x])];
            }
        }
    }
    update();
}

void Histogram::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor("#151515"));
    int top = 1;
    for (const auto &b : bins)
        for (int i = 1; i < 255; ++i)   // not the ends: clipped highlights and shadows would flatten the rest
            top = std::max(top, b[i]);
    p.setRenderHint(QPainter::Antialiasing);
    p.setCompositionMode(QPainter::CompositionMode_Plus);
    const QColor colors[3] = {QColor(200, 40, 40), QColor(40, 170, 40), QColor(50, 80, 220)};
    double w = width(), h = height() - 2;
    for (int c = 0; c < 3; ++c) {
        QPainterPath path(QPointF(0, height()));
        for (int i = 0; i < 256; ++i)
            path.lineTo(i * w / 255, height() - std::min(1.0, bins[c][i] / double(top)) * h);
        path.lineTo(w, height());
        path.closeSubpath();
        p.fillPath(path, colors[c]);
    }
}

// ================================================================ ViewerInfo

ViewerInfo::ViewerInfo(QWidget *parent) : QScrollArea(parent)
{
    setObjectName("viewer_info");
    setWidgetResizable(true);
    setFixedWidth(340);
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::NoFocus);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *box = new QWidget;
    box->setObjectName("viewer_info_box");
    auto *v = new QVBoxLayout(box);
    v->setContentsMargins(14, 14, 14, 14);
    v->setSpacing(10);
    title = new QLabel;
    title->setWordWrap(true);
    QFont f = title->font();
    f.setBold(true);
    f.setPointSizeF(f.pointSizeF() * 1.15);
    title->setFont(f);
    histogram = new Histogram;
    rows_box = new QWidget;
    rows = new QVBoxLayout(rows_box);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(6);
    v->addWidget(title);
    v->addWidget(histogram);
    v->addWidget(rows_box);
    v->addStretch(1);
    setWidget(box);
    setStyleSheet("#viewer_info, #viewer_info_box { background: #1b1b1b; } #viewer_info QLabel { color: #ddd; }");
    QPalette pal = palette();
    pal.setColor(QPalette::Link, QColor("#7ab7ff"));   // the map link, readable on the dark panel
    setPalette(pal);
}

void ViewerInfo::wheelEvent(QWheelEvent *ev)
{
    // the scroll bar ignores a turn it can't use (the details fit, or they're at that end), which would then reach
    // ImageViewer::wheelEvent and change the image
    QScrollArea::wheelEvent(ev);
    ev->accept();
}

void ViewerInfo::row(const QString &k, const QString &v, bool rich, int at)
{
    auto *l = new QLabel(tx("<span style=\"color:#8a8a8a\">%1</span><br>%2").arg(k.toHtmlEscaped(), rich ? v : v.toHtmlEscaped()));
    l->setWordWrap(true);
    l->setTextInteractionFlags(rich ? Qt::TextBrowserInteraction : Qt::TextSelectableByMouse);
    l->setOpenExternalLinks(rich);
    rows->insertWidget(at, l);
}

void ViewerInfo::clear_rows()
{
    while (QLayoutItem *it = rows->takeAt(0)) {
        delete it->widget();
        delete it;
    }
}

QString ViewerInfo::text() const
{
    QStringList out{title->text()};
    for (int i = 0; i < rows->count(); ++i) {   // in the order shown
        QWidget *w = rows->itemAt(i)->widget();
        if (auto *l = qobject_cast<QLabel *>(w))
            out << l->text();
        else if (auto *e = qobject_cast<QPlainTextEdit *>(w))
            out << e->toPlainText();
        else if (w)
            for (QLabel *l : w->findChildren<QLabel *>())
                out << l->text();
    }
    return out.join('\n');
}

void ViewerInfo::show_path(const QString &p)
{
    if (p == path)
        return;
    path = p;
    loaded = false;
    map_url.clear();
    int my = ++gen;
    clear_rows();
    title->setText(basename(p));
    struct stat st;
    if (stat_(p, st)) {
        row(tx("Size"), human_size(qint64(st.st_size)));
        row(tx("Modified"), i18n::date_time(QDateTime::fromSecsSinceEpoch(st.st_mtime)));
    }
    row(tx("Folder"), dirname(p));
    auto *reading = new QLabel(tx("Reading its details…"));
    rows->addWidget(reading);
    QPointer<ViewerInfo> self(this);
    fileops::run_task(
        this, "",
        [p]() {
            QVariantMap r;
            QVariantList basic, ai, all;
            for (const auto &[k, v] : metadata::basic_info(p))
                basic << QVariant(QStringList{k, v});
            for (const auto &[k, v] : metadata::ai_info(p))
                ai << QVariant(QStringList{k, v});
            QList<metadata::MetaRow> full = metadata::full_metadata(p);
            for (const metadata::MetaRow &m : full)
                all << QVariant(QStringList{m.group, m.tag, m.value});
            double lat, lon;
            bool has_gps = metadata::gps_position(p, &lat, &lon);
            if (has_gps)
                r["gps"] = QVariantList{lat, lon};
            // its place, position and altitude, in the order shown; with an EXIF position, the "Position" row is shown
            // as that (with its map link), put after the place when only EXIF has one
            metadata::Rows loc = metadata::location_info(full);
            bool position = std::any_of(loc.begin(), loc.end(), [](const auto &kv) { return kv.first == tx("Position"); });
            if (has_gps && !position)
                loc.insert(!loc.isEmpty() && loc.first().first == tx("Location") ? 1 : 0, qMakePair(tx("Position"), QString()));
            QVariantList location;
            for (const auto &[k, v] : loc)
                location << QVariant(QStringList{k, v});
            r["location"] = location;
            r["basic"] = basic;
            r["ai"] = ai;
            r["all"] = all;
            return QVariant(r);
        },
        [self, my, reading](const QVariant &res) {
            if (!self || self->gen != my)
                return;
            delete reading;
            QVariantMap r = res.toMap();
            QVariantList gps = r.value("gps").toList();
            // where it was taken first, above the file's own details (size, date, folder): its place, its GPS position
            // (the EXIF one with a map link, else one given only in XMP), its altitude
            QString gps_text;
            for (const QVariant &x : r.value("basic").toList())
                if (x.toStringList().value(0) == tx("GPS"))
                    gps_text = x.toStringList().value(1);
            int at = 0;
            for (const QVariant &x : r.value("location").toList()) {
                QStringList kv = x.toStringList();
                bool position = kv.value(0) == tx("Position");
                if (position && gps.size() == 2) {
                    QString lat = QString::number(gps[0].toDouble(), 'f', 6), lon = QString::number(gps[1].toDouble(), 'f', 6);
                    self->map_url = QString("https://www.openstreetmap.org/?mlat=%1&mlon=%2#map=16/%1/%2").arg(lat, lon);
                    self->row(tx("GPS"), tx("%1 · <a href=\"%2\">Show on a map</a>").arg(gps_text.toHtmlEscaped(), self->map_url), true, at++);
                } else {
                    self->row(kv.value(0), kv.value(1), false, at++);
                }
            }
            for (const QVariant &x : r.value("basic").toList()) {
                QStringList kv = x.toStringList();
                if (kv.value(0) != tx("GPS") || gps.size() != 2)
                    self->row(kv.value(0), kv.value(1));
            }
            for (const QVariant &x : r.value("ai").toList()) {
                QString k = x.toStringList().value(0), v = x.toStringList().value(1);
                if (v.size() <= 60 && !v.contains('\n')) {
                    self->row(k, v);
                    continue;
                }
                auto *lab = new QLabel(tx("<span style=\"color:#8a8a8a\">%1</span>").arg(k.toHtmlEscaped()));
                auto *ed = new QPlainTextEdit(v);
                ed->setReadOnly(true);
                ed->setMaximumHeight(120);
                auto *btn = new QPushButton(tx("Copy"));
                btn->setFocusPolicy(Qt::NoFocus);
                QObject::connect(btn, &QPushButton::clicked, self, [v]() { QGuiApplication::clipboard()->setText(v); });
                self->rows->addWidget(lab);
                self->rows->addWidget(ed);
                self->rows->addWidget(btn, 0, Qt::AlignLeft);
            }
            QString html, group;
            for (const QVariant &x : r.value("all").toList()) {
                QStringList m = x.toStringList();
                if (m.value(0) != group) {
                    group = m.value(0);
                    html += QString("%1<b>%2</b><br>").arg(html.isEmpty() ? "" : "<br>", group.toHtmlEscaped());
                }
                QString v = m.value(2);
                if (v.size() > 200)
                    v = v.left(200) + "…";
                html += QString("<span style=\"color:#8a8a8a\">%1</span> %2<br>").arg(m.value(1).toHtmlEscaped(), v.toHtmlEscaped());
            }
            if (!html.isEmpty()) {
                auto *all = new QLabel("<span style=\"color:#8a8a8a\">" + tx("All metadata") + "</span><br><br>" + html);   // notr: markup
                all->setWordWrap(true);
                all->setTextInteractionFlags(Qt::TextSelectableByMouse);
                self->rows->addWidget(all);
            }
            self->loaded = true;
            Q_EMIT self->details_loaded();
        },
        true);
}

// ================================================================ ImageViewer

ImageViewer::ImageViewer(const QStringList &paths_, int idx, Callbacks callbacks)
    : QWidget(nullptr, Qt::Window), paths(paths_), cb(std::move(callbacks))
{
    setAttribute(Qt::WA_DeleteOnClose);
    index = std::max(0, std::min<int>(idx, paths.size() - 1));
    pool.setMaxThreadCount(3);
    connect(this, &ImageViewer::loaded, this, &ImageViewer::on_loaded, Qt::QueuedConnection);
    connect(&slideshow, &QTimer::timeout, this, [this]() { navigate(1, true); });
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(320, 240);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, QColor("#111"));
    setPalette(pal);
    setAutoFillBackground(true);

    canvas = new ViewerCanvas;
    pinned = new ViewerCanvas;
    pinned->hide();
    filmstrip = new Filmstrip;
    info = new ViewerInfo;
    auto *canvases = new QHBoxLayout;
    canvases->setContentsMargins(0, 0, 0, 0);
    canvases->setSpacing(2);
    canvases->addWidget(pinned);
    canvases->addWidget(canvas);
    auto *col = new QVBoxLayout;
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(0);
    col->addLayout(canvases, 1);
    col->addWidget(filmstrip);
    view_page = new QWidget;
    pages = new QStackedLayout(this);
    pages->setContentsMargins(0, 0, 0, 0);
    pages->addWidget(view_page);
    auto *top = new QHBoxLayout(view_page);
    top->setContentsMargins(0, 0, 0, 0);
    top->setSpacing(0);
    top->addLayout(col, 1);
    top->addWidget(info);
    filmstrip->setVisible(settings().value("viewer_filmstrip", true).toBool());
    info->setVisible(settings().value("viewer_info_panel", false).toBool());
    keep_zoom = settings().value("viewer_keep_zoom", false).toBool();
    connect(filmstrip, &Filmstrip::activated, this, [this](int i) { go_to(i); });
    for (ViewerCanvas *c : {canvas, pinned}) {
        connect(c, &ViewerCanvas::view_changed, this, [this, c]() {
            link_view(c, c == canvas ? pinned : canvas);
            want_full(c, c == canvas ? shown : pinned_path);
            update_overlay();
        });
        connect(c, &ViewerCanvas::pointer_moved, this, [this]() {
            if (isFullScreen())
                hide_cursor.start();
        });
        connect(c, &ViewerCanvas::drag_out, this, [this, c]() { drag_out(c); });
    }
    hide_cursor.setSingleShot(true);
    hide_cursor.setInterval(2000);
    connect(&hide_cursor, &QTimer::timeout, this, [this]() {
        if (isFullScreen())
            for (ViewerCanvas *c : {canvas, pinned})
                c->setCursor(Qt::BlankCursor);
    });
    QByteArray geo = settings().value("viewer_geometry").toByteArray();
    if (geo.isEmpty() || !restoreGeometry(geo))
        resize(1200, 800);
    add_shortcuts();
    show_current();
}

ImageViewer::~ImageViewer()
{
    pool.clear();
    pool.waitForDone();
}

void ImageViewer::ask(QWidget *box)
{
    if (on_question)
        on_question(box);
}

// ------------------------------------------------------------ loading

int ImageViewer::screen_side() const
{
    QScreen *s = screen() ? screen() : QGuiApplication::primaryScreen();
    if (!s)
        return 4096;
    return std::max(1024, qRound(std::max(s->geometry().width(), s->geometry().height()) * s->devicePixelRatio()));
}

// Decoded at screen size unless `full` (most images are bigger than the screen, and decoding less is faster and
// takes less memory); full size is asked for when zoomed in past that (want_full).
void ImageViewer::request(const QString &path, bool full)
{
    auto it = cache.constFind(path);
    if (it != cache.constEnd() && (it->is_full || !full || it->pix.isNull()))
        return;
    QString key = full ? path + FULL : path;
    if (pending.contains(key) || pending.contains(path + FULL))
        return;
    pending << key;
    int side = screen_side(), gen = generation.value(path);
    pool.start([this, path, full, side, gen]() {
        if (is_raw(path) && !full) {   // RAW: the camera's embedded preview first, turned the right way up
            QSize real;
            QImage img = thumbs::raw_preview(path, side, &real);
            if (!img.isNull() && (img.width() > img.height()) != (real.width() > real.height()))
                real.transpose();   // (a preview that couldn't be turned: shown as it is, not squeezed)
            Q_EMIT loaded(path, img, real, img.size() == real, gen);
            return;
        }
        QImageReader reader(path);
        reader.setAutoTransform(true);
        QSize stored = reader.size();
        if (!full && stored.isValid() && std::max(stored.width(), stored.height()) > side)
            reader.setScaledSize(stored.scaled(side, side, Qt::KeepAspectRatio));
        QImage img = reader.read();
        QSize real = stored.isValid() ? stored : img.size();
        if (!img.isNull() && (img.width() > img.height()) != (real.width() > real.height()))
            real.transpose();   // turned by its orientation tag
        Q_EMIT loaded(path, img, real, full || img.size() == real, gen);
    });
}

void ImageViewer::on_loaded(const QString &path, const QImage &img, QSize full, bool is_full, int gen)
{
    if (gen != generation.value(path))   // started before the file was deleted, moved or saved over: out of date
        return;
    pending.remove(path);
    pending.remove(path + FULL);
    auto it = cache.constFind(path);
    if (it != cache.constEnd() && it->is_full && !is_full)
        return;
    cache.insert(path, Entry{img.isNull() ? QPixmap() : QPixmap::fromImage(img), full, is_full});
    cache_order.removeAll(path);
    cache_order << path;
    for (int i = 0; cache_order.size() > 7 && i < cache_order.size();) {
        if (cache_order[i] == shown || cache_order[i] == pinned_path) {
            ++i;
            continue;
        }
        cache.remove(cache_order.takeAt(i));
    }
    if (path == shown && !movie)
        show_on(canvas, path);
    if (compare && path == pinned_path)
        show_on(pinned, path);
}

void ImageViewer::show_on(ViewerCanvas *c, const QString &path)
{
    auto it = cache.constFind(path);
    if (it == cache.constEnd())
        return;
    if (it->pix.isNull()) {
        c->clear_image(tx("Cannot display this image"));
    } else if (c == canvas && path == shown && !steps.isEmpty()) {   // the edits, previewed on the decoded copy
        QSize real;
        c->set_image(QPixmap::fromImage(imgedit::preview(it->pix.toImage(), it->full, steps, &real)), real);
        want_full(c, path);
    } else {
        c->set_image(it->pix, it->full);
        want_full(c, path);
    }
    if (c == canvas) {
        update_overlay();
        if (!info->isHidden())
            info->set_histogram(it->pix);
    } else if (compare == 3) {   // A is drawn by B's canvas
        canvas->update();
    }
}

void ImageViewer::want_full(ViewerCanvas *c, const QString &path)
{
    auto it = cache.constFind(path);
    if (it != cache.constEnd() && !it->is_full && !it->pix.isNull() && !c->pix.isNull() &&
        c->scale() * c->full.width() > c->pix.width() * 1.05)
        request(path, true);
}

QString ImageViewer::current() const { return paths.isEmpty() ? QString() : paths[index]; }

void ImageViewer::update_title()
{
    QString path = current();
    setWindowTitle(QString("%1 — %2/%3").arg(basename(path), QString::number(index + 1), QString::number(paths.size())));
}

void ImageViewer::show_current()
{
    if (paths.isEmpty()) {
        close();
        return;
    }
    QString path = current();
    std::optional<double> z = canvas->zoom;
    QPointF off = canvas->offset;
    canvas->reset_view();
    steps.clear();   // saved or asked about by leave_image
    if (keep_zoom && z && !shown.isEmpty()) {
        canvas->zoom = z;
        canvas->offset = off;
    }
    shown = path;
    stop_movie();
    struct stat st;
    shown_bytes = stat_(path, st) ? qint64(st.st_size) : -1;
    update_title();
    // full-size decodes no longer on screen go (they're big); screen-size ones stay, for going back
    for (auto it = cache.begin(); it != cache.end();) {
        if (it->is_full && it.key() != path && it.key() != pinned_path &&
            std::max(it->pix.width(), it->pix.height()) > screen_side()) {
            cache_order.removeAll(it.key());
            it = cache.erase(it);
        } else {
            ++it;
        }
    }
    bool animated = false;
    if (ANIMATABLE.contains(ext_of(path))) {
        QImageReader reader(path);
        animated = reader.supportsAnimation() && reader.imageCount() != 1;
    }
    if (animated) {
        movie = new QMovie(path, QByteArray(), this);
        connect(movie, &QMovie::frameChanged, this, &ImageViewer::movie_frame);
        movie->start();
    } else if (cache.contains(path)) {
        show_on(canvas, path);
    } else {
        // the preview from the thumbnail cache meanwhile, if there's one (embedded previews are what it's made from
        // for RAW photos), then the image itself
        QPixmap thumb;
        if (auto *tm = ThumbnailManager::instance(); tm && shown_bytes >= 0)
            thumb = tm->get(path, qint64(st.st_mtime), false, 256, shown_bytes, this);
        if (thumb.isNull())
            canvas->clear_image(tx("Loading…"));
        else
            canvas->set_image(thumb, thumb.size().scaled(canvas->size(), Qt::KeepAspectRatio));
        request(path);
    }
    for (int d : {1, -1, 2}) {
        int j = index + d;
        if (j >= 0 && j < paths.size())
            request(paths[j]);
    }
    filmstrip->set_items(paths, index);
    if (!info->isHidden())
        info->show_path(path);
    update_overlay();
}

void ImageViewer::movie_frame()
{
    if (movie) {
        QPixmap pm = movie->currentPixmap();
        canvas->set_image(pm, pm.size());
    }
}

void ImageViewer::stop_movie()
{
    if (movie) {
        movie->stop();
        movie->deleteLater();
        movie = nullptr;
    }
}

void ImageViewer::update_overlay()
{
    QString path = current();
    canvas->overlay.clear();
    pinned->overlay.clear();
    if (show_overlay && !path.isEmpty()) {
        QSize full = cache.contains(path) && steps.isEmpty() ? cache.value(path).full : canvas->full;
        QStringList parts{basename(path), QString("%1 / %2").arg(index + 1).arg(paths.size())};
        if (!full.isEmpty())
            parts << QString("%1 × %2").arg(full.width()).arg(full.height());
        if (shown_bytes >= 0)
            parts << human_size(shown_bytes);
        parts << QString("%1%").arg(qRound(canvas->scale() * 100));
        if (places::is_starred(path))
            parts << "★";
        if (slideshow.isActive())
            parts << tx("▶ slideshow");
        if (!steps.isEmpty())
            parts << tx("✎ not saved (Ctrl+S saves, Esc undoes)");
        if (compare == 3)   // A is under B, its line hidden
            parts << tx("A: %1").arg(basename(pinned_path));
        canvas->overlay = parts.join("    ");
        if (compare)
            pinned->overlay = QString("%1    %2%").arg(basename(pinned_path)).arg(qRound(pinned->scale() * 100));
    }
    canvas->update();
    pinned->update();
}

void ImageViewer::update_layout()
{
    pinned->setVisible(compare == 1 || (compare == 2 && showing_a));
    canvas->setVisible(compare != 2 || !showing_a);
    pinned->tag = compare ? "A" : "";
    canvas->tag = compare == 3 ? "B ◂ ▸ A" : compare ? "B" : "";
    canvas->under = compare == 3 ? pinned : nullptr;
    if (compare == 3) {   // A, hidden, drawn by B's canvas at its size and view
        pinned->resize(canvas->size());
        pinned->clamp();
        link_view(canvas, pinned);
    }
    update_overlay();
}

// Comparing: the other image follows the same zoom (relative to fitting the window) and the same part of it
void ImageViewer::link_view(ViewerCanvas *from, ViewerCanvas *to)
{
    if (!compare || linking || to->full.isEmpty() || from->full.isEmpty())
        return;
    linking = true;
    if (!from->zoom) {
        to->zoom.reset();
        to->offset = QPointF(0, 0);
    } else {
        to->zoom = from->scale() / from->fit_scale() * to->fit_scale();
        to->offset = from->offset * (to->scale() * to->img_size().width()) / (from->scale() * from->img_size().width());
    }
    to->clamp();
    to->update();
    want_full(to, to == canvas ? shown : pinned_path);
    linking = false;
}

// ------------------------------------------------------------ navigation

void ImageViewer::navigate(int step, bool wrap)
{
    if (paths.isEmpty())
        return;
    int n = index + step;
    if (wrap)
        n = ((n % int(paths.size())) + int(paths.size())) % int(paths.size());
    go_to(n);
}

void ImageViewer::go_to(int n)
{
    n = std::max(0, std::min<int>(n, paths.size() - 1));
    if (n == index && shown == current())
        return;
    leave_image();
    index = n;
    show_current();
}

// Leaving an image turned with R / L / H: its rotation is saved, or asked about, as Preferences say
void ImageViewer::leave_image()
{
    if (!shown.isEmpty() && !steps.isEmpty()) {
        ask_edit(shown, all_steps(), 1);
        return;
    }
    if (shown.isEmpty() || (canvas->rotation == 0 && !canvas->flip_h))
        return;
    QString mode = settings().value("viewer_save_rotation", "ask").toString();
    if (mode == "never" || !lexists(shown) || imgedit::rotation_method(shown).isEmpty())
        return;
    if (mode == "always")
        write_rotation(shown, canvas->rotation, canvas->flip_h);
    else
        ask_rotation(shown, canvas->rotation, canvas->flip_h, false);
}

void ImageViewer::ask_rotation(const QString &path, int rotation, bool flip, bool closing_viewer)
{
    QString how = imgedit::rotation_method(path);
    auto *box = new QMessageBox(QMessageBox::Question, tx("Save Rotation"),
                                tx("Save the rotation of “%1”?").arg(basename(path)), QMessageBox::NoButton, this);
    box->setInformativeText(how == "pixels" ? tx("It's written again, turned, in the same lossless format.")
                                            : tx("Only its orientation tag changes: the image itself isn't re-encoded."));
    QAbstractButton *save = box->addButton(tx("Save"), QMessageBox::AcceptRole);
    QAbstractButton *always = box->addButton(tx("Always Save"), QMessageBox::AcceptRole);
    QAbstractButton *dont = box->addButton(tx("Don't Save"), QMessageBox::DestructiveRole);
    QAbstractButton *cancel = closing_viewer ? box->addButton(QMessageBox::Cancel) : nullptr;
    box->setDefaultButton(qobject_cast<QPushButton *>(save));
    QPointer<ImageViewer> self(this);
    ask_box(box, [self, path, rotation, flip, closing_viewer, save, always, dont](QAbstractButton *b) {
        if (!self)
            return;
        if (b == always)
            prefs::set("viewer_save_rotation", "always");
        if (b == save || b == always)
            self->write_rotation(path, rotation, flip);
        if (closing_viewer && (b == save || b == always || b == dont))
            self->close_after_question();
    });
    Q_UNUSED(cancel);
    ask(box);
}

// Closing when the question asked on closing is answered: once its click has been handled (from inside the question's
// own click, a child window of this one, Qt 6.4 leaves the viewer open)
void ImageViewer::close_after_question()
{
    closing = true;
    QTimer::singleShot(0, this, [this]() { close(); });
}

bool ImageViewer::write_rotation(const QString &path, int rotation, bool flip)
{
    try {
        imgedit::save_rotation(path, rotation, flip);
    } catch (const Error &e) {
        warn(this, tx("Save Rotation"), e.message());
        return false;
    }
    after_write(path);
    return true;
}

// A file deleted, moved or changed: its decoded copies go, and decodes of it still running are dropped when they end
// (one that ends after the file has gone would otherwise cache "can't read it", shown if Ctrl+Z puts it back)
void ImageViewer::forget(const QString &path)
{
    cache.remove(path);
    cache_order.removeAll(path);
    pending.remove(path);
    pending.remove(path + FULL);
    ++generation[path];
}

// The file changed under its decoded copies: they go, and what shows it is decoded again
void ImageViewer::after_write(const QString &path)
{
    forget(path);
    if (auto *tm = ThumbnailManager::instance())
        tm->invalidate(path);
    if (path == pinned_path) {
        pinned->reset_view();
        request(path);
    }
    if (path == shown && !movie) {
        steps.clear();
        canvas->reset_view();
        struct stat st;
        shown_bytes = stat_(path, st) ? qint64(st.st_size) : -1;
        request(path);
    }
    Q_EMIT saved(path);
}

void ImageViewer::save_changes()
{
    if (!steps.isEmpty()) {
        ask_edit(shown, all_steps(), 0);
        return;
    }
    if (canvas->rotation == 0 && !canvas->flip_h) {
        canvas->show_osd(tx("It isn't turned (R, L, H turn it)"));
        return;
    }
    if (imgedit::rotation_method(shown).isEmpty()) {
        warn(this, tx("Save Rotation"), tx("Kestrel can't save a rotation of “%1” without losing quality.").arg(basename(shown)));
        return;
    }
    if (write_rotation(shown, canvas->rotation, canvas->flip_h))
        canvas->show_osd(tx("Rotation saved"));
}

void ImageViewer::delete_current()
{
    QString path = current();
    if (!path.isEmpty() && cb.on_delete && cb.on_delete(path)) {
        removed << qMakePair(path, index);
        drop_current();
    }
}

void ImageViewer::drop_current()
{
    QString path = current();
    canvas->reset_view();   // its rotation went with it
    paths.removeAt(index);
    forget(path);
    if (path == pinned_path) {
        compare = 0;
        pinned_path.clear();
        update_layout();
    }
    index = std::max(0, std::min<int>(index, paths.size() - 1));
    shown.clear();
    show_current();
}

// ------------------------------------------------------------ the folder's new images

void ImageViewer::follow_folder(const QString &dir)
{
    if (dir.isEmpty() || folder_watch || !drives::slow_root(dir).isEmpty())
        return;
    followed = dir;
    folder_watch = new QFileSystemWatcher(this);
    folder_watch->addPath(dir);
    rescan.setSingleShot(true);
    rescan.setInterval(1000);
    // not restarted by each change: a folder written to all the time is still scanned once a second
    connect(folder_watch, &QFileSystemWatcher::directoryChanged, this, [this]() {
        if (!rescan.isActive())
            rescan.start();
    });
    connect(&rescan, &QTimer::timeout, this, &ImageViewer::scan_folder);
}

// Listed off the GUI thread: on a drive busy with another program a listing (or a stat) can take seconds. Hidden
// files (parts being written, Kestrel's among them) are left out, and so are files changed in the last second, which
// may still be being written: they're looked at again a second later.
void ImageViewer::scan_folder()
{
    if (followed.isEmpty())
        return;
    if (scanning) {
        scan_again = true;
        return;
    }
    scanning = true;
    QString dir = followed;
    pool.start([this, dir]() {
        QStringList found;
        bool busy = false;
        qint64 now = QDateTime::currentMSecsSinceEpoch();
        for (const QString &name : QDir(dir).entryList(QDir::Files | QDir::NoDotAndDotDot)) {
            QString p = join(dir, name);
            struct stat st;
            if (!is_image(p) || !stat_(p, st))
                continue;
            if (now - (qint64(st.st_mtim.tv_sec) * 1000 + st.st_mtim.tv_nsec / 1000000) < 1000) {
                busy = true;
                continue;
            }
            found << p;
        }
        QMetaObject::invokeMethod(this, [this, found, busy]() {
            scanning = false;
            add_found(found);
            if (busy || scan_again) {
                scan_again = false;
                if (!rescan.isActive())
                    rescan.start();
            }
        }, Qt::QueuedConnection);
    });
}

void ImageViewer::add_found(const QStringList &found)
{
    QSet<QString> have(paths.begin(), paths.end());
    for (const auto &r : removed)   // trashed or moved from here: Ctrl+Z puts them back in their place
        have << r.first;
    QStringList fresh;
    for (const QString &p : found)
        if (!have.contains(p))
            fresh << p;
    if (fresh.isEmpty() || paths.isEmpty())
        return;
    natural_sort(fresh);
    QStringList order = cb.folder_order ? cb.folder_order(followed) : QStringList();
    for (const QString &p : fresh) {
        // after the nearest image before it in the folder's order (or before the nearest after it); not there yet
        // (the folder's view hasn't seen it): at the end
        int at = paths.size(), k = order.indexOf(p);
        if (k >= 0) {
            QHash<QString, int> pos;
            for (int i = 0; i < paths.size(); ++i)
                pos.insert(paths[i], i);
            int j = k - 1;
            while (j >= 0 && !pos.contains(order[j]))
                --j;
            if (j >= 0) {
                at = pos[order[j]] + 1;
            } else {
                j = k + 1;
                while (j < order.size() && !pos.contains(order[j]))
                    ++j;
                if (j < order.size())
                    at = pos[order[j]];
            }
        }
        paths.insert(at, p);
        if (at <= index)
            ++index;
    }
    filmstrip->set_items(paths, index);
    update_title();
    update_overlay();
}

// ------------------------------------------------------------ quick actions

QStringList ImageViewer::recent_folders() { return history_settings().value("viewer_recent_folders").toStringList(); }

void ImageViewer::remember_folder(const QString &folder)
{
    if (!prefs::get("history_viewer_folders").toBool())
        return;
    QStringList l = recent_folders();
    l.removeAll(folder);
    l.prepend(folder);
    history_settings().setValue("viewer_recent_folders", l.mid(0, 9));
}

void ImageViewer::transfer(const QString &folder, const QString &op) { transfer_file(current(), folder, op); }

void ImageViewer::transfer_file(const QString &path, const QString &folder_in, const QString &op)
{
    QString folder = rstrip(folder_in, '/');
    if (path.isEmpty() || folder.isEmpty() || !cb.on_transfer)
        return;
    if (folder == dirname(path)) {
        canvas->show_osd(tx("It's in that folder already"));
        return;
    }
    remember_folder(folder);
    cb.on_transfer(path, folder, op);
    if (op == "move") {
        int i = paths.indexOf(path);
        if (i >= 0) {
            removed << qMakePair(path, i);
            if (i == index) {
                drop_current();
            } else {
                paths.removeAt(i);
                if (i < index)
                    --index;
                filmstrip->set_items(paths, index);
                update_overlay();
            }
        }
    }
    canvas->show_osd((op == "move" ? tx("Moving to %1") : tx("Copying to %1")).arg(basename(folder)));
}

void ImageViewer::transfer_recent(int n, const QString &op)
{
    QStringList l = recent_folders();
    if (n < 1 || n > l.size()) {
        canvas->show_osd(tx("No recent folder %1 yet (M or C picks one)").arg(n));
        return;
    }
    transfer(l[n - 1], op);
}

void ImageViewer::choose_transfer(const QString &op)
{
    QString path = current();
    if (path.isEmpty())
        return;
    QStringList l = recent_folders();
    QPointer<ImageViewer> self(this);
    choose_folder(this, op == "move" ? "Move To" : "Copy To", l.isEmpty() ? dirname(path) : l.first(),
                  [self, path, op](const QString &d) {
                      if (self && self->paths.contains(path))   // re-read: it may be gone from the list meanwhile
                          self->transfer_file(path, d, op);
                  });
}

void ImageViewer::undo()
{
    if (!cb.on_undo)
        return;
    QPointer<ImageViewer> self(this);
    cb.on_undo([self]() {
        if (!self)
            return;
        int to = -1;
        for (int k = self->removed.size() - 1; k >= 0; --k) {
            auto [p, i] = self->removed[k];
            if (!lexists(p) || self->paths.contains(p))
                continue;
            int at = std::min<int>(i, self->paths.size());
            self->paths.insert(at, p);
            if (at <= self->index)
                ++self->index;
            if (to >= at)
                ++to;
            to = to < 0 ? at : to;
            self->removed.removeAt(k);
        }
        if (to >= 0) {
            self->go_to(to);
            self->canvas->show_osd(tx("Put back"));
        }
    });
}

void ImageViewer::toggle_star()
{
    QString path = current();
    if (path.isEmpty())
        return;
    bool on = !places::is_starred(path);
    places::set_starred({path}, on);
    canvas->show_osd(on ? tx("★ Starred") : tx("Not starred"));
    update_overlay();
}

void ImageViewer::toggle_pin()
{
    QString path = current();
    if (path.isEmpty())
        return;
    bool on = !places::is_pinned(path);
    places::set_pinned({path}, on);
    canvas->show_osd(on ? tx("Pinned in its folder") : tx("Not pinned"));
}

// ------------------------------------------------------------ edits

void ImageViewer::start_crop()
{
    if (compare)
        canvas->show_osd(tx("Stop comparing first (X)"));
    else if (movie)
        canvas->show_osd(tx("Animations can't be cropped"));
    else if (!cache.contains(shown) || canvas->pix.isNull())
        canvas->show_osd(tx("Still loading"));
    else
        canvas->start_crop();
}

void ImageViewer::finish_crop()
{
    QRect r = canvas->crop_rect();
    canvas->stop_crop();
    if (r.width() < 2 || r.height() < 2)
        return;
    add_edit(r, QSize());
}

void ImageViewer::resize_image()
{
    if (compare || movie || !cache.contains(shown)) {
        canvas->show_osd(compare ? tx("Stop comparing first (X)") : movie ? tx("Animations can't be resized") : tx("Still loading"));
        return;
    }
    QString path = shown;
    QSize now = canvas->img_size().toSize();
    QPointer<ImageViewer> self(this);
    ask_text(this, tx("Resize"),
             tx("“%1” is %2 × %3. New size: a percentage (50%), width × height (1920x1080), or the longer side "
                     "in pixels (1920):")
                 .arg(basename(path), QString::number(now.width()), QString::number(now.height())),
             "50%", [self, path, now](const QString &t) {
                 if (!self || self->shown != path)
                     return;
                 QSize s = imgedit::parse_size(t, now);
                 if (s.isEmpty())
                     warn(self, tx("Resize"), tx("“%1” isn't a size Kestrel understands.").arg(t));
                 else
                     self->add_edit(QRect(), s);
             });
}

void ImageViewer::add_edit(const QRect &crop, const QSize &size)
{
    steps << imgedit::Edit{canvas->rotation, canvas->flip_h, crop, size};
    canvas->reset_view();   // its rotation is in the step now
    show_on(canvas, shown);
    update_overlay();
    canvas->show_osd(QString("%1 × %2").arg(canvas->full.width()).arg(canvas->full.height()));
}

QList<imgedit::Edit> ImageViewer::all_steps() const
{
    QList<imgedit::Edit> l = steps;
    if (canvas->rotation || canvas->flip_h)
        l << imgedit::Edit{canvas->rotation, canvas->flip_h, QRect(), QSize()};
    return l;
}

void ImageViewer::discard_edits()
{
    steps.clear();
    canvas->reset_view();
    show_on(canvas, shown);
    update_overlay();
    canvas->show_osd(tx("Edits undone"));
}

void ImageViewer::ask_edit(const QString &src, const QList<imgedit::Edit> &edits, int how)
{
    bool crops = false, sizes = false;
    for (const imgedit::Edit &e : edits) {
        crops |= !e.crop.isEmpty();
        sizes |= !e.size.isEmpty();
    }
    QString what = crops && sizes ? "edited" : crops ? "cropped" : sizes ? "resized" : "turned";   // (in the new file's name)
    QString title = crops && !sizes ? TX_NOOP("Crop") : sizes && !crops ? TX_NOOP("Resize") : TX_NOOP("Edit");   // (and the undo label)
    QString question = crops && sizes ? tx("Save the edited image as a new file, “%1”, or replace “%2” with it?")
                       : crops        ? tx("Save the cropped image as a new file, “%1”, or replace “%2” with it?")
                       : sizes        ? tx("Save the resized image as a new file, “%1”, or replace “%2” with it?")
                                      : tx("Save the turned image as a new file, “%1”, or replace “%2” with it?");
    ask_save(src, what, title, question, how,
             [edits](const QString &from, const QString &to) { imgedit::save_edit(from, to, edits); });
}

void ImageViewer::ask_save(const QString &src, const QString &what, const QString &title, const QString &question,
                           int how, std::function<void(const QString &, const QString &)> write, int paint_rev)
{
    bool can_replace = imgedit::can_write(src);
    auto *box = new QMessageBox(QMessageBox::Question, tx(title),
                                question.arg(basename(imgedit::new_name(src, what)), basename(src)), QMessageBox::NoButton, this);
    box->setInformativeText(can_replace ? tx("Replacing the original can't be undone.")
                                        : tx("Kestrel can't write this format, so it can only make a new JPEG file."));
    QAbstractButton *as_new = box->addButton(tx("Save as New File"), QMessageBox::AcceptRole);
    QAbstractButton *replace = can_replace ? box->addButton(tx("Replace Original"), QMessageBox::DestructiveRole) : nullptr;
    QAbstractButton *discard = how ? box->addButton(tx("Discard"), QMessageBox::RejectRole) : nullptr;
    if (how != 1)
        box->addButton(QMessageBox::Cancel);
    box->setDefaultButton(qobject_cast<QPushButton *>(as_new));
    QPointer<ImageViewer> self(this);
    ask_box(box, [self, src, what, title, write, how, paint_rev, as_new, replace, discard](QAbstractButton *b) {
        if (!self)
            return;
        bool save = b && (b == as_new || b == replace);
        if (how == 2 && (save || (b && b == discard)))
            self->close_after_question();   // the save goes on without the viewer
        if (how == 3 && (save || (b && b == discard)))
            self->stop_paint(true);         // back to the view; the save goes on
        if (!save)
            return;
        bool over = b == replace;
        QString dst = over ? src : imgedit::new_name(src, what);   // named now: one may have appeared meanwhile
        fileops::run_task(
            nullptr, tx("Saving %1").arg(basename(dst)),
            [src, dst, write]() -> QVariant {
                try {
                    write(src, dst);
                    return QString();
                } catch (const Error &x) {
                    return x.message();
                }
            },
            [self, src, dst, over, title, paint_rev](const QVariant &res) {
                if (!res.toString().isEmpty()) {
                    warn(self, tx(title), res.toString());
                    return;
                }
                // still painting what was saved: that's the file being edited now, saved as it was then
                bool in_paint = self && paint_rev >= 0 && self->painting() && self->paint->source() == src;
                if (in_paint) {
                    self->paint->set_source(dst);
                    if (self->paint->revision == paint_rev)
                        self->paint->mark_saved(paint_rev);
                    Q_EMIT self->paint->status(tx("Saved as %1").arg(basename(dst)));
                }
                if (over) {
                    undo::record("none", title, {});   // what was replaced is gone
                    if (self) {
                        self->after_write(src);
                        self->canvas->show_osd(tx("Saved"));
                    }
                    return;
                }
                undo::record_paths("create", title, {dst});
                if (!self)
                    return;
                int i = self->paths.indexOf(src);
                if (i < 0)
                    return;
                self->paths.insert(i + 1, dst);
                if (in_paint) {   // the view moves on to the new file when paint mode ends
                    self->steps.clear();   // (painted into it)
                    self->canvas->reset_view();
                    self->index = i + 1;
                    self->filmstrip->set_items(self->paths, self->index);
                    self->update_title();
                } else if (self->shown == src) {   // still on it (Ctrl+S): the new file is shown, the original as it was
                    self->steps.clear();
                    self->canvas->reset_view();
                    self->go_to(i + 1);
                } else {
                    if (self->index > i)
                        ++self->index;
                    self->filmstrip->set_items(self->paths, self->index);
                    self->update_overlay();
                }
                Q_EMIT self->saved(dst);
            },
            true);
    });
    ask(box);
}

// ------------------------------------------------------------ paint mode

bool ImageViewer::painting() const { return paint && pages->currentWidget() == paint; }

void ImageViewer::start_paint()
{
    if (painting() || paint_loading)
        return;
    if (compare) {
        canvas->show_osd(tx("Stop comparing first (X)"));
        return;
    }
    if (movie) {
        canvas->show_osd(tx("Animations can't be painted on"));
        return;
    }
    if (shown.isEmpty() || !cache.contains(shown) || canvas->pix.isNull()) {
        canvas->show_osd(tx("Still loading"));
        return;
    }
    QString src = shown;
    QList<imgedit::Edit> edits = all_steps();
    slideshow.stop();
    paint_loading = true;
    QPointer<ImageViewer> self(this);
    fileops::run_task(
        this, tx("Opening %1").arg(basename(src)),
        [src, edits]() -> QVariant {
            QImageReader reader(src);
            reader.setAutoTransform(true);
            QImage img = reader.read();
            if (img.isNull())
                return tx("Couldn't read %1: %2").arg(basename(src), reader.errorString());
            for (const imgedit::Edit &e : edits)
                img = imgedit::apply(img, e);
            return QVariant::fromValue(img);
        },
        [self, src](const QVariant &res) {
            if (!self)
                return;
            self->paint_loading = false;
            if (self->shown != src || self->painting())
                return;
            if (res.typeId() == QMetaType::QString) {
                warn(self, tx("Paint"), res.toString());
                return;
            }
            if (!self->paint) {
                self->paint = new PaintEditor;
                self->pages->addWidget(self->paint);
                connect(self->paint, &PaintEditor::save_wanted, self, [v = self.data()]() { v->save_painting(0); });
                connect(self->paint, &PaintEditor::done_wanted, self, [v = self.data()]() { v->stop_paint(); });
            }
            for (QAction *a : self->actions())   // the viewer's keys (letters, arrows) are the editor's now
                a->setEnabled(false);
            self->pages->setCurrentWidget(self->paint);
            self->paint->start(src, res.value<QImage>());
        },
        true);
}

void ImageViewer::save_painting(int how)
{
    if (!paint)
        return;
    QImage pic = paint->image();
    ask_save(paint->source(), "edited", TX_NOOP("Edit"),
             tx("Save the edited image as a new file, “%1”, or replace “%2” with it?"), how,
             [pic](const QString &from, const QString &to) { imgedit::save_image(from, to, pic); }, paint->revision);
}

void ImageViewer::stop_paint(bool discard)
{
    if (!painting())
        return;
    if (!discard && paint->modified()) {
        save_painting(3);
        return;
    }
    paint->commit_text();
    pages->setCurrentWidget(view_page);
    for (QAction *a : actions())
        a->setEnabled(true);
    setFocus();
    if (current() != shown)   // saved as a new file meanwhile: that one's shown
        show_current();
    else
        update_overlay();
}

void ImageViewer::straighten()
{
    QString path = shown;
    if (path.isEmpty())
        return;
    if (!imgedit::can_straighten(path)) {
        canvas->show_osd(tx("Nothing to straighten: no orientation tag turns it"));
        return;
    }
    try {
        imgedit::straighten(path);
    } catch (const Error &e) {
        warn(this, tx("Straighten"), e.message());
        return;
    }
    after_write(path);
    canvas->show_osd(tx("Straightened"));
}

// ------------------------------------------------------------ view

ViewerCanvas *ImageViewer::active() const { return compare == 2 && showing_a ? pinned : canvas; }

void ImageViewer::fit() { active()->fit(); }

void ImageViewer::toggle_filmstrip()
{
    bool on = filmstrip->isHidden();
    filmstrip->setVisible(on);
    prefs::set("viewer_filmstrip", on);
}

void ImageViewer::toggle_info()
{
    bool on = info->isHidden();
    info->setVisible(on);
    prefs::set("viewer_info_panel", on);
    if (on && !shown.isEmpty()) {
        info->show_path(shown);
        info->set_histogram(cache.value(shown).pix);
    }
}

void ImageViewer::toggle_overlay()
{
    show_overlay = !show_overlay;
    update_overlay();
}

void ImageViewer::toggle_keep_zoom()
{
    keep_zoom = !keep_zoom;
    prefs::set("viewer_keep_zoom", keep_zoom);
    canvas->show_osd(keep_zoom ? tx("Zoom kept from image to image") : tx("Each image fits the window"));
}

void ImageViewer::toggle_compare()
{
    if (compare) {
        compare = 0;
        pinned_path.clear();
        pinned->clear_image(QString());
        update_layout();
        return;
    }
    if (paths.size() < 2) {
        canvas->show_osd(tx("Comparing needs two images"));
        return;
    }
    if (!steps.isEmpty()) {
        canvas->show_osd(tx("Save (Ctrl+S) or undo (Esc) the edits first"));
        return;
    }
    leave_image();
    compare = 1;
    showing_a = false;
    pinned_path = current();
    pinned->reset_view();
    pinned->rotation = canvas->rotation;   // A as it was shown
    pinned->flip_h = canvas->flip_h;
    canvas->rotation = 0;
    canvas->flip_h = false;
    if (cache.contains(pinned_path))
        show_on(pinned, pinned_path);
    else
        request(pinned_path);
    update_layout();
    go_to(index + 1 < paths.size() ? index + 1 : index - 1);   // B: the next one
}

void ImageViewer::toggle_ab()
{
    if (!compare) {
        canvas->show_osd(tx("Not comparing (X compares)"));
        return;
    }
    compare = compare == 2 ? 1 : 2;
    showing_a = false;
    update_layout();
}

void ImageViewer::toggle_slider()
{
    if (!compare) {
        canvas->show_osd(tx("Not comparing (X compares)"));
        return;
    }
    compare = compare == 3 ? 1 : 3;
    showing_a = false;
    canvas->split = 0.5;
    update_layout();
}

void ImageViewer::compare_first_two(int mode)
{
    if (paths.size() < 2)
        return;
    if (compare)
        toggle_compare();
    go_to(0);
    toggle_compare();   // A: the first, B: the next one
    if (mode == 2)
        toggle_ab();
    else if (mode == 3)
        toggle_slider();
}

void ImageViewer::flip_ab()
{
    if (compare != 2)
        return;
    showing_a = !showing_a;
    update_layout();
    link_view(showing_a ? canvas : pinned, active());
}

void ImageViewer::toggle_fullscreen()
{
    if (isFullScreen()) {
        showNormal();
        for (ViewerCanvas *c : {canvas, pinned})
            c->setCursor(Qt::ArrowCursor);
    } else {
        showFullScreen();
        hide_cursor.start();
    }
    prefs::set("viewer_fullscreen", isFullScreen());   // the next viewer opens the same way
}

void ImageViewer::toggle_slideshow()
{
    if (slideshow.isActive())
        slideshow.stop();
    else
        slideshow.start(settings().value("slideshow_secs", 4).toInt() * 1000);
    update_overlay();
}

namespace {

// A file's data for a drag or the clipboard: the file (its URL), and its picture for apps that only take pixels: its
// own bytes in its own type, and PNG (or a QImage, in Kestrel) made only when an app asks for it.
class ImageMime : public QMimeData {
public:
    explicit ImageMime(const QString &path) : path(path), type(mime_for(path, 0).name()) {}
    QStringList formats() const override
    {
        QStringList f = QMimeData::formats();
        for (const QString &t : {type, QString("image/png"), QString("application/x-qt-image")})
            if (t.startsWith("image/") || t == "application/x-qt-image")
                if (!f.contains(t))
                    f << t;
        return f;
    }

protected:
    QVariant retrieveData(const QString &fmt, QMetaType t) const override
    {
        if (fmt == type && type.startsWith("image/") && fmt != "image/png")
            return read_file(path);
        if (fmt == "image/png" || fmt == "application/x-qt-image") {
            if (type == "image/png" && fmt == "image/png")
                return read_file(path);
            QImageReader reader(path);
            reader.setAutoTransform(true);
            QImage img = reader.read();
            if (fmt == "application/x-qt-image")
                return img;
            QByteArray png;
            QBuffer buf(&png);
            buf.open(QIODevice::WriteOnly);
            img.save(&buf, "PNG");
            return png;
        }
        return QMimeData::retrieveData(fmt, t);
    }

private:
    QString path, type;
};

}  // namespace

QMimeData *ImageViewer::image_data(ViewerCanvas *c, bool clipboard, QString *file)
{
    QString path = c == pinned ? pinned_path : shown;
    if (path.isEmpty())
        return nullptr;
    QList<imgedit::Edit> edits = c == pinned ? QList<imgedit::Edit>() : steps;
    if (c->rotation || c->flip_h)
        edits << imgedit::Edit{c->rotation, c->flip_h, QRect(), QSize()};
    QString handed = path;
    if (!edits.isEmpty()) {
        // not saved: a copy as shown, in a folder of its own (its name as the original's) in Kestrel's cache; copies
        // a day old go
        QString root = join(APP_CACHE(), "viewer-copies");
        try {
            for (const QString &n : listdir(root)) {
                struct stat st;
                if (stat_(join(root, n), st) && ::time(nullptr) - st.st_mtime > 86400)
                    rmtree(join(root, n));
            }
        } catch (const OSError &) {
        }
        QString dir = join(root, QString::number(QDateTime::currentMSecsSinceEpoch(), 36) + "-" +
                                     QString::number(QRandomGenerator::global()->generate(), 36));
        auto [stem, ext] = split_ext(basename(path));
        handed = join(dir, imgedit::can_write(path) ? basename(path) : stem + ".jpg");
        try {
            makedirs(dir, true);
            QGuiApplication::setOverrideCursor(Qt::WaitCursor);
            imgedit::save_edit(path, handed, edits);
            QGuiApplication::restoreOverrideCursor();
        } catch (const std::exception &e) {
            QGuiApplication::restoreOverrideCursor();
            c->show_osd(tx("Couldn't make a copy as shown: %1").arg(QString::fromUtf8(e.what())));
            return nullptr;
        }
    }
    auto *md = new ImageMime(handed);
    md->setUrls({QUrl::fromLocalFile(handed)});
    if (clipboard) {
        md->setData("x-special/gnome-copied-files", ("copy\n" + file_uri(handed)).toUtf8());
        md->setData("application/x-kde-cutselection", "0");
        md->setText(handed);
    } else {
        md->setData(COPY_ONLY_MIME, "1");
    }
    if (file)
        *file = handed;
    return md;
}

void ImageViewer::drag_out(ViewerCanvas *c)
{
    QString file;
    QMimeData *md = image_data(c, false, &file);
    if (!md)
        return;
    if (file != (c == pinned ? pinned_path : shown))
        c->show_osd(tx("Dragging a copy as shown (not saved)"));
    // its picture: the image as shown, small, under the pointer (Kestrel's own on Wayland, as the file views')
    QPixmap pm = c->pix.isNull() ? QPixmap() : c->pix.scaled(160, 160, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (!pm.isNull() && (c->rotation || c->flip_h)) {
        QTransform t;
        t.rotate(c->rotation);
        pm = pm.transformed(c->flip_h ? QTransform(-1, 0, 0, 1, 0, 0) * t : t, Qt::SmoothTransformation);
    }
    auto *drag = new QDrag(c);
    drag->setMimeData(md);
    QPoint hot(pm.width() / 2, pm.height() / 2);
    std::unique_ptr<DragGhost> ghost;
    if (QGuiApplication::platformName() == "wayland")
        ghost = std::make_unique<DragGhost>(pm, hot);
    else if (!pm.isNull())
        drag->setPixmap(pm);
    drag->setHotSpot(hot);
    QPointer<QDrag> d(drag);
    drag->exec(Qt::CopyAction, Qt::CopyAction);   // a copy only: the original stays
    ghost.reset();
    if (d && !d->target())   // dropped into another app: it gets the focus (focus.h)
        focus::activate_at_pointer();
}

void ImageViewer::copy_image()
{
    // the picture for image apps, and the file for file managers (Ctrl+V pastes a copy of it)
    if (QMimeData *md = image_data(canvas, true)) {
        QGuiApplication::clipboard()->setMimeData(md);
        canvas->show_osd(tx("Copied"));
    }
}

// ------------------------------------------------------------ input

void ImageViewer::add_shortcuts()
{
    auto add = [this](const QStringList &keys, std::function<void()> fn) {
        auto *a = new QAction(this);
        QList<QKeySequence> seqs;
        for (const QString &k : keys)
            seqs << QKeySequence(k);
        a->setShortcuts(seqs);
        connect(a, &QAction::triggered, this, fn);
        addAction(a);
    };
    add({"Right", "Space", "PgDown", "Down"}, [this]() { navigate(1); });
    add({"Left", "Backspace", "PgUp", "Up"}, [this]() { navigate(-1); });
    add({"Home"}, [this]() { go_to(0); });
    add({"End"}, [this]() { go_to(paths.size() - 1); });
    add({"F", "F11", "Return", "Enter"}, [this]() {
        if (canvas->cropping)
            finish_crop();
        else
            toggle_fullscreen();
    });
    add({"Escape"}, [this]() { escape(); });
    add({"Q", "Ctrl+W"}, [this]() { close(); });
    add({"+", "=", "Ctrl++"}, [this]() { active()->set_zoom(active()->scale() * 1.25); });
    add({"-", "Ctrl+-"}, [this]() { active()->set_zoom(active()->scale() / 1.25); });
    add({"0"}, [this]() { fit(); });
    add({"1"}, [this]() { active()->set_zoom(1.0); });
    add({"U"}, [this]() {
        for (ViewerCanvas *c : {canvas, pinned})
            c->upscale = !c->upscale;
        active()->fit();
    });
    add({"K"}, [this]() { toggle_keep_zoom(); });
    add({"R"}, [this]() { canvas->rotate(90); update_overlay(); });
    add({"L", "Shift+R"}, [this]() { canvas->rotate(-90); update_overlay(); });
    add({"H"}, [this]() { canvas->flip(); });
    add({"Ctrl+S"}, [this]() { save_changes(); });
    add({"Tab"}, [this]() { toggle_overlay(); });
    add({"I"}, [this]() { toggle_info(); });
    add({"T"}, [this]() { toggle_filmstrip(); });
    add({"X"}, [this]() { toggle_compare(); });
    add({"V"}, [this]() { toggle_ab(); });
    add({"B"}, [this]() { flip_ab(); });
    add({"D"}, [this]() { toggle_slider(); });
    add({"S"}, [this]() { toggle_slideshow(); });
    add({"Delete"}, [this]() { delete_current(); });
    add({"Ctrl+Z"}, [this]() { undo(); });
    add({"Ctrl+C"}, [this]() { copy_image(); });
    add({"*"}, [this]() { toggle_star(); });
    add({"P"}, [this]() { toggle_pin(); });
    add({"G"}, [this]() {
        if (cb.on_reveal && !current().isEmpty())
            cb.on_reveal(current());
    });
    add({"O"}, [this]() {
        if (cb.on_open_with && !current().isEmpty())
            cb.on_open_with(current());
    });
    add({"M"}, [this]() { choose_transfer("move"); });
    add({"C"}, [this]() { choose_transfer("copy"); });
    for (int n = 1; n <= 9; ++n) {
        add({QString("Ctrl+%1").arg(n)}, [this, n]() { transfer_recent(n, "move"); });
        add({QString("Alt+%1").arg(n)}, [this, n]() { transfer_recent(n, "copy"); });
    }
    add({"Shift+C"}, [this]() { start_crop(); });
    add({"Shift+S"}, [this]() { resize_image(); });
    add({"Shift+O"}, [this]() { straighten(); });
    add({"E"}, [this]() { start_paint(); });
    add({"Alt+Return", "Ctrl+I"}, [this]() {
        if (cb.on_properties)
            cb.on_properties(current());
    });
}

void ImageViewer::escape()
{
    if (canvas->cropping)
        canvas->stop_crop();
    else if (!steps.isEmpty())
        discard_edits();
    else if (slideshow.isActive())
        toggle_slideshow();
    else if (isFullScreen())
        toggle_fullscreen();
    else
        close();
}

void ImageViewer::wheelEvent(QWheelEvent *ev)
{
    if (painting())
        return;
    int dy = ev->angleDelta().y();
    if (!dy)
        return;
    // only the wheel over the picture or the filmstrip changes images: one that came up from the info panel (its
    // scroll bar's ignores one at an end too) stays there
    if (info->isVisible() && info->rect().contains(info->mapFrom(this, ev->position().toPoint())))
        return;
    wheel_acc += dy;   // smooth touchpads send small deltas
    if (std::abs(wheel_acc) >= 120) {
        navigate(wheel_acc > 0 ? -1 : 1);
        wheel_acc = 0;
    }
}

void ImageViewer::mousePressEvent(QMouseEvent *ev)
{
    if (painting())
        return;
    if (ev->button() == Qt::BackButton)
        navigate(-1);
    else if (ev->button() == Qt::ForwardButton)
        navigate(1);
    else if (ev->button() == Qt::MiddleButton)
        close();
}

void ImageViewer::contextMenuEvent(QContextMenuEvent *ev)
{
    if (painting())
        return;
    if (QMenu *m = build_menu()) {
        m->exec(ev->globalPos());
        delete m;
    }
}

// Every entry has an id (menus.h), so the menu follows the layout chosen in Preferences → Menus
QMenu *ImageViewer::build_menu()
{
    QString path = current();
    if (path.isEmpty())
        return nullptr;
    auto *m = new QMenu(this);
    auto add = [this](QMenu *menu, const QString &id, const QString &text, std::function<void()> fn) {
        QAction *a = menu->addAction(text, this, fn);
        menus::tag(a, id);
        return a;
    };
    auto check = [&](QMenu *menu, const QString &id, const QString &text, bool on, std::function<void()> fn) {
        QAction *a = add(menu, id, text, fn);
        a->setCheckable(true);
        a->setChecked(on);
    };
    auto sub = [&](const QString &id, const QString &title) {
        QMenu *s = m->addMenu(title);
        menus::tag(s->menuAction(), id);
        return s;
    };
    add(m, "next", tx("Next\tRight"), [this]() { navigate(1); });
    add(m, "previous", tx("Previous\tLeft"), [this]() { navigate(-1); });
    m->addSeparator();
    QMenu *view = sub("viewer_view", tx("View"));
    add(view, "fullscreen", isFullScreen() ? tx("Exit Fullscreen\tF") : tx("Fullscreen\tF"), [this]() { toggle_fullscreen(); });
    add(view, "slideshow", slideshow.isActive() ? tx("Stop Slideshow\tS") : tx("Start Slideshow\tS"), [this]() { toggle_slideshow(); });
    add(view, "fit", tx("Fit to Window\t0"), [this]() { fit(); });
    add(view, "actual_size", tx("Actual Size\t1"), [this]() { active()->set_zoom(1.0); });
    check(view, "keep_zoom", tx("Keep Zoom Between Images\tK"), keep_zoom, [this]() { toggle_keep_zoom(); });
    view->addSeparator();
    check(view, "filmstrip", tx("Filmstrip\tT"), !filmstrip->isHidden(), [this]() { toggle_filmstrip(); });
    check(view, "info_panel", tx("Info Panel\tI"), !info->isHidden(), [this]() { toggle_info(); });
    check(view, "info_line", tx("Info Line\tTab"), show_overlay, [this]() { toggle_overlay(); });
    view->addSeparator();
    check(view, "compare", tx("Compare With the Next Image\tX"), compare, [this]() { toggle_compare(); });
    if (compare) {
        check(view, "compare_ab", tx("One at a Time (A/B)\tV"), compare == 2, [this]() { toggle_ab(); });
        check(view, "compare_slider", tx("Over Each Other, With a Slider\tD"), compare == 3, [this]() { toggle_slider(); });
        if (compare == 2)
            add(view, "compare_switch", showing_a ? tx("Show B\tB") : tx("Show A\tB"), [this]() { flip_ab(); });
    }
    QMenu *edit = sub("viewer_edit", tx("Rotate and Edit"));
    add(edit, "rotate_right", tx("Rotate Right\tR"), [this]() { canvas->rotate(90); });
    add(edit, "rotate_left", tx("Rotate Left\tL"), [this]() { canvas->rotate(-90); });
    add(edit, "flip", tx("Flip Horizontally\tH"), [this]() { canvas->flip(); });
    add(edit, "save_changes", steps.isEmpty() ? tx("Save Rotation\tCtrl+S") : tx("Save Changes…\tCtrl+S"), [this]() { save_changes(); });
    if (!steps.isEmpty())
        add(edit, "undo_edits", tx("Undo the Edits\tEsc"), [this]() { discard_edits(); });
    edit->addSeparator();
    add(edit, "crop", tx("Crop…\tShift+C"), [this]() { start_crop(); });
    add(edit, "resize", tx("Resize…\tShift+S"), [this]() { resize_image(); });
    add(edit, "paint", tx("Paint and Draw…\tE"), [this]() { start_paint(); });
    add(edit, "straighten", tx("Straighten (Apply the Orientation Tag)\tShift+O"), [this]() { straighten(); });
    m->addSeparator();
    add(m, "star", places::is_starred(path) ? tx("Unstar\t*") : tx("Star\t*"), [this]() { toggle_star(); });
    add(m, "pin", places::is_pinned(path) ? tx("Unpin\tP") : tx("Pin in Its Folder\tP"), [this]() { toggle_pin(); });
    QStringList recent = recent_folders();
    for (const QString &op : {QString("copy"), QString("move")}) {
        QMenu *to = sub(op == "copy" ? "viewer_copy_to" : "viewer_move_to", op == "copy" ? tx("Copy To") : tx("Move To"));
        for (int i = 0; i < recent.size(); ++i) {
            QString f = recent[i];
            to->addAction(QString("%1\t%2+%3").arg(basename(f), op == "copy" ? "Alt" : "Ctrl", QString::number(i + 1)), this,
                          [this, f, op]() { transfer(f, op); })
                ->setToolTip(f);
        }
        if (!recent.isEmpty())
            to->addSeparator();
        to->addAction(tx("Other Folder…\t%1").arg(op == "copy" ? "C" : "M"), this, [this, op]() { choose_transfer(op); });
    }
    if (cb.on_reveal)
        add(m, "show_in_folder", tx("Show in Folder\tG"), [this, path]() { cb.on_reveal(path); });
    m->addSeparator();
    add(m, "open_default", tx("Open With Default Application"), [path]() { open_default(path); });
    if (cb.on_open_with)
        add(m, "open_with", tx("Open With…\tO"), [this, path]() { cb.on_open_with(path); });
    add(m, "copy_image", tx("Copy Image\tCtrl+C"), [this]() { copy_image(); });
    add(m, "copy_full_path", tx("Copy Path"), [path]() { QGuiApplication::clipboard()->setText(path); });
    add(m, "wallpaper", uwp::wallpaper_label(), [path]() { set_wallpaper(path); });
    if (uwp::editor_open())
        add(m, "uwp_add", tx("Add to Selected UWP Monitor"), [path]() { uwp::add_to_selected(path); });
    m->addSeparator();
    if (cb.on_properties)
        add(m, "properties", tx("Properties\tAlt+Return"), [this, path]() { cb.on_properties(path); });
    if (cb.on_delete)
        add(m, "trash", tx("Move to Trash\tDelete"), [this]() { delete_current(); });
    if (cb.on_undo)
        add(m, "undo", tx("Undo\tCtrl+Z"), [this]() { undo(); });
    menus::arrange(m, menus::VIEWER);
    return m;
}

void ImageViewer::closeEvent(QCloseEvent *ev)
{
    if (!closing && painting() && paint->modified()) {
        ev->ignore();   // asked first; the answer closes it
        save_painting(2);
        return;
    }
    stop_paint(true);
    if (!closing && !shown.isEmpty() && !steps.isEmpty()) {
        ev->ignore();   // asked first; the answer closes it
        ask_edit(shown, all_steps(), 2);
        return;
    }
    if (!closing && !shown.isEmpty() && (canvas->rotation || canvas->flip_h)) {
        if (settings().value("viewer_save_rotation", "ask").toString() == "ask" && lexists(shown) &&
            !imgedit::rotation_method(shown).isEmpty()) {
            ev->ignore();   // asked first; the answer closes it
            ask_rotation(shown, canvas->rotation, canvas->flip_h, true);
            return;
        }
        leave_image();
    }
    if (!isFullScreen())
        settings().setValue("viewer_geometry", saveGeometry());
    slideshow.stop();
    stop_movie();
    pool.clear();
    if (cb.on_close && !paths.isEmpty())
        cb.on_close(current());
    QWidget::closeEvent(ev);
}
