// Kestrel's admin helper: runs as root (started once through pkexec) for an "admin session".
//
// Kestrel writes one JSON request per line to this process's stdin and reads JSON replies from its stdout.
// Nothing else can talk to it: the pipe belongs to the Kestrel process that started it. The helper exits as soon
// as stdin closes (the session ends, Kestrel quits or crashes). Qt Core is used only for JSON.
//
// Requests:  {"id": n, "op": "...", ...}   or   {"op": "cancel", "id": n}
// Replies:   {"id": n, "progress": [done, total, text]}   then   {"id": n, "ok": true} / {"id": n, "ok": false,
//            "error": "..."}
//
// Ops: delete(path) · copy/move(src, dst, merge, clash) · rename(src, dst) · mkdir(path) · copyfile(src, dst) ·
//      touch(path) · symlink(target, link) · hardlink(target, link) · write(path, text, mode) · chmod(path, mode) ·
//      readdev(device, fifo) · tmpfs_mount(path, size_mb, remount) · tmpfs_unmount(path) ·
//      tmpfs_unit(path, size_mb, enable)
//
// Safety: the files being worked on can change while root works on them (another user, or a program, swapping a
// folder for a symlink). So the helper never trusts a path string:
// - Every path is walked one folder at a time from "/", each opened without following symlinks (walk()). A symlink
//   on the way is followed only if root controls it: owned by root, in a folder only root can write to (system links
//   such as /lib → usr/lib). Any other symlink is refused. Kestrel resolves the user's own symlinked folders before
//   sending a request (admin.cpp), so those reach the helper as real paths.
// - The operation then works relative to the opened folder (mkdirat, openat, unlinkat, renameat…), on the name
//   itself: a symlink there is the link, never what it points to.
// - Recursive copy and delete go folder by folder through open descriptors, and stop if anything changed under them.
// - One policy, POLICY below, says which paths an operation may delete, replace or change: never the protected
//   folders, top-level folders (/data) or home folders themselves (/home/name). It's checked on the real path walked.
// - hardlink links only the user's own files: a second name for, say, /etc/shadow in their folder would let a later
//   chmod or write there change the real file.
// - A copy root makes is root's, so it drops set-user-ID and set-group-ID from a file that wasn't root's (else a
//   user's program would become a set-user-ID root program). A move between drives keeps the owner instead.
// - A mount point is never deleted (that would empty the drive mounted there), nor is another drive inside a tree.
// - RAM disks (Kestrel's ramdisk.h): tmpfs_mount mounts a tmpfs (nosuid, nodev, 0700, owned by the user) only on an
//   empty folder of the session user's that isn't a mount point already; tmpfs_unmount unmounts only a tmpfs whose
//   top folder is theirs; tmpfs_unit writes (or removes) a mount unit for such a folder in /etc/systemd/system, built
//   here from the path and size alone (never text from Kestrel), and only replaces or removes a unit it made.
// - readdev (Back Up Drive to Image) only reads: a block device and nothing else, opened read-only, its bytes written
//   into a FIFO the user made (theirs, and a FIFO: never a file), from which Kestrel, as the user, makes the image.

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "xattrs.h"

#include <atomic>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <dirent.h>
#include <functional>
#include <fcntl.h>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <linux/fs.h>
#include <signal.h>
#include <linux/magic.h>
#include <pwd.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/wait.h>
#include <thread>
#include <time.h>
#include <unistd.h>
#include <vector>

// Never delete or overwrite these, whatever Kestrel asks (a guard against a slip turning into a disaster).
static const std::set<std::string> PROTECTED = {
    "/", "/bin", "/boot", "/dev", "/etc", "/home", "/lib", "/lib32", "/lib64", "/libx32", "/media", "/mnt", "/opt",
    "/proc", "/root", "/run", "/sbin", "/srv", "/sys", "/tmp", "/usr", "/var", "/snap", "/usr/bin", "/usr/lib",
    "/usr/sbin", "/usr/share", "/usr/local", "/var/lib", "/etc/ssh"};

// What each operation does to each of its paths. "delete", "replace" and "change" are refused for protected,
// top-level and home folders; "create" makes a new name only (it fails if the name exists), so it's allowed anywhere;
// "read" only reads. Every path argument of every op is listed here, and handle() walks them all through check().
enum Kind { READ, CREATE, DELETE, REPLACE, CHANGE };
static const std::map<std::string, std::vector<std::pair<const char *, Kind>>> POLICY = {
    {"delete", {{"path", DELETE}}},
    {"copy", {{"src", READ}, {"dst", REPLACE}}},
    {"move", {{"src", DELETE}, {"dst", REPLACE}}},
    {"rename", {{"src", DELETE}, {"dst", CREATE}}},
    {"mkdir", {{"path", CREATE}}},
    {"touch", {{"path", CREATE}}},
    {"copyfile", {{"src", READ}, {"dst", CREATE}}},
    {"symlink", {{"link", CREATE}}},
    {"hardlink", {{"target", READ}, {"link", CREATE}}},
    {"write", {{"path", CREATE}}},
    {"chmod", {{"path", CHANGE}}},
    {"readdev", {{"device", READ}, {"fifo", READ}}},
    {"tmpfs_mount", {{"path", CHANGE}}},
    {"tmpfs_unmount", {{"path", CHANGE}}},
    {"tmpfs_unit", {{"path", CHANGE}}},
};

static std::mutex out_lock, cancel_lock;
static std::set<qint64> cancelled;
static std::atomic<bool> closing{false};   // the session has ended: everything counts as cancelled
static std::atomic<bool> busy{false};      // a job is running

struct Cancelled {};
struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};
// a name that had to be free was taken (by another program, meanwhile): kept as it is. name: that name
struct Taken : Failure {
    Taken(const std::string &msg, const std::string &name) : Failure(msg), name(name) {}
    std::string name;
};

// name's extension, as Kestrel's split_ext: the last dot's (not a leading dot's), or .tar.gz and its kind
static std::string ext_of(const std::string &name)
{
    std::string ext;
    {
        std::string low;
        for (char c : name)
            low += char(std::tolower(static_cast<unsigned char>(c)));
        for (const char *e : {".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst"}) {
            size_t len = strlen(e);
            if (low.size() > len && low.compare(low.size() - len, len, e) == 0) {
                ext = name.substr(name.size() - len);
                break;
            }
        }
        if (ext.empty()) {
            size_t dot = name.rfind('.');
            size_t first = name.find_first_not_of('.');
            if (dot != std::string::npos && first != std::string::npos && dot > first)
                ext = name.substr(dot);
        }
    }
    return ext;
}

// The name a merge gives an item whose name is taken there, as Kestrel's util merge_name(): "1.jpeg" → "1-(1).jpeg"
// for n = 1, without an earlier "-(n)" ("1-(1).jpeg" → "1-(2).jpeg"); a folder's whole name is the stem.
static std::string merge_name(const std::string &name, int n, bool is_dir)
{
    std::string ext = is_dir ? std::string() : ext_of(name);
    std::string stem = name.substr(0, name.size() - ext.size());
    // an earlier "-(digits)" at the end taken off, unless that's the whole name
    std::string bare = stem;
    size_t open = stem.rfind("-(");
    if (open != std::string::npos && open > 0 && stem.size() > open + 3 && stem.back() == ')' &&
        stem.find_first_not_of("0123456789", open + 2) == stem.size() - 1)
        bare = stem.substr(0, open);
    return bare + "-(" + std::to_string(n) + ")" + ext;
}

static void send(const QJsonObject &obj)
{
    std::lock_guard<std::mutex> g(out_lock);
    QByteArray line = QJsonDocument(obj).toJson(QJsonDocument::Compact) + "\n";
    fwrite(line.constData(), 1, size_t(line.size()), stdout);
    fflush(stdout);
}

[[noreturn]] static void fail_errno(int e = -1) { throw Failure(std::strerror(e >= 0 ? e : errno)); }

static std::vector<std::string> components(const std::string &p)   // normalised: no "", "." or ".."
{
    std::vector<std::string> out;
    size_t i = 0;
    while (i <= p.size()) {
        size_t j = p.find('/', i);
        if (j == std::string::npos)
            j = p.size();
        std::string c = p.substr(i, j - i);
        if (c == "..") {
            if (!out.empty())
                out.pop_back();
        } else if (!c.empty() && c != ".") {
            out.push_back(c);
        }
        i = j + 1;
    }
    return out;
}

static std::string dirname(const std::string &p)
{
    size_t i = p.rfind('/');
    return i == 0 || i == std::string::npos ? "/" : p.substr(0, i);
}

