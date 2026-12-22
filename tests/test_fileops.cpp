// File operations: copy, move, merge, replace, delete, cancel, trash, links, unique names, and undoing them.
#include "common.h"

#include "archive_ui.h"
#include "dialogs.h"
#include "hashcheck.h"
#include "links.h"
#include "linkwin.h"
#include "prefs.h"
#include "stats.h"

#include <QCryptographicHash>
#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QTreeWidget>

#include <dirent.h>
#include <fcntl.h>
#include <gio/gdesktopappinfo.h>
#include <linux/fs.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <utime.h>

#include <atomic>
#include <thread>

using namespace test;

static QStringList boxes;   // texts of message boxes that popped up (closed automatically)

static QString P(const QString &n) { return home_path(n); }

static void make(const QString &path, const QByteArray &data = "x")
{
    makedirs(dirname(path), true);
    write_text(path, data);
}

static QString text_of(const QString &path) { return QString::fromUtf8(read_file(path)); }

// Run start_ops and wait until it has finished; false if it didn't within the time.
static bool run_ops(MainWindow *w, const QList<fileops::Job> &jobs, const QString &undo_label = QString(),
                    Task **task_out = nullptr)
{
    bool done = false;
    Task *t = fileops::start_ops(w, jobs, "Test", [&done]() { done = true; }, undo_label);
    if (task_out)
        *task_out = t;
    QPointer<Task> tp(t);
    return wait_for([&]() { return done || !tp; }, 20000) && wait_for([&]() { return !tp; }, 5000);
}

static bool undo_and_wait(MainWindow *w, const std::function<bool()> &result)
{
    undo::undo(w);
    return wait_for(result, 8000);
}

