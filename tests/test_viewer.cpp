// The image viewer and saving its changes: lossless rotations, Straighten, crop and resize, GPS and the info panel,
// screen-size decoding, the filmstrip, zoom, compare (also with a slider), quick actions, remembered state, the order
// it shows a selection in, dragging an image out (and Ctrl+C), and new images in the folder joining the list.
#include "common.h"
#include "imgedit.h"
#include "paint.h"
#include "menus.h"
#include "metadata.h"
#include "places.h"
#include "viewer.h"

#include <QBuffer>
#include <QClipboard>
#include <QComboBox>
#include <QMenu>
#include <QTreeWidget>
#include <QImageWriter>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QScrollBar>
#include <QWheelEvent>

#include <cmath>
#include <sys/resource.h>

using namespace test;

// ---------------------------------------------------------------- test images

static QByteArray le16(quint32 v)
{
    QByteArray b(2, '\0');
    b[0] = char(v & 0xff);
    b[1] = char(v >> 8 & 0xff);
    return b;
}
static QByteArray le32(quint32 v) { return le16(v & 0xffff) + le16(v >> 16); }

struct Entry {
    quint16 tag, type;
    quint32 count;
    QByteArray data;
};

// An IFD starting at `base` in the TIFF block, its values after it
static QByteArray build_ifd(const QList<Entry> &es, quint32 base)
{
    QByteArray head = le16(es.size()), data;
    quint32 data_at = base + 2 + es.size() * 12 + 4;
    for (const Entry &e : es) {
        head += le16(e.tag) + le16(e.type) + le32(e.count);
        if (e.data.size() <= 4) {
            head += e.data + QByteArray(4 - e.data.size(), '\0');
        } else {
            head += le32(data_at + data.size());
            data += e.data;
            if (data.size() & 1)
                data += '\0';
        }
    }
    return head + le32(0) + data;
}

static QByteArray ascii(const QString &s) { return s.toLatin1() + '\0'; }

static QByteArray dms(double v)
{
    v = std::fabs(v);
    double d = std::floor(v), m = std::floor((v - d) * 60), s = ((v - d) * 60 - m) * 60;
    return le32(quint32(d)) + le32(1) + le32(quint32(m)) + le32(1) + le32(quint32(std::lround(s * 1000))) + le32(1000);
}

// A little-endian EXIF block: orientation (0: no tag), make and model (empty: none), a GPS position (NaN: none)
static QByteArray exif_block(int orientation, const QString &make, const QString &model, double lat = NAN, double lon = NAN)
{
    QList<Entry> ifd0;
    if (!make.isEmpty())
        ifd0 << Entry{0x010F, 2, quint32(ascii(make).size()), ascii(make)};
    if (!model.isEmpty())
        ifd0 << Entry{0x0110, 2, quint32(ascii(model).size()), ascii(model)};
    if (orientation)
        ifd0 << Entry{0x0112, 3, 1, le16(orientation)};
    bool gps = !std::isnan(lat);
    if (gps)
        ifd0 << Entry{0x8825, 4, 1, le32(0)};   // filled in below
    QByteArray first = build_ifd(ifd0, 8);
    if (gps) {
        quint32 gps_at = 8 + first.size();
        ifd0.last().data = le32(gps_at);
        first = build_ifd(ifd0, 8);
        QList<Entry> g{{1, 2, 2, ascii(lat < 0 ? "S" : "N")}, {2, 5, 3, dms(lat)},
                       {3, 2, 2, ascii(lon < 0 ? "W" : "E")}, {4, 5, 3, dms(lon)}};
        first += build_ifd(g, gps_at);
    }
    return QByteArray("II*\0", 4) + le32(8) + first;
}

// 64 × 48: red, green / blue, white quarters
static QImage quarters(int w = 64, int h = 48)
{
    QImage img(w, h, QImage::Format_RGB32);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            img.setPixel(x, y, y < h / 2 ? (x < w / 2 ? qRgb(255, 0, 0) : qRgb(0, 255, 0))
                                         : (x < w / 2 ? qRgb(0, 0, 255) : qRgb(255, 255, 255)));
    return img;
}

static void write_bytes(const QString &path, const QByteArray &b)
{
    QFile f(path);
    f.open(QIODevice::WriteOnly | QIODevice::Truncate);
    f.write(b);
}

static QByteArray jpeg_of(const QImage &img, const QByteArray &exif = QByteArray())
{
    QBuffer buf;
    buf.open(QIODevice::WriteOnly);
    QImageWriter w(&buf, "jpeg");
    w.setQuality(98);
    w.write(img);
    QByteArray j = buf.data();
    if (exif.isEmpty())
        return j;
    QByteArray app1 = QByteArray("Exif\0\0", 6) + exif;
    QByteArray seg = QByteArray("\xff\xe1", 2) + char((app1.size() + 2) >> 8) + char((app1.size() + 2) & 0xff) + app1;
    return j.left(2) + seg + j.mid(2);
}

static QImage shown(const QString &path)   // as a viewer shows it
{
    QImageReader r(path);
    r.setAutoTransform(true);
    return r.read();
}

// The colours of an image's four corners: R G B W (K: none of them)
static QString corners(const QImage &img)
{
    if (img.isNull())
        return "null";
    auto name = [&](int x, int y) {
        QColor c = img.pixelColor(x, y);
        int r = c.red() > 128, g = c.green() > 128, b = c.blue() > 128;
        return r && g && b ? 'W' : r ? 'R' : g ? 'G' : b ? 'B' : 'K';
    };
    int w = img.width() - 3, h = img.height() - 3;
    return QString(QChar(name(2, 2))) + QChar(name(w, 2)) + QChar(name(2, h)) + QChar(name(w, h));
}

static QStringList parts_in(const QString &dir)
{
    QStringList out;
    for (const QString &n : listdir(dir))
        if (n.startsWith(".kes-") || n.contains("_exiftool_tmp"))
            out << n;
    return out;
}

template <typename F> static QString error_of(F f)
{
    try {
        f();
        return QString();
    } catch (const Error &e) {
        return e.message().isEmpty() ? QString("error") : e.message();
    }
}

// The button of a question box with this text
static QAbstractButton *button(QWidget *w, const QString &text)
{
    auto *box = qobject_cast<QMessageBox *>(w);
    if (!box)
        return nullptr;
    for (QAbstractButton *b : box->buttons())
        if (b->text() == text)
            return b;
    return nullptr;
}

