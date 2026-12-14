#include "paint.h"

#include "i18n.h"
#include "imgedit.h"
#include "util.h"
#include "windows.h"

#include <QApplication>
#include <QButtonGroup>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QFontComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <cmath>

using namespace paint;

static const double MIN_ZOOM = 0.02, MAX_ZOOM = 32;
static const qint64 UNDO_BYTES = qint64(768) << 20;   // the undo history's images, at most (one at least)

// ---------------------------------------------------------------- flood fill

qint64 paint::flood_fill(QImage &img, QPoint at, QColor color, int tolerance)
{
    if (!img.rect().contains(at))
        return 0;
    if (img.format() != QImage::Format_RGB32 && img.format() != QImage::Format_ARGB32 &&
        img.format() != QImage::Format_ARGB32_Premultiplied)
        img = img.convertToFormat(img.hasAlphaChannel() ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
    QRgb fill = img.format() == QImage::Format_RGB32                 ? (color.rgb() | 0xff000000u)
                : img.format() == QImage::Format_ARGB32_Premultiplied ? qPremultiply(color.rgba())
                                                                      : color.rgba();
    const int w = img.width(), h = img.height();
    auto line = [&](int y) { return reinterpret_cast<QRgb *>(img.scanLine(y)); };
    const QRgb target = line(at.y())[at.x()];
    if (target == fill)
        return 0;
    auto like = [&](QRgb p) {
        if (tolerance <= 0)
            return p == target;
        return std::abs(qRed(p) - qRed(target)) <= tolerance && std::abs(qGreen(p) - qGreen(target)) <= tolerance &&
               std::abs(qBlue(p) - qBlue(target)) <= tolerance && std::abs(qAlpha(p) - qAlpha(target)) <= tolerance;
    };
    // with a tolerance, a filled pixel may still look like the target: each is visited once
    std::vector<bool> seen(tolerance > 0 ? size_t(w) * h : 0);
    auto open_at = [&](int x, int y) { return like(line(y)[x]) && (tolerance <= 0 || !seen[size_t(y) * w + x]); };
    qint64 changed = 0;
    QList<QPoint> stack{at};
    while (!stack.isEmpty()) {
        QPoint p = stack.takeLast();
        int y = p.y(), x = p.x();
        if (!open_at(x, y))
            continue;
        int l = x, r = x;
        while (l > 0 && open_at(l - 1, y))
            --l;
        while (r < w - 1 && open_at(r + 1, y))
            ++r;
        QRgb *row = line(y);
        for (int i = l; i <= r; ++i) {
            row[i] = fill;
            if (tolerance > 0)
                seen[size_t(y) * w + i] = true;
        }
        changed += r - l + 1;
        for (int ny : {y - 1, y + 1}) {
            if (ny < 0 || ny >= h)
                continue;
            bool in_run = false;
            for (int i = l; i <= r; ++i) {
                bool o = open_at(i, ny);
                if (o && !in_run)
                    stack << QPoint(i, ny);
                in_run = o;
            }
        }
    }
    return changed;
}

// ---------------------------------------------------------------- the tools' names and icons

struct ToolInfo {
    const char *name;
    const char *tip;
};
static const ToolInfo TOOLS[TOOL_COUNT] = {
    {TX_NOOP("Select"), TX_NOOP("Select: drag a rectangle, then drag it to move it (Ctrl+drag moves a copy)")},
    {TX_NOOP("Pencil"), TX_NOOP("Pencil: hard-edged lines")},
    {TX_NOOP("Brush"), TX_NOOP("Brush: smooth, round lines")},
    {TX_NOOP("Airbrush"), TX_NOOP("Airbrush: sprays dots while held")},
    {TX_NOOP("Highlighter"), TX_NOOP("Highlighter: a see-through stroke that leaves what's under it readable")},
    {TX_NOOP("Eraser"), TX_NOOP("Eraser: paints with the secondary colour")},
    {TX_NOOP("Fill"), TX_NOOP("Fill: fills an area of one colour")},
    {TX_NOOP("Pick Colour"), TX_NOOP("Pick colour: takes the colour under the pointer")},
    {TX_NOOP("Text"), TX_NOOP("Text: click where it starts, type, then click elsewhere or press Esc")},
    {TX_NOOP("Line"), TX_NOOP("Line (Shift: straight or at 45°)")},
    {TX_NOOP("Rectangle"), TX_NOOP("Rectangle (Shift: a square)")},
    {TX_NOOP("Rounded Rectangle"), TX_NOOP("Rounded rectangle (Shift: a square)")},
    {TX_NOOP("Ellipse"), TX_NOOP("Ellipse (Shift: a circle)")},
};

static QIcon tool_icon(Tool t, QColor fg)
{
    QPixmap pm(48, 48);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(2, 2);
    QPen pen(fg, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    switch (t) {
    case SELECT:
        p.setPen(QPen(fg, 1.4, Qt::DashLine));
        p.drawRect(QRectF(4, 5, 16, 14));
        break;
    case PENCIL: {
        QPainterPath path;
        path.moveTo(5, 19);
        path.lineTo(7, 14);
        path.lineTo(17, 4);
        path.lineTo(20, 7);
        path.lineTo(10, 17);
        path.closeSubpath();
        p.drawPath(path);
        p.drawLine(QPointF(7, 14), QPointF(10, 17));
        break;
    }
    case BRUSH:
        p.drawLine(QPointF(19, 4), QPointF(11, 13));
        p.setBrush(fg);
        p.drawEllipse(QRectF(5, 13, 7, 7));
        break;
    case AIRBRUSH: {
        p.drawRect(QRectF(11, 9, 8, 11));
        p.drawLine(QPointF(13, 9), QPointF(13, 6));
        p.setPen(QPen(fg, 1.8, Qt::SolidLine, Qt::RoundCap));
        for (QPointF d : {QPointF(4, 4), QPointF(7, 6), QPointF(4, 8), QPointF(8, 3), QPointF(6, 10)})
            p.drawPoint(d);
        break;
    }
    case HIGHLIGHTER: {
        QColor glow = fg;
        glow.setAlpha(90);
        p.setPen(QPen(glow, 5, Qt::SolidLine, Qt::FlatCap));
        p.drawLine(QPointF(3, 21), QPointF(13, 21));
        p.setPen(pen);
        QPainterPath body;   // a marker, its chisel tip down-left
        body.moveTo(6, 17);
        body.lineTo(9, 12);
        body.lineTo(17, 4);
        body.lineTo(21, 8);
        body.lineTo(13, 16);
        body.lineTo(8, 18);
        body.closeSubpath();
        p.drawPath(body);
        p.drawLine(QPointF(9, 12), QPointF(13, 16));
        break;
    }
    case ERASER: {
        QPainterPath path;
        path.moveTo(4, 15);
        path.lineTo(13, 6);
        path.lineTo(20, 13);
        path.lineTo(14, 19);
        path.lineTo(8, 19);
        path.closeSubpath();
        p.drawPath(path);
        p.drawLine(QPointF(8.5, 10.5), QPointF(15.5, 17.5));
        break;
    }
    case FILL: {
        QPolygonF can({QPointF(5, 11), QPointF(12, 4), QPointF(19, 11), QPointF(12, 18)});
        p.drawPolygon(can);
        p.setBrush(fg);
        p.drawEllipse(QRectF(18, 14, 4, 6));
        break;
    }
    case PICKER:
        p.drawLine(QPointF(5, 19), QPointF(14, 10));
        p.setBrush(fg);
        p.drawEllipse(QRectF(13, 4, 7, 7));
        break;
    case TEXT: {
        QFont f = p.font();
        f.setPixelSize(19);
        f.setBold(true);
        p.setFont(f);
        p.drawText(QRectF(0, 0, 24, 24), Qt::AlignCenter, "A");   // notr: an icon
        break;
    }
    case LINE:
        p.drawLine(QPointF(4, 20), QPointF(20, 4));
        break;
    case RECT:
        p.drawRect(QRectF(4, 6, 16, 12));
        break;
    case ROUNDED:
        p.drawRoundedRect(QRectF(4, 6, 16, 12), 4, 4);
        break;
    case ELLIPSE:
        p.drawEllipse(QRectF(3, 6, 18, 12));
        break;
    default:
        break;
    }
    return QIcon(pm);
}

static bool uses_size(Tool t)
{
    return t == PENCIL || t == BRUSH || t == AIRBRUSH || t == HIGHLIGHTER || t == ERASER || t == LINE || t == RECT || t == ROUNDED || t == ELLIPSE;
}

// A colour cell: left click and right click each do their own thing
class Swatch : public QToolButton {
public:
    Swatch(QColor c, std::function<void(Qt::MouseButton)> clicked) : on_click(std::move(clicked))
    {
        set(c);
        setFixedSize(22, 22);
        setFocusPolicy(Qt::NoFocus);
    }
    void set(QColor c)
    {
        color = c;
        QPixmap pm(16, 16);
        pm.fill(c);
        setIcon(QIcon(pm));
        setAccessibleName(c.name());
    }
    QColor color;

protected:
    void mousePressEvent(QMouseEvent *ev) override
    {
        if (on_click)
            on_click(ev->button());
    }

private:
    std::function<void(Qt::MouseButton)> on_click;
};

// ================================================================ the canvas

PaintCanvas::PaintCanvas(PaintEditor *editor) : QWidget(editor), ed(editor)
{
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setContextMenuPolicy(Qt::PreventContextMenu);   // the right button paints with the secondary colour
    setAttribute(Qt::WA_OpaquePaintEvent);
    setCursor(Qt::CrossCursor);
}

QSize PaintCanvas::sizeHint() const
{
    return QSize(std::max(1, int(std::ceil(ed->img.width() * zoom))), std::max(1, int(std::ceil(ed->img.height() * zoom))));
}

void PaintCanvas::set_zoom(double z)
{
    zoom = std::clamp(z, MIN_ZOOM, MAX_ZOOM);
    resize(sizeHint());
    update();
}

QPoint PaintCanvas::to_image(QPointF w) const { return QPoint(int(std::floor(w.x() / zoom)), int(std::floor(w.y() / zoom))); }

QPointF PaintCanvas::to_widget(QPointF i) const { return i * zoom; }

void PaintCanvas::paintEvent(QPaintEvent *ev)
{
    QPainter p(this);
    QRect area = ev->rect();
    // the part of the image under the area to paint, and where it goes
    QRectF src(area.x() / zoom, area.y() / zoom, area.width() / zoom, area.height() / zoom);
    QRect isrc = src.toAlignedRect().adjusted(-1, -1, 1, 1).intersected(ed->img.rect());
    QRectF dst(isrc.x() * zoom, isrc.y() * zoom, isrc.width() * zoom, isrc.height() * zoom);
    if (ed->img.hasAlphaChannel()) {   // a checkerboard under what's see-through
        QPixmap check(16, 16);
        check.fill(QColor(204, 204, 204));
        QPainter cp(&check);
        cp.fillRect(0, 0, 8, 8, QColor(255, 255, 255));
        cp.fillRect(8, 8, 8, 8, QColor(255, 255, 255));
        cp.end();
        p.fillRect(area, QBrush(check));
    }
    p.setRenderHint(QPainter::SmoothPixmapTransform, zoom < 1);
    p.drawImage(dst, ed->img, isrc);
    if (zoom >= 8) {   // the pixels' grid
        p.setPen(QColor(128, 128, 128, 90));
        for (int x = isrc.left(); x <= isrc.right() + 1; ++x)
            p.drawLine(QPointF(x * zoom, dst.top()), QPointF(x * zoom, dst.bottom()));
        for (int y = isrc.top(); y <= isrc.bottom() + 1; ++y)
            p.drawLine(QPointF(dst.left(), y * zoom), QPointF(dst.right(), y * zoom));
    }
    ed->draw_overlay(p);
}

void PaintCanvas::mousePressEvent(QMouseEvent *ev)
{
    if (ev->button() != Qt::LeftButton && ev->button() != Qt::RightButton)
        return;
    setFocus();
    ed->press(to_image(ev->position()), ev->button(), ev->modifiers());
}

void PaintCanvas::mouseMoveEvent(QMouseEvent *ev) { ed->move(to_image(ev->position()), ev->buttons(), ev->modifiers()); }

void PaintCanvas::mouseReleaseEvent(QMouseEvent *ev)
{
    if (ev->button() == Qt::LeftButton || ev->button() == Qt::RightButton)
        ed->release(to_image(ev->position()), ev->modifiers());
}

void PaintCanvas::wheelEvent(QWheelEvent *ev)
{
    if (ev->modifiers() & Qt::ControlModifier) {
        int dy = ev->angleDelta().y();
        if (dy)
            ed->zoom_by(dy > 0 ? 1.25 : 0.8, ev->position());
        ev->accept();
        return;
    }
    ev->ignore();   // the scroll area scrolls
}

void PaintCanvas::leaveEvent(QEvent *) { ed->show_position(QPoint(-1, -1)); }

// keys go to the editor first: the scroll area would take the arrows (which move a selection)
void PaintCanvas::keyPressEvent(QKeyEvent *ev) { ed->keyPressEvent(ev); }

// ================================================================ the editor

PaintEditor::PaintEditor(QWidget *parent) : QWidget(parent)
{
    setPalette(QApplication::palette());   // the viewer's is dark
    setAutoFillBackground(true);
    setContextMenuPolicy(Qt::PreventContextMenu);
    font = QApplication::font();
    font.setPixelSize(24);
    airbrush.setInterval(30);
    connect(&airbrush, &QTimer::timeout, this, [this]() { spray(); });
    build_ui();
}

QToolButton *PaintEditor::tool_button(Tool t)
{
    auto *b = new QToolButton;
    b->setIcon(tool_icon(t, palette().color(QPalette::ButtonText)));
    b->setIconSize(QSize(24, 24));
    b->setCheckable(true);
    b->setAutoRaise(true);
    b->setFocusPolicy(Qt::NoFocus);
    b->setToolTip(tx(TOOLS[t].tip));
    b->setAccessibleName(tx(TOOLS[t].name));
    tools->addButton(b, t);
    return b;
}

void PaintEditor::build_ui()
{
    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(6, 4, 6, 4);
    bar->setSpacing(2);
    tools = new QButtonGroup(this);
    tools->setExclusive(true);
    for (int t = 0; t < TOOL_COUNT; ++t) {
        if (t == LINE || t == FILL)
            bar->addSpacing(8);
        bar->addWidget(tool_button(Tool(t)));
    }
    connect(tools, &QButtonGroup::idClicked, this, [this](int id) { set_tool(Tool(id)); });
    tools->button(cur_tool)->setChecked(true);
    bar->addSpacing(12);

    auto labelled = [&](const QString &text, QWidget *w, QList<QWidget *> &group) {
        auto *l = new QLabel(text);
        l->setBuddy(w);
        bar->addWidget(l);
        bar->addWidget(w);
        group << l << w;
    };
    size_box = new QSpinBox;
    size_box->setRange(1, 200);
    size_box->setValue(size);
    size_box->setSuffix(tx(" px"));
    size_box->setAccessibleName(tx("Size"));
    connect(size_box, &QSpinBox::valueChanged, this, [this](int v) { (cur_tool == HIGHLIGHTER ? highlight_size : size) = v; });
    labelled(tx("Size:"), size_box, size_only);
    style_box = new QComboBox;
    style_box->addItem(tx("Outline"), OUTLINE);
    style_box->addItem(tx("Outline and Fill"), OUTLINE_FILL);
    style_box->addItem(tx("Fill Only"), FILL_ONLY);
    style_box->setAccessibleName(tx("Shape style"));
    style_box->setToolTip(tx("Outline in the primary colour, filled with the secondary one (the right button swaps them)"));
    connect(style_box, &QComboBox::currentIndexChanged, this,
            [this](int) { style = ShapeStyle(style_box->currentData().toInt()); });
    bar->addWidget(style_box);
    shape_only << style_box;
    tolerance_box = new QSpinBox;
    tolerance_box->setRange(0, 100);
    tolerance_box->setSuffix(tx(" %"));
    tolerance_box->setAccessibleName(tx("Tolerance"));
    tolerance_box->setToolTip(tx("How different a colour may be and still be filled"));
    connect(tolerance_box, &QSpinBox::valueChanged, this, [this](int v) { tolerance = qRound(v * 2.55); });
    labelled(tx("Tolerance:"), tolerance_box, fill_only);
    font_box = new QFontComboBox;
    font_box->setCurrentFont(font);
    font_box->setAccessibleName(tx("Font"));
    connect(font_box, &QFontComboBox::currentFontChanged, this, [this](const QFont &f) {
        int px = font.pixelSize();
        font = f;
        font.setPixelSize(px);
        update_text_box();
    });
    bar->addWidget(font_box);
    text_only << font_box;
    font_size_box = new QSpinBox;
    font_size_box->setRange(4, 1000);
    font_size_box->setValue(font.pixelSize());
    font_size_box->setSuffix(tx(" px"));
    font_size_box->setAccessibleName(tx("Font size"));
    connect(font_size_box, &QSpinBox::valueChanged, this, [this](int v) {
        font.setPixelSize(v);
        update_text_box();
    });
    bar->addWidget(font_size_box);
    text_only << font_size_box;
    auto *bold = new QToolButton;
    bold->setText(tx("B", "bold"));
    bold->setCheckable(true);
    bold->setFocusPolicy(Qt::NoFocus);
    bold->setToolTip(tx("Bold"));
    bold->setAccessibleName(tx("Bold"));
    QFont bf = bold->font();
    bf.setBold(true);
    bold->setFont(bf);
    connect(bold, &QToolButton::toggled, this, [this](bool on) {
        font.setBold(on);
        update_text_box();
    });
    bar->addWidget(bold);
    text_only << bold;
    auto *italic = new QToolButton;
    italic->setText(tx("I", "italic"));
    italic->setCheckable(true);
    italic->setFocusPolicy(Qt::NoFocus);
    italic->setToolTip(tx("Italic"));
    italic->setAccessibleName(tx("Italic"));
    QFont itf = italic->font();
    itf.setItalic(true);
    italic->setFont(itf);
    connect(italic, &QToolButton::toggled, this, [this](bool on) {
        font.setItalic(on);
        update_text_box();
    });
    bar->addWidget(italic);
    text_only << italic;
    bar->addStretch(1);

    auto button = [&](const QString &text, const QString &tip, std::function<void()> fn) {
        auto *b = new QToolButton;
        b->setText(text);
        b->setToolTip(tip);
        b->setAccessibleName(text);
        b->setFocusPolicy(Qt::NoFocus);
        b->setAutoRaise(true);
        connect(b, &QToolButton::clicked, this, fn);
        bar->addWidget(b);
        return b;
    };
    undo_btn = button(tx("Undo"), tx("Undo (Ctrl+Z)"), [this]() { undo(); });
    redo_btn = button(tx("Redo"), tx("Redo (Ctrl+Y)"), [this]() { redo(); });
    button(tx("Reset"), tx("Back to the image as it was opened, or last saved (Undo brings the changes back)"),
           [this]() { reset(); });
    auto *image_btn = button(tx("Image"), tx("Turn, flip, resize or crop the image"), []() {});
    auto *image_menu = new QMenu(image_btn);
    image_menu->addAction(tx("Rotate Right"), this, [this]() { rotate(90); });
    image_menu->addAction(tx("Rotate Left"), this, [this]() { rotate(-90); });
    image_menu->addAction(tx("Rotate 180°"), this, [this]() { rotate(180); });
    image_menu->addAction(tx("Flip Horizontally"), this, [this]() { flip(true); });
    image_menu->addAction(tx("Flip Vertically"), this, [this]() { flip(false); });
    image_menu->addSeparator();
    image_menu->addAction(tx("Resize…\tCtrl+W"), this, [this]() { ask_resize(); });
    image_menu->addAction(tx("Crop to Selection\tCtrl+Shift+X"), this, [this]() { crop_to_selection(); });
    image_menu->addAction(tx("Invert Colours\tCtrl+Shift+I"), this, [this]() { invert(); });
    image_menu->addSeparator();
    image_menu->addAction(tx("Select All\tCtrl+A"), this, [this]() { select_all(); });
    image_menu->addAction(tx("Copy\tCtrl+C"), this, [this]() { copy(); });
    image_menu->addAction(tx("Cut\tCtrl+X"), this, [this]() { cut(); });
    image_menu->addAction(tx("Paste\tCtrl+V"), this, [this]() { paste(); });
    image_menu->addAction(tx("Delete the Selection\tDelete"), this, [this]() { delete_selection(); });
    image_btn->setMenu(image_menu);
    image_btn->setPopupMode(QToolButton::InstantPopup);
    button(tx("−", "zoom out"), tx("Zoom out (Ctrl+−)"), [this]() { zoom_by(0.8); });
    button(tx("+", "zoom in"), tx("Zoom in (Ctrl++)"), [this]() { zoom_by(1.25); });
    button(tx("Fit"), tx("Fit to the window (Ctrl+0)"), [this]() { fit(); });
    bar->addSpacing(8);
    button(tx("Save…"), tx("Save as a new file or over the original (Ctrl+S)"), [this]() { Q_EMIT save_wanted(); });
    button(tx("Done"), tx("Back to viewing (Esc)"), [this]() { Q_EMIT done_wanted(); });

    // the colours
    auto *colors = new QHBoxLayout;
    colors->setContentsMargins(6, 4, 6, 4);
    colors->setSpacing(2);
    primary_btn = new Swatch(primary, [this](Qt::MouseButton) { choose_color(true); });
    primary_btn->setFixedSize(34, 34);
    primary_btn->setIconSize(QSize(26, 26));
    primary_btn->setToolTip(tx("Primary colour (left button): click to choose another"));
    secondary_btn = new Swatch(secondary, [this](Qt::MouseButton) { choose_color(false); });
    secondary_btn->setFixedSize(34, 34);
    secondary_btn->setIconSize(QSize(26, 26));
    secondary_btn->setToolTip(tx("Secondary colour (right button): click to choose another"));
    colors->addWidget(primary_btn);
    colors->addWidget(secondary_btn);
    auto *swap = new QToolButton;
    swap->setText(tx("⇄", "swap colours"));
    swap->setToolTip(tx("Swap the two colours"));
    swap->setAccessibleName(tx("Swap the two colours"));
    swap->setAutoRaise(true);
    swap->setFocusPolicy(Qt::NoFocus);
    connect(swap, &QToolButton::clicked, this, [this]() {
        std::swap(primary, secondary);
        update_swatches();
    });
    colors->addWidget(swap);
    colors->addSpacing(8);
    static const char *PALETTE[2][10] = {
        {"#000000", "#7f7f7f", "#880015", "#ed1c24", "#ff7f27", "#fff200", "#22b14c", "#00a2e8", "#3f48cc", "#a349a4"},
        {"#ffffff", "#c3c3c3", "#b97a57", "#ffaec9", "#ffc90e", "#efe4b0", "#b5e61d", "#99d9ea", "#7092be", "#c8bfe7"}};
    auto *grid = new QVBoxLayout;
    grid->setSpacing(2);
    for (auto &row : PALETTE) {
        auto *r = new QHBoxLayout;
        r->setSpacing(2);
        for (const char *hex : row) {
            QColor c(hex);
            auto *s = new Swatch(c, [this, c](Qt::MouseButton b) {
                if (b == Qt::RightButton)
                    set_secondary(c);
                else
                    set_primary(c);
            });
            s->setToolTip(tx("Left click: primary colour; right click: secondary colour"));
            r->addWidget(s);
        }
        grid->addLayout(r);
    }
    colors->addLayout(grid);
    colors->addSpacing(12);
    status_line = new QLabel;
    status_line->setTextFormat(Qt::PlainText);
    colors->addWidget(status_line, 1);
    connect(this, &PaintEditor::status, status_line, &QLabel::setText);

    canvas = new PaintCanvas(this);
    scroll = new QScrollArea;
    scroll->setWidget(canvas);
    scroll->setAlignment(Qt::AlignCenter);
    scroll->setWidgetResizable(false);
    scroll->setFrameShape(QFrame::NoFrame);
    QPalette sp = scroll->palette();
    sp.setColor(QPalette::Window, QColor("#3c3c3c"));
    scroll->setPalette(sp);
    scroll->viewport()->setPalette(sp);
    scroll->setBackgroundRole(QPalette::Window);

    auto *col = new QVBoxLayout(this);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(0);
    col->addLayout(bar);
    col->addWidget(scroll, 1);
    col->addLayout(colors);
    set_tool(cur_tool);
    update_swatches();
}

void PaintEditor::start(const QString &path, const QImage &image)
{
    src = path;
    if (text_box) {
        text_box->deleteLater();
        text_box = nullptr;
    }
    img = image.convertToFormat(image.hasAlphaChannel() ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
    original = img;
    undos.clear();
    redos.clear();
    undo_sel.clear();
    redo_sel.clear();
    sel = QRect();
    floating = QImage();
    drag = NONE;
    dragging = false;
    ++revision;
    saved_revision = revision;
    canvas->resize(canvas->sizeHint());
    QTimer::singleShot(0, this, [this]() { fit(); });   // once the editor has its size
    fit();
    canvas->setFocus();
    Q_EMIT changed();
}

bool PaintEditor::modified() const
{
    return revision != saved_revision || (text_box && !text_box->toPlainText().isEmpty());
}

QImage PaintEditor::image() const
{
    if (!has_floating() && !(text_box && !text_box->toPlainText().isEmpty()))
        return img;
    QImage out = img.copy();
    QPainter p(&out);
    if (has_floating())
        p.drawImage(sel.topLeft(), floating);
    if (text_box && !text_box->toPlainText().isEmpty()) {
        p.setRenderHint(QPainter::TextAntialiasing);
        p.setFont(font);
        p.setPen(primary);
        QFontMetrics fm(font);
        int y = text_at.y() + fm.ascent();
        for (const QString &l : text_box->toPlainText().split('\n')) {
            p.drawText(QPoint(text_at.x(), y), l);
            y += fm.lineSpacing();
        }
    }
    return out;
}

// ------------------------------------------------------------ tools and colours

void PaintEditor::set_tool(Tool t)
{
    if (t != cur_tool) {
        commit_text();
        if (cur_tool == SELECT)
            deselect();
    }
    if (t == PICKER && cur_tool != PICKER)
        before_picker = cur_tool;
    cur_tool = t;
    if (QAbstractButton *b = tools->button(t))
        b->setChecked(true);
    for (QWidget *w : size_only)
        w->setVisible(uses_size(t));
    {
        QSignalBlocker block(size_box);
        size_box->setValue(width());
    }
    if (t == HIGHLIGHTER && primary == QColor(Qt::black))   // a black highlighter is no use: the palette's yellow
        set_primary(QColor("#fff200"));
    for (QWidget *w : shape_only)
        w->setVisible(t == RECT || t == ROUNDED || t == ELLIPSE);
    for (QWidget *w : fill_only)
        w->setVisible(t == FILL);
    for (QWidget *w : text_only)
        w->setVisible(t == TEXT);
    canvas->setCursor(t == TEXT ? Qt::IBeamCursor : t == SELECT ? Qt::ArrowCursor : Qt::CrossCursor);
    canvas->update();
}

void PaintEditor::set_primary(const QColor &c)
{
    primary = c;
    update_swatches();
    if (text_box)
        update_text_box();
}

void PaintEditor::set_secondary(const QColor &c)
{
    secondary = c;
    update_swatches();
}

void PaintEditor::update_swatches()
{
    static_cast<Swatch *>(primary_btn)->set(primary);
    static_cast<Swatch *>(secondary_btn)->set(secondary);
}

void PaintEditor::choose_color(bool for_primary)
{
    auto *d = new QColorDialog(for_primary ? primary : secondary, this);
    d->setWindowTitle(for_primary ? tx("Primary Colour") : tx("Secondary Colour"));
    d->setOption(QColorDialog::DontUseNativeDialog);   // the desktop's own one would be modal
    d->setOption(QColorDialog::ShowAlphaChannel, img.hasAlphaChannel());
    QPointer<PaintEditor> self(this);
    connect(d, &QColorDialog::colorSelected, this, [self, for_primary](const QColor &c) {
        if (!self)
            return;
        if (for_primary)
            self->set_primary(c);
        else
            self->set_secondary(c);
    });
    show_free(d);
}

// ------------------------------------------------------------ undo

qint64 PaintEditor::undo_bytes() const
{
    qint64 n = 0;
    for (const QImage &i : undos)
        n += i.sizeInBytes();
    for (const QImage &i : redos)
        n += i.sizeInBytes();
    return n;
}

void PaintEditor::snapshot()
{
    undos << img;   // shared until img is painted on
    undo_sel << Floated{sel, floating};
    redos.clear();
    redo_sel.clear();
    while (undos.size() > 1 && undo_bytes() > UNDO_BYTES) {
        undos.removeFirst();
        undo_sel.removeFirst();
    }
}

void PaintEditor::touched()
{
    ++revision;
    Q_EMIT changed();
}

void PaintEditor::undo()
{
    if (text_box) {   // the text being typed goes first
        text_box->deleteLater();
        text_box = nullptr;
        return;
    }
    if (undos.isEmpty())
        return;
    airbrush.stop();
    drag = NONE;
    dragging = false;
    redos << img;
    redo_sel << Floated{sel, floating};
    img = undos.takeLast();
    Floated f = undo_sel.takeLast();
    sel = f.sel;
    floating = f.floating;
    canvas->set_zoom(canvas->zoom);
    touched();
}

void PaintEditor::mark_saved(int at_revision)
{
    if (at_revision == revision)
        original = image();   // what was written
    saved_revision = at_revision;
    Q_EMIT changed();
}

void PaintEditor::reset()
{
    if (dragging)
        return;
    bool typing = text_box && !text_box->toPlainText().isEmpty();
    if (text_box) {   // the text being typed goes
        text_box->deleteLater();
        text_box = nullptr;
    }
    if (img == original && !has_floating() && !typing) {
        sel = QRect();
        canvas->update();
        Q_EMIT status(tx("Nothing to reset: the image is as it was opened or last saved"));
        return;
    }
    snapshot();
    img = original;
    sel = QRect();
    floating = QImage();
    canvas->set_zoom(canvas->zoom);
    touched();
    saved_revision = revision;   // as it was saved (or opened): nothing to ask about
    Q_EMIT changed();
    Q_EMIT status(tx("Reset"));
}

void PaintEditor::redo()
{
    if (redos.isEmpty())
        return;
    commit_text();
    undos << img;
    undo_sel << Floated{sel, floating};
    img = redos.takeLast();
    Floated f = redo_sel.takeLast();
    sel = f.sel;
    floating = f.floating;
    canvas->set_zoom(canvas->zoom);
    touched();
}

// ------------------------------------------------------------ the selection

void PaintEditor::lift()
{
    sel = sel.intersected(img.rect());
    if (sel.isEmpty())
        return;
    floating = img.copy(sel);
    QPainter p(&img);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(sel, secondary);
}

void PaintEditor::drop()
{
    if (!has_floating())
        return;
    QPainter p(&img);
    p.drawImage(sel.topLeft(), floating);
    p.end();
    floating = QImage();
    sel = sel.intersected(img.rect());   // the same undo step as the lift or paste: nothing to snapshot
    touched();
    canvas->update();
}

void PaintEditor::select_all()
{
    commit_text();
    drop();
    set_tool(SELECT);
    sel = img.rect();
    canvas->update();
    show_position(QPoint(-1, -1));
}

void PaintEditor::deselect()
{
    drop();
    sel = QRect();
    canvas->update();
}

void PaintEditor::delete_selection()
{
    if (sel.isEmpty())
        return;
    snapshot();
    if (has_floating()) {
        floating = QImage();
    } else {
        QPainter p(&img);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.fillRect(sel, secondary);
    }
    sel = QRect();
    touched();
    canvas->update();
}

void PaintEditor::crop_to_selection()
{
    QRect r = sel.intersected(img.rect());
    if (r.isEmpty()) {
        Q_EMIT status(tx("Select the part to keep first"));
        return;
    }
    snapshot();
    if (has_floating()) {   // put down first (part of this step)
        QPainter p(&img);
        p.drawImage(sel.topLeft(), floating);
    }
    floating = QImage();
    img = img.copy(r);
    sel = QRect();
    canvas->set_zoom(canvas->zoom);
    touched();
}

void PaintEditor::copy()
{
    QImage out;
    if (has_floating())
        out = floating;
    else if (!sel.isEmpty())
        out = img.copy(sel.intersected(img.rect()));
    else
        out = image();
    QApplication::clipboard()->setImage(out);
    Q_EMIT status(tx("Copied"));
}

void PaintEditor::cut()
{
    if (sel.isEmpty())
        return;
    copy();
    delete_selection();
}

void PaintEditor::paste()
{
    QImage in = QApplication::clipboard()->image();
    if (in.isNull()) {
        Q_EMIT status(tx("There's no image on the clipboard"));
        return;
    }
    commit_text();
    drop();
    snapshot();
    floating = in.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QPoint at = canvas->to_image(canvas->visibleRegion().boundingRect().topLeft());
    at.setX(std::clamp(at.x(), 0, std::max(0, img.width() - 1)));
    at.setY(std::clamp(at.y(), 0, std::max(0, img.height() - 1)));
    sel = QRect(at, floating.size());
    set_tool(SELECT);
    touched();
    canvas->update();
}

// ------------------------------------------------------------ whole-image changes

void PaintEditor::rotate(int deg)
{
    commit_text();
    snapshot();
    QTransform t;
    t.rotate(deg);
    if (!sel.isEmpty()) {   // the selection only
        if (!has_floating())
            lift();
        floating = floating.transformed(t);
        QPoint c = sel.center();
        sel = QRect(QPoint(0, 0), floating.size());
        sel.moveCenter(c);
    } else {
        img = img.transformed(t);
        canvas->set_zoom(canvas->zoom);
    }
    touched();
    canvas->update();
}

void PaintEditor::flip(bool horizontal)
{
    commit_text();
    snapshot();
    if (!sel.isEmpty()) {
        if (!has_floating())
            lift();
        floating = floating.mirrored(horizontal, !horizontal);   // (flipped() needs Qt 6.9)
    } else {
        img = img.mirrored(horizontal, !horizontal);
    }
    touched();
    canvas->update();
}

void PaintEditor::resize_to(QSize s)
{
    if (s.isEmpty() || s == img.size())
        return;
    commit_text();
    drop();
    snapshot();
    img = img.scaled(s, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    sel = QRect();
    canvas->set_zoom(canvas->zoom);
    touched();
    fit();
}

void PaintEditor::invert()
{
    commit_text();
    snapshot();
    if (!sel.isEmpty()) {
        if (!has_floating())
            lift();
        floating.invertPixels();
    } else {
        img.invertPixels();
    }
    touched();
    canvas->update();
}

void PaintEditor::ask_resize()
{
    commit_text();
    drop();
    QPointer<PaintEditor> self(this);
    QSize now = img.size();
    ask_text(this, tx("Resize"),
             tx("The image is %1 × %2. New size: a percentage (50%), width × height (1920x1080), or the longer side in "
                "pixels (1920):")
                 .arg(i18n::number(now.width()), i18n::number(now.height())),
             "50%", [self, now](const QString &t) {
                 if (!self)
                     return;
                 QSize s = imgedit::parse_size(t, now);
                 if (s.isEmpty())
                     warn(self, tx("Resize"), tx("“%1” isn't a size Kestrel understands.").arg(t));
                 else if (self->img.size() == now)   // (not changed meanwhile)
                     self->resize_to(s);
             });
}

// ------------------------------------------------------------ zoom

void PaintEditor::set_zoom(double z) { zoom_by(z / canvas->zoom); }

void PaintEditor::zoom_by(double f, QPointF anchor)
{
    QWidget *vp = scroll->viewport();
    if (anchor.x() < 0)
        anchor = canvas->mapFrom(vp, QPointF(vp->width() / 2.0, vp->height() / 2.0));
    QPointF at_image = anchor / canvas->zoom;
    QPointF in_view = canvas->mapTo(vp, anchor);
    canvas->set_zoom(canvas->zoom * f);
    update_text_box();
    QPointF now_at = at_image * canvas->zoom;   // keep that image point under the pointer
    scroll->horizontalScrollBar()->setValue(qRound(now_at.x() - in_view.x()));
    scroll->verticalScrollBar()->setValue(qRound(now_at.y() - in_view.y()));
    show_position(QPoint(-1, -1));
}

void PaintEditor::fit()
{
    QSize vp = scroll->viewport()->size();
    if (img.isNull() || vp.isEmpty())
        return;
    double z = std::min({double(vp.width() - 8) / img.width(), double(vp.height() - 8) / img.height(), 1.0});
    canvas->set_zoom(z);
    update_text_box();
    show_position(QPoint(-1, -1));
}

// ------------------------------------------------------------ painting

QRect PaintEditor::shape_rect(QPoint a, QPoint b, Qt::KeyboardModifiers mods) const
{
    if (mods & Qt::ShiftModifier) {   // a square: the shorter side's length both ways
        int d = std::min(std::abs(b.x() - a.x()), std::abs(b.y() - a.y()));
        b = QPoint(a.x() + (b.x() >= a.x() ? d : -d), a.y() + (b.y() >= a.y() ? d : -d));
    }
    return QRect(a, b).normalized();
}

QPoint PaintEditor::line_end(QPoint a, QPoint b, Qt::KeyboardModifiers mods) const
{
    if (!(mods & Qt::ShiftModifier))
        return b;
    QPoint d = b - a;
    double angle = std::atan2(d.y(), d.x());
    double step = M_PI / 4;
    double snapped = std::round(angle / step) * step;
    double len = std::hypot(d.x(), d.y());
    return a + QPoint(qRound(std::cos(snapped) * len), qRound(std::sin(snapped) * len));
}

void PaintEditor::draw_shape(QPainter &p, Tool t, QPoint a, QPoint b, Qt::KeyboardModifiers mods, bool right) const
{
    QColor line = right ? secondary : primary, inside = right ? primary : secondary;
    if (t == LINE) {
        p.setRenderHint(QPainter::Antialiasing, size > 1);
        p.setPen(QPen(line, size, Qt::SolidLine, size > 1 ? Qt::RoundCap : Qt::SquareCap));
        QPoint e = line_end(a, b, mods);
        if (e == a)
            p.drawPoint(QPointF(a) + QPointF(0.5, 0.5));
        else
            p.drawLine(QPointF(a) + QPointF(0.5, 0.5), QPointF(e) + QPointF(0.5, 0.5));
        return;
    }
    QRect r = shape_rect(a, b, mods);
    QRectF whole(r.x(), r.y(), r.width(), r.height());   // r's pixels, edge to edge
    p.setRenderHint(QPainter::Antialiasing, t != RECT);
    if (style == FILL_ONLY) {
        p.setPen(Qt::NoPen);
        p.setBrush(line);
    } else {
        p.setPen(QPen(line, size, Qt::SolidLine, Qt::SquareCap, t == RECT ? Qt::MiterJoin : Qt::RoundJoin));
        p.setBrush(style == OUTLINE_FILL ? QBrush(inside) : Qt::NoBrush);
        double in = size / 2.0;   // the outline inside the dragged rectangle
        if (whole.width() <= size || whole.height() <= size) {
            p.setPen(Qt::NoPen);
            p.setBrush(line);
        } else {
            whole = whole.adjusted(in, in, -in, -in);
        }
    }
    double radius = std::min(whole.width(), whole.height()) / 5;
    if (t == RECT)
        p.drawRect(whole);
    else if (t == ROUNDED)
        p.drawRoundedRect(whole, radius, radius);
    else
        p.drawEllipse(whole);
}

void PaintEditor::stroke_to(QPoint to)
{
    if (cur_tool == HIGHLIGHTER) {
        int w = highlight_size;
        QPainter m(&stroke_mask);
        m.setRenderHint(QPainter::Antialiasing);
        m.setPen(QPen(button == Qt::RightButton ? secondary : primary, w, Qt::SolidLine, Qt::SquareCap, Qt::RoundJoin));
        QPointF off(w % 2 ? 0.5 : 0, w % 2 ? 0.5 : 0);
        if (to == last)
            m.drawPoint(QPointF(to) + off);
        else
            m.drawLine(QPointF(last) + off, QPointF(to) + off);
        m.end();
        QRect dirty = QRect(last, to).normalized().adjusted(-w - 2, -w - 2, w + 2, w + 2).intersected(img.rect());
        QPainter p(&img);   // that part again: the image before the stroke, the whole stroke multiplied over it
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.drawImage(dirty, stroke_base, dirty);
        p.setCompositionMode(QPainter::CompositionMode_Multiply);
        p.drawImage(dirty, stroke_mask, dirty);
        p.end();
        canvas->update(QRectF(canvas->to_widget(dirty.topLeft()), canvas->to_widget(dirty.bottomRight() + QPoint(1, 1)))
                           .toAlignedRect());
        last = to;
        return;
    }
    QColor c = cur_tool == ERASER ? (button == Qt::RightButton ? primary : secondary)
                                  : (button == Qt::RightButton ? secondary : primary);
    QPainter p(&img);
    bool soft = cur_tool == BRUSH && size > 1;
    p.setRenderHint(QPainter::Antialiasing, soft);
    p.setPen(QPen(c, size, Qt::SolidLine, soft ? Qt::RoundCap : Qt::SquareCap, soft ? Qt::RoundJoin : Qt::MiterJoin));
    if (!soft && size == 1) {   // pixel-exact
        if (to == last)
            p.drawPoint(to);
        else
            p.drawLine(last, to);
    } else {
        QPointF off(size % 2 ? 0.5 : 0, size % 2 ? 0.5 : 0);   // an odd width centred on the pixel
        if (to == last)
            p.drawPoint(QPointF(to) + off);
        else
            p.drawLine(QPointF(last) + off, QPointF(to) + off);
    }
    p.end();
    QRect dirty = QRect(last, to).normalized().adjusted(-size - 2, -size - 2, size + 2, size + 2);
    canvas->update(QRectF(canvas->to_widget(dirty.topLeft()), canvas->to_widget(dirty.bottomRight() + QPoint(1, 1)))
                       .toAlignedRect());
    last = to;
}

void PaintEditor::spray()
{
    QColor c = button == Qt::RightButton ? secondary : primary;
    QPainter p(&img);
    p.setPen(c);
    double radius = std::max(2, size * 2);
    auto *rng = QRandomGenerator::global();
    int dots = std::max(4, size * 2);
    for (int i = 0; i < dots; ++i) {
        double a = rng->generateDouble() * 2 * M_PI, d = std::sqrt(rng->generateDouble()) * radius;
        p.drawPoint(QPointF(now.x() + std::cos(a) * d, now.y() + std::sin(a) * d));
    }
    p.end();
    int r = int(radius) + 2;
    QRect dirty(now.x() - r, now.y() - r, 2 * r + 1, 2 * r + 1);
    canvas->update(QRectF(canvas->to_widget(dirty.topLeft()), canvas->to_widget(dirty.bottomRight() + QPoint(1, 1)))
                       .toAlignedRect());
}

void PaintEditor::press(QPoint at, Qt::MouseButton b, Qt::KeyboardModifiers mods)
{
    if (img.isNull() || dragging)
        return;
    button = b;
    from = last = now = at;
    drag_mods = mods;
    switch (cur_tool) {
    case SELECT:
        if (!sel.isEmpty() && sel.contains(at) && b == Qt::LeftButton) {
            if (!has_floating()) {
                snapshot();
                if (mods & Qt::ControlModifier)
                    floating = img.copy(sel.intersected(img.rect()));   // a copy: nothing taken away
                else
                    lift();
                touched();
            }
            grab = at - sel.topLeft();
            drag = MOVING;
        } else {
            drop();
            sel = QRect();
            drag = SELECTING;
        }
        break;
    case HIGHLIGHTER:
        stroke_base = img;
        stroke_mask = QImage(img.size(), QImage::Format_ARGB32_Premultiplied);
        stroke_mask.fill(Qt::transparent);
        [[fallthrough]];
    case PENCIL:
    case BRUSH:
    case ERASER:
        snapshot();
        drag = DRAWING;
        stroke_to(at);
        touched();
        break;
    case AIRBRUSH:
        snapshot();
        drag = DRAWING;
        spray();
        airbrush.start();
        touched();
        break;
    case FILL:
        if (img.rect().contains(at)) {
            snapshot();
            if (flood_fill(img, at, b == Qt::RightButton ? secondary : primary, tolerance) > 0)
                touched();
            else
                undos.removeLast(), undo_sel.removeLast();
            canvas->update();
        }
        return;
    case PICKER:
        if (img.rect().contains(at)) {
            QColor c = img.pixelColor(at);
            if (b == Qt::RightButton)
                set_secondary(c);
            else
                set_primary(c);
            set_tool(before_picker);
        }
        return;
    case TEXT:
        start_text(at);
        return;
    default:   // the shapes
        drag = SHAPE;
        break;
    }
    dragging = true;
    canvas->update();
}

void PaintEditor::move(QPoint at, Qt::MouseButtons, Qt::KeyboardModifiers mods)
{
    show_position(at);
    if (!dragging)
        return;
    now = at;
    drag_mods = mods;
    switch (drag) {
    case DRAWING:
        if (cur_tool != AIRBRUSH)
            stroke_to(at);
        else
            spray();
        return;
    case SELECTING:
        sel = QRect(from, at).normalized().intersected(img.rect());
        break;
    case MOVING:
        sel.moveTopLeft(at - grab);
        break;
    default:
        break;
    }
    canvas->update();
}

void PaintEditor::release(QPoint at, Qt::KeyboardModifiers mods)
{
    if (!dragging)
        return;
    dragging = false;
    airbrush.stop();
    stroke_base = stroke_mask = QImage();
    now = at;
    if (drag == SHAPE) {
        snapshot();
        QPainter p(&img);
        draw_shape(p, cur_tool, from, at, mods, button == Qt::RightButton);
        p.end();
        touched();
    } else if (drag == SELECTING && (sel.width() < 1 || sel.height() < 1 || at == from)) {
        sel = QRect();
    }
    drag = NONE;
    canvas->update();
    show_position(at);
}

void PaintEditor::draw_overlay(QPainter &p)
{
    double z = canvas->zoom;
    auto widget_rect = [z](const QRect &r) { return QRectF(r.x() * z, r.y() * z, r.width() * z, r.height() * z); };
    if (dragging && drag == SHAPE) {
        // drawn into a picture of its own at the image's scale, then shown zoomed: exactly what will be painted
        QRect area = shape_rect(from, now, drag_mods).united(QRect(line_end(from, now, drag_mods), QSize(1, 1)));
        area = area.adjusted(-size - 2, -size - 2, size + 2, size + 2).intersected(img.rect());
        if (!area.isEmpty()) {
            QImage pic(area.size(), QImage::Format_ARGB32_Premultiplied);
            pic.fill(Qt::transparent);
            QPainter sp(&pic);
            sp.translate(-area.topLeft());
            draw_shape(sp, cur_tool, from, now, drag_mods, button == Qt::RightButton);
            sp.end();
            p.save();
            p.setRenderHint(QPainter::SmoothPixmapTransform, z < 1);
            p.drawImage(widget_rect(area), pic);
            p.restore();
        }
    }
    if (has_floating()) {
        p.save();
        p.setRenderHint(QPainter::SmoothPixmapTransform, z < 1);
        p.drawImage(widget_rect(sel), floating);
        p.restore();
    }
    if (!sel.isEmpty()) {
        QRectF r = widget_rect(sel).adjusted(0, 0, -1, -1);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(Qt::white, 1));
        p.drawRect(r);
        p.setPen(QPen(Qt::black, 1, Qt::DashLine));
        p.drawRect(r);
    }
}

void PaintEditor::show_position(QPoint at)
{
    QStringList parts;
    if (img.rect().contains(at))
        parts << tx("%1, %2").arg(i18n::number(at.x()), i18n::number(at.y()));
    if (!sel.isEmpty())
        parts << tx("Selection: %1 × %2").arg(i18n::number(sel.width()), i18n::number(sel.height()));
    parts << tx("%1 × %2 px").arg(i18n::number(img.width()), i18n::number(img.height()));
    parts << tx("%1%").arg(i18n::number(qRound(canvas->zoom * 100)));
    Q_EMIT status(parts.join("   "));
}

// ------------------------------------------------------------ text

void PaintEditor::start_text(QPoint at)
{
    commit_text();
    text_at = at;
    text_box = new QPlainTextEdit(canvas);
    text_box->setFrameStyle(QFrame::NoFrame);
    text_box->setLineWrapMode(QPlainTextEdit::NoWrap);
    text_box->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    text_box->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    text_box->document()->setDocumentMargin(0);
    text_box->viewport()->setAutoFillBackground(false);
    text_box->setStyleSheet("QPlainTextEdit { background: transparent; border: 1px dashed gray; }");   // notr: a style
    text_box->setAccessibleName(tx("Text to place"));
    connect(text_box, &QPlainTextEdit::textChanged, this, [this]() { update_text_box(); });
    update_text_box();
    text_box->show();
    text_box->setFocus();
}

void PaintEditor::update_text_box()
{
    if (!text_box)
        return;
    QFont f = font;
    f.setPixelSize(std::max(1, qRound(font.pixelSize() * canvas->zoom)));
    text_box->setFont(f);
    QPalette pal = text_box->palette();
    pal.setColor(QPalette::Text, primary);
    text_box->setPalette(pal);
    QFontMetrics fm(f);
    int w = fm.horizontalAdvance("  ");   // notr: a measure
    QStringList lines = text_box->toPlainText().split('\n');
    for (const QString &l : lines)
        w = std::max(w, fm.horizontalAdvance(l + "  "));   // notr: a measure
    text_box->setGeometry(QRect(canvas->to_widget(text_at).toPoint() - QPoint(1, 1),
                                QSize(w + 4, fm.lineSpacing() * int(lines.size()) + 4)));
}

void PaintEditor::commit_text()
{
    if (!text_box)
        return;
    QString text = text_box->toPlainText();
    QPlainTextEdit *box = text_box;
    text_box = nullptr;
    box->hide();
    box->deleteLater();
    if (text.isEmpty())
        return;
    snapshot();
    QPainter p(&img);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.setRenderHint(QPainter::Antialiasing);
    p.setFont(font);
    p.setPen(primary);
    QFontMetrics fm(font);
    int y = text_at.y() + fm.ascent();
    for (const QString &l : text.split('\n')) {
        p.drawText(QPoint(text_at.x(), y), l);
        y += fm.lineSpacing();
    }
    p.end();
    touched();
    canvas->update();
    canvas->setFocus();
}

// ------------------------------------------------------------ keys

void PaintEditor::keyPressEvent(QKeyEvent *ev)
{
    bool ctrl_shift = (ev->modifiers() & Qt::ControlModifier) && (ev->modifiers() & Qt::ShiftModifier);
    if (ev->key() == Qt::Key_Escape) {
        if (text_box)
            commit_text();
        else if (dragging) {
            airbrush.stop();
            stroke_base = stroke_mask = QImage();
            dragging = false;
            if (drag == DRAWING)
                undo();
            drag = NONE;
            canvas->update();
        } else if (!sel.isEmpty())
            deselect();
        else
            Q_EMIT done_wanted();
    } else if (ev->matches(QKeySequence::Undo)) {
        undo();
    } else if (ev->matches(QKeySequence::Redo) || (ev->modifiers() == Qt::ControlModifier && ev->key() == Qt::Key_Y)) {
        redo();
    } else if (ev->matches(QKeySequence::Save)) {
        Q_EMIT save_wanted();
    } else if (ev->matches(QKeySequence::SelectAll)) {
        select_all();
    } else if (ev->matches(QKeySequence::Copy)) {
        copy();
    } else if (ctrl_shift && ev->key() == Qt::Key_X) {
        crop_to_selection();
    } else if (ctrl_shift && ev->key() == Qt::Key_I) {
        invert();
    } else if (ev->matches(QKeySequence::Cut)) {
        cut();
    } else if (ev->matches(QKeySequence::Paste)) {
        paste();
    } else if (ev->key() == Qt::Key_Delete) {
        delete_selection();
    } else if (ev->modifiers() == Qt::ControlModifier && ev->key() == Qt::Key_W) {
        ask_resize();
    } else if ((ev->modifiers() & Qt::ControlModifier) && (ev->key() == Qt::Key_Plus || ev->key() == Qt::Key_Equal)) {
        zoom_by(1.25);
    } else if ((ev->modifiers() & Qt::ControlModifier) && ev->key() == Qt::Key_Minus) {
        zoom_by(0.8);
    } else if (ev->modifiers() == Qt::ControlModifier && ev->key() == Qt::Key_0) {
        fit();
    } else if (ev->modifiers() == Qt::ControlModifier && ev->key() == Qt::Key_1) {
        set_zoom(1);
    } else if (!sel.isEmpty() && ev->modifiers() == Qt::NoModifier &&
               (ev->key() == Qt::Key_Left || ev->key() == Qt::Key_Right || ev->key() == Qt::Key_Up || ev->key() == Qt::Key_Down)) {
        // nudge the selection a pixel
        if (!has_floating()) {
            snapshot();
            lift();
            touched();
        }
        QPoint d(ev->key() == Qt::Key_Left ? -1 : ev->key() == Qt::Key_Right ? 1 : 0,
                 ev->key() == Qt::Key_Up ? -1 : ev->key() == Qt::Key_Down ? 1 : 0);
        sel.translate(d);
        canvas->update();
    } else {
        QWidget::keyPressEvent(ev);
        return;
    }
    ev->accept();
}

void PaintEditor::wheelEvent(QWheelEvent *ev) { ev->accept(); }
