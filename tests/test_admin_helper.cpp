// The admin helper (src/admin_helper.cpp), the part of Kestrel that runs as root: its operations, the folders it must
// never delete or replace, and symlinks. It runs here as the normal user (no pkexec) and gets its requests over its
// pipe, as Kestrel sends them. Paths it must refuse are ones that don't exist (/kestrel-test-none), so a slip can't
// touch anything real. A "victim" folder stands for a system folder: requests that reach it through a symlink must be
// refused, and it must stay unchanged.
#include "common.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>

#include <cstdio>
#include <csignal>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <atomic>
#include <thread>

using namespace test;
using namespace util;

class Helper {
public:
    bool start()
    {
        p.start(join(dirname(QString::fromLocal8Bit(qgetenv("KES_CXX"))), "kes-admin-helper"), {});
        return p.waitForStarted(5000) && next_reply(-1).value("hello").toBool();
    }

    // send a request; its final reply ({"ok": …}), skipping progress
    QJsonObject call(QJsonObject req, int ms = 20000)
    {
        qint64 id = send(req);
        return reply(id, ms);
    }

    qint64 send(QJsonObject req)
    {
        qint64 id = next_id++;
        req["id"] = id;
        p.write(QJsonDocument(req).toJson(QJsonDocument::Compact) + "\n");
        p.waitForBytesWritten(5000);
        return id;
    }

    void cancel(qint64 id)
    {
        p.write(QJsonDocument(QJsonObject{{"op", "cancel"}, {"id", id}}).toJson(QJsonDocument::Compact) + "\n");
        p.waitForBytesWritten(5000);
    }

    QJsonObject reply(qint64 id, int ms = 20000)
    {
        for (;;) {
            QJsonObject r = next_reply(id, ms);
            if (r.isEmpty() || r.contains("ok"))
                return r;
        }
    }

    // the next message for a request: a progress report ({"progress": [done, total, text]}) or its final reply
    QJsonObject next(qint64 id, int ms = 20000) { return next_reply(id, ms); }

    // close its input, as when the session ends; true if it then exits
    bool stop(int ms = 5000)
    {
        p.closeWriteChannel();
        return p.waitForFinished(ms);
    }

private:
    QJsonObject next_reply(qint64 id, int ms = 20000)
    {
        for (;;) {
            int nl = buf.indexOf('\n');
            if (nl >= 0) {
                QJsonObject r = QJsonDocument::fromJson(buf.left(nl)).object();
                buf.remove(0, nl + 1);
                if (id < 0 || r.value("id").toVariant().toLongLong() == id)
                    return r;
                continue;
            }
            if (!p.waitForReadyRead(ms))
                return QJsonObject();
            buf += p.readAllStandardOutput();
        }
    }

    QProcess p;
    QByteArray buf;
    qint64 next_id = 1;
};

static bool ok(const QJsonObject &r) { return r.value("ok").toBool(); }
static bool refused(const QJsonObject &r) { return !ok(r) && r.value("error").toString().contains("refusing"); }

static void write_file(const QString &p, const QByteArray &data = "x")
{
    QFile f(p);
    f.open(QIODevice::WriteOnly);
    f.write(data);
}

static int mode_of(const QString &p)
{
    struct stat st;
    return lstat(p.toLocal8Bit().constData(), &st) == 0 ? int(st.st_mode & 07777) : -1;
}

static ino_t inode_of(const QString &p)
{
    struct stat st;
    return lstat(p.toLocal8Bit().constData(), &st) == 0 ? st.st_ino : 0;
}

static bool is_link(const QString &p)
{
    struct stat st;
    return lstat(p.toLocal8Bit().constData(), &st) == 0 && S_ISLNK(st.st_mode);
}

// every name under a folder, with its permissions: to see that a folder is unchanged
static QStringList snapshot(const QString &dir)
{
    QStringList out;
    QDirIterator it(dir, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        QString p = it.next();
        out << QString("%1 %2").arg(p.mid(dir.size()), QString::number(mode_of(p), 8));
    }
    out.sort();
    return out;
}