int main(int argc, char **argv)
{
    int rc;
    if (is_tower(argc, argv, &rc))
        return rc;
    QApplication app(argc, argv);
    setup_app();
    QString dir = home_path("pics");
    makedirs(dir);
    QImage q = quarters();

    // ---- orientations
    check(imgedit::compose(1, 90, false) == 6 && imgedit::compose(1, 180, false) == 3 &&
              imgedit::compose(1, 270, false) == 8 && imgedit::compose(1, -90, false) == 8 &&
              imgedit::compose(1, 0, true) == 2 && imgedit::compose(1, 90, true) == 7 &&
              imgedit::compose(6, 90, false) == 3 && imgedit::compose(8, 90, false) == 1 &&
              imgedit::compose(2, 0, true) == 1,
          "a viewer rotation and flip on top of an orientation tag give the EXIF orientation that shows the same");

    // ---- saving a rotation: only the orientation tag changes
    QString bad;
    bool lossless = true;
    QString t = join(dir, "turn.jpg");
    for (int o = 1; o <= 8; ++o)
        for (int rot : {0, 90, 180, 270})
            for (bool flip : {false, true}) {
                write_bytes(t, jpeg_of(q, exif_block(o, "Cam", "One")));
                QByteArray before = read_file(t);
                QString want = corners(imgedit::apply(shown(t), imgedit::Edit{rot, flip, QRect(), QSize()}));
                QString err = error_of([&]() { imgedit::save_rotation(t, rot, flip); });
                QByteArray after = read_file(t);
                int differ = 0;
                for (int i = 0; i < std::min(before.size(), after.size()); ++i)
                    differ += before[i] != after[i];
                if (after.size() != before.size() || differ > 2)
                    lossless = false;
                QString got = corners(shown(t));
                if (!err.isEmpty() || got != want)
                    bad += QString(" %1/%2/%3: %4 not %5 %6").arg(o).arg(rot).arg(flip).arg(got, want, err);
            }
    check(bad.isEmpty(), "a saved rotation (every orientation, turned 0–270°, flipped or not) shows the image as the "
                         "viewer showed it" + bad.left(300));
    check(lossless && imgedit::rotation_method(t) == "tag",
          "...by changing only the orientation tag's two bytes (the image isn't re-encoded)");

    // a JPEG without a tag: exiftool adds one
    QString nt = join(dir, "notag.jpg");
    write_bytes(nt, jpeg_of(q));
    if (which("exiftool")) {
        QString want = corners(imgedit::apply(q, imgedit::Edit{90, false, QRect(), QSize()}));
        QString err = error_of([&]() { imgedit::save_rotation(nt, 90, false); });
        check(err.isEmpty() && metadata::orientation_tag(nt).value == 6 && corners(shown(nt)) == want && parts_in(dir).isEmpty(),
              "a JPEG without an orientation tag gets one from exiftool (" + err + ")");
    } else {
        skip("a JPEG without an orientation tag gets one from exiftool (exiftool isn't installed)");
    }

    // a PNG is written again, turned, keeping its text (generation prompts)
    QString png = join(dir, "gen.png");
    {
        QImage g = q;
        g.setText("parameters", "a kestrel over a field, Steps: 20");
        g.save(png);
    }
    QImage png_want = imgedit::apply(shown(png), imgedit::Edit{270, true, QRect(), QSize()});
    QString err = error_of([&]() { imgedit::save_rotation(png, 270, true); });
    QImage png_got = shown(png);
    check(err.isEmpty() && imgedit::rotation_method(png) == "pixels" && png_got.convertToFormat(QImage::Format_RGB32) == png_want.convertToFormat(QImage::Format_RGB32) &&
              png_got.text("parameters") == "a kestrel over a field, Steps: 20",
          "a PNG's rotation is saved by writing it again turned, exactly, with its text kept (" + err + ")");
    check(imgedit::rotation_method(join(TESTS_DIR, "fixtures")).isEmpty() && imgedit::rotation_method(join(dir, "x.webp")).isEmpty(),
          "a format that can't be turned without losing quality has no way to save a rotation");

    // a write that fails part-way (a full disk) leaves the file as it was, and no part file
    {
        write_bytes(t, jpeg_of(q, exif_block(1, "Cam", "One")));
        QString png2 = join(dir, "full.png");
        q.save(png2);
        QByteArray jb = read_file(t), pb = read_file(png2);
        struct rlimit old_lim, lim{64, 64};
        ::getrlimit(RLIMIT_FSIZE, &old_lim);
        auto old_handler = ::signal(SIGXFSZ, SIG_IGN);
        lim.rlim_max = old_lim.rlim_max;
        ::setrlimit(RLIMIT_FSIZE, &lim);
        QString e1 = error_of([&]() { imgedit::save_rotation(t, 90, false); });
        QString e2 = error_of([&]() { imgedit::save_rotation(png2, 90, false); });
        QString e3 = error_of([&]() { imgedit::save_edit(png2, png2, imgedit::Edit{0, false, QRect(0, 0, 10, 10), QSize()}); });
        QString e4 = error_of([&]() { imgedit::save_edit(t, join(dir, "new.jpg"), imgedit::Edit{0, false, QRect(0, 0, 10, 10), QSize()}); });
        QImage painted = q.transformed(QTransform().rotate(180));
        QString e5 = error_of([&]() { imgedit::save_image(png2, png2, painted); });
        QString e6 = error_of([&]() { imgedit::save_image(png2, join(dir, "painted.png"), painted); });
        ::setrlimit(RLIMIT_FSIZE, &old_lim);
        ::signal(SIGXFSZ, old_handler);
        check(!e1.isEmpty() && !e2.isEmpty() && !e3.isEmpty() && !e4.isEmpty() && read_file(t) == jb &&
                  read_file(png2) == pb && !lexists(join(dir, "new.jpg")) && parts_in(dir).isEmpty(),
              "saving a rotation, a crop over the original or a new crop that fails part-way (a file-size limit) keeps "
              "the original as it was, and leaves no part file or half-made image");
        check(!e5.isEmpty() && !e6.isEmpty() && read_file(png2) == pb && !lexists(join(dir, "painted.png")) &&
                  parts_in(dir).isEmpty(),
              "saving a painted image over the original or as a new file that fails part-way (a file-size limit) keeps "
              "the original as it was, and leaves no part file or half-made image");
    }

    // ---- the paint editor's pieces: the fill, and see-through pixels in a JPEG
    {
        QImage cols(3, 2, QImage::Format_RGB32);
        for (int y = 0; y < 2; ++y) {
            cols.setPixel(0, y, qRgb(0, 0, 0));
            cols.setPixel(1, y, qRgb(5, 5, 5));
            cols.setPixel(2, y, qRgb(64, 64, 64));
        }
        QImage exact = cols, loose = cols;
        qint64 n0 = paint::flood_fill(exact, QPoint(0, 0), Qt::red, 0);
        qint64 n1 = paint::flood_fill(loose, QPoint(0, 0), Qt::red, 10);
        check(n0 == 2 && exact.pixel(0, 1) == qRgb(255, 0, 0) && exact.pixel(1, 0) == qRgb(5, 5, 5) && n1 == 4 &&
                  loose.pixel(1, 1) == qRgb(255, 0, 0) && loose.pixel(2, 0) == qRgb(64, 64, 64),
              "the fill fills the joined pixels of the clicked colour; with a tolerance, also colours that close to it");
        QImage clear(8, 8, QImage::Format_ARGB32_Premultiplied);
        clear.fill(Qt::transparent);
        QString cj = join(dir, "clear.jpg");
        QString err = error_of([&]() { imgedit::save_image(join(dir, "full.png"), cj, clear); });
        QColor got = QImage(cj).pixelColor(4, 4);
        check(err.isEmpty() && got.red() > 245 && got.green() > 245 && got.blue() > 245,
              "a painted image with see-through pixels saved as a JPEG is white there, not black");
    }

    // ---- Wipe Metadata: every tag out, the pixels untouched; a copy beside the image, or the image itself replaced
    check(metadata::can_wipe(t) && metadata::can_wipe(png) && !metadata::can_wipe(join(dir, "raw.cr2")) &&
              !metadata::can_wipe(join(dir, "missing.jpg")) && !metadata::can_wipe(join(TESTS_DIR, "fixtures")),
          "JPEGs and PNGs can have their metadata wiped; camera raw files, missing files and folders can't");
    if (which("exiftool")) {
        auto camera_of = [](const QString &p) {
            for (const auto &[k, v] : metadata::basic_info(p))
                if (k == "Camera")
                    return v;
            return QString();
        };
        double lat = 0, lon = 0;
        QString wp = join(dir, "wipe.jpg");
        write_bytes(wp, jpeg_of(q, exif_block(6, "TestCam", "X1", 51.5, -0.125)));
        util::chmod(wp, 0600);
        QByteArray before = read_file(wp);
        QString look = corners(shown(wp)), copy;
        QString e = error_of([&]() { copy = metadata::wipe(wp, true); });
        struct stat cs {};
        ::stat(enc(copy).constData(), &cs);
        check(e.isEmpty() && basename(copy) == "wipe (no metadata).jpg" && read_file(wp) == before &&
                  camera_of(copy).isEmpty() && !metadata::gps_position(copy, &lat, &lon) && camera_of(wp) == "TestCam X1",
              "Wipe Metadata as a copy writes \"name (no metadata).jpg\" without the camera details or GPS position, the "
              "original untouched (" + e + ")");
        check(metadata::orientation_tag(copy).value == 6 && corners(shown(copy)) == look && (cs.st_mode & 0777) == 0600 &&
                  parts_in(dir).isEmpty(),
              "...keeping the orientation (it looks the same) and the original's permissions, with no part file left");
        QString copy2;
        e = error_of([&]() { copy2 = metadata::wipe(wp, true); });
        check(e.isEmpty() && basename(copy2) == "wipe (no metadata 2).jpg" && read_file(copy).size() > 0,
              "the next copy gets the next free name, never replacing the first");

        e = error_of([&]() { metadata::wipe(wp, false, false); });
        struct stat ws {};
        ::stat(enc(wp).constData(), &ws);
        check(e.isEmpty() && camera_of(wp).isEmpty() && !metadata::gps_position(wp, &lat, &lon) &&
                  metadata::orientation_tag(wp).offset < 0 && (ws.st_mode & 0777) == 0600 && parts_in(dir).isEmpty(),
              "Wipe Metadata on the original replaces it without its metadata (without the orientation either, when "
              "not kept), keeping its permissions (" + e + ")");

        QString wpng = join(dir, "wipe.png");
        {
            QImage g = q;
            g.setText("parameters", "a kestrel over a field");
            g.save(wpng);
        }
        e = error_of([&]() { metadata::wipe(wpng, false); });
        check(e.isEmpty() && QImage(wpng).text("parameters").isEmpty() &&
                  QImage(wpng).convertToFormat(QImage::Format_RGB32) == q.convertToFormat(QImage::Format_RGB32),
              "a PNG's text (image-generation prompts) is wiped, its pixels kept exactly (" + e + ")");

        QString junk = join(dir, "junk.jpg");
        write_bytes(junk, "not an image");
        e = error_of([&]() { metadata::wipe(junk, false); });
        QString e2 = error_of([&]() { metadata::wipe(junk, true); });
        check(!e.isEmpty() && !e2.isEmpty() && read_file(junk) == "not an image" &&
                  !lexists(join(dir, "junk (no metadata).jpg")) && parts_in(dir).isEmpty(),
              "a file exiftool can't read isn't changed, no copy is made, and the error says why (" + e + ")");

        // a write that fails part-way (a full disk)
        write_bytes(wp, jpeg_of(q, exif_block(1, "TestCam", "X1")));
        before = read_file(wp);
        struct rlimit old_lim, lim{64, 64};
        ::getrlimit(RLIMIT_FSIZE, &old_lim);
        auto old_handler = ::signal(SIGXFSZ, SIG_IGN);
        lim.rlim_max = old_lim.rlim_max;
        ::setrlimit(RLIMIT_FSIZE, &lim);
        e = error_of([&]() { metadata::wipe(wp, false); });
        e2 = error_of([&]() { metadata::wipe(wp, true); });
        ::setrlimit(RLIMIT_FSIZE, &old_lim);
        ::signal(SIGXFSZ, old_handler);
        check(!e.isEmpty() && !e2.isEmpty() && read_file(wp) == before && !lexists(join(dir, "wipe (no metadata 3).jpg")) &&
                  parts_in(dir).isEmpty(),
              "a wipe that fails part-way (a file-size limit), on the original or as a copy, keeps the original as it "
              "was and leaves no part file or half-made copy");
    } else {
        skip("Wipe Metadata (exiftool isn't installed)");
    }

    // ---- Straighten: the tag's turn into the pixels (jpegtran), the tag set to 1
    QString st = join(dir, "straight.jpg");
    write_bytes(st, jpeg_of(q, exif_block(6, "Cam", "One")));
    if (which("jpegtran")) {
        QString before = corners(shown(st));
        QString e = error_of([&]() { imgedit::straighten(st); });
        check(e.isEmpty() && metadata::orientation_tag(st).value == 1 && QImageReader(st).size() == QSize(48, 64) &&
                  corners(shown(st)) == before && !imgedit::can_straighten(st),
              "Straighten turns a JPEG's pixels as its orientation tag said and sets the tag to 1: it looks the same (" + e + ")");
    } else {
        skip("Straighten turns a JPEG's pixels as its orientation tag said (jpegtran isn't installed)");
    }

    // ---- crop and resize
    QString cam = join(dir, "photo.jpg");
    write_bytes(cam, jpeg_of(q, exif_block(6, "TestCam", "X1")));   // shown 48 × 64
    QByteArray cam_bytes = read_file(cam);
    QString dst = imgedit::new_name(cam, "cropped");
    err = error_of([&]() { imgedit::save_edit(cam, dst, imgedit::Edit{0, false, QRect(0, 0, 24, 32), QSize()}); });
    QString camera;
    for (const auto &[k, v] : metadata::basic_info(dst))
        if (k == "Camera")
            camera = v;
    check(err.isEmpty() && basename(dst) == "photo (cropped).jpg" && shown(dst).size() == QSize(24, 32) &&
              corners(shown(dst)) == QString(4, corners(shown(cam))[0]) && read_file(cam) == cam_bytes,
          "a crop is saved as a new file beside the original, as shown (turned by its tag), the original untouched (" + err + ")");
    check(camera == "TestCam X1" && metadata::orientation_tag(dst).value == 1,
          "...keeping the camera details, with the orientation tag set to 1 (its pixels are turned already)");
    QSize real;
    QImage pv = imgedit::preview(q.scaled(32, 24), q.size(), {imgedit::Edit{0, false, QRect(0, 0, 32, 24), QSize()},
                                                              imgedit::Edit{90, false, QRect(), QSize(6, 8)}}, &real);
    QSize real1;
    QImage pv1 = imgedit::preview(q.scaled(32, 24), q.size(), {imgedit::Edit{0, false, QRect(0, 0, 32, 24), QSize()}}, &real1);
    check(real == QSize(6, 8) && pv.size() == QSize(3, 4) && real1 == QSize(32, 24) && pv1.size() == QSize(16, 12) &&
              corners(pv1) == "RRRR",
          "the viewer's preview of edits on a half-size copy crops, turns and scales it as the real image would be");
    check(basename(imgedit::new_name(cam, "cropped")) == "photo (cropped 2).jpg" &&
              !error_of([&]() { imgedit::save_edit(cam, dst, imgedit::Edit{}); }).isEmpty() && shown(dst).size() == QSize(24, 32),
          "the next crop gets another name, and a new file never replaces one that's there");
    QString gp = join(dir, "gen2.png");
    {
        QImage g = q;
        g.setText("prompt", "{\"3\": {}}");
        g.save(gp);
    }
    err = error_of([&]() { imgedit::save_edit(gp, gp, imgedit::Edit{90, false, QRect(), QSize(24, 32)}); });
    check(err.isEmpty() && shown(gp).size() == QSize(24, 32) && shown(gp).text("prompt") == "{\"3\": {}}" && parts_in(dir).isEmpty(),
          "a resize over the original replaces it, turned as shown, with a PNG's text kept (" + err + ")");

    // ---- GPS
    QString geo = join(dir, "geo.jpg");
    write_bytes(geo, jpeg_of(q, exif_block(1, "TestCam", "X1", 51.5, -0.125)));
    double lat = 0, lon = 0;
    QString gps_row;
    for (const auto &[k, v] : metadata::basic_info(geo))
        if (k == "GPS")
            gps_row = v;
    check(metadata::gps_position(geo, &lat, &lon) && std::fabs(lat - 51.5) < 1e-6 && std::fabs(lon + 0.125) < 1e-6 &&
              gps_row == "51.500000, -0.125000" && !metadata::gps_position(cam, &lat, &lon),
          "a photo's GPS position is read from its EXIF (south and west negative) and shown as coordinates (" + gps_row + ")");
    // the place a photo app wrote (IPTC or XMP, as exiftool names them), each part once, and the altitude
    metadata::Rows where = metadata::location_info({{"XMP-iptcCore", "Location", "Eiffel Tower"},
                                                    {"XMP-photoshop", "City", "Paris"},
                                                    {"IPTC", "City", "paris"},
                                                    {"IPTC", "Province-State", "Île-de-France"},
                                                    {"IPTC", "Country-PrimaryLocationName", "France"},
                                                    {"QuickTime", "Location", "not a place name"},
                                                    {"Composite", "GPSAltitude", "35 m Above Sea Level"}});
    check(where == metadata::Rows({{"Location", "Eiffel Tower, Paris, Île-de-France, France"}, {"Altitude", "35 m Above Sea Level"}}) &&
              metadata::location_info({{"EXIF", "Make", "TestCam"}}).isEmpty(),
          "a photo's place is put together from its sub-location, city, state and country (each once), with its altitude");

    // ---- the viewer
    QString vdir = home_path("view");
    makedirs(vdir);
    QString a = join(vdir, "a.jpg"), b = join(vdir, "b.png"), c = join(vdir, "c.jpg"), d = join(vdir, "d.png");
    write_bytes(a, jpeg_of(q, exif_block(1, "TestCam", "X1", 51.5, -0.125)));
    quarters(3000, 2000).save(b);
    write_bytes(c, jpeg_of(q, exif_block(1, "Cam", "One")));
    q.save(d);
    QString moved_dir = home_path("keep"), bin = home_path("bin");
    makedirs(moved_dir);
    makedirs(bin);
    QList<QStringList> transfers;
    QString last_gone;   // what the stubs moved away, for the undo stub to put back
    ImageViewer::Callbacks cb;
    cb.on_transfer = [&](const QString &p, const QString &folder, const QString &op) {
        transfers << QStringList{p, folder, op};
        if (op == "move") {
            util::rename(p, join(folder, basename(p)));
            last_gone = p;
        }
    };
    cb.on_delete = [&](const QString &p) {
        util::rename(p, join(bin, basename(p)));
        last_gone = p;
        return true;
    };
    cb.on_undo = [&](std::function<void()> after) {
        if (!last_gone.isEmpty()) {
            QString from = lexists(join(bin, basename(last_gone))) ? join(bin, basename(last_gone)) : join(moved_dir, basename(last_gone));
            util::rename(from, last_gone);
            last_gone.clear();
        }
        after();
    };
    QList<QWidget *> questions;
    auto open = [&](const QStringList &list, int i) {
        auto *v = new ImageViewer(list, i, cb);
        v->on_question = [&](QWidget *box) { questions << box; };
        v->show();
        return v;
    };
    QPointer<ImageViewer> v = open({a, b, c, d}, 0);
    check(wait_for([&]() { return v->cache.contains(a) && !v->canvas->pix.isNull(); }), "the viewer shows the first image");

    // screen-size decodes, full size when zoomed in
    check(wait_for([&]() { return v->cache.contains(b); }) && !v->cache.value(b).is_full &&
              std::max(v->cache.value(b).pix.width(), v->cache.value(b).pix.height()) < 3000 &&
              v->cache.value(b).full == QSize(3000, 2000),
          "the next image is decoded ahead of time at screen size, knowing its real size (" +
              QString("%1×%2").arg(v->cache.value(b).pix.width()).arg(v->cache.value(b).pix.height()) + ")");
    v->go_to(1);
    check(v->canvas->full == QSize(3000, 2000) && v->canvas->fit_scale() < 1, "it's shown fitted, as its real size");
    QPointF mid(v->canvas->width() / 2.0, v->canvas->height() / 2.0);
    QMouseEvent dbl(QEvent::MouseButtonDblClick, mid, v->canvas->mapToGlobal(mid), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(v->canvas, &dbl);
    check(v->canvas->zoom && std::fabs(*v->canvas->zoom - 1.0) < 1e-9 && v->canvas->osd_text() == "100%",
          "double-clicking zooms to actual size at the pointer, saying so on screen");
    check(wait_for([&]() { return v->cache.value(b).is_full && v->cache.value(b).pix.size() == QSize(3000, 2000); }),
          "...and at actual size the image is decoded at full size");
    QApplication::sendEvent(v->canvas, &dbl);
    check(!v->canvas->zoom, "double-clicking again fits it to the window");
    QNativeGestureEvent pinch(Qt::ZoomNativeGesture, QPointingDevice::primaryPointingDevice(), 2, mid, mid,
                              v->canvas->mapToGlobal(mid), 0.5, QPointF());
    double before_pinch = v->canvas->scale();
    QApplication::sendEvent(v->canvas, &pinch);
    check(v->canvas->zoom && std::fabs(*v->canvas->zoom - before_pinch * 1.5) < 1e-6, "a touchpad pinch zooms");

    // keep zoom
    v->canvas->set_zoom(1.0);
    v->toggle_keep_zoom();
    v->navigate(1);
    bool kept = v->canvas->zoom && *v->canvas->zoom == 1.0;
    v->toggle_keep_zoom();
    v->navigate(-1);
    check(kept && !v->canvas->zoom && !settings().value("viewer_keep_zoom").toBool(),
          "with Keep Zoom (K) the next image opens at the same zoom; without it, fitted");

    // filmstrip
    check(!v->filmstrip->isHidden() && v->filmstrip->paths.size() == 4 && v->filmstrip->current == 1,
          "the filmstrip shows every image, centred on the current one");
    QPoint cell = v->filmstrip->cell_rect(3).center();
    QMouseEvent press(QEvent::MouseButtonPress, cell, v->filmstrip->mapToGlobal(cell), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(v->filmstrip, &press);
    check(v->index == 3 && v->current() == d, "clicking a thumbnail in the filmstrip shows that image");
    v->toggle_filmstrip();
    check(v->filmstrip->isHidden() && !settings().value("viewer_filmstrip").toBool(), "T hides the filmstrip, and it's remembered");

    // info panel
    v->go_to(0);
    v->toggle_info();
    bool info_loaded = wait_for([&]() { return v->info->loaded; });
    QString info = v->info->text();
    int gps_at = info.indexOf("Show on a map"), size_at = info.indexOf("\">Size</span>"), camera_at = info.indexOf("TestCam X1");
    check(info_loaded && camera_at > 0 && v->info->map_url.contains("mlat=51.500000&mlon=-0.125000") &&
              settings().value("viewer_info_panel").toBool(),
          "the info panel (I) shows the photo's details and a map link for its GPS position, and is remembered");
    check(gps_at > 0 && size_at > 0 && gps_at < size_at && info.count("51.500000, -0.125000") == 1,
          "...its GPS position first, above the file's size, date and folder (and not again with the camera's details)");
    int counted = 0, reds = 0;
    for (int i = 0; i < 256; ++i)
        counted += v->info->histogram->bins[0][i];
    for (int i = 129; i < 256; ++i)
        reds += v->info->histogram->bins[0][i];
    check(counted > 0 && reds * 2 > counted * 0.9 && reds * 2 < counted * 1.1,
          "...and a histogram of it (half of this image is bright red or white)");

    // the wheel over the info panel scrolls it and never changes the image, also when it can't scroll (at its top,
    // or the details fit): Qt passes a wheel turn nothing used on to the viewer, which turns it into the next image
    {
        auto turn = [](QWidget *to, QPoint pos, int dy) {
            QWheelEvent ev(pos, to->mapToGlobal(pos), QPoint(), QPoint(0, dy), Qt::NoButton, Qt::NoModifier,
                           Qt::NoScrollPhase, false);
            QApplication::sendEvent(to, &ev);
            return ev.isAccepted();
        };
        QWidget *port = v->info->viewport();
        v->info->verticalScrollBar()->setValue(0);
        int at = v->index;
        bool kept = turn(port, port->rect().center(), 120);   // up, at the top: nothing to scroll
        turn(v, v->info->mapTo(v, v->info->rect().center()), -120);   // what would reach the viewer from it
        bool stayed = v->index == at;
        turn(v, v->canvas->mapTo(v, v->canvas->rect().center()), -120);
        bool moved = v->index == at + 1;
        v->go_to(at);
        check(kept && stayed && moved, QString("the wheel over the info panel stays there (kept: %1, image kept: %2), "
                                               "and over the picture still goes to the next image (%3)")
                                           .arg(kept).arg(stayed).arg(moved));
    }

    // compare
    v->toggle_compare();
    check(v->compare == 1 && v->pinned_path == a && v->current() == b && v->pinned->isVisible() && v->canvas->isVisible(),
          "X compares the image with the next one, side by side");
    check(wait_for([&]() { return !v->pinned->pix.isNull() && !v->canvas->full.isEmpty(); }), "...both shown");
    v->canvas->set_zoom(v->canvas->fit_scale() * 2);
    check(v->pinned->zoom && std::fabs(*v->pinned->zoom / v->pinned->fit_scale() - 2) < 1e-6,
          "zooming one zooms the other the same (relative to fitting)");
    v->toggle_ab();
    bool b_only = v->canvas->isVisible() && !v->pinned->isVisible();
    v->flip_ab();
    check(b_only && v->pinned->isVisible() && !v->canvas->isVisible() && v->pinned->tag == "A",
          "V shows them one at a time, and B switches between A and B");
    v->toggle_compare();
    check(!v->compare && !v->pinned->isVisible() && v->canvas->isVisible(), "X again stops comparing");

    // quick actions
    v->go_to(0);
    v->toggle_star();
    bool starred = places::is_starred(a) && v->canvas->overlay.contains("★");
    v->toggle_star();
    check(starred && !places::is_starred(a), "* stars and unstars the image");
    v->go_to(2);
    v->transfer(moved_dir, "move");
    check(transfers.size() == 1 && transfers[0] == QStringList({c, moved_dir, "move"}) && !v->paths.contains(c) &&
              v->current() != c && !v->windowTitle().startsWith("c.jpg") && v->canvas->osd_text() == "Moving to keep" &&
              ImageViewer::recent_folders().value(0) == moved_dir,
          "moving the image to a folder hands it to the file operations, takes it off the list and remembers the folder");
    v->undo();
    check(wait_for([&]() { return v->paths.contains(c) && v->current() == c; }), "Ctrl+Z puts it back, in the list too");
    v->transfer_recent(1, "copy");
    v->transfer_recent(4, "copy");
    check(transfers.size() == 2 && transfers[1] == QStringList({c, moved_dir, "copy"}) && v->canvas->osd_text().contains("No recent folder 4"),
          "Alt+1 copies it to the latest folder in one key; one that isn't there yet says so");
    int c_gen = v->generation.value(c);
    v->delete_current();
    check(!v->paths.contains(c) && lexists(join(bin, "c.jpg")), "Delete moves it to the trash and off the list");
    v->undo();
    check(wait_for([&]() { return v->paths.contains(c) && v->current() == c && lexists(c); }), "...and Ctrl+Z puts it back");
    // a decode started before the delete, ending after it with "can't read" (the file was in the trash meanwhile)
    bool decoded = wait_for([&]() { return v->cache.contains(c) && !v->cache.value(c).pix.isNull(); });
    Q_EMIT v->loaded(c, QImage(), QSize(), true, c_gen);
    spin(300);
    check(decoded && v->cache.contains(c) && !v->cache.value(c).pix.isNull() && !v->canvas->pix.isNull(),
          "...shown, not \"Cannot display\" from a decode started before it was deleted");

    // rotations, saved when leaving the image
    settings().setValue("viewer_save_rotation", "ask");
    v->go_to(0);
    v->canvas->rotate(90);
    v->navigate(1);
    QWidget *qbox = questions.value(0);
    check(qbox && is_free_window(qbox) && v->index == 1 && metadata::orientation_tag(a).value == 1,
          "leaving a turned image asks (a free window) whether to save its rotation, and moves on meanwhile");
    if (QAbstractButton *save = button(qbox, "Save"))
        save->click();
    check(metadata::orientation_tag(a).value == 6, "Save saves it: the orientation tag now turns it");
    v->go_to(0);
    check(wait_for([&]() { return v->canvas->full == QSize(48, 64); }) && v->canvas->rotation == 0,
          "...and it's shown turned by its tag, not turned again");
    v->canvas->rotate(90);
    questions.clear();
    v->navigate(1);
    if (QAbstractButton *always = button(questions.value(0), "Always Save"))
        always->click();
    check(metadata::orientation_tag(a).value == 3 && settings().value("viewer_save_rotation").toString() == "always",
          "Always Save saves it and makes that the setting");
    v->go_to(0);
    v->canvas->rotate(90);
    questions.clear();
    v->navigate(1);
    check(questions.isEmpty() && metadata::orientation_tag(a).value == 8, "then leaving a turned image saves it without asking");
    settings().setValue("viewer_save_rotation", "never");
    v->go_to(0);
    v->canvas->rotate(90);
    v->navigate(1);
    check(questions.isEmpty() && metadata::orientation_tag(a).value == 8, "with Never, rotations are only for viewing");
    v->go_to(0);
    v->canvas->rotate(90);   // 8 (a quarter turn left) and a quarter turn right
    v->save_changes();
    check(metadata::orientation_tag(a).value == 1 && v->canvas->rotation == 0, "Ctrl+S saves the rotation at once");

    // crop and resize in the viewer: shown at once, written only when saved
    settings().setValue("viewer_save_rotation", "ask");
    v->go_to(v->paths.indexOf(c));
    wait_for([&]() { return v->cache.contains(c) && !v->canvas->pix.isNull(); });
    QByteArray c_bytes = read_file(c);
    questions.clear();
    v->canvas->rotate(90);
    v->add_edit(QRect(), QSize(24, 32));
    check(questions.isEmpty() && v->canvas->full == QSize(24, 32) && corners(v->canvas->pix.toImage()) == "BRWG" &&
              v->canvas->rotation == 0 && read_file(c) == c_bytes && v->canvas->overlay.contains("not saved"),
          "Resize (Shift+S) after turning the image shows it resized and turned at once, and writes nothing yet");
    v->discard_edits();
    check(v->steps.isEmpty() && v->canvas->full == QSize(64, 48) && corners(v->canvas->pix.toImage()) == "RGBW" &&
              read_file(c) == c_bytes,
          "Esc undoes the edits: the image is shown as it is in the file");
    v->start_crop();
    v->canvas->crop = QRectF(0, 0, 32, 24);
    v->finish_crop();
    check(questions.isEmpty() && v->canvas->full == QSize(32, 24) && corners(v->canvas->pix.toImage()) == "RRRR" &&
              read_file(c) == c_bytes,
          "Crop (Shift+C) shows the cropped image at once, and writes nothing yet");
    questions.clear();
    v->save_changes();
    if (QAbstractButton *as_new = button(questions.value(0), "Save as New File"))
        as_new->click();
    QString cropped = join(vdir, "c (cropped).jpg");
    check(wait_for([&]() { return v->current() == cropped; }) && shown(cropped).size() == QSize(32, 24) &&
              read_file(c) == c_bytes && undo::label() == "Crop",
          "Ctrl+S saves it as a new file (asked), shown next, the original untouched, and Ctrl+Z would trash it");
    v->go_to(v->paths.indexOf(d));
    wait_for([&]() { return v->cache.contains(d) && !v->canvas->pix.isNull(); });
    v->add_edit(QRect(), QSize(32, 24));
    questions.clear();
    v->navigate(-1);
    QAbstractButton *replace = button(questions.value(0), "Replace Original");
    bool unwritten = shown(d).size() == QSize(64, 48) && button(questions.value(0), "Discard");
    if (replace)
        replace->click();
    check(unwritten && replace && wait_for([&]() { return shown(d).size() == QSize(32, 24); }),
          "leaving an edited image asks (Save as New File, Replace Original, Discard); Replace writes it over the original");
    v->go_to(v->paths.indexOf(d));
    check(wait_for([&]() { return v->canvas->full == QSize(32, 24); }) && v->steps.isEmpty(),
          "...and the viewer shows the new one, not edited again");

    // ---- paint mode (E): drawing, shapes, the fill, selections, undo; saved as a new file or over the original
    {
        QString pp = join(vdir, "paint.png");
        QImage white(40, 30, QImage::Format_RGB32);
        white.fill(Qt::white);
        white.save(pp);
        QByteArray pp_bytes = read_file(pp);
        QPointer<ImageViewer> pv = open({pp}, 0);
        wait_for([&]() { return pv->cache.contains(pp) && !pv->canvas->pix.isNull(); });
        pv->start_paint();
        bool opened = wait_for([&]() { return pv->painting(); });
        PaintEditor *ed = pv->paint;
        bool keys_off = opened;
        for (QAction *a : pv->actions())
            keys_off &= !a->isEnabled();
        check(opened && ed->img.size() == QSize(40, 30) && ed->source() == pp && !ed->modified() && keys_off,
              "E opens the image in paint mode at its full size, and the viewer's own keys (letters, arrows) are off "
              "meanwhile");
        if (!opened)
            finish();
        ed->set_zoom(4);
        auto mouse = [&](QEvent::Type type, QPoint at, Qt::MouseButton b, Qt::KeyboardModifiers m) {
            QPointF w = ed->canvas->to_widget(QPointF(at) + QPointF(0.5, 0.5));
            QMouseEvent ev(type, w, ed->canvas->mapToGlobal(w), type == QEvent::MouseMove ? Qt::NoButton : b,
                           type == QEvent::MouseButtonRelease ? Qt::MouseButtons() : Qt::MouseButtons(b), m);
            QCoreApplication::sendEvent(ed->canvas, &ev);
        };
        auto drag = [&](QPoint a, QPoint z, Qt::MouseButton b = Qt::LeftButton, Qt::KeyboardModifiers m = Qt::NoModifier) {
            mouse(QEvent::MouseButtonPress, a, b, m);
            mouse(QEvent::MouseMove, z, b, m);
            mouse(QEvent::MouseButtonRelease, z, b, m);
        };
        auto px = [&](int x, int y) { return ed->img.pixel(x, y) | 0xff000000u; };
        const QRgb W = qRgb(255, 255, 255), R = qRgb(255, 0, 0), B = qRgb(0, 0, 255), G = qRgb(0, 255, 0), K = qRgb(0, 0, 0);
        ed->size = 1;
        ed->set_primary(Qt::red);
        ed->set_secondary(Qt::black);
        ed->set_tool(paint::PENCIL);
        drag(QPoint(2, 2), QPoint(10, 2));
        bool line = true;
        for (int x = 2; x <= 10; ++x)
            line &= px(x, 2) == R;
        check(line && px(11, 2) == W && px(2, 3) == W && px(1, 2) == W && ed->modified() && read_file(pp) == pp_bytes,
              "the pencil draws a line in the primary colour, pixel for pixel, and nothing is written to the file yet");
        drag(QPoint(30, 25), QPoint(30, 25), Qt::RightButton);
        check(px(30, 25) == K, "the right button paints in the secondary colour");
        ed->set_tool(paint::HIGHLIGHTER);
        ed->highlight_size = 3;
        ed->set_primary(QColor(255, 128, 128));
        mouse(QEvent::MouseButtonPress, QPoint(24, 25), Qt::LeftButton, Qt::NoModifier);
        mouse(QEvent::MouseMove, QPoint(34, 25), Qt::LeftButton, Qt::NoModifier);
        mouse(QEvent::MouseMove, QPoint(24, 25), Qt::LeftButton, Qt::NoModifier);   // back over itself
        mouse(QEvent::MouseButtonRelease, QPoint(24, 25), Qt::LeftButton, Qt::NoModifier);
        check(px(26, 25) == qRgb(255, 128, 128) && px(28, 24) == qRgb(255, 128, 128) && px(30, 25) == K &&
                  px(26, 22) == W,
              QString("the highlighter tints white in its colour, leaves black black (multiplied, so what's under it "
                      "stays readable), and a stroke crossing itself is no darker (got %1)")
                  .arg(QColor(px(26, 25)).name()));
        ed->set_primary(Qt::red);
        ed->set_secondary(Qt::white);
        ed->set_primary(Qt::blue);
        ed->set_tool(paint::RECT);
        ed->style = paint::OUTLINE;
        drag(QPoint(5, 10), QPoint(15, 20));
        check(px(5, 10) == B && px(15, 20) == B && px(10, 10) == B && px(15, 14) == B && px(10, 15) == W &&
                  px(16, 20) == W && px(4, 10) == W,
              "the rectangle tool draws the outline of the rectangle dragged, corner to corner");
        ed->set_primary(Qt::green);
        ed->set_tool(paint::FILL);
        drag(QPoint(10, 15), QPoint(10, 15));
        int greens = 0;
        for (int y = 0; y < 30; ++y)
            for (int x = 0; x < 40; ++x)
                greens += px(x, y) == G;
        check(greens == 81 && px(10, 10) == B, "the fill fills inside the outline only (9 × 9 pixels), not past it");
        ed->set_tool(paint::PICKER);
        drag(QPoint(5, 10), QPoint(5, 10));
        check(ed->primary == QColor(Qt::blue) && ed->tool() == paint::FILL,
              "the colour picker takes the colour clicked as the primary one, and goes back to the tool before");
        ed->undo();
        bool undone = px(10, 15) == W && px(5, 10) == B;
        ed->undo();
        undone &= px(5, 10) == W && px(30, 25) == K;
        ed->redo();
        check(undone && px(5, 10) == B && px(10, 15) == W, "undo takes back one change at a time; redo puts it back");
        ed->set_tool(paint::SELECT);
        drag(QPoint(5, 10), QPoint(15, 20));
        bool selected = ed->sel == QRect(5, 10, 11, 11);
        drag(QPoint(10, 15), QPoint(30, 15));   // moved 20 pixels right
        ed->deselect();
        check(selected && px(25, 10) == B && px(35, 20) == B && px(5, 10) == W && px(15, 20) == W && ed->sel.isEmpty(),
              "a selection dragged moves its pixels, leaving the secondary colour where they were");
        QImage before_reset = ed->image();
        ed->reset();
        bool all_white = ed->img.convertToFormat(QImage::Format_RGB32) == white && !ed->modified() && ed->sel.isEmpty();
        ed->undo();
        check(all_white && ed->image() == before_reset && ed->modified(),
              "Reset puts the image back as it was opened (nothing left to save), and undo brings the changes back");
        QImage want = ed->image();
        questions.clear();
        pv->save_painting(0);
        if (QAbstractButton *as_new = button(questions.value(0), "Save as New File"))
            as_new->click();
        QString edited = join(vdir, "paint (edited).png");
        bool saved = wait_for([&]() { return lexists(edited) && ed->source() == edited && !ed->modified(); });
        check(saved && QImage(edited).convertToFormat(QImage::Format_RGB32) == want.convertToFormat(QImage::Format_RGB32) &&
                  read_file(pp) == pp_bytes && pv->painting() && undo::label() == "Edit",
              "Ctrl+S in paint mode saves the painting as a new file (asked), the original untouched, and paint mode "
              "goes on, now on the new file");
        ed->set_tool(paint::PENCIL);
        ed->set_primary(Qt::red);
        drag(QPoint(0, 0), QPoint(0, 0));
        QByteArray edited_bytes = read_file(edited);
        questions.clear();
        pv->stop_paint();
        bool asked = questions.size() == 1 && pv->painting();
        if (QAbstractButton *discard = button(questions.value(0), "Discard"))
            discard->click();
        check(asked && !pv->painting() && read_file(edited) == edited_bytes &&
                  wait_for([&]() { return pv->current() == edited && pv->canvas->full == QSize(40, 30); }),
              "leaving paint mode with changes not saved asks; Discard goes back to the view (of the new file), "
              "writing nothing");
        bool back_on = true;
        for (QAction *a : pv->actions())
            back_on &= a->isEnabled();
        check(back_on, "...and the viewer's keys work again");
        wait_for([&]() { return pv->cache.contains(edited); });
        pv->start_paint();
        wait_for([&]() { return pv->painting(); });
        drag(QPoint(0, 0), QPoint(0, 0));
        questions.clear();
        pv->stop_paint();
        if (QAbstractButton *replace = button(questions.value(0), "Replace Original"))
            replace->click();
        check(!pv->painting() && wait_for([&]() { return (QImage(edited).pixel(0, 0) | 0xff000000u) == R; }) &&
                  parts_in(vdir).isEmpty(),
              "...or Replace Original writes the painting over the file");
        wait_for([&]() { return pv->cache.contains(edited); });
        pv->start_paint();
        wait_for([&]() { return pv->painting(); });
        drag(QPoint(1, 1), QPoint(1, 1));
        questions.clear();
        pv->close();
        bool still = pv && pv->isVisible() && questions.size() == 1;
        if (QAbstractButton *cancel = button(questions.value(0), "Cancel"))
            cancel->click();
        check(still && pv && pv->painting(), "closing the viewer while painting asks first; Cancel keeps it painting");
        QByteArray last_bytes = read_file(edited);
        questions.clear();
        pv->close();
        if (QAbstractButton *discard = button(questions.value(0), "Discard"))
            discard->click();
        check(wait_for([&]() { return !pv; }) && read_file(edited) == last_bytes, "...and Discard closes it unsaved");
    }

    // the right-click menu, laid out in Preferences → Menus
    {
        v->go_to(0);
        wait_for([&]() { return v->cache.contains(a) && !v->canvas->pix.isNull(); });
        v->toggle_compare();
        v->toggle_ab();
        v->add_edit(QRect(), QSize(32, 24));   // (not allowed while comparing: refused, so no Undo the Edits here)
        QStringList order;
        std::function<void(const QList<menus::Entry> &)> flat = [&](const QList<menus::Entry> &l) {
            for (const menus::Entry &e : l)
                if (e.type != menus::Entry::SEP) {
                    order << e.id;
                    flat(e.children);
                }
        };
        flat(menus::defaults(menus::VIEWER));
        QStringList problems, seen;
        int last = -1;
        std::function<void(QMenu *)> walk = [&](QMenu *menu) {
            for (QAction *x : menu->actions()) {
                if (x->isSeparator())
                    continue;
                QString id = menus::id_of(x);
                int at = order.indexOf(id, std::max(last, 0));
                if (id.isEmpty())
                    problems << "no id for " + x->text();
                else if (at < 0)
                    problems << id + " not in the defaults (or out of order)";
                else
                    last = at;
                seen << id;
                if (x->menu() && (id == "viewer_view" || id == "viewer_edit"))
                    walk(x->menu());
            }
        };
        QMenu *m = v->build_menu();
        walk(m);
        delete m;
        v->toggle_compare();
        v->add_edit(QRect(), QSize(32, 24));
        m = v->build_menu();
        last = -1;
        walk(m);
        delete m;
        v->discard_edits();
        check(problems.isEmpty() && seen.contains("compare_switch") && seen.contains("undo_edits") && seen.contains("crop"),
              "every entry of the viewer's right-click menu has an id, and its default layout lists them in the menu's "
              "order" + (problems.isEmpty() ? QString() : " (" + problems.mid(0, 4).join("; ") + ")"));

        auto shape = [&](QMenu *menu) {
            QStringList out;
            for (QAction *x : menu->actions()) {
                if (x->isSeparator())
                    out << "-";
                else if (x->menu() && menus::id_of(x) == "viewer_edit") {
                    QStringList kids;
                    for (QAction *k : x->menu()->actions())
                        kids << (k->isSeparator() ? QString("-") : menus::id_of(k));
                    out << "viewer_edit[" + kids.join(",") + "]";
                } else
                    out << menus::id_of(x);
            }
            return out;
        };
        QList<menus::Entry> lay = menus::defaults(menus::VIEWER);
        menus::Entry props, crop;
        for (int i = 0; i < lay.size(); ++i)
            if (lay[i].id == "trash")
                props = lay.takeAt(i--);
            else if (lay[i].id == "star")
                lay[i].off = true;
            else if (lay[i].id == "viewer_edit")
                for (int j = 0; j < lay[i].children.size(); ++j)
                    if (lay[i].children[j].id == "crop")
                        crop = lay[i].children.takeAt(j--);
        lay.insert(0, props);
        lay.insert(2, crop);
        menus::save(menus::VIEWER, lay);
        m = v->build_menu();
        QStringList got = shape(m);
        delete m;
        menus::reset(menus::VIEWER);
        m = v->build_menu();
        QStringList back = shape(m);
        delete m;
        check(got.mid(0, 4) == QStringList({"trash", "next", "crop", "previous"}) && !got.contains("star") &&
                  got.contains("pin") && got.filter("viewer_edit[").value(0).contains("resize") &&
                  !got.filter("viewer_edit[").value(0).contains("crop") && back.value(0) == "next" && back.contains("star"),
              "the viewer's menu follows its saved layout (an entry hidden, one moved to the top, one taken out of Rotate "
              "and Edit), and Reset puts it back (" + got.mid(0, 6).join(" ") + ")");

        menus::Editor ed;
        int at = ed.kind_box->findText("The image viewer");
        ed.kind_box->setCurrentIndex(at);
        QStringList tops;
        for (int i = 0; i < ed.tree->topLevelItemCount(); ++i)
            tops << ed.tree->topLevelItem(i)->text(0);
        check(at >= 0 && ed.kind() == menus::VIEWER && tops.value(0).startsWith("Next") &&
                  tops.filter("Rotate and Edit").size() == 1,
              "Preferences → Menus offers the image viewer's menu to lay out (" + tops.mid(0, 3).join(", ") + ")");
    }

    // closing with an unsaved rotation asks first
    v->go_to(0);
    v->resize(700, 500);   // the offscreen screen is 800 × 600
    v->canvas->rotate(90);
    questions.clear();
    v->close();
    QWidget *cbox = questions.value(0);
    bool still_open = v && v->isVisible();
    if (QAbstractButton *cancel = button(cbox, "Cancel"))
        cancel->click();
    check(still_open && v && v->isVisible(), "closing with an unsaved rotation asks first; Cancel keeps the viewer open");
    questions.clear();
    v->close();
    QAbstractButton *dont = button(questions.value(0), "Don't Save");
    if (dont)
        dont->click();
    bool gone = wait_for([&]() { return !v; });
    int tag = metadata::orientation_tag(a).value;
    check(dont && gone && tag == 1, QString("Don't Save closes it without saving (asked: %1, closed: %2, tag: %3)")
                                        .arg(dont ? "yes" : "no", gone ? "yes" : "no", QString::number(tag)));

    // remembered state
    QPointer<ImageViewer> v2 = open({a, d}, 0);
    check(v2->size() == QSize(700, 500) && v2->filmstrip->isHidden() && !v2->info->isHidden(),
          QString("the next viewer opens at the size the last one was left at, with its filmstrip and info panel as they "
                  "were (%1×%2, filmstrip %3, info %4)")
              .arg(v2->width()).arg(v2->height()).arg(!v2->filmstrip->isHidden()).arg(!v2->info->isHidden()));
    v2->toggle_filmstrip();
    v2->toggle_info();
    v2->close();
    wait_for([&]() { return !v2; });

    // the selection's order, from a window
    settings().setValue("image_opener", "builtin");
    MainWindow *w = open_window({vdir});
    // until the folder shows a before d (by name): both listed, and sorted (the listing arrives in the order the drive
    // reads it and is sorted a moment later; the viewer follows whatever the folder shows)
    wait_for([&]() {
        const QStringList all = w->pane()->all_paths();
        return all.contains(a) && all.contains(d) && all.indexOf(a) < all.indexOf(d);
    });
    w->open_paths(w->pane(), {d, a}, false);
    ImageViewer *v3 = shown_window<ImageViewer>();
    QStringList listed = w->pane()->all_paths();
    check(v3 && v3->paths == QStringList({a, d}),
          "several images selected open in the order the folder shows them, not the order they were picked in (viewer: " +
              (v3 ? QStringList(v3->paths).replaceInStrings(vdir + "/", "").join(", ") : QString("none")) + "; folder: " +
              QStringList(listed).replaceInStrings(vdir + "/", "").join(", ") + ")");
    if (v3) {
        v3->go_to(1);
        v3->delete_current();
        check(!lexists(d) && undo::label() == "Move to Trash", "the viewer's Move to Trash can be undone with Ctrl+Z");
        v3->undo();
        check(wait_for([&]() { return lexists(d) && v3->paths.contains(d) && v3->current() == d; }),
              "...and Ctrl+Z in the viewer puts it back where it was");
        v3->close();
    }

    // ---- dragging an image out of the viewer, and Ctrl+C
    {
        QString pic = join(vdir, "drag.jpg");
        write_bytes(pic, jpeg_of(q));
        QPointer<ImageViewer> dv = open({pic}, 0);
        wait_for([&]() { return dv && !dv->canvas->pix.isNull(); });
        ViewerCanvas *cv = dv->canvas;
        QObject::disconnect(cv, &ViewerCanvas::drag_out, dv, nullptr);   // (the test takes the drag instead of a QDrag)
        int drags = 0;
        QObject::connect(cv, &ViewerCanvas::drag_out, [&]() { ++drags; });
        auto drag = [&](Qt::KeyboardModifiers mods) {
            QPointF from(cv->width() / 2.0, cv->height() / 2.0), to = from + QPointF(40, 30);
            QMouseEvent press(QEvent::MouseButtonPress, from, cv->mapToGlobal(from), Qt::LeftButton, Qt::LeftButton, mods);
            QMouseEvent move(QEvent::MouseMove, to, cv->mapToGlobal(to), Qt::NoButton, Qt::LeftButton, mods);
            QMouseEvent release(QEvent::MouseButtonRelease, to, cv->mapToGlobal(to), Qt::LeftButton, Qt::NoButton, mods);
            QApplication::sendEvent(cv, &press);
            QApplication::sendEvent(cv, &move);
            QApplication::sendEvent(cv, &release);
        };
        drag(Qt::NoModifier);
        check(cv->fits() && drags == 1, "with the whole image in view, a left-drag takes it out of the viewer");
        cv->set_zoom(30);
        QPointF before = cv->offset;
        drag(Qt::NoModifier);
        bool panned = drags == 1 && cv->offset != before;
        drag(Qt::AltModifier);
        check(!cv->fits() && panned && drags == 2, "zoomed in, a left-drag pans the image and Alt+drag takes it out");
        cv->fit();
        QString file;
        std::unique_ptr<QMimeData> md(dv->image_data(cv, false, &file));
        QImage png = md ? QImage::fromData(md->data("image/png"), "PNG") : QImage();
        check(md && file == pic && md->urls() == QList<QUrl>{QUrl::fromLocalFile(pic)} && md->hasFormat(COPY_ONLY_MIME) &&
                  md->data("image/jpeg") == read_file(pic) && png.size() == QSize(64, 48),
              "what's dragged: the file (to be copied, never moved), its own JPEG bytes, and PNG for apps that take pixels");
        cv->rotate(90);
        QString turned;
        std::unique_ptr<QMimeData> md2(dv->image_data(cv, false, &turned));
        check(md2 && turned != pic && turned.startsWith(join(APP_CACHE(), "viewer-copies")) && basename(turned) == "drag.jpg" &&
                  shown(turned).size() == QSize(48, 64) && shown(pic).size() == QSize(64, 48) &&
                  md2->urls() == QList<QUrl>{QUrl::fromLocalFile(turned)},
              "turned and not saved, a copy as shown is dragged (in Kestrel's cache, by its name), and the file stays as it was");
        cv->reset_view();
        dv->copy_image();
        const QMimeData *clip = QGuiApplication::clipboard()->mimeData();
        check(clip && clip->urls() == QList<QUrl>{QUrl::fromLocalFile(pic)} && clip->hasFormat("x-special/gnome-copied-files") &&
                  clip->hasImage() && !clip->hasFormat(COPY_ONLY_MIME),
              "Ctrl+C puts both the picture and the file on the clipboard (Ctrl+V in a folder pastes a copy)");
        dv->close();
        wait_for([&]() { return !dv; });

        // dropped into a folder on the same drive, it's copied (a drop from Kestrel's views would move it)
        QString into = home_path("dropped");
        makedirs(into);
        auto *drop = new QMimeData;
        drop->setUrls({QUrl::fromLocalFile(pic)});
        drop->setData(COPY_ONLY_MIME, "1");
        FSModel folder_model(g_thumbs);
        int calls = 0;
        bool told_copy = false;
        folder_model.drop_handler = [&](const QStringList &paths, const QString &target, bool copy_only) {
            ++calls;
            told_copy = copy_only && paths == QStringList{pic} && target == into;
            w->handle_drop(paths, target, copy_only);
        };
        folder_model.setRootPath(dirname(into));   // (the model knows the folder it shows and its items)
        wait_for([&]() { return folder_model.index(into).isValid(); });
        folder_model.dropMimeData(drop, Qt::CopyAction, -1, -1, folder_model.index(into));
        delete drop;
        check(wait_for([&]() { return lexists(join(into, "drag.jpg")); }) && lexists(pic) && calls == 1 && told_copy,
              "an image dragged from the viewer into a folder on the same drive is copied there, and stays where it was");
    }

    // ---- new images in the folder join the list
    {
        QString fdir = home_path("generated");
        makedirs(fdir);
        QString x1 = join(fdir, "x1.png"), x2 = join(fdir, "x2.png"), x3 = join(fdir, "x3.png"), z = join(fdir, "z.png");
        q.save(x1);
        q.save(x3);
        ImageViewer::Callbacks fcb;
        fcb.folder_order = [&](const QString &d) { return d == fdir ? QStringList{x1, x2, x3} : QStringList(); };
        QPointer<ImageViewer> fv = new ImageViewer({x1, x3}, 1, fcb);
        fv->show();
        fv->follow_folder(fdir);
        check(fv->followed == fdir, "a viewer opened on a folder's image follows the folder");
        // written as a hidden part and renamed into place, as Kestrel and most programs do
        QString part = join(fdir, ".x2.png.part");
        q.save(part, "PNG");
        util::rename(part, x2);
        q.save(join(fdir, ".hidden.png"));
        bool joined = wait_for([&]() { return fv->paths.size() == 3; });
        check(joined && fv->paths == QStringList({x1, x2, x3}) &&
                  fv->index == 2 && fv->current() == x3 && fv->filmstrip->paths == fv->paths &&
                  fv->windowTitle().contains("3/3"),
              "an image that appears in the folder joins the list in its place in the folder's order, without changing the "
              "image shown (" + QStringList(fv->paths).replaceInStrings(fdir + "/", "").join(", ") + ")");
        q.save(z);
        check(wait_for([&]() { return fv->paths.size() == 4; }) && fv->paths.last() == z && fv->current() == x3,
              "...and one the folder's view doesn't show yet joins at the end");
        check(!fv->paths.contains(join(fdir, ".hidden.png")), "...hidden files (parts being written) don't join");
        fv->close();
        wait_for([&]() { return !fv; });
    }

    // ---- comparing with a slider: B left of the divider, A right of it
    {
        QString sdir = home_path("slider");
        makedirs(sdir);
        QString red = join(sdir, "a-red.png"), blue = join(sdir, "b-blue.png");
        QImage solid(2400, 1200, QImage::Format_RGB32);
        solid.fill(qRgb(255, 0, 0));
        solid.save(red);
        solid.fill(qRgb(0, 0, 255));
        solid.save(blue);
        QPointer<ImageViewer> sv = new ImageViewer({red, blue}, 1, ImageViewer::Callbacks());
        sv->show();
        sv->compare_first_two(3);
        ViewerCanvas *cv = sv->canvas;
        check(sv->compare == 3 && sv->pinned_path == red && sv->current() == blue && cv->isVisible() &&
                  !sv->pinned->isVisible() && cv->under == sv->pinned && cv->split == 0.5 && sv->pinned->size() == cv->size(),
              "Compare in Viewer opens the first image as A and the second as B, over each other with the divider in the "
              "middle");
        check(wait_for([&]() { return !sv->pinned->pix.isNull() && !cv->pix.isNull(); }), "...both shown");
        auto colour_at = [&](double fx) {   // what the canvas shows that far across, below the middle (no messages)
            QImage shot = cv->grab().toImage();
            QRgb c = shot.pixel(int(fx * (shot.width() - 1)), shot.height() / 2 + shot.height() / 10);
            return qRed(c) > 200 && qBlue(c) < 60 ? QString("red") : qBlue(c) > 200 && qRed(c) < 60 ? QString("blue") : QString("other");
        };
        QString left = colour_at(0.25), right = colour_at(0.75);
        check(left == "blue" && right == "red", "half of each shows: B left of the divider, A right of it (" + left + ", " + right + ")");
        auto press = [&](double fx, QEvent::Type type) {
            QPointF at(fx * cv->width(), cv->height() / 2.0);
            QMouseEvent ev(type, at, cv->mapToGlobal(at), Qt::LeftButton,
                           type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(cv, &ev);
        };
        press(0.5, QEvent::MouseButtonPress);
        press(0.0, QEvent::MouseMove);
        press(0.0, QEvent::MouseButtonRelease);
        left = colour_at(0.02), right = colour_at(0.98);
        check(cv->split == 0 && left == "red" && right == "red", "dragged fully left, only A shows (" + left + ", " + right + ")");
        press(1.0, QEvent::MouseButtonPress);
        press(1.0, QEvent::MouseButtonRelease);
        left = colour_at(0.02), right = colour_at(0.98);
        check(cv->split == 1 && left == "blue" && right == "blue",
              "fully right, only B (a click anywhere moves the divider while the images fit) (" + left + ", " + right + ")");
        cv->set_zoom(cv->fit_scale() * 2);
        check(sv->pinned->zoom && std::fabs(*sv->pinned->zoom / sv->pinned->fit_scale() - 2) < 1e-6,
              "zooming B zooms A the same, so the same spot stays under the divider");
        sv->toggle_slider();
        check(sv->compare == 1 && !cv->under && sv->pinned->isVisible(), "D again goes back to side by side");
        sv->toggle_slider();
        check(sv->compare == 3 && cv->split == 0.5, "...and D once more to the slider, the divider back in the middle");
        sv->toggle_compare();
        check(!sv->compare && !cv->under, "X stops comparing");
        sv->close();
        wait_for([&]() { return !sv; });
    }
    // ---- RAW photos the right way up. The RAW plugin returns a camera's embedded preview as stored (a portrait shot's
    // nearly always landscape, marked only by the Orientation tag), so Kestrel turns it: by the file's tag, read from
    // each format's own place (raw_orientation), only when the preview's shape doesn't match the photo's
    {
        auto u16 = [](QByteArray &b, quint32 v, bool le) {
            // two appends: QByteArray{a, b} isn't two bytes but QByteArray(qsizetype a, char b), a copies of b
            b.append(char(le ? v : v >> 8));
            b.append(char(le ? v >> 8 : v));
        };
        auto u32 = [&](QByteArray &b, quint32 v, bool le) {
            if (le)
                u16(b, v & 0xffff, true), u16(b, v >> 16, true);
            else
                u16(b, v >> 16, false), u16(b, v & 0xffff, false);
        };
        // a TIFF structure: header (byte order, magic), IFD0 with ImageWidth and Orientation
        auto tiff = [&](bool le, const QByteArray &magic, int orientation) {
            QByteArray b = QByteArray(le ? "II" : "MM") + magic;
            u32(b, 8, le);
            u16(b, 2, le);
            for (auto [tag, val] : {std::pair{0x0100u, 10u}, std::pair{0x0112u, quint32(orientation)}}) {
                u16(b, tag, le), u16(b, 3, le), u32(b, 1, le), u16(b, val, le), u16(b, 0, le);
            }
            u32(b, 0, le);
            return b;
        };
        auto be = [&](QByteArray &b, quint32 v) { u32(b, v, false); };
        auto save = [&](const QString &name, const QByteArray &data) {
            QString f = home_path("raw/" + name);
            makedirs(dirname(f), true);
            write_text(f, data);
            return f;
        };
        // RAF: its header, then a preview JPEG whose EXIF has the orientation (offset and length at 84 and 88)
        QByteArray exif = QByteArray("Exif\0\0", 6) + tiff(false, QByteArray("\0*", 2), 8);
        QByteArray jpeg("\xff\xd8\xff\xe1", 4);
        u16(jpeg, quint32(exif.size() + 2), false);
        jpeg += exif + QByteArray("\xff\xd9", 2);
        QByteArray raf = QByteArray("FUJIFILMCCD-RAW 0201FF383501").leftJustified(84, '\0');
        be(raf, 100);
        be(raf, quint32(jpeg.size()));
        raf = raf.leftJustified(100, '\0') + jpeg;
        // CR3: ftyp, then moov → Canon's uuid box → CMT1 (a TIFF)
        QByteArray cmt1 = tiff(true, QByteArray("*\0", 2), 6), uuid_payload = QByteArray::fromHex("85c0b687820f11e08111f4ce462b6a48");
        QByteArray cmt1_box;
        be(cmt1_box, quint32(8 + cmt1.size()));
        cmt1_box += "CMT1" + cmt1;
        QByteArray uuid_box;
        be(uuid_box, quint32(8 + 16 + cmt1_box.size()));
        uuid_box += "uuid" + uuid_payload + cmt1_box;
        QByteArray cr3;
        be(cr3, 20);
        cr3 += QByteArray("ftypcrx ") + QByteArray("\0\0\0\1", 4) + "crx ";
        be(cr3, quint32(8 + uuid_box.size()));
        cr3 += "moov" + uuid_box;
        QStringList wrong;
        const QList<std::tuple<QString, QByteArray, int>> files = {
            {"a.dng", tiff(true, QByteArray("*\0", 2), 6), 6},   // DNG, CR2, ARW…: little-endian TIFF
            {"b.nef", tiff(false, QByteArray("\0*", 2), 8), 8},  // big-endian TIFF
            {"c.orf", tiff(true, "RO", 6), 6},                   // Olympus: its own magic number
            {"d.rw2", tiff(true, QByteArray("U\0", 2), 8), 8},   // Panasonic: its own magic number
            {"e.raf", raf, 8},
            {"f.cr3", cr3, 6},
            {"g.crw", QByteArray("II\x1a\0\0\0HEAPCCDR", 14), 0},   // (not read: none)
        };
        for (const auto &[name, data, want] : files) {
            int got = metadata::raw_orientation(save(name, data));
            if (got != want)
                wrong << QString("%1: %2, not %3").arg(name).arg(got).arg(want);
        }
        check(wrong.isEmpty(), "a RAW file's orientation is read from DNG/TIFF (either byte order), ORF, RW2, RAF (its "
                               "preview's EXIF) and CR3 (its CMT1 box)" +
                                   (wrong.isEmpty() ? QString() : " (" + wrong.join("; ") + ")"));

        // a landscape preview (its top-left quarter red) of a portrait photo
        QImage pv(40, 20, QImage::Format_RGB32);
        pv.fill(Qt::blue);
        for (int y = 0; y < 10; ++y)
            for (int x = 0; x < 20; ++x)
                pv.setPixelColor(x, y, Qt::red);
        auto red_at = [](const QImage &im, int x, int y) { return im.pixelColor(x, y) == QColor(Qt::red); };
        QSize portrait(2000, 3000), landscape(3000, 2000);
        QImage t6 = thumbs::turned_preview(pv, portrait, [] { return 6; }), t8 = thumbs::turned_preview(pv, portrait, [] { return 8; }),
               t5 = thumbs::turned_preview(pv, portrait, [] { return 5; }), t7 = thumbs::turned_preview(pv, portrait, [] { return 7; });
        bool turned = t6.size() == QSize(20, 40) && red_at(t6, 15, 5) && t8.size() == QSize(20, 40) && red_at(t8, 5, 35) &&
                      red_at(t5, 5, 5) && red_at(t7, 15, 35) && !red_at(t6, 5, 35);
        check(turned, "a RAW's landscape preview of a portrait photo is turned by its orientation (6: 90° clockwise, "
                      "8: 270°, 5 and 7 mirrored too)");
        int asked = 0;
        QImage same = thumbs::turned_preview(pv, landscape, [&] { return ++asked, 6; });
        QImage unknown = thumbs::turned_preview(pv, portrait, [] { return 0; });
        check(same.size() == pv.size() && asked == 0 && unknown.size() == pv.size() && red_at(unknown, 5, 5),
              "a preview that already has the photo's shape isn't turned (its tag isn't even read), and one with no tag "
              "is left as it is, not squeezed");

        // thumbnails a RAW's that an earlier Kestrel made (perhaps on its side) are made again; another app's are used
        QString dng = home_path("raw/a.dng");
        struct stat st;
        stat(dng.toLocal8Bit().constData(), &st);
        QString cached = join(join(THUMB_DIR(), "normal"), md5(file_uri(dng)) + ".png");
        auto plant = [&](const QString &software, bool marked) {
            makedirs(dirname(cached), true);
            QImage im(128, 85, QImage::Format_RGB32);
            im.fill(Qt::green);
            im.setText("Thumb::URI", file_uri(dng));
            im.setText("Thumb::MTime", QString::number(qint64(st.st_mtime)));
            im.setText("Software", software);
            if (marked)
                im.setText("X-Kestrel-Raw-Turned", "1");
            im.save(cached, "PNG");
        };
        auto green = [](const QImage &im) { return !im.isNull() && im.pixelColor(im.width() / 2, im.height() / 2) == QColor(Qt::green); };
        plant(APP_NAME, false);
        bool old_remade = !green(thumbs::file_thumb(dng, st.st_mtime, 128));
        plant(APP_NAME, true);
        bool new_used = green(thumbs::file_thumb(dng, st.st_mtime, 128));
        plant("GNOME::ThumbnailFactory", false);
        bool other_used = green(thumbs::file_thumb(dng, st.st_mtime, 128));
        check(old_remade && new_used && other_used,
              "a RAW's thumbnail an earlier Kestrel made isn't used (it may lie on its side), one made now is, and another "
              "app's is");
    }

    finish();
}