// an open descriptor, closed when it goes out of scope
class Fd {
public:
    explicit Fd(int fd = -1) : fd(fd) {}
    ~Fd()
    {
        if (fd >= 0)
            close(fd);
    }
    Fd(Fd &&o) noexcept : fd(o.fd) { o.fd = -1; }
    Fd &operator=(Fd &&o) noexcept
    {
        std::swap(fd, o.fd);
        return *this;
    }
    Fd(const Fd &) = delete;
    int get() const { return fd; }
    int release()   // the descriptor, no longer closed here
    {
        int f = fd;
        fd = -1;
        return f;
    }

private:
    int fd;
};

// Claiming a new name: RENAME_NOREPLACE, else link(); some file systems have neither (LTFS: no rename flags, and link()
// fails with EPERM). Tests: KESTREL_TEST_NO_LINK=1 acts as such a file system (as Kestrel's own util does).
static bool test_no_link()
{
    const char *v = getenv("KESTREL_TEST_NO_LINK");
    return v && std::string(v) == "1";
}

static int rename_noreplace(int src_dir, const char *src, int dst_dir, const char *dst)
{
    if (test_no_link()) {
        errno = EINVAL;
        return -1;
    }
    return renameat2(src_dir, src, dst_dir, dst, RENAME_NOREPLACE);
}

static int link_at(int src_dir, const char *src, int dst_dir, const char *dst)
{
    if (test_no_link()) {
        errno = EPERM;
        return -1;
    }
    return linkat(src_dir, src, dst_dir, dst, 0);
}

static bool no_link_support(int e) { return e == EPERM || e == ENOTSUP || e == EOPNOTSUPP || e == ENOSYS || e == EMLINK; }

static bool stat_at(int dirfd, const std::string &name, struct stat *st)   // lstat, relative to dirfd
{
    return fstatat(dirfd, name.c_str(), st, AT_SYMLINK_NOFOLLOW) == 0;
}

static bool same_file(const struct stat &a, const struct stat &b) { return a.st_dev == b.st_dev && a.st_ino == b.st_ino; }