int main(int argc, char **argv)
{
    int rc;
    if (is_tower(argc, argv, &rc))
        return rc;
    QApplication app(argc, argv);
    setup_app();
    stats::enable();   // KESTREL_STATS: checked at the end
    MainWindow *w = open_window({HOME()});
    QTimer closer;   // message boxes: note their text and close them
    QObject::connect(&closer, &QTimer::timeout, []() {
        if (auto *m = shown_window<QMessageBox>()) {
            boxes << m->text();
            m->done(0);
        }
    });
    closer.start(100);

    // ---- copy
    makedirs(P("dst"), true);
    make(P("src/a.txt"), "alpha");
    ::chmod(enc(P("src/a.txt")).constData(), 0640);
    struct utimbuf times{1000000000, 1000000000};
    ::utime(enc(P("src/a.txt")).constData(), &times);
    check(run_ops(w, {{"copy", P("src/a.txt"), P("dst/a.txt")}}) && boxes.isEmpty(), "a copy finishes without errors");
    struct stat st;
    stat_(P("dst/a.txt"), st);
    check(text_of(P("dst/a.txt")) == "alpha" && exists(P("src/a.txt")), "copy: same contents, original kept");
    check((st.st_mode & 0777) == 0640 && st.st_mtime == 1000000000, "copy: permissions and modification time kept");

    make(P("tree/sub/deep/f.bin"), QByteArray(300000, 'z'));
    make(P("tree/sub/g.txt"), "g");
    makedirs(P("tree/empty"));
    util::symlink("sub/g.txt", P("tree/rel-link"));
    util::symlink("/nonexistent/target", P("tree/dangling"));
    make(P("tree/100% %1 файл.txt"), "odd name");
    check(run_ops(w, {{"copy", P("tree"), P("tree2")}}), "a folder copy finishes");
    check(read_file(P("tree2/sub/deep/f.bin")).size() == 300000 && text_of(P("tree2/sub/g.txt")) == "g",
          "folder copy: nested files");
    check(isdir(P("tree2/empty")), "folder copy: empty folders");
    check(islink(P("tree2/rel-link")) && util::readlink(P("tree2/rel-link")) == "sub/g.txt",
          "folder copy: relative links stay links to the same target");
    check(islink(P("tree2/dangling")) && util::readlink(P("tree2/dangling")) == "/nonexistent/target",
          "folder copy: broken links are copied as they are");
    check(text_of(P("tree2/100% %1 файл.txt")) == "odd name", "folder copy: names with %, %1 and non-ASCII letters");

    // ---- move
    make(P("m/one.txt"), "1");
    struct stat before;
    stat_(P("m/one.txt"), before);
    check(run_ops(w, {{"move", P("m/one.txt"), P("dst/one.txt")}}), "a move finishes");
    stat_(P("dst/one.txt"), st);
    check(!lexists(P("m/one.txt")) && text_of(P("dst/one.txt")) == "1", "move: the file is at the new place only");
    check(st.st_ino == before.st_ino, "move on the same drive renames (no copy)");

    // ---- merge and replace
    make(P("A/only-a.txt"), "a");
    make(P("A/both.txt"), "from A");
    make(P("B/only-b.txt"), "b");
    make(P("B/both.txt"), "from B");
    make(P("A/sub/s.txt"), "s from A");
    make(P("B/sub/s.txt"), "s from B");
    make(P("A/photo.tar.gz"), "tgz from A");
    make(P("B/photo.tar.gz"), "tgz from B");
    make(P("A/clash"), "a file from A");   // a file where B has a folder of that name
    make(P("B/clash/in.txt"), "in");
    make(P("A/num-(1).txt"), "num from A");   // a name that already has a suffix
    make(P("B/num-(1).txt"), "num from B");
    check(run_ops(w, {{"merge_copy", P("A"), P("B")}}), "a merge finishes");
    check(text_of(P("B/only-a.txt")) == "a" && text_of(P("B/only-b.txt")) == "b",
          "merge: files from both folders are there");
    check(text_of(P("B/both.txt")) == "from B" && text_of(P("B/both-(1).txt")) == "from A",
          "merge: a file in both is kept, and the copied one put beside it as name-(1).ext (nothing replaced by default)");
    check(text_of(P("B/sub/s.txt")) == "s from B" && text_of(P("B/sub/s-(1).txt")) == "s from A" &&
              !lexists(P("B/sub-(1)")),
          "merge: a folder in both is merged into, and a file in both inside it kept beside as well");
    check(text_of(P("B/photo.tar.gz")) == "tgz from B" && text_of(P("B/photo-(1).tar.gz")) == "tgz from A" &&
              text_of(P("B/clash/in.txt")) == "in" && text_of(P("B/clash-(1)")) == "a file from A" &&
              text_of(P("B/num-(1).txt")) == "num from B" && text_of(P("B/num-(2).txt")) == "num from A",
          "merge: the suffix goes before .tar.gz; a file meeting a folder of its name goes beside it; a name already "
          "ending in -(1) becomes -(2)");
    make(P("A/both.txt"), "from A again");
    check(run_ops(w, {{"merge_copy", P("A"), P("B")}}) && text_of(P("B/both.txt")) == "from B" &&
              text_of(P("B/both-(1).txt")) == "from A" && text_of(P("B/both-(2).txt")) == "from A again",
          "merge: merged again, a name whose -(1) is taken too gets the next free number, -(2)");
    {
        fileops::Job over{"merge_copy", P("A"), P("B"), true};
        over.overwrite = true;
        make(P("A/both.txt"), "from A, replacing");
        QFile::remove(P("A/clash"));   // (a file never replaces a folder: that would stop the merge with an error)
        check(run_ops(w, {over}) && text_of(P("B/both.txt")) == "from A, replacing" &&
                  text_of(P("B/sub/s.txt")) == "s from A" && text_of(P("B/both-(2).txt")) == "from A again" &&
                  !lexists(P("B/both-(3).txt")),
              "merge with \"Replace files with the same names\" ticked replaces them, and adds no -(n) copies");
    }
    // ---- a merge into a folder that contains the source, the source holding a folder named like itself: x/1/1
    // moved to x is merged into x/1, and its entry "1" (x/1/1/1) meets a folder of that name there, x/1/1, the
    // source itself: the inner folder's files were copied into the source and deleted with it (seen once). The copy
    // refuses the merge into the source, with every file still there, and Paste refuses the plan with a message.
    make(P("x/1/1/img.jpg"), "outer");
    make(P("x/1/1/1/pic.jpg"), "inner");
    {
        boxes.clear();
        bool ran = run_ops(w, {{"merge_move", P("x/1/1"), P("x/1"), true}});
        bool told = wait_for([]() { return boxes.join(" ").contains("the folder being copied or moved itself"); }, 5000);
        QStringList inner;   // where "inner" ended up, anywhere under x
        for (QDirIterator it(P("x"), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories); it.hasNext();)
            if (text_of(it.next()) == "inner")
                inner << it.filePath().mid(P("x").size());
        check(ran && told && text_of(P("x/1/1/1/pic.jpg")) == "inner" && inner.size() == 1 &&
                  (text_of(P("x/1/1/img.jpg")) == "outer" || text_of(P("x/1/img.jpg")) == "outer") && isdir(P("x/1/1")),
              "a merge into a folder that contains the source stops with an error when it reaches the source itself, "
                  "and nothing is lost (pic.jpg at: " + (inner.isEmpty() ? QString("nowhere, lost") : inner.join(", ")) + ")");
        boxes.clear();
        QList<fileops::Job> planned;
        bool done = false;
        fileops::plan_transfer(w, {P("x/1/1")}, P("x"), "move", [&](const QList<fileops::Job> &jobs) {
            planned = jobs;
            done = true;
        });
        bool refused = wait_for([&]() { return done; }, 5000) &&
                       wait_for([]() { return boxes.join(" ").contains("which contains it"); }, 5000);
        check(refused && planned.isEmpty() && !shown_window<ConflictDialog>(),
              "pasting a folder into a folder that contains it, where a folder of its name is, is refused with a message "
              "instead of asking to merge");
        boxes.clear();
    }
    check(merge_name("1.jpeg", 1, false) == "1-(1).jpeg" && merge_name("1-(1).jpeg", 2, false) == "1-(2).jpeg" &&
              merge_name("v1.2", 1, true) == "v1.2-(1)" && merge_name(".bashrc", 1, false) == ".bashrc-(1)" &&
              merge_name("a.tar.gz", 3, false) == "a-(3).tar.gz" && merge_name("-(1)", 1, false) == "-(1)-(1)" &&
              merge_name("x-(a).txt", 1, false) == "x-(a)-(1).txt",
          "merge_name: name-(n).ext, an earlier -(n) taken off, a folder's dots kept in its stem");
    // resume (the admin session finishing a copy Kestrel began): the copy made before isn't copied again
    {
        make(P("R/src/done.txt"), "copied before");
        make(P("R/src/new.txt"), "not copied yet");
        make(P("R/src/other.txt"), "the source's");
        makedirs(P("R/dst"), true);
        check(run_ops(w, {{"copy", P("R/src/done.txt"), P("R/dst/done.txt")}}), "resume: the earlier copy is made");
        make(P("R/dst/other.txt"), "someone else's, a different size");
        fileops::Job res{"merge_copy", P("R/src"), P("R/dst"), true};
        res.resume = true;
        QStringList got;
        bool ran = run_ops(w, {res});
        got = listdir(P("R/dst"));
        got.sort();
        check(ran && got == QStringList({"done.txt", "new.txt", "other-(1).txt", "other.txt"}) &&
                  text_of(P("R/dst/other.txt")) == "someone else's, a different size" &&
                  text_of(P("R/dst/other-(1).txt")) == "the source's",
              "resume: the copy made before is left alone (no done-(1).txt), the rest copied, another file of the same "
              "name kept beside (" + got.join(", ") + ")");
    }
    // merge by contents (Job::hash): a name taken by the same contents isn't copied (a move puts the original in the
    // trash); by other contents, the copy goes beside as name-(last 4 hex digits of its SHA-256).ext
    {
        auto tail = [](const QByteArray &data) {
            return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex().right(4));
        };
        make(P("H/src/same.txt"), "identical");
        make(P("H/src/diff.tar.gz"), "the source's");
        make(P("H/src/sub/inner.txt"), "inner, the same");
        make(P("H/src/new.txt"), "new");
        util::symlink("same.txt", P("H/src/link"));
        make(P("H/dst/same.txt"), "identical");
        make(P("H/dst/diff.tar.gz"), "someone else's");
        make(P("H/dst/sub/inner.txt"), "inner, the same");
        util::symlink("same.txt", P("H/dst/link"));
        QString hashed = "diff-(" + tail("the source's") + ").tar.gz";
        fileops::Job hj{"merge_copy", P("H/src"), P("H/dst"), true};
        hj.hash = true;
        bool ran = run_ops(w, {hj});
        QStringList got = listdir(P("H/dst"));
        got.sort();
        QStringList want = {"diff.tar.gz", hashed, "link", "new.txt", "same.txt", "sub"};
        want.sort();
        check(ran && got == want && listdir(P("H/dst/sub")) == QStringList{"inner.txt"} &&
                  text_of(P("H/dst/diff.tar.gz")) == "someone else's" && text_of(join(P("H/dst"), hashed)) == "the source's",
              "merge by contents: identical files and links (also in a folder merged into) aren't copied again; a "
              "different file goes beside as " + hashed + ", before .tar.gz (" + got.join(", ") + ")");
        check(run_ops(w, {hj}) && listdir(P("H/dst")).size() == want.size(),
              "merge by contents, again: the copy made under the hashed name is found identical, nothing added");
        make(P("H/src/diff.tar.gz"), "changed again");   // a different file whose hashed name is taken by another
        QString taken = "diff-(" + tail("changed again") + ").tar.gz";
        make(join(P("H/dst"), taken), "a stranger under that name");
        check(run_ops(w, {hj}) && text_of(join(P("H/dst"), taken)) == "a stranger under that name" &&
                  text_of(P("H/dst/diff-(" + tail("changed again") + ")-(1).tar.gz")) == "changed again",
              "merge by contents: a hashed name taken by other contents is kept, the copy goes beside it as -(1)");

        QDir(join(TRASH_DIR(), "files")).removeRecursively();
        makedirs(join(TRASH_DIR(), "files"), true);
        fileops::Job mj{"merge_move", P("H/src"), P("H/dst"), true};
        mj.hash = true;
        make(P("H/src/diff.tar.gz"), "moved, different");
        QString moved = "diff-(" + tail("moved, different") + ").tar.gz";
        ran = run_ops(w, {mj});
        QStringList trashed = listdir(join(TRASH_DIR(), "files"));
        trashed.sort();
        check(ran && !lexists(P("H/src")) && text_of(join(P("H/dst"), moved)) == "moved, different" &&
                  text_of(P("H/dst/same.txt")) == "identical" &&
                  trashed.contains("same.txt") && trashed.contains("inner.txt") && trashed.contains("link") &&
                  trashed.contains("new.txt") && !trashed.contains(moved) && !trashed.contains("diff.tar.gz"),
              "move merged by contents: the originals already there went to the trash, the different one moved in "
              "beside, the source folder is gone (trash: " + trashed.join(", ") + ")");

        // a single file kept beside one of the same name (Keep Both by contents): identical, a move trashes it
        make(P("H/one/same.txt"), "identical");
        fileops::Job one{"merge_move", P("H/one/same.txt"), P("H/dst/same.txt"), true};
        one.hash = true;
        check(run_ops(w, {one}) && !lexists(P("H/one/same.txt")) && text_of(P("H/dst/same.txt")) == "identical" &&
                  !lexists(P("H/dst/same-(" + tail("identical") + ").txt")),
              "Keep Both by contents, a moved file identical to the one there: the original goes to the trash, "
              "nothing is added");
        QDir(join(TRASH_DIR(), "files")).removeRecursively();
        makedirs(join(TRASH_DIR(), "files"), true);
        QDir(join(TRASH_DIR(), "info")).removeRecursively();
        makedirs(join(TRASH_DIR(), "info"), true);
    }
    make(P("C/only-c.txt"), "c");
    check(run_ops(w, {{"copy", P("A"), P("C"), true}}), "a replace finishes");
    check(!lexists(P("C/only-c.txt")) && exists(P("C/only-a.txt")), "replace: the old folder's contents are gone");

    // ---- delete
    make(P("ro/inner/f.txt"));
    ::chmod(enc(P("ro/inner")).constData(), 0500);
    check(run_ops(w, {{"delete", P("ro"), QString()}}), "a delete finishes");
    check(!lexists(P("ro")), "delete: removes read-only folders you own");
    util::symlink(P("tree"), P("link-to-tree"));
    check(run_ops(w, {{"delete", P("link-to-tree"), QString()}}) && !lexists(P("link-to-tree")) && exists(P("tree/sub/g.txt")),
          "delete: a link to a folder removes the link, not the folder");

    // ---- cancel
    const int BIG = 6 * 1024 * 1024;   // more than one 4 MB chunk, so a file can be cancelled half-way
    const qint64 LONG = qint64(48) << 20;   // the cancel test's files (sparse): long enough to be cut off part-way
    for (int i = 0; i < 24; ++i) {
        QString f = P(QString("big/f%1.bin").arg(i, 2, 10, QChar('0')));
        make(f, QByteArray(1, char('a' + i)));
        ::truncate(enc(f).constData(), LONG);
    }
    bool finished = false;
    Task *t = fileops::start_ops(w, {{"copy", P("big"), P("big2")}}, "Test", [&finished]() { finished = true; });
    QPointer<Task> tp(t);
    // on the copying thread itself, at its first report on a file (reports come at most every 80 ms): a cancel in the
    // middle of copying, never before it starts or after it's done
    auto cut = std::make_shared<std::atomic<bool>>(false);
    QObject::connect(t, &Task::progress, t, [t, cut](double, const QString &text) {
        if (text.endsWith(".bin") && !cut->exchange(true))
            t->cancel();
    }, Qt::DirectConnection);
    check(wait_for([&]() { return !tp; }, 20000), "a cancelled copy stops");
    QStringList copied = isdir(P("big2")) ? listdir(P("big2")) : QStringList();   // hidden part files too
    bool whole = true;
    for (const QString &n : listdir(HOME()))   // the folder being built beside it, under a hidden part name
        whole = whole && !n.startsWith(".kes-");
    for (const QString &f : copied)
        whole = whole && getsize(join(P("big2"), f)) == LONG;
    check(*cut && copied.size() < 24, QString("cancel: stops part-way (%1 of 24 copied)").arg(copied.size()));
    check(*cut && whole, "cancel: no half-copied file is left behind");
    QDir(P("big2")).removeRecursively();

    // -- a folder copied to a new name is made under that name at once, and each file appears in it as soon as it's
    // complete (an SD card's photos show up one by one), never in a hidden folder until the whole copy is done
    {
        ::chmod(enc(P("big")).constData(), 0750);   // not the 0700 a folder is made with
        auto seen = std::make_shared<std::atomic<int>>(0);   // 1: a finished file in big3 while the copy still ran
        auto beside = std::make_shared<std::atomic<bool>>(false);   // a hidden part beside big3 at some point
        Task *ft = fileops::start_ops(w, {{"copy", P("big"), P("big3")}}, "Test", []() {}, "Copy");
        QPointer<Task> ftp(ft);
        QObject::connect(ft, &Task::progress, ft, [ft, seen, beside](double, const QString &text) {
            if (!text.endsWith(".bin") || *seen)
                return;
            for (const QString &n : listdir(HOME()))
                if (n.startsWith(".kes-"))
                    *beside = true;
            if (!isdir(P("big3")))
                return;
            for (const QString &n : listdir(P("big3")))
                if (!n.startsWith(".") && getsize(join(P("big3"), n)) == qint64(48) << 20) {
                    *seen = 1;
                    ft->cancel();   // and then a cancel part-way
                    return;
                }
        }, Qt::DirectConnection);
        wait_for([&]() { return !ftp; }, 20000);
        check(*seen == 1 && !*beside,
              "a folder being copied to a new name has its own name from the start, and a finished file shows up in "
              "it while the copy still runs");
        QStringList got = isdir(P("big3")) ? listdir(P("big3")) : QStringList();
        bool all_whole = !got.isEmpty();
        for (const QString &n : got)
            all_whole = all_whole && !n.startsWith(".") && getsize(join(P("big3"), n)) == LONG;
        struct stat fst;
        check(all_whole && got.size() < 24 && ::stat(enc(P("big3")).constData(), &fst) == 0 && (fst.st_mode & 07777) == 0750,
              QString("cancelled part-way, the files finished so far stay, whole (%1 of 24), with no part file, and the "
                      "folder has the original's permissions").arg(got.size()));
        check(undo::label() == "Copy" && undo_and_wait(w, []() { return !lexists(P("big3")); }),
              "a folder copy cancelled part-way can be undone (what was copied goes to the trash)");
        QDir(join(TRASH_DIR(), "files")).removeRecursively();
        makedirs(join(TRASH_DIR(), "files"), true);
        QDir(join(TRASH_DIR(), "info")).removeRecursively();
        makedirs(join(TRASH_DIR(), "info"), true);
        ::chmod(enc(P("big")).constData(), 0755);
    }

    // -- how a file is copied (Preferences → Files → Copying): a clone where the drive can share data between files,
    // else the kernel's copy_file_range, else (or with the setting off) Kestrel's own read/write loop. Each one
    // failing part-way keeps the file it would have replaced and leaves no part file
    {
        makedirs(P("how"), true);
        QByteArray data(6 * 1024 * 1024, 'k');   // more than one 4 MB piece
        data[5 * 1024 * 1024] = 'Z';
        make(P("how/src.bin"), data);
        auto leftovers = []() {
            QStringList out;
            for (const QString &n : listdir(P("how")))
                if (n.startsWith(".kes-"))
                    out << n;
            return out;
        };
        auto copy_log = []() {
            const QList<FinishedTask> &f = TaskBoard::instance()->finished;
            return f.isEmpty() ? QString() : f.last().log;
        };
        auto copied_whole = [&](const QString &how) {
            ::unlink(enc(P("how/out.bin")).constData());
            bool ok = run_ops(w, {{"copy", P("how/src.bin"), P("how/out.bin")}});
            return ok && read_file(P("how/out.bin")) == data && copy_log().contains(how) && leftovers().isEmpty();
        };
        auto fails_part_way = [&](const std::function<void()> &arm, const std::function<void()> &disarm) {
            make(P("how/keep.txt"), "precious");
            arm();
            run_ops(w, {{"copy", P("how/src.bin"), P("how/keep.txt"), true}});
            disarm();
            return text_of(P("how/keep.txt")) == "precious" && leftovers().isEmpty();
        };
        struct rlimit old_lim;
        ::getrlimit(RLIMIT_FSIZE, &old_lim);
        sighandler_t old_handler = nullptr;
        auto limit = [&]() {   // writes past 1 MB fail (EFBIG)
            struct rlimit lim = old_lim;
            lim.rlim_cur = 1 << 20;
            old_handler = ::signal(SIGXFSZ, SIG_IGN);
            ::setrlimit(RLIMIT_FSIZE, &lim);
        };
        auto unlimit = [&]() {
            ::setrlimit(RLIMIT_FSIZE, &old_lim);
            ::signal(SIGXFSZ, old_handler);
        };

        // Kestrel's loop: the setting off
        prefs::set("copy_kernel", false);
        check(copied_whole("1 file read and written by Kestrel"),
              "with the system's copy off, Kestrel reads and writes the file itself, and the copy is whole");
        check(fails_part_way(limit, unlimit),
              "...that copy failing part-way (a write error) keeps the file it would have replaced, with no part file");

        // copy_file_range: the setting on (the default), no clone
        prefs::set("copy_kernel", true);
        qputenv("KESTREL_TEST_NO_CLONE", "1");
        check(copied_whole("1 file copied by the system"),
              "with it on, where the drive can't clone, the system copies the file (copy_file_range), whole");
        check(fails_part_way(limit, unlimit),
              "...that copy failing part-way (a write error) keeps the file it would have replaced, with no part file");
        check(fails_part_way([]() { qputenv("KESTREL_TEST_COPY_FAIL_AT", QByteArray::number(4 * 1024 * 1024)); },
                             []() { qunsetenv("KESTREL_TEST_COPY_FAIL_AT"); }),
              "...and failing after its first piece (a read error) does too");
        {
            make(P("how/keep.txt"), "precious");
            make(P("how/long.bin"), "long");
            ::truncate(enc(P("how/long.bin")).constData(), qint64(1) << 30);   // 1 GB (sparse): reports come part-way
            Task *ct = fileops::start_ops(w, {{"copy", P("how/long.bin"), P("how/keep.txt"), true}}, "Test");
            QObject::connect(ct, &Task::progress, ct, [ct](double, const QString &text) {
                if (text.endsWith("long.bin"))   // part-way, on the copying thread
                    ct->cancel();
            }, Qt::DirectConnection);
            QPointer<Task> ctp(ct);
            wait_for([&]() { return !ctp; }, 20000);
            check(text_of(P("how/keep.txt")) == "precious" && leftovers().isEmpty(),
                  "...and cancelled between its pieces, it keeps the file it would have replaced");
            ::unlink(enc(P("how/long.bin")).constData());
        }
        qunsetenv("KESTREL_TEST_NO_CLONE");

        // a clone, where this drive can make one (Btrfs, XFS, ZFS 2.2+; not the ext4 or overlay of most test runs)
        bool can_clone = false;
        {
            make(P("how/probe-a"), "probe");
            int a = ::open(enc(P("how/probe-a")).constData(), O_RDONLY | O_CLOEXEC);
            int b = ::open(enc(P("how/probe-b")).constData(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
            can_clone = a >= 0 && b >= 0 && ::ioctl(b, FICLONE, a) == 0;
            ::close(a);
            ::close(b);
            ::unlink(enc(P("how/probe-a")).constData());
            ::unlink(enc(P("how/probe-b")).constData());
        }
        if (can_clone) {
            check(copied_whole("1 file cloned"), "on a drive that can, a copy on the same drive is a clone, whole");
            check(fails_part_way([]() { qputenv("KESTREL_TEST_COPY_FAIL_AT", "0"); },
                                 []() { qunsetenv("KESTREL_TEST_COPY_FAIL_AT"); }),
                  "...a clone followed by an error keeps the file it would have replaced, with no part file");
        } else {
            skip("copying by a clone (this drive can't share data between files: Btrfs, XFS or ZFS 2.2+ can)");
        }
    }

    // -- extended attributes and ACLs (Preferences → Files → Copying, off by default)
    {
        makedirs(P("xa/dir"), true);
        make(P("xa/f.txt"), "attrs");
        make(P("xa/dir/in.txt"), "inside");
        auto xattr_of = [](const QString &path, const char *name) {
            char buf[512];
            ssize_t n = ::getxattr(enc(path).constData(), name, buf, sizeof buf);
            return n < 0 ? QByteArray() : QByteArray(buf, n);
        };
        auto last_log = []() {
            const QList<FinishedTask> &f = TaskBoard::instance()->finished;
            return f.isEmpty() ? QString() : f.last().log;
        };
        QByteArray url = "https://example.com/f.txt";
        bool can = ::setxattr(enc(P("xa/f.txt")).constData(), "user.xdg.origin.url", url.constData(), size_t(url.size()), 0) == 0 &&
                   ::setxattr(enc(P("xa/dir")).constData(), "user.xdg.tags", "red", 3, 0) == 0;
        if (can) {
            bool off_ok = run_ops(w, {{"copy", P("xa/f.txt"), P("xa/off.txt")}});
            prefs::set("copy_xattrs", true);
            bool on_ok = run_ops(w, {{"copy", P("xa/f.txt"), P("xa/on.txt")}, {"copy", P("xa/dir"), P("xa/dir2")}});
            check(off_ok && xattr_of(P("xa/off.txt"), "user.xdg.origin.url").isEmpty() && on_ok &&
                      xattr_of(P("xa/on.txt"), "user.xdg.origin.url") == url && xattr_of(P("xa/dir2"), "user.xdg.tags") == "red" &&
                      text_of(P("xa/on.txt")) == "attrs" && exists(P("xa/dir2/in.txt")),
                  "a copy keeps no extended attributes by default; with Keep extended attributes on, a file's (where it "
                  "was downloaded from) and a folder's (its tags) are copied");
            // an ACL, where the file system and setfacl allow one
            make(P("xa/acl.txt"), "acl");
            if (which("setfacl") && proc::run({"setfacl", "-m", "u:nobody:r", P("xa/acl.txt")}).rc == 0) {
                bool acl_ok = run_ops(w, {{"copy", P("xa/acl.txt"), P("xa/acl2.txt")}});
                check(acl_ok && !xattr_of(P("xa/acl2.txt"), "system.posix_acl_access").isEmpty() &&
                          xattr_of(P("xa/acl2.txt"), "system.posix_acl_access") == xattr_of(P("xa/acl.txt"), "system.posix_acl_access"),
                      "...and a file's ACL arrives too");
            } else {
                skip("copying an ACL (needs setfacl, and a file system with ACLs)");
            }
            // a destination that can't hold them: the copy goes on, and the log says once which were left out
            qputenv("KESTREL_TEST_XATTRS_UNSUPPORTED", "1");
            bool fat_ok = run_ops(w, {{"copy", P("xa/f.txt"), P("xa/fat.txt")}, {"copy", P("xa/dir"), P("xa/fat-dir")}});
            qunsetenv("KESTREL_TEST_XATTRS_UNSUPPORTED");
            QString log = last_log();
            check(fat_ok && text_of(P("xa/fat.txt")) == "attrs" && exists(P("xa/fat-dir/in.txt")) &&
                      log.count("Extended attributes left out") == 1 && log.contains("on 2 items") &&
                      log.contains("user.xdg.origin.url") && log.contains("user.xdg.tags"),
                  "...where the destination can't hold them, the copy is made all the same, and its log names what was "
                  "left out, once for the job (" + log.section('\n', -3) + ")");
            prefs::set("copy_xattrs", false);
        } else {
            skip("copying extended attributes (this file system takes no user.* attributes)");
        }
    }

    // -- Verify copies (off by default; per job in the Jobs window): read back and compared with the original
    {
        makedirs(P("vf"), true);
        QByteArray data(6 * 1024 * 1024, 'v');   // more than one 4 MB piece
        data[5 * 1024 * 1024] = 'W';
        make(P("vf/src.bin"), data);
        auto last_log = []() {
            const QList<FinishedTask> &f = TaskBoard::instance()->finished;
            return f.isEmpty() ? QString() : f.last().log;
        };
        Task *t0 = nullptr;
        bool plain = run_ops(w, {{"copy", P("vf/src.bin"), P("vf/plain.bin")}}, QString(), &t0);
        QString plain_log = last_log();
        prefs::set("copy_verify", true);
        prefs::set("copy_kernel", false);
        bool a = run_ops(w, {{"copy", P("vf/src.bin"), P("vf/a.bin")}});
        QString log_a = last_log();
        prefs::set("copy_kernel", true);
        qputenv("KESTREL_TEST_NO_CLONE", "1");
        bool b = run_ops(w, {{"copy", P("vf/src.bin"), P("vf/b.bin")}});
        QString log_b = last_log();
        qunsetenv("KESTREL_TEST_NO_CLONE");
        check(plain && !plain_log.contains("Verified") && a && b && read_file(P("vf/a.bin")) == data &&
                  read_file(P("vf/b.bin")) == data && log_a.contains("Verified 1 copied file") &&
                  log_a.contains("matches its original") && log_b.contains("matches its original"),
              "Verify copies: off by default; on, a copy is read back and matches its original, hashed while Kestrel "
              "copied it, or read again where the system copied it (" + log_a.section('\n', -2, -2) + ")");
        qputenv("KESTREL_TEST_CORRUPT_COPY", "c.bin");
        boxes.clear();
        bool c = run_ops(w, {{"copy", P("vf/src.bin"), P("vf/c.bin")}});
        qunsetenv("KESTREL_TEST_CORRUPT_COPY");
        QString log_c = last_log();
        wait_for([]() { return boxes.join("\n").contains("doesn't match the original"); });   // (closed by a timer)
        check(c && exists(P("vf/c.bin")) && read_file(P("vf/c.bin")) != data && log_c.contains("doesn't match its original") &&
                  log_c.contains("Verified 1 copied file") && log_c.contains("(listed above)") && boxes.join("\n").contains("doesn't match the original") &&
                  read_file(P("vf/src.bin")) == data,
              "...a copy that reads back different (a byte changed on the drive) is named in the job's log and its "
              "failures, and kept as it is (" + boxes.join(" ").left(160) + ")");
        prefs::set("copy_verify", false);
    }

    // -- replacing a file: the old one stays until the new one is complete (a cancel or an error keeps it); a symlink
    // in the way is replaced, not written through; another hard link of the old file keeps its contents
    {
        makedirs(P("rep"), true);
        auto leftovers = []() {   // temporary files left in rep/
            QStringList out;
            for (const QString &n : listdir(P("rep")))
                if (n.startsWith(".kes-"))
                    out << n;
            return out;
        };
        make(P("rep/new.bin"), "new");
        ::truncate(enc(P("rep/new.bin")).constData(), qint64(1) << 30);   // 1 GB (sparse): long enough to cancel
        make(P("rep/report.txt"), "precious");
        Task *rt = nullptr;
        bool rep_done = false;
        rt = fileops::start_ops(w, {{"copy", P("rep/new.bin"), P("rep/report.txt"), true}}, "Test",
                                [&rep_done]() { rep_done = true; });
        // on the copying thread itself, as soon as the copy reports progress on this file: a cancel half-way through
        QObject::connect(rt, &Task::progress, rt, [rt](double, const QString &text) {
            if (text.endsWith("new.bin"))
                rt->cancel();
        }, Qt::DirectConnection);
        QPointer<Task> rtp(rt);
        wait_for([&]() { return !rtp; }, 20000);
        check(text_of(P("rep/report.txt")) == "precious" && leftovers().isEmpty(),
              "replacing a file and cancelling part-way keeps the original, and leaves no temporary file");

        make(P("rep/big.bin"), QByteArray(BIG, 'b'));
        make(P("rep/keep.txt"), "precious");
        struct rlimit old_lim;
        ::getrlimit(RLIMIT_FSIZE, &old_lim);
        struct rlimit lim = old_lim;
        lim.rlim_cur = 1 << 20;   // writes past 1 MB fail (EFBIG)
        auto old_handler = ::signal(SIGXFSZ, SIG_IGN);
        ::setrlimit(RLIMIT_FSIZE, &lim);
        run_ops(w, {{"copy", P("rep/big.bin"), P("rep/keep.txt"), true}});
        ::setrlimit(RLIMIT_FSIZE, &old_lim);
        ::signal(SIGXFSZ, old_handler);
        check(text_of(P("rep/keep.txt")) == "precious" && leftovers().isEmpty(),
              "a copy that fails part-way (a write error) keeps the file it would have replaced, and leaves nothing "
              "half-written");

        make(P("rep/outside.txt"), "outside");
        ::symlink(enc(P("rep/outside.txt")).constData(), enc(P("rep/to-outside")).constData());
        make(P("rep/linked.txt"), "old");
        ::link(enc(P("rep/linked.txt")).constData(), enc(P("rep/other-link.txt")).constData());
        make(P("rep/small.txt"), "new");
        run_ops(w, {{"copy", P("rep/small.txt"), P("rep/to-outside"), true}, {"copy", P("rep/small.txt"), P("rep/linked.txt"), true}});
        check(!islink(P("rep/to-outside")) && text_of(P("rep/to-outside")) == "new" &&
                  text_of(P("rep/outside.txt")) == "outside" && text_of(P("rep/linked.txt")) == "new" &&
                  text_of(P("rep/other-link.txt")) == "old" && leftovers().isEmpty(),
              "replacing a symlink replaces the link, not its target; another hard link of a replaced file keeps its "
              "contents");
        // folders: the new one is built beside the old one and swapped in whole
        make(P("rep/newdir/a.txt"), "a");
        make(P("rep/newdir/huge"), "x");
        ::truncate(enc(P("rep/newdir/huge")).constData(), qint64(1) << 30);
        make(P("rep/olddir/keep.txt"), "keep");
        auto old_intact = []() { return listdir(P("rep/olddir")) == QStringList{"keep.txt"} &&
                                        text_of(P("rep/olddir/keep.txt")) == "keep"; };
        Task *dt = fileops::start_ops(w, {{"copy", P("rep/newdir"), P("rep/olddir"), true}}, "Test", []() {});
        QObject::connect(dt, &Task::progress, dt, [dt](double, const QString &text) {
            if (text.endsWith("huge"))
                dt->cancel();
        }, Qt::DirectConnection);
        QPointer<Task> dtp(dt);
        wait_for([&]() { return !dtp; }, 20000);
        check(old_intact() && leftovers().isEmpty(),
              "replacing a folder and cancelling part-way keeps the old folder as it was, and leaves no half-made copy");
        ::truncate(enc(P("rep/newdir/huge")).constData(), BIG);
        ::getrlimit(RLIMIT_FSIZE, &old_lim);
        lim = old_lim;
        lim.rlim_cur = 1 << 20;
        old_handler = ::signal(SIGXFSZ, SIG_IGN);
        ::setrlimit(RLIMIT_FSIZE, &lim);
        run_ops(w, {{"copy", P("rep/newdir"), P("rep/olddir"), true}});
        ::setrlimit(RLIMIT_FSIZE, &old_lim);
        ::signal(SIGXFSZ, old_handler);
        check(old_intact() && leftovers().isEmpty(),
              "a folder copy that fails part-way (a write error) keeps the folder it would have replaced");
        // to a new name: the files finished before the error stay, whole, and the one that failed isn't there. (First
        // the error above is collected, so it can't turn up among a later check's messages.)
        wait_for([]() { return boxes.join(" ").contains("olddir/huge") && !shown_window<QMessageBox>(); }, 5000);
        make(P("rep/newdir/a.txt"), "a");
        ::getrlimit(RLIMIT_FSIZE, &old_lim);
        lim = old_lim;
        lim.rlim_cur = 1 << 20;
        old_handler = ::signal(SIGXFSZ, SIG_IGN);
        ::setrlimit(RLIMIT_FSIZE, &lim);
        boxes.clear();
        run_ops(w, {{"copy", P("rep/newdir"), P("rep/fresh")}});
        ::setrlimit(RLIMIT_FSIZE, &old_lim);
        ::signal(SIGXFSZ, old_handler);
        QStringList in_fresh = isdir(P("rep/fresh")) ? listdir(P("rep/fresh")) : QStringList{"(no folder)"};
        bool fresh_ok = !in_fresh.contains("huge") && leftovers().isEmpty();
        for (const QString &n : in_fresh)
            fresh_ok = fresh_ok && !n.startsWith(".") && n != "(no folder)";
        if (in_fresh.contains("a.txt"))
            fresh_ok = fresh_ok && text_of(P("rep/fresh/a.txt")) == "a";
        check(fresh_ok && wait_for([]() { return !boxes.isEmpty() && boxes.last().contains("fresh/huge"); }, 5000),
              "a folder copy to a new name that fails part-way keeps the files finished before it, whole, leaves no "
              "part file, and reports the error (" + in_fresh.join(", ") + ")");
        QDir(P("rep/fresh")).removeRecursively();
        // a merge that keeps both and fails part-way (a write error): everything that was there is kept as it was, and
        // only whole files were added (the one that failed isn't there, under any name, nor its part file)
        make(P("rep/mg_src/both.txt"), "incoming");
        make(P("rep/mg_src/big.bin"), QByteArray(BIG, 'b'));
        make(P("rep/mg_dst/both.txt"), "precious");
        make(P("rep/mg_dst/big.bin"), "old big");
        ::getrlimit(RLIMIT_FSIZE, &old_lim);
        lim = old_lim;
        lim.rlim_cur = 1 << 20;
        old_handler = ::signal(SIGXFSZ, SIG_IGN);
        ::setrlimit(RLIMIT_FSIZE, &lim);
        boxes.clear();
        run_ops(w, {{"merge_copy", P("rep/mg_src"), P("rep/mg_dst"), true}});
        ::setrlimit(RLIMIT_FSIZE, &old_lim);
        ::signal(SIGXFSZ, old_handler);
        QStringList in_mg = listdir(P("rep/mg_dst"));
        bool mg_ok = text_of(P("rep/mg_dst/both.txt")) == "precious" && text_of(P("rep/mg_dst/big.bin")) == "old big" &&
                     !lexists(P("rep/mg_dst/big-(1).bin")) &&
                     (!lexists(P("rep/mg_dst/both-(1).txt")) || text_of(P("rep/mg_dst/both-(1).txt")) == "incoming");
        for (const QString &n : in_mg)
            mg_ok = mg_ok && !n.startsWith(".");
        check(mg_ok && wait_for([]() { return !boxes.isEmpty() && boxes.last().contains("big"); }, 5000),
              "a merge that fails part-way (a write error) keeps every file that was there, adds only whole files, "
              "leaves no part file, and reports the error (" + in_mg.join(", ") + ")");
        QDir(P("rep/mg_src")).removeRecursively();
        QDir(P("rep/mg_dst")).removeRecursively();
        ::truncate(enc(P("rep/newdir/huge")).constData(), 10);
        make(P("rep/mvsrc/moved.txt"), "moved");
        make(P("rep/mvdst/old.txt"), "old");
        bool replaced = run_ops(w, {{"copy", P("rep/newdir"), P("rep/olddir"), true}, {"move", P("rep/mvsrc"), P("rep/mvdst"), true}});
        check(replaced && listdir(P("rep/olddir")).size() == 2 && lexists(P("rep/olddir/huge")) &&
                  !lexists(P("rep/olddir/keep.txt")) && !lexists(P("rep/mvsrc")) &&
                  listdir(P("rep/mvdst")) == QStringList{"moved.txt"} && leftovers().isEmpty(),
              "copying or moving a folder onto another replaces it whole: the old contents are gone, nothing is left "
              "behind");
        QDir(P("rep")).removeRecursively();
        boxes.clear();
    }

    // -- a destination that was free when the job was planned and that another program creates while it runs (or
    // before it starts) is kept: the copy or move isn't put in its place, and the conflict is reported. Only Replace
    // replaces.
    {
        makedirs(P("race"), true);
        auto leftovers = []() {
            QStringList out;
            for (const QString &n : listdir(P("race")))
                if (n.startsWith(".kes-"))
                    out << n;
            return out;
        };
        make(P("race/big.bin"), "b");
        ::truncate(enc(P("race/big.bin")).constData(), qint64(32) << 20);   // sparse: several chunks, so one to pause at
        make(P("race/dir/inner.bin"), "i");
        ::truncate(enc(P("race/dir/inner.bin")).constData(), qint64(32) << 20);
        // part-way through the copy (its hidden part beside the destination, its final rename still to come), the job
        // holds itself at its next piece (KESTREL_TEST_COPY_HOLD_AT, as Pause does) and "another program" saves the
        // destination; then it goes on. Held by the copy itself, not caught by watching for its part: a fast disk can
        // copy the file between two looks, and a slow one can still be inside a piece after any fixed wait.
        auto run_racing = [&](const fileops::Job &job, const std::function<void()> &intrude) {
            boxes.clear();
            qputenv("KESTREL_TEST_NO_CLONE", "1");   // (a clone is one call: nothing part-way to step into)
            qputenv("KESTREL_TEST_COPY_HOLD_AT", QByteArray::number(4 << 20));
            Task *t = fileops::start_ops(w, {job}, "Test", []() {});
            QPointer<Task> tp(t);   // not deleted before events are processed
            bool stepped = wait_for([&]() { return !tp || tp->paused(); }) && tp && !leftovers().isEmpty();
            if (stepped)
                intrude();
            qunsetenv("KESTREL_TEST_COPY_HOLD_AT");
            qunsetenv("KESTREL_TEST_NO_CLONE");
            if (tp)
                tp->set_paused(false);
            wait_for([&]() { return !tp; }, 60000);
            wait_for([]() { return !boxes.isEmpty(); });
            return stepped;
        };
        // what went wrong, for the check's text
        auto race_state = [&](bool stepped) {
            return QString("stepped in: %1; new.bin: %2; part files: %3; message: %4")
                .arg(QString(stepped ? "yes" : "no"), text_of(P("race/new.bin")).left(20),
                     leftovers().join(", "), boxes.isEmpty() ? QString("none") : boxes.last().left(120));
        };
        bool stepped = run_racing({"copy", P("race/big.bin"), P("race/new.bin")},
                                  []() { write_text(P("race/new.bin"), "theirs"); });
        bool kept = stepped && text_of(P("race/new.bin")) == "theirs" && leftovers().isEmpty() && !boxes.isEmpty() &&
                    boxes.last().contains("appeared");
        check(kept, "a file another program saves under the new name while a copy runs is kept, and the conflict is "
                    "reported" + (kept ? QString() : " (" + race_state(stepped) + ")"));
        // a folder copy claims its new name by making the folder there (never replacing): one another program made
        // under that name after the copy was planned is kept
        make(P("race/newdir/theirs.txt"), "t");
        boxes.clear();
        run_ops(w, {{"copy", P("race/dir"), P("race/newdir")}});
        wait_for([]() { return !boxes.isEmpty(); }, 3000);
        check(listdir(P("race/newdir")) == QStringList{"theirs.txt"} && leftovers().isEmpty() && !boxes.isEmpty() &&
                  boxes.last().contains("appeared"),
              "...and so is a folder made under the new name after a folder copy was planned");

        // a file system without RENAME_NOREPLACE or hard links (an LTFS tape: link() fails with EPERM, which isn't a
        // permission problem): a copy still claims its new name, by checking it's free and renaming. It used to fail as
        // "permission denied" (also as administrator)
        qputenv("KESTREL_TEST_NO_LINK", "1");
        boxes.clear();
        write_text(P("race/small.txt"), "small");
        bool copied = run_ops(w, {{"copy", P("race/small.txt"), P("race/nolink.txt")}}) &&
                      text_of(P("race/nolink.txt")) == "small" && leftovers().isEmpty();
        spin(300);
        check(copied && boxes.isEmpty(), "on a file system without hard links or RENAME_NOREPLACE (as LTFS), a copy to a "
                                         "new name works, with no error and no part file left");
        ::unlink(enc(P("race/new.bin")).constData());
        stepped = run_racing({"copy", P("race/big.bin"), P("race/new.bin")},
                             []() { write_text(P("race/new.bin"), "theirs"); });
        kept = stepped && text_of(P("race/new.bin")) == "theirs" && leftovers().isEmpty() && !boxes.isEmpty() &&
               boxes.last().contains("appeared");
        check(kept, "...and a file another program saves under the name meanwhile is still kept, and reported" +
                        (kept ? QString() : " (" + race_state(stepped) + ")"));
        QString part = P("race/" + part_name());
        write_text(part, "p");
        bool taken = false;
        try {
            put_new(part, P("race/nolink.txt"));
        } catch (const OSError &e) {
            taken = e.code == EEXIST;
        }
        put_new(part, P("race/put-new.txt"));
        check(taken && text_of(P("race/nolink.txt")) == "small" && text_of(P("race/put-new.txt")) == "p",
              "...and put_new (renames, archives) refuses a taken name and claims a free one there too");
        qunsetenv("KESTREL_TEST_NO_LINK");
        make(P("race/taken.txt"), "mine");
        make(P("race/small.txt"), "small");
        boxes.clear();
        bool ran = run_ops(w, {{"copy", P("race/small.txt"), P("race/taken.txt")}, {"move", P("race/small.txt"), P("race/taken.txt")}});
        wait_for([]() { return !boxes.isEmpty(); }, 3000);   // the message comes up beside it, not blocking
        check(ran && text_of(P("race/taken.txt")) == "mine" && text_of(P("race/small.txt")) == "small" &&
                  !boxes.isEmpty() && boxes.last().contains("appeared"),
              "a copy or move to a name that's taken by the time it starts (not chosen as Replace) replaces nothing");
        QDir(P("race")).removeRecursively();
        boxes.clear();
    }

    // ---- trash
    make(P("t/gone.txt"), "trash me");
    util::trash(P("t/gone.txt"));
    QString trashed = join(TRASH_DIR(), "files/gone.txt");
    check(!lexists(P("t/gone.txt")) && exists(trashed), "trash: the file moves to the trash");
    check(trash_original_path(trashed) == P("t/gone.txt"), "trash: its original place is recorded");
    undo::record_paths("trash", "Move to Trash", {P("t/gone.txt")});
    check(undo_and_wait(w, [&]() { return exists(P("t/gone.txt")); }) && !exists(trashed),
          "undo Move to Trash: puts it back");

    // ---- names that aren't valid UTF-8 (an old archive's Latin-1 or DOS names): kept byte for byte. Qt's own
    // decoding made them U+FFFD, so a folder holding one couldn't be deleted ("No such file or directory")
    {
        auto raw_make = [](const QByteArray &path) {
            int fd = ::open(path.constData(), O_CREAT | O_WRONLY | O_TRUNC, 0644);
            ::write(fd, "r", 1);
            ::close(fd);
        };
        auto raw_names = [](const QString &dir) {   // the folder's names as bytes, sorted
            QList<QByteArray> out;
            if (DIR *d = ::opendir(enc(dir).constData())) {
                while (struct dirent *e = ::readdir(d))
                    if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
                        out << QByteArray(e->d_name);
                ::closedir(d);
            }
            std::sort(out.begin(), out.end());
            return out;
        };
        // a Latin-1 byte, a lone continuation byte, an encoded surrogate (invalid), valid UTF-8, and U+1F080, whose
        // UTF-16 low surrogate (U+DC80) is in the range kept for stray bytes: it must stay a character
        QList<QByteArray> samples = {"a\xb3" "b", "\xff", "x\xed\xb2\x80y", "caf\xc3\xa9", "\xf0\x9f\x82\x80", "\xb3\xf0\x9f\x82\x80"};
        bool round = true;
        for (const QByteArray &s : samples)
            round = round && enc(dec(s.constData())) == s;
        check(round && dec("caf\xc3\xa9") == QString::fromUtf8("caf\xc3\xa9") &&
                  dec("\xf0\x9f\x82\x80") == QString::fromUtf8("\xf0\x9f\x82\x80"),
              "a name's bytes survive dec() and enc() whether or not they're valid UTF-8; valid ones decode as UTF-8");

        QString bbs = P("bbs");
        makedirs(join(bbs, "sub"), true);
        raw_make(enc(bbs) + "/3261.ufo:\xb3SUBJECT");
        raw_make(enc(bbs) + "/sub/caf\xe9.txt");
        make(join(bbs, "plain.txt"));
        QList<QByteArray> before = raw_names(bbs), before_sub = raw_names(join(bbs, "sub"));
        check(run_ops(w, {{"copy", bbs, P("bbs-copy")}}) && boxes.isEmpty() && raw_names(P("bbs-copy")) == before &&
                  raw_names(P("bbs-copy/sub")) == before_sub,
              "a folder holding names that aren't UTF-8 is copied with those names byte for byte");
        check(run_ops(w, {{"delete", P("bbs-copy"), QString()}}) && boxes.isEmpty() && !lexists(P("bbs-copy")),
              "...and deleted whole");

        // a name as Qt lists it (QFileSystemModel: U+FFFD for the stray byte) still reaches the file, when only one
        // entry of its folder reads that way; with two, neither is guessed
        QString lossy = QFile::decodeName(enc(bbs) + "/3261.ufo:\xb3SUBJECT");
        raw_make(enc(bbs) + "/twin\xb3");
        raw_make(enc(bbs) + "/twin\xb4");
        QString twin = QFile::decodeName(enc(bbs) + "/twin\xb3");
        check(lossy.contains(QChar(0xFFFD)) && lexists(lossy) && !lexists(twin),
              "a path with U+FFFD for a stray byte finds its file when exactly one name in the folder matches it");
        check(run_ops(w, {{"delete", lossy, QString()}}) && raw_names(bbs).size() == before.size() + 1 &&
                  !raw_names(bbs).contains("3261.ufo:\xb3SUBJECT"),
              "...so deleting it from a folder view deletes that file, and only it");
        boxes.clear();

        // the folder view lists by the names' bytes: a folder whose own name isn't UTF-8 opens and lists what's in it
        // (Qt's QFileSystemModel, used before, listed nothing there), and follows changes in it
        {
            QByteArray ob = enc(P("oddview")) + "/odd\xff dir";
            ::mkdir(enc(P("oddview")).constData(), 0755);
            ::mkdir(ob.constData(), 0755);
            raw_make(ob + "/plain.txt");
            raw_make(ob + "/caf\xe9.txt");
            ::mkdir((ob + "/sub\xb3").constData(), 0755);
            auto q = [](const QByteArray &b) { return dec(b.constData()); };
            Pane *p = w->pane();
            auto listed = [&]() {
                QStringList out;
                QAbstractItemModel *m = p->view()->model();
                QModelIndex root = p->view()->rootIndex();
                for (int r = 0; r < m->rowCount(root); ++r)
                    out << m->index(r, 0, root).data(PathRole).toString();
                return out;
            };
            auto shown_as = [&](const QString &path) {
                QAbstractItemModel *m = p->view()->model();
                QModelIndex root = p->view()->rootIndex();
                for (int r = 0; r < m->rowCount(root); ++r)
                    if (m->index(r, 0, root).data(PathRole).toString() == path)
                        return m->index(r, 0, root).data().toString();
                return QString();
            };
            p->set_path(q(ob));
            QStringList want{q(ob + "/sub\xb3"), q(ob + "/caf\xe9.txt"), q(ob + "/plain.txt")};
            bool got = wait_for([&]() { return listed() == want; });
            check(got && p->path == q(ob) && shown_as(q(ob + "/caf\xe9.txt")) == QString::fromUtf8("caf\xef\xbf\xbd.txt"),
                  "the folder view opens a folder whose name isn't UTF-8 and lists what's in it, each path byte for byte "
                  "(folders first; a stray byte shown as U+FFFD) (" + QStringList(listed()).join(" | ") + ")");
            raw_make(ob + "/new\xfe.txt");
            bool came = wait_for([&]() { return listed().contains(q(ob + "/new\xfe.txt")); });
            ::unlink((ob + "/plain.txt").constData());
            bool went = wait_for([&]() { return !listed().contains(q(ob + "/plain.txt")); });
            check(came && went, "...a file made in it shows up, one deleted goes");
            raw_make(ob + "/sub\xb3/inner\xfd");
            p->set_path(q(ob + "/sub\xb3"));
            check(wait_for([&]() { return listed() == QStringList{q(ob + "/sub\xb3/inner\xfd")}; }),
                  "...and its subfolder (also not UTF-8) opens too");
            p->set_path(P("oddview"));
            wait_for([&]() { return !listed().isEmpty(); });
            p->set_path(HOME());
        }

        // in the trash: Delete Permanently, from its question box
        auto delete_permanently = [&](const QStringList &paths, bool cancel) {
            closer.stop();
            boxes.clear();
            w->delete_paths(paths);
            QMessageBox *box = nullptr;
            wait_for([&]() { return (box = shown_window<QMessageBox>()) != nullptr; });
            bool clicked = false;
            for (QAbstractButton *b : box ? box->buttons() : QList<QAbstractButton *>())
                if (box->buttonRole(b) == QMessageBox::DestructiveRole) {
                    b->click();
                    clicked = true;
                }
            if (cancel)
                for (Task *t : TaskBoard::instance()->mine())
                    if (t->title == "Deleting")
                        t->cancel();
            closer.start(100);
            spin(300);
            wait_for([]() { return TaskBoard::instance()->mine().isEmpty(); }, 20000);
            spin(300);
            return clicked;
        };
        QString info_dir = join(TRASH_DIR(), "info");
        util::trash(bbs);
        QString tb = join(TRASH_DIR(), "files/bbs");
        check(delete_permanently({tb}, false) && !lexists(tb) && !lexists(join(info_dir, "bbs.trashinfo")) &&
                  boxes.isEmpty(),
              "Delete Permanently in the trash deletes a folder holding names that aren't UTF-8, and its record");

        QByteArray odd = enc(P("t")) + "/notes\xb3.txt";
        raw_make(odd);
        util::trash(dec(odd.constData()));
        QString todd = dec((enc(TRASH_DIR()) + "/files/notes\xb3.txt").constData());
        check(lexists(todd) && trash_original_path(todd) == dec(odd.constData()),
              "a trashed file whose name isn't UTF-8 knows its original place, byte for byte (Restore)");
        check(delete_permanently({todd}, false) && !lexists(todd) && raw_names(info_dir).isEmpty(),
              "...and Delete Permanently deletes it and its record");

        // a delete that doesn't finish keeps the record of what's left, so it can still be restored
        for (int i = 0; i < 3000; ++i)
            make(P(QString("many/f%1").arg(i)));
        util::trash(P("many"));
        QString tmany = join(TRASH_DIR(), "files/many");
        check(delete_permanently({tmany}, true) && lexists(tmany) && exists(join(info_dir, "many.trashinfo")) &&
                  trash_original_path(tmany) == P("many"),
              "a Delete Permanently in the trash that stops part-way keeps the record of the item left (Restore)");

        // an item with no record (left by such a failure before): Delete Permanently deleted it, then crashed on the
        // missing record (::unlink there was util::unlink, which throws)
        util::unlink(join(info_dir, "many.trashinfo"));
        check(delete_permanently({tmany}, false) && !lexists(tmany),
              "Delete Permanently on a trashed item that has no record deletes it (no crash)");

        // Empty Trash: each record goes after its item, as a job only when it's a stray (no item)
        make(P("t/e1.txt"));
        make(P("t/e2/in.txt"));
        util::trash(P("t/e1.txt"));
        util::trash(P("t/e2"));
        write_text(join(info_dir, "ghost.trashinfo"), "[Trash Info]\nPath=/nowhere/ghost\n");
        closer.stop();
        w->empty_trash();
        QMessageBox *ask_box = nullptr;
        wait_for([&]() { return (ask_box = shown_window<QMessageBox>()) != nullptr; });
        if (ask_box && ask_box->button(QMessageBox::Yes))
            ask_box->button(QMessageBox::Yes)->click();
        closer.start(100);
        bool emptied = wait_for([&]() {
            return raw_names(join(TRASH_DIR(), "files")).isEmpty() && raw_names(info_dir).isEmpty();
        }, 20000);
        spin(300);
        FinishedTask last;
        for (const FinishedTask &f : TaskBoard::instance()->finished)
            if (f.title == "Emptying trash")
                last = f;
        check(emptied && last.log.contains("ghost.trashinfo") && !last.log.contains("e1.txt.trashinfo") &&
                  !last.log.contains("e2.trashinfo"),
              "Empty Trash deletes every item and record; an item's record goes after it (kept if the item can't be "
              "deleted), a stray record as a job of its own");
        boxes.clear();
    }

    // ---- undo
    make(P("u/file.txt"), "u");
    check(run_ops(w, {{"move", P("u/file.txt"), P("dst/file.txt")}}, "Move"), "a move with undo finishes");
    check(undo::label() == "Move", "the Edit menu offers \"Undo Move\"");
    check(undo_and_wait(w, [&]() { return exists(P("u/file.txt")) && !lexists(P("dst/file.txt")); }), "undo Move");
    check(run_ops(w, {{"copy", P("u/file.txt"), P("u/file (copy).txt")}}, "Copy"), "a copy with undo finishes");
    check(undo_and_wait(w, [&]() { return !lexists(P("u/file (copy).txt")); }), "undo Copy: removes the copy");
    check(exists(join(TRASH_DIR(), "files/file (copy).txt")), "...by moving it to the trash, not deleting it");
    check(exists(P("u/file.txt")), "...and leaves the original");
    util::rename(P("u/file.txt"), P("u/renamed.txt"));
    undo::record("rename", "Rename", {qMakePair(P("u/file.txt"), P("u/renamed.txt"))});
    check(undo_and_wait(w, [&]() { return exists(P("u/file.txt")) && !lexists(P("u/renamed.txt")); }), "undo Rename");
    undo::record("move", "Move", {qMakePair(P("u/gone-elsewhere.txt"), P("u/missing.txt"))});
    boxes.clear();
    undo::undo(w);
    check(wait_for([]() { return !boxes.isEmpty(); }) && boxes.last().contains("no longer at"),
          "undo explains what it can't put back");

    // a copy that replaces a file can't be undone (the old file is gone, and undoing it as a new copy would put the
    // only one left in the trash): the status bar says so, Ctrl+Z only says so too (it doesn't undo the action before
    // it), and in a batch, only the other copies are undone
    undo::record("rename", "Earlier", {qMakePair(P("u/earlier-a"), P("u/earlier-b"))});
    make(P("u/rep.txt"), "new");
    make(P("u/rep-dst/rep.txt"), "old");
    check(run_ops(w, {{"copy", P("u/rep.txt"), P("u/rep-dst/rep.txt"), true}}, "Copy") &&
              text_of(P("u/rep-dst/rep.txt")) == "new" && undo::label() == "Replace (can't be undone)" &&
              w->statusBar()->currentMessage() == "Replace can't be undone: what was replaced is gone.",
          "a copy that replaced a file isn't offered for undo, and the status bar says it can't be undone");
    undo::undo(w);
    check(undo::label() == "Earlier" && text_of(P("u/rep-dst/rep.txt")) == "new" &&
              w->statusBar()->currentMessage() == "Can't undo that: what was replaced is gone.",
          "Ctrl+Z after a replace says it can't be undone, and leaves the action before it alone");
    make(P("u/fresh.txt"), "fresh");
    make(P("u/rep.txt"), "newer");
    check(run_ops(w, {{"copy", P("u/fresh.txt"), P("u/rep-dst/fresh.txt")}, {"copy", P("u/rep.txt"), P("u/rep-dst/rep.txt"), true}},
                  "Copy") &&
              undo_and_wait(w, [&]() { return !lexists(P("u/rep-dst/fresh.txt")); }) &&
              text_of(P("u/rep-dst/rep.txt")) == "newer",
          "undoing a batch of copies leaves the one that replaced a file where it is");

    // ---- the Link window (linkwin.h, links.h): links are listed first and made or changed only at OK, as one job,
    // undone as one step; a name taken or a link changed meanwhile is never overwritten
    {
        makedirs(P("lk/to/dir"), true);
        makedirs(P("lk/in"), true);
        make(P("lk/to/a.txt"), "a");
        make(P("lk/to/b.txt"), "b");
        LinkWindow *lw = LinkWindow::open(w, {P("lk/to/a.txt"), P("lk/to/b.txt")}, P("lk/in"));
        QPointer<LinkWindow> lwp(lw);
        // closed and deleted (Qt 6.4 doesn't carry out a deleteLater() in the nested loop spin() runs: done here)
        auto closed = [&lwp]() {
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            return !lwp;
        };
        auto ghost_names = [&]() {
            QStringList out;
            for (int i = 0; i < lw->ghosts->count(); ++i)
                out << lw->ghosts->item(i)->text();
            out.sort();
            return out;
        };
        bool picked = wait_for([&]() { return lw->picks().size() == 2; });
        bool previews = wait_for([&]() { return ghost_names() == QStringList({"a.txt", "b.txt"}); });
        check(is_free_window(lw) && picked && previews && lw->dest() == P("lk/in") && listdir(P("lk/in")).isEmpty(),
              "Link… opens a free window: the items picked on the left, the folder on the right, the links-to-be shown "
              "there and nothing made yet");
        check(lw->left->embedded && lw->right->embedded && !WINDOWS.contains(lw->left) && !WINDOWS.contains(lw->right),
              "its two browsers are the file chooser's, inside the window (not Kestrel windows of their own)");

        // a preview renamed in place, the kind chosen, then added to the list
        for (int i = 0; i < lw->ghosts->count(); ++i)
            if (lw->ghosts->item(i)->text() == "a.txt")
                lw->ghosts->item(i)->setText("renamed a");
        lw->kind->setCurrentIndex(lw->kind->findData("rel"));
        spin(100);
        lw->add_picks();
        QStringList names;
        for (const links::Link &l : lw->pending)
            names << l.name + "/" + l.kind;
        names.sort();
        check(names == QStringList({"b.txt/rel", "renamed a/rel"}) && lw->list->topLevelItemCount() == 2 &&
                  listdir(P("lk/in")).isEmpty(),
              "Add to List keeps them in the list with the name given in place and the kind chosen, still unmade (" +
                  names.join(", ") + ")");

        // a problem: the name taken in the folder meanwhile
        make(P("lk/in/b.txt"), "someone else's");
        lw->remove_selected();   // (nothing selected: the list is only checked again)
        QString problem;
        for (int i = 0; i < lw->list->topLevelItemCount(); ++i)
            if (lw->list->topLevelItem(i)->text(0) == "b.txt")
                problem = lw->list->topLevelItem(i)->text(5);
        boxes.clear();
        lw->commit();
        check(problem.contains("taken") && wait_for([]() { return !boxes.isEmpty(); }) &&
                  boxes.last().contains("can't be made") && text_of(P("lk/in/b.txt")) == "someone else's" &&
                  !lexists(P("lk/in/renamed a")),
              "a name taken in the folder shows in the list, and OK makes nothing until it's changed (" + problem + ")");

        // the one in the way removed from the list; OK shows the summary, and its OK makes the rest as one job
        for (int i = 0; i < lw->list->topLevelItemCount(); ++i)
            lw->list->topLevelItem(i)->setSelected(lw->list->topLevelItem(i)->text(0) == "b.txt");
        lw->remove_selected();
        closer.stop();
        lw->commit();
        QMessageBox *summary = nullptr;
        wait_for([&]() { return (summary = shown_window<QMessageBox>()) != nullptr; });
        QString said = summary ? summary->informativeText() : QString();
        bool none_yet = !lexists(P("lk/in/renamed a"));
        if (summary)
            summary->button(QMessageBox::Ok)->click();
        closer.start(100);
        check(summary && said.contains("1 new link") && said.contains(P("lk/in/renamed a")) && none_yet,
              "OK first shows what will be made (" + said.simplified() + ")");
        check(wait_for([&]() { return islink(P("lk/in/renamed a")) && closed(); }) &&
                  util::readlink(P("lk/in/renamed a")) == "../to/a.txt" && undo::label() == "Create Link",
              "...then makes it, with a relative path, closes the window, and offers Undo");
        bool parts = false;
        for (const QString &n : listdir(P("lk/in")))
            parts = parts || n.startsWith(".kes-");
        check(!parts, "no part names are left beside the links made");

        // Edit Link…: the link in the list, kind and name changed, both done in one step and undone in one
        lw = LinkWindow::open(w, {}, QString(), {P("lk/in/renamed a")});
        lwp = lw;
        bool listed = lw->pending.size() == 1 && lw->pending[0].is_edit() && lw->pending[0].kind == "rel" &&
                      lw->list->selectedItems().size() == 1;
        lw->kind->setCurrentIndex(lw->kind->findData("sym"));
        bool shown_there = wait_for([&]() { return lw->ghosts->count() == 1; });
        if (shown_there)
            lw->ghosts->item(0)->setText("final");
        spin(100);
        check(listed && shown_there && lw->pending[0].name == "final" && lw->pending[0].kind == "sym" &&
                  islink(P("lk/in/renamed a")) && !lexists(P("lk/in/final")),
              "Edit Link… lists the link to change it; the kind and name change in the list only");
        lw->run(lw->pending);
        check(wait_for([&]() { return islink(P("lk/in/final")) && closed(); }) && !lexists(P("lk/in/renamed a")) &&
                  util::readlink(P("lk/in/final")) == P("lk/to/a.txt") && undo::label() == "Change Links",
              "its OK changes it: renamed and pointing by the absolute path");
        check(undo_and_wait(w, [&]() { return islink(P("lk/in/renamed a")) && !lexists(P("lk/in/final")); }) &&
                  util::readlink(P("lk/in/renamed a")) == "../to/a.txt",
              "Undo puts the link back as it was (its name and what it held)");

        // the checks, and what a commit refuses
        links::Link hard;
        hard.name = "h";
        hard.folder = P("lk/in");
        hard.points_to = P("lk/to/dir");
        hard.kind = "hard";
        bool folder_refused = !links::check(hard, {hard}).isEmpty() && links::check(hard, {hard}).first().blocks;
        links::Link broken;
        broken.name = "br";
        broken.folder = P("lk/in");
        broken.points_to = P("lk/to/gone");
        QList<links::Problem> bp = links::check(broken, {broken});
        check(folder_refused && bp.size() == 1 && !bp[0].blocks,
              "a hard link to a folder is refused; a symbolic link to something that isn't there is only a warning");

        links::Link changed = links::from_existing(P("lk/in/renamed a"));
        changed.kind = "sym";
        util::rename(P("lk/in/renamed a"), P("lk/in/aside"));
        util::symlink("elsewhere", P("lk/in/renamed a"));   // another program changes it meanwhile
        links::UndoItems items;
        bool refused = false;
        try {
            links::commit(changed, &items);
        } catch (const Error &) {
            refused = true;
        }
        check(refused && items.isEmpty() && util::readlink(P("lk/in/renamed a")) == "elsewhere",
              "a link changed after it was listed is left as it is, not overwritten");

        links::Link fresh;
        fresh.name = "b.txt";   // taken (by someone else's file)
        fresh.folder = P("lk/in");
        fresh.points_to = P("lk/to/b.txt");
        refused = false;
        try {
            links::commit(fresh, &items);
        } catch (const Error &) {
            refused = true;
        }
        check(refused && items.isEmpty() && text_of(P("lk/in/b.txt")) == "someone else's",
              "a new link never replaces what has its name");

        // replacing a link fails part-way (the folder can't take the new one): the old link stays, and no part
        makedirs(P("lk/ro"), true);
        util::symlink("old", P("lk/ro/l"));
        ::chmod(enc(P("lk/ro")).constData(), 0555);
        refused = false;
        try {
            links::replace_symlink(P("lk/ro/l"), "new", "old");
        } catch (const Error &) {
            refused = true;
        }
        ::chmod(enc(P("lk/ro")).constData(), 0755);
        check((refused || ::geteuid() == 0) && util::readlink(P("lk/ro/l")) == (::geteuid() == 0 ? "new" : "old") &&
                  listdir(P("lk/ro")) == QStringList{"l"},
              "a link whose new version can't be made keeps what it held, with no part left");

        // hard links: the other names of a file, found on its drive
        util::link(P("lk/to/b.txt"), P("lk/to/dir/b-again"));
        QStringList others = links::other_names(P("lk/to/b.txt"), nullptr);
        check(others == QStringList{P("lk/to/dir/b-again")}, "the other names of a file are found on its drive (" +
                                                                 others.join(", ") + ")");
    }

    // ---- batch rename: a failure part-way puts every item back under its old name (a dangling symlink too, which
    // exists() wouldn't see), and a name taken meanwhile is never replaced
    {
        makedirs(P("br"), true);
        util::symlink("/nonexistent/target", P("br/lnk"));
        make(P("br/b.txt"), "b");
        BatchRenameDialog dlg(w, {P("br/lnk"), P("br/b.txt")});
        dlg.findChildren<QLineEdit *>().first()->setText("[Name]-x");   // the template
        make(P("br/b-x.txt"), "taken meanwhile");
        QStringList earlier = boxes;
        boxes.clear();
        for (QPushButton *b : dlg.findChildren<QPushButton *>())
            if (b->text() == "Rename")
                b->click();
        wait_for([]() { return !boxes.isEmpty(); }, 3000);
        QStringList left = listdir(P("br"));
        left.sort();
        check(left == QStringList({"b-x.txt", "b.txt", "lnk"}) && islink(P("br/lnk")) && text_of(P("br/b.txt")) == "b" &&
                  text_of(P("br/b-x.txt")) == "taken meanwhile" && !boxes.isEmpty(),
              "a batch rename that fails part-way puts every item back, a dangling symlink too, and replaces nothing");
        boxes = earlier;
    }

    // ---- the conflict dialog: nothing is replaced unless its box is ticked (never by default), and Enter gives the
    // answer that keeps everything
    {
        ConflictDialog folder_dlg(w, P("dst"), true), file_dlg(w, P("dst/a.txt"), false);
        auto says = [](QDialog &d) {
            QString all;
            for (QLabel *l : d.findChildren<QLabel *>())
                all += l->text() + "\n";
            return all;
        };
        auto button = [](QDialog &d, const QString &text) -> QPushButton * {
            for (QPushButton *b : d.findChildren<QPushButton *>())
                if (b->text() == text)
                    return b;
            return nullptr;
        };
        check(says(folder_dlg).contains("Nothing there is replaced") && says(folder_dlg).contains("can't be undone") &&
                  !says(file_dlg).contains("Merge"),
              "the conflict dialog says a merge replaces nothing (and can't be undone)");
        QPushButton *merge = button(folder_dlg, "Merge"), *replace = button(file_dlg, "Replace"),
                    *both = button(file_dlg, "Keep Both");
        check(!folder_dlg.overwrite_box->isChecked() && !file_dlg.overwrite_box->isChecked() && merge &&
                  merge->isDefault() && both && both->isDefault() && replace && !replace->isEnabled(),
              "the conflict dialog's box to replace starts unticked, Enter means Merge (folder) or Keep Both (file), and "
              "a file's Replace can't be clicked until the box is ticked");
        file_dlg.overwrite_box->setChecked(true);
        check(replace && replace->isEnabled(), "ticking the box lets a file's Replace be clicked");
        check(!folder_dlg.hash_box->isChecked(), "the box to compare by contents starts as Preferences says (by name)");
        folder_dlg.overwrite_box->setChecked(true);
        folder_dlg.hash_box->setChecked(true);
        bool unticked = !folder_dlg.overwrite_box->isChecked();
        folder_dlg.overwrite_box->setChecked(true);
        check(unticked && !folder_dlg.hash_box->isChecked(),
              "comparing by contents and replacing exclude each other: ticking one unticks the other");
        prefs::set("merge_by", "hash");
        ConflictDialog by_hash(w, P("dst"), true);
        check(by_hash.hash_box->isChecked(), "with Preferences set to compare contents, the box starts ticked");
        prefs::set("merge_by", "name");
    }
    // ---- planning through the dialog: Merge without the box keeps both (also "for all", met by a file), with it
    // replaces
    {
        make(P("pl/src/f/x.txt"), "new");
        make(P("pl/src/g.txt"), "new g");
        make(P("pl/dst/f/x.txt"), "old");
        make(P("pl/dst/g.txt"), "old g");
        auto plan = [&](bool tick, QList<fileops::Job> &out, bool by_hash = false) {
            bool done = false;
            fileops::plan_transfer(w, {P("pl/src/f"), P("pl/src/g.txt")}, P("pl/dst"), "copy",
                                   [&](const QList<fileops::Job> &jobs) { out = jobs, done = true; });
            ConflictDialog *dlg = nullptr;
            wait_for([&]() { return (dlg = shown_window<ConflictDialog>()) != nullptr; }, 5000);
            if (dlg) {
                dlg->overwrite_box->setChecked(tick);
                dlg->hash_box->setChecked(by_hash);
                dlg->all_box->setChecked(true);
                for (QPushButton *b : dlg->findChildren<QPushButton *>())
                    if (b->text() == "Merge")
                        b->click();
            }
            return wait_for([&]() { return done; }, 5000);
        };
        QList<fileops::Job> safe, over;
        bool planned = plan(false, safe);
        check(planned && safe.size() == 2 && safe[0].op == "merge_copy" && !safe[0].overwrite &&
                  safe[1].op == "copy" && safe[1].dst == P("pl/dst/g (2).txt"),
              "Merge without the box ticked plans a merge that replaces nothing, and \"for all\" keeps both for a "
              "file");
        planned = plan(true, over);
        check(planned && over.size() == 2 && over[0].op == "merge_copy" && over[0].overwrite && over[1].op == "copy" &&
                  over[1].dst == P("pl/dst/g.txt") && over[1].replace,
              "Merge with the box ticked plans a merge that replaces, and \"for all\" replaces a file");
        QList<fileops::Job> hashed;
        planned = plan(false, hashed, true);
        check(planned && hashed.size() == 2 && hashed[0].op == "merge_copy" && hashed[0].hash && !hashed[0].overwrite &&
                  hashed[1].op == "merge_copy" && hashed[1].hash && hashed[1].dst == P("pl/dst/g.txt"),
              "Merge comparing by contents plans a merge by contents, and \"for all\" compares a file with the one "
              "of its name the same way");
        QDir(P("pl")).removeRecursively();
    }

    // ---- Move to Trash on a selection that holds something already in the trash: that one can only be deleted
    // permanently (it asks first: cancelled here), and the rest still goes to the trash
    {
        make(P("mt/in-trash.txt"), "t");
        util::trash(P("mt/in-trash.txt"));
        QString trashed_item = join(TRASH_DIR(), "files/in-trash.txt");
        make(P("mt/normal.txt"), "n");
        QStringList earlier = boxes;
        boxes.clear();
        w->trash_paths({trashed_item, P("mt/normal.txt")});
        check(wait_for([&]() { return !lexists(P("mt/normal.txt")) && !boxes.isEmpty(); }) && exists(join(TRASH_DIR(), "files/normal.txt")) &&
                  exists(trashed_item) && !boxes.isEmpty() && boxes.first().contains("Permanently delete “in-trash.txt”"),
              "Move to Trash on a mixed selection trashes the items outside the trash and asks only about the one in it");
        boxes = earlier;

        auto menu_texts = [&](const QStringList &paths) {
            QMenu *m = w->build_menu(w->pane(), paths);
            QStringList texts;
            for (QAction *a : m->actions())
                texts << a->text();
            m->deleteLater();
            return texts;
        };
        make(P("mt/live.txt"), "l");
        QStringList mixed = menu_texts({trashed_item, P("mt/live.txt")}), only = menu_texts({trashed_item});
        check(mixed.contains("Move to Trash") && !mixed.contains("Restore") && only.contains("Restore") &&
                  !only.contains("Move to Trash"),
              "right-clicking a mixed selection gives the usual menu (Move to Trash), not the trash's (Restore); "
              "a selection all in the trash gets the trash's");
    }

    // ---- Wipe Metadata… in the right-click menu: images only; a copy or the original, as Preferences says
    {
        auto texts_of = [&](const QStringList &paths) {
            QMenu *m = w->build_menu(w->pane(), paths);
            QStringList texts;
            for (QAction *a : m->actions())
                if (a->isEnabled())
                    texts << a->text();
            m->deleteLater();
            return texts;
        };
        QString png = P("wm/gen.png"), txt = P("wm/notes.txt");
        makedirs(P("wm"), true);
        QImage g(16, 16, QImage::Format_RGB32);
        g.fill(Qt::red);
        g.setText("parameters", "a prompt");
        g.save(png);
        make(txt, "t");
        if (which("exiftool")) {
            check(texts_of({png}).contains("Wipe Metadata…") && texts_of({txt, png}).contains("Wipe Metadata…") &&
                      !texts_of({txt}).contains("Wipe Metadata…"),
                  "Wipe Metadata… is in the right-click menu of an image, and of a selection with images, not of other files");
            prefs::set("metadata_wipe", "copy");
            QString copy = P("wm/gen (no metadata).png");
            w->wipe_metadata({txt, png});
            // the copy is renamed into place by the job's thread; its Undo is recorded when the job ends, after that
            check(wait_for([&]() { return exists(copy) && undo::label() == "Wipe Metadata"; }, 20000) &&
                      wait_for([&]() { return QImage(copy).text("parameters").isEmpty(); }) &&
                      QImage(png).text("parameters") == "a prompt" && text_of(txt) == "t" && !lexists(P("wm/notes (no metadata).txt")),
                  "with \"make a copy\" (the default), Wipe Metadata… writes a copy without the metadata beside the "
                  "image, leaving the original and the files that aren't images as they were");
            check(undo_and_wait(w, [&]() { return !lexists(copy); }) && exists(png),
                  "...and Undo moves the copy to the trash");

            prefs::set("metadata_wipe", "original");
            QStringList earlier = boxes;
            boxes.clear();
            w->wipe_metadata({png});
            check(wait_for([&]() { return !boxes.isEmpty(); }) && boxes.first().contains("No backup") && (spin(300), true) &&
                      QImage(png).text("parameters") == "a prompt" && !lexists(copy),
                  "with \"wipe the original\", it asks first (no backup is kept), and closing the question changes nothing");
            boxes = earlier;
            prefs::reset({"metadata_wipe"});
        } else {
            check(!texts_of({png}).contains("Wipe Metadata…"), "without exiftool, Wipe Metadata… is greyed out");
            skip("Wipe Metadata… (exiftool isn't installed)");
        }
    }

    // ---- unique names and links
    make(P("n/a.txt"));
    check(unique_path(P("n"), "a.txt") == P("n/a (copy).txt"), "a copy's name: \"a (copy).txt\"");
    make(P("n/a (copy).txt"));
    check(unique_path(P("n"), "a.txt") == P("n/a (copy 2).txt"), "the next one: \"a (copy 2).txt\"");
    check(unique_path(P("n"), "a.txt", "num") == P("n/a (2).txt"), "keep both: \"a (2).txt\"");
    QString sym = fileops::make_link(fileops::link_plan("sym", P("n/a.txt"), P("dst")));
    check(islink(sym) && util::readlink(sym) == P("n/a.txt"), "symbolic link (absolute)");
    makedirs(P("dst/sub"), true);
    QString rel = fileops::make_link(fileops::link_plan("rel", P("n/a.txt"), P("dst/sub")));
    check(islink(rel) && !util::readlink(rel).startsWith('/') && realpath(rel) == P("n/a.txt"), "relative link");
    QString hard = fileops::make_link(fileops::link_plan("hard", P("n/a.txt"), P("dst")));
    struct stat h1, h2;
    stat_(hard, h1);
    stat_(P("n/a.txt"), h2);
    check(h1.st_ino == h2.st_ino, "hard link");
    QString same = fileops::make_link(fileops::link_plan("sym", P("n/a.txt"), P("n")));
    check(basename(same).startsWith("Link to a"), "a link in the same folder is named \"Link to …\"");

    // -- desktop shortcuts to items whose names hold quotes, $, `, \, % and line breaks that try to add keys of their
    // own (GLib keeps the last of a repeated key): the shortcut must still name and open exactly that item
    {
        const QString evil = "\"q\" $HOME `id` \\b %f %%\nExec=touch PWNED\nType=Application\n";
        QString sc = P("sc"), out = P("sc/out"), dir = join(sc, "d " + evil), marker = P("sc-ran");
        makedirs(out, true);
        makedirs(dir, true);
        QString script = join(dir, "run " + evil + ".sh"), doc = join(dir, "doc " + evil + ".txt");
        make(script, ("#!/bin/sh\nprintf '%s\\n' \"$#\" \"$0\" > '" + marker + "'\n").toUtf8());
        ::chmod(enc(script).constData(), 0755);
        make(doc, "doc");
        // each shortcut as GLib reads it, and the keys written (each once)
        auto read = [](const QString &path, QStringList *keys) {
            QMap<QString, QString> values;
            QStringList lines = text_of(path).split('\n');
            for (const QString &l : lines)
                if (l.contains('='))
                    *keys << l.section('=', 0, 0);
            GKeyFile *kf = g_key_file_new();
            if (g_key_file_load_from_file(kf, enc(path).constData(), G_KEY_FILE_NONE, nullptr)) {
                gsize n = 0;
                gchar **names = g_key_file_get_keys(kf, "Desktop Entry", &n, nullptr);
                for (gsize i = 0; i < n; i++) {
                    gchar *v = g_key_file_get_string(kf, "Desktop Entry", names[i], nullptr);
                    values[QString::fromUtf8(names[i])] = QString::fromUtf8(v ? v : "");
                    g_free(v);
                }
                g_strfreev(names);
            }
            g_key_file_free(kf);
            return values;
        };
        QStringList made;
        for (const QString &t : {script, doc, dir})
            made << fileops::make_link(fileops::link_plan("desktop", t, out));
        QStringList app_keys, doc_keys, dir_keys;
        auto app = read(made[0], &app_keys), docv = read(made[1], &doc_keys), dirv = read(made[2], &dir_keys);
        check(app_keys == QStringList{"Type", "Name", "Exec", "Path", "Icon", "Terminal"} &&
                  app.value("Type") == "Application" && app.value("Name") == basename(script) &&
                  app.value("Path") == dir && doc_keys == QStringList{"Type", "Name", "URL", "Icon"} &&
                  docv.value("Type") == "Link" && docv.value("Name") == basename(doc) &&
                  uri_to_path(docv.value("URL")) == doc && dir_keys == doc_keys && dirv.value("Type") == "Link" &&
                  uri_to_path(dirv.value("URL")) == dir,
              "a desktop shortcut keeps an item's name and path whole, whatever they hold (quotes, $, `, \\, %, line "
              "breaks), and adds no keys");
        if (!which("desktop-file-validate")) {
            skip("desktop-file-validate accepts the shortcuts (it isn't installed)");
        } else {
            QString complaints;
            for (const QString &m : made) {
                auto r = proc::run({"desktop-file-validate", m});
                if (r.rc != 0)
                    complaints += r.out + r.err;
            }
            check(complaints.isEmpty(), "desktop-file-validate accepts the shortcuts" +
                                            (complaints.isEmpty() ? QString() : " " + complaints.trimmed()));
        }
        QString ctl = join(sc, QString("bell") + QChar(7) + ".txt");
        make(ctl, "x");
        bool refused = false;
        try {
            fileops::link_plan("desktop", ctl, out);
        } catch (const Error &) {
            refused = true;
        }
        check(refused, "a shortcut to an item whose name holds other control characters is refused");
        QString cwd = QDir::currentPath();
        QDir::setCurrent(sc);   // where an injected relative command would land
        GDesktopAppInfo *info = g_desktop_app_info_new_from_filename(enc(made[0]).constData());
        bool launched = info && g_app_info_launch(G_APP_INFO(info), nullptr, nullptr, nullptr);
        if (info)
            g_object_unref(info);
        wait_for([&]() { return exists(marker); }, 5000);
        QDir::setCurrent(cwd);
        bool pwned = false;
        walk(HOME(), [&](const QString &, QStringList &, QStringList &files) {
            pwned = pwned || files.contains("PWNED");
            return true;
        });
        check(launched && text_of(marker) == "0\n" + script + "\n" && !pwned,
              "opening the program's shortcut runs that program alone, with no arguments, and nothing else");
    }

    check(location_arg("trash:///") == join(TRASH_DIR(), "files") && location_arg("recent:///") == places::RECENT,
          "trash:/// and recent:/// from other apps open the right places");

    check(boxes.size() == 1, QString("no error boxes besides that one (%1)").arg(boxes.join(" | ")));

    auto ds = fileops::dir_stats(P("tree"));
    check(ds.files == 5 && ds.dirs == 3, QString("folder size counts files and folders (%1 files, %2 folders)")
                                              .arg(ds.files)
                                              .arg(ds.dirs));

    // ---- opening an archive
    check(archive::opens_as_archive(P("photos.tar.gz")) && !archive::opens_as_archive(P("app.deb")) &&
              !archive::opens_as_archive(P("disk.iso")) && !archive::opens_as_archive(P("game.apk")),
          "a .tar.gz opens as an archive; .deb, .iso and .apk open with their own apps");
    make(P("arc/in.txt"));
    proc::run({"tar", "czf", P("arc.tar.gz"), "-C", P("arc"), "in.txt"});
    bool extract_shown = false;
    QTimer extract_closer;   // the Extract dialog: note it and close it
    QObject::connect(&extract_closer, &QTimer::timeout, [&extract_shown]() {
        if (auto *d = shown_window<ExtractDialog>()) {
            extract_shown = true;
            d->reject();
        }
    });
    extract_closer.start(50);
    w->open_paths(w->pane(), {P("arc.tar.gz")});
    check(wait_for([&]() { return extract_shown; }), "double-clicking an archive opens Kestrel's Extract dialog");
    extract_closer.stop();

    // ---- checksum files
    check(hashcheck::is_hash_file(P("x.sfv")) && hashcheck::is_hash_file(P("x.MD5")) &&
              hashcheck::is_hash_file(P("x.sha256")) && hashcheck::is_hash_file(P("SHA256SUMS")) &&
              hashcheck::is_hash_file(P("Fedora-41-x86_64-CHECKSUM")) && hashcheck::is_hash_file(P("x.b2")) &&
              !hashcheck::is_hash_file(P("x.txt")) && !hashcheck::is_hash_file(P("md5.txt")) &&
              !hashcheck::is_hash_file(P("summary")),
          "checksum files are recognised by name (.sfv, .md5, .sha256, SHA256SUMS, …-CHECKSUM), other files aren't");
    const QString MD5 = "b1946ac92492d2347c6235b4d2611184", SHA1 = "f572d396fae9206628714fb2ce00f72e94f2258f",
                  SHA256 = "5891b5b522d5df086d0ff0b110fbd9d21bb4fc7163af34d08286a2e846f6be03",
                  SHA512 = "e7c22b994c59d9cf2b48e549b1e24666636045930d3da7c1acb299d1c3b7f931f94aae41edda2c2b207a36e10f8bcb8d"
                           "45223e54878f5b316e7ce3b6bc019629",
                  B2 = "f60ce482e5cc1229f39d71313171a8d9f4ca3a87d066bf4b205effb528192a75f14f3271e2c1a90e1de53f275b4d4793ee"
                       "f2f5e31ea90d2ce29d2e481c36435f";
    make(P("sums/hello.txt"), "hello\n");
    make(P("sums/back\\slash.txt"), "hello\n");
    make(P("sums/changed.txt"), "changed\n");
    make(P("sums/MD5SUMS"), ("# made by md5sum\n" + MD5 + "  hello.txt\n" + MD5 + " *changed.txt\n" + MD5 +
                             "  missing.txt\n\\" + MD5 + "  back\\\\slash.txt\n")
                                .toUtf8());
    make(P("sums/CHECKSUM"), ("-----BEGIN PGP SIGNED MESSAGE-----\nHash: SHA256\n\nSHA256 (hello.txt) = " + SHA256 +
                              "\nSHA1 (hello.txt) = " + SHA1 + "\nSHA512 (hello.txt) = " + SHA512 +
                              "\nBLAKE2b (hello.txt) = " + B2 +
                              "\n-----BEGIN PGP SIGNATURE-----\niQIzBAEBCAAdFiEE\n-----END PGP SIGNATURE-----\n")
                                 .toUtf8());
    make(P("sums/files.sfv"), "; made by an SFV tool\r\nhello.txt 363A3020\r\nchanged.txt 363a3020\r\n");
    make(P("sums/hello.txt.sha256"), (SHA256 + "\n").toUtf8());
    make(P("sums/notes.md5"), "just some notes\n");
    auto md5s = hashcheck::parse(P("sums/MD5SUMS")), bsd = hashcheck::parse(P("sums/CHECKSUM")),
         sfv = hashcheck::parse(P("sums/files.sfv")), lone = hashcheck::parse(P("sums/hello.txt.sha256"));
    auto names = [](const QList<hashcheck::Entry> &es) {
        QStringList out;
        for (const auto &e : es)
            out << e.name + ":" + e.algo;
        return out.join(",");
    };
    check(names(md5s) == "hello.txt:md5,changed.txt:md5,missing.txt:md5,back\\slash.txt:md5" &&
              md5s.value(0).path == P("sums/hello.txt") &&
              names(bsd) == "hello.txt:sha256,hello.txt:sha1,hello.txt:sha512,hello.txt:blake2b" &&
              names(sfv) == "hello.txt:crc32,changed.txt:crc32" && sfv.value(0).expected == "363a3020" &&
              names(lone) == "hello.txt:sha256" && lone.value(0).path == P("sums/hello.txt") &&
              hashcheck::parse(P("sums/notes.md5")).isEmpty(),
          "GNU, BSD-tag, SFV and lone-hash checksum files are read (escaped names, comments and a PGP signature skipped)");
    auto statuses = [](const QList<hashcheck::Entry> &es) {
        QStringList out;
        for (const auto &e : es)
            out << hashcheck::verify(e).status;
        return out.join(",");
    };
    check(statuses(md5s) == "ok,failed,missing,ok" && statuses(bsd) == "ok,ok,ok,ok" && statuses(sfv) == "ok,failed" &&
              statuses(lone) == "ok",
          "verifying finds matching, changed and missing files (MD5, SHA-1, SHA-256, SHA-512, BLAKE2b, CRC32)");
    w->open_paths(w->pane(), {P("sums/MD5SUMS")});
    hashcheck::VerifyDialog *vd = nullptr;
    wait_for([&]() {
        for (QWidget *x : QApplication::topLevelWidgets())
            if (auto *d = qobject_cast<hashcheck::VerifyDialog *>(x); d && d->isVisible())
                vd = d;
        return vd && vd->complete();
    });
    QStringList got;
    for (const auto &r : vd ? vd->results : QList<hashcheck::Result>())
        got << r.status;
    check(got.join(",") == "ok,failed,missing,ok",
          "double-clicking a checksum file opens Verify Checksums, which checks every file it lists");
    if (vd)
        vd->close();
    QStringList said;
    for (const auto &[file, sums] : QList<QPair<QString, QString>>{
             {"hello.txt", "CHECKSUM"}, {"changed.txt", "MD5SUMS"}, {"hello.txt", "notes.md5"}}) {
        PropertiesDialog d(w, {P("sums/" + file)});
        d.verify_against(P("sums/" + sums));
        wait_for([&]() { return !d.hash_result->text().endsWith("…"); });
        said << d.hash_result->text();
    }
    check(said.value(0) == "✔ Matches (SHA256)." && said.value(1) == "✘ Doesn't match (MD5)." &&
              said.value(2).contains("isn't a checksum file"),
          QString("Properties' Checksums tab checks a file against a chosen checksum file (%1)").arg(said.join(" | ")));

    // -- making checksum files (Create Checksum File…)
    make(P("mk/a.txt"), "alpha\n");
    make(P("mk/back\\slash.txt"), "back\n");
    make(P("mk/sub/inner.txt"), "inner\n");
    make(P("mk/sub/deep/z.txt"), "zed\n");
    QStringList mk_paths{P("mk/a.txt"), P("mk/back\\slash.txt"), P("mk/sub")};
    auto all_ok = [](const QString &sums) {
        QStringList out;
        for (const auto &e : hashcheck::parse(sums))
            out << e.name + ":" + e.algo + ":" + hashcheck::verify(e).status;
        return out;
    };
    QStringList errs;
    QStringList made = hashcheck::create(nullptr, mk_paths, P("mk"), "set", hashcheck::create_algorithms(), false, &errs);
    QStringList made_names, per_algo;
    for (const QString &m : made) {
        made_names << basename(m);
        per_algo << all_ok(m).join(",");
    }
    const QString listed = "a.txt:%1:ok,back\\slash.txt:%1:ok,sub/inner.txt:%1:ok,sub/deep/z.txt:%1:ok";
    bool each_ok = made_names.join(",") == "set.sfv,set.md5,set.sha1,set.sha256,set.sha512,set.b2" && errs.isEmpty();
    for (int i = 0; i < per_algo.size(); i++)
        each_ok = each_ok && per_algo[i] == listed.arg(hashcheck::create_algorithms()[i]);
    check(each_ok, "Create Checksum File makes one file per algorithm (md5sum's format, SFV for CRC32) that verify as "
                   "OK, with the files inside folders");
    made = hashcheck::create(nullptr, mk_paths, P("mk"), "set", hashcheck::create_algorithms(), true, &errs);
    QStringList bsd_lines = all_ok(P("mk/set-CHECKSUM"));
    bool bsd_ok = made == QStringList{P("mk/set-CHECKSUM")} && bsd_lines.size() == 24 &&
                  std::all_of(bsd_lines.begin(), bsd_lines.end(), [](const QString &l) { return l.endsWith(":ok"); }) &&
                  text_of(P("mk/set-CHECKSUM")).contains("\\SHA256 (back\\\\slash.txt) = ");
    hashcheck::create(nullptr, {P("mk")}, P("mk"), "all", {"sha256"}, true, &errs);
    hashcheck::create(nullptr, {P("mk")}, P("mk"), "all", {"sha256"}, true, &errs);
    QStringList again = all_ok(P("mk/all-CHECKSUM"));
    check(bsd_ok && !again.isEmpty() && !again.join(",").contains("all-CHECKSUM") &&
              std::all_of(again.begin(), again.end(), [](const QString &l) { return l.endsWith(":ok"); }),
          "...or one file with every algorithm as BSD tags (escaped names), and making it again leaves out its own "
          "older copy");
    make(P("mk/locked.txt"), "locked\n");
    ::chmod(enc(P("mk/locked.txt")).constData(), 0);
    errs.clear();
    hashcheck::create(nullptr, {P("mk/a.txt"), P("mk/locked.txt")}, P("mk"), "two", {"md5"}, false, &errs);
    QStringList two = all_ok(P("mk/two.md5"));
    ::chmod(enc(P("mk/locked.txt")).constData(), 0644);
    hashcheck::CreateDialog cd(w, {P("mk/a.txt")});
    check(two == QStringList{"a.txt:md5:ok"} && errs.size() == 1 && errs.value(0).startsWith("locked.txt: ") &&
              cd.stem() == "a.txt" && cd.dir() == P("mk") && cd.outputs() == QStringList{P("mk/a.txt.sha256")},
          "a file that can't be read is left out and named; the dialog starts from the item's name and folder, and SHA256");

    // -- symlinks inside a tree: never followed, even when one is swapped in while a job runs
    QString victim = P("victim");   // stands for files elsewhere that a job mustn't touch
    auto reset_victim = [&]() {
        QDir(victim).removeRecursively();
        make(join(victim, "keep"), "keep");
        make(join(victim, "sub/deeper"), "deeper");
    };
    auto victim_intact = [&]() {
        return text_of(join(victim, "keep")) == "keep" && text_of(join(victim, "sub/deeper")) == "deeper" &&
               listdir(victim).size() == 2;
    };
    reset_victim();
    make(P("mc_src/sub/new.txt"), "new");
    makedirs(P("mc_dst"), true);
    ::symlink(victim.toLocal8Bit().constData(), P("mc_dst/sub").toLocal8Bit().constData());
    run_ops(w, {{"merge_copy", P("mc_src"), P("mc_dst")}});
    check(victim_intact() && islink(P("mc_dst/sub")), "a merge copy doesn't write through a symlink in the destination");
    reset_victim();
    make(P("lk_src.txt"), "new");
    ::symlink(join(victim, "keep").toLocal8Bit().constData(), P("lk_dst.txt").toLocal8Bit().constData());
    run_ops(w, {{"copy", P("lk_src.txt"), P("lk_dst.txt"), true}});
    check(victim_intact() && !islink(P("lk_dst.txt")) && text_of(P("lk_dst.txt")) == "new",
          "copying onto a symlink replaces the link, not the file it points to");
    // a folder swapped for a symlink to the victim (renameat2 exchange: the path always exists) while a delete runs
    bool safe = true;
    std::atomic<int> swaps{0};   // a swap that never happens (no RENAME_EXCHANGE here) would prove nothing
    QElapsedTimer race_clock;
    race_clock.start();
    for (int round = 0; race_clock.elapsed() < 4000 && safe; ++round) {
        reset_victim();
        QString race = P(QString("race%1").arg(round)), links = P(QString("links%1").arg(round));
        for (int d = 0; d < 30; ++d)
            for (int f = 0; f < 5; ++f)
                make(join(race, QString("d%1/f%2").arg(d).arg(f)));
        makedirs(links, true);
        for (int d = 0; d < 30; ++d)
            ::symlink(victim.toLocal8Bit().constData(), join(links, QString("d%1").arg(d)).toLocal8Bit().constData());
        std::atomic<bool> stop{false};
        std::thread swapper([&]() {
            while (!stop) {
                for (int d = 0; d < 30 && !stop; ++d) {
                    QByteArray a = join(race, QString("d%1").arg(d)).toLocal8Bit();
                    QByteArray b = join(links, QString("d%1").arg(d)).toLocal8Bit();
                    if (renameat2(AT_FDCWD, a.constData(), AT_FDCWD, b.constData(), RENAME_EXCHANGE) == 0) {
                        ++swaps;
                        usleep(200);
                        renameat2(AT_FDCWD, a.constData(), AT_FDCWD, b.constData(), RENAME_EXCHANGE);
                    }
                }
            }
        });
        run_ops(w, {{"delete", race, ""}});
        stop = true;
        swapper.join();
        safe = victim_intact();
    }
    check(safe && swaps > 0, QString("a folder swapped for a symlink during a delete doesn't let it delete outside the "
                                     "tree (%1 swaps)").arg(swaps > 0 ? "some" : "no"));

    // -- crafted archives (tests/fixtures, make_evil_archives.sh): "../" names, absolute paths, and a symlink out of
    // the destination with a file written through it, extracted by whichever tool Kestrel picks
    for (const QString &ext : QStringList{"tar.gz", "zip", "7z", "rar"}) {
        QString label = "a crafted " + ext + " archive can't write outside the folder it's extracted into";
        QString base = P("evil-" + QString(ext).replace('.', '-')), archive_path = join(base, "evil." + ext);
        makedirs(join(base, "dest"), true);
        makedirs(join(base, "outside"), true);
        QFile::copy(join(QString(TESTS_DIR), "fixtures/evil." + ext), archive_path);
        if (archive::extract_tool(archive_path).isEmpty()) {
            skip(label + " (no tool for it is installed)");
            continue;
        }
        ::unlink("/tmp/kestrel-evil-abs.txt");
        Task task("test", [](Task *) { return QVariant(); });
        try {
            archive::extract(&task, archive_path, join(base, "dest"), QString(), "overwrite");
        } catch (const Error &) {   // refusing an entry may fail the job: fine, as long as nothing got out
        }
        check(!listdir(join(base, "dest")).isEmpty() && listdir(join(base, "outside")).isEmpty() &&
                  !lexists(join(base, "escape.txt")) && !lexists("/tmp/kestrel-evil-abs.txt"),
              label);
        bool escaping = false;   // a symlink left in dest that leads out of it (opening it would go there)
        QString dest = join(base, "dest");
        QDirIterator it(dest, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            QString f = it.next();
            QString target = islink(f) ? util::readlink(f) : QString();
            if (!target.isEmpty() && (target.startsWith('/') || !(QDir::cleanPath(join(dirname(f), target)) + "/").startsWith(dest + "/")))
                escaping = true;
        }
        check(!escaping, "a crafted " + ext + " archive leaves no symlink leading out of the folder it's extracted into");
    }
    {   // a folders-only walk (like tree -d) reaches the same folders as a full one, a link to a folder listed but not
        // followed, and gives no files (not a link to one either)
        QString root = P("walkd");
        make(join(root, "f.txt"));
        make(join(root, "a/b/g.txt"));
        make(join(root, "c/h.txt"));
        util::symlink("a", join(root, "to-a"));
        util::symlink("f.txt", join(root, "to-f"));   // a link to a file: d_type doesn't say, so it's looked at
        QStringList full, only;
        int files_seen = 0, only_files = 0;
        walk(root, [&](const QString &d, QStringList &dirs, QStringList &files) {
            full << QDir(root).relativeFilePath(d) + ":" + dirs.join(',');
            files_seen += int(files.size());
            return true;
        });
        walk(root, [&](const QString &d, QStringList &dirs, QStringList &files) {
            QStringList ds = dirs;
            ds.sort();
            only << QDir(root).relativeFilePath(d) + ":" + ds.join(',');
            only_files += int(files.size());
            return true;
        }, true, true);
        for (QString &e : full) {   // readdir's order: sort each folder's list to compare
            QStringList parts = e.split(':');
            QStringList ds = parts[1].split(',', Qt::SkipEmptyParts);
            ds.sort();
            e = parts[0] + ":" + ds.join(',');
        }
        full.sort();
        only.sort();
        check(files_seen == 4 && only_files == 0 && only == full &&
                  only == QStringList{".:a,c,to-a", "a/b:", "a:b", "c:"},
              "a folders-only walk reaches every folder a full walk does (a link to a folder listed, not followed) "
              "and lists no files");
    }

    // -- damaged archives, made here: good.txt (5000 × "G") and bad.txt (5000 × "B"), stored uncompressed, with one bit
    // of bad.txt's data flipped so it fails its checksum. Keeping damaged files extracts it as far as it goes and lists
    // it, and good.txt comes out whole; without that the job fails, saying how to keep them, and unrar leaves no bad.txt
    make(P("damaged-src/good.txt"), QByteArray(5000, 'G'));
    make(P("damaged-src/bad.txt"), QByteArray(5000, 'B'));
    for (const QString &ext : QStringList{"rar", "7z", "zip"}) {
        QString label = "a damaged " + ext + " archive extracts with “Keep damaged files”, listing the damaged file";
        QString base = P("damaged-" + ext), archive_path = join(base, "damaged." + ext);
        makedirs(join(base, "kept"), true);
        makedirs(join(base, "failed"), true);
        QString maker = archive::tool(ext == "rar" ? "rar" : "7z");   // 7z stores just the names of absolute paths
        if (maker.isEmpty() || !archive::can_keep_damaged(archive_path)) {
            skip(label + " (" + (ext == "rar" ? "rar or unrar" : "7z") + " isn't installed)");
            continue;
        }
        QStringList srcs = {P("damaged-src/good.txt"), P("damaged-src/bad.txt")};
        proc::run(ext == "rar" ? QStringList{maker, "a", "-idq", "-m0", "-ep", archive_path} + srcs
                               : QStringList{maker, "a", ext == "zip" ? "-tzip" : "-t7z", "-mx0", archive_path} + srcs);
        QByteArray data = util::read_file(archive_path);
        qsizetype at = data.indexOf(QByteArray(100, 'B'));
        if (at < 0) {
            check(false, label + " (the archive couldn't be made)");
            continue;
        }
        data[at + 50] = char(data[at + 50] ^ 1);
        make(archive_path, data);
        Task task("test", [](Task *) { return QVariant(); });
        archive::Damaged damaged;
        bool kept_ok = true;
        try {
            archive::extract(&task, archive_path, join(base, "kept"), QString(), "overwrite", 0, nullptr, &damaged);
        } catch (const Error &) {
            kept_ok = false;
        }
        check(kept_ok && damaged.files == QStringList{"bad.txt"} && !damaged.details.isEmpty() &&
                  util::read_file(join(base, "kept/good.txt")) == QByteArray(5000, 'G') &&
                  QFileInfo(join(base, "kept/bad.txt")).size() == 5000,
              label);
        QString msg;
        try {
            archive::extract(&task, archive_path, join(base, "failed"), QString(), "overwrite");
        } catch (const Error &e) {
            msg = e.message();
        }
        check(msg.contains("Keep damaged files") &&
                  (archive::extract_tool(archive_path) != "unrar" || !lexists(join(base, "failed/bad.txt"))),
              "without “Keep damaged files” a damaged " + ext + " archive fails, saying how to keep them");
    }
    check(archive::link_escapes(0, "../x") && archive::link_escapes(0, "/etc") && archive::link_escapes(1, "a/../../..") &&
              archive::link_escapes(2, "../../../x") && !archive::link_escapes(1, "../x") &&
              !archive::link_escapes(0, "a/../b") && !archive::link_escapes(0, "./a//b") && !archive::link_escapes(2, "../.."),
          "a link target leads out of the extracted folder when it's absolute or its \"..\"s climb above it");
    {   // extracting into an existing folder: the user's own links there stay, also ones that lead out of it (and the
        // archive was extracted: its absolute name lands inside, as tmp/kestrel-evil-abs.txt)
        QString base = P("evil-own"), dest = join(base, "dest");
        makedirs(dest, true);
        util::symlink("../elsewhere", join(dest, "mine"));
        QFile::copy(join(QString(TESTS_DIR), "fixtures/evil.tar.gz"), join(base, "evil.tar.gz"));
        spin(1100);   // older than the job's start
        Task task("test", [](Task *) { return QVariant(); });
        try {
            archive::extract(&task, join(base, "evil.tar.gz"), dest, QString(), "overwrite");
        } catch (const Error &) {
        }
        check(isfile(join(dest, "tmp/kestrel-evil-abs.txt")) && islink(join(dest, "mine")) && !lexists(join(dest, "lnk")),
              "extracting into an existing folder keeps the user's own links there and drops the archive's escaping one");
    }
    // links in folders the archive leaves read-only (555, as GNU tar applies a folder's stored mode before it exits),
    // closed (000) or unlistable (111): they're removed too, each folder's mode is put back, and every link removed is reported (an absolute
    // one naming a place inside the folder too)
    {
        QString base = P("evil-perm"), stage = join(base, "stage"), dest = join(base, "dest");
        makedirs(join(stage, "ro/sub"), true);
        makedirs(join(stage, "closed"), true);
        makedirs(join(stage, "unlisted"), true);
        makedirs(dest, true);
        util::symlink("/etc", join(stage, "ro/abs"));
        util::symlink("../../../outside", join(stage, "ro/sub/up"));
        util::symlink(join(dest, "ro/sub"), join(stage, "ro/inside"));
        util::symlink("/etc", join(stage, "closed/abs"));
        util::symlink("../../outside", join(stage, "unlisted/up"));
        proc::run({"tar", "-czf", join(base, "ro.tar.gz"), "--mode=a-w", "-C", stage, "ro"});
        proc::run({"tar", "-czf", join(base, "closed.tar.gz"), "--mode=a-rwx", "-C", stage, "closed"});
        proc::run({"tar", "-czf", join(base, "unlisted.tar.gz"), "--mode=a-rw", "-C", stage, "unlisted"});
        QList<archive::DroppedLink> dropped;
        for (const char *name : {"ro.tar.gz", "closed.tar.gz", "unlisted.tar.gz"}) {
            Task task("test", [](Task *) { return QVariant(); });
            try {
                archive::extract(&task, join(base, name), dest, QString(), "overwrite", 0, &dropped);
            } catch (const Error &) {
            }
        }
        auto mode = [&](const QString &rel) {
            struct stat st;
            return ::lstat(join(dest, rel).toLocal8Bit().constData(), &st) == 0 ? int(st.st_mode & 07777) : -1;
        };
        bool modes_back = mode("ro") == 0555 && mode("ro/sub") == 0555 && mode("closed") == 0 && mode("unlisted") == 0111;
        proc::run({"chmod", "-R", "u+rwx", dest});
        QStringList left;
        QDirIterator it(dest, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                        QDirIterator::Subdirectories);
        while (it.hasNext())
            left << QDir(dest).relativeFilePath(it.next());
        left.sort();
        QStringList got, want = {"ro/abs|/etc|", "ro/sub/up|../../../outside|", "ro/inside|" + join(dest, "ro/sub") + "|",
                                 "closed/abs|/etc|", "unlisted/up|../../outside|"};
        for (const archive::DroppedLink &l : dropped)
            got << l.path + "|" + l.target + "|" + l.why;
        got.sort();
        want.sort();
        check(modes_back && left == QStringList{"closed", "ro", "ro/sub", "unlisted"} && got == want,
              "escaping links in folders an archive leaves read-only (555), closed (000) or unlistable (111) are removed "
              "too, the folders' modes are put back, and each link removed is reported (an absolute one naming a place "
              "inside too)");
    }

    // -- a single compressed file (note.txt.gz → note.txt) where the destination already has a symlink named note.txt:
    // the name is replaced, never written through (a dangling link would create its target, a live one truncate it)
    {
        QString base = P("gzlink"), dest = join(base, "dest"), outside = join(base, "outside");
        makedirs(dest, true);
        makedirs(outside, true);
        make(join(base, "note.txt"), "new\n");
        proc::run({"gzip", "-k", join(base, "note.txt")});
        write_text(join(base, "bad.txt.gz"), "not gzip at all");
        auto run_extract = [&](const QString &archive_path, const QString &overwrite) {
            Task task("test", [](Task *) { return QVariant(); });
            try {
                archive::extract(&task, archive_path, dest, QString(), overwrite);
                return true;
            } catch (const Error &) {
                return false;
            }
        };
        auto reset = [&](const QString &target) {
            QDir(dest).removeRecursively();
            QDir(outside).removeRecursively();
            makedirs(dest, true);
            makedirs(outside, true);
            if (target == "keep.txt")
                make(join(outside, "keep.txt"), "keep\n");
            ::symlink(enc(join(outside, target)).constData(), enc(join(dest, "note.txt")).constData());
        };
        bool dangling_ok = true, live_ok = true;
        for (const QString &mode : QStringList{"rename", "overwrite"}) {
            reset("created.txt");
            bool ran = run_extract(join(base, "note.txt.gz"), mode);
            QString got = mode == "rename" ? join(dest, "note (2).txt") : join(dest, "note.txt");
            dangling_ok = dangling_ok && ran && listdir(outside).isEmpty() && !islink(got) && text_of(got) == "new\n" &&
                          (mode == "overwrite" || islink(join(dest, "note.txt")));
            reset("keep.txt");
            ran = run_extract(join(base, "note.txt.gz"), mode);
            live_ok = live_ok && ran && text_of(join(outside, "keep.txt")) == "keep\n" && !islink(got) &&
                      text_of(got) == "new\n";
        }
        check(dangling_ok,
              "decompressing a single file doesn't write through a dangling symlink of that name (Keep both and Replace)");
        check(live_ok, "...or truncate the file a symlink of that name points to (Keep both and Replace)");
        QDir(dest).removeRecursively();
        makedirs(dest, true);
        make(join(dest, "bad.txt"), "old\n");
        bool failed = !run_extract(join(base, "bad.txt.gz"), "overwrite");
        check(failed && text_of(join(dest, "bad.txt")) == "old\n" && listdir(dest) == QStringList{"bad.txt"},
              "a failed decompress leaves the file it would have replaced, and no temporary file");
        // a name that was free, saved by another program while the file is being decompressed: kept as it is
        QDir(dest).removeRecursively();
        makedirs(dest, true);
        {
            QFile rnd("/dev/urandom"), f(join(base, "noise.bin"));
            rnd.open(QIODevice::ReadOnly);
            f.open(QIODevice::WriteOnly);
            f.write(rnd.read(4 << 20));
        }
        proc::run({"gzip", "-1", join(base, "noise.bin")});
        // "another program" saves noise.bin once the hidden part has appeared beside it. The job starts paused, so it
        // waits there (before its first read) however fast it would be: racing it failed under the sanitizers' timing
        bool stepped = false;
        Task task("test", [](Task *) { return QVariant(); });
        task.set_paused(true);
        QString said;
        std::atomic<bool> done{false};
        std::thread extracting([&]() {
            try {
                archive::extract(&task, join(base, "noise.bin.gz"), dest, QString(), "rename");
            } catch (const Error &e) {
                said = e.message();
            }
            done = true;
        });
        while (!stepped && !done) {
            for (const QString &n : listdir(dest))
                if (n.startsWith(".kes-") && !stepped) {
                    write_text(join(dest, "noise.bin"), "theirs");
                    stepped = true;
                }
            QThread::usleep(200);
        }
        task.set_paused(false);
        extracting.join();
        check(stepped && said.contains("appeared") && text_of(join(dest, "noise.bin")) == "theirs" &&
                  listdir(dest) == QStringList{"noise.bin"},
              "decompressing a single file: one another program saves under its name meanwhile is kept, and the "
              "conflict is reported");
    }

    // -- failure-atomic everywhere else Kestrel writes (CLAUDE.md): compressing over an archive, its own files, new
    // files, moves between drives. A file-size limit stands for a full disk.
    {
        auto small_disk = [](const std::function<void()> &fn) {
            struct rlimit old_lim, lim;
            ::getrlimit(RLIMIT_FSIZE, &old_lim);
            lim = old_lim;
            lim.rlim_cur = 1 << 20;   // writes past 1 MB fail (EFBIG)
            auto old_handler = ::signal(SIGXFSZ, SIG_IGN);
            ::setrlimit(RLIMIT_FSIZE, &lim);
            try {
                fn();
            } catch (...) {
            }
            ::setrlimit(RLIMIT_FSIZE, &old_lim);
            ::signal(SIGXFSZ, old_handler);
        };
        auto leftovers = [](const QString &d) {
            QStringList out;
            for (const QString &n : listdir(d))
                if (n.startsWith(".kes-"))
                    out << n;
            return out;
        };
        makedirs(P("fa/src"), true);
        make(P("fa/src/big.bin"), QByteArray(BIG, 'b'));
        make(P("fa/src/small.txt"), "small");
        make(P("fa/arc.tar"), "the old archive");
        archive::Format tar_fmt;
        for (const archive::Format &f : archive::formats())
            if (f.id == "tar")
                tar_fmt = f;
        auto compress = [&](const QString &rel) {
            Task task("test", [](Task *) { return QVariant(); });
            archive::Spec spec;
            spec.format = tar_fmt;
            spec.tool = "tar";
            spec.base = P("fa/src");
            spec.rels = {rel};
            spec.out = P("fa/arc.tar");
            spec.total = BIG;
            archive::compress(&task, spec);
        };
        small_disk([&]() { compress("big.bin"); });
        bool kept = text_of(P("fa/arc.tar")) == "the old archive" && leftovers(P("fa")).isEmpty();
        compress("small.txt");
        check(kept && proc::run({"tar", "tf", P("fa/arc.tar")}).out.trimmed() == "small.txt" &&
                  leftovers(P("fa")).isEmpty(),
              "compressing over an archive that fails part-way keeps the old archive and no half-made one; one that "
              "succeeds replaces it");

        make(P("fa/state.json"), "old");
        ::chmod(enc(P("fa/state.json")).constData(), 0600);
        small_disk([&]() { write_text(P("fa/state.json"), QByteArray(2 << 20, 'n')); });
        bool state_kept = text_of(P("fa/state.json")) == "old" && leftovers(P("fa")).isEmpty();
        write_text(P("fa/state.json"), "new");
        struct stat sst;
        stat_(P("fa/state.json"), sst);
        make(P("fa/dotfiles/bookmarks"), "old");
        ::symlink(enc(P("fa/dotfiles/bookmarks")).constData(), enc(P("fa/bookmarks")).constData());
        write_text(P("fa/bookmarks"), "new");
        check(state_kept && text_of(P("fa/state.json")) == "new" && (sst.st_mode & 0777) == 0600 &&
                  islink(P("fa/bookmarks")) && text_of(P("fa/dotfiles/bookmarks")) == "new" &&
                  leftovers(P("fa")).isEmpty(),
              "Kestrel's own files are written in one step: a write that fails part-way keeps the old contents; they "
              "keep their permissions, and a symlinked one stays a symlink");

        make(P("fa/taken.txt"), "mine");
        bool refused_copy = false, refused_new = false;
        try {
            copyfile(P("fa/src/small.txt"), P("fa/taken.txt"), true);
        } catch (const OSError &) {
            refused_copy = true;
        }
        try {
            write_text(P("fa/taken.txt"), "", true);
        } catch (const OSError &) {
            refused_new = true;
        }
        small_disk([&]() { copyfile(P("fa/src/big.bin"), P("fa/new-from-template.bin"), true); });
        check(refused_copy && refused_new && text_of(P("fa/taken.txt")) == "mine" &&
                  !lexists(P("fa/new-from-template.bin")) && leftovers(P("fa")).isEmpty(),
              "a new file (from a template, or pasted) never replaces one that's there, and one that fails part-way "
              "leaves nothing");

        // moves between drives (undo, restoring from the trash): /dev/shm is another filesystem
        QString other = "/dev/shm/kestrel-test-" + QString::number(::getpid());
        struct stat a, b;
        if (!stat_("/dev/shm", b) || !stat_(P("fa"), a) || a.st_dev == b.st_dev) {
            skip("moving between drives copies whole before deleting (no second filesystem here)");
        } else {
            makedirs(other, true);
            small_disk([&]() { util::move(P("fa/src/big.bin"), join(other, "big.bin")); });
            bool src_kept = getsize(P("fa/src/big.bin")) == BIG && !lexists(join(other, "big.bin")) &&
                            leftovers(other).isEmpty();
            util::move(P("fa/src"), join(other, "src"));
            check(src_kept && !lexists(P("fa/src")) && getsize(join(other, "src/big.bin")) == BIG &&
                      leftovers(other).isEmpty(),
                  "moving between drives copies whole before deleting: a failure part-way keeps the original and no "
                  "half-made copy");
            QDir(other).removeRecursively();
        }
    }

    // -- Shred with BleachBit: `bleachbit --shred` on the chosen files and folders, and what's still there afterwards
    // reported (BleachBit reports success either way); Empty Trash with BleachBit hands it every item in the trash and
    // its record; ✕ stops it. A stand-in bleachbit here: it only touches this test's home (the trash list also has
    // other drives' trash folders), leaves anything named "locked" (as BleachBit leaves what it can't change), and
    // takes its time over anything named "slow"
    {
        QString bin = P("stub-bin");
        makedirs(bin, true);
        write_text(join(bin, "bleachbit"), "#!/bin/sh\n"
                                           "printf '%s\\n' \"$@\" > \"$HOME/bleachbit-args\"\n"
                                           "shift 2\n"
                                           "for p in \"$@\"; do\n"
                                           "    case \"$p\" in \"$HOME\"/*) ;; *) continue ;; esac\n"
                                           "    case \"$p\" in *slow*) sleep 30 ;; esac\n"
                                           "    case \"$p\" in *locked*) ;; *) rm -rf -- \"$p\" ;; esac\n"
                                           "done\n");
        util::chmod(join(bin, "bleachbit"), 0755);
        QByteArray old_path = qgetenv("PATH");
        qputenv("PATH", bin.toUtf8() + ":" + old_path);
        make(P("shred/a.txt"));
        make(P("shred/dir/sub/b.txt"));
        make(P("shred/locked.txt"));
        QStringList paths{P("shred/a.txt"), P("shred/dir"), P("shred/locked.txt")};
        bool called = false;
        QStringList left;
        fileops::shred(w, paths, "Test", [&](const QStringList &l) {
            called = true;
            left = l;
        });
        wait_for([&]() { return called; }, 10000);
        check(fileops::can_shred() && called &&
                  text_of(P("bleachbit-args")).split('\n', Qt::SkipEmptyParts) == QStringList{"--shred", "--"} + paths &&
                  !lexists(P("shred/a.txt")) && !lexists(P("shred/dir")) && left == QStringList{P("shred/locked.txt")},
              "Shred with BleachBit runs bleachbit --shred on the chosen files and folders, and reports what's still there");

        make(P("shred/old.txt"));
        util::trash(P("shred/old.txt"));
        QString files = join(TRASH_DIR(), "files"), info = join(TRASH_DIR(), "info");
        QStringList mine;
        for (const QString &p : fileops::trash_contents())
            if (p.startsWith(TRASH_DIR() + "/"))
                mine << p;
        called = false;
        fileops::shred(w, mine, "Test", [&](const QStringList &) { called = true; });
        wait_for([&]() { return called; }, 10000);
        check(mine.contains(join(files, "old.txt")) && mine.contains(join(info, "old.txt.trashinfo")) && called &&
                  listdir(files).isEmpty() && listdir(info).isEmpty(),
              "Empty Trash with BleachBit hands it every item in the trash and its record, and the trash ends up empty");

        make(P("shred/slow.txt"));
        called = false;
        ::unlink(enc(P("bleachbit-args")).constData());
        Task *t = fileops::shred(w, {P("shred/slow.txt")}, "Test", [&](const QStringList &) { called = true; });
        QPointer<Task> tp(t);
        bool running = wait_for([&]() { return exists(P("bleachbit-args")); });   // it has started (and sleeps 30 s)
        t->cancel();
        bool stopped = wait_for([&]() { return !tp; }, 20000);   // (before the stand-in's 30 s would end it)
        check(running && stopped && lexists(P("shred/slow.txt")) && !called,
              "✕ stops a shred: BleachBit is stopped, and nothing is reported as left");
        qputenv("PATH", old_path);
    }

    // -- KESTREL_STATS: what this test did was counted
    QString report = stats::summary();
    check(report.contains("  folder listing (ms): ") && report.contains("  copy speed (MB/s): ") &&
              report.contains("  archive job (s): ") && report.contains("  tasks at once: most "),
          "with KESTREL_STATS, folder listings, copy speed, archive jobs and tasks at once are counted");

    // -- running programs: a timeout holds even without pipes, or once the program has closed its output
    proc::Options quiet;
    quiet.out = proc::DEVNULL;
    quiet.err = proc::DEVNULL;
    // (timed_out says the timeout ended it: a program left to finish its sleep ends on its own, not timed out)
    auto r = proc::run({"sh", "-c", "echo $$ > \"$0\"; exec sleep 60", P("sleeper.pid")}, 300, quiet);
    pid_t pid = pid_t(QString::fromUtf8(read_file(P("sleeper.pid"))).trimmed().toInt());
    check(r.timed_out && pid > 0 && ::kill(pid, 0) != 0, "a program's timeout holds without pipes, and it's stopped");
    r = proc::run({"sh", "-c", "exec >&- 2>&-; sleep 60"}, 300);
    check(r.timed_out, "a program's timeout holds after it closes its output");
    r = proc::run({"sh", "-c", "echo hi"}, 5000);
    check(!r.timed_out && r.rc == 0 && r.out == "hi\n", "a program that finishes in time isn't affected");
    ::unlink(P("left.pid").toLocal8Bit().constData());
    pid_t left = 0;
    {
        auto tool = proc::spawn({"sh", "-c", "echo $$ > \"$0\"; exec sleep 30", P("left.pid")}, quiet);
        wait_for([&]() { return QFile::exists(P("left.pid")) && !read_file(P("left.pid")).trimmed().isEmpty(); });
        left = pid_t(QString::fromUtf8(read_file(P("left.pid"))).trimmed().toInt());
    }   // nothing refers to it any more
    check(left > 0 && ::kill(left, 0) != 0, "a tool still running when nothing refers to it any more is stopped");
    // with SIGPIPE at its default, which kills (kes ignores it, and so does GLib once D-Bus is used, but proc mustn't
    // rely on either)
    struct sigaction dfl = {}, saved = {};
    dfl.sa_handler = SIG_DFL;
    sigaction(SIGPIPE, &dfl, &saved);
    r = proc::run({"true"}, 10000, proc::Options(), QByteArray(4 << 20, 'x'));
    sigaction(SIGPIPE, &saved, nullptr);
    check(!r.failed && !r.timed_out && r.rc == 0, "writing to a program that exits without reading its input doesn't kill Kestrel");

    // -- archive passwords: never on a tool's command line (where every user can see it), apart from zpaq's; a tar's
    // goes to gpg (tar.gz: tar | gzip | gpg)
    const QString pw = "Kestrel-pw-7731 \"quoted\"";
    QDir().mkpath(P("pwsrc"));
    {
        QFile f(P("pwsrc/data.bin"));
        f.open(QIODevice::WriteOnly);
        QFile rnd("/dev/urandom");
        rnd.open(QIODevice::ReadOnly);
        f.write(rnd.read(30 << 20));   // big enough that the tool runs a while, for the watcher to see it
    }
    for (const QString &id : QStringList{"rar", "zip", "tar.gz"}) {
        bool gpg = id == "tar.gz";
        QString t = gpg ? "gzip" : id;   // the tool that makes it, and the one that opens it
        QString reader = id == "rar" ? "unrar" : gpg ? "gpg" : "7z";
        QString label = id + (gpg ? " (through gpg)" : "") +
                        ": a password-protected archive is made and opened, and the password is never on a command line";
        if (archive::tool(t).isEmpty() || archive::tool(reader).isEmpty()) {
            skip(label + " (" + (archive::tool(t).isEmpty() ? t : reader) + " isn't installed)");
            continue;
        }
        archive::Format fmt;
        for (const archive::Format &f : archive::formats())
            if (f.id == id)
                fmt = f;
        QString out = P("secret." + id + (gpg ? ".gpg" : ""));
        std::atomic<bool> watching{true};
        std::atomic<int> seen{0}, leaked{0};
        std::thread watcher([&]() {   // every command line on the system, while the jobs run
            // seen: the tool opening it was caught running; leaked: the password in any command line (also one
            // naming only the hidden part the archive is made under)
            QByteArray needle = pw.left(15).toUtf8(), name = QByteArray("secret.") + id.toUtf8();
            while (watching) {
                for (const QString &pid : QDir("/proc").entryList(QDir::Dirs)) {
                    QFile f("/proc/" + pid + "/cmdline");
                    if (pid.at(0).isDigit() && f.open(QIODevice::ReadOnly)) {
                        QByteArray line = f.readAll();
                        if (line.contains(name))
                            seen++;
                        if (line.contains(needle))
                            leaked++;
                    }
                }
            }
        });
        Task task("test", [](Task *) { return QVariant(); });
        archive::Spec spec;
        spec.format = fmt;
        spec.tool = t;
        spec.base = P("pwsrc");
        spec.rels = {"data.bin"};
        spec.out = out;
        spec.level = 1;
        spec.password = pw;
        spec.total = 30 << 20;
        bool made = false, opened = false, refused = false;
        try {
            archive::compress(&task, spec);
            made = exists(out);
            QDir().mkpath(P("pwout-" + t));
            archive::extract(&task, out, P("pwout-" + t), pw, "overwrite");
            opened = util::read_file(P("pwout-" + t + "/data.bin")) == util::read_file(P("pwsrc/data.bin"));
            QDir().mkpath(P("pwbad-" + t));
            archive::extract(&task, out, P("pwbad-" + t), "wrong", "overwrite");
        } catch (const archive::WrongPassword &) {
            refused = true;
        } catch (const Error &) {
        }
        watching = false;
        watcher.join();
        check(made && opened && refused && seen > 0 && leaked == 0, label);
    }

    // ---- Properties remembers folder sizes: shown at once with when they were worked out; only Recalculate counts
    // again (a job); a stopped count stores nothing; Kestrel's own changes drop the entries
    {
        QString fs = P("fsizes");
        makedirs(join(fs, "deep/er"), true);
        write_text(join(fs, "one.bin"), QByteArray(1000, 'x'));
        write_text(join(fs, "deep/er/two.bin"), QByteArray(234, 'y'));
        auto size_text = [](PropertiesDialog *d) {
            for (QLabel *l : d->findChildren<QLabel *>())
                if (l->text().contains("bytes") || l->text().startsWith("Calculating") || l->text().startsWith("Not calc"))
                    return l->text();
            return QString();
        };
        auto *d = new PropertiesDialog(w, {fs});
        bool counted = wait_for([&]() { return size_text(d).contains("1,234 bytes"); });
        check(counted && d->size_age->text() == "Calculated just now" && fileops::dirsizes::get(fs) &&
                  fileops::dirsizes::get(fs)->stats.size == 1234,
              "a folder Properties hasn't seen is counted, says \"Calculated just now\", and is remembered (" +
                  size_text(d) + " | " + d->size_age->text() + ")");
        delete d;
        // as if measured three days ago; the folder changed since (not by Kestrel): still shown as remembered
        {
            QJsonObject all = QJsonDocument::fromJson(read_file(fileops::dirsizes::cache_file())).object();
            QJsonObject e = all.value(fs).toObject();
            qint64 then = QDateTime::currentSecsSinceEpoch() - 3 * 86400 - 60;
            e["at"] = then;
            all[fs] = e;
            write_atomic(fileops::dirsizes::cache_file(), QJsonDocument(all).toJson());
            write_text(join(fs, "new.bin"), QByteArray(66, 'z'));
            d = new PropertiesDialog(w, {fs});
            QString at = i18n::date_time(QDateTime::fromSecsSinceEpoch(then));
            check(size_text(d).contains("1,234 bytes") && d->size_age->text() == "Calculated 3 days ago (" + at + ")" &&
                      d->recalc->isEnabled(),
                  "a remembered size shows at once, without counting, saying how old it is (" + d->size_age->text() + ")");
        }
        // Recalculate waits its turn like any job: stopped while it waits, nothing is stored
        auto held = std::make_shared<std::atomic<bool>>(true);
        QPointer<Task> holder = fileops::queue_job(w, "Holding", {fs}, [held](Task *t) {
            while (*held) {
                t->check();
                QThread::msleep(20);
            }
            return QVariant();
        });
        wait_for([&]() { return holder && !holder->queued; });   // it has the drive
        d->recalc->click();
        QPointer<Task> count;
        wait_for([&]() {
            for (Task *t : w->task_panel->tasks)
                if (t->title == "Counting the size of “fsizes”")
                    count = t;
            return count;
        });
        bool job = count && count->queued && !d->recalc->isEnabled();
        if (count)
            count->cancel();
        wait_for([&]() { return !count; });
        check(job && fileops::dirsizes::get(fs)->stats.size == 1234 && size_text(d).startsWith("Not calc"),
              "Recalculate is a job in the job queue; stopped, it stores nothing (" + size_text(d) + ")");
        *held = false;
        wait_for([&]() { return !holder; });
        d->recalc->click();
        bool again = wait_for([&]() { return size_text(d).contains("1,300 bytes"); });
        check(again && d->size_age->text() == "Calculated just now" && fileops::dirsizes::get(fs)->stats.size == 1300,
              "Recalculate counts again and replaces the remembered size (" + size_text(d) + ")");
        delete d;
        // Kestrel's own copy into a folder below drops the entry of it and of the folders above
        fileops::dirsizes::put(join(fs, "deep"), fileops::dirsizes::get(fs)->stats);
        run_ops(w, {{"copy", join(fs, "one.bin"), join(fs, "deep/er/copy.bin")}});
        check(!fileops::dirsizes::get(fs) && !fileops::dirsizes::get(join(fs, "deep")),
              "a copy into a folder drops the remembered sizes of the folders it's in");
        // another folder under the same name later isn't given the old one's size
        fileops::dirsizes::put(join(fs, "deep"), fileops::DirStats{5, 1, 0});
        util::rename(join(fs, "deep"), join(fs, "deep-old"));
        makedirs(join(fs, "deep"), true);
        check(!fileops::dirsizes::get(join(fs, "deep")), "a different folder later under the same name isn't given the "
                                                         "remembered size (device and inode checked)");
    }

    // ---- New Folder with Selection: a free window for the name, the folder made beside the items, them moved in;
    // a taken name isn't replaced; Undo puts them back and removes the folder; a move failing part-way keeps all
    {
        QString nf = P("nfsel");
        makedirs(join(nf, "sub"), true);
        write_text(join(nf, "a.txt"), "a");
        write_text(join(nf, "b.txt"), "b");
        write_text(join(nf, "sub/in.txt"), "in");
        QStringList items{join(nf, "a.txt"), join(nf, "b.txt"), join(nf, "sub")};
        w->new_folder_with(items);
        QInputDialog *ask = nullptr;
        wait_for([&]() { return (ask = shown_window<QInputDialog>()) != nullptr; });
        bool asked = ask && ask->textValue() == "New Folder" && is_free_window(ask);
        if (ask) {
            ask->setTextValue("Box");
            ask->accept();
        }
        QString box = join(nf, "Box");
        bool moved = wait_for([&]() {
            return isfile(join(box, "a.txt")) && isfile(join(box, "b.txt")) && isfile(join(box, "sub/in.txt")) &&
                   !lexists(join(nf, "a.txt")) && !lexists(join(nf, "sub"));
        }, 10000);
        check(asked && moved, "New Folder with Selection asks for a name in a free window (a free “New Folder” "
                              "offered) and moves every selected item into the new folder beside them");
        wait_for([&]() { return undo::label() == "New Folder with Selection"; }, 3000);
        check(undo::label() == "New Folder with Selection" &&
                  undo_and_wait(w, [&]() { return isfile(join(nf, "a.txt")) && isdir(join(nf, "sub")) && !lexists(box); }),
              "Undo puts the items back where they were and removes the folder it made");

        write_text(join(nf, "Taken"), "keep me");
        w->move_into_new({join(nf, "a.txt")}, nf, "Taken");
        wait_for([&]() { return (ask = shown_window<QInputDialog>()) != nullptr; });
        bool again = ask && ask->textValue() == "Taken" && ask->labelText().contains("already");
        if (ask)
            ask->reject();
        spin(300);
        check(again && text_of(join(nf, "Taken")) == "keep me" && isfile(join(nf, "a.txt")),
              "a taken name isn't replaced: the name window comes back with it kept, and nothing moves");

        // a folder can't move to another parent without write permission on it: that one fails, the rest move
        ::chmod(enc(join(nf, "sub")).constData(), 0555);
        w->move_into_new(items, nf, "Part");
        QString part = join(nf, "Part");
        bool partway = wait_for([&]() { return isfile(join(part, "a.txt")) && isfile(join(part, "b.txt")); }, 10000);
        wait_for([]() { return TaskBoard::instance()->mine().isEmpty(); });   // it has tried sub too, and ended
        ::chmod(enc(join(nf, "sub")).constData(), 0755);
        check(partway && isdir(join(nf, "sub")) && isfile(join(nf, "sub/in.txt")) && !lexists(join(part, "sub")) &&
                  isdir(part),
              "a move failing part-way keeps everything: what moved stays in the new folder, the rest where it was");

        // Undo removes the folder it made only once it's empty: with something else put in it meanwhile, both stay
        // (::rmdir there was util::rmdir, which threw on a folder that isn't empty: a crash)
        make(P("mi/box/item.txt"), "i");
        make(P("mi/box/other.txt"), "o");
        undo::record("move_into", "New Folder with Selection", {{P("mi/box"), QString()}, {P("mi/item.txt"), P("mi/box/item.txt")}});
        check(undo_and_wait(w, [&]() { return isfile(P("mi/item.txt")); }) && isfile(P("mi/box/other.txt")),
              "undoing New Folder with Selection keeps the folder when something else is in it now (no crash)");
    }
    finish();
}