static void make_tree(const QString &root, int dirs, int files)
{
    QDir().mkpath(root);
    for (int d = 0; d < dirs; ++d) {
        QString sub = join(root, QString("d%1").arg(d));
        QDir().mkpath(sub);
        for (int f = 0; f < files; ++f)
            write_file(join(sub, QString("f%1").arg(f)));
    }
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QString T = join(HOME(), "t");
    const QString W = join(T, "work");
    const QString victim = join(T, "victim");   // stands for a system folder
    const QString link = join(T, "link");       // → victim
    auto reset_victim = [&]() {   // as it was, so each check starts from the same victim folder
        QDir(victim).removeRecursively();
        QDir().mkpath(join(victim, "sub"));
        write_file(join(victim, "keep"), "keep");
        chmod(join(victim, "keep").toLocal8Bit().constData(), 0644);
    };
    QDir().mkpath(W);
    reset_victim();
    symlink(victim.toLocal8Bit().constData(), link.toLocal8Bit().constData());
    const QStringList before = snapshot(victim);
    auto victim_intact = [&]() { return snapshot(victim) == before && read_file(join(victim, "keep")) == "keep"; };

    Helper h;
    check(h.start(), "the helper starts and says hello");

    // -- a file system without RENAME_NOREPLACE or hard links (an LTFS tape: link() fails with EPERM): the helper still
    // claims new names, checking they're free and renaming (copy, write and copyfile used to fail there, as root too)
    {
        qputenv("KESTREL_TEST_NO_LINK", "1");
        Helper nl;
        bool started = nl.start();
        qunsetenv("KESTREL_TEST_NO_LINK");
        QString d = join(W, "nolink");
        makedirs(d, true);
        write_text(join(d, "src.txt"), "source");
        bool works = started && ok(nl.call({{"op", "copy"}, {"src", join(d, "src.txt")}, {"dst", join(d, "copied.txt")}})) &&
                     ok(nl.call({{"op", "write"}, {"path", join(d, "written.txt")}, {"text", "w"}})) &&
                     ok(nl.call({{"op", "copyfile"}, {"src", join(d, "src.txt")}, {"dst", join(d, "cf.txt")}}));
        bool refuses = !ok(nl.call({{"op", "write"}, {"path", join(d, "copied.txt")}, {"text", "other"}}));
        bool parts = false;
        for (const QString &n : QDir(d).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot))
            parts = parts || n.startsWith(".kes-");
        check(works && refuses && read_file(join(d, "copied.txt")) == "source" && read_file(join(d, "written.txt")) == "w" &&
                  read_file(join(d, "cf.txt")) == "source" && !parts,
              "on a file system without hard links or RENAME_NOREPLACE (as LTFS), copy, write and copyfile make new "
              "files, a taken name is still refused, and no part file is left");
    }

    // -- the operations
    check(ok(h.call({{"op", "mkdir"}, {"path", join(W, "a/b/c")}})) && isdir(join(W, "a/b/c")),
          "mkdir makes a folder and its missing parents");
    bool made = ok(h.call({{"op", "touch"}, {"path", join(W, "t.txt")}})) &&
                ok(h.call({{"op", "write"}, {"path", join(W, "w.txt")}, {"text", "hello"}, {"mode", 0600}}));
    check(made && QFile::exists(join(W, "t.txt")) && read_file(join(W, "w.txt")) == "hello" &&
              mode_of(join(W, "w.txt")) == 0600,
          "touch and write make new files (write sets the mode)");
    check(!ok(h.call({{"op", "touch"}, {"path", join(W, "w.txt")}})) &&
              !ok(h.call({{"op", "write"}, {"path", join(W, "w.txt")}, {"text", "other"}})) &&
              read_file(join(W, "w.txt")) == "hello",
          "touch and write refuse an existing file");
    check(ok(h.call({{"op", "copyfile"}, {"src", join(W, "w.txt")}, {"dst", join(W, "c.txt")}})) &&
              read_file(join(W, "c.txt")) == "hello" &&
              !ok(h.call({{"op", "copyfile"}, {"src", join(W, "t.txt")}, {"dst", join(W, "c.txt")}})),
          "copyfile copies a file and won't overwrite one");

    // what the helper makes gets the owner of the folder it's made in (run as root: the user's in their home), not
    // the helper's. Seen here through the group: a folder given another of the user's groups
    {
        gid_t groups[256];
        int n = getgroups(256, groups);
        gid_t other = getegid();
        for (int i = 0; i < n; ++i)
            if (groups[i] != getegid())
                other = groups[i];
        if (other == getegid()) {
            skip("new items get the folder's owner (the user has no other group)");
        } else {
            QString own = join(W, "own"), src = join(W, "own-src.txt");
            QDir().mkpath(own);
            (void)!chown(own.toLocal8Bit().constData(), -1, other);
            write_file(src, "s");
            chmod(src.toLocal8Bit().constData(), 02755);
            make_tree(join(W, "own-tree"), 1, 1);
            bool done = ok(h.call({{"op", "copy"}, {"src", src}, {"dst", join(own, "copy.txt")}})) &&
                        ok(h.call({{"op", "copy"}, {"src", join(W, "own-tree")}, {"dst", join(own, "tree")}})) &&
                        ok(h.call({{"op", "mkdir"}, {"path", join(own, "new/sub")}})) &&
                        ok(h.call({{"op", "touch"}, {"path", join(own, "t.txt")}})) &&
                        ok(h.call({{"op", "write"}, {"path", join(own, "w.txt")}, {"text", "w"}})) &&
                        ok(h.call({{"op", "copyfile"}, {"src", src}, {"dst", join(own, "cf.txt")}})) &&
                        ok(h.call({{"op", "symlink"}, {"target", "t.txt"}, {"link", join(own, "l")}}));
            bool all = done;
            for (const QString &name : {"copy.txt", "tree", "tree/d0", "tree/d0/f0", "new", "new/sub", "t.txt", "w.txt",
                                        "cf.txt", "l"}) {
                struct stat st;
                all = all && lstat(join(own, name).toLocal8Bit().constData(), &st) == 0 && st.st_gid == other;
            }
            check(all, "copies, new folders (and the parents made for them), files and links get the folder's group (the "
                       "owner as root: tests/check_package.sh)");
            check(done && mode_of(join(own, "copy.txt")) == 0755,
                  "a copy given another group loses its set-group-ID bit");
        }
    }

    QString tree = join(W, "tree");
    make_tree(tree, 2, 2);
    symlink(victim.toLocal8Bit().constData(), join(tree, "to-victim").toLocal8Bit().constData());
    bool copied = ok(h.call({{"op", "copy"}, {"src", tree}, {"dst", join(W, "tree2")}}));
    check(copied && QFile::exists(join(W, "tree2/d1/f1")) && is_link(join(W, "tree2/to-victim")) &&
              QFile::symLinkTarget(join(W, "tree2/to-victim")) == victim && victim_intact(),
          "copy copies a folder tree, and symlinks in it as links");
    // extended attributes, when Kestrel asks for them ("xattrs": Preferences → Files → Copying), on files and folders
    {
        QString xs = join(W, "xsrc");
        QDir().mkpath(xs);
        write_file(join(xs, "f.txt"));
        auto xattr_of = [](const QString &path, const char *name) {
            char buf[256];
            ssize_t n = ::getxattr(path.toLocal8Bit().constData(), name, buf, sizeof buf);
            return n < 0 ? QByteArray() : QByteArray(buf, n);
        };
        if (::setxattr(join(xs, "f.txt").toLocal8Bit().constData(), "user.kestrel.test", "v", 1, 0) == 0 &&
            ::setxattr(xs.toLocal8Bit().constData(), "user.kestrel.dir", "d", 1, 0) == 0) {
            QJsonObject with = h.call({{"op", "copy"}, {"src", xs}, {"dst", join(W, "xwith")}, {"xattrs", true}});
            QJsonObject without = h.call({{"op", "copy"}, {"src", xs}, {"dst", join(W, "xwithout")}});
            check(ok(with) && xattr_of(join(W, "xwith/f.txt"), "user.kestrel.test") == "v" &&
                      xattr_of(join(W, "xwith"), "user.kestrel.dir") == "d" && !with.contains("xattrs_left_out") && ok(without) &&
                      xattr_of(join(W, "xwithout/f.txt"), "user.kestrel.test").isEmpty(),
                  "copy keeps a file's and a folder's extended attributes when asked (\"xattrs\"), and not otherwise");
        } else {
            skip("copying extended attributes (this file system takes no user.* attributes)");
        }
    }
    check(ok(h.call({{"op", "move"}, {"src", join(W, "tree2")}, {"dst", join(W, "tree3")}})) &&
              !QFile::exists(join(W, "tree2")) && QFile::exists(join(W, "tree3/d0/f0")),
          "move moves a folder");
    // the same entry as source and destination: the helper must notice (its "replace the destination" step would
    // delete the source), whatever Kestrel sends
    auto contents = [](const QString &root) {   // names and file contents
        QStringList out;
        QDirIterator it(root, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            QString f = it.next();
            out << relpath(f, root) + "=" + (QFileInfo(f).isFile() ? QString::fromUtf8(read_file(f)) : QString());
        }
        out.sort();
        return out;
    };
    write_file(join(W, "self.txt"), "mine");
    QStringList tree_before = contents(join(W, "tree3"));
    h.call({{"op", "move"}, {"src", join(W, "self.txt")}, {"dst", join(W, "self.txt")}});
    h.call({{"op", "copy"}, {"src", join(W, "self.txt")}, {"dst", join(W, "self.txt")}});
    h.call({{"op", "move"}, {"src", join(W, "tree3")}, {"dst", join(W, "tree3")}});
    h.call({{"op", "copy"}, {"src", join(W, "tree3")}, {"dst", join(W, "tree3")}});
    h.call({{"op", "copy"}, {"src", join(W, "tree3")}, {"dst", join(W, "tree3")}, {"merge", true}});
    check(read_file(join(W, "self.txt")) == "mine" && !tree_before.isEmpty() && contents(join(W, "tree3")) == tree_before,
          "moving or copying a file or folder onto itself leaves it as it was");
    // a merge replaces nothing unless Kestrel says the user chose to ("clash": "replace"): a file whose name is taken
    // goes beside it as name-(n).ext, a folder of that name is merged into; "resume" leaves the copy made before
    {
        auto put = [](const QString &p, const QByteArray &d) {
            QDir().mkpath(dirname(p));
            write_file(p, d);
        };
        put(join(W, "mg/src/a.txt"), "new a");
        put(join(W, "mg/src/sub/s.txt"), "new s");
        put(join(W, "mg/src/only.txt"), "only");
        put(join(W, "mg/dst/a.txt"), "old a");
        put(join(W, "mg/dst/a-(1).txt"), "old a1");
        put(join(W, "mg/dst/sub/s.txt"), "old s");
        bool merged = ok(h.call({{"op", "copy"}, {"src", join(W, "mg/src")}, {"dst", join(W, "mg/dst")}, {"merge", true}}));
        check(merged && read_file(join(W, "mg/dst/a.txt")) == "old a" && read_file(join(W, "mg/dst/a-(1).txt")) == "old a1" &&
                  read_file(join(W, "mg/dst/a-(2).txt")) == "new a" && read_file(join(W, "mg/dst/sub/s.txt")) == "old s" &&
                  read_file(join(W, "mg/dst/sub/s-(1).txt")) == "new s" && read_file(join(W, "mg/dst/only.txt")) == "only",
              "a merge (no \"clash\" given) replaces nothing: a taken name gets the next free name-(n).ext, folders "
              "are merged into");
        QStringList before = contents(join(W, "mg/dst"));
        bool resumed = ok(h.call({{"op", "copy"}, {"src", join(W, "mg/src")}, {"dst", join(W, "mg/dst")}, {"merge", true},
                                  {"clash", "resume"}}));
        check(resumed && contents(join(W, "mg/dst")) == before,
              "a resumed merge leaves the copies made before as they are, and adds no second copy of them");
        put(join(W, "mg/src/a.txt"), "newer a");
        bool replaced = ok(h.call({{"op", "copy"}, {"src", join(W, "mg/src")}, {"dst", join(W, "mg/dst")}, {"merge", true},
                                   {"clash", "replace"}}));
        check(replaced && read_file(join(W, "mg/dst/a.txt")) == "newer a" && read_file(join(W, "mg/dst/sub/s.txt")) == "new s" &&
                  !QFile::exists(join(W, "mg/dst/a-(3).txt")),
              "a merge with \"clash\": \"replace\" replaces files with the same names");
        QDir(join(W, "mg")).removeRecursively();
    }
    // "clash": "hash" (Kestrel's merge by contents): an identical file isn't copied; a different one goes beside as
    // name-(last 4 hex digits of its SHA-256).ext; a move leaves the identical originals (and their folders) in place
    // and names them in "identical", for Kestrel to put in the user's trash
    {
        auto put = [](const QString &p, const QByteArray &d) {
            QDir().mkpath(dirname(p));
            write_file(p, d);
        };
        auto tail = [](const QByteArray &d) {
            return QString::fromLatin1(QCryptographicHash::hash(d, QCryptographicHash::Sha256).toHex().right(4));
        };
        put(join(W, "hs/src/same.txt"), "same");
        put(join(W, "hs/src/sub/deep.txt"), "deep, same");
        put(join(W, "hs/src/diff.txt"), "the source's");
        put(join(W, "hs/src/new.txt"), "new");
        put(join(W, "hs/dst/same.txt"), "same");
        put(join(W, "hs/dst/sub/deep.txt"), "deep, same");
        put(join(W, "hs/dst/diff.txt"), "someone else's");
        QString hashed = join(W, "hs/dst/diff-(" + tail("the source's") + ").txt");
        bool copied = ok(h.call({{"op", "copy"}, {"src", join(W, "hs/src")}, {"dst", join(W, "hs/dst")}, {"merge", true},
                                 {"clash", "hash"}}));
        QStringList after_copy = contents(join(W, "hs/dst"));
        check(copied && read_file(join(W, "hs/dst/diff.txt")) == "someone else's" && read_file(hashed) == "the source's" &&
                  read_file(join(W, "hs/dst/new.txt")) == "new" && after_copy.size() == 6 &&
                  !QFile::exists(join(W, "hs/dst/same-(" + tail("same") + ").txt")),
              "a merge with \"clash\": \"hash\" leaves out identical files, puts a different one beside as "
              "name-(hash).ext (" + after_copy.join(", ") + ")");
        QJsonObject moved = h.call({{"op", "move"}, {"src", join(W, "hs/src")}, {"dst", join(W, "hs/dst")},
                                    {"merge", true}, {"clash", "hash"}});
        QStringList left;
        for (const QJsonValue &v : moved.value("identical").toArray())
            left << v.toString();
        left.sort();
        QStringList want = {join(W, "hs/src/diff.txt"), join(W, "hs/src/new.txt"), join(W, "hs/src/same.txt"),
                            join(W, "hs/src/sub/deep.txt")};
        check(ok(moved) && left == want && contents(join(W, "hs/dst")) == after_copy &&
                  read_file(join(W, "hs/src/sub/deep.txt")) == "deep, same",
              "a move with \"clash\": \"hash\", everything already there: nothing added, the originals left in place "
              "and named in \"identical\" (" + left.join(", ") + ")");
        QDir(join(W, "hs")).removeRecursively();
    }
    QJsonObject into_move = h.call({{"op", "move"}, {"src", join(W, "tree3")}, {"dst", join(W, "tree3/d0/in")}}, 10000);
    QJsonObject into_copy = h.call({{"op", "copy"}, {"src", join(W, "tree3")}, {"dst", join(W, "tree3/d0/in")}}, 10000);
    check(!into_move.isEmpty() && !ok(into_move) && !into_copy.isEmpty() && !ok(into_copy) &&
              contents(join(W, "tree3")) == tree_before,
          "moving or copying a folder into itself is refused, and the folder is left as it was");
    // a merge into a folder that contains the source (x/1/1 into x/1): a subfolder named like the source would be
    // merged into the source itself, which the move then deletes with the files just put there
    QDir().mkpath(join(W, "anc/1/1/1"));
    write_file(join(W, "anc/1/1/img.jpg"), "outer");
    write_file(join(W, "anc/1/1/1/pic.jpg"), "inner");
    QJsonObject anc_move = h.call({{"op", "move"}, {"src", join(W, "anc/1/1")}, {"dst", join(W, "anc/1")}, {"merge", true}}, 10000);
    QJsonObject anc_copy = h.call({{"op", "copy"}, {"src", join(W, "anc/1/1")}, {"dst", join(W, "anc/1")}, {"merge", true}}, 10000);
    check(!anc_move.isEmpty() && !ok(anc_move) && !anc_copy.isEmpty() && !ok(anc_copy) &&
              read_file(join(W, "anc/1/1/img.jpg")) == "outer" && read_file(join(W, "anc/1/1/1/pic.jpg")) == "inner" &&
              !QFile::exists(join(W, "anc/1/img.jpg")),
          "merging a folder into a folder that contains it is refused, and nothing is copied or moved");
    write_file(join(W, "hl-a"), "linked");
    (void)!::link(enc(join(W, "hl-a")).constData(), enc(join(W, "hl-b")).constData());
    h.call({{"op", "move"}, {"src", join(W, "hl-a")}, {"dst", join(W, "hl-b")}});
    check(read_file(join(W, "hl-b")) == "linked", "moving a file onto a hard link to it keeps the file");

    // -- replacing: what's replaced stays as it was until the new one is complete (a failure, a cancel or the session
    // ending leaves it, and no half-made copy); a folder is swapped in whole
    auto leftovers = [&]() {   // half-made copies (".kes-….part") anywhere in W
        QStringList out;
        QDirIterator it(W, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            QString f = it.next();
            if (basename(f).startsWith(".kes-"))
                out << f;
        }
        return out;
    };
    write_file(join(W, "big6"), QByteArray(6 << 20, 'b'));
    write_file(join(W, "conf.txt"), "original");
    QDir().mkpath(join(W, "newdir"));
    write_file(join(W, "newdir/a.txt"), "a");
    write_file(join(W, "newdir/big"), QByteArray(6 << 20, 'n'));
    QDir().mkpath(join(W, "olddir"));
    write_file(join(W, "olddir/keep.txt"), "keep");
    QStringList old_before = contents(join(W, "olddir"));
    {
        // a helper whose writes fail past 1 MB (EFBIG), as on a full disk: limits pass to the program it starts
        Helper small;
        struct rlimit old_lim, lim;
        ::getrlimit(RLIMIT_FSIZE, &old_lim);
        lim = old_lim;
        lim.rlim_cur = 1 << 20;
        auto old_handler = ::signal(SIGXFSZ, SIG_IGN);
        ::setrlimit(RLIMIT_FSIZE, &lim);
        bool started = small.start();
        ::setrlimit(RLIMIT_FSIZE, &old_lim);
        ::signal(SIGXFSZ, old_handler);
        QJsonObject file_r = small.call({{"op", "copy"}, {"src", join(W, "big6")}, {"dst", join(W, "conf.txt")}});
        QJsonObject dir_r = small.call({{"op", "copy"}, {"src", join(W, "newdir")}, {"dst", join(W, "olddir")}});
        small.stop();
        check(started && !file_r.isEmpty() && !ok(file_r) && read_file(join(W, "conf.txt")) == "original" &&
                  leftovers().isEmpty(),
              "replacing a file: a write that fails part-way (a full disk) keeps the old file, and leaves no "
              "half-made copy");
        check(!dir_r.isEmpty() && !ok(dir_r) && contents(join(W, "olddir")) == old_before && leftovers().isEmpty(),
              "replacing a folder: a failure part-way keeps the old folder as it was, and leaves no half-made copy");
    }
    // part-way, however fast the disk: a helper started with KESTREL_TEST_COPY_HOLD holds each copy after its first
    // piece while the hold file is there (and says so with <hold>.reached), still answering a cancel
    write_file(join(W, "huge"), "x");
    ::truncate(enc(join(W, "huge")).constData(), qint64(16) << 20);   // (sparse) more than the helper's 1 MB piece
    QString hold = home_path("copy-hold");
    auto hold_next = [&]() {
        write_file(hold, "h");
        QFile::remove(hold + ".reached");
    };
    auto reached = [&]() { return wait_for([&]() { return exists(hold + ".reached"); }); };
    auto holding = [&](Helper &x) {
        qputenv("KESTREL_TEST_COPY_HOLD", enc(hold));
        bool up = x.start();
        qunsetenv("KESTREL_TEST_COPY_HOLD");
        return up;
    };
    Helper held;
    bool held_up = holding(held);
    {
        hold_next();
        qint64 id = held.send({{"op", "copy"}, {"src", join(W, "huge")}, {"dst", join(W, "conf.txt")}});
        QJsonObject m = held.next(id);
        QJsonArray pr = m.value("progress").toArray();
        bool partway = !pr.isEmpty() && pr[0].toDouble() > 0 && pr[0].toDouble() < pr[1].toDouble() / 2;
        bool at = reached();
        held.cancel(id);
        QJsonObject r = held.reply(id);
        QFile::remove(hold);
        check(held_up && at && partway && r.value("cancelled").toBool() && read_file(join(W, "conf.txt")) == "original" &&
                  leftovers().isEmpty(),
              "a large file's copy reports its bytes as it goes, and a cancel stops it part-way, keeping the file it "
              "was replacing and no half-made copy");
    }
    {
        hold_next();
        Helper ending;
        bool started = holding(ending);
        qint64 id = ending.send({{"op", "copy"}, {"src", join(W, "huge")}, {"dst", join(W, "conf.txt")}});
        bool partway = !ending.next(id).value("progress").toArray().isEmpty() && reached();
        bool exited = ending.stop();
        QFile::remove(hold);
        check(started && partway && exited && read_file(join(W, "conf.txt")) == "original" && leftovers().isEmpty(),
              "ending the admin session part-way through a copy stops it, keeping the file it was replacing and no "
              "half-made copy");
    }
    {
        // "replace": false (a destination that was free when Kestrel planned the job): one another program saves
        // meanwhile is kept and the copy fails with a conflict; one that's there already is never replaced
        QString fresh = join(W, "fresh.bin"), mid = join(W, "mid.bin");
        write_file(mid, "m");
        ::truncate(enc(mid).constData(), qint64(16) << 20);   // (sparse)
        hold_next();
        qint64 id = held.send({{"op", "copy"}, {"src", mid}, {"dst", fresh}, {"replace", false}});
        bool partway = !held.next(id).value("progress").toArray().isEmpty() && reached();
        write_file(fresh, "theirs");
        QFile::remove(hold);
        QJsonObject r = held.reply(id, 60000);
        QJsonObject taken = h.call({{"op", "copy"}, {"src", join(W, "w.txt")}, {"dst", join(W, "conf.txt")}, {"replace", false}});
        QJsonObject moved = h.call({{"op", "move"}, {"src", join(W, "w.txt")}, {"dst", join(W, "conf.txt")}, {"replace", false}});
        check(held_up && partway && !r.isEmpty() && !ok(r) && r.value("error").toString().contains("appeared") &&
                  read_file(fresh) == "theirs" && !ok(taken) && !ok(moved) && read_file(join(W, "conf.txt")) == "original" &&
                  read_file(join(W, "w.txt")) == "hello" && leftovers().isEmpty(),
              "a copy or move to a new name keeps a file another program saves there meanwhile (or had saved), and says so");
        QFile::remove(fresh);
        QFile::remove(mid);
    }
    held.stop();
    QFile::remove(hold + ".reached");
    QFile::remove(join(W, "huge"));
    QDir().mkpath(join(W, "mvsrc"));
    write_file(join(W, "mvsrc/moved.txt"), "moved");
    QDir().mkpath(join(W, "mvdst"));
    write_file(join(W, "mvdst/old.txt"), "old");
    bool copied_over = ok(h.call({{"op", "copy"}, {"src", join(W, "newdir")}, {"dst", join(W, "olddir")}}));
    bool moved_over = ok(h.call({{"op", "move"}, {"src", join(W, "mvsrc")}, {"dst", join(W, "mvdst")}}));
    check(copied_over && contents(join(W, "olddir")) == contents(join(W, "newdir")) && moved_over &&
              !QFile::exists(join(W, "mvsrc")) && contents(join(W, "mvdst")) == QStringList{"moved.txt=moved"} &&
              leftovers().isEmpty(),
          "copying or moving a folder onto another replaces it whole: the old contents are gone, nothing is left "
          "behind");
    write_file(join(W, "r1"));
    check(ok(h.call({{"op", "rename"}, {"src", join(W, "r1")}, {"dst", join(W, "r2")}})) &&
              QFile::exists(join(W, "r2")) &&
              !ok(h.call({{"op", "rename"}, {"src", join(W, "r2")}, {"dst", join(W, "c.txt")}})) &&
              read_file(join(W, "c.txt")) == "hello",
          "rename renames, and won't replace an existing name");
    check(ok(h.call({{"op", "symlink"}, {"target", "w.txt"}, {"link", join(W, "sl")}})) &&
              QFile::symLinkTarget(join(W, "sl")) == join(W, "w.txt") &&
              ok(h.call({{"op", "hardlink"}, {"target", join(W, "w.txt")}, {"link", join(W, "hl")}})) &&
              inode_of(join(W, "hl")) == inode_of(join(W, "w.txt")) && read_file(join(W, "hl")) == "hello",
          "symlink and hardlink make links");
    QJsonObject other = h.call({{"op", "hardlink"}, {"target", "/etc/hostname"}, {"link", join(W, "not-mine")}});
    check(!ok(other) && other.value("error").toString().contains("isn't yours") && !QFile::exists(join(W, "not-mine")),
          "hardlink refuses a file that isn't the user's (the helper's own rule, before the kernel's)");
    check(ok(h.call({{"op", "chmod"}, {"path", join(W, "c.txt")}, {"mode", 0640}})) && mode_of(join(W, "c.txt")) == 0640,
          "chmod changes permissions");
    check(ok(h.call({{"op", "delete"}, {"path", join(W, "tree3")}})) && !QFile::exists(join(W, "tree3")),
          "delete removes a folder tree");
    check(ok(h.call({{"op", "delete"}, {"path", tree}})) && !QFile::exists(tree) && victim_intact(),
          "deleting a tree with a symlink inside removes the link, not what it points to");
    symlink(victim.toLocal8Bit().constData(), join(W, "lone-link").toLocal8Bit().constData());
    check(ok(h.call({{"op", "delete"}, {"path", join(W, "lone-link")}})) && !is_link(join(W, "lone-link")) &&
              victim_intact(),
          "deleting a symlink removes the link only");
    make_tree(join(W, "big"), 20, 100);
    qint64 id = h.send({{"op", "copy"}, {"src", join(W, "big")}, {"dst", join(W, "big2")}});
    h.cancel(id);
    check(h.reply(id).value("cancelled").toBool(), "a running job can be cancelled");

    // -- paths
    check(!ok(h.call({{"op", "delete"}, {"path", "relative/x"}})) &&
              h.call({{"op", "delete"}, {"path", "relative/x"}}).value("error").toString().contains("absolute"),
          "relative paths are refused");

    // -- folders that are never deleted or replaced (paths that don't exist: refused, not "not found")
    const QStringList top = {"/kestrel-test-none", "/home/kestrel-test-none"};
    bool all = true;
    for (const QString &p : top)
        all = all && refused(h.call({{"op", "delete"}, {"path", p}}));
    check(all, "top-level and home folders can't be deleted");
    all = true;
    for (const QString &p : top)
        all = all && refused(h.call({{"op", "copy"}, {"src", join(W, "c.txt")}, {"dst", p}})) &&
              refused(h.call({{"op", "move"}, {"src", join(W, "c.txt")}, {"dst", p}}));
    check(all && QFile::exists(join(W, "c.txt")), "...or replaced by a copy or move");
    all = true;
    for (const QString &p : top)
        all = all && refused(h.call({{"op", "move"}, {"src", p}, {"dst", join(W, "moved")}}));
    check(all, "...or moved away");
    all = true;
    for (const QString &p : top)
        all = all && refused(h.call({{"op", "rename"}, {"src", p}, {"dst", join(W, "renamed")}}));
    check(all, "...or renamed");
    all = true;
    for (const QString &p : top)
        all = all && refused(h.call({{"op", "chmod"}, {"path", p}, {"mode", 0777}}));
    check(all, "...or have their permissions changed");

    // -- symlinks in the path: refused, and the victim folder stays as it was
    reset_victim();
    check(!ok(h.call({{"op", "mkdir"}, {"path", join(link, "new/deeper")}})) && victim_intact(),
          "mkdir through a symlinked folder is refused");
    reset_victim();
    check(!ok(h.call({{"op", "touch"}, {"path", join(link, "t")}})) &&
              !ok(h.call({{"op", "write"}, {"path", join(link, "w")}, {"text", "x"}})) &&
              !ok(h.call({{"op", "copyfile"}, {"src", join(W, "c.txt")}, {"dst", join(link, "c")}})) && victim_intact(),
          "new files through a symlinked folder are refused (touch, write, copyfile)");
    reset_victim();
    check(!ok(h.call({{"op", "symlink"}, {"target", "/"}, {"link", join(link, "s")}})) &&
              !ok(h.call({{"op", "hardlink"}, {"target", join(W, "c.txt")}, {"link", join(link, "h")}})) &&
              victim_intact(),
          "links through a symlinked folder are refused (symlink, hardlink)");
    reset_victim();
    check(!ok(h.call({{"op", "delete"}, {"path", join(link, "keep")}})) && victim_intact(),
          "delete through a symlinked folder is refused");
    reset_victim();
    check(!ok(h.call({{"op", "copy"}, {"src", join(W, "c.txt")}, {"dst", join(link, "keep")}})) &&
              !ok(h.call({{"op", "move"}, {"src", join(W, "w.txt")}, {"dst", join(link, "keep")}})) && victim_intact(),
          "copy or move into a symlinked folder is refused");
    reset_victim();
    check(!ok(h.call({{"op", "rename"}, {"src", join(link, "keep")}, {"dst", join(W, "out")}})) && victim_intact(),
          "rename out of a symlinked folder is refused");
    reset_victim();
    check(!ok(h.call({{"op", "chmod"}, {"path", join(link, "keep")}, {"mode", 0777}})) && victim_intact(),
          "chmod through a symlinked folder is refused");
    reset_victim();
    symlink(join(victim, "keep").toLocal8Bit().constData(), join(W, "to-keep").toLocal8Bit().constData());
    h.call({{"op", "chmod"}, {"path", join(W, "to-keep")}, {"mode", 0777}});
    check(victim_intact(), "chmod on a symlink doesn't change what it points to");

    // -- Kestrel's side: the user's own symlinked folders are resolved before the helper sees them
    QVariantMap args = admin::resolve_paths("delete", {{"path", join(link, "keep")}});
    QVariantMap whole = admin::resolve_paths("chmod", {{"path", join(W, "to-keep")}, {"mode", 0600}});
    check(args.value("path").toString() == join(victim, "keep") &&
              admin::resolve_paths("delete", {{"path", join(W, "to-keep")}}).value("path").toString() == join(W, "to-keep") &&
              whole.value("path").toString() == join(victim, "keep") && whole.value("mode").toInt() == 0600,
          "Kestrel resolves the user's own symlinked folders first (chmod: the whole path; a link itself otherwise)");

    // -- names that aren't valid UTF-8 go through as their bytes (base64 beside the text), not as lossy JSON text
    {
        QByteArray dir = util::enc(W) + "/odd\xff dir", file = dir + "/f\xfe.txt";
        ::mkdir(dir.constData(), 0755);
        write_text(util::dec(file.constData()), "x");
        QString file_q = util::dec(file.constData());
        auto send = [&](const QString &op, const QVariantMap &args) {
            QJsonObject req = QJsonObject::fromVariantMap(admin::resolve_paths(op, args));
            req["op"] = op;
            return h.call(req);
        };
        auto q = [](const QByteArray &bytes) { return util::dec(bytes.constData()); };
        QByteArray moved = dir + "/g\xfd.txt";
        QJsonObject renamed = send("rename", {{"src", file_q}, {"dst", q(moved)}});
        QJsonObject made = send("mkdir", {{"path", q(dir + "/sub\xfc")}});
        QJsonObject linked = send("symlink", {{"link", q(dir + "/ln")}, {"target", q("t\xfb")}});
        char target[64] = {};
        ssize_t tn = ::readlink((dir + "/ln").constData(), target, sizeof target - 1);
        struct stat st;
        check(ok(renamed) && ::lstat(moved.constData(), &st) == 0 && ::lstat(file.constData(), &st) != 0 && ok(made) &&
                  ::lstat((dir + "/sub\xfc").constData(), &st) == 0 && S_ISDIR(st.st_mode) && ok(linked) &&
                  QByteArray(target, int(std::max<ssize_t>(tn, 0))) == "t\xfb",
              "names that aren't valid UTF-8 (a folder, a file, a symlink's target) reach the helper byte for byte: "
              "rename, mkdir and symlink work on them (" + renamed.value("error").toString() + ")");
        QJsonObject as_text{{"op", "delete"}, {"path", q(moved)}};
        check(!ok(h.call(as_text)) && ::lstat(moved.constData(), &st) == 0,
              "...sent only as JSON text, such a name doesn't survive (so the bytes are needed)");
        QJsonObject nul{{"op", "mkdir"}, {"path", "/x"}, {"path_b64", QString::fromLatin1(QByteArray("/tmp/a\0b", 8).toBase64())}};
        check(!ok(h.call(nul)), "...a path with a NUL byte in it is refused");
    }

    // -- a folder swapped for a symlink while a delete runs: renameat2(RENAME_EXCHANGE) trades a folder in the tree
    // for a symlink to the victim (kept outside the tree) and back, in one step each, so the path always exists
    // (a race: the old helper loses it in some rounds, not all, so rounds run for a few seconds)
    std::atomic<bool> stop{false};
    bool safe = true;
    std::atomic<int> swaps{0};   // a swap that never happens (no RENAME_EXCHANGE here) would prove nothing
    QElapsedTimer clock;
    clock.start();
    for (int round = 0; clock.elapsed() < 4000 && safe; ++round) {
        reset_victim();
        QString race = join(T, QString("race%1").arg(round)), links = join(T, QString("links%1").arg(round));
        make_tree(race, 40, 5);
        QDir().mkpath(links);
        for (int d = 0; d < 40; ++d)
            symlink(victim.toLocal8Bit().constData(), join(links, QString("d%1").arg(d)).toLocal8Bit().constData());
        stop = false;
        std::thread swapper([&]() {
            while (!stop) {
                for (int d = 0; d < 40 && !stop; ++d) {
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
        h.call({{"op", "delete"}, {"path", race}});
        stop = true;
        swapper.join();
        safe = victim_intact();
    }
    check(safe && swaps > 0, QString("a folder swapped for a symlink during a delete doesn't let it delete outside the "
                                     "tree (%1 swaps)").arg(swaps > 0 ? "some" : "no"));

    h.stop();

    // -- onto a tape (a folder marked with KESTREL_TEST_SLOW, which the helper honours when not root): a new file is
    // written straight to its name, no part file; a replaced one still goes through a part; a failure leaves nothing
    {
        QString tape = join(T, "tape");
        QDir().mkpath(tape);
        write_file(join(W, "t.bin"), QByteArray(3 << 20, 't'));
        qputenv("KESTREL_TEST_SLOW", ("tape=" + tape).toUtf8());
        Helper th;
        bool started = th.start();
        QStringList fresh, replaced;
        QJsonObject r1, r2, r3;
        {
            DirWatch watch(tape);
            r1 = th.call({{"op", "copy"}, {"src", join(W, "t.bin")}, {"dst", join(tape, "t.bin")}, {"replace", false}});
            fresh = watch.events();
        }
        qint64 fresh_size = read_file(join(tape, "t.bin")).size();
        write_file(join(W, "t2.bin"), "new");
        {
            DirWatch watch(tape);
            r2 = th.call({{"op", "copy"}, {"src", join(W, "t2.bin")}, {"dst", join(tape, "t.bin")}});
            replaced = watch.events();
        }
        write_file(join(tape, "theirs.bin"), "theirs");
        r3 = th.call({{"op", "copy"}, {"src", join(W, "t2.bin")}, {"dst", join(tape, "theirs.bin")}, {"replace", false}});
        th.stop();
        check(started && ok(r1) && fresh == QStringList{"+t.bin"} && fresh_size == (3 << 20),
              "admin helper: a new file onto a tape is written under its own name, no part file (" + fresh.join(" ") + ")");
        check(ok(r2) && replaced.size() == 2 && replaced[0].startsWith("+.kes-") && replaced[1] == ">t.bin" &&
                  read_file(join(tape, "t.bin")) == "new",
              "...replacing a file there still goes through a part file (" + replaced.join(" ") + ")");
        check(!ok(r3) && read_file(join(tape, "theirs.bin")) == "theirs", "...and a name taken there is kept");

        Helper small;   // writes failing past 1 MB, as on a full tape
        struct rlimit old_lim, lim;
        ::getrlimit(RLIMIT_FSIZE, &old_lim);
        lim = old_lim;
        lim.rlim_cur = 1 << 20;
        auto old_handler = ::signal(SIGXFSZ, SIG_IGN);
        ::setrlimit(RLIMIT_FSIZE, &lim);
        bool small_started = small.start();
        ::setrlimit(RLIMIT_FSIZE, &old_lim);
        ::signal(SIGXFSZ, old_handler);
        QJsonObject full = small.call({{"op", "copy"}, {"src", join(W, "t.bin")}, {"dst", join(tape, "full.bin")}, {"replace", false}});
        small.stop();
        QStringList left;
        for (const QString &n : QDir(tape).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot))
            if (n.startsWith(".kes-") || n == "full.bin")
                left << n;
        check(small_started && !full.isEmpty() && !ok(full) && left.isEmpty(),
              "...and a write there that fails part-way leaves no half-written file under its name (" + left.join(", ") + ")");
        qunsetenv("KESTREL_TEST_SLOW");
    }

    // ---- readdev (Back Up Drive to Image): reads a block device and nothing else, into a FIFO of the user's
    {
        Helper rd;
        bool started = rd.start();
        QString f = join(W, "not-a-device.bin"), fifo = join(W, "image.fifo");
        write_file(f, "secret");
        ::mkfifo(fifo.toLocal8Bit().constData(), 0600);
        QJsonObject r1 = rd.call({{"op", "readdev"}, {"device", f}, {"fifo", fifo}}, 10000);
        QJsonObject r2 = rd.call({{"op", "readdev"}, {"device", "/dev/null"}, {"fifo", fifo}}, 10000);
        check(started && !ok(r1) && r1.value("error").toString().contains("not a block device") && !ok(r2) &&
                  r2.value("error").toString().contains("not a block device"),
              "readdev reads block devices only: a file, or /dev/null, is refused");
        QString blk;   // a block device this user can read, where the machine has one
        for (const QString &n : QDir("/dev").entryList(QDir::System | QDir::NoDotAndDotDot)) {
            struct stat st;
            QString p = "/dev/" + n;
            if (::stat(p.toLocal8Bit().constData(), &st) == 0 && S_ISBLK(st.st_mode) &&
                ::access(p.toLocal8Bit().constData(), R_OK) == 0) {
                blk = p;
                break;
            }
        }
        if (blk.isEmpty()) {
            skip("readdev writes only into a FIFO (no block device here this user can read)");
        } else {
            QString plain = join(W, "plain.out");
            write_file(plain, "");
            QJsonObject r3 = rd.call({{"op", "readdev"}, {"device", blk}, {"fifo", plain}}, 10000);
            check(!ok(r3) && r3.value("error").toString().contains("FIFO") && QFileInfo(plain).size() == 0,
                  "readdev writes only into a FIFO of the user's, never a file (" + blk + ")");
        }
        rd.stop();
    }

    // -- RAM disks: a tmpfs only on an empty folder of yours, unmounted only if it's a tmpfs of yours, and a mount unit
    // only for a path with nothing systemd would expand (all refused before anything is mounted or written)
    {
        QString full = join(W, "rd-full"), empty = join(W, "rd-empty");
        makedirs(full, true);
        makedirs(empty, true);
        write_file(join(full, "f.txt"), "f");
        Helper rh;   // (the main one has been stopped by now)
        check(rh.start(), "a helper for the RAM disk checks starts");
        auto error = [](const QJsonObject &r) { return r.value("ok").toBool() ? QString() : r.value("error").toString(); };
        QString not_empty = error(rh.call({{"op", "tmpfs_mount"}, {"path", full}, {"size_mb", 16}}));
        QString no_size = error(rh.call({{"op", "tmpfs_mount"}, {"path", empty}, {"size_mb", 0}}));
        QString huge = error(rh.call({{"op", "tmpfs_mount"}, {"path", empty}, {"size_mb", 1e12}}));
        QString not_ram = error(rh.call({{"op", "tmpfs_unmount"}, {"path", empty}}));
        QString percent = join(W, "rd-50%");
        makedirs(percent, true);
        QString expands = error(rh.call({{"op", "tmpfs_unit"}, {"path", percent}, {"size_mb", 16}, {"enable", true}}));
        check(not_empty.contains("isn't empty") && no_size.contains("size") && huge.contains("size") &&
                  not_ram.contains("isn't a RAM disk") && expands.contains("%") && read_file(join(full, "f.txt")) == "f",
              "tmpfs_mount refuses a folder that isn't empty and a size outside 1 MB to the memory; tmpfs_unmount a "
              "folder that isn't a RAM disk; tmpfs_unit a path with % in it (" +
                  QStringList{not_empty, no_size, huge, not_ram, expands}.join(" | ") + ")");
        if (getuid() != 0) {
            QString theirs = error(rh.call({{"op", "tmpfs_mount"}, {"path", "/usr/share/doc"}, {"size_mb", 16}}));
            check(theirs.contains("isn't your folder"), "tmpfs_mount refuses a folder that isn't yours (" + theirs + ")");
        }
        rh.stop();
    }

    finish();
}