// Open the folder `name` in dirfd, which must still be the folder `st` described (not swapped for a symlink or
// another folder since): O_NOFOLLOW refuses a symlink, and the inode is compared.
static Fd open_dir_at(int dirfd, const std::string &name, const struct stat &st, int flags = O_RDONLY)
{
    Fd fd(openat(dirfd, name.c_str(), flags | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (fd.get() < 0)
        fail_errno();
    struct stat now;
    if (fstat(fd.get(), &now) != 0 || !same_file(now, st))
        throw Failure(name + " changed while it was being worked on");
    return fd;
}

// The folder a path's last part is in, opened safely (see the top of this file), and that last part.
struct Walk {
    Fd dir;
    std::string name;   // the last part ("" for "/")
    std::string path;   // the real path walked: no symlinks, no ".."
};

static bool trusted_link(int dirfd, const struct stat &link)   // a symlink only root can have made or changed
{
    struct stat dir;
    return link.st_uid == 0 && fstat(dirfd, &dir) == 0 && dir.st_uid == 0 && !(dir.st_mode & (S_IWGRP | S_IWOTH));
}

// Who owns what the helper makes. A move keeps each item's owner. Anything new (a copy, a new folder, file or link)
// gets the owner of the folder it's made in: the user's in their home, root's in /etc. Made as root, it would
// otherwise be root's, and often of no use to the user who asked for it.
struct Owner {
    bool keep = false;   // each item's own (a move)
    uid_t uid = 0;
    gid_t gid = 0;
};

static Owner keep_owner()
{
    Owner o;
    o.keep = true;
    return o;
}

static Owner owner_of(int dirfd)   // the owner for something new in this folder
{
    Owner o;
    struct stat st;
    bool ok = fstat(dirfd, &st) == 0;
    o.uid = ok ? st.st_uid : geteuid();
    o.gid = ok ? st.st_gid : getegid();
    return o;
}

// give the new `name` in dirfd (never followed if it's a symlink) the owner for that folder
static void own_new(int dirfd, const std::string &name)
{
    Owner o = owner_of(dirfd);
    (void)!fchownat(dirfd, name.c_str(), o.uid, o.gid, AT_SYMLINK_NOFOLLOW);
}

static Walk walk(std::string path, bool make_parents = false)
{
    for (int links = 0;; ++links) {
        if (links > 40)
            fail_errno(ELOOP);
        std::vector<std::string> parts = components(path);
        Fd dir(open("/", O_PATH | O_DIRECTORY | O_CLOEXEC));
        if (dir.get() < 0)
            fail_errno();
        std::string real;
        bool restarted = false;
        for (size_t i = 0; i + 1 < parts.size(); ++i) {
            const std::string &c = parts[i];
            struct stat st;
            if (!stat_at(dir.get(), c, &st)) {
                if (errno != ENOENT || !make_parents)
                    fail_errno();
                if (mkdirat(dir.get(), c.c_str(), 0777) == 0)
                    own_new(dir.get(), c);
                else if (errno != EEXIST)
                    fail_errno();
                if (!stat_at(dir.get(), c, &st))
                    fail_errno();
            }
            if (S_ISLNK(st.st_mode)) {
                if (!trusted_link(dir.get(), st))
                    throw Failure("refusing to follow the symlink " + real + "/" + c + " (it isn't owned by root)");
                char target[PATH_MAX];
                ssize_t n = readlinkat(dir.get(), c.c_str(), target, sizeof target - 1);
                if (n < 0)
                    fail_errno();
                target[n] = 0;
                std::string next = target[0] == '/' ? std::string(target) : real + "/" + target;
                for (size_t k = i + 1; k < parts.size(); ++k)
                    next += "/" + parts[k];
                path = next;
                restarted = true;
                break;
            }
            if (!S_ISDIR(st.st_mode))
                fail_errno(ENOTDIR);
            dir = open_dir_at(dir.get(), c, st, O_PATH);
            real += "/" + c;
        }
        if (restarted)
            continue;
        std::string name = parts.empty() ? std::string() : parts.back();
        return Walk{std::move(dir), name, parts.empty() ? "/" : real + "/" + name};
    }
}

// the user the session is for: pkexec says who started it (as root, getuid() is 0); run directly, it's the caller
static uid_t session_uid()
{
    const char *v = getenv("PKEXEC_UID");
    char *end = nullptr;
    long uid = v && *v ? strtol(v, &end, 10) : -1;
    return uid >= 0 && end && *end == 0 ? uid_t(uid) : getuid();
}

// A string argument's bytes: "<key>_b64" (base64) where Kestrel sent it, which keeps a name that isn't valid UTF-8 as
// it is; else the text (an older Kestrel's request)
static std::string bytes_arg(const QJsonObject &req, const char *key)
{
    QJsonValue b64 = req.value(QString::fromLatin1(key) + "_b64");
    if (b64.isString()) {
        auto r = QByteArray::fromBase64Encoding(b64.toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
        if (!r)
            throw Failure(std::string("not base64: ") + key + "_b64");
        if (r.decoded.contains('\0'))   // (a path or name never holds one: it would cut the name short)
            throw Failure(std::string("a NUL byte in ") + key);
        return r.decoded.toStdString();
    }
    QJsonValue v = req.value(key);
    return v.isString() ? v.toString().toStdString() : std::string();
}

static std::string path_arg(const QJsonObject &req, const char *key)
{
    std::string p = bytes_arg(req, key);
    if (p.empty() || p[0] != '/')
        throw Failure("not an absolute path: " + p);
    return p;
}

// the policy (see POLICY): top-level folders (/usr, /data, …) and home folders themselves (/home/name) are never
// deleted, replaced or changed
static void check(const Walk &w, Kind kind)
{
    if (w.name.empty())
        throw Failure("refusing to work on /");
    if (kind == READ || kind == CREATE)
        return;
    std::string parent = dirname(w.path);
    if (PROTECTED.count(w.path) || parent == "/" || parent == "/home")
        throw Failure("refusing to delete, replace or change " + w.path);
}

static std::vector<std::string> list_dir(int dirfd)   // the names in an open folder
{
    int dup_fd = fcntl(dirfd, F_DUPFD_CLOEXEC, 0);
    DIR *d = dup_fd >= 0 ? fdopendir(dup_fd) : nullptr;
    if (!d) {
        if (dup_fd >= 0)
            close(dup_fd);
        fail_errno();
    }
    rewinddir(d);
    std::vector<std::string> out;
    while (struct dirent *e = readdir(d))
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
            out.emplace_back(e->d_name);
    closedir(d);
    return out;
}

// Whether a real path (walked: no symlinks) is on an LTFS tape: the mount it's on, from the mount table (the longest
// mount point it's under), is LTFS (as Kestrel's drives::slow_kind tells). Tests mark folders as tapes with
// KESTREL_TEST_SLOW ("tape=/path;…"); never as root (pkexec clears the environment anyway, and it would only make a
// copy write straight to its name, never give it more rights).
static bool on_tape(const std::string &path)
{
    auto under = [&](const std::string &root) {
        return root == "/" || path == root || path.rfind(root + "/", 0) == 0;
    };
    if (geteuid() != 0)
        if (const char *test = getenv("KESTREL_TEST_SLOW")) {
            std::string spec = test;
            for (size_t at = 0; at <= spec.size();) {
                size_t end = spec.find(';', at);
                std::string part = spec.substr(at, end == std::string::npos ? std::string::npos : end - at);
                if (part.rfind("tape=", 0) == 0 && under(part.substr(5)))
                    return true;
                if (end == std::string::npos)
                    break;
                at = end + 1;
            }
        }
    FILE *f = fopen("/proc/self/mountinfo", "re");
    if (!f)
        return false;
    auto unescape = [](const std::string &s) {   // mountinfo's \040-style escapes
        std::string out;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '\\' && i + 3 < s.size() && isdigit(s[i + 1]) && isdigit(s[i + 2]) && isdigit(s[i + 3])) {
                out += char((s[i + 1] - '0') * 64 + (s[i + 2] - '0') * 8 + (s[i + 3] - '0'));
                i += 3;
            } else {
                out += s[i];
            }
        }
        return out;
    };
    std::string best;
    bool tape = false;
    char *line = nullptr;
    size_t cap = 0;
    while (getline(&line, &cap, f) > 0) {
        std::string l = line;
        size_t dash = l.find(" - ");
        if (dash == std::string::npos)
            continue;
        std::vector<std::string> before, after;
        std::string w;
        for (char c : l.substr(0, dash) + " ")
            if (c == ' ') {
                before.push_back(w);
                w.clear();
            } else {
                w += c;
            }
        for (char c : l.substr(dash + 3))
            if (c == ' ' || c == '\n') {
                after.push_back(w);
                w.clear();
            } else {
                w += c;
            }
        if (before.size() < 5 || after.size() < 2)
            continue;
        std::string root = unescape(before[4]), fstype = after[0], source = unescape(after[1]);
        if (under(root) && root.size() >= best.size()) {
            best = root;
            tape = source.rfind("ltfs", 0) == 0 || fstype.find("ltfs") != std::string::npos;
        }
    }
    free(line);
    fclose(f);
    return tape;
}

// A hidden name for building something beside the name it will replace (see Job::install): ".kes-<random>.part".
static std::string part_name()
{
    unsigned int r = 0;
    if (getrandom(&r, sizeof r, 0) != sizeof r)
        r = unsigned(rand());
    char buf[32];
    snprintf(buf, sizeof buf, ".kes-%08x.part", r);
    return buf;
}

// A new, empty file under a fresh part_name() in dirfd (created exclusively, never through a symlink).
static Fd open_part(int dirfd, std::string &name)
{
    for (;;) {
        name = part_name();
        Fd fd(openat(dirfd, name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
        if (fd.get() >= 0 || errno != EEXIST)
            return fd;
    }
}

// the permissions, times and owner of an open file or folder (on a descriptor: never through a symlink)
static void copy_stat_fd(int fd, const struct stat &st, const Owner &owner)
{
    struct timespec times[2] = {st.st_atim, st.st_mtim};
    futimens(fd, times);
    mode_t mode = st.st_mode & 07777;
    uid_t uid = owner.keep ? st.st_uid : owner.uid;
    gid_t gid = owner.keep ? st.st_gid : owner.gid;
    (void)!fchown(fd, uid, gid);   // first: chown clears set-user-ID, which fchmod then puts back
    if (S_ISREG(st.st_mode)) {     // a copy of someone else's set-user/group-ID program mustn't run as its new owner
        if (st.st_uid != uid)
            mode &= ~mode_t(S_ISUID);
        if (st.st_gid != gid)
            mode &= ~mode_t(S_ISGID);
    }
    fchmod(fd, mode);
}

class Job {
public:
    explicit Job(qint64 id) : id(id) {}
    qint64 id;
    double done = 0, total = 0;
    // the request's source, when a folder: a merge must never reach it (copy)
    bool root_dir = false;
    dev_t root_dev = 0;
    ino_t root_ino = 0;
    bool to_tape = false;   // the destination is on an LTFS tape (on_tape): a new file is written straight to its name
    bool xattrs = false;    // copies get their originals' extended attributes and ACLs too (Kestrel's "copy_xattrs")
    // What a merge does with an item whose name is taken in the folder it goes into (Kestrel's Job::overwrite and
    // Job::resume): Rename puts it beside under the next free "name-(n).ext" and replaces nothing; Replace replaces a
    // file of that name (the user ticked the box for it); Resume is Rename, but leaves alone the copy Kestrel made there
    // before (finishing its copy as administrator); Hash compares by contents (Kestrel's Job::hash: merge_by_hash)
    enum class Clash { Rename, Replace, Resume, Hash } clash = Clash::Rename;
    // Hash: the originals found already there with the same contents (not copied): a move leaves them where they are
    // (and the folders holding them), and tells Kestrel their paths, to put in the user's trash as the user
    std::set<std::pair<dev_t, ino_t>> identical;
    std::vector<std::string> identical_left;
    std::set<std::string> left_out;   // attribute names a destination couldn't hold, told back with the answer
    int left_items = 0;

    // after copy_stat_fd: the owner set first (a chown clears security.capability), and an ACL set last agrees with
    // the mode. As root, security.* and trusted.* are copied too.
    void keep_xattrs(int from, int to)
    {
        if (!xattrs)
            return;
        std::vector<std::string> left = xattrs::copy(from, to);
        if (left.empty())
            return;
        ++left_items;
        left_out.insert(left.begin(), left.end());
    }

    void check_cancel()
    {
        std::lock_guard<std::mutex> g(cancel_lock);
        if (closing || cancelled.count(id))
            throw Cancelled();
    }

    void report(const std::string &text, bool force = false)
    {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        double now = ts.tv_sec + ts.tv_nsec / 1e9;
        if (force || now - last >= 0.1) {
            last = now;
            send(QJsonObject{{"id", id}, {"progress", QJsonArray{done, total, QString::fromStdString(text)}}});
        }
    }

    // how many items a tree has, for progress, and with bytes its files' sizes too (only reads; never follows a
    // symlink)
    double count(int dirfd, const std::string &name, bool bytes = false)
    {
        struct stat st;
        if (!stat_at(dirfd, name, &st))
            return 1;
        double n = 1 + (bytes && S_ISREG(st.st_mode) ? double(st.st_size) : 0);
        if (S_ISDIR(st.st_mode)) {
            check_cancel();
            try {
                Fd d = open_dir_at(dirfd, name, st);
                for (const std::string &e : list_dir(d.get()))
                    n += count(d.get(), e, bytes);
            } catch (const Failure &) {
            }
        }
        return n;
    }

    // delete `name` in dirfd, and everything in it, without leaving the filesystem it's on
    void remove(int dirfd, const std::string &name)
    {
        struct stat st, parent;
        if (!stat_at(dirfd, name, &st))
            fail_errno();
        if (S_ISDIR(st.st_mode) && fstat(dirfd, &parent) == 0 && parent.st_dev != st.st_dev)
            throw Failure(name + " is a mount point (another drive); not deleting it");
        remove_tree(dirfd, name, st, st.st_dev);
        done += 1;
    }

    // Copy src (in src_dir) to dst (in dst_dir). Whatever is made is built under a hidden part_name() beside dst and
    // put in its place only when complete (install), so a failure, a cancel or the session ending leaves dst as it
    // was and no half-made copy. Only a merge writes into an existing folder: with clash Rename or Resume nothing in
    // it is replaced (merge_in); with Replace each file of the same name is replaced whole. Not all-or-nothing: a
    // failure or cancel keeps what was put in so far, each item whole.
    // staged: dst is inside a folder being built, where nothing exists yet. claim: dst must be new (Kestrel's
    // "replace": false): one that's there, or that appears while this runs, is kept and the copy fails.
    void copy(int src_dir, const std::string &src, int dst_dir, const std::string &dst, bool merge,
              const Owner &owner, bool staged = false, bool claim = false)
    {
        struct stat st, dst_st;
        if (!stat_at(src_dir, src, &st))
            fail_errno();
        bool dst_exists = !staged && stat_at(dst_dir, dst, &dst_st);
        if (claim && dst_exists)
            throw conflict(dst);
        if (dst_exists && S_ISDIR(dst_st.st_mode) && !S_ISDIR(st.st_mode))
            throw Failure(dst + " is a folder");   // a file or link never replaces a whole folder
        if (S_ISDIR(st.st_mode) && merge && dst_exists) {
            if (!S_ISDIR(dst_st.st_mode))
                throw Failure(dst + " exists and isn't a folder");
            if (root_dir && dst_st.st_dev == root_dev && dst_st.st_ino == root_ino)   // (handle() refuses it earlier)
                throw Failure("can't merge " + src + " into " + dst + ": that's the folder being copied or moved itself");
            Fd in = open_dir_at(src_dir, src, st);
            Fd out = open_dir_at(dst_dir, dst, dst_st);
            for (const std::string &e : list_dir(in.get())) {
                if (clash == Clash::Replace)
                    copy(in.get(), e, out.get(), e, merge, owner);
                else if (clash == Clash::Hash)
                    merge_by_hash(in.get(), e, out.get(), e, owner);
                else
                    merge_in(in.get(), e, out.get(), owner);
            }
            Owner existing{owner.keep, dst_st.st_uid, dst_st.st_gid};   // a copy leaves the folder's owner as it was
            copy_stat_fd(out.get(), st, existing);
            keep_xattrs(in.get(), out.get());
            done += 1;
            report(src);
            return;
        }
        std::string part = staged ? dst : part_name();
        bool made = false, direct = false;
        try {
            if (S_ISLNK(st.st_mode)) {
                char target[PATH_MAX];
                ssize_t n = readlinkat(src_dir, src.c_str(), target, sizeof target - 1);
                if (n < 0)
                    fail_errno();
                target[n] = 0;
                if (symlinkat(target, dst_dir, part.c_str()) != 0)
                    fail_errno();
                made = true;
                struct timespec times[2] = {st.st_atim, st.st_mtim};
                utimensat(dst_dir, part.c_str(), times, AT_SYMLINK_NOFOLLOW);
                (void)!fchownat(dst_dir, part.c_str(), owner.keep ? st.st_uid : owner.uid,
                                owner.keep ? st.st_gid : owner.gid, AT_SYMLINK_NOFOLLOW);
            } else if (S_ISDIR(st.st_mode)) {
                Fd in = open_dir_at(src_dir, src, st);
                if (mkdirat(dst_dir, part.c_str(), 0700) != 0)
                    fail_errno();
                made = true;
                struct stat part_st;
                if (!stat_at(dst_dir, part, &part_st))
                    fail_errno();
                Fd out = open_dir_at(dst_dir, part, part_st);
                for (const std::string &e : list_dir(in.get()))
                    copy(in.get(), e, out.get(), e, false, owner, true);
                copy_stat_fd(out.get(), st, owner);
                keep_xattrs(in.get(), out.get());
            } else if (S_ISREG(st.st_mode)) {
                check_cancel();
                Fd in(openat(src_dir, src.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
                struct stat now;
                if (in.get() < 0)
                    fail_errno();
                if (fstat(in.get(), &now) != 0 || !same_file(now, st))
                    throw Failure(src + " changed while it was being worked on");
                Fd out(-1);
                // An exception, by the user's choice (as in Kestrel's own copy): a new name on a tape is written under
                // that name straight away, no part file. LTFS never reuses what a failed write used, whatever the file
                // is called, and has no RENAME_NOREPLACE or link() for a part's claim; O_EXCL claims the name itself.
                // A failure or cancel deletes the half-written file (discard, below); a crash can leave it.
                direct = to_tape && !staged && !dst_exists;
                if (direct) {
                    part = dst;
                    out = Fd(openat(dst_dir, dst.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
                    if (out.get() < 0 && errno == EEXIST)
                        throw conflict(dst);   // taken meanwhile: kept
                } else if (staged) {
                    out = Fd(openat(dst_dir, part.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
                } else {
                    out = open_part(dst_dir, part);
                }
                if (out.get() < 0)
                    fail_errno();
                made = true;
                copy_bytes(in.get(), out.get(), src);
                copy_stat_fd(out.get(), st, owner);
                keep_xattrs(in.get(), out.get());
                // replacing something: on disk before the rename (a crash leaves the old or the new)
                if (dst_exists && fsync(out.get()) != 0)
                    fail_errno();
                if (close(out.release()) != 0)
                    fail_errno();
            } else {
                throw Failure(src + " isn't a regular file, folder or link");
            }
            if (claim && !direct)   // (direct: already under its name)
                claim_name(dst_dir, part, dst);
            else if (!staged && !direct)
                install(dst_dir, part, dst);
        } catch (...) {
            if (made && !staged)
                discard(dst_dir, part);
            throw;
        }
        done += 1;
        report(src);
    }

    // One item (src in src_dir) of a merge that replaces nothing, into the existing folder out: under its own name
    // when that's free, merged into a folder of that name, and otherwise beside what's there under the first free
    // merge_name(). Each name is claimed (copy's claim), so one taken meanwhile is kept and the next tried. Resume: a
    // name holding the copy made before (already_copied: the same contents) is left as it is, and the item counted
    // as done.
    void merge_in(int src_dir, const std::string &src, int out, const Owner &owner)
    {
        struct stat st;
        if (!stat_at(src_dir, src, &st))
            fail_errno();
        bool is_dir = S_ISDIR(st.st_mode);
        for (int n = 0;; ++n) {
            check_cancel();
            std::string name = n == 0 ? src : merge_name(src, n, is_dir);
            struct stat there;
            if (stat_at(out, name, &there)) {
                if (is_dir && S_ISDIR(there.st_mode) && (n == 0 || clash == Clash::Resume)) {
                    copy(src_dir, src, out, name, true, owner);   // a folder of that name: merged into
                    return;
                }
                if (clash == Clash::Resume && already_copied(src_dir, src, st, out, name, there)) {
                    done += 1 + (S_ISREG(st.st_mode) ? double(st.st_size) : 0);
                    report(src);
                    return;
                }
                continue;
            }
            try {
                copy(src_dir, src, out, name, true, owner, false, true);
                return;
            } catch (const Taken &t) {
                if (t.name != name)
                    throw;
            }
        }
    }

    // One item (src in src_dir) of a merge by contents into the existing folder out, as dst, as Kestrel's
    // merge_by_hash: under its own name when free, merged into a folder of that name; a file or link whose name is
    // taken is compared with what's there (a file's SHA-256, a link's target): the same, it's left out (`identical`);
    // different, it goes beside as "name-(1a2b).ext" (the last four hex digits of its hash), compared the same way if
    // that's taken too, then "name-(1a2b)-(n).ext". A folder whose name a file has goes beside as "name-(n)". Each
    // name is claimed: nothing there is replaced.
    void merge_by_hash(int src_dir, const std::string &src, int out, const std::string &dst, const Owner &owner)
    {
        struct stat st;
        if (!stat_at(src_dir, src, &st))
            fail_errno();
        bool is_dir = S_ISDIR(st.st_mode);
        if (!is_dir && !S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode))
            throw Failure(src + " isn't a regular file, folder or link");
        QByteArray own;
        auto own_hash = [&]() {
            if (own.isEmpty())
                own = S_ISREG(st.st_mode) ? hash_file(src_dir, src) : link_hash(src_dir, src);
            return own;
        };
        std::string hashed;
        for (int n = 0;; ++n) {
            check_cancel();
            std::string name;
            if (n == 0)
                name = dst;
            else if (is_dir)
                name = merge_name(dst, n, true);
            else {
                if (hashed.empty()) {
                    std::string ext = ext_of(dst);
                    hashed = dst.substr(0, dst.size() - ext.size()) + "-(" + own_hash().toHex().right(4).toStdString() +
                             ")" + ext;
                }
                name = n == 1 ? hashed : merge_name(hashed, n - 1, false);
            }
            struct stat there;
            if (stat_at(out, name, &there)) {
                if (is_dir && S_ISDIR(there.st_mode) && n == 0) {
                    copy(src_dir, src, out, name, true, owner);   // a folder of that name: merged into
                    return;
                }
                bool same = false;
                if (S_ISREG(st.st_mode) && S_ISREG(there.st_mode))
                    same = st.st_size == there.st_size && own_hash() == hash_file(out, name);
                else if (S_ISLNK(st.st_mode) && S_ISLNK(there.st_mode))
                    same = own_hash() == link_hash(out, name);
                if (same) {
                    identical.insert({st.st_dev, st.st_ino});
                    done += 1 + (S_ISREG(st.st_mode) ? double(st.st_size) : 0);
                    report(src);
                    return;
                }
                continue;
            }
            try {
                copy(src_dir, src, out, name, true, owner, false, true);
                return;
            } catch (const Taken &t) {
                if (t.name != name)
                    throw;
            }
        }
    }

    QByteArray hash_file(int dir, const std::string &name)
    {
        Fd fd(openat(dir, name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (fd.get() < 0)
            fail_errno();
        QCryptographicHash h(QCryptographicHash::Sha256);
        std::vector<char> buf(1 << 20);
        for (;;) {
            check_cancel();
            ssize_t n = read(fd.get(), buf.data(), buf.size());
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0)
                fail_errno();
            if (n == 0)
                return h.result();
            h.addData(QByteArrayView(buf.data(), n));
        }
    }

    static QByteArray link_hash(int dir, const std::string &name)
    {
        char target[PATH_MAX];
        ssize_t n = readlinkat(dir, name.c_str(), target, sizeof target);
        if (n < 0)
            fail_errno();
        return QCryptographicHash::hash(QByteArrayView(target, n), QCryptographicHash::Sha256);
    }

    // A move's last step in a merge by contents: src (name in dirfd, at path) deleted, except the originals that were
    // already there (`identical`), which are listed in identical_left, and the folders holding them. Returns whether
    // anything was left.
    bool remove_but_identical(int dirfd, const std::string &name, const std::string &path, dev_t dev)
    {
        struct stat st;
        if (!stat_at(dirfd, name, &st))
            fail_errno();
        if (!S_ISDIR(st.st_mode)) {
            if (identical.count({st.st_dev, st.st_ino})) {
                identical_left.push_back(path);
                return true;
            }
            remove_tree(dirfd, name, st, dev);
            done += 1;
            return false;
        }
        if (st.st_dev != dev)
            throw Failure(name + " is on another drive (a mount point); not deleting it");
        bool kept = false;
        {
            Fd d = open_dir_at(dirfd, name, st);
            for (const std::string &e : list_dir(d.get())) {
                check_cancel();
                kept |= remove_but_identical(d.get(), e, path + "/" + e, dev);
            }
        }
        if (!kept) {
            if (unlinkat(dirfd, name.c_str(), AT_REMOVEDIR) != 0)
                fail_errno();
            done += 1;
        }
        return kept;
    }

    // name (in dir, `there`) is the copy of src made before: a file with the same contents (compared byte for byte,
    // so a different file is never taken for it: a resumed move deletes the original after), or a link to the same
    // target
    static bool already_copied(int src_dir, const std::string &src, const struct stat &st, int dir,
                               const std::string &name, const struct stat &there)
    {
        if (S_ISREG(st.st_mode) && S_ISREG(there.st_mode)) {
            if (st.st_size != there.st_size)
                return false;
            Fd a(openat(src_dir, src.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
            Fd b(openat(dir, name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
            if (a.get() < 0 || b.get() < 0)
                return false;
            std::vector<char> ba(1 << 20), bb(1 << 20);
            for (;;) {
                ssize_t na = read_full(a.get(), ba.data(), ba.size()), nb = read_full(b.get(), bb.data(), bb.size());
                if (na < 0 || na != nb || memcmp(ba.data(), bb.data(), size_t(na)) != 0)
                    return false;
                if (na == 0)
                    return true;
            }
        }
        if (S_ISLNK(st.st_mode) && S_ISLNK(there.st_mode)) {
            char la[PATH_MAX], lb[PATH_MAX];
            ssize_t na = readlinkat(src_dir, src.c_str(), la, sizeof la);
            ssize_t nb = readlinkat(dir, name.c_str(), lb, sizeof lb);
            return na >= 0 && na == nb && memcmp(la, lb, size_t(na)) == 0;
        }
        return false;
    }

    // up to n bytes from fd, fewer only at the end of the file; -1 on an error
    static ssize_t read_full(int fd, char *buf, size_t n)
    {
        size_t got = 0;
        while (got < n) {
            ssize_t r = read(fd, buf + got, n - got);
            if (r < 0 && errno == EINTR)
                continue;
            if (r < 0)
                return -1;
            if (r == 0)
                break;
            got += size_t(r);
        }
        return ssize_t(got);
    }

    // in → out, checking for a cancel and reporting the bytes as it goes
    void copy_bytes(int in, int out, const std::string &label)
    {
        std::vector<char> buf(1 << 20);
        bool held = false;
        for (;;) {
            check_cancel();
            ssize_t n = read(in, buf.data(), buf.size());
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0)
                fail_errno();
            if (n == 0)
                return;
            for (ssize_t off = 0; off < n;) {
                ssize_t w = write(out, buf.data() + off, size_t(n - off));
                if (w < 0 && errno == EINTR)
                    continue;
                if (w < 0)
                    fail_errno();
                off += w;
            }
            done += double(n);
            report(label);
            if (!held) {
                held = true;
                test_hold();
            }
        }
    }

    // Tests (never as root, as KESTREL_TEST_SLOW): KESTREL_TEST_COPY_HOLD=<file> holds a copy after its first piece,
    // part-way, while that file exists (making <file>.reached when it gets there), still answering a cancel; so a test
    // can act part-way through a copy however fast the disk is
    void test_hold()
    {
        const char *hold = geteuid() != 0 ? getenv("KESTREL_TEST_COPY_HOLD") : nullptr;
        if (!hold || !*hold)
            return;
        std::string reached = std::string(hold) + ".reached";
        int fd = ::open(reached.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
        if (fd >= 0)
            ::close(fd);
        while (::access(hold, F_OK) == 0) {
            check_cancel();
            usleep(10000);
        }
    }

    // Put the finished `part` in place of `name` (both in dirfd). A non-folder over a non-folder (or nothing) is one
    // rename. Where a folder is involved, the two are swapped in one step (RENAME_EXCHANGE; on a filesystem without
    // it, the old one is renamed aside first and put back if the second rename fails), and then the old one, now
    // under the part name, is deleted.
    static Taken conflict(const std::string &name)
    {
        return Taken(name + " appeared while this was being done; it was kept as it is, and nothing was put in its place",
                     name);
    }

    // a finished part to a name that must still be free: never replacing what another program put there meanwhile
    // (RENAME_NOREPLACE; without it, link() for a file or link, check-then-rename for a folder)
    void claim_name(int dirfd, const std::string &part, const std::string &name)
    {
        if (rename_noreplace(dirfd, part.c_str(), dirfd, name.c_str()) == 0)
            return;
        int e = errno;
        if (e == EINVAL) {
            struct stat st, existing;
            bool dir = stat_at(dirfd, part, &st) && S_ISDIR(st.st_mode), check_then_rename = dir;
            if (!dir) {
                if (link_at(dirfd, part.c_str(), dirfd, name.c_str()) == 0) {
                    unlinkat(dirfd, part.c_str(), 0);
                    return;
                }
                e = errno;
                check_then_rename = no_link_support(e);
            }
            // a folder can't be linked, and some file systems link nothing (LTFS: link() fails with EPERM): check,
            // then rename. Not atomic (a file appearing between the two could be replaced); the best they allow
            if (check_then_rename) {
                if (stat_at(dirfd, name, &existing))
                    e = EEXIST;
                else if (renameat(dirfd, part.c_str(), dirfd, name.c_str()) == 0)
                    return;
                else
                    e = errno;
            }
        }
        if (e == EEXIST)
            throw conflict(name);
        fail_errno(e);
    }

    void install(int dirfd, const std::string &part, const std::string &name)
    {
        swap_in(dirfd, part, dirfd, name, [&](int d, const std::string &old) { remove_old(d, old, name); });
    }

    // the replaced one, once the new one is in place: deleted whole (a cancel now would only leave it half-deleted)
    void remove_old(int dirfd, const std::string &old, const std::string &shown)
    {
        struct stat st;
        if (!stat_at(dirfd, old, &st))
            return;
        try {
            remove_tree(dirfd, old, st, st.st_dev, false);
        } catch (const std::exception &e) {
            throw Failure(shown + " was replaced, but the old one couldn't be deleted (it's left as " + old +
                          "): " + e.what());
        }
    }

    // src (in src_dir) to dst (in dst_dir) on the same filesystem, replacing what's at dst as install() does; the old
    // one is passed to dispose (as a name in src_dir) once it's out of the way
    void swap_in(int src_dir, const std::string &src, int dst_dir, const std::string &dst,
                 const std::function<void(int, const std::string &)> &dispose)
    {
        struct stat old, nw;
        bool exists = stat_at(dst_dir, dst, &old);
        if (!stat_at(src_dir, src, &nw))
            fail_errno();
        if (!exists || (!S_ISDIR(old.st_mode) && !S_ISDIR(nw.st_mode))) {
            if (renameat(src_dir, src.c_str(), dst_dir, dst.c_str()) != 0)
                fail_errno();
            return;
        }
        if (renameat2(src_dir, src.c_str(), dst_dir, dst.c_str(), RENAME_EXCHANGE) == 0) {
            dispose(src_dir, src);   // the old one, now where the new one was
            return;
        }
        if (errno != EINVAL)
            fail_errno();
        std::string aside = part_name();
        if (renameat(dst_dir, dst.c_str(), src_dir, aside.c_str()) != 0)
            fail_errno();
        if (renameat(src_dir, src.c_str(), dst_dir, dst.c_str()) != 0) {
            int e = errno;
            (void)!renameat(src_dir, aside.c_str(), dst_dir, dst.c_str());
            errno = e;
            fail_errno();
        }
        dispose(src_dir, aside);
    }

    // a half-made part after a failure or cancel: deleted, without letting a second failure hide the first
    void discard(int dirfd, const std::string &part)
    {
        try {
            struct stat st;
            if (stat_at(dirfd, part, &st))
                remove_tree(dirfd, part, st, st.st_dev, false);
        } catch (...) {
        }
    }

    void move(const Walk &src, const Walk &dst, bool merge, bool claim)
    {
        struct stat st, dst_dir_st, existing;
        if (claim && stat_at(dst.dir.get(), dst.name, &existing))
            throw conflict(dst.name);
        if (!merge && stat_at(src.dir.get(), src.name, &st) && fstat(dst.dir.get(), &dst_dir_st) == 0 &&
            st.st_dev == dst_dir_st.st_dev) {
            if (!claim && stat_at(dst.dir.get(), dst.name, &existing)) {
                // replaced in one step (see swap_in); the old one is deleted once the moved one is in place
                if (S_ISDIR(existing.st_mode) && !S_ISDIR(st.st_mode))
                    throw Failure(dst.name + " is a folder");
                swap_in(src.dir.get(), src.name, dst.dir.get(), dst.name,
                        [&](int d, const std::string &old) { remove_old(d, old, dst.name); });
                done = total;
                return;
            }
            // no-replace: something that appeared there since isn't silently replaced
            int r = renameat2(src.dir.get(), src.name.c_str(), dst.dir.get(), dst.name.c_str(), RENAME_NOREPLACE);
            if (r != 0 && errno == EINVAL)   // a filesystem without RENAME_NOREPLACE
                r = renameat(src.dir.get(), src.name.c_str(), dst.dir.get(), dst.name.c_str());
            if (r == 0) {
                done = total;
                return;
            }
            if (errno == EEXIST)
                throw conflict(dst.name);
        }
        if (merge && clash == Clash::Hash) {
            merge_by_hash(src.dir.get(), src.name, dst.dir.get(), dst.name, keep_owner());
            struct stat st;
            if (stat_at(src.dir.get(), src.name, &st))
                remove_but_identical(src.dir.get(), src.name, src.path, st.st_dev);
            return;
        }
        copy(src.dir.get(), src.name, dst.dir.get(), dst.name, merge, keep_owner(), false, claim);
        remove(src.dir.get(), src.name);
    }

private:
    double last = 0;

    void remove_tree(int dirfd, const std::string &name, const struct stat &st, dev_t dev, bool counted = true)
    {
        if (S_ISDIR(st.st_mode)) {
            if (st.st_dev != dev)
                throw Failure(name + " is on another drive (a mount point); not deleting it");
            {
                Fd d = open_dir_at(dirfd, name, st);
                for (const std::string &e : list_dir(d.get())) {
                    if (counted)
                        check_cancel();
                    struct stat est;
                    if (!stat_at(d.get(), e, &est))
                        fail_errno();
                    remove_tree(d.get(), e, est, dev, counted);
                    if (counted) {
                        done += 1;
                        report(e);
                    }
                }
            }
            if (unlinkat(dirfd, name.c_str(), AT_REMOVEDIR) != 0)
                fail_errno();
        } else if (unlinkat(dirfd, name.c_str(), 0) != 0) {   // a file or a symlink: the name itself
            fail_errno();
        }
    }
};

static Fd open_new_file(const Walk &w)
{
    Fd fd(openat(w.dir.get(), w.name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666));
    if (fd.get() < 0)
        fail_errno();
    return fd;
}

// a finished part file (in w's folder) given w's name, which must still be free: never replaces anything
static void put_new(const Walk &w, const std::string &part)
{
    if (rename_noreplace(w.dir.get(), part.c_str(), w.dir.get(), w.name.c_str()) == 0)
        return;
    if (errno == EEXIST)
        throw Failure(w.name + " already exists");
    if (errno != EINVAL)
        fail_errno();
    // a filesystem without RENAME_NOREPLACE: a hard link fails if the name is taken
    if (link_at(w.dir.get(), part.c_str(), w.dir.get(), w.name.c_str()) == 0) {
        unlinkat(w.dir.get(), part.c_str(), 0);
        return;
    }
    if (!no_link_support(errno))
        fail_errno();
    // nor hard links (LTFS): check, then rename (not atomic; the best such a file system allows)
    struct stat st;
    if (stat_at(w.dir.get(), w.name, &st))
        throw Failure(w.name + " already exists");
    if (renameat(w.dir.get(), part.c_str(), w.dir.get(), w.name.c_str()) != 0)
        fail_errno();
}

// ---------------------------------------------------------------- RAM disks (tmpfs)

static const char *UNIT_DIR = "/etc/systemd/system";
static const char *UNIT_MARK = "# Made by Kestrel Explorer's admin helper for a RAM disk; removed with it\n";

// a tmpfs's mount options: its size (1 MB up to the computer's memory), only the session user's
static std::string tmpfs_options(const QJsonObject &req)
{
    long long mb = (long long)req.value("size_mb").toDouble();
    long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGESIZE);
    long long ram_mb = pages > 0 && page > 0 ? (long long)pages * page / (1024 * 1024) : 0;
    if (mb < 1 || (ram_mb > 0 && mb > ram_mb))
        throw Failure("a RAM disk's size must be between 1 MB and the computer's memory");
    uid_t uid = session_uid();
    struct passwd *pw = getpwuid(uid);
    gid_t gid = pw ? pw->pw_gid : uid;
    return "size=" + std::to_string(mb) + "m,mode=0700,uid=" + std::to_string(uid) + ",gid=" + std::to_string(gid);
}

// the folder itself (never through a symlink), which must be the session user's
static Fd users_folder(const Walk &p, struct stat &st)
{
    Fd fd(openat(p.dir.get(), p.name.c_str(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (fd.get() < 0 || fstat(fd.get(), &st) != 0)
        fail_errno();
    if (st.st_uid != session_uid())
        throw Failure(p.path + " isn't your folder");
    return fd;
}

static bool mount_point(const Walk &p, const struct stat &st)   // something else is mounted on it
{
    struct stat up;
    return fstat(p.dir.get(), &up) == 0 && up.st_dev != st.st_dev;
}

static bool is_tmpfs(int fd)
{
    struct statfs sf;
    return fstatfs(fd, &sf) == 0 && sf.f_type == TMPFS_MAGIC;
}

// systemd's name for a mount unit of `path` (systemd-escape --path)
static std::string unit_name(const std::string &path)
{
    std::string out;
    std::vector<std::string> parts = components(path);
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i)
            out += '-';
        for (size_t k = 0; k < parts[i].size(); ++k) {
            unsigned char c = (unsigned char)parts[i][k];
            if (std::isalnum(c) || c == ':' || c == '_' || (c == '.' && !(i == 0 && k == 0))) {
                out += char(c);
            } else {
                char hex[8];
                snprintf(hex, sizeof hex, "\\x%02x", c);
                out += hex;
            }
        }
    }
    return out + ".mount";
}

static void run_systemctl(const std::vector<std::string> &args)
{
    const char *exe = access("/usr/bin/systemctl", X_OK) == 0 ? "/usr/bin/systemctl" : "/bin/systemctl";
    std::vector<char *> argv{const_cast<char *>(exe)};
    for (const std::string &a : args)
        argv.push_back(const_cast<char *>(a.c_str()));
    argv.push_back(nullptr);
    char path[] = "PATH=/usr/sbin:/usr/bin:/sbin:/bin", lang[] = "LANG=C";
    char *env[] = {path, lang, nullptr};
    pid_t pid = fork();
    if (pid < 0)
        fail_errno();
    if (pid == 0) {
        int null = open("/dev/null", O_RDWR);
        if (null >= 0)
            dup2(null, 0), dup2(null, 1);   // (stdout is Kestrel's pipe: nothing but replies goes there)
        execve(exe, argv.data(), env);
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        throw Failure("systemctl " + args[0] + " failed");
}

static void tmpfs_op(const std::string &op, const QJsonObject &req, const Walk &p)
{
    struct stat st;
    if (op == "tmpfs_mount") {
        std::string opts = tmpfs_options(req);
        Fd fd = users_folder(p, st);
        std::string at = "/proc/self/fd/" + std::to_string(fd.get());   // that folder, whatever its name is now
        if (req.value("remount").toBool()) {
            if (!mount_point(p, st) || !is_tmpfs(fd.get()))
                throw Failure(p.path + " isn't a RAM disk");
            if (mount(nullptr, at.c_str(), nullptr, MS_REMOUNT | MS_NOSUID | MS_NODEV, opts.c_str()) != 0)
                fail_errno();
            return;
        }
        if (mount_point(p, st))
            throw Failure(p.path + " has something mounted on it already");
        Fd list(openat(fd.get(), ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        if (list.get() < 0)
            fail_errno();
        if (!list_dir(list.get()).empty())
            throw Failure(p.path + " isn't empty");
        if (mount("tmpfs", at.c_str(), "tmpfs", MS_NOSUID | MS_NODEV, opts.c_str()) != 0)
            fail_errno();
    } else if (op == "tmpfs_unmount") {
        {
            Fd fd = users_folder(p, st);
            if (!mount_point(p, st) || !is_tmpfs(fd.get()))
                throw Failure(p.path + " isn't a RAM disk");
        }   // (closed: an open descriptor would keep it busy)
        // the name in the folder walked (held open), the last part not followed
        std::string at = "/proc/self/fd/" + std::to_string(p.dir.get()) + "/" + p.name;
        if (umount2(at.c_str(), UMOUNT_NOFOLLOW) != 0) {
            if (errno == EBUSY)
                throw Failure("it's in use: close what's open in it (files, terminals, other windows), then try again");
            fail_errno();
        }
    } else if (op == "tmpfs_unit") {
        for (unsigned char c : p.path)
            if (c < 0x20 || c == 0x7f || c == '%' || c == '\\' || c == '"')
                throw Failure("a RAM disk's folder can't have %, \\, \" or control characters in its path");
        std::string name = unit_name(p.path);
        Walk unit = walk(std::string(UNIT_DIR) + "/" + name);
        struct stat ust;
        bool there = stat_at(unit.dir.get(), unit.name, &ust);
        if (there) {   // only one of ours is replaced or removed
            Fd in(openat(unit.dir.get(), unit.name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
            char head[128] = {0};
            if (in.get() < 0 || read(in.get(), head, strlen(UNIT_MARK)) != ssize_t(strlen(UNIT_MARK)) ||
                strncmp(head, UNIT_MARK, strlen(UNIT_MARK)) != 0)
                throw Failure(std::string(UNIT_DIR) + "/" + name + " wasn't made by Kestrel; not changing it");
        }
        if (!req.value("enable").toBool()) {
            if (!there)
                return;
            run_systemctl({"disable", name});   // (it stays mounted: tmpfs_unmount after)
            if (unlinkat(unit.dir.get(), unit.name.c_str(), 0) != 0)
                fail_errno();
            run_systemctl({"daemon-reload"});
            return;
        }
        std::string opts = tmpfs_options(req);
        users_folder(p, st);
        std::string text = std::string(UNIT_MARK) + "[Unit]\nDescription=Kestrel Explorer RAM disk\n\n[Mount]\nWhat=tmpfs\nWhere=" +
                           p.path + "\nType=tmpfs\nOptions=" + opts + ",nosuid,nodev\n\n[Install]\nWantedBy=local-fs.target\n";
        std::string part;
        Fd fd = open_part(unit.dir.get(), part);
        if (fd.get() < 0)
            fail_errno();
        if (write(fd.get(), text.data(), text.size()) != ssize_t(text.size()) || fchmod(fd.get(), 0644) != 0 ||
            fsync(fd.get()) != 0 || close(fd.release()) != 0 ||
            renameat(unit.dir.get(), part.c_str(), unit.dir.get(), unit.name.c_str()) != 0) {
            int e = errno;
            unlinkat(unit.dir.get(), part.c_str(), 0);
            fail_errno(e);
        }
        run_systemctl({"daemon-reload"});
        run_systemctl({"enable", name});
        if (!mount_point(p, st))
            run_systemctl({"start", name});
    }
}

// reply: the answer sent when it succeeds ({"id", "ok"}), with anything it has to tell (a copy's attributes left out)
static void handle(const QJsonObject &req, QJsonObject &reply)
{
    std::string op = req.value("op").toString().toStdString();
    auto rules = POLICY.find(op);
    if (rules == POLICY.end())
        throw Failure("unknown operation '" + op + "'");
    // every path argument, walked and checked against the policy before anything is done
    std::map<std::string, Walk> w;
    for (const auto &[key, kind] : rules->second) {
        Walk walked = walk(path_arg(req, key), op == "mkdir");
        check(walked, kind);
        w.emplace(key, std::move(walked));
    }
    if (op.rfind("tmpfs_", 0) == 0) {
        tmpfs_op(op, req, w.at("path"));
        return;
    }
    Job job(req.value("id").toVariant().toLongLong());
    if (op == "delete") {
        const Walk &p = w.at("path");
        job.total = job.count(p.dir.get(), p.name);
        job.remove(p.dir.get(), p.name);
    } else if (op == "copy" || op == "move") {
        const Walk &src = w.at("src"), &dst = w.at("dst");
        bool merge = req.value("merge").toBool();
        // "replace": false: the destination must be new (Kestrel planned it as free); absent: as before, replace it
        bool claim = !merge && req.contains("replace") && !req.value("replace").toBool();
        // The destination may be the source itself: the same path, a hard link to it, or the same name in another
        // case on a drive that ignores case. Replacing it first would delete the source, so: moving a path onto
        // itself does nothing, moving onto another name for it just renames, and anything else is refused.
        struct stat src_st, dst_st;
        bool have_src = stat_at(src.dir.get(), src.name, &src_st);
        if (have_src && stat_at(dst.dir.get(), dst.name, &dst_st) && same_file(src_st, dst_st)) {
            if (op == "copy" || merge)
                throw Failure("can't " + op + " " + src.path + " onto itself");
            if (src.path != dst.path &&
                renameat(src.dir.get(), src.name.c_str(), dst.dir.get(), dst.name.c_str()) != 0)
                fail_errno();
            return;
        }
        if (have_src && S_ISDIR(src_st.st_mode) && dst.path.rfind(src.path + "/", 0) == 0)
            throw Failure("can't " + op + " " + src.path + " into itself");
        // A merge into a folder that contains the source (x/1/1 into x/1): a subfolder named like the source would be
        // merged into the source itself, and a move then deletes it with the files just put there. Refused here, and
        // in copy() for whatever reaches it another way.
        if (merge && have_src && S_ISDIR(src_st.st_mode) && src.path.rfind(dst.path + "/", 0) == 0)
            throw Failure("can't merge " + src.path + " into " + dst.path + ", which contains it");
        job.root_dir = have_src && S_ISDIR(src_st.st_mode);
        job.root_dev = src_st.st_dev;
        job.root_ino = src_st.st_ino;
        // progress: every item, and the bytes copied; a move then deletes the items
        job.total = job.count(src.dir.get(), src.name, true) + (op == "move" ? job.count(src.dir.get(), src.name) : 0);
        job.to_tape = on_tape(dst.path);
        job.xattrs = req.value("xattrs").toBool();
        // a merge's "clash": absent (an older Kestrel) or unknown, nothing is replaced
        QString clash = req.value("clash").toString();
        job.clash = clash == "replace" ? Job::Clash::Replace
                    : clash == "resume"  ? Job::Clash::Resume
                    : clash == "hash"    ? Job::Clash::Hash
                                         : Job::Clash::Rename;
        if (op == "copy" && merge && job.clash == Job::Clash::Hash)   // (also a single file kept beside one: Keep Both)
            job.merge_by_hash(src.dir.get(), src.name, dst.dir.get(), dst.name, owner_of(dst.dir.get()));
        else if (op == "copy")
            job.copy(src.dir.get(), src.name, dst.dir.get(), dst.name, merge, owner_of(dst.dir.get()), false, claim);
        else
            job.move(src, dst, merge, claim);
        if (job.left_items) {
            QJsonArray names;
            for (const std::string &n : job.left_out)
                names << QString::fromStdString(n);
            reply["xattrs_left_out"] = names;
            reply["xattrs_items"] = job.left_items;
        }
        if (!job.identical_left.empty()) {   // a move by contents: these are for Kestrel to put in the trash
            QJsonArray paths;
            for (const std::string &p : job.identical_left)
                paths << QString::fromStdString(p);
            reply["identical"] = paths;
        }
    } else if (op == "rename") {
        const Walk &src = w.at("src"), &dst = w.at("dst");
        if (renameat2(src.dir.get(), src.name.c_str(), dst.dir.get(), dst.name.c_str(), RENAME_NOREPLACE) != 0) {
            if (errno == EEXIST)
                throw Failure(dst.name + " already exists");
            if (errno != EINVAL)   // a filesystem without RENAME_NOREPLACE: check, then rename
                fail_errno();
            struct stat st;
            if (stat_at(dst.dir.get(), dst.name, &st))
                throw Failure(dst.name + " already exists");
            if (renameat(src.dir.get(), src.name.c_str(), dst.dir.get(), dst.name.c_str()) != 0)
                fail_errno();
        }
    } else if (op == "mkdir") {   // the parents were made by walk(); the last one must be new
        const Walk &p = w.at("path");
        if (mkdirat(p.dir.get(), p.name.c_str(), 0777) != 0)
            fail_errno();
        own_new(p.dir.get(), p.name);
    } else if (op == "touch") {
        const Walk &p = w.at("path");
        open_new_file(p);
        own_new(p.dir.get(), p.name);
    } else if (op == "copyfile") {
        const Walk &src = w.at("src"), &dst = w.at("dst");
        struct stat st;
        if (stat_at(dst.dir.get(), dst.name, &st))
            throw Failure(dst.name + " already exists");
        Fd in(openat(src.dir.get(), src.name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (in.get() < 0)
            fail_errno();
        std::string part;
        Fd out = open_part(dst.dir.get(), part);
        if (out.get() < 0)
            fail_errno();
        try {
            job.copy_bytes(in.get(), out.get(), src.path);
            Owner o = owner_of(dst.dir.get());
            (void)!fchown(out.get(), o.uid, o.gid);
            if (fchmod(out.get(), 0644) != 0 || close(out.release()) != 0)
                fail_errno();
            put_new(dst, part);
        } catch (...) {
            unlinkat(dst.dir.get(), part.c_str(), 0);
            throw;
        }
    } else if (op == "symlink") {
        std::string target = bytes_arg(req, "target");
        const Walk &link = w.at("link");
        if (symlinkat(target.c_str(), link.dir.get(), link.name.c_str()) != 0)
            fail_errno();
        own_new(link.dir.get(), link.name);
    } else if (op == "hardlink") {
        // the file itself, opened without following a symlink: its owner is checked, and that same file is linked
        // (through /proc/self/fd), so it can't be swapped for another between the check and the link
        const Walk &target = w.at("target"), &link = w.at("link");
        Fd fd(openat(target.dir.get(), target.name.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC));
        struct stat st;
        if (fd.get() < 0 || fstat(fd.get(), &st) != 0)
            fail_errno();
        if (st.st_uid != session_uid())
            throw Failure("refusing to hard-link a file that isn't yours: " + target.path);
        std::string proc_path = "/proc/self/fd/" + std::to_string(fd.get());
        if (linkat(AT_FDCWD, proc_path.c_str(), link.dir.get(), link.name.c_str(), AT_SYMLINK_FOLLOW) != 0)
            fail_errno();
    } else if (op == "write") {
        const Walk &p = w.at("path");
        struct stat st;
        if (stat_at(p.dir.get(), p.name, &st))
            throw Failure(p.name + " already exists");
        QByteArray text = req.value("text").toString().toUtf8();
        std::string part;
        Fd fd = open_part(p.dir.get(), part);
        if (fd.get() < 0)
            fail_errno();
        try {
            int mode = req.contains("mode") ? req.value("mode").toInt() : 0644;
            Owner o = owner_of(p.dir.get());
            (void)!fchown(fd.get(), o.uid, o.gid);   // before the chmod: chown clears set-user-ID
            if (write(fd.get(), text.constData(), size_t(text.size())) != text.size() ||
                fchmod(fd.get(), mode_t(mode) & 07777) != 0 || close(fd.release()) != 0)
                fail_errno();
            put_new(p, part);
        } catch (...) {
            unlinkat(p.dir.get(), part.c_str(), 0);
            throw;
        }
    } else if (op == "readdev") {
        // the device: a block device, read only (never a file, never through a symlink)
        const Walk &dev = w.at("device"), &fifo = w.at("fifo");
        Fd in(openat(dev.dir.get(), dev.name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        struct stat st;
        if (in.get() < 0 || fstat(in.get(), &st) != 0)
            fail_errno();
        if (!S_ISBLK(st.st_mode))
            throw Failure("not a block device: " + dev.path);
        uint64_t size = 0;
        if (ioctl(in.get(), BLKGETSIZE64, &size) == 0)
            job.total = double(size);
        // the FIFO Kestrel reads: its reader may take a moment to open it (ENXIO until then)
        Fd out;
        for (int tries = 0;; ++tries) {
            job.check_cancel();
            out = Fd(openat(fifo.dir.get(), fifo.name.c_str(), O_WRONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC));
            if (out.get() >= 0)
                break;
            if (errno != ENXIO || tries > 600)
                fail_errno();
            usleep(100000);
        }
        if (fstat(out.get(), &st) != 0 || !S_ISFIFO(st.st_mode) || st.st_uid != session_uid())
            throw Failure("not the user's FIFO: " + fifo.path);
        int flags = fcntl(out.get(), F_GETFL);
        if (flags < 0 || fcntl(out.get(), F_SETFL, flags & ~O_NONBLOCK) != 0)
            fail_errno();
        // (no progress from here: Kestrel counts what comes through the FIFO, with its speed)
        std::vector<char> buf(4 << 20);
        for (;;) {
            job.check_cancel();
            ssize_t n = read(in.get(), buf.data(), buf.size());
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0)
                fail_errno();
            if (n == 0)
                break;
            for (ssize_t off = 0; off < n;) {
                ssize_t wr = write(out.get(), buf.data() + off, size_t(n - off));
                if (wr < 0 && errno == EINTR)
                    continue;
                if (wr < 0)
                    fail_errno();   // EPIPE: Kestrel stopped reading
                off += wr;
            }
        }
    } else if (op == "chmod") {
        // the file itself, opened without following a symlink; chmod through /proc/self/fd changes that inode
        const Walk &p = w.at("path");
        Fd fd(openat(p.dir.get(), p.name.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC));
        struct stat st;
        if (fd.get() < 0 || fstat(fd.get(), &st) != 0)
            fail_errno();
        if (S_ISLNK(st.st_mode))
            throw Failure("refusing to change the permissions of a symlink: " + p.path);
        std::string proc_path = "/proc/self/fd/" + std::to_string(fd.get());
        if (chmod(proc_path.c_str(), mode_t(req.value("mode").toInt()) & 07777) != 0)
            fail_errno();
    }
}

static std::mutex jobs_lock;
static std::condition_variable jobs_cv;
static std::deque<QJsonObject> jobs;

static void worker()
{
    for (;;) {
        QJsonObject req;
        {
            std::unique_lock<std::mutex> g(jobs_lock);
            jobs_cv.wait(g, [] { return !jobs.empty(); });
            req = jobs.front();
            jobs.pop_front();
            if (closing)
                continue;
            busy = true;
        }
        qint64 id = req.value("id").toVariant().toLongLong();
        try {
            QJsonObject reply{{"id", id}, {"ok", true}};
            handle(req, reply);
            send(reply);
        } catch (const Cancelled &) {
            send(QJsonObject{{"id", id}, {"ok", false}, {"error", "cancelled"}, {"cancelled", true}});
        } catch (const std::exception &e) {
            send(QJsonObject{{"id", id}, {"ok", false}, {"error", QString::fromStdString(e.what())}});
        }
        {
            std::lock_guard<std::mutex> g(cancel_lock);
            cancelled.erase(id);
        }
        busy = false;
    }
}

int main()
{
    umask(022);
    signal(SIGPIPE, SIG_IGN);   // a reader gone (readdev's FIFO): EPIPE, not the helper killed
    std::thread(worker).detach();
    send(QJsonObject{{"hello", true}, {"uid", int(getuid())}, {"pid", int(getpid())}});
    std::string line;
    while (std::getline(std::cin, line)) {
        QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(line));
        if (!doc.isObject())
            continue;
        QJsonObject req = doc.object();
        if (req.value("op").toString() == "cancel") {
            std::lock_guard<std::mutex> g(cancel_lock);
            cancelled.insert(req.value("id").toVariant().toLongLong());
        } else if (req.contains("id") && req.contains("op")) {
            std::lock_guard<std::mutex> g(jobs_lock);
            jobs.push_back(req);
            jobs_cv.notify_one();
        }
    }
    // stdin closed: the session is over. A running job is cancelled, and given time to remove what it had half-made
    // (its part files) before the helper exits.
    closing = true;
    {
        std::lock_guard<std::mutex> g(jobs_lock);
        jobs.clear();
    }
    for (int i = 0; i < 300 && busy; i++)
        usleep(100000);
    _exit(0);
}
