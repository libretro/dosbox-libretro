#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "libretro_vfs.h"
#include "libretro.h"

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <unistd.h>

static struct retro_vfs_interface *vfs;
static unsigned vfs_version;

#if defined(__linux__) || defined(__ANDROID__) || defined(__APPLE__) || defined(__SWITCH__)
#define LRVFS_FILE 1
#endif

void lrvfs_init(void *cb)
{
    struct retro_vfs_interface_info info = { 3, nullptr };
    if (((retro_environment_t)cb)(RETRO_ENVIRONMENT_GET_VFS_INTERFACE, &info) && info.iface) {
        vfs = info.iface;
        vfs_version = info.required_interface_version;
    }
}

int lrvfs_is(const char *path)
{
    if (!vfs || !path || !isalpha((unsigned char)path[0]))
        return 0;
    const char *p = path + 1;
    while (isalnum((unsigned char)*p) || *p == '+' || *p == '-' || *p == '.')
        p++;
    return p[0] == ':' && p[1] == '/' && p[2] == '/';
}

/* ---- FILE* on a VFS handle ---- */

#ifdef LRVFS_FILE
static int64_t vfs_read(void *h, char *buf, size_t n)
{
    return vfs->read((struct retro_vfs_file_handle *)h, buf, n);
}

static int64_t vfs_write(void *h, const char *buf, size_t n)
{
    return vfs->write((struct retro_vfs_file_handle *)h, buf, n);
}

/* RetroArch's seek returns 0, not the position: tell() gives it */
static int64_t vfs_seek(void *h, int64_t off, int whence)
{
    const int w = whence == SEEK_CUR ? RETRO_VFS_SEEK_POSITION_CURRENT
                : whence == SEEK_END ? RETRO_VFS_SEEK_POSITION_END
                                     : RETRO_VFS_SEEK_POSITION_START;
    if (vfs->seek((struct retro_vfs_file_handle *)h, off, w) < 0)
        return -1;
    return vfs->tell((struct retro_vfs_file_handle *)h);
}

static int vfs_close(void *h)
{
    return vfs->close((struct retro_vfs_file_handle *)h);
}

#if defined(__APPLE__) || (defined(__ANDROID__) && __ANDROID_API__ < 24)
static int f_read(void *h, char *b, int n) { return (int)vfs_read(h, b, (size_t)n); }
static int f_write(void *h, const char *b, int n) { return (int)vfs_write(h, b, (size_t)n); }
static fpos_t f_seek(void *h, fpos_t o, int w) { return (fpos_t)vfs_seek(h, (int64_t)o, w); }
#else
static ssize_t c_read(void *h, char *b, size_t n) { return (ssize_t)vfs_read(h, b, n); }
static ssize_t c_write(void *h, const char *b, size_t n) { return (ssize_t)vfs_write(h, b, n); }
#ifdef __SWITCH__
typedef off_t lrvfs_off_t; /* newlib: 64 bits */
#else
typedef off64_t lrvfs_off_t;
#endif
static int c_seek(void *h, lrvfs_off_t *o, int w)
{
    const int64_t r = vfs_seek(h, (int64_t)*o, w);
    if (r < 0)
        return -1;
    *o = (lrvfs_off_t)r;
    return 0;
}
#endif

static FILE *vfs_fopen(const char *path, const char *mode)
{
    unsigned m = RETRO_VFS_FILE_ACCESS_READ;
    if (strchr(mode, 'w'))
        m = strchr(mode, '+') ? RETRO_VFS_FILE_ACCESS_READ_WRITE : RETRO_VFS_FILE_ACCESS_WRITE;
    else if (strchr(mode, 'a'))
        m = RETRO_VFS_FILE_ACCESS_READ_WRITE | RETRO_VFS_FILE_ACCESS_UPDATE_EXISTING;
    else if (strchr(mode, '+'))
        m = RETRO_VFS_FILE_ACCESS_READ_WRITE | RETRO_VFS_FILE_ACCESS_UPDATE_EXISTING;
    struct retro_vfs_file_handle *h = vfs->open(path, m, RETRO_VFS_FILE_ACCESS_HINT_NONE);
    if (!h) {
        errno = ENOENT;
        return nullptr;
    }
    if (strchr(mode, 'a'))
        vfs->seek(h, 0, RETRO_VFS_SEEK_POSITION_END);
#if defined(__APPLE__) || (defined(__ANDROID__) && __ANDROID_API__ < 24)
    FILE *f = funopen(h, f_read, f_write, f_seek, vfs_close);
#else
    cookie_io_functions_t io = { c_read, c_write, c_seek, vfs_close };
    FILE *f = fopencookie(h, mode, io);
#endif
    if (!f)
        vfs->close(h);
    return f;
}
#endif

/* ---- std::istream on a VFS handle ---- */

namespace {

class VfsBuf : public std::streambuf {
public:
    explicit VfsBuf(struct retro_vfs_file_handle *h) : h(h) { setg(buf, buf, buf); }
    ~VfsBuf() override { vfs->close(h); }

protected:
    int_type underflow() override
    {
        if (gptr() < egptr())
            return traits_type::to_int_type(*gptr());
        const int64_t n = vfs->read(h, buf, sizeof(buf));
        if (n <= 0)
            return traits_type::eof();
        setg(buf, buf, buf + n);
        return traits_type::to_int_type(*gptr());
    }

    pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode) override
    {
        int64_t at;
        if (dir == std::ios_base::cur) {
            /* the handle is past what is still buffered */
            at = vfs->tell(h) - (int64_t)(egptr() - gptr()) + off;
        } else if (dir == std::ios_base::end) {
            const int64_t size = vfs->size(h);
            if (size < 0)
                return pos_type(off_type(-1));
            at = size + off;
        } else {
            at = off;
        }
        if (at < 0 || vfs->seek(h, at, RETRO_VFS_SEEK_POSITION_START) < 0)
            return pos_type(off_type(-1));
        setg(buf, buf, buf);
        return pos_type(off_type(at));
    }

    pos_type seekpos(pos_type pos, std::ios_base::openmode which) override
    {
        return seekoff(off_type(pos), std::ios_base::beg, which);
    }

private:
    struct retro_vfs_file_handle *h;
    char buf[64 * 1024];
};

class VfsStream : public std::istream {
public:
    explicit VfsStream(struct retro_vfs_file_handle *h) : std::istream(nullptr), sb(h) { rdbuf(&sb); }

private:
    VfsBuf sb;
};

} // namespace

std::istream *lrvfs_istream(const char *path, bool binary)
{
    if (lrvfs_is(path)) {
        struct retro_vfs_file_handle *h =
            vfs->open(path, RETRO_VFS_FILE_ACCESS_READ, RETRO_VFS_FILE_ACCESS_HINT_NONE);
        return h ? new VfsStream(h) : nullptr;
    }
    std::ifstream *f = new std::ifstream(path, binary ? std::ios::in | std::ios::binary : std::ios::in);
    if (f->fail()) {
        delete f;
        return nullptr;
    }
    return f;
}

FILE *lrvfs_fopen_any(const char *path, const char *mode)
{
#ifdef LRVFS_FILE
    if (lrvfs_is(path))
        return vfs_fopen(path, mode);
#endif
    return fopen(path, mode);
}

int lrvfs_stat_any(const char *path, struct stat *st)
{
    if (!lrvfs_is(path))
        return stat(path, st);
    if (vfs_version < 3) {
        errno = ENOSYS;
        return -1;
    }
    int32_t size = 0;
    const int flags = vfs->stat(path, &size);
    if (!(flags & RETRO_VFS_STAT_IS_VALID)) {
        errno = ENOENT;
        return -1;
    }
    memset(st, 0, sizeof(*st));
    if (flags & RETRO_VFS_STAT_IS_DIRECTORY) {
        st->st_mode = S_IFDIR | 0775;
    } else {
        st->st_mode = S_IFREG | 0664;
        st->st_size = (off_t)(uint32_t)size;
        /* v3's stat has 32 bits: a bigger file's size from its end */
        if (size < 0 || size == INT32_MAX) {
            struct retro_vfs_file_handle *h = vfs->open(path, RETRO_VFS_FILE_ACCESS_READ, 0);
            if (h) {
                st->st_size = (off_t)vfs->size(h);
                vfs->close(h);
            }
        }
    }
    st->st_nlink = 1;
    return 0;
}

int lrvfs_access_any(const char *path, int mode)
{
    if (!lrvfs_is(path))
        return access(path, mode);
    struct stat st;
    return lrvfs_stat_any(path, &st);
}

int lrvfs_unlink_any(const char *path)
{
    if (!lrvfs_is(path))
        return unlink(path);
    return vfs->remove(path) == 0 ? 0 : -1;
}

int lrvfs_mkdir_any(const char *path, mode_t mode)
{
    if (!lrvfs_is(path))
#ifdef _WIN32
        return (void)mode, mkdir(path);
#else
        return mkdir(path, mode);
#endif
    if (vfs_version < 3)
        return -1;
    const int r = vfs->mkdir(path);
    if (r == -2) {
        errno = EEXIST;
        return -1;
    }
    return r == 0 ? 0 : -1;
}

int lrvfs_rmdir_any(const char *path)
{
    if (!lrvfs_is(path))
        return rmdir(path);
    return vfs->remove(path) == 0 ? 0 : -1;
}

int lrvfs_rename_any(const char *from, const char *to)
{
    if (!lrvfs_is(from) && !lrvfs_is(to))
        return rename(from, to);
    return vfs->rename(from, to) == 0 ? 0 : -1;
}

/* ---- directories ---- */

struct LrvfsDir {
    struct retro_vfs_dir_handle *h;
    int dots; /* "." and ".." first: the VFS lists neither */
};

void *lrvfs_opendir(const char *path)
{
    if (!lrvfs_is(path) || vfs_version < 3)
        return nullptr;
    struct retro_vfs_dir_handle *h = vfs->opendir(path, true);
    if (!h)
        return nullptr;
    LrvfsDir *d = new LrvfsDir;
    d->h = h;
    d->dots = 0;
    return d;
}

const char *lrvfs_readdir(void *dir, int *is_dir)
{
    LrvfsDir *d = (LrvfsDir *)dir;
    if (d->dots < 2) {
        *is_dir = 1;
        return d->dots++ ? ".." : ".";
    }
    if (!vfs->readdir(d->h))
        return nullptr;
    *is_dir = vfs->dirent_is_dir(d->h) ? 1 : 0;
    return vfs->dirent_get_name(d->h);
}

void lrvfs_closedir(void *dir)
{
    LrvfsDir *d = (LrvfsDir *)dir;
    if (!d)
        return;
    vfs->closedir(d->h);
    delete d;
}
