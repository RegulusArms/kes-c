#include "menus.h"

#include "prefs.h"
#include "util.h"
#include "windows.h"

#include <QAction>
#include <QComboBox>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSet>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <functional>

using namespace util;

namespace menus {

// the built-in submenus whose entries can be moved one by one (others, like Open With or Send To, move as a whole)
static const QSet<QString> CONTAINERS = {"links", "copy_path", "image", "previews", "viewer_view", "viewer_edit"};

QList<Kind> kinds() { return {FOLDER, FILE, ARCHIVE, SEVERAL, BACKGROUND, VIEWER}; }

QString kind_key(Kind k)
{
    switch (k) {
    case FOLDER: return "folder";
    case FILE: return "file";
    case ARCHIVE: return "archive";
    case SEVERAL: return "several";
    case BACKGROUND: return "background";
    case VIEWER: return "viewer";
    }
    return QString();
}

QString kind_label(Kind k)
{
    switch (k) {
    case FOLDER: return tx("A folder");
    case FILE: return tx("A file");
    case ARCHIVE: return tx("An archive");
    case SEVERAL: return tx("Several items");
    case BACKGROUND: return tx("Empty space in a folder");
    case VIEWER: return tx("The image viewer");
    }
    return QString();
}

// ---------------------------------------------------------------- the default layouts

// The built-in submenus' titles in English. A layout keeps a title in English unless the user renamed it, and shows
// it translated, so a layout saved in one language reads right in another.
static const char *builtin_title(const QString &id)
{
    static const QHash<QString, const char *> titles = {
        {"previews", TX_NOOP("Previews")},       {"viewer_view", TX_NOOP("View")}, {"viewer_edit", TX_NOOP("Rotate and Edit")},
        {"copy_path", TX_NOOP("Copy Path / Name")}, {"links", TX_NOOP("Links & Shortcuts")}, {"image", TX_NOOP("Image")},
        {"rotate", TX_NOOP("Rotate")}};
    return titles.value(id);
}

static Entry item(const QString &id, const QString &label, const QString &note = QString())
{
    Entry e;
    e.id = id, e.label = label, e.note = note;
    return e;
}

static Entry sep()
{
    Entry e;
    e.type = Entry::SEP;
    return e;
}

static Entry submenu(const QString &id, const QString &title, const QList<Entry> &children, const QString &note = QString())
{
    Entry e;
    e.type = Entry::MENU;
    e.id = id, e.label = title, e.note = note, e.children = children;
    return e;
}

static QList<Entry> previews_menu()
{
    return {submenu("previews", tx(builtin_title("previews")),
                    {item("gen_previews", tx("Generate Previews")),
                     item("gen_previews_rec", tx("Generate Previews Recursively")),
                     item("gen_folder_previews", tx("Generate Folder Previews")),
                     item("gen_folder_previews_rec", tx("Generate Folder Previews Recursively")), sep(),
                     item("regen_previews", tx("Regenerate Previews")),
                     item("regen_previews_rec", tx("Regenerate Previews Recursively")),
                     item("regen_folder_previews", tx("Regenerate Folder Previews")),
                     item("regen_folder_previews_rec", tx("Regenerate Folder Previews Recursively"))})};
}

QList<Entry> defaults(Kind k)
{
    QList<Entry> l;
    if (k == VIEWER) {   // ImageViewer::build_menu
        l << item("next", tx("Next")) << item("previous", tx("Previous")) << sep()
          << submenu("viewer_view", tx(builtin_title("viewer_view")),
                     {item("fullscreen", tx("Fullscreen")), item("slideshow", tx("Start / Stop Slideshow")),
                      item("fit", tx("Fit to Window")), item("actual_size", tx("Actual Size")),
                      item("keep_zoom", tx("Keep Zoom Between Images")), sep(), item("filmstrip", tx("Filmstrip")),
                      item("info_panel", tx("Info Panel")), item("info_line", tx("Info Line")), sep(),
                      item("compare", tx("Compare With the Next Image")),
                      item("compare_ab", tx("One at a Time (A/B)"), tx("while comparing")),
                      item("compare_slider", tx("Over Each Other, With a Slider"), tx("while comparing")),
                      item("compare_switch", tx("Show A / Show B"), tx("comparing one at a time"))})
          << submenu("viewer_edit", tx(builtin_title("viewer_edit")),
                     {item("rotate_right", tx("Rotate Right")), item("rotate_left", tx("Rotate Left")),
                      item("flip", tx("Flip Horizontally")), item("save_changes", tx("Save Rotation / Changes…")),
                      item("undo_edits", tx("Undo the Edits"), tx("with crops or resizes not saved")), sep(),
                      item("crop", tx("Crop…")), item("resize", tx("Resize…")), item("paint", tx("Paint and Draw…")),
                      item("straighten", tx("Straighten"))})
          << sep() << item("star", tx("Star / Unstar")) << item("pin", tx("Pin / Unpin"))
          << item("viewer_copy_to", tx("Copy To ▸")) << item("viewer_move_to", tx("Move To ▸"))
          << item("show_in_folder", tx("Show in Folder")) << sep()
          << item("open_default", tx("Open With Default Application")) << item("open_with", tx("Open With…"))
          << item("copy_image", tx("Copy Image")) << item("copy_full_path", tx("Copy Path")) << item("wallpaper", tx("Set as Wallpaper"))
          << item("uwp_add", tx("Add to Selected UWP Monitor"), tx("while UWP's editor is open")) << sep()
          << item("properties", tx("Properties")) << item("trash", tx("Move to Trash")) << item("undo", tx("Undo"));
        return l;
    }
    if (k == BACKGROUND) {
        l << item("new_folder", tx("New Folder…")) << item("new_document", tx("New Document ▸")) << sep() << item("paste", tx("Paste"))
          << item("paste_link", tx("Paste as Link")) << item("link_window", tx("Link…"), tx("not in the Trash"))
          << item("select_all", tx("Select All")) << sep() << item("sort_by", tx("Sort By ▸")) << item("show_hidden", tx("Show Hidden Files"))
          << item("collapse_groups", tx("Collapse All Groups"), tx("when grouped by date"))
          << item("expand_groups", tx("Expand All Groups"), tx("when grouped by date")) << sep()
          << item("open_terminal", tx("Open in Terminal")) << item("bookmark_folder", tx("Bookmark This Folder"))
          << previews_menu() << item("empty_trash", tx("Empty Trash"), tx("in the Trash"))
          << item("empty_trash_bleachbit", tx("Empty Trash with BleachBit…"), tx("in the Trash, with BleachBit installed"))
          << item("scripts", tx("Scripts ▸"), tx("when you have scripts")) << sep() << item("properties", tx("Properties"));
        return l;
    }
    bool folder = k == FOLDER, file = k == FILE, arc = k == ARCHIVE, several = k == SEVERAL;
    l << item("open", tx("Open"));
    if (folder || several) {
        QString n = several ? tx("when all are folders") : QString();
        l << item("open_new_tab", tx("Open in New Tab"), n) << item("open_new_window", tx("Open in New Window"), n);
    }
    if (folder)
        l << item("open_in_editor", tx("Open in (a code editor)"), tx("when one is installed")) << item("open_with", tx("Open With ▸"));
    if (file || several)
        l << item("view_image", several ? tx("View Images") : tx("View Image"), tx("for images"));
    l << item("show_in_folder", tx("Show in Folder"), tx("in search results"))
      << item("collapse_group", tx("Collapse This Group"), tx("when grouped by date"));
    if (file || arc)
        l << item("open_with", tx("Open With ▸"));
    l << sep() << item("cut", tx("Cut")) << item("copy", tx("Copy"));
    if (folder)
        l << item("paste_into", tx("Paste Into Folder"));
    l << item("move_to", tx("Move To…")) << item("copy_to", tx("Copy To…")) << item("duplicate", tx("Duplicate"))
      << item("new_folder_with", tx("New Folder with Selection…"))
      << item("rename", tx("Rename…"))
      << submenu("copy_path", tx(builtin_title("copy_path")),
                 {item("copy_full_path", tx("Copy Full Path")), item("copy_name", tx("Copy Name")), item("copy_uri", tx("Copy URI"))})
      << item("star", tx("Star / Unstar")) << item("pin", tx("Pin / Unpin"));
    QList<Entry> links = {item("link_sym_here", tx("Create Symbolic Link Here")),
                          item("link_rel_here", tx("Create Relative Symbolic Link Here"))};
    if (!folder)
        links << item("link_hard_here", tx("Create Hard Link Here"), tx("for files"));
    links << item("link_window", tx("Link…")) << sep() << item("link_desktop", tx("Send Link to Desktop")) << sep()
          << item("link_edit", tx("Edit Link…"), tx("for symbolic links"))
          << item("link_target", tx("Open Link Target Location"), tx("for symbolic links"));
    if (folder)
        links << sep() << item("add_bookmark", tx("Add to Bookmarks"));
    l << submenu("links", tx(builtin_title("links")), links) << sep();
    if (arc || several) {
        QString n = several ? tx("a split set selected whole") : QString();
        l << item("extract_here", tx("Extract Here"), n) << item("extract_to", tx("Extract To…"), n)
          << item("open_as_archive", tx("Open as Archive"), several ? n : tx("when its program can list it"))
          << item("test_archive", tx("Test Archive"), n);
    }
    if (several)
        l << item("extract_all_here", tx("Extract All Here"), tx("when all are archives"))
          << item("extract_all_to", tx("Extract All To…"), tx("when all are archives"))
          << item("test_archives", tx("Test Archives"), tx("when all are archives"));
    if (file || arc)
        l << item("mount_image", tx("Mount Image"), tx("disk images (.img, .iso, .raw)"))
          << item("mount_image_rw", tx("Mount Image for Writing"), tx("plain disk images you can write to"));
    l << item("compress_quick", tx("Compress to “name.ext”"), tx("once you've compressed something"))
      << item("compress", tx("Compress…")) << item("checksum_create", tx("Create Checksum File…"));
    if (folder || several)
        l << item("find_duplicates", tx("Find Duplicates…"), several ? tx("when all are folders") : QString());
    if (folder)
        l << item("disk_usage", tx("Disk Usage…")) << item("compare_with", tx("Compare With…"))
          << item("sync_to", tx("Sync To…"));
    if (file)
        l << item("verify_signature", tx("Verify Signature"), tx("for signatures (.sig, .asc, .gpg, .sign)"));
    if (file || arc || several)
        l << item("encrypt", tx("Encrypt…"), several ? tx("when no folders are selected") : QString());
    if (file)
        l << item("decrypt", tx("Decrypt"), tx("for encrypted files (.gpg, .pgp, .asc)"));
    if (file)
        l << item("uwp_add", tx("Add to Selected UWP Monitor"), tx("images and videos, while UWP's editor is open"))
          << item("wallpaper", tx("Set as Wallpaper"), tx("for videos, with UWP"))
          << submenu("image", tx(builtin_title("image")),
                     {item("image_wallpaper", tx("Set as Wallpaper")), item("image_cover", tx("Use as Folder Cover")),
                      item("image_copy", tx("Copy Image to Clipboard"))},
                     tx("for images"));
    if (several)
        l << item("compare_images", tx("Compare in Viewer"), tx("for two images"));
    if (file || several) {
        QString images = several ? tx("when all are images") : tx("for images");
        QString videos = several ? tx("when all are videos, with ffmpeg installed") : tx("for videos, with ffmpeg installed");
        l << submenu("rotate", tx(builtin_title("rotate")),
                     {item("rotate_cw", tx("Rotate 90° Clockwise")), item("rotate_180", tx("Rotate 180°")),
                      item("rotate_ccw", tx("Rotate 90° Counter-clockwise")), sep(), item("flip_horizontal", tx("Flip Horizontally")),
                      item("flip_vertical", tx("Flip Vertically"))},
                     images)
          << item("convert_image", tx("Convert Image…"), images)
          << item("convert_video", tx("Convert Video…"), videos)
          << item("extract_audio", tx("Extract Audio…"), videos);
    }
    if (file || several || folder)
        l << item("convert_audio", tx("Convert Audio…"),
                  folder    ? tx("with ffmpeg installed")
                  : several ? tx("when all are audio files or all are folders, with ffmpeg installed")
                            : tx("for audio files, with ffmpeg installed"));
    if (file || several)
        l << item("wipe_metadata", tx("Wipe Metadata…"), several ? tx("when images are selected") : tx("for images"));
    if (folder || several) {
        QString n = several ? tx("when all are folders") : QString();
        l << item("folder_colour", tx("Folder Colour ▸"), n) << item("show_image_previews", tx("Show Image Previews"), n);
    }
    if (folder)
        l << item("reset_cover", tx("Reset Folder Cover"), tx("when it has a cover"));
    if (!folder)
        l << item("send_to", tx("Send To ▸"), tx("with apps to send to, not for folders"));
    if (folder)
        l << item("network_sharing", tx("Network Sharing…"), tx("with Samba installed"));
    l << item("scripts", tx("Scripts ▸"), tx("when you have scripts"));
    if (folder)
        l << item("regen_preview", tx("Regenerate Preview")) << previews_menu() << item("open_terminal", tx("Open in Terminal"));
    l << sep() << item("trash", tx("Move to Trash")) << item("delete", tx("Delete Permanently…"))
      << item("shred", tx("Shred with BleachBit…"), tx("with BleachBit installed")) << sep();
    if (folder || several)
        l << item("calculate_size", tx("Calculate Folder Size"), several ? tx("when all are folders") : QString());
    if (file || arc)
        l << item("open_metadata", tx("Open Metadata"), tx("for images; with exiftool, videos, audio and documents too"));
    l << item("properties", tx("Properties"));
    return l;
}

// ---------------------------------------------------------------- saving and reading

static QString key_for(Kind k) { return "menus/" + kind_key(k); }

static QJsonArray to_json(const QList<Entry> &items)
{
    QJsonArray a;
    for (const Entry &e : items) {
        if (e.type == Entry::SEP)
            a << QJsonObject{{"sep", true}};
        else if (e.type == Entry::MENU)
            a << QJsonObject{{"menu", e.id},
                             {"title", builtin_title(e.id) && e.label == tx(builtin_title(e.id)) ? QString(builtin_title(e.id)) : e.label},
                             {"items", to_json(e.children)}};
        else if (e.off)
            a << QJsonObject{{"id", e.id}, {"off", true}};
        else
            a << QJsonObject{{"id", e.id}};
    }
    return a;
}

static void ids_in(const QList<Entry> &items, QStringList &out)
{
    for (const Entry &e : items) {
        if (e.type != Entry::SEP && !e.id.isEmpty() && !out.contains(e.id))
            out << e.id;
        ids_in(e.children, out);
    }
}

static const Entry *find_entry(const QList<Entry> &items, const QString &id)
{
    for (const Entry &e : items) {
        if (e.type != Entry::SEP && e.id == id)
            return &e;
        if (const Entry *c = find_entry(e.children, id))
            return c;
    }
    return nullptr;
}

static QList<Entry> from_json(const QJsonArray &a, const QList<Entry> &defs)
{
    QList<Entry> out;
    for (const QJsonValue &v : a) {
        QJsonObject o = v.toObject();
        if (o.value("sep").toBool()) {
            out << sep();
        } else if (o.contains("menu")) {
            QString id = o.value("menu").toString(), title = o.value("title").toString();
            if (const char *en = builtin_title(id); en && (title == en || title.isEmpty()))
                title = tx(en);
            Entry m = submenu(id, title, from_json(o.value("items").toArray(), defs));
            out << m;
        } else if (o.contains("id")) {
            QString id = o.value("id").toString();
            const Entry *d = find_entry(defs, id);
            if (!d || d->type != Entry::ITEM)
                continue;   // gone in this version
            Entry e = *d;
            e.off = o.value("off").toBool();
            out << e;
        }
    }
    return out;
}

bool customised(Kind k) { return settings().contains(key_for(k)); }

// Entries of the defaults the saved layout has never seen (added in a later version) go where they are by default:
// right after the entry they follow there (in the same submenu as it), or first if none of those is in the layout.
static void add_unseen(QList<Entry> &items, const QList<Entry> &defs, const QStringList &known)
{
    QStringList have;
    ids_in(items, have);
    // the defaults flattened in order (a built-in submenu: itself, then its entries)
    QList<const Entry *> flat;
    std::function<void(const QList<Entry> &)> walk = [&](const QList<Entry> &l) {
        for (const Entry &e : l) {
            if (e.type == Entry::SEP)
                continue;
            flat << &e;
            walk(e.children);
        }
    };
    walk(defs);
    // where an id sits in `items`: its list and index
    std::function<bool(QList<Entry> &, const QString &, QList<Entry> **, int *)> locate =
        [&](QList<Entry> &l, const QString &id, QList<Entry> **list, int *at) -> bool {
        for (int i = 0; i < l.size(); ++i) {
            if (l[i].type != Entry::SEP && l[i].id == id) {
                *list = &l, *at = i;
                return true;
            }
            if (locate(l[i].children, id, list, at))
                return true;
        }
        return false;
    };
    for (int i = 0; i < flat.size(); ++i) {
        const Entry *e = flat[i];
        if (known.contains(e->id) || have.contains(e->id))
            continue;
        QList<Entry> *list = &items;
        int at = -1;
        for (int j = i - 1; j >= 0; --j)
            if (locate(items, flat[j]->id, &list, &at))
                break;
        Entry copy = *e;
        if (copy.type == Entry::MENU) {   // a whole new submenu: only its unseen entries
            QList<Entry> kids;
            for (const Entry &c : copy.children)
                if (c.type == Entry::SEP || (!known.contains(c.id) && !have.contains(c.id)))
                    kids << c;
            copy.children = kids;
        }
        list->insert(at + 1, copy);
        ids_in(QList<Entry>{copy}, have);
    }
}

QList<Entry> layout(Kind k)
{
    QList<Entry> defs = defaults(k);
    if (!customised(k))
        return defs;
    QJsonObject o = QJsonDocument::fromJson(settings().value(key_for(k)).toString().toUtf8()).object();
    QList<Entry> items = from_json(o.value("items").toArray(), defs);
    QStringList known;
    for (const QJsonValue &v : o.value("known").toArray())
        known << v.toString();
    add_unseen(items, defs, known);
    return items;
}

void save(Kind k, const QList<Entry> &items)
{
    QStringList known;
    ids_in(defaults(k), known);
    ids_in(items, known);
    QJsonObject o{{"items", to_json(items)}, {"known", QJsonArray::fromStringList(known)}};
    prefs::set(key_for(k), QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
}

void reset(Kind k) { prefs::reset({key_for(k)}); }

void reset_all()
{
    QStringList keys;
    for (Kind k : kinds())
        keys << key_for(k);
    prefs::reset(keys);
}

// ---------------------------------------------------------------- arranging a built menu

void tag(QAction *a, const QString &id)
{
    if (a)
        a->setProperty("menu_id", id);
}

QString id_of(const QAction *a) { return a ? a->property("menu_id").toString() : QString(); }

void arrange(QMenu *menu, Kind k)
{
    if (!customised(k))
        return;
    QList<Entry> lay = layout(k);
    QHash<QString, QList<QAction *>> present;   // an entry can be several actions (one per code editor…)
    QStringList order;                          // the ids as the default menu has them
    QHash<QString, QMenu *> containers;
    for (QAction *a : menu->actions()) {
        QString id = id_of(a);
        if (a->menu() && CONTAINERS.contains(id)) {
            containers[id] = a->menu();
            for (QAction *c : a->menu()->actions())
                if (!c->isSeparator() && !id_of(c).isEmpty()) {
                    present[id_of(c)] << c;
                    if (!order.contains(id_of(c)))
                        order << id_of(c);
                }
        } else if (!a->isSeparator() && !id.isEmpty()) {
            present[id] << a;
            if (!order.contains(id))
                order << id;
        }
    }
    for (QAction *a : menu->actions())   // (they stay the menu's: deleted with it)
        menu->removeAction(a);
    for (QMenu *c : containers)
        for (QAction *a : c->actions())
            c->removeAction(a);
    // entries the layout doesn't know at all (not even hidden) follow the one before them in the default menu
    QStringList in_layout;
    ids_in(lay, in_layout);
    QHash<QString, QStringList> followers;
    QStringList first;
    for (int i = 0; i < order.size(); ++i) {
        if (in_layout.contains(order[i]))
            continue;
        QString pred;
        for (int j = i - 1; j >= 0 && pred.isEmpty(); --j)
            if (in_layout.contains(order[j]) || followers.contains(order[j]))
                pred = order[j];
        if (pred.isEmpty())
            first << order[i];
        else
            followers[pred] << order[i];
    }
    std::function<void(QMenu *, const QList<Entry> &, bool)> place = [&](QMenu *target, const QList<Entry> &items, bool top) {
        bool pending = false;
        auto put = [&](const QString &id, auto &self) -> void {
            if (present.contains(id)) {
                if (pending && !target->isEmpty())
                    target->addSeparator();
                pending = false;
                for (QAction *a : present[id])
                    target->addAction(a);
            }
            for (const QString &f : followers.value(id))
                self(f, self);
        };
        if (top)
            for (const QString &f : first)
                put(f, put);
        for (const Entry &e : items) {
            if (e.type == Entry::SEP) {
                pending = true;
            } else if (e.type == Entry::MENU) {
                auto *sub = new QMenu(QString(e.label).replace('&', "&&"), target);   // (a lone & would underline the next letter)
                if (QMenu *c = containers.value(e.id))
                    sub->setIcon(c->icon());
                place(sub, e.children, false);
                if (sub->isEmpty()) {
                    delete sub;
                    continue;
                }
                if (pending && !target->isEmpty())
                    target->addSeparator();
                pending = false;
                tag(target->addMenu(sub), e.id);
            } else if (!e.off) {
                put(e.id, put);
            } else {
                for (const QString &f : followers.value(e.id))   // after a hidden entry: still in that place
                    put(f, put);
            }
        }
    };
    place(menu, lay, true);
}

// ---------------------------------------------------------------- the editor

enum { TypeRole = Qt::UserRole + 1, IdRole };

// Dragging rearranges; a submenu can't go inside another, and entries can only go inside submenus
class MenuTree : public QTreeWidget {
public:
    std::function<void()> changed;

protected:
    void dropEvent(QDropEvent *ev) override
    {
        QTreeWidget::dropEvent(ev);
        for (int i = topLevelItemCount() - 1; i >= 0; --i) {
            QTreeWidgetItem *top = topLevelItem(i);
            for (int j = top->childCount() - 1; j >= 0; --j)
                if (top->child(j)->data(0, TypeRole).toInt() == Entry::MENU)
                    insertTopLevelItem(i + 1, top->takeChild(j));
        }
        if (changed)
            changed();
    }
};

Editor::Editor(QWidget *parent) : QWidget(parent)
{
    setObjectName("menu_editor");
    auto *lay = new QVBoxLayout(this);
    auto *top = new QHBoxLayout;
    top->addWidget(new QLabel(tx("The right-click menu for:")));
    kind_box = new QComboBox;
    kind_box->setObjectName("menu_kind");
    for (Kind k : kinds())
        kind_box->addItem(kind_label(k), int(k));
    top->addWidget(kind_box, 1);
    lay->addLayout(top);
    auto *help = new QLabel(tx("Untick an entry to hide it. Drag entries to reorder them or to move them into or out of a "
                            "submenu. An entry only appears when it applies (Extract for archives, a tool that's "
                            "installed…), wherever it's placed."));
    help->setWordWrap(true);
    lay->addWidget(help);
    auto *mid = new QHBoxLayout;
    auto *t = new MenuTree;
    tree = t;
    tree->setObjectName("menu_tree");
    tree->setHeaderLabels({tx("Entry"), tx("Appears")});
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree->setDragDropMode(QAbstractItemView::InternalMove);
    tree->setSelectionMode(QAbstractItemView::SingleSelection);
    tree->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    t->changed = [this]() { store(); };
    mid->addWidget(tree, 1);
    auto *side = new QVBoxLayout;
    auto button = [&](const QString &text, std::function<void()> fn) {
        auto *b = new QPushButton(text);
        connect(b, &QPushButton::clicked, this, fn);
        side->addWidget(b);
        return b;
    };
    button(tx("Move Up"), [this]() { move_selected(-1); });
    button(tx("Move Down"), [this]() { move_selected(1); });
    button(tx("Add Separator"), [this]() { add_separator(); });
    button(tx("New Submenu…"), [this]() {
        ask_text(this, tx("New Submenu"), tx("Name:"), "", [this](const QString &name) {
            if (!name.trimmed().isEmpty())
                add_submenu(name.trimmed());
        });
    });
    button(tx("Rename Submenu…"), [this]() {
        QTreeWidgetItem *it = tree->currentItem();
        if (it && it->data(0, TypeRole).toInt() == Entry::MENU)
            tree->editItem(it, 0);
    });
    button(tx("Remove"), [this]() { remove_selected(); });
    side->addStretch(1);
    button(tx("Reset to Default"), [this]() {
        ask_yes(this, tx("Reset to Default"), tx("Put the menu for “%1” back as it was?").arg(kind_box->currentText()),
                [this]() {
                    reset(kind());
                    reload();
                });
    });
    mid->addLayout(side);
    lay->addLayout(mid, 1);
    connect(kind_box, &QComboBox::currentIndexChanged, this, &Editor::reload);
    connect(tree, &QTreeWidget::itemChanged, this, [this]() { store(); });
    reload();
}

Kind Editor::kind() const { return Kind(kind_box->currentData().toInt()); }

QTreeWidgetItem *Editor::item_for(const Entry &e)
{
    auto *it = new QTreeWidgetItem;
    it->setData(0, TypeRole, int(e.type));
    it->setData(0, IdRole, e.id);
    Qt::ItemFlags base = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled;
    if (e.type == Entry::SEP) {
        it->setText(0, tx("──────── separator"));
        it->setFlags(base);
    } else if (e.type == Entry::MENU) {
        it->setText(0, e.label);
        QFont f = it->font(0);
        f.setBold(true);
        it->setFont(0, f);
        it->setText(1, e.note.isEmpty() ? tx("submenu") : tx("submenu, %1").arg(e.note));
        it->setFlags(base | Qt::ItemIsDropEnabled | Qt::ItemIsEditable);
        for (const Entry &c : e.children)
            it->addChild(item_for(c));
    } else {
        it->setText(0, e.label);
        it->setText(1, e.note);
        it->setFlags(base | Qt::ItemIsUserCheckable);
        it->setCheckState(0, e.off ? Qt::Unchecked : Qt::Checked);
    }
    return it;
}

void Editor::fill(const QList<Entry> &items)
{
    loading = true;
    tree->clear();
    for (const Entry &e : items)
        tree->addTopLevelItem(item_for(e));
    tree->expandAll();
    loading = false;
}

void Editor::reload()
{
    if (!storing)
        fill(menus::layout(kind()));
}

static QList<Entry> read_tree(QTreeWidgetItem *parent, Kind k)
{
    QList<Entry> defs = defaults(k);
    QList<Entry> out;
    for (int i = 0; i < parent->childCount(); ++i) {
        QTreeWidgetItem *it = parent->child(i);
        int type = it->data(0, TypeRole).toInt();
        if (type == Entry::SEP) {
            out << sep();
        } else if (type == Entry::MENU) {
            out << submenu(it->data(0, IdRole).toString(), it->text(0), read_tree(it, k));
        } else {
            QString id = it->data(0, IdRole).toString();
            const Entry *d = find_entry(defs, id);
            Entry e = d ? *d : item(id, it->text(0));
            e.off = it->checkState(0) != Qt::Checked;
            out << e;
        }
    }
    return out;
}

void Editor::store()
{
    if (loading)
        return;
    storing = true;
    save(kind(), read_tree(tree->invisibleRootItem(), kind()));
    storing = false;
}

void Editor::add_separator()
{
    QTreeWidgetItem *cur = tree->currentItem();
    QTreeWidgetItem *parent = cur && cur->parent() ? cur->parent() : tree->invisibleRootItem();
    int at = cur ? parent->indexOfChild(cur) + 1 : parent->childCount();
    loading = true;
    auto *it = item_for(sep());
    parent->insertChild(at, it);
    tree->setCurrentItem(it);
    loading = false;
    store();
}

void Editor::add_submenu(const QString &title)
{
    QTreeWidgetItem *cur = tree->currentItem();
    while (cur && cur->parent())
        cur = cur->parent();
    QTreeWidgetItem *root = tree->invisibleRootItem();
    int at = cur ? root->indexOfChild(cur) + 1 : root->childCount();
    int n = 1;
    QStringList used;
    for (int i = 0; i < root->childCount(); ++i)
        used << root->child(i)->data(0, IdRole).toString();
    while (used.contains(QString("custom%1").arg(n)))
        ++n;
    loading = true;
    auto *it = item_for(submenu(QString("custom%1").arg(n), title, {}));
    root->insertChild(at, it);
    tree->setCurrentItem(it);
    loading = false;
    store();
}

void Editor::move_selected(int by)
{
    QTreeWidgetItem *it = tree->currentItem();
    if (!it)
        return;
    QTreeWidgetItem *root = tree->invisibleRootItem();
    QTreeWidgetItem *parent = it->parent() ? it->parent() : root;
    int i = parent->indexOfChild(it);
    bool is_menu = it->data(0, TypeRole).toInt() == Entry::MENU;
    loading = true;
    bool expanded = it->isExpanded();
    if (parent != root && ((by < 0 && i == 0) || (by > 0 && i == parent->childCount() - 1))) {
        // out of its submenu, just before or after it
        parent->takeChild(i);
        int at = root->indexOfChild(parent) + (by > 0 ? 1 : 0);
        root->insertChild(at, it);
    } else {
        QTreeWidgetItem *next = parent->child(i + by);
        if (!next) {
            loading = false;
            return;
        }
        parent->takeChild(i);
        if (!is_menu && parent == root && next->data(0, TypeRole).toInt() == Entry::MENU) {
            // into the submenu it meets: at its end coming up, at its start going down
            next->insertChild(by < 0 ? next->childCount() : 0, it);
            next->setExpanded(true);
        } else {
            parent->insertChild(i + by, it);
        }
    }
    it->setExpanded(expanded);
    tree->setCurrentItem(it);
    loading = false;
    store();
}

void Editor::remove_selected()
{
    QTreeWidgetItem *it = tree->currentItem();
    if (!it)
        return;
    int type = it->data(0, TypeRole).toInt();
    if (type == Entry::ITEM)
        return;   // hidden by unticking it, so it keeps its place
    QTreeWidgetItem *parent = it->parent() ? it->parent() : tree->invisibleRootItem();
    int at = parent->indexOfChild(it);
    loading = true;
    parent->takeChild(at);
    if (type == Entry::MENU)
        while (it->childCount())   // its entries stay, where it was
            parent->insertChild(at++, it->takeChild(0));
    delete it;
    loading = false;
    store();
}

}  // namespace menus
