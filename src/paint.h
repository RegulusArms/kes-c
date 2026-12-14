// The image viewer's paint mode (E): simple image editing in the viewer's window, as a basic paint program does it.
// Tools: select (move, cut, copy, paste, delete, crop to it), pencil, brush, airbrush, highlighter, eraser, fill, colour picker,
// text, line, rectangle, rounded rectangle and ellipse (outline, filled, or both), in a primary colour (left button) and
// a secondary one (right button). Whole-image changes: rotate, flip, resize, invert colours. Undo and redo, zoom
// (with a pixel grid when close). The edited image lives here only: the viewer saves it (as a new file beside the
// original or over it, as it asks for crops) through imgedit::save_image.
#pragma once

#include <QColor>
#include <QFont>
#include <QImage>
#include <QList>
#include <QPointer>
#include <QRect>
#include <QTimer>
#include <QWidget>

class QAbstractButton;
class QButtonGroup;
class QComboBox;
class QFontComboBox;
class QLabel;
class QPlainTextEdit;
class QScrollArea;
class QSpinBox;
class QToolButton;

namespace paint {

enum Tool { SELECT, PENCIL, BRUSH, AIRBRUSH, HIGHLIGHTER, ERASER, FILL, PICKER, TEXT, LINE, RECT, ROUNDED, ELLIPSE, TOOL_COUNT };
enum ShapeStyle { OUTLINE, OUTLINE_FILL, FILL_ONLY };

// Fills the area of pixels that are like the one at `at` (each channel within `tolerance`, 0–255) and joined to it
// side by side, with `color`. Returns how many pixels changed.
qint64 flood_fill(QImage &img, QPoint at, QColor color, int tolerance = 0);

}  // namespace paint

class PaintEditor;

// The image being painted, at its zoom: one image pixel is zoom × zoom screen pixels. Sits in a scroll area.
class PaintCanvas : public QWidget {
    Q_OBJECT
public:
    explicit PaintCanvas(PaintEditor *editor);
    QSize sizeHint() const override;
    void set_zoom(double z);
    double zoom = 1;
    QPoint to_image(QPointF widget_pos) const;   // the image pixel under a point on the canvas
    QPointF to_widget(QPointF image_pos) const;

protected:
    void paintEvent(QPaintEvent *ev) override;
    void mousePressEvent(QMouseEvent *ev) override;
    void mouseMoveEvent(QMouseEvent *ev) override;
    void mouseReleaseEvent(QMouseEvent *ev) override;
    void wheelEvent(QWheelEvent *ev) override;
    void leaveEvent(QEvent *ev) override;
    void keyPressEvent(QKeyEvent *ev) override;

private:
    PaintEditor *ed;
};

class PaintEditor : public QWidget {
    Q_OBJECT
public:
    explicit PaintEditor(QWidget *parent = nullptr);

    // Starts editing `img` (the file at src, with the viewer's unsaved turns and crops already in it); clears the undo
    // history.
    void start(const QString &src, const QImage &img);
    QString source() const { return src; }
    void set_source(const QString &path) { src = path; }   // saved as a new file: editing that one now
    QImage image() const;   // what's painted, with a floating selection or text not placed yet put down
    bool modified() const;   // changed since it was opened or saved (also: text typed, not placed yet)
    void mark_saved(int at_revision);   // saved as it was at that revision (if it still is: Reset goes back to it)
    int revision = 0;   // raised by every change (and undo / redo)

    // tools and colours
    void set_tool(paint::Tool t);
    paint::Tool tool() const { return cur_tool; }
    QColor primary = Qt::black, secondary = Qt::white;
    void set_primary(const QColor &c);
    void set_secondary(const QColor &c);
    int size = 3;                    // pen width in image pixels
    int highlight_size = 16;         // the highlighter's (its own: it's usually wider)
    int width() const { return cur_tool == paint::HIGHLIGHTER ? highlight_size : size; }
    paint::ShapeStyle style = paint::OUTLINE;
    int tolerance = 0;               // the fill's
    QFont font;                      // the text tool's (pixel size in image pixels)

    // edits (each one can be undone)
    void undo();
    void redo();
    void reset();   // back to the image as it was opened, or last saved (can be undone)
    bool can_undo() const { return !undos.isEmpty(); }
    bool can_redo() const { return !redos.isEmpty(); }
    void rotate(int deg);            // 90, -90, 180
    void flip(bool horizontal);
    void resize_to(QSize s);
    void invert();
    void ask_resize();               // asked for the new size
    void select_all();
    void deselect();                 // a floating selection is put down first
    void delete_selection();         // filled with the secondary colour
    void crop_to_selection();
    void copy();
    void cut();
    void paste();                    // the clipboard's image, floating at the top left of what's in view
    void commit_text();              // the text being typed is put down
    void zoom_by(double f, QPointF anchor = QPointF(-1, -1));
    void set_zoom(double z);
    void fit();

    // The selection: a rectangle in image pixels, and pixels lifted off the image that float over it
    QRect sel;
    QImage floating;
    bool has_floating() const { return !floating.isNull(); }

    QImage img;
    PaintCanvas *canvas;
    QScrollArea *scroll;

Q_SIGNALS:
    void changed();          // painted, or undo / redo
    void save_wanted();      // Ctrl+S
    void done_wanted();      // Esc (with nothing selected) or Done
    void status(const QString &text);

protected:
    friend class PaintCanvas;
    void press(QPoint at, Qt::MouseButton b, Qt::KeyboardModifiers mods);
    void move(QPoint at, Qt::MouseButtons bs, Qt::KeyboardModifiers mods);
    void release(QPoint at, Qt::KeyboardModifiers mods);
    void draw_overlay(class QPainter &p);   // shapes being drawn, the selection, the floating pixels
    void show_position(QPoint at);
    void keyPressEvent(QKeyEvent *ev) override;
    void wheelEvent(QWheelEvent *ev) override;   // kept here: never goes on to the viewer (which changes images)

private:
    void snapshot();          // the image as it is now, kept for undo (before a change)
    void touched();           // a change made
    void lift();              // the selection's pixels taken off the image to float (the hole: secondary colour)
    void drop();              // floating pixels put down
    void stroke_to(QPoint to);
    void spray();
    QRect shape_rect(QPoint a, QPoint b, Qt::KeyboardModifiers mods) const;
    QPoint line_end(QPoint a, QPoint b, Qt::KeyboardModifiers mods) const;
    void draw_shape(class QPainter &p, paint::Tool t, QPoint a, QPoint b, Qt::KeyboardModifiers mods, bool right) const;
    void start_text(QPoint at);
    void update_text_box();
    void update_swatches();
    QToolButton *tool_button(paint::Tool t);
    void build_ui();
    void choose_color(bool for_primary);

    QString src;
    QImage original;   // as opened, or last saved: what Reset goes back to
    paint::Tool cur_tool = paint::PENCIL;
    paint::Tool before_picker = paint::PENCIL;
    QList<QImage> undos, redos;
    struct Floated {   // undo / redo also restores the selection
        QRect sel;
        QImage floating;
    };
    QList<Floated> undo_sel, redo_sel;
    qint64 undo_bytes() const;
    int saved_revision = 0;

    // a drag in progress
    bool dragging = false;
    Qt::MouseButton button = Qt::NoButton;
    QPoint from, last, now;   // where the drag began, its last point, where it is
    Qt::KeyboardModifiers drag_mods;
    enum { NONE, DRAWING, SHAPE, SELECTING, MOVING } drag = NONE;
    QPoint grab;   // moving a selection: where it was grabbed, from its corner
    QTimer airbrush;
    // a highlighter stroke: the image before it, and the stroke so far at full strength, laid over it (multiplied)
    // as a whole, so where the stroke crosses itself isn't any darker
    QImage stroke_base, stroke_mask;

    // the text tool
    QPlainTextEdit *text_box = nullptr;
    QPoint text_at;

    // the bars
    QButtonGroup *tools = nullptr;
    QSpinBox *size_box = nullptr;
    QComboBox *style_box = nullptr;
    QSpinBox *tolerance_box = nullptr;
    QFontComboBox *font_box = nullptr;
    QSpinBox *font_size_box = nullptr;
    QToolButton *primary_btn = nullptr, *secondary_btn = nullptr;
    QToolButton *undo_btn = nullptr, *redo_btn = nullptr;
    QLabel *status_line = nullptr;
    QList<QWidget *> shape_only, size_only, fill_only, text_only;
};
